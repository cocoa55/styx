# styx — Agent Rules

See `VISION.md` for goals and roadmap; pick from it once all milestones are checked.

## Hard Constraints (Irreducible)
- **Zero Lean in production C++23.** Lean 4 exists only at build/test time.
- **Never weaken a spec or test to pass.** No `sorry`, `partial`, or `unsafe` in specs.
- **Prefer code, types, lints, and tests over prose.** Do not add docs that restate code or rules that a linter/test can enforce.
- **Scope:** Single-threaded and concurrent linearizability + TSan/ASan/UBSan correctness (no exhaustive weak-memory RC11 SMC or latency guarantees yet).

## Milestones (Pick Next Unchecked)
- [x] **M0:** Lean 4 -> C shared lib (`styx_ffi_bridge.c`) called from C++23 `main.cpp`.
- [x] **M1:** `StateMachineSpec` + `deriving WireCodec` + `Lean.collectAxioms` audit + `RingBuffer.lean` spec.
- [x] **M2:** `styx-codegen` emitting `<name>_contract.hpp` + `<name>_harness.hpp` + golden wire-conformance & AST mutation tests.
- [x] **M3:** `styx check` CLI (PRNG + `libFuzzer` backends, ASan/UBSan `-fno-sanitize-recover=all`, 4-phase out-of-process shrinker).
- [x] **M4:** Flagship `OrderBook` spec + C++23 implementation.
- [x] **M5:** `String`/`ByteArray`/`List`/`Array` codecs with proved round-trip law, out-of-tree spec modules, `@[cpp_range]` config bounds.
- [x] **M6:** `RelationalSpec` checker oracle (`Allocator`), default `hybrid` PRNG + `libFuzzer`, white-box `check_invariants()`, and `--forbid-allocs`.
- [x] **M7:** Concurrent linearizability checking (`--threads N`, Lean-native frontier WGL `Styx/Linearize.lean` with proved witness soundness, dual TSan + ASan/UBSan passes, concurrent 4-phase shrinker, `--explain-history` timeline).
- [x] **M8:** Concurrent hang and schedule coverage (deadlock watchdog exit 6, PCT `--sched` with shrinkable change points, unknown verdict exit 7 with memoization diagnostics, unmodified `MPMCQueue` and `readerwriterqueue` checks).
