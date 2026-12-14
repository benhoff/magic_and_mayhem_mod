# Native movement scene

The window now uses an explicit [native session lifecycle owner](../../research/runtime/native-scene-lifecycle.md).
It admits the checkpoint/frozen navigation before exposing simulation, owns
selection and playback, and retires ticks/releases the world on application
shutdown. Widget callbacks are withdrawn before their borrowed state is released.
Restart uses a fresh owner; this does not load a complete original gameplay world.
The generated-input automated workflow is `python3 tools/test-scene-lifecycle.py`
under the repository storage guard. It requires no manual playtesting or game
installation.

A bounded Qt/OpenGL inspection app for the NS06 terrain-motion simulation.
It restores a native checkpoint and frozen navigation, reads the checkpoint's
owned ANI controller display, and interleaves terrain and creature draws using
the recovered signed sprite queue. Step advances the simulation once; rendering
never advances animation. Save checkpoint publishes a new native checkpoint.

Terrain and creature recipes now load through the native ResourceManager. The
creature recipe owns the checkpoint's ANI bytes rather than substituting an
installed animation. The shared [scene service](../../renderer/scenes/README.md)
retains a canvas and bounded uploads between frames. Existing projection, signed
depth sorting, picking metadata and simulation clocks remain in their adapters.

The default mode is an explicit **diagnostic terrain fixture**. The installed-map
crop mode below presents matched ordinary geometry/navigation with declared
projection and creature-profile limits. Neither loads a complete game world.
A selected TTD body is repeated over 1..64 frozen-grid coordinates. Each visual
surface uses the ordinary frozen terrain height at a caller-selected standing
layer. Slopes and vertical travel can therefore be inspected against a selected
layer; the app does not infer neighboring floors, walls or runtime entities.
Cell-centred isometric projection and the fixed viewport are preview policy.
Four views rotate that projection; ANI sequence/facing remains the checkpoint's
numeric selection, without inferring camera-relative action groups. SPR origins
and ANI body offsets use existing recovered contracts. Terrain uses only the
selected body, its embedded palette, and no visibility or lighting pass.

Build and inspect a synthetic terrace with installed sprite assets:

```bash
cmake -S apps/world-scene -B working/build/world-scene -DCMAKE_BUILD_TYPE=Debug
cmake --build working/build/world-scene -j4
./tools/original-manifest.sh verify
python3 tools/create-movement-fixture.py working/scene-terrace.bin --terrain-profile terrace
working/build/world-scene/world/mnm-world-sandbox move-terrain-ani \
  working/scene-terrace.bin working/game-clean/Creatures/redcap.ani 0 \
  working/scene-start.mnms 1 1 1 5 1 1 2
working/build/world-scene/mnm-world-scene-preview \
  --checkpoint working/scene-start.mnms --root working/game-clean \
  --sprite Creatures/RedCap.spr --realm Realms/Celtic/Plains \
  --definition 1 --region 0,0,1,8,4
./tools/original-manifest.sh verify
```

ANI base 0 and paired SPR are explicit caller selections, not recovered action
configuration. The movement adapter rejects unsupported programs. Before an ANI
controller displays a record, the actor has no draw; completed segment displays
remain visible at boundaries and arrival. The viewport clips sprites safely.
The scene accepts one ordinary creature. The default diagnostic mode has at
most 64 visual tiles; matched map crops retain at most 4,096 cells.

Use `--view 0..3`, `--ticks 0..4096`, or
`--output working/scene-frame --frames 12` for export. Export produces numbered
PNG and little-endian RGB565 frames, a JSON queue/tick/fine-position report, and
the last frame's `.mnms` checkpoint. All outputs require new filenames.
Subsequent exports can restore that checkpoint; the first resumed frame is at
the saved tick unless `--ticks 1` is specified.

Validation:

```bash
ctest --test-dir working/build/world-scene --output-on-failure
python3 tools/test-world-scene.py \
  working/build/world-scene/mnm-world-scene-preview \
  working/build/world-scene/world/mnm-world-sandbox
```

