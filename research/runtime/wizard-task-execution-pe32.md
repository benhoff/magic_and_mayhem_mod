# PE32 actor-target and Magic Sphere task execution

Set `MNM_WIZARD_TASK_EXECUTION=1` with full RTS controls in a resident
native-rendered session on the pinned No-CD build. All nine entry signatures
must match. The adapter runs the following callbacks in a single-player
World with valid coordinates and task memory.

| Callback | Native decisions and handoffs |
| --- | --- |
| Cure 41 at `0x4466f0` | Finish when the target is dead or at maximum health. Check the issued latch, readiness and available mana. Reread the current target's health before asking the engine to position the caster. Emit the cast with the current caster and target IDs, then set the issued latch. |
| Magic Sphere 73 at `0x44ae70` | Restore the saved order and finish when the target is dead. Otherwise check the issued latch, readiness and available mana, then require the exact stand coordinates and an action other than 2. Position and cast through the engine, restore the saved order, then set the issued latch. |

All actor-target entries first require a living target. Their additional
retirement conditions are listed below.

| Spell | Entry | Additional retirement condition |
| --- | --- | --- |
| 42 | `0x45d2b0` | Target `+0x94` is nonzero |
| 74 | `0x44f9d0` | Signed target `+0x90` is positive |
| 78 | `0x450780` | Target motion status `+0x7cd` is nonzero |
| 79 | `0x44c560` | Target `+0x78c` is nonzero |
| 83 | `0x4500c0` | Target motion status `+0x7cd` is nonzero |
| 84 | `0x450ee0` | Target motion status `+0x7cd` is nonzero |
| 85 | `0x45bb60` | Target `+0x8c` is nonzero |

A mana shortage calls the original inventory routine. Spell 74 continues
with the current target's health and positioning on the same visit. The
other spells yield to the next update on shortage. Spell 79 goes straight
to positioning after the mana checks. After submitting its cast, it calls
`0x51f5b0` on the current target, reloads the task target, and calls
`0x50fef0` with that actor's `+0x108 == 1` flag before setting the issued byte.
Readiness calls `0x51e530`, which
can use the independent PE32 readiness hook. Positioning receives wrapped
caster X/Y and raw Z. Magic Sphere's saved order also wraps X/Y and keeps
the original command, Z and argument. The callbacks preserve the caller's
budget and owner rows. Nonresident and network calls run the original
bodies through their displaced instruction continuations.

Set `MNM_WIZARD_TASK_EXECUTION_OBSERVE=1` to write
`wizard-task-execution.bin` at shutdown. Its `MNMWTE01` signature precedes
eight little-endian 32-bit counts in declaration order in
`wizard_task_execution.h`. Forwarding, completion and inventory counters
cover all hooked tasks. The Cure and Magic Sphere counters remain per spell.

## Validation

The isolated i386 and packaged Wine fixtures each compare 36,864 paired
calls, with 4,096 for each entry. Half used original readiness on the reference side and native
readiness on the adapter side. The fixture compares packed tasks, actor
state, returns, caller state, lower call order and arguments, cast
descriptors, restored orders and spell 79 post-cast calls. It exercises target
death after the wait, the spell 74 shortage continuation, caster and target
changes during positioning, target changes between spell 79 engine calls,
and nonresident and network forwarding. Lower inventory, positioning,
cast, order and post-cast endpoints are supplied. Campaign cast
effects and performance remain unverified.

The original execution entries are documented by the recovered
`AI.wizard-target-task` and `AI.wizard-projectile-task` behaviors.
[Original wizard AI contracts](wizard-ai.md)

Use fresh outputs and an initialized, owned Wine prefix under `working/`
to repeat the comparison.

```sh
python3 -B tools/test-hostile-candidate-pe32.py --wizard-task-execution \
  --original-root /path/to/main-checkout --output working/wizard-execution-recheck \
  --report research/runtime/wizard-execution-recheck.json \
  --wine-prefix working/wizard-execution-wineprefix
```
