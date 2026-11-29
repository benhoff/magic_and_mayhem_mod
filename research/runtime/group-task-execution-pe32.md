# PE32 kind 12 and 13 task execution

The resident RTS bridge replaces the No-CD installed execution slots at
`0x5c5a28` and `0x5c5a44` for `0x43b290` and `0x43c3c0`. Both original
slot values must match before the bridge installs either callback. Both
callbacks debit eight from the supplied budget and return a byte indicating
whether the task can continue.

Kind 12 checks members' risk in engine order and drains that cursor after
the first refusal. A refusal stops the group. Otherwise the callback checks
the owner's retreat state and whether the source includes a free wizard.
Members can move when family-one task lookup returns no task or the kind 59
placeholder and the actor's movement lock is clear. The order uses the saved
destination and the original fixed flags.

Kind 13 reads the first actor from the saved source and leaves that cursor
occupied. It checks this actor's risk, the owner's retreat state and whether
the selected effect is active. A risk refusal or inactive effect can stop the
actor. The assigned actor can move to the effect once its competing task,
busy state and movement lock allow it. Other members can follow when their
queued goal lies outside the original inclusive distance threshold of five.
Wizard classes bypass the ordinary busy check, and the order payload uses the
engine's source-wide movement adjustment. Horizontal coordinates wrap against
the current map dimensions.

The native callbacks use the engine's source iterators, actor power, owner and
competing-task lookups, wizard retreat and group queries, distance check, and
command submission. The guard admits resident count-budget calls with the
packed task and source fields. Kind 13 also needs its saved source and effect
record and positive map dimensions.

Set `MNM_GROUP_TASK_EXECUTION=1` with full RTS controls in a resident
native-rendered session. Add `MNM_GROUP_TASK_EXECUTION_OBSERVE=1` to write
`group-task-execution.bin`. Its `MNMGTE01` header precedes eight little-endian
counters in declaration order in `group_task_execution.h`.

The fixture pairs 6,080 successive original and native calls through the two
slots, including 640 forwarded calls. It runs the original iterators, task and owner
queries and geometry, and supplies actor power inputs and command endpoints.
It compares packed state, budget, iterator cursors, ordered calls and orders,
return values, LastError, and x87 control and exception state. The packaged
DLL repeats the comparison under Wine. Campaign behavior and performance
remain unverified.

```sh
python3 -B tools/test-hostile-candidate-pe32.py --group-task-execution \
  --original-root /path/to/main-checkout --output working/execution-validation \
  --report research/runtime/group-task-execution-local.json \
  --wine-prefix working/execution-wineprefix
```
