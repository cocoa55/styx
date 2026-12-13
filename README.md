# styx

`styx` is a build and test tool that checks C++23 code against a Lean 4 specification. You write a small state-machine model and prove its invariants in Lean 4. `styx` generates a C++23 contract header, compiles the Lean model into a native shared library, and runs differential fuzzing against your C++23 implementation under AddressSanitizer and UndefinedBehaviorSanitizer.

Lean 4 runs only during builds and tests. Your shipped C++23 binary contains no Lean code and no Lean runtime.

## How it works

Every check runs four gates in order and stops at the first failure:

1. **Spec proof and audit:** `lake build` proves your Lean 4 invariants, `Lean.collectAxioms` rejects `sorryAx`, and a `ConstantInfo` check rejects `partial` and `unsafe` definitions.
2. **Contract compile:** `clang++ -std=c++23 -Wall -Wextra -Werror` compiles your C++23 implementation against the generated header and its C++23 `concept`.
3. **Safe-subset lint:** `clang-tidy` flags raw owning pointers, C-style casts, and unchecked narrowing conversions.
4. **Differential fuzzing and shrinking:** A runner sends identical operation sequences to your C++23 code and the compiled Lean library over a 5-function C ABI. On any mismatch or sanitizer crash, a 4-phase shrinker reduces the trace to a minimal reproducer.

## Repository layout

- `SPEC.md` defines the wire format, type table, C ABI, and verification gates.
- `AGENTS.md` lists the project constraints and milestones (`M0` through `M4`).
- `Dockerfile` defines the Ubuntu 24.04 toolchain with `clang-18`, `clang-tidy-18`, and Lean 4.
- `.github/workflows/ci.yml` runs the toolchain check on pushes and pull requests.

## Scope

`styx` checks single-threaded, deterministic correctness. It does not check lock-free data races, memory ordering, or runtime latency.
