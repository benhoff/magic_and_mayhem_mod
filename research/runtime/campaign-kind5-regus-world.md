# Greenhenge kind 5 command through native World movement

The portable general queue selects shipped event 8 and installs one move
for Regus from (13, 29, 7) to (23, 29, 6). Native World tile search and
fine movement advance the Unicorn to the destination. The kind 5
executor completes the one-shot interaction when the World reports
arrival. All ten cell changes and their ticks agree with the original
trace, including the descent to height 6 and the turn at (19, 28, 6).

The original installs the move at tick 2. The native executor receives
the installation visit at tick 2, then the first native World update
consumes the queued move at tick 3. Both runs arrive and enter event
state 2 at tick 74. Candidate cost 172 and duration 141 agree. A fresh
process restoring the pending planner checkpoint produces the same
native movement and event result.

## Terrain and movement inputs

Capture the original No-CD game with the disposable
[Greenhenge New Game fixture](campaign-kind5-regus-replay.md). The
fixture places Cornelius at the shipped mana sprite cell inside the
trigger. With `MNM_KIND5_TERRAIN` set alongside the existing trace, graph
and actor environment variables, the guarded installation probe at
`0x4416cf` emits the assembled 80 × 80 × 23 grid, endpoint and event
identity, and Regus's movement fields and 48 samples. The captured event
trace matches the earlier capture byte for byte. The regional graph
and grid used here come from the same live run.

The replay projects a sealed 20 × 12 × 16 crop at World (8, 23, 0).
It uses the installed Plains terrain definitions, lets native World
occupancy own Regus's footprint, and binds other occupied cells as
fixed obstacles. The tile request uses the frozen navigation adapter's
ordinary route defaults for fields outside this capture. The native
terrain provider uses the recovered four-cell `0x4f3260` height
selector for the configured two-cell Unicorn. The sample driver
advances motion from the captured movement samples. Original poses
serve as expected results, and the independent World positions feed
the interaction executor.

This comparison covers one scripted LOCATION order and a
single native mover on bounded terrain. ANI action effects, original
actor scheduling after the interaction, whole-map World and script
loading, production campaign Save/Load and live replacement remain
open. The saved checkpoint contains the pending planner probe.

## Reproduction

Run from the checkout with a prepared No-CD installation under the
original root and fresh working output paths.

```sh
python3 tools/test-kind5-campaign-replay.py --original-root . \
  --trace research/runtime/native-campaign-regus-20261211-trace.bin \
  --graph research/runtime/original-campaign-regus-world-20261211-graph.bin \
  --terrain research/runtime/original-campaign-regus-world-20261211-terrain.bin \
  --output working/regus-native-world --report working/regus-native-world/result.json
```

[Original grid and movement observation](original-campaign-regus-world-20261211.json) ·
[Native World replay](native-campaign-regus-world-20261211.json)
