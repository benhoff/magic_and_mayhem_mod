# PE32 kind 6 hostile task execution

Set `MNM_HOSTILE_TASK_EXECUTION=1` in a resident native-rendered No-CD
campaign with full RTS controls. The adapter checks the original
`0x5c5980` vtable slot before redirecting the kind 6 call to `0x432900`.
Set `MNM_HOSTILE_TASK_EXECUTION_OBSERVE=1` to record counts for native
bodies, grouped bodies, attacks, moves, stops, blocks, completions and
forwarded calls in `hostile-task-execution.bin` at shutdown.

The adapter admits installed count-mode tasks for living nonallied melee and
wizard sources. A source may be a singleton or a homogeneous flat group whose
members share the task owner. Ranged non-wizards, transformed type 18, nested
sources and mixed groups use the original function.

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

The initial isolated i386 comparison matched 2,048 paired calls through the
actual vtable slot. It checked packed node and actor state, traversal
cursors, the budget, assigned threat, x87 state, completion, and the
arguments and order of the recorded command calls. The native branch
handled 1,472 calls, including 977 multi-member calls. It issued 1,181
attacks, 169 moves and 816 stops. The suite also exercised 576 original
fallbacks. [Comparison report](hostile-task-execution-pe32-compare.json)

The initial Wine fixture loaded the release controls DLL and exercised the slot
actually published by `DllMain`. It matched the original on the same
2,048 packed-state and command comparisons. The fixture and the saved
battle loaded byte-identical controls DLLs. The fixture used authored
actors, original refresh and query helpers, and command recorders.
[Wine comparison and reproduction inputs](hostile-task-execution-pe32-wine-fixture.json)

Before wizard admission, the saved Griffin battle recorded 212 original forwards over 1943 World
updates and shut down normally. The instrumented replay attributed 142
forwards to wizard-class sources.
[Saved battle](hostile-task-execution-pe32-griffin.json)
[Guard diagnostic](hostile-task-execution-pe32-diag.json)

## Wizard-source comparison

The paired fixtures exercise 4,096 calls, including 580 admitted wizard
singletons and 1,148 admitted all-wizard groups in the wizard-specific cases.
They match 93 wizard attacks during busy states and 53 wizard spread stops.
They cover ranged-profile wizards, dirty and conflicting tasks, wrapped
coordinates, shared assigned threat, and unsupported World and x87 states.
The isolated comparison and the actual DLL hook in Wine compare packed tasks,
actors, target groups, budgets, return values, traversal, x87 and LastError,
with the original engine queries and supplied order and cleanup recorders.
[Paired comparison](hostile-wizard-source-execution-pe32-validation.json)

```sh
python3 -B tools/test-hostile-candidate-pe32.py --task-execution \
  --original-root /path/to/main-checkout --output working/kind6-validation \
  --report research/runtime/kind6-local.json \
  --wine-prefix working/kind6-wineprefix
```

Both private Griffin attempts were stopped by the workstation's 10 GiB
free-space guard before a gameplay observation. The second attempt reused
the same saved inputs after early staging was reclaimed. Campaign behavior
and performance remain unverified.
[Replay storage results](hostile-wizard-source-execution-griffin-storage.json)
