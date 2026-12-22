# styx

`styx` is a Verification-Guided Development tool for C and C++23. You write a small specification and prove its invariants in Lean 4. `styx` generates a C++23 contract header and compiles the Lean model into a native shared library. It then tests your implementation with sequential differential fuzzing or concurrent linearizability checking under ThreadSanitizer, AddressSanitizer, and UndefinedBehaviorSanitizer.

Lean 4 runs only during builds and tests. Your shipped binary contains no Lean code and no Lean runtime.

## Specification models

`styx` supports two Lean 4 specification types in `Styx/Spec.lean`:

- `StateMachineSpec` models deterministic components (`step : State -> Op -> State × Response`) such as `Styx.RingBuffer`, `Styx.OrderBook`, and `Styx.Inbox`.
- `RelationalSpec` models non-deterministic or certifying APIs (`check : State -> Op -> Response -> Option State`) such as `Styx.Allocator` or streaming parsers, where multiple outputs are valid while invariants hold.

You can attach `@[cpp_range(lo, hi)]` from `Styx/Range.lean` to structure fields to bound generated integer values and `List`, `Array`, or `ByteArray` lengths. For a constructor argument, write `cpp_range Op.ctor field (lo, hi)`.

Use `cpp_weight Op.ctor n` to run an action more often, and `cpp_favor Op.ctor field [v, ...]` to try exact values such as a limit and one past it. When the documentation does not say what a step does, mark it with `SpecSilent`, and `styx` lists differences there without failing the check.

## Starting a new spec

`styx new parser <Name> --dir DIR` and `styx new machine <Name> --dir DIR` write a spec and an adapter that pass `styx check` as written. Replace the placeholder model and adapter body with the real ones.

A parser spec built on `Styx/Parser.lean` supplies these parts:

- `render`: builds a well-formed message from generated fields.
- `dict` and `List Edit`: grammar-aware mutations. Each `Edit` inserts, replaces, deletes, or duplicates bytes at an `Anchor` (line start, line end, `:`, `;`, `=`, whitespace, digit) using a `Tok` (CR, LF, NUL, a dictionary word, a 20-digit number, and so on).
- `Rules`: a strict reference decoder from RFC grammar, an optional lenient decoder, and `mayReject`. `Parser.spec` turns them into a `RelationalSpec` with the proofs done.
- `#guard` golden examples copied from the RFC, so a wrong reference decoder fails at build time before it is used as an oracle.

The adapter reports `Reply.result status payload rest` and can feed input in pieces with `styx::feed::pieces` from `cpp/styx_feed.hpp`. `examples/chunked/` is an RFC 9112 chunked decoder written this way.

## How `styx check` works

Every `styx check` run executes four gates in order and stops at the first failure:

1. **Spec proof and audit.** `lake build` proves your Lean 4 invariants. `Styx.Audit` rejects `sorryAx`, `partial`, `unsafe`, `opaque`, and noncomputable definitions.
2. **Contract compile.** `clang++ -std=c++23 -Wall -Wextra -Werror` checks your C++23 type against the generated contract header and its `Implementation` concept.
3. **Safe-subset lint.** `clang-tidy` checks your implementation header against `.clang-tidy` to block raw owning pointers, C-style casts, and unchecked narrowing conversions.
4. **Hybrid fuzzing, sanitizers, and shrinking.** The default `hybrid` backend runs a seeded PRNG with a per-trace `ValuePool` followed by coverage-guided `libFuzzer` over a transactional 8-function C ABI. It calls optional white-box `bool check_invariants() const` methods, enforces zero hot-path heap allocations under `--forbid-allocs`, links prebuilt third-party libraries via `--link FILE|FLAG`, and shrinks failures with structural shrinking (`Candidates<T>`) before byte-level delta debugging (`ddmin`). Crashes run on a 1 MiB alternate signal stack so implementation segfaults produce shrunk traces and Lean oracle crashes report exit code 80.

Add `--keep-going N` to collect up to N groups of failures in one run. A group holds the failures that end in the same action with the same wrong fields. One group can still hide two bugs, so `styx` lists every distinct minimal trace in the group, not only the one it explains. Rerun after each fix, because two such bugs can shrink to the same trace.

## Concurrent checking

Pass `--threads N` to `styx check` to test a concurrent C++ implementation against an existing sequential `StateMachineSpec` or `RelationalSpec`. You do not need to change the specification.

Gate 4 runs two passes:

1. **ThreadSanitizer pass.** `styx` compiles the driver with `-fsanitize=thread` to catch data races, including missing acquire and release synchronization on non-atomic payloads.
2. **AddressSanitizer and UndefinedBehaviorSanitizer pass.** `styx` compiles a second driver with `-fsanitize=address,undefined` to catch memory errors, undefined behavior, quiescent `check_invariants()` failures, and hot-path heap allocations under `--forbid-allocs`.

