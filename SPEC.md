# styx v1.0 — Hardened Spec

## 1. Lean 4 Spec (`StateMachineSpec`)
```lean
structure StateMachineSpec (Config State Op Response Observable InitErr : Type)
    [WireCodec Config] [WireCodec Op] [WireCodec Response]
    [WireCodec Observable] [WireCodec InitErr] where
  init      : Config → Except InitErr State
  step      : State → Op → State × Response
  observe   : State → Observable
  Invariant : State → Prop
  inv_init  : ∀ c s, init c = .ok s → Invariant s
  inv_step  : ∀ s op, Invariant s → Invariant (step s op).1
  init_ok   : ∃ c s, init c = .ok s
```
- `RelationalSpec` replaces `step : State → Op → State × Response` with `check : State → Op → Response → Option State` (and `inv_check`) for non-deterministic or certifying algorithms (e.g., allocators, graph algorithms, solvers). `Oracle.step` decodes `Op ++ Response` and returns `#[1]` on acceptance or `#[0]` on rejection without mutating state.
- `deriving WireCodec` synthesizes Lean codecs at elaboration time (zero circular `lake` builds) + round-trip law `∀ x rest, decode (encode x ++ rest) = .ok (x, rest)`, a field of the class, so every codec carries its proof.
- `attribute [cpp_range(min, max)] S.field` bounds a fixed-width integer field of structure `S` (fields cannot carry attributes directly). The C++ generator draws that field from `[min, max]` (endpoints weighted), golden samples stay in range, and the shrinker rejects out-of-range candidates. The Lean spec still decides every value it decodes. On a `List`/`Array`/`ByteArray` field, `cpp_range(min, max)` bounds its length instead. For a constructor argument, write `cpp_range Op.ctor field (min, max)` after the inductive; it takes the same types and bounds.
- `cpp_weight Op.ctor n` (`1` to `1000`, default `1`) makes the generator draw a constructor `n` times as often as one with weight `1`. `cpp_favor Op.ctor field [v, ...]` (or `cpp_favor S field [...]`) draws one of the listed integers a quarter of the time; use it for exact limits and one past them. Both change only which traces run, never what the spec accepts. A spec without them generates the same traces as before.
- **Where the docs are silent:** declare `instance : SpecSilent State Op := ⟨fun s op => ...⟩` to mark the steps whose result in the spec is a guess. A difference at such a step is not a failure: styx counts it, shrinks one trace per class, and lists it. The trace stops at that step, because the two states can differ after it. If the outputs agree at a silent step, the trace goes on, and a later documented difference is a failure. Crashes, sanitizer reports, invariants, and allocation failures still fail, and so does a documented difference that styx meets while shrinking. The libFuzzer pass skips such differences without listing them, and `--threads` and `--impl-b` ignore `SpecSilent`.
- Checked integer ops (`Styx.checkedAdd`/`Sub`/`Mul`) for specs that reject overflow; raw `Int64` wraps.

## 2. Type & Little-Endian Wire Table
All C++ codecs use `std::memcpy` / byte shifts (no pointer casts).
- `Unit` → `void` (0 bytes, inside `std::expected<void, E>`)
- `Bool` → `bool` (1 byte `0x00`/`0x01`)
- `UInt8`..`UInt64` / `Int8`..`Int64` → fixed-width LE (`Nat`/`Int` rejected at boundary)
- `Float` → `double` (IEEE-754 LE; canonical NaN `0x7ff8000000000000ULL`; `-0.0 == +0.0`)
- `String` → `std::string` (`ByteArray` encoding of its UTF-8 bytes; decode rejects invalid UTF-8)
- `ByteArray` → `std::vector<std::uint8_t>` (same encoding as `List UInt8`)
- `Option T` → `std::optional<T>` (1-byte tag + payload)
- `Except E T` → `[[nodiscard]] std::expected<T, E>` (1-byte tag + payload)
- Nullary `inductive` → `enum class : std::uint8_t`
- `structure` → aggregate `struct` (`operator==` defaulted)
- Payload `inductive` → `std::variant<...>` (1-byte tag + payload)
- `Array T` / `List T` → `std::vector<T>` (`u32` count + elements; a count of `0xFFFFFFFF` means a full chunk followed by another count, so the round-trip law holds at every length; codegen rejects element types that encode to zero bytes)

