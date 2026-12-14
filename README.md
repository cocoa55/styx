# styx

`styx` is a Verification-Guided Development tool for C++23. You write a small specification and prove its invariants in Lean 4. `styx` generates a C++23 contract header, compiles the Lean model into a native shared library, and runs hybrid differential fuzzing against your C++23 implementation under AddressSanitizer and UndefinedBehaviorSanitizer.

Lean 4 runs only during builds and tests. Your shipped C++23 binary contains no Lean code and no Lean runtime.

## Specification models

`styx` supports two Lean 4 specification types in `Styx/Spec.lean`:

- `StateMachineSpec` models deterministic components (`step : State -> Op -> State x Response`) such as `Styx.RingBuffer`, `Styx.OrderBook`, and `Styx.Inbox`.
- `RelationalSpec` models non-deterministic or certifying algorithms (`check : State -> Op -> Response -> Option State`) such as `Styx.Allocator`, where multiple outputs are valid as long as invariants hold.

## How `styx check` works

Every `styx check` run executes four gates in order and stops at the first failure:

1. **Spec proof and audit:** `lake build` proves your Lean 4 invariants. `Styx.Audit` rejects `sorryAx`, `partial`, `unsafe`, `opaque`, and noncomputable definitions.
2. **Contract compile:** `clang++ -std=c++23 -Wall -Wextra -Werror` verifies your C++23 type against the generated header and its `Implementation` concept.
3. **Safe-subset lint:** `clang-tidy` checks your implementation header against `.clang-tidy` to block raw owning pointers, C-style casts, and unchecked narrowing conversions.
4. **Hybrid fuzzing, sanitizers, and shrinking:** The default `hybrid` backend runs a seeded PRNG with a per-trace `ValuePool` followed by coverage-guided `libFuzzer` over a transactional 5-function C ABI. It checks optional white-box `bool check_invariants() const` methods, enforces zero hot-path heap allocations when you pass `--forbid-allocs`, and shrinks any failure with 4-phase delta debugging (`ddmin`).

## Quick start

Build and run the full test suite in Docker:

```sh
docker build --progress=plain -t styx:ci .
```

Check an implementation against an in-tree or out-of-tree spec:

```sh
./build/styx check Styx.Allocator.spec --impl cpp/allocator.hpp --type styx::allocator::Allocator --forbid-allocs
./build/styx check Tally.spec --spec-root examples/tally --impl examples/tally/tally.hpp --type example::Tally
```

## Repository layout

- `Styx/` holds the core Lean 4 library (`Spec.lean`, `WireCodec.lean`, `Deriving.lean`, `Audit.lean`, `Oracle.lean`, `Explain.lean`) and built-in specs (`RingBuffer`, `OrderBook`, `Allocator`, `Inbox`, and upstream adapters).
- `StyxCodegen/` holds the Lean 4 metaprogramming generator (`Main.lean`) and C++ wire runtime (`runtime.hpp`).
- `ffi/` holds the Lean runtime bridge (`styx_ffi_bridge.c`) and transactional handle table (`styx_oracle.c`).
- `cpp/` holds the `styx` CLI (`styx_cli.cpp`), differential runner and shrinker (`styx_check.hpp`), and reference C++23 implementations.
- `SPEC.md` defines the wire format, type table, C ABI, and verification gates.
- `AGENTS.md` lists project constraints and milestones (`M0` through `M6`).

## Scope

`styx` checks single-threaded correctness, white-box representation invariants, and hot-path heap allocations. It does not check lock-free data races, weak memory ordering, or runtime latency.
