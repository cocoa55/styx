# styx Vision

This is the shared direction for everyone working on styx, people and agents alike. `SPEC.md` says how styx works. `AGENTS.md` lists the hard rules. This file says who styx is for, what success looks like, and what to build next.

## In one line

> Our agents' C++ only needs review for intent, not correctness. styx already proved it does what the spec says.

## What styx is, in plain English

You describe what a piece of C++ should do in a short, precise model (a "spec"), written in Lean 4. Lean checks that the model never breaks its own rules. styx then turns the model into a reference implementation and hammers your real C++ with millions of generated operation sequences, comparing every answer against the model while memory and undefined-behavior checkers watch for crashes. When the two disagree, styx cuts the failing case down to the few steps that matter and prints them side by side.

The shipped C++ contains no Lean. Lean is only used while building and testing.

## Who it is for

**Primary:** teams that use AI agents to write performance-critical C++. The agent writes or rewrites the code, styx checks it against the spec, and a person only reviews whether the spec says the right thing.

**Secondary:** open source maintainers, infrastructure teams, and trading firms that want stronger guarantees than hand-written tests give.

## Where styx wins, and where it does not

Evidence so far, from agent experiments and runs against real open source code:

**Wins**
- **Faster agent loop when the oracle is prebuilt.** An agent with a ready spec gets a pass or a minimal failing case in seconds, instead of writing its own test model first.
- **Catches spec misreadings.** An agent that writes its own reference model tends to share its own misunderstanding. A spec written once, independently, does not. In one experiment styx caught such a misreading and shrank it to two operations.
- **Optimized and stateful rewrites.** Low-latency or cache-heavy code that must still match a simple model is where differential checking pays off most.
- **Cheaper models.** A weaker model plus a strict oracle can reach answers that would otherwise need a frontier model.
- **Living specs.** A team-owned spec stays correct as requirements change, and every future change is checked against it.

**Does not win (yet)**
- **Clear greenfield tasks given to frontier models.** When the written requirements are complete, strong models already build their own reference model and fuzz against it. In two rounds of experiments every agent was correct with or without styx, and the styx agents were slower.

## Scope

There are no hard limits on where styx can go. The focus today is single-threaded C++23, but a large improvement in another direction, such as more languages or concurrency, is welcome when it serves the goals below.

## What styx does today

- **Two kinds of spec.** `StateMachineSpec` for components with one correct answer (ring buffer, order book). `RelationalSpec` for components where many answers are valid as long as rules hold (the `Allocator` example).
- **Proof audit.** Specs must be fully proved, with no `sorry`, `partial`, `unsafe`, or similar escape hatches.
- **Generated C++ contract.** A header with the types and a C++ concept the implementation must satisfy, plus a safe-subset lint.
- **Hybrid fuzzing.** A seeded random generator that deliberately reuses values to reach deep states, followed by coverage-guided `libFuzzer`, all under AddressSanitizer and UndefinedBehaviorSanitizer.
- **White-box checks.** An implementation can expose `check_invariants()`, which styx calls after every step.
- **Allocation checks.** `--forbid-allocs` fails any heap allocation on the hot path.
- **Shrinking and explanation.** Failures are reduced with delta debugging (`ddmin`) and printed op by op, spec against implementation.
- **Real-world use.** Specs can live outside this repository (`--spec-root`), wrap third-party headers (`-I`), and bound generated values (`cpp_range`). Bundled adapters cover `SPSCQueue` and an LRU cache.

## Success in the next three months

1. **Three or more styx-found bug fixes merged** in well-known open source projects with strict review.
2. **A public, repeatable benchmark** of agents with and without styx, measuring bugs shipped, time, and cost, on both frontier and cheaper models.
3. **One real codebase where a short spec replaces hand-written tests** and catches more than they did.

## Roadmap

In priority order. Each item names the goal it serves.

1. **Smarter input generation** (goals 1, 3). Value distributions beyond a min and max, dictionaries and grammars for parsers, and bounds on operation arguments, not only structure fields. Real bugs hide in shapes random bytes rarely hit.
2. **Easier adapters for real libraries** (goals 1, 3). Compile extra C sources into the driver, support types that cannot be moved, and report crashes inside the oracle clearly.
3. **Upstream-ready output** (goal 1). Export a shrunk failure as a plain, standalone test in the target project's own style.
4. **Benchmark harness** (goal 2). A scripted, public setup with task sets where the written requirements are vague or easy to misread, running several models with and without styx, with published results.
5. **Spec as the test suite** (goal 3). Pick one real codebase, write its spec, measure it against the existing tests, and document the workflow so others can repeat it.
6. **Faster loop** (goals 2, 3). Prebuilt oracles and incremental rebuilds so an agent's check takes seconds.
