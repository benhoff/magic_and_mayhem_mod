# Historical and one-off campaign tools

Place **new** single-purpose investigation scripts, campaign runners, one-off
analyzers, and ad-hoc verification helpers here (grouped by topic or dated
campaign subdirectory) rather than at the top level of `tools/`.

Already-archived historical flat probes live by subsystem under
`tools/archive/{rendering,gameplay,world,audio,hosting,tooling,misc}/`, mapped
losslessly via `research/runtime/coverage/path-aliases.json`. Run
`python3 -B tools/layout-inventory.py` (or `make layout-inventory`) to inspect
current active vs. archived counts, and `python3 -B tools/archive-tools-tests.py`
to preview archiving additional unreachable one-off probes.