Worker threads execute short bursts separated by a spin barrier. By default, `--sched portfolio` mixes PCT-style randomized priority scheduling (`pct`), priority-guided delay fuzzing, and raw contention (`contention`) across bursts; pass `--pct-depth K` (default `3`) to bound priority change points per burst. Implementations can optionally include `cpp/styx_sched.hpp` (zero Lean dependencies) and call `styx::sched::preempt_point()` at internal interleaving points. A per-burst deadlock watchdog monitors worker progress and exits with code `6` if a burst stalls past `--deadlock-timeout MS` (default `500`), shrinking deadlocks, livelocks, and blocking calls out of process.

Each thread timestamps every call with `std::chrono::steady_clock` so the recorder adds no synchronization edges. After a burst completes, the main thread sends the recorded history and quiescent `observe()` snapshots to `Styx/Linearize.lean` over `styx_oracle_linearize`. The checker runs a bounded Wing, Gong, and Lowe search to verify that every operation appears to take effect atomically between its invocation and return. `checkHistory_sound` and `checkHistoryRelational_sound` prove witness soundness in Lean 4. If a specification's `State` lacks `BEq` or `Hashable`, `styx` warns upfront that linearizability search is unmemoized or uses a weak `observe()` hash, and step-budget exhaustion (`exit 7`) reports the deepest valid prefix and memoization status.

If a data structure restricts which threads may call each operation, define `static bool allows_op(std::size_t tid, std::size_t num_threads, const spec::Op&)` on the adapter. For example, `cpp/upstream/spsc_queue_adapter.hpp` pins producer operations to thread 0 and consumer operations to thread 1.

When a concurrent pass fails, `styx` shrinks the failing workload in `failure.work.min` to minimal operations and threads. For linearizability failures, `styx-codegen --explain-history` prints a per-thread timeline, the longest valid prefix, and the operations that blocked linearization.

## Comparing two implementations

`styx check --impl-b <header>` runs two implementations of the same specification against each other, not just each against the Lean model. Both implementations see the same generated inputs. `styx` reports the first input where their responses differ, then replays that input through the Lean specification to say which implementation is correct.

This finds version regressions and parser differences that checking against the model alone misses. A change that one version accepts and a later version rejects is hidden when each version is checked against the model, because the two versions share many quirks that both deviate on. Comparing the two versions directly shows only the inputs where they disagree, which is also how a front-end and back-end parser desynchronize. Each difference is shrunk to a minimal trace. `--keep-going N` reports up to N differences in one run, one per class (the pair of response shapes at the first differing step). `--known DIR` skips classes and failures you have already triaged, for example a copy of an earlier `<work>/distinct/`. `--spec-breaks` skips differences the spec allows on both sides, such as two allowed ways of handling invalid input, so only differences where at least one side breaks the spec are reported.

## Evidence so far

### Real C and C++ codebases

Running `styx` against five open-source targets shows where a proven oracle beats crash-only fuzzers and where it adds less value:

