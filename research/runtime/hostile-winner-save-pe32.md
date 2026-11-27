# PE32 kind 6 winner save

Enable the opt-in winner-save callback in the No-CD native-rendered
campaign with full RTS controls.

```sh
MNM_RTS_CONTROLS=1 MNM_HOSTILE_WINNER_SAVE=1 ./run-native.sh
```

Both selectors dispatch through the kind 6 vtable. The save switch can be
used with `MNM_ENEMY_TASK_SELECTION=1`. Set
`MNM_HOSTILE_WINNER_SAVE_OBSERVE=1` to collect allocation, reuse, fallback,
and allocation-failure counts in the owned session's
`hostile-winner-save.bin` at normal shutdown.

## Callback boundary

The adapter verifies the original `0x4261b0` pointer at `0x5c5978` before
replacing the slot. The original contract is recorded under
`AI.owner-task6-generated-feature-ownership`. The native method admits
a count-mode living hostile singleton with exactly 72 candidate feature
words and disjoint candidate, saved, and evaluator storage. Other calls
enter the original callback before evaluator writes.

The method copies the candidate root pointer, risk, duration, and all 72
feature words. It reuses saved capacity when sufficient. A growth call
releases the old block through the game heap and requests exactly 288
bytes. It then publishes the new end and capacity. A null allocation
clears the vector fields so the evaluator carries no pointer to the
released block. The caller owns winner selection, task installation, and
retirement.

## Verification

The [isolated i386 comparison](hostile-winner-save-pe32-compare.json)
dispatches through the real save slot and matches the full packed state
and allocator trace across 4,096 pairs. It records 1,024 native
allocations, 1,024 native buffer reuses and 2,048 original fallbacks,
including unsupported vector lengths and aliased backing. Three
additional native controls inject a null allocation and verify the
empty saved vector.

The [live replay](hostile-winner-save-pe32-live.json) ran with the original
selector and the native grouping, preparation, prefix and candidate hooks.
The saved Griffin battle recorded 2 native winner saves that allocated a
buffer, 7 that reused one, and 0 forwarded calls. The game advanced 575
World updates and shut down normally.
Broader campaign equivalence and performance remain open.
