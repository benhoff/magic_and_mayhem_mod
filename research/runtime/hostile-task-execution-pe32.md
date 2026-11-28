# PE32 ordinary hostile melee task execution

Set `MNM_HOSTILE_TASK_EXECUTION=1` in a resident native-rendered No-CD
campaign with full RTS controls. The adapter checks the original
`0x5c5980` vtable slot before redirecting the kind 6 call to `0x432900`.
Set `MNM_HOSTILE_TASK_EXECUTION_OBSERVE=1` to record counts for native
bodies, grouped bodies, attacks, moves, stops, blocks, completions and
forwarded calls in `hostile-task-execution.bin` at shutdown.

The adapter admits installed count-mode tasks for living nonallied melee
sources. A source may be a singleton or a flat group whose members share
the task owner. Wizard, ranged, transformed type 18, nested, and mixed
sources use the original function.

- Charge eight units. Apply the selected risk to the engine's raw and
  net danger values. Stop the group if any member rejects that risk.
- Check owner distress and update target memory through the engine.
  Compute the spread threshold with the engine's wrapped distance and
  x87 conversion. Finish if a source is close to the center and no
  immediate target groups are active.
- Skip members with a conflicting task, busy state or dirty state. Rank
  live targets by unassigned threat divided by squared health. Preserve
  the movement, wizard, and opponent modifiers, first-in-order ties and
  the threat assigned by earlier members.
- Stop a member inside the spread threshold. Otherwise issue an attack
  on the best target, or move to the refreshed center when no target
  can be selected. The engine owns all three command endpoints.

[Original source-group comparison contract](owner-source-lifecycle.md)

The isolated i386 comparison matched 2,048 paired calls through the
actual vtable slot. It checked packed node and actor state, traversal
cursors, the budget, assigned threat, x87 state, completion, and the
arguments and order of the recorded command calls. The native branch
handled 1,472 calls, including 977 multi-member calls. It issued 1,181
attacks, 169 moves and 816 stops. The suite also exercised 576 original
fallbacks. [Comparison report](hostile-task-execution-pe32-compare.json)

A Wine fixture loaded the release controls DLL and exercised the slot
actually published by `DllMain`. It matched the original on the same
2,048 packed-state and command comparisons. The fixture and the saved
battle loaded byte-identical controls DLLs. The fixture used authored
actors, original refresh and query helpers, and command recorders.
[Wine comparison and reproduction inputs](hostile-task-execution-pe32-wine-fixture.json)

The saved Griffin battle recorded 212 original forwards over 1943 World
updates and shut down normally. The instrumented replay attributed 142
forwards to wizard-class sources. An ordinary-melee order in an unmodified
campaign remains open.
[Saved battle](hostile-task-execution-pe32-griffin.json)
[Guard diagnostic](hostile-task-execution-pe32-diag.json)
