# Captured World native tile planning

`mnm-live-movement-replay` runs the existing native tile search against a frozen
`MNMWLD01` capture from the No-CD game. It uses the position and ground profile
in the captured creature and takes an explicit movement destination. It keeps
the captured terrain and occupancy and uses wrapped XY neighbors. Goal tiles
receive the same occupancy check as other tiles. Each slice can consume 53
frontier entries, with up to 128 slices per invocation.

The adapter accepts canonical maps through 256×256×32 and currently admits
living, active Redcap or Crocodile ground profiles. A reached path reports the
ordered cells after the start and the cost under the captured step provider.
Blocked means the frontier exhausted for that capture. Pending means the
supplied slice limit was reached.

```sh
cmake -S apps/live-movement-replay -B working/build/live-movement-replay
cmake --build working/build/live-movement-replay -j4
ctest --test-dir working/build/live-movement-replay --output-on-failure
working/build/live-movement-replay/mnm-live-movement-replay WORLD.bin X Y Z
python3 -B tools/test-live-movement-capture.py \
  working/build/live-movement-replay/mnm-live-movement-replay
```

The retained replay uses four 100×100×25 original World captures collected
during an earlier Crocodile attack experiment. It supplies two adjacent
movement destinations and tests the four captured search goals under
ordinary occupancy checks. The result describes replay on captured geometry.
The original World continues to own live input, route publication and motion.

[Live integration sequence](../../docs/native-simulation-plan.md#ordinary-movement-replacement)
