# Historical and one-off campaign tools

Place **new** single-purpose investigation scripts, campaign runners, one-off
analyzers, and ad-hoc verification helpers here (grouped by topic or dated
campaign subdirectory) rather than at the top level of `tools/`.

Existing flat campaign scripts under `tools/` remain at their historical paths
while referenced by `research/runtime/coverage/register.json` or
`change_scope_index`. Run `python3 -B tools/layout-inventory.py` (or
`make layout-inventory`) to inspect which flat files become unpinned after
evidence retirement and are safe to relocate here.
