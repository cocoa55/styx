# styx Vision

> Our agents' C++ only needs review for intent, not correctness. styx already proved it does what the spec says.

**For:** teams using AI agents to write performance-critical C++. Secondary: OSS maintainers, infra teams, trading firms.

**Scope:** C++ today, no hard limits. Big wins in other directions are welcome.

## 3-month goals
1. 3+ styx-found bug fixes merged in well-known, strict OSS projects.
2. A public, repeatable benchmark of agents with vs without styx (bugs shipped, time, cost; frontier and cheaper models).
3. One real codebase where a short spec replaces hand-written tests and catches more.

## Where styx wins
- Fast agent loop with a prebuilt oracle.
- Catching spec misreadings an agent's own test model would share.
- Optimized or stateful rewrites, cheaper models, living team-owned specs.

**Not yet:** clear greenfield specs given to frontier models.

## Roadmap (in order)
1. Smarter input generation: value distributions, dictionaries/grammars, bounds on op arguments. (1, 3)
2. Easier adapters: extra C sources, immovable types, clear oracle-crash reports. (1, 3)
3. Export a shrunk failure as a standalone upstream-style test. (1)
4. Benchmark harness with vague or easy-to-misread tasks. (2)
5. Spec-as-test-suite case study on one real codebase. (3)
6. Faster loop: prebuilt oracles, incremental rebuilds. (2, 3)