## 3. Codegen (`styx-codegen`)
Imports compiled `.olean` and emits **only** C++23:
- `<name>_contract.hpp`: types + `concept` requiring `std::movable<T>`, split `requires(T&, const T&)`, strict `std::same_as` returns.
- `<name>_harness.hpp`: self-contained `styx::ByteCursor` (no `FuzzedDataProvider`), `decode_trace`, `execute_trace`, golden wire tests, and AST-driven structural mutation tests.
- Trace bytes: `Config` then `Op`s to end of input. Transcript: `0x00 Observable (Response Observable)*`, or `0x01 InitErr`; Lean's `StateMachineSpec.transcript` is the reference.

## 4. Transactional 8-Function C ABI (`styx_ffi_bridge.c`)
```c
typedef int32_t styx_status;  /* STYX_INIT_REJECTED = 1, STYX_OK = 0, STYX_ERR_HANDLE = -1,
                                 STYX_ERR_DECODE = -2, STYX_ERR_BUF_TOO_SMALL = -3, STYX_ERR_INTERNAL = -4 */
void    styx_oracle_runtime_init(void);
styx_status styx_oracle_init(const uint8_t* cfg, size_t len, uint64_t* out_handle);
styx_status styx_oracle_step(uint64_t h, const uint8_t* op, size_t len, uint8_t* out, size_t* out_len);
styx_status styx_oracle_observe(uint64_t h, uint8_t* out, size_t* out_len);
styx_status styx_oracle_silent(uint64_t h, const uint8_t* op, size_t len, int32_t* out);
styx_status styx_oracle_input(const uint8_t* op, size_t len, uint8_t* out, size_t* out_len);
styx_status styx_oracle_linearize(const uint8_t* hist, size_t len, uint64_t max_steps, uint8_t* out, size_t* out_len);
void    styx_oracle_free(uint64_t h);
```
- Init sequence: `lean_initialize_runtime_module()` → `runtime_initialize_<pkg>_<Entry>(1)` (as of Lean 4.36: no world arg, symbol is package-prefixed; spec modules are Lean `module`s that `meta import` the deriving handler, so the runtime initializer never pulls in the Lean compiler) → `lean_io_mark_end_initialization()`.
- `init` returns `STYX_INIT_REJECTED` with a live handle when the spec's `init` returns `.error`; `observe` on it yields the encoded `InitErr`, and `step` returns `STYX_ERR_HANDLE`. Handles carry a generation, so stale handles fail with `STYX_ERR_HANDLE`.
- Transactional `step`: serialize response and verify `encoded.size <= *out_len` **before** mutating the free-list handle table.
- `silent` writes `1` when `SpecSilent` marks `op` in the current state, else `0`.
- `input` is stateless. It returns the bytes of `SpecInput.input op`, or `STYX_ERR_DECODE` when the spec has no `SpecInput Op` instance.
- Single-threaded per process (multi-core via `-jobs=N`), with a mutex at the ABI boundary as defense-in-depth.

