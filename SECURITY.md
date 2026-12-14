# Security policy

## Supported versions

Only the latest release and the `main` branch get security fixes.

## Report a vulnerability

Do not open a public issue for a security problem.

Report it privately through GitHub: open the repository's **Security** tab and select **Report a vulnerability**. Include:

- the `styx` version or commit,
- the command you ran and its full output,
- the smallest spec, implementation header, or trace that shows the problem.

You get a first answer within 7 days. A fix and an advisory follow when the report is confirmed.

## Scope

`styx check` compiles and runs the specs, implementation headers, and `--link` files that you give it, with your user's permissions. Treat these inputs as code. A report that `styx check` runs code from an input you supplied is not a vulnerability.

In scope:

- memory-safety bugs in the `styx` CLI, the FFI bridge (`ffi/`), or the generated harness,
- a spec that passes the gate 1 audit while it contains `sorry`, `partial`, `unsafe`, or other forbidden axioms,
- problems in the published container image or the release workflow.

Bugs that `styx` finds in third-party code belong to that project. Report them to its maintainers through their own security process.