- **`cpp-httplib` historical replay.** Across `ChunkedDecoder` and `FormDataParser` written as `RelationalSpec` models, `styx` caught 4 of 4 past non-crashing framing, request-smuggling, and multipart bugs (`87d62db`, `#2585`, `#2159`, and `#2557`) within 22 traces and shrank each to 1 operation. Bug `#2557` stayed live for 14 months, including over 2 months under `cpp-httplib`'s crash-only OSS-Fuzz target, because accepting or splitting framing incorrectly never crashes.
- **`CRoaring` historical replay and audit.** On 32-bit historical commits, `styx` caught 4 of 8 targeted past bugs (`#933`, `#928`, `#889`, and `#944`) and wired `roaring_bitmap_internal_validate` directly into `check_invariants()`. Over 1.2M PRNG traces and 2M `libFuzzer` runs on `master` found no new bugs, because `CRoaring` already ships a `std::set` checker and runs on OSS-Fuzz.
- **`llhttp` historical replay and version diff.** Written as a `RelationalSpec` HTTP/1.1 request model from RFC 9112, `styx` replayed past request-smuggling fixes and caught each within a handful of traces: the `Content-Length` trailing-space bug (CVE-2021-22959), the bare-LF chunk extension (CVE-2021-22960), and the bare-CR header line ending (CVE-2023-30589). Comparing llhttp 6.0.9 against 6.0.10 with `--impl-b` isolated a single-version fix that checking each version against the model could not, because both versions share many lenient behaviors.
- **`aklomp/base64` SIMD audit.** Running all codec configurations under UBSan caught signed-shift undefined behavior (`1 << 31` in `lib/codec_choose.c`) on the first auto-detected AVX-512 trace. The fix is submitted upstream as [aklomp/base64#182](https://github.com/aklomp/base64/pull/182).
- **`rigtorp/SPSCQueue`, `rigtorp/MPMCQueue`, and `cameron314/readerwriterqueue` concurrent checks.** Unmodified `rigtorp/SPSCQueue`, `rigtorp/MPMCQueue` (SPSC mode with `--forbid-allocs`), and `cameron314/readerwriterqueue` (multi-block SPSC) pass dual ThreadSanitizer and AddressSanitizer+UndefinedBehaviorSanitizer linearizability checks. Under 4-thread MPMC contention, `styx` catches and shrinks unmodified `rigtorp/MPMCQueue`'s Vyukov non-linearizability (`tryPush -> true` followed in real time by `tryPop -> none`), catches and shrinks a blocking `MPMCQueue::pop()` deadlock to 1 operation (`exit 6`), and catches a multi-consumer SPSC-misuse data race in `cameron314/readerwriterqueue` (`exit 76`). On `cpp/testdata/concurrent/pct_race_queue.hpp`, `--sched pct` and `--sched portfolio` reliably catch and shrink a TSan-clean ABA wrap-around race that raw contention misses.

### AI agent loop

In a 3-tier blind-versus-`styx` benchmark on `MatchingV2` (18 clean trials across Frontier, Flash, and Flash Lite, each judged at 200,000 PRNG traces and 100,000 `libFuzzer` runs):

- Frontier with `styx` cut median wall time from 287 seconds to 95 seconds, a 3.0x speedup, and cut median output tokens from 43,768 to 11,279.
- Flash with `styx` matched Frontier blind on all four gates in 65 seconds and 12,144 output tokens. Flash Lite with `styx` passed 3 of 3 clean trials in 56 seconds and 12,923 output tokens.
- On that standard-library task, all three tiers already passed behavioral fuzzing blind once one `clang-tidy` warning in Flash Lite was silenced. Behavioral accuracy gains appear when the C++ implementation diverges sharply from the simple specification, such as zero-allocation intrusive data structures or streaming parsers.

## Quick start

Build and run the full test suite in Docker. The `asan` target runs the same tests with the tools built under AddressSanitizer and UndefinedBehaviorSanitizer:

```sh
docker build --target runtime -t styx:ci .
docker build --target asan .
docker build --target cli -t styx:cli .
```

Run `styx check` from the CLI image on the bundled example:

```sh
docker run --rm styx:cli check Tally.spec \
  --spec-root /home/styx/src/examples/tally --impl /home/styx/src/examples/tally/tally.hpp --type example::Tally \
  --work /tmp/styx
```

To check your own code, mount it with `-v "$PWD:/work:ro"` and pass `--spec-root /work/<dir>` and `--impl /work/<header>`. Keep `--work` on a writable path such as `/tmp/styx`.

Check an in-tree specification, a concurrent queue, an out-of-tree specification, or a wrapper around C code:

```sh
./build/styx check Styx.Allocator.spec --impl cpp/allocator.hpp --type styx::allocator::Allocator --forbid-allocs
./build/styx check Styx.Upstream.SpscQueue.spec --impl cpp/upstream/spsc_queue_adapter.hpp --type styx::upstream::spsc_queue::Adapter -I build/upstream/include --threads 2
./build/styx check Tally.spec --spec-root examples/tally --impl examples/tally/tally.hpp --type example::Tally
./build/styx check Tally.spec --spec-root examples/tally --impl examples/tally/tally_linked.hpp --type example::LinkedTally --source examples/tally/tally_c.c
```

Add `--adapter` when the header only connects existing code to a spec: it relaxes the style part of the lint. Use `--stdlib libstdc++` for code that needs the GNU C++ library.

## Repository layout

The repository has the following layout:

- `Styx/` holds the core Lean 4 library (`Spec.lean`, `WireCodec.lean`, `Deriving.lean`, `Range.lean`, `Parser.lean`, `Audit.lean`, `Oracle.lean`, `Linearize.lean`, `Explain.lean`) and built-in specifications (`RingBuffer`, `OrderBook`, `Allocator`, `Inbox`, and `Upstream`).
- `StyxCodegen/` holds the Lean 4 code generator (`Main.lean`) and C++ wire runtime (`runtime.hpp`).
- `ffi/` holds the Lean runtime bridge (`styx_ffi_bridge.c`) and transactional handle table (`styx_oracle.c`).
- `cpp/` holds the `styx` CLI (`styx_cli.cpp`), differential runner and shrinker (`styx_check.hpp`, `styx_concurrent.hpp`), and reference C++23 implementations.
- `examples/tally/` holds a minimal out-of-tree specification, C++23 implementation, and C link example.
- `examples/chunked/` holds a parser spec built on `Styx.Parser` and a C++23 chunked decoder.
- `templates/` holds the files that `styx new` copies.
- `SPEC.md` defines the wire format, type table, C ABI, and verification gates.
- `VISION.md` states the target audience, 3-month goals, and roadmap.
- `SECURITY.md` explains how to report a vulnerability.
- `AGENTS.md` lists project constraints and completed milestones (`M0` through `M7`).

## Scope

`styx` checks sequential correctness, concurrent linearizability, ThreadSanitizer data races, white-box representation invariants, and hot-path heap allocations. ThreadSanitizer catches missing acquire and release synchronization around non-atomic memory. Exhaustive weak-memory model checking for pure-atomic code and runtime latency guarantees are out of scope.
