# Historical and one-off campaign tests

Place **new** campaign-specific verification scripts and one-off capture
regression harnesses here (grouped by subsystem or campaign) rather than at the
top level of `tests/`. Keep reusable native unit/integration tests and CI
tooling guards in clean subsystem directories or alongside existing test suites.

Existing flat test files under `tests/` remain at their historical paths while
exact-path-pinned by `research/runtime/coverage/register.json` or
`change_scope_index`. Run `python3 -B tools/layout-inventory.py` (or
`make layout-inventory`) to see current pinning counts and migration readiness.