Tests require a local Xvfb/OpenGL display. The installed-asset validation script
verifies the original manifest before and after, exports three controlled
terrain profiles in four views, compares full images with an independent SPR
pixel decoder, and checks save/restart frame and checkpoint equality. It uses
a synthetic ANI program with explicit frame IDs, separate from installed ANI
behavior validation. See [NS07 evidence](../../research/runtime/native-world-scene.md).

## Installed-map crops

For a complete reproducible bounded Forest/Redcap load, use the strict
[scene specification](../../research/formats/bounded-scene-specification.md).
`tools/load-bounded-scene.py` admits six pinned installed resources and stages
the same validated bytes for navigation and presentation. Its schema explicitly
selects ordinary terrain projection and refuses unsupported fields/bindings.
The document lists retained terrain/configuration fields and omitted runtime
world content. A successful load retains frames, checkpoints and `result.json`;
partial output without that marker is not an admitted scene.

`mnm-map-navigation-export` creates ordinary terrain geometry and matching frozen
navigation from an installed MAP/TTD pair. It derives geometry on the full source,
then crops all layers and seals the outer XY ring. Its creature profile is an
explicit synthetic one-cell test profile. Runtime objects/references are omitted.
The JSON report lists supported coordinates; not every pair is necessarily
reachable. Read [NS08 scope](../../research/runtime/native-map-navigation.md).

```bash
./tools/original-manifest.sh verify
working/build/world-scene/mnm-map-navigation-export \
  working/game-clean Realms/Celtic/Plains/CPsec01.map Realms/Celtic/Plains \
  0 0 8 8 working/plains-crop
working/build/world-scene/world/mnm-world-sandbox move-terrain-ani \
  working/plains-crop.frozen working/game-clean/Creatures/redcap.ani 0 \
  working/plains-start.mnms 1 1 3 4 6 3 2
working/build/world-scene/mnm-world-scene-preview \
  --checkpoint working/plains-start.mnms --root working/game-clean \
  --realm Realms/Celtic/Plains --sprite Creatures/RedCap.spr \
  --terrain-map working/plains-crop.geometry
./tools/original-manifest.sh verify
```

The `.geometry` file is an owned decoded MAP payload. The scene requires exact
cell, terrain-catalog and dimension agreement with the checkpoint's frozen input;
wrong realm/catalog or changed geometry is refused before output or movement.
`--terrain-map` excludes the synthetic `--region` and `--definition` options.
Native diagnostic projection and unshaded palettes remain; lighting is a separate
workstream. Crop XY bounds are 4..16, include at least two layers, and retain at
most 4,096 cells. These limits do not change the diagnostic fixture's 64 tiles.

Run the installed-map validation separately from synthetic CTests:

```bash
python3 tools/test-map-navigation.py working/build/world-scene
```

It uses local Xvfb and isolated hash-checked original predicates, verifies the
immutable-input manifest before/after, and retains new evidence under
`working/tests/map-navigation/`. It compares geometry bytes, predicate decisions,
complete pixels, route arrival, mismatch refusal and fresh-process continuation.

### Configured ground Redcap (NS09)

Append type `10` to the map exporter to use installed creature CFG dimensions,
acceleration, swimming admission and ANI-derived movement samples. Append start
XYZ, goal XYZ and a bounded tick count to create an owned checkpoint directly:

```bash
cmake -S apps/world-scene -B working/build/world-creature-navigation
cmake --build working/build/world-creature-navigation -j4
./tools/original-manifest.sh verify
working/build/world-creature-navigation/mnm-map-navigation-export \
  working/game-clean Realms/Celtic/Plains/CPsec01.map Realms/Celtic/Plains \
  0 0 8 8 working/redcap-navigation 10 1 1 3 4 6 3 0
working/build/world-creature-navigation/mnm-world-scene-preview \
  --checkpoint working/redcap-navigation.mnms --root working/game-clean \
  --realm Realms/Celtic/Plains --terrain-map working/redcap-navigation.geometry \
  --ticks 133 --frames 1 --output working/redcap-arrival
./tools/original-manifest.sh verify
```

