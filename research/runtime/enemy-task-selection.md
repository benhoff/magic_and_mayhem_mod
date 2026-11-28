# Native enemy task selection in the campaign

This record covers the first, singleton-source rollout. The same flag now
enables the grouped and biased selector through all three planner call sites.
[Current selector scope and validation](grouped-enemy-task-selection-pe32.md)

Run the opt-in selector on the No-CD campaign with full RTS controls.

```sh
MNM_RTS_CONTROLS=1 MNM_ENEMY_TASK_SELECTION=1 ./run-native.sh
```

The initial PE32 controls adapter redirected the direct-root call at `0x423aba` into a
compiled C implementation of the count-budget path of `0x4284e0`. The initial
adapter checked the original call bytes and admitted a living hostile singleton
source, the verified x87 control state and the zero-bias taskless call contract.
It uses the original game's evaluator preparation, candidate generation, source
traversal, RNG and winner save callbacks on the same engine thread.
`MNM_HOSTILE_WINNER_SAVE=1` enables the guarded
[kind 6 save callback](hostile-winner-save-pe32.md) in the same vtable.

The original selector mapping is recorded under `AI.owner-task-selection`.
The live adapter uses that recovered selector boundary.

The replacement owns sweep reset, the initial one-unit budget debit, evaluator
order and resumption, maximum or weighted ranking, tie resolution and selection
publication. The original caller still installs or replaces the active task.
The initial rollout forwarded multiple-actor sources and hooked one call
site. Timed budgets and unsupported arithmetic modes continue to forward. This slice covers the
selection decision and its continuation inside the existing campaign engine.

## Verification

The [isolated comparison](enemy-task-selection-minimap-combined-20261127.json) executed
both selector bodies on identical packed inputs at the campaign's x87 setting.
Across 4,096 fixtures and 30,889 slices it compared returned decisions,
remaining budgets, the full strategic RNG state, packed state and callback order.
It included empty evaluators, budget exhaustion, resumption, exact ties,
weighted selection, and signed zero and nonfinite score controls. Both bodies
used the verified original source helpers and RNG with supplied evaluator
callbacks.

The PE32 build and i386 guard fixture exercise launch admission, incompatible
call bytes, failed instruction-cache publication, rollback and disabled branches.
The original media manifest verified around the original-function comparisons and
private campaign runs.

The [current 18-creature Temple replay](enemy-task-selection-live06-20261127.json)
executed 1,029 native slices, evaluated 1,110 candidates, saved a selection in
823 slices, and completed 736 sweeps. It forwarded 871 calls at the hooked site
and reached both calibrated Move goals before normal shutdown. The
[earlier full route](enemy-task-selection-live03-20261127.json) reached all eight
Move goals under the initial guard. The [guarded long-route attempt](enemy-task-selection-live05-20261127.json)
used the selector and stopped at a later group-arrival deadline. A
[repeat with the same guard](enemy-task-selection-live07-20261127.json) recorded
637 slices with saved winners but missed its second Move arrival deadline.

The two-leg replays measured 13.733 World updates/s with the new selector and
15.025 with the [original selector](enemy-task-selection-control-live-20261127.json).
Both runs used the same saved inputs and host binary. These single short runs
leave selector CPU and the cause of the cadence gap open. The integration stays
opt-in pending broader campaign coverage and cadence checks.

The final source combines the selector with newer Move diagnostics and incremental minimap traversal. The PE32
controls build, isolated selector comparison and focused launch and movement
control checks passed on that tree. The campaign captures retain their original
source identities and timing conditions.
