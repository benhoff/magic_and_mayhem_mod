# PE32 chosen-task installation

Set `MNM_HOSTILE_TASK_INSTALL=1` in the resident native-rendered No-CD
campaign with full RTS controls. Set `MNM_HOSTILE_TASK_INSTALL_OBSERVE=1`
to collect the kind 6, fallback kind 0, forwarded-call and empty-factory
counts in `hostile-task-install.bin` at shutdown.

The verified call at `0x425b9a` in the direct-root tail of `0x423590`
normally enters `0x4289e0`. In count mode the PE32 path accepts a chosen
kind 6 evaluator or kind 0 fallback for an unbound living hostile singleton.
The engine handles any previous task's retirement before the call.

The chosen evaluator becomes the active task. The installer writes the
source backlink before registering the task by serial, calls the original
duration method, and writes the active clock, score, flags and x87 owner
baseline. The original kind 6 duration method registers the saved features
for training. The installer advances the serial before calling the original
factory and publishes the returned evaluator in the selected slot. An empty
factory result leaves the chosen task registered, as in the original call.

Other task kinds and sources outside the guard use the original installer.
Grouped and specialist call sites use the engine's original dispatch.
[Original ownership contract](owner-source-vector-20261023.md)

The [isolated comparison](hostile-task-install-pe32-compare.json) matched
1,024 calls. The original map, owner lookup, duration routines and factories
ran in both arms. The supplied training callback and allocator observed the
publication order. The comparison normalizes only the known undefined
allocator tags in fresh evaluator objects and checks allocation refusal,
clock and serial wrap, existing map entries, and owner baselines.

The [live replay](hostile-task-install-pe32-live.json) exercised the
installer with the native candidate, feature, preparation, grouping, winner,
replacement and target-probe stages enabled.
The Griffin replay recorded kind 6 installations in 1 calls, kind 0
installations in 0 calls and 55 forwards over 574 World updates. The game
shut down normally.
Broader campaign equivalence and performance remain open.