All output paths must be unused. Configured creation selects the normal installed
Redcap ANI and base-0 ground programs internally; checkpoint ANI bytes are owned.
The report includes profile fields, samples, generator maximum and exact CFG,
ANI and SPR hashes. Without type 10 the prior synthetic exporter is unchanged.

This path currently admits one ordinary ground Redcap, one cell wide and three
layers tall for the installed CFG. Other types and flying/swimming action
profiles reject. Camera convention, dynamic occupancy, runtime objects, the
remaining original creature fields and live scheduling remain separate.
`GroundSpeed` is recorded; actual pacing uses the recovered ANI samples and
scalar/setup contracts. The real ANI event boundary has a zero displacement
sample, now compared against the original controller/action.

Run `python3 tools/test-creature-navigation.py working/build/world-creature-navigation`
for isolated-original profile/motion comparisons and configured installed-map
pixels/continuation. [Scope and evidence](../../research/runtime/native-creature-profile.md).

## Multiple moving creatures (NS12)

The preview accepts NS11 multi-movement checkpoints and composes up to 32
same-profile terrain-motion bodies into the shared terrain depth queue. Each body
reads its own saved ANI display and fine position; exported draws and actor rows
carry slot/generation identity. Stationary and cleaned entities are not presented.

Create a two-actor checkpoint with `mnm-world-sandbox move-pair-terrain-ani MAP
ANI BASE OUTPUT SX1 SY1 SZ1 TX1 TY1 TZ1 SX2 SY2 SZ2 TX2 TY2 TZ2 TICKS`, then
use the existing preview options. The Step and Save controls continue from the
owned multi-creature session.

`python3 tools/test-multi-world-scene.py SCENE SANDBOX NEW_OUTPUT` checks two
actors across four views, CPU/OpenGL pixels, per-actor positions/identity and
exact split/fresh-process presentation/checkpoints. Installed sprite reads are
bracketed by original-manifest verification. [Scope and accepted evidence](../../research/runtime/native-multi-world-scene.md).

## Select and order creatures (NS13)

Choose a creature, enter a target X/Y/Z cell, then Queue move. The order applies
when Step runs. The selector shows each creature's logical cell and movement
action; the view outlines its displayed body. Save checkpoint preserves pending
orders even before Step. Selection is transient and starts empty when reopening
a checkpoint. Cleanup or slot reuse clears selection.

Target fields survive ordinary refreshes and reset to the new creature's cell when
selection changes. Navigation still decides reachability and occupancy outcomes.
These are explicit diagnostic controls; mouse picking and automatic playback remain
open. [Contract and evidence](../../research/runtime/native-scene-orders.md).

## Mouse selection and move targets (NS14)

Left-click a visible opaque creature pixel to select it; background clears
selection. Right-click terrain to queue a move to that tile's declared standing
cell, then Step. The target fields show the picked cell, and Save retains queued
orders. Transparent sprite holes and foreground terrain affect selection; creature
bodies do not intercept terrain destinations. Tiles without a movement cell cannot
be picked through.

Picking uses each tile's rendered artwork and parent cell, with the displayed depth
order and exact SPR coverage. It is a diagnostic policy rather than original ray
picking. [Contract and accepted evidence](../../research/runtime/native-scene-picking.md).

## Stop and cancel controls (NS15)

Queue stop cancels the selected creature route on the next Step. Cancel queued
moves removes only its pending moves immediately; active motion and queued stops
remain. Commands apply in order, so a later move can restart after a stop.
Stopping fine motion resets to the last committed logical cell. Save preserves
pending stops using native checkpoint v7. These are native diagnostic policies;
see [contract](../../research/runtime/native-stop-orders.md).

## Play/Pause (NS16)

Play runs the native preview at 10 ticks/second. Pause preserves world state and
pending orders; Step advances once while paused. Resume starts a fresh interval.
Catch-up is limited to four ticks per wake, discarding excess elapsed intervals.
Save pauses before opening the file picker and leaves playback paused. This is
native diagnostic cadence; original pause/timing equivalence is outstanding.
See [contract](../../research/runtime/native-scene-playback.md).

