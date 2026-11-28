# PE32 hostile target enumeration and probe scheduling

Enable the stage with `MNM_HOSTILE_TARGET_PROBES=1` in a resident native-rendered
No-CD campaign with full RTS controls. `MNM_HOSTILE_TARGET_PROBES_OBSERVE=1`
records target selections, probe grants, budget yields, candidate handoffs,
discarded targets and forwards on normal shutdown.

The guard checks the original kind 6 next slot `0x5c5974` for `0x431ce0`
and the regional search exit at `0x43233f`. Admitted count-mode calls
come from living hostile singleton sources. The PE32 scheduler advances the
prepared child cursor in order, skips inactive physical targets, and uses the
original eligibility, deadline and early-yield behavior. Each member probe
starts with twenty work units. The scheduler converts grants and refunds using
the original x87 instructions and carries the engine's search containers,
member cursor and remaining budget across slices.

Each probe uses the engine's existing regional search at `0x431f69`. The
scheduler records the resulting travel and danger using the same engine
queries, then enters the existing candidate completion boundary at
`0x432535`. The candidate completion and feature hooks can run in the same
session. Calls outside admission continue through the original next method.
[Original probe contract](owner-grouped-planner.md)

The [isolated comparison](hostile-target-probes-pe32-compare.json) matched
512 sweeps across 1,838 evaluator slices. It covered inactive physical
targets, missing regions, unreachable goals, resumed searches, deadlines,
budget exhaustion and unsupported-call forwarding. The fixture uses the
original regional search, a supplied allocator and a supplied candidate
endpoint. Its state comparison excludes original unused stack words copied
into search records and path rows.

The [live replay](hostile-target-probes-pe32-live.json) used the original
selector together with the native candidate, feature, preparation, grouping,
winner-save and active-task replacement hooks.
The Griffin replay recorded 15 native target selections, 36 probe grants,
21 budget yields, 8 candidate handoffs, 7 discarded targets and 1348
forwarded calls over 579 World updates, followed by normal shutdown.
Grouped sources, time budgets, campaign-wide equivalence and performance
remain outside the validated scope.

[Combined comparison](hostile-target-probes-pe32-combined-compare.json)
matched the feature comparison on all 512 sweeps and 1,838 slices.
[Combined replay](hostile-target-probes-pe32-combined-live.json) used the same
PE32 controls DLL as the feature replay. The pacer opt-in was disabled.
The combined Griffin replay recorded 15 native target selections, 36
probe grants, 21 budget yields, 8 candidate handoffs, 7 discarded targets
and 1346 forwarded calls over 577 World updates, followed by normal
shutdown.
