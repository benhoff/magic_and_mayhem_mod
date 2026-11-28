# PE32 Cure and Magic Sphere task execution

Set `MNM_WIZARD_TASK_EXECUTION=1` with full RTS controls in a resident
native-rendered session on the pinned No-CD build. Both entry signatures
must match. The adapter runs the following callbacks in a single-player
World with valid coordinates and task memory.

| Callback | Native decisions and handoffs |
| --- | --- |
| Cure 41 at `0x4466f0` | Finish when the target is dead or at maximum health. Check the issued latch, readiness and available mana. Reread the current target's health before asking the engine to position the caster. Emit the cast with the current caster and target IDs, then set the issued latch. |
| Magic Sphere 73 at `0x44ae70` | Restore the saved order and finish when the target is dead. Otherwise check the issued latch, readiness and available mana, then require the exact stand coordinates and an action other than 2. Position and cast through the engine, restore the saved order, then set the issued latch. |

The shortage branch in either callback calls the original inventory routine
and yields to the next execution update. Readiness calls `0x51e530`, which
can use the independent PE32 readiness hook. Positioning receives wrapped
caster X/Y and raw Z. Magic Sphere's saved order also wraps X/Y and keeps
the original command, Z and argument. The callbacks preserve the caller's
budget and owner rows. Nonresident and network calls run the original
bodies through their displaced instruction continuations.

Set `MNM_WIZARD_TASK_EXECUTION_OBSERVE=1` to write
`wizard-task-execution.bin` at shutdown. Its `MNMWTE01` signature precedes
eight little-endian 32-bit counts in declaration order in
`wizard_task_execution.h`.

## Validation

The isolated i386 and packaged Wine fixtures each matched 8,192 paired
calls. Half used original readiness on the reference side and native
readiness on the adapter side. The fixture compares packed tasks, actor
state, returns, caller state, lower call order and arguments, cast
descriptors, and restored orders. It exercises target death after the
wait, caster and target changes during positioning, post-cast order
changes, and nonresident and network forwarding. Lower inventory,
positioning, cast, and order endpoints are supplied. Campaign cast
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
