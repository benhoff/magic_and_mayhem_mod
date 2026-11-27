# PE32 hostile candidate completion

Enable the candidate completion hook on the No-CD native-rendered campaign with
full RTS controls.

```sh
MNM_RTS_CONTROLS=1 MNM_HOSTILE_CANDIDATE=1 ./run-native.sh
```

The hook can also run with `MNM_ENEMY_TASK_SELECTION=1`. Each switch is opt-in.
`MNM_HOSTILE_CANDIDATE_OBSERVE=1` records completed calls and guard refusal counts
at normal game shutdown in the owned session's `hostile-candidate.bin`.
With `MNM_HOSTILE_FEATURES=1`, admitted groups use the compiled
[67-feature builder](hostile-feature-generation-pe32.md).

## Replaced branch

The PE32 adapter checks the five bytes at `0x432535` in the No-CD build.
The original `0x431ce0` reaches this branch after the candidate's route probes
succeed. The hook admits count-mode living hostile singleton sources
with a nonnegative squared radius, an assigned destination region, a valid
feature vector and the expected x87 mode. The engine produces the
creature-specific features for physical and nonphysical actors. Other calls replay the displaced
instruction and resume the original branch before the strategic RNG draw.

The compiled branch builds the lifetime from the original strategic RNG
service and returned travel time. It calls the same producer for the first
67 features and appends the radius, travel, danger, risk and assignment flag.
It uses the original vector helper when the buffer needs to grow. It then
calls the existing model inference engine and calculates the final candidate
score with the original x87 comparisons and binary32 rounding. It then rejoins
the original epilogue, which marks the candidate ready. The original evaluator
still enumerates targets and owns regional probes, budget yields and pending
search state. The selector and the original task-installation call are separate
boundaries.

## Isolated comparison

The [i386 comparison](hostile-candidate-pe32-compare06-20261127.json) runs
the pinned original body and the installed detour on the same packed fixture.
The inference endpoint records all 72 features and supplies the same three
probabilities. Across 4,096 fixtures, 3,328 use the compiled path and 768
exercise the x87-mode and ownership fallbacks. The comparison checks output score bits,
lifetime, complete fixture bytes, budget, strategic RNG state, x87 exception
flags and stack depth. It also matches allocation and release sequences in
1,355 admitted cases that grow the feature vector. The 256 admitted
nonphysical cases use the unchanged feature-prefix service. Inputs vary
radius, path totals and score inputs, including unscaled and unordered scores.

## Campaign observations

The [first Temple run](hostile-candidate-pe32-live01-20261127.json) installed
both hooks and ended its startup window before advancing the loaded battle.
The [longer Temple run](hostile-candidate-pe32-live02-20261127.json) completed
both ordinary Move legs. It recorded zero native candidate completions and
seven forwards. Its roster had player-controlled ordinary creatures and
two opposing wizards. This run gives a live forwarding witness.

A [subsequent saved battle](hostile-candidate-pe32-redcap01-20261127.json)
with a living hostile type-4 Griffin advanced 844 updates and reported nine
forwards. Its controller attempted shutdown twice, so the runner terminated
that controller after closing the game. The current controller sends one
shutdown request.

The [guard diagnostic replay](hostile-candidate-pe32-griffin02-20261127.json)
completed 724 advancing updates and forwarded all nine successful candidate
calls at the actor check. This prompted separate counters for actor health,
ownership and live physical state.

The [physical-state diagnostic](hostile-candidate-pe32-griffin03-20261127.json)
identified nine successful candidate calls from living hostile singletons in
nonphysical state. The isolated comparison covers that branch before the
adapter admits it.

The [current Griffin-save replay](hostile-candidate-pe32-griffin04-20261127.json)
ran eight native candidate completions across 340 advancing World updates and
shut down normally. The game retained its original selector for this run.
The replay records calls at the candidate boundary and covers one saved battle.
Campaign-wide equivalence and a speed comparison remain open.