## Automated native-window validation (NS17)

Build `world-scene-window-test`, then run `python3 tools/test-native-scene-window.py
BUILD NEW_OUTPUT`. It compiles the production entry point with a test-only observer
and drives actual Qt mouse/buttons, real timer playback and the modal Save dialog
on an installed Forest crop and Redcap ANI/SPR in four views. It retains screenshots
and checks exact fresh-window native state/frame continuation without manual input.
Ordinary MAP clicks now declare the tile’s own standing layer, correcting the old
`z+1` annotation. Stop currently clears the ANI display cursor, so idle/stopped body
retention remains open. See [proof and limits](../../research/runtime/native-scene-window.md).

## Native retained Stop body (NS18)

Stop now retains the last displayed movement bitmap as a static native pose at
the committed logical cell. The body remains pickable after Stop and save/reload;
restarted movement displays its active ANI cursor. This is a native fallback,
not recovered idle animation selection. See
[the scope and evidence](../../research/runtime/native-idle-display.md).

## Initial native creature body (NS19)

Prepare an idle scene checkpoint without any movement ticks using
`mnm-world-sandbox spawn-terrain-ani MAP ANI BASE OUTPUT X Y Z`, then open it
with the scene preview. The new body can be picked and ordered immediately;
Save/reload preserves its static pose. It uses the first bitmap of movement
direction zero as an explicit native policy, with original idle selection pending.
See [initial display evidence](../../research/runtime/native-spawn-display.md).

## Spawn creatures in the paused window (NS20)

Left-click terrain, then press **Spawn creature** while paused. The new creature
appears and becomes selected; right-click a target to order it. Occupied,
unsupported and unfinished movement cells refuse placement. Save preserves every
spawned actor; reload clears transient selection, so pick the body again.
`spawn-terrain-ani` now creates a scene with room for 32 same-profile creatures.
See [scene spawning evidence](../../research/runtime/native-scene-spawning.md).

## Native routing on Celtic Plains

Create a playable Redcap checkpoint on the installed Plains crop. The local
start cell is `3,4,4`. Select the Redcap and right-click the exposed terrain
at `5,4,4` to cross the sloping passage at `4,4,4`.

```bash
cmake -S apps/world-scene -B working/build/world-scene
cmake --build working/build/world-scene -j4
./tools/original-manifest.sh verify
working/build/world-scene/mnm-map-navigation-export --native-routing \
  working/game-clean Realms/Celtic/Plains/CPsec01.map Realms/Celtic/Plains \
  14 30 9 9 working/plains-native 10 3 4 4
working/build/world-scene/mnm-world-scene-preview --native-routing \
  --checkpoint working/plains-native.mnms --root working/game-clean \
  --realm Realms/Celtic/Plains --terrain-map working/plains-native.geometry
./tools/original-manifest.sh verify
```

Save from the window and reopen the new checkpoint with the same
`--native-routing`, installation and geometry. The v9 checkpoint owns the
movement ANI and binds the exact frozen navigation resource. The scene shows
ordinary Redcap movement and admits Stop, another Move, and paused creature
placement through its existing controls.

The installed input check runs in a private Xvfb display and measures elapsed
time from the Qt click to first animated displacement, first cell completion,
and arrival at the 10 Hz preview rate. It also verifies the shared planning
allowance, a new creature blocking the passage, Stop, replacement of an active
Move, and a byte-identical cold continuation of an animated checkpoint.
The check uses a sealed crop and one installed creature profile. The window
trace is a preview measurement. See the
[coverage ledger](../../research/runtime/ledger/archive-2026-10-to-12.md#installed-celtic-plains-native-redcap-movement).

Run the installed check with a new diagnostic output directory.

```bash
python3 -B tools/test-native-installed-movement.py \
  working/build/world-scene working/game-clean working/plains-native-check
```
