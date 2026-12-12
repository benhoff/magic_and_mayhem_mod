# Greenhenge mid-move campaign Save/Load

The native [Greenhenge kind 5 replay](campaign-kind5-regus-world.md)
saves Regus at original-aligned tick 33. The native World has advanced
31 updates since installation. Regus is two updates into the segment
at route cursor 4 with fine progress 123. The event is active and its
destination remains (23, 29, 6).

The save and load use the native campaign persistence API. The
existing campaign envelope owns the bound mission attempt and the
native World snapshot. The World snapshot preserves the actor
generation, route cursor, segment history and fine movement. Its
systems payload carries one `MNMLOC01` continuation with the actor
handle, actor/event/source identity, winning destination and duration,
last visit and active phase. The payload uses an eight-byte tag and
eleven little-endian 32-bit words.

The native location adapter checks the campaign content and attempt,
event binding, mover generation, destination and clock. It resolves
the frozen terrain before admitting a staged MovementSession. The
bound script supplies immutable record fields. This save admits one
installed, active coordinate order with no repeats, delays or effects.

## Fresh process replay

A fresh process loads the campaign file and continues the saved order.
The planner runs during installation in the uninterrupted and save
processes. The load process starts from the stored route and task and
issues zero Move commands. The active interaction finishes once at
tick 74, matching the original arrival. All 45 comparison frames,
from the save through three World updates after arrival, have identical
native World snapshot bytes, task clocks and interaction phases.

Controls refuse a different event identity and a different terrain
binding. The campaign fixture still uses the captured Greenhenge
terrain and one native Regus. This scope covers native persistence for
the one active interaction. Campaign UI integration, original save
import, whole-map loading, multiple events, ANI effects and live
replacement remain open.

## Reproduction

Run from the checkout with its prepared No-CD installation and fresh
working output paths. The runner leaves the campaign file as
`regus.mnw` in the output directory.

```sh
python3 tools/test-kind5-campaign-replay.py --original-root . \
  --trace research/runtime/native-campaign-regus-20261211-trace.bin \
  --graph research/runtime/original-campaign-regus-world-20261211-graph.bin \
  --terrain research/runtime/original-campaign-regus-world-20261211-terrain.bin \
  --campaign-save --output working/regus-campaign-save \
  --report working/regus-campaign-save/result.json
```

[Native Save/Load evidence](native-campaign-regus-save-20261211.json)

The later [Cornelius trigger preview](campaign-kind5-regus-trigger-viewer.md)
writes `MNMLOC02` to persist native activation time and Cornelius's committed
position alongside the same Regus route. The viewer also reads the
`MNMLOC01` checkpoints documented here.