## 5. Four Gates & 4-Phase Shrinker
1. **Spec Proof + Audit:** `lake build` + `Lean.collectAxioms` (ban `sorryAx`) + `ConstantInfo` check (ban `partial`/`unsafe`).
2. **Contract Compile:** `clang++ -std=c++23 -Wall -Wextra -Werror`.
3. **Safe-Subset Lint:** `clang-tidy` (no raw owning pointers, C-style casts, narrowing).
4. **Diff Fuzz + Sanitizers:** Default `hybrid` backend (PRNG `--runs` followed by `libFuzzer` `--fuzz-runs`, falling back to `prng` if no fuzzer runtime exists), with `-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer`, `UBSAN_OPTIONS=halt_on_error=1:abort_on_error=0:exitcode=78`, `ASAN_OPTIONS=detect_leaks=0:alloc_dealloc_mismatch=0:abort_on_error=0:exitcode=77`. Drivers build with `_LIBCPP_HARDENING_MODE_EXTENSIVE`. Optional white-box `bool check_invariants() const` (exit 4) and `--forbid-allocs` via ASan malloc hooks during `step`/`observe` (exit 5). An uncaught exception, `abort`, or libc++ hardening trap exits 79.
- **Shrinker (in-process for exits 1/4/5, `--replay-trace` for exits 77/78/79):** (1) truncate at `divergence_step` → (2) binary-search `Config` → (3) `ddmin` over `ops` → (4) shrink `Op` payloads. Inside an `Op`, the shrinker also tries each earlier constructor of the same type with the fields that fit, so list the simplest constructor first.
- The minimal trace is printed op by op, spec vs implementation, by `styx-codegen --explain <spec> <trace> [impl-transcript]` (needs `Repr` on the spec's wire types).
- **Failure class:** every failure of the check, invariant, or allocation guard has a class: the last action, and each response or `observe` field that differs with the shape of both values (`next: observe.state (spec playing, impl stopped)`). Integers are not part of the class. The shrinker keeps a candidate only if its class is unchanged, so a failure does not shrink into one of another class. Sanitizer reports and crashes have no class: their shrinker compares only the exit code.
- **Several failures:** `--keep-going N` (PRNG and hybrid backends) runs the whole `--runs` budget in one pass, shrinks every failing trace, and groups the minimal traces by class. It stops early once it has N groups. Each sanitizer report, crash, or oracle error is its own group and starts a new pass with a new seed, up to 4N extra passes. For each group, styx explains the shortest trace and lists the other minimal traces, those with a new set of actions first, because one group can hold two bugs. Two bugs with the same class or exit code can still shrink to the same trace, so rerun after each fix. A class that only a shrink candidate reached is not counted as a group: styx lists it after the summary and keeps its trace, unshrunk, in `<work>/distinct/side-K.trace`. If a shrink candidate crashes, the smallest trace so far is kept beside the crash. The summary says when the search is incomplete. All minimal traces are written to `<work>/distinct/K.trace.min` and listed with hit counts in `<work>/distinct/groups.txt`.
- **Known deviations:** `--known DIR` (repeatable) skips failures already triaged. In spec mode, `DIR/*.trace.min` joins `STYX_KNOWN`. In diff mode, each `DIR/*.trace` or `*.trace.min` is replayed through both drivers and its divergence class is skipped. Copy a `<work>/distinct/` directory to keep its results as known. With `--known`, the hybrid backend skips its libFuzzer pass. In diff mode, crashes are always reported, and traces where both implementations fail the check are printed as a warning without failing the gate.

- **Cross-impl differential:** `--impl-b HDR [--type-b T] [--include-b DIR]... [--link-b FILE]...` runs two implementations of the same spec against each other. Generation is seeded and spec-driven, so both drivers see identical traces; styx records each driver's per-step response hashes and shape hashes (the response re-encoded with every list or string reduced to an empty/non-empty flag), and reports the first trace where the two disagree (or where one stops early, which flags a crash). The spec is the tiebreaker: styx replays that trace through the Lean oracle for each side and prints which implementation matches the spec and which breaks it, then `--explain`s both. A single-version regression hides in impl-vs-spec mode behind every deviation the two versions share; this mode surfaces only the bytes where they differ. The divergence class is the pair of shape hashes at the first step where the two transcripts differ. `driver --diff-shrink TRACE OTHER OUT` shrinks a diverging trace while that class and both sides' spec verdicts hold. `--keep-going N` reports up to N distinct classes under `<work>/distinct/`, instead of stopping at the first. `--spec-breaks` records both sides' verdicts and skips every divergent trace where both match the spec, before classes are counted, then prints how many it skipped.
- **Parser specs:** `Styx/Stream.lean` gives `Verdict` (`strict`, `lenient` for RFC MAY/SHOULD choices, `invalid`) and `StreamRules Item Out`. `StreamRules.accepts` checks a parser's outputs for a stream of items. Strict items must match `exact`. Lenient items may be rejected, or accepted if `loose` holds. The parser must stop at or before the first invalid item, and must produce nothing after an item that `closes` the stream. With `mayRejectValid := false`, rejecting a strict item is also a failure.
- **Single-message parser specs:** `Styx/Parser.lean` gives `Parser.spec input rules` for a decoder that reads one message from a byte string and answers `Reply.result status payload rest`. `Rules.allows` accepts `done` only when payload and rest equal the `strict` or `lenient` reference outcome, `incomplete` only when a reference says `incomplete`, and `failed` when a reference says `bad` or `mayReject` is set. Use `StreamRules` when the input is a sequence of independently judged items; use `Parser.Rules` when the question is where one message ends.
- `--explain` prints byte lists of 3 or more values that contain a letter and only text bytes as escaped strings (`\"GET /a\\r\\n\"`).
- **Concurrent linearizability (`--threads N`):** Runs the same sequential `StateMachineSpec` or `RelationalSpec` across `N` worker threads using a persistent thread pool, header-only TSan-safe spin barrier, monotonic `steady_clock` timestamps (zero shared atomic clock synchronization), and a burst schedule chosen by `--sched portfolio|pct|contention` (default `portfolio`). `pct` runs PCT-style random priorities with `--pct-depth K` (default 3, at most 16) change points, counted over op boundaries plus `styx::sched::preempt_point()` calls (`cpp/styx_sched.hpp`, no Lean dependency) inside the implementation; `contention` runs single-wave / multi-wave jitter bursts; `portfolio` picks per run between PCT (1/2), PCT with random delays at change points (1/4) and contention (1/4). Gate 4 runs both a **TSan** binary (`-fsanitize=thread`, `exitcode=76`) and an **ASan+UBSan** binary (`--forbid-allocs`, quiescent `check_invariants()`). Role-restricted adapters (e.g. SPSC) opt in via `static bool allows_op(std::size_t tid, std::size_t num_threads, const spec::Op&)`. Post-join histories are checked inside Lean (`Styx/Linearize.lean` frontier WGL with `(pos, state)` memoization and proved `checkHistory_sound` / `decodeHistory_encodeHistory` / `decodeVerdict_encodeVerdict`). Failures shrink workloads (`failure.work.min`) and capture real failing histories (`failure.hist.min`) explained as ASCII swimlane timelines by `styx-codegen --explain-history`.
  - Exits: 1 not linearizable, 2 malformed history or oracle error, 6 deadlock or hang (no progress for `--deadlock-timeout MS`, default 500), 7 step budget (`--linearize-steps`) exhausted. Exit 6 shrinks out of process with `--hang-check-only`. If a candidate hangs while exits 1/4/5 shrink in process, the rest of that shrink runs out of process and the original exit is kept.
  - Verdict bytes from `styx_oracle_linearize`: tag `0` witness `OpRef`s, `1` `FailureDetail`, `2` `UnknownDetail` (`u64` max steps, steps executed, states visited, total ops; `Bool` state has `BEq`, `Hashable`; best prefix `OpRef`s; `Observable` at that prefix), `3` malformed-history `String`.
  - Workload file (`.work`): `u64` burst seed, `Config`, `u32` thread count (1..64), per thread `u32` count + `Op`s, then `u8` schedule mode (0 contention, 1 PCT, 2 PCT delay), `u32` count + `u8` initial priority permutation (empty or one per thread), `u32` count (at most 64) + strictly increasing `u32` change points. Files written before the schedule fields existed do not decode.
- **Spec-built input:** for a parser or codec, declare `instance : SpecInput Op := ⟨fun op => ...⟩` in the spec to build the raw input bytes from the structured op. The adapter calls `styx::<snake>::spec_input(op)` (declared in the contract, defined in the driver) to get those bytes, so it never rebuilds them, and the explanation prints them as an `input` line under each op. If the spec has no instance, the call exits 2.

## 6. Registering a Spec
A spec module `M` exposes `M.spec`. Add `styx_oracle <snake> := M.spec` (plus its import) to `Styx/Ffi.lean` and `M` to `STYX_SPECS` in `CMakeLists.txt`. A spec outside this repository needs no registration: `styx check M.spec --spec-root DIR` builds module `M` from `DIR` (a Lean `module` that imports `Styx.Spec`) in a scratch Lake workspace that requires `styx`, then generates its harness and oracle into the work dir. Third-party headers go in with `styx check -I DIR` (passed as `-isystem`, so gate 3 lints only the adapter), and prebuilt third-party code with `--link FILE|FLAG` (appended to the driver and fuzzer link lines; build it with `-fsanitize=address,undefined` so the sanitizers see it).
