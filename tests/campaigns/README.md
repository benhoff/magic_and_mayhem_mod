# Historical and one-off campaign tests

Place **new** campaign-specific verification scripts and one-off capture
regression harnesses here (grouped by subsystem or campaign) rather than at the
top level of `tests/`. Keep reusable native unit/integration tests and CI
tooling guards in clean subsystem directories or alongside existing test suites.

Already-archived historical flat tests live by subsystem under
`tests/archive/{rendering,gameplay,world,audio,hosting,tooling,misc}/`, mapped
losslessly via `research/runtime/coverage/path-aliases.json`. Run
`python3 -B tools/layout-inventory.py` (or `make layout-inventory`) to inspect
current active vs. archived counts, and `python3 -B tools/archive-tools-tests.py`
to preview archiving additional unreachable one-off probes.
