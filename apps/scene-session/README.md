# Native scene session

`SceneSession` owns presentation state, installed resources, linked terrain,
lighting, animation bindings, visibility/depth ordering and a persistent GPU
canvas. Its source is an immutable semantic snapshot. It never steps a game
World or a movement controller.

The CPU camera transform lives in `TerrainViewProjection`. Terrain traversal
uses its origin and first wrapped cell, and scene composition projects entity
poses in the same view window. The transform takes map dimensions and camera
values and can run without Qt or OpenGL. ANI attachment offsets and each
entity family's anchor convention are applied by the session.

Use `worldSceneSnapshot` with typed CombatState/CreatureEncounter health,
`movementSceneSnapshot` with its authoritative fine-position provider, or
`nativeSceneSnapshot` with an identified native command profile/asset registry.
Pass the result to `prepare`, then `render`. `recompose` redraws the accepted
snapshot after camera changes without a simulation/visual/light tick.
`presentGpu` retains native GPU output; `read` and `present` are explicit export
synchronization points. Frame plans are bound to their owning session, accepted
source epoch/serial, map revision and resource revisions.

Source revisions increase within an epoch. Source ticks are either unchanged or
advance by one, including unsigned wrap. A skipped tick requires a restored/new
epoch: inventing intermediate positions or lighting transitions is forbidden.
Imported ANI continuations remain authoritative. `SceneFrameOptions.visualTicks`
explicitly selects actors whose scene-owned channels may advance on an admitted
source tick. Duplicate actors, repeat clocks and ticks of exclusively imported
channels are refused. A new epoch restarts presentation ownership and the
immutable source map; `retire` also releases decoded resources and GPU cache
entries. Limits bound entities, channels, draw entries and CPU/GPU storage.

Native special, secondary, linked-effect, effect-camera and action-object
identities are explicit producer inputs. Maintenance auxiliary clocks are never
silently interpreted as overlays. Branch-specific effect camera metadata binds
to the current effect generation. Missing identified producers refuse at the
boundary. This supports the normalized contracts without claiming absent fields
exist in an older native continuation format.

`decodeSceneManifest` accepts version 1 JSON, at most 1 MiB, known fields and
bounded typed values. `assets` binds semantic `{kind,name}` identities to read-only
paths; `terrain` selects the SPR/TTD pair. `terrainAnimation` is a separate ANI
path because its output selects TTD records rather than sprite frames. `map` and
optional `mps` load installed geometry/placements. MPS activation remains an
explicit simulation decision; loading does not roll chances or spawn entities.
`types` supplies family/type/optional-owner profiles and ordered layers. Each
layer names a channel and resource, then an ANI `sequence` or static `frame`.
Optional attachment is `first` or `second`; priority, kind, lit and livingOnly
are explicit presentation inputs. Creature/object body channel is 0; effect body
channel is 3. Camera span/cut default to the bound map; view and an explicit cut
are preserved. `viewport` is `[width,height]`.

`lighting` accepts enabled/player/creatures/objects, packed `effectConfig` and
`terrainConfig`, and explicit objectTypes mappings. `palette` accepts modes,
ordinal, packed globalConfig, plain effectProfile and plain preferences paths.
These use the existing owned asset/config loaders. Missing lighting enablement
leaves lighting disabled; missing preference keys preserve native defaults.

Build this directory with CMake. The `native-scene-session` executable renders
one actual native checkpoint through the same session owner:

```sh
native-scene-session ASSET_ROOT MANIFEST.json WORLD.mnw OUTPUT.png
```

The manifest is a host configuration file; its resource paths resolve inside
ASSET_ROOT. WORLD.mnw is the native world snapshot with typed combat health in
its subsystem section. Original SAV files require their separate reconstruction
adapter. Existing terrain-motion snapshots need an authoritative fine-position
provider and use the C++ adapter instead of guessing height from cell coordinates.

Run `tools/test-native-scene-session.py --output NEW_OUTPUT --build-root NEW_BUILD`
for source/animation/light assertions and software OpenGL pixel comparisons.
Add `--installed-root PATH` for immutable installed MAP/MPS/ANI/TTD/config loading,
checkpoint creation and executable image agreement. `--sanitized` enables Clang
ASan/UBSan. `tools/test-native-scene-sources.py` runs only the CPU source services.
Wrap storage-producing runs with the repository retention guard. Installed runs
verify the original manifest before and after consumption. These native tests do
not establish original whole-scene equivalence, physical NVIDIA acceptance or
live replacement.

Camera turns may be queued with `queueCameraTurn`. A successful `render` completes
that plan once: clockwise wins over a simultaneous counterclockwise request,
which remains queued for the next completed plan. Use `recompose` to prepare the
resulting camera image. Replaying a frozen plan consumes no additional request.
`cameraLifecycle` and `minimap` expose the accepted redraw/refresh state. Direct
`setCamera` invalidates previously prepared plans. Rejected submissions preserve
pending camera work. Special catalog resources are acquired before view refresh
and the selected receiver resource supplies actual drawing and revision pins.

The next admitted source tick supplies the current spectator camera; frozen
camera redraws retain the recovered light publication schedule. Generation and
relation changes request an owned light recount. See
[frame integration](../../research/runtime/scene-camera-frame-integration-20261026.md).
The native test producer accepts `--report research/runtime/<new-id>.json` to
write a durable SQLite reference directly, retaining bounded build/log output
under its explicitly selected working directory.

## Live migration acceptance

For each migrated draw type, the native host builds and consumes the draw
list from a committed scene snapshot and cached assets. The live renderer bypasses PE32
draw-list generation and per-draw packaging for those draws. Required picking
and draw-history updates have an explicit owner.

The projection controls exercise the native snapshot renderer. See the
[coverage ledger](../../research/runtime/coverage-ledger.md) for live status.

### Redcap bodies

The body-frame entry point draws ordinary width-one Redcaps (type 10) through
SceneSession. Bind one owner-independent type-10 profile with its body on
channel 0 to a creature resource in the manifest. For the normal-memory
installation, use `Creatures/RedCap.spr` with `Creatures/redcap.ani`. The
manifest supplies the map and body style. Set camera `column`, `row`,
`layer` and `autoFocus: false` for a fixed origin. The frame supplies the
camera view.

```sh
python3 tools/export-redcap-body-frame.py scene-actors-0001.bin context.json > body-frame.json
native-scene-session --actor-bodies ASSET_ROOT MANIFEST.json body-frame.json OUTPUT.png
```

The exporter joins the closed [actor observation v2](../../research/formats/scene-actor-observation-v2.md)
to source-owned context from the same session and completed World generation.
Context has `session` and `generation` as nonzero 16-digit hexadecimal
strings, the simulation `tick` as a 32-bit unsigned integer, and an `actors`
array in producer submission order. Each entry supplies `slot`, nonzero
`allocation` generation and signed fine position `fine: [x,y,z]`. Fine X/Y
use 32 units per cell before the scene adds the body centre. Fine Z uses 16
units per layer. The source owner decides which admitted bodies to publish.
The v2 pool epoch, millisecond timer and sorted draw matches cannot supply
this context.

The resulting version-1 JSON carries those source identities, the captured
`view`, and entries containing `slot`, `allocation`, `owner`, `health`,
`cell`, `fine`, effective SPR `frame` and signed ANI `offset: [x,y]`. A producer
that already has those values can send the body frame directly. SceneSession
resolves SPR frames from the host profile, projects the pose, applies the ANI
offset and sorts the rows in the scene queue. Camera recomposition keeps the
supplied display frame. The lifecycle and gameplay selection owners supply new
inputs when their state changes.

The live adapter uses the same displayed-frame and pose inputs at the original
body insertion call. The host stages one view-zero fine-position projection
table and a separate frame catalog for each installed body in the roster.
The adapter checks the current actor pose and ANI offsets against the original
call arguments and compares the live frame bytes by size and normalized
checksum. The table contains no actor slots or retained per-actor predictions.
The admitted ground roster uses the compatibility row at the original insertion
point in all four camera views. It covers stationary and route-motion bodies for
Brownies, Centaurs, Elves, Heroes, Unicorns, Black Dogs, Manticores, Redcaps,
Skeletons, Zombies, Basilisks, Crocodiles, Fauns, Champions of Law, Trolls, and
Champions of Chaos. Spying Eyes are stationary and use the same camera
projection. Two-cell bodies use the far footprint corner for depth and the
animation view for their visual offset. Crocodiles also use the original
facing-dependent depth offset. The original sorter, visibility pass, picking and
draw history consume the row. Unsupported poses and kinds use the original
appender. A missing or changed sprite disables the affected family.

The Wraith uses this path for eligible stationary and moving bodies in all
four camera views. The original World decides which Wraiths to submit. An
owned Wraith can still draw while invisible. An invisible enemy Wraith draws
while the original player sight grant is active and disappears from the queue
when that grant expires. Auto preserves the original frame, draw kind, shade
and clipping.

Griffins, Phoenixes, Vampires, Bats, and Dragons use this path for ordinary
bodies in all four views, including takeoff, landing, altitude changes, and idle
flight poses. The adapter turns the live fine position into the active view
before looking up the projection. For route motion, it checks the camera-facing
depth corner and higher endpoint independently of the current sprite height.
The original flight simulation supplies the pose and displayed animation frame.

The resident World renderer uses these bindings to resolve ordinary indexed
bodies at the primary kind 3, 4 and 5 raster calls. The launcher publishes the
asset paths and hashes for the 22-family roster, including Wraith. A native
session catalog gives each frame a stable ID. PE32 verifies the live frame
and emits its ID and the palette ID at the existing position in the sorted
World stream. Each distinct
live RGB565 palette is published once per session, using the palette selected
at the actual raster call. Missing or changed assets and other raster calls
use regular source records. Set `MNM_WORLD_BODY_ASSET_REFERENCE=0` to use
regular source records with the body appender enabled.

Auto also resolves target-relative combat depth, mode-one attachment history,
and ordinary ANI/SPR frames for the admitted effect types. The selectors use
the current actor or effect record. The original World still decides whether
to submit the draw and owns queue insertion, sorting, animation and gameplay.
Other attachment modes and effect selectors follow their original calls.

The visible Excalibur child also uses a native sprite reference at the primary
indexed World raster call. The PE32 adapter matches the child submitted at
`0x4fab3c` to its sorted kind-31 row and verifies the displayed Effects2 frame
and live palette. The host resolves the installed frame and rasterizes it at the
original anchor and position in the draw stream. Animation, child admission,
anchor construction and sorting still run in the original engine.
`MNM_EXCALIBUR_ASSET=0` exercises regular source transport for this attachment
with the ordinary body catalog still enabled. Clipped, alternate and unmatched
attachment draws continue through regular source transport.

The same resident catalog also serves Effects1 and Effects3 at the indexed
copy, three-quarter, half and quarter blend wrapper calls. Effects2 joins at
the World half-blend call. The adapter resolves the pointer in the original
sheet's frame directory and compares the live frame with the installed,
hash-verified sheet. Draw coordinates, clip, blend, palette and queue order
come from the current raster call. A missing or changed sheet uses regular
source records while available sheets continue using references. The resident
World report counts these draws by sheet and raster route. The existing
Excalibur control applies to the attachment only.

For paired diagnostic capture, set `MNM_LIVE_TERRAIN_HANDOFF=1`,
`MNM_LIVE_TERRAIN_WORLD_CAPTURE=1` and `MNM_REDCAP_BODY_SHADOW=1`. The
companion `redcap-bodies.bin` carries the creature type, original insertion
ordinal, and appender used for each captured body. Version 3 adds footprint
width and facing. Version 4 adds the level-flight marker, route point, and clip
layer. Version 5 records route motion, airborne state, behavior, action, vertical
motion, and animation view. Version 6 extends route observations to ground
bodies. The verifier reads all six versions and compares each capture against
the mixed queue and installed sprites using the launcher roster.

```sh
python3 tools/verify-redcap-body-shadow.py world.bin redcap-bodies.bin --game GAME_ROOT
```

`BODY_SPRITES` in `tools/live_terrain_handoff.py` supplies the sprite paths for
staging, the capture mask, and verification. Capture can observe the roster
with `MNM_REDCAP_BODY=0` to exercise the original appender. The live cache
plugs into the existing World renderer. The diagnostic SceneSession entry point
also supports callers that supply actor allocation generations.

### World terrain

Start with ordinary indexed terrain bodies (World kind 33). The portable
C++17 planner builds their draw list from a committed map revision, camera
and published lighting state, and a resident SPR/TTD pair. The bounded
`planLiveTerrainBodies` path emits each body in terrain submission order, with
its original terrain-row ordinal and expected cell flag writes. Its ordinals
count skipped child and linked terrain rows and preserve insertion order before
the mixed queue is sorted.

The opt-in World comparison captures the map preimage, camera, viewport and
published light on the original World owner immediately before traversal.
It commits those inputs with the tagged terrain-body slots and the complete
mixed queue on both sides of the original sort. The native verifier loads the
matching terrain SPR/TTD pair once, builds the body plan and checks placement
through the original equal-depth permutation.

| Output | Owner during comparison |
| --- | --- |
| Native body plan and mixed-queue verification | Portable C++ World verifier |
| Live terrain submissions, picking and caller-visible writes | Original World traversal and caller |
| Visibility and draw history | Original World visibility pass and draw consumer |

The verifier checks absent-layer flag changes and reads the original ground
picking result. A controlled Forest run matched 5,812 ordinary terrain bodies
across four mixed queues, before and after an original tile reset. The proof
ends at the pre-visibility sorted queue. [Forest evidence](../../research/runtime/world-terrain-frame-forest-verified-20261129.json).

Set `MNM_LIVE_TERRAIN_HANDOFF=1 MNM_LIVE_TERRAIN_WORLD_CAPTURE=1` for a
diagnostic launch. The observer records up to four complete Worlds in the
session's `terrain-handoff/world.bin`. Pass that journal, the asset
installation root and the map's terrain directory to the
`mnm-verify-live-terrain-world` CMake target executable.

```sh
mnm-verify-live-terrain-world terrain-handoff/world.bin /path/to/game Realms/Celtic/Forest
```

The opt-in live route sends the pre-traversal revision and frame inputs to
the native planner. For a matching body in view 0, the adapter consumes the
native row at the original insertion point and skips the original body
appender. The original sorter orders all rows together. At the guarded
indexed raster call, a verified repeated style emits a compact reference to
its existing source in the current World. The native renderer consumes that
reference in queue order. Cold styles, ambiguous sorted rows, and unmatched
bodies use their existing paths. A planner timeout retires the exchange and
leaves the original appender available.

| Output | Owner during the live bypass |
| --- | --- |
| Selected terrain body values | Native C++17 planner |
| Compatibility slots and submission counter | PE32 adapter at the two guarded body insertion calls |
| Picking and cell flag writes | Original traversal and caller |
| Mixed sort, visibility and draw history | Original World sorter, visibility pass and draw consumer |
| Raster caller workspace and return state | PE32 adapter's existing generic state model |
| Warm raster source and pixel rendering | Native World consumer |

A private Forest battle with an original tile reset exercised 11,938 native
body insertions and 893 compact raster references. Four mixed queues passed
pre-visibility verification and eight native World batches matched the CPU
raster reference. [Live bypass evidence](../../research/runtime/world-terrain-bypass-forest-live-20261129.json).

In one saved battle, sampled producer callbacks accounted for an estimated
94–99% of elapsed World queue walk time across the measured cohorts. The
bypass targets per-draw preparation and packaging. The measurements
cover the sampled callback bodies collectively, so the gain from migrating
this family remains to be measured. [World traversal attribution](../../research/runtime/world-queue-attribution.md#world-traversal-callback-share).


#### Native terrain raster sources

The optional source catalog builds the closed indexed sprite and palette
payload on the native host. It uses the installed SPR and the original
palette settings captured with the terrain plan. Source preparation runs
between plan replies. IDs are session-local and remain valid across Worlds.
The native World consumer verifies and owns each source on its first import.

The native host validates the compressed terrain runs once per cached SPR
frame and stores the latest opaque run through each scanline. The guarded
PE32 callback compares the live frame and selected palette before using
that table. It skips sprite-run validation and applies the original clipping,
workspace, and return state using the current draw inputs. PE32 continues to
own picking, cell flag writes, draw history, mixed ordering, and visibility.
Unprepared styles, source mismatches, and consumers without the catalog use
the existing preparation path. Standalone captures retain their self-contained
raster sources.

See the [matched Forest results](../../research/runtime/ledger/archive-2026-10-to-12.md#native-world-terrain-source-catalog-2026-11-29).

#### Direct native terrain rows

The planner-backed direct path uses the native plan's cached row and source handle as
the renderer input. The PE32 queue walk issues a placement token at the actual
kind 33 raster call, which preserves mixed sorting and the original visibility
decision. One context per World binds the plan turn, destination, clipping and
coordinate translation. The renderer resolves placements from the committed
turn before it acknowledges that World.

The direct token takes 16 bytes and the context takes 56 bytes. The regular
catalog path uses a 96-byte draw descriptor and may also emit a 96-byte source
definition. The same batch acknowledgement verifies the reconstructed raster.
PE32 retains its compatibility rows, live asset checks, ground picking, cell
flag writes, draw history and caller-visible raster state. The regular path
covers cold or mismatched sources, repeated rows and changed clipping. The
resident launcher can select this route with `MNM_NATIVE_TERRAIN_ONE_WAY=0`.
Planner comparison and insertion-time wait diagnostics also use this route.

#### Native terrain assembly pilot

```sh
MNM_NATIVE_TERRAIN_ASSEMBLY=1 MNM_NATIVE_TERRAIN_PLAN_WAIT=insertion \
  ./run-native.sh --world-delivery independent
```

The opt-in pilot reuses the committed-map terrain planner and the recovered
World queue assembler. The worker supplies depth, frame, anchor and shade at
the original kind-33 append sites. PE32 verifies the live arguments and writes
the compatibility slot at the original call, with the same row index for the
ground picker. A complete matching body plan enables plan-backed delivery.
Cold sources and incomplete plans use the existing draw records.

The shared plan also contains the native terrain order. When successive
ordinary raster calls match consecutive plan ranks and share a clip and canvas,
the adapter publishes one run. The resident renderer expands it at that exact
position in the existing World import. An actor or effect record, a special
terrain raster, or a change in rank order ends the run. This preserves the
original permutation across mixed depth ties and the existing placement of
later HUD commands. PE32 still runs traversal, the mixed sorter, visibility and
the consumer, including picking, flags, clip/workspace, and raster return state.
The resident report counts terrain runs and the draws they carry.
[Wire and ownership](../../research/formats/world-terrain-queue-v1.md#native-terrain-assembly-pilot)

#### One-way view-zero terrain delivery

The standard resident launcher on little-endian Linux selects cell placements
for eligible view-0 terrain draws. PE32 runs the original appender, picking,
mixed sort and visibility, then issues a placement in draw-consumer order.
The placement takes 20 bytes and identifies a cell and an immutable source.
A 60-byte context supplies the view origin, grid, and raster clipping. Native
code reconstructs the screen position and raster command from those inputs.
PE32 checks the live frame, palette and coordinates before emitting a placement.
The batch acknowledgement verifies the reconstructed command in sequence.

A native worker prepares missing frame and palette combinations from the
installed terrain files. The engine publishes those misses asynchronously and
can draw with the regular path while the worker is busy. The session needs no
per-World terrain planner request or reply. Cold or incompatible sources,
rotated views, and special black or clipped terrain use the regular draw
handling. The resident World acknowledgement still transfers ownership in
80 bytes.

On Apple M1 OpenGL, 181 matched Forest updates per run gave 10.36 → 8.13 ms
mean elapsed time outside the pacer and 5.41 → 4.81 ms mean PE32 CPU time
outside the pacer. The view build saved 2.07 ms elapsed per update. The one-way
run warmed its catalog with four requests totaling 11,152 bytes and delivered
1,038,534 cell placements. The mean World source packet over the complete
sessions increased from 101 to 185 kB with regular draws included. The sampled
update interval stayed at 50 ms. [Hardware comparison and replay inputs](../../research/runtime/world-terrain-one-way-20261201.json).

#### View-zero terrain entry assembly shadow

The native assembler fills ordinary kind-33 terrain slots from the native
plan. PE32 supplies the insertion slots and caller-owned bindings, including
asset and cell identities, caller markers, and the physical row tail. The
recovered signed sort orders those entries alongside legacy actors and effects
using the original equal-depth permutation. The portable assembler accepts
empty terrain slots and never needs the original terrain row contents.

Run the bounded observation under the resident launcher.

```sh
MNM_LIVE_TERRAIN_HANDOFF=1 MNM_LIVE_TERRAIN_WORLD_CAPTURE=1 \
MNM_LIVE_TERRAIN_WORLD_ASSEMBLY_SHADOW=1 ./run-native.sh
```

Replay the paired `terrain-handoff/world.bin` and `world.bin.assembly` files
with the `mnm-verify-live-terrain-world` build target.

```sh
mnm-verify-live-terrain-world terrain-handoff/world.bin /path/to/game Realms/Celtic/Forest \
  --assembly-shadow terrain-handoff/world.bin.assembly
```

Both journals are capped at four view-zero Worlds each. The sidecar records
the optional reverse visibility pass and the exact input to the original
draw consumer. The verifier joins the records by World and tick, compares the
full ordered entries at consumer input, and independently checks ground-pick
coordinates, maximum depth and mixed submission slot when the selected depth
belongs to an admitted body. The visibility model checks the observed linked
cells' flag words. Asset and owner identities stay frame-local.

The Celtic Forest comparisons cover 16 Worlds and
23,410 native terrain entries in 24,084 mixed
queue entries. 5 Worlds ran original visibility,
with 84 hidden entries and 56
observed visibility flag changes matched. Ground picks matched on
16 Worlds. Replaying four retained mixed Worlds
matched 65 identified actor rows through sorting, including
55 with an equal-depth neighbor.
[Initial assembly evidence and paired inputs](../../research/runtime/world-terrain-assembly-shadow-20261130-final.json).

Two follow-up Apple M1 runs loaded a scripted actor roster and captured the
opening and a camera pan. All 12,975 final entries matched in order and in all
row fields at original draw-consumer entry across eight Worlds. The captures
included 107 identified original actor rows, 38 in Worlds that ran visibility.
The camera pan hid 58 queue entries and changed seven linked terrain flag
words. The identified actors stayed visible. A terrain entry tied in depth
with an actor during an active visibility pass. Swapping those entries or
changing an observed actor's visibility caused the replay to fail. All eight
ground picks matched. This read-only diagnostic covers the mixed queue up to
draw-consumer entry.
[Actor-rich evidence and paired inputs](../../research/runtime/world-terrain-actor-visibility-parity-20261130.json).

#### Live mixed queue pilot

Run the bounded comparison through the native terrain worker.

```sh
MNM_LIVE_TERRAIN_HANDOFF=1 MNM_LIVE_TERRAIN_WORLD_CAPTURE=1 \
MNM_LIVE_TERRAIN_WORLD_ASSEMBLY_SHADOW=1 MNM_LIVE_TERRAIN_QUEUE=shadow \
  ./run-native.sh --world-delivery independent
```

Select `MNM_LIVE_TERRAIN_QUEUE=sort` to allow later admitted Worlds to use
the host permutation after a matching original sort and a matching
consumer-entry observation. The pilot keeps all terrain and drawing
side effects at their original PE32 call sites. The staged
`terrain-handoff/queue.log` reports the host decisions and comparisons.
Add `MNM_LIVE_TERRAIN_WORLD_LAYOUT_SHADOW=1` to derive terrain positions
and bindings in the worker. The request groups compact legacy rows by
cell visit. The worker derives ordinary, linked, and kind-31 terrain rows
from the committed inputs and compares its complete order. In `sort` mode
this derived permutation supplies the admitted queue. The first World of
each map generation qualifies against the original sorter. The layout
diagnostic collects up to four Worlds per map and eight per process.
[Wire, evidence and write ownership](../../research/formats/world-terrain-queue-v1.md)

#### Automatic terrain queue shadow

```sh
MNM_LIVE_TERRAIN_QUEUE=auto ./run-native.sh --world-delivery independent
```

This opt-in observation runs alongside automatic direct terrain and the
published minimap light on the supported No-CD launch. PE32 submits a compact
map/light reference before view-zero traversal, then supplies the legacy rows
by visit and the original ordering and visibility witnesses. It publishes
through a bounded shared channel and continues rendering if that channel is
busy or unavailable. The original sorter executes for every World in this mode.
The staged `terrain-handoff/queue.log` reports snapshot and observation sizes,
ground picks, and exact queue and visibility comparisons.
[Compact request and observation contract](../../research/formats/world-terrain-queue-v1.md#automatic-direct-terrain-shadow)

#### Guarded terrain queue sort

```sh
MNM_LIVE_TERRAIN_QUEUE=auto-sort ./run-native.sh --world-delivery independent
```

Each admitted terrain revision starts with the original sort and an exact
consumer-entry comparison. Subsequent Worlds can commit the validated host
permutation. Original traversal and rendering consume those same raw rows.
Set `MNM_LIVE_TERRAIN_QUEUE_PROFILE=1` in both arms to compare engine cost,
wait and payload. [Qualification and measurement](../../research/formats/world-terrain-queue-v1.md#guarded-sort-on-the-direct-terrain-route)

#### Host mixed queue assembly with the cached terrain plan

```sh
MNM_LIVE_TERRAIN_QUEUE=auto-assemble MNM_NATIVE_TERRAIN_ASSEMBLY=1 \
MNM_NATIVE_TERRAIN_PLAN_WAIT=insertion ./run-native.sh --world-delivery independent
```

Each map revision first qualifies against the complete original sort and
consumer-entry observation. A later World with matching plan-backed terrain
appends supplies a visit layout, legacy rows and one depth key per original
slot. The host inserts terrain from committed map, camera and light inputs,
including linked rows and visits that emit no terrain. It checks the
reconstructed keys, ground pick and traversal flags. The recovered sort
produces the exact mixed permutation, including equal-depth ties.

PE32 validates the complete reply before applying it to the compatibility
queue. Busy, incomplete, stale or timed-out requests use the original sorter.
The original traversal and visibility retain their write sites and supply
the existing consumer. Plan-backed draw runs enter the resident World at
the usual import, before HUD. Set `MNM_LIVE_TERRAIN_QUEUE_PROFILE=1` to
record committed Worlds, mixed ties, wait and wire bytes.
[Compact mixed assembly contract](../../research/formats/world-terrain-queue-v1.md#host-mixed-queue-assembly)

#### One Forest World with host-built ordinary terrain instructions

```sh
MNM_LIVE_TERRAIN_QUEUE=auto-assemble MNM_NATIVE_TERRAIN_ASSEMBLY=1 \
MNM_NATIVE_TERRAIN_PLAN_WAIT=insertion MNM_NATIVE_TERRAIN_APPEND=2 \
./run-native.sh --world-delivery independent
```

The first admitted view-zero Forest World after original qualification
can use the host plan before the ordinary terrain appender arguments are
packed. Its original mixed sort and consumer provide the full queue
witness, including visibility and picking. Mode `1` records a control
at the same boundary using the original appender. Both capture one World
in `terrain-handoff/early-append.bin`, with the active resident generation
and nonce for joining the World and composed frame.

The probe leaves creature, effect, linked terrain and kind-31 appends at
their existing sites. The original pick continuation receives the
submission slot from the host-backed append. The original terrain flags,
draw history, visibility and consumer still apply their writes.
[Append boundary](../../research/formats/world-terrain-queue-v1.md#ordinary-terrain-argument-cutover) ·
[Paired Apple M1 result](../../research/runtime/world-terrain-early-append-m1-20261204.json)

#### One Forest World with host-built terrain cell visits

```sh
MNM_LIVE_TERRAIN_QUEUE=auto-assemble MNM_NATIVE_TERRAIN_ASSEMBLY=1 \
MNM_NATIVE_TERRAIN_PLAN_WAIT=insertion MNM_NATIVE_TERRAIN_APPEND=3 \
./run-native.sh --world-delivery independent
```

Mode `3` extends the one-World pilot to ordinary terrain admission and
row construction. The host sends one record per visited cell, including
empty visits and cells with linked terrain. PE32 checks their positions and
flags, writes the compatibility rows, applies the absent-sprite flags, and
uses the original mask tests and depth comparison for ground picking. Water,
actors and effects continue at their original visits. The original visibility,
consumer, draw-history and resident World import paths remain in use.

A cold or stale plan before the first visit keeps the original route. After
admission, missing or inconsistent visits end the session through the
existing failure path. This pilot captures one qualified World and stays
opt-in.
[Cell visit contract](../../research/formats/world-terrain-queue-v1.md#ordinary-terrain-cell-visit-cutover) ·
[Three-arm Apple M1 result](../../research/runtime/world-terrain-cell-visits-m1-20261205.json)

#### Continuous Forest terrain cell visits

```sh
MNM_LIVE_TERRAIN_QUEUE=auto-assemble MNM_NATIVE_TERRAIN_ASSEMBLY=1 \
MNM_NATIVE_TERRAIN_PLAN_WAIT=insertion MNM_NATIVE_TERRAIN_APPEND=4 \
./run-native.sh --world-delivery independent
```

Mode `4` qualifies a Forest map revision and terrain art through an original
consumer observation. Each later World can use a fresh visit reply.
Unqualified Worlds and candidates with a missing or unsuitable plan follow
the original terrain path. Once the adapter writes its first visit, a
failure before consumer entry ends the session. The original mixed sorter,
visibility, raster consumer and HUD import order serve the admitted Worlds.

Mode `4` runs without a full World capture by default. Optional
`MNM_LIVE_TERRAIN_QUEUE_PROFILE=1` records admitted Worlds and why other
Worlds followed the original route. Run
`tools/compare-live-terrain-queue.py --visit-admission SESSION` for counts.

For a correctness comparison, set `MNM_TERRAIN_APPEND_TICK` to one positive
advancing tick. The first qualified World captured at that tick records the
pre-sort queue, original visibility and consumer input in `early-append.bin`.
Mode `1` records the original appender control. Both arms can read the
corresponding native World pixels and join the displayed frame to its HUD
command interval. Use `MNM_TERRAIN_APPEND_VISIBILITY_FIXTURE=1` on both arms to
request the original visibility pass at the selected tick.
[Admission and profile contract](../../research/formats/world-terrain-queue-v1.md#continuous-forest-terrain-cell-visits) ·
[Apple M1 admission result](../../research/runtime/world-terrain-continuous-visits-m1-20261210.json) ·
[Paired Apple M1 timings](../../research/runtime/world-terrain-continuous-performance-m1-20261210.json)

#### Forward mixed terrain placements to the resident World

```sh
MNM_LIVE_TERRAIN_QUEUE=auto-forward MNM_NATIVE_TERRAIN_ASSEMBLY=1 \
MNM_NATIVE_TERRAIN_PLAN_WAIT=insertion ./run-native.sh --world-delivery independent
```

The terrain worker builds one plan for the turn. Compatibility appends,
mixed assembly and the resident terrain resolver share its body ordinals.
The first qualifying observation for a map revision still compares the full
queue through original consumer entry. Later requests retain the legacy visit
layout, ground pick and flag witness. They omit the per-slot depth witness
and make no synchronous sort request.

The worker publishes terrain body ordinals by mixed slot directly to the
resident source catalog. PE32 still sorts its compatibility rows and supplies
the slot bindings for original draw callbacks. The resident decoder uses the
host placements if the complete plan agrees with those bindings when decoding
begins. A late or incompatible publication keeps the ordinary plan route for
that World. The existing import preserves the position of legacy draws and
later HUD commands. The resident report counts forwarded Worlds and draws.
[Forward assembly contract](../../research/formats/world-terrain-queue-v1.md#forward-mixed-terrain-placements)

#### Reuse a ready mixed order

```sh
MNM_LIVE_TERRAIN_QUEUE=auto-ready MNM_NATIVE_TERRAIN_ASSEMBLY=1 \
MNM_NATIVE_TERRAIN_PLAN_WAIT=insertion MNM_NATIVE_TERRAIN_DRAW_BYPASS=1 \
./run-native.sh --world-delivery independent
```

After a full comparison for the map revision, the worker can publish the
mixed permutation for reuse. The original owner checks the ready reply
against the current insertion-order depth keys, with the full ordered vector
used to preserve equal-depth ties. A match skips the original sort and the
new per-visit layout and flag witness. The owner copies the current complete
rows into that order. Picking, compatibility row construction, visibility
and draw-time writes still run at the original sites, and the resident import
still precedes HUD.

A different key, incomplete plan or unavailable lease keeps the original
sort for that World. A key mismatch requests a fresh qualified observation
on a later World. Switching modes is opt-in at launch. This mode adds no
sort-reply wait. Cached terrain plan pickup retains its existing timing
policy.

Use `MNM_LIVE_TERRAIN_QUEUE_PROFILE=1` and
`python3 tools/compare-live-terrain-queue.py --world-phases SHIPPING FORWARD READY`
to compare the same observed advancing workloads. It records elapsed
traversal, plan pickup, original sort and visibility. The cadence trace
supplies the full World and pacer boundaries.
[Reply and commit contract](../../research/formats/world-terrain-queue-v1.md#reuse-a-ready-mixed-order)

#### Bypass the ordinary raster call on shipping one-way terrain

```sh
MNM_NATIVE_TERRAIN_DRAW_BYPASS=1 ./run-native.sh --world-delivery independent
```

The pinned ordinary terrain call can use a prepared one-way source. The
splice checks the current World owner and row, frame bytes, live palette,
clip and raster workspace. It publishes the cell placement at the same point
in the command stream and commits the recovered caller state. A refusal
returns to the existing call. Cold sources continue through the shipping
source-miss path.

The resident report counts the spliced placements in
`native_terrain_bypassed_draws` and includes them in the one-way total.
Compare against the same launcher with `MNM_NATIVE_TERRAIN_DRAW_BYPASS=0`.
The option ships disabled while the hardware performance and live parity
gates are evaluated.

#### Record the resident reference route

Use the normal resident launcher with stage profiling, source chunks and
reference recording enabled. Leave `MNM_LIVE_TERRAIN_QUEUE=0` for the
shipping one-way cell route. Run each arm with its own output file.
Select the splice with `MNM_NATIVE_TERRAIN_DRAW_BYPASS=1` in the candidate
and use `0` in the control.

```sh
MNM_LIVE_TERRAIN_QUEUE=0 \
MNM_RESIDENT_STAGE_PROFILE=1 \
MNM_RESIDENT_PROFILE_CAPTURE="$PWD/working/reference-worlds.bin" \
MNM_RESIDENT_CAPTURE_SOURCE_CHUNKS=1 \
MNM_RESIDENT_CAPTURE_MAX_WORLDS=128 \
MNM_RESIDENT_CAPTURE_REFERENCES=1 \
  ./run-native.sh --world-delivery independent
```

The `MNMPROF5` tape keeps the original cell, creature and effect references.
After normal Quit, the renderer publishes a nonce-paired `.refs` file with the
immutable terrain entries, body frame directory and published palettes. The
resident report records catalog publication and errors. The tape retains source
chunks through the final captured World until the next World begins. The mode
requires a limit of 1–256 Worlds and bounds the tape to 64 MiB stored and
512 MiB decoded. The standalone capture modes keep their existing behavior.

Build the optional `mnm-replay-resident-references` target in the Qt build.
Run it with the tape path and the matching installed asset root on hardware
OpenGL. It checks the pairing, resolves the original references and emits
ordered input and GPU image digests for the resident World surface and later
source chunks that write to it. These checkpoints cover the resident canvas.
For the composed HUD, also set the existing
`MNM_ACCEPTANCE_CAPTURE_DIRECTORY` and `MNM_ACCEPTANCE_CAPTURE_ID` variables.
In this mode the acceptance viewport records one GPU image digest per
captured generation, and the export log identifies its sealed World.
Keep this instrumentation disabled during timing trials.

#### Compare the cell splice on the same World

Enable `MNM_TERRAIN_SPLICE_WITNESS=1` with the one-way cell splice and a
reference-enabled resident capture. At an admitted ordinary cell call,
the diagnostic runs shipping admission and preparation before the splice
commits. The shipping witness includes the cell and catalog handle,
projection and clip, shade, and a source checksum. It also reports differences
in prepared workspace, AX, flags, or saved coordinates. The splice publishes
one placement and applies the caller state once.

The producer writes `terrain-splice-shipping-0000.bin` under the owned
resident scene directory. The witness binds to the capture nonce, World
generation, and producer sequence. It covers up to the first 256 Worlds.
The paired replayer joins every captured splice to that shipping witness,
replays the two ordered source streams into separate resident OpenGL
surfaces, and compares pixels after each World import and composed
presentation. It reports the first differing World and sequence. Supply the
straight concatenation of the command collector's decompressed `fragment`
payloads as `COMMANDS.raw`.

```sh
mnm-replay-resident-references CAPTURE INSTALLED_ASSETS SHIPPING_WITNESS COMMANDS.raw
```

Use this mode for correctness runs. Measure timing in separate launches
with the witness, reference tape, and command collector disabled. The
paired scope starts at the original raster caller. The one execution of
PE32 queue assembly, visibility, and ground picking supplies both arms.

#### Qualify an actor-heavy World for a paired hardware run

The Forest guard fixture uses the existing 22 creature placement markers.
The five flyer placements use ground bodies, and the original script deploys
the roster as guarded Wandering creatures. Stage it only in a private copy
of the installed game. The helper checks the script and event file preimages.

```sh
PYTHONPATH=tools python3 -B tests/stage-actor-world-fixture.py working/actor-world/actor-game
```

Use the original writer to make a checkpoint, then restore the same save
and sidecars in two independent shipping launches. Collect the view-zero
queue profile, advancing update and pacer trace, and resident reference
capture. Replay each capture on Apple M1 OpenGL. Keep the hover coordinate
fixed across launches when collecting composed viewport hashes.

`tools/qualify-actor-world.py` reads the compact launch database
(`arm(arm, payload, sha256)`) and the adjacent `ARM/replay.json` files.
It joins ordered World generations to view-zero queue rows and advancing
engine ticks. A matching window requires the same restored checkpoint,
World and row metadata, mixed order fingerprint, ordered draw digest, and
GPU image digest. The default actor pilot requires 60 consecutive matches,
at least 20 nonterrain rows per update, and a mixed terrain/nonterrain
equal-depth tie in the window. Pass `--splice` to compare a qualified
shipping capture with a splice capture. Measure performance in separate
capture-off runs using the qualified window.

The first two independent Forest guard restores on Apple M1 OpenGL
shared 47 advancing ticks and yielded zero exact matches. Both retired
normally. The terrain splice remains opt-in. [Forest guard results and
limits](../../research/runtime/actor-world-repeatability-m1-20261204.json)

#### Use a ready terrain plan on the one-way route

```sh
MNM_NATIVE_TERRAIN_ONE_WAY_PLAN=1 MNM_NATIVE_TERRAIN_DRAW_BYPASS=1 \
./run-native.sh --world-delivery independent
```

The opt-in source worker reads the committed map and published light while
PE32 traverses view zero. After the original sort, PE32 checks for a complete
reply once. The current World turn, map generation, terrain revision, light
serial, game tick and exact ordinary terrain rows must agree. Warm prepared
sources and matched rows can use the compact placements and guarded raster
splice. Other draws retain their original queue position. A cold, late or
stale reply leaves the entire World on the usual one-way placement route.

Keep the original queue for this experiment. PE32 owns append, sort, ground
picking, visibility and draw-side state, and the resident import still precedes
HUD. The ready table is available through the World acknowledgement. A
camera-only redraw creates a fresh turn, map or revision changes require a new
plan, and worker loss leaves the source fallback available. The launcher
defaults to shipping one-way terrain.

#### Bypass the ordinary terrain producer callback

```sh
MNM_LIVE_TERRAIN_QUEUE=auto-forward MNM_NATIVE_TERRAIN_ASSEMBLY=1 \
MNM_NATIVE_TERRAIN_PLAN_WAIT=insertion MNM_NATIVE_TERRAIN_DRAW_BYPASS=1 \
./run-native.sh --world-delivery independent
```

The checked ordinary shaded kind-33 call can take the prepared plan directly.
The adapter validates the live frame and palette and applies the recovered
caller workspace and AX result. The resident renderer expands the ordinal
with the same plan, at the existing position in the mixed World stream.
A single ordinary placement uses 12 bytes. Consecutive plan ranks still
form 20-byte runs. Resident reports count all bypassed draws and the individual
placements that saved four bytes each. Original traversal, visibility, clip
setup and the continuation keep their ownership. Cold catalog entries, other
raster modes and unavailable bindings continue through the ordinary producer.
[Call, packet and lifetime contract](../../research/formats/world-terrain-queue-v1.md#ordinary-terrain-draw-bypass)

### Resident live player

Set `MNM_LIVE_SCENE_MANIFEST` to an absolute SceneSession manifest path and use
`./run-native.sh --world-delivery independent` with the standard automatic
terrain cache and shared minimap light publication. The host uses the
manifest's one-layer creature and effect profiles to bind installed SPR/ANI
resources. The snapshot selects the current display frame. The terrain binding
is resolved from the committed map label, and the original camera and viewport
supply the frame geometry. The resident report under the staged game directory
records decoded snapshots, SceneSession frames, the longest run of consecutive
SceneSession frames and counts by fallback reason under `live_scene`. An entity
refusal reports its type, owner, footprint and sprite revision.

To try the Forest Quick Battle roster, run from the repository root.

```sh
MNM_LIVE_SCENE_MANIFEST="$PWD/apps/scene-session/profiles/forest-quick-battle.json" \
  ./run-native.sh --world-delivery independent
```

The Forest manifest uses the stock creature footprints and installed palette
settings. The live footprint, complete normalized sprite catalog and selected
display frame must match the configured binding. Set `MNM_LIVE_SCENE_COMPARE_FRAMES`
to a number from 1 through 32 for a diagnostic run. The resident report
compares RGB565 pixels inside the viewport against the compatibility output
from the same World generation. Comparison adds two GPU readbacks per sample.

The SceneSession image supplies the World viewport to the resident import
command. The same GPU frame retains the compatibility renderer's pixels outside
that viewport. Later HUD and UI commands run in their existing order.
See the [wire and lifecycle contract](../../research/formats/live-scene-world-v1.md)
for the currently admitted paths and validation limits.

#### Forest viewport presentation pilot

For the verified Celtic Forest save at 800×600, enable the full snapshot
presentation path with the Forest manifest and independent World delivery.

```sh
MNM_LIVE_SCENE_MANIFEST="$PWD/apps/scene-session/profiles/forest-quick-battle.json" \
MNM_LIVE_SCENE_FOREST_PRESENT=1 ./run-native.sh --world-delivery independent
```

The pilot publishes version 24, including the mixed-cell plan inputs,
shadow clipping, small RGB565 copy, blended and additive particles, and each
creature body's normal or blue-tinted palette selection. At World queue
entry the game also supplies the picked creature slot, if any. SceneSession
adds 32 to the quantized body shade (capped at 127) and uses the red palette
for a different owner. Shadows and owner icons keep their own shading.
The original game still performs picking. Versions through 19 carry no hit.

Since version 21 the snapshot carries displayed artifacts in cell link order and the
artifact under the pointer. SceneSession resolves each pose against a
registered sprite bank. For each eligible cell it submits the artifacts
after effects and before creatures. Even an offscreen sprite can change
the relative order of particles at equal depth. See the
[wire layout](../../research/formats/live-scene-world-v1.md#linked-artifacts-version-21)
for admission and shading limits.

[Version 22](../../research/formats/live-scene-world-v1.md#secondary-creature-printers-version-22)
also carries each creature's two secondary printer selectors. SceneSession
uses them to queue distortion passes with the body's frame and anchor. It
computes the row offsets from the snapshot tick. Earlier packets leave both
printers absent. An unsupported secondary printer on a submitted creature
refuses the candidate for that World.

[Version 23](../../research/formats/live-scene-world-v1.md#world-terrain-tint-version-23)
supplies the current underwater terrain tint. The same Forest sprite bank
can use different coefficients at the opening and at later checkpoints.
SceneSession refreshes the terrain tables when the tint or terrain sprite
revision changes. At shade −127 the fast terrain copy stays black unless
horizontal clipping triggers a retry with the underwater palette selector.
Earlier packets use the profile's tint. This leaves
creature and effect palette selection unchanged.

[Version 24](../../research/formats/live-scene-world-v1.md#extensible-tagged-sections-and-4-view-scope-version-24)
switches live presentation to an extensible TLV section trailer (so future
descriptors add section tags instead of one-off wire versions):
- Tag 1 carries the global effect-blend flag (`0x6de6e1`) and per-effect
  pre-traversal draw state (`SpritePrinter`, `LightSourceAffected`, visibility,
  always-visible, and read-only height-clip status), including special effect
  bags `0x17` (falling terrain block) and `0x21` (totem/guardian marker).
- Tag 2 carries SM09 creature visual descriptors (haste/afterimage flags,
  read-only target marker state, selection corners, task icons, secondary
  attachments, and vertical health bars).
- Tag 3 carries extended creature state: full 7-mode palette indices (`0..6`
  via `CFG/Encrypted/tables.cfg`), underwater sink delta (`+0xcff`), Levitate
  jitter (`+0x798`/`+0xa0`), electrocution history frame override (`+0x855`),
  secondary shade reset (`+0x821`), and box-selection eligibility.
- Tag 4 carries extended particle descriptors (`MNM_LSW_PT_EXTENDED`): Cure
  (`Cure.spr`), Subvert (`Subvert.spr`), fading gibs (`Creatures/BodyParts/*.spr`),
  and arbitrary `1..64` colour/additive rectangles.
- Tag 5 carries `kind == 9` 3D trail segments (`Lines.spr`, `0x4e0480`/`0x4dfd00`/
  `0x4df9a0`/`0x4df840` voxel clip and Bresenham additive stamping).
- Tag 6 carries scene controls: `runVisibility` (`0x4fd3d1..0x4fd42e`), mode-3
  rectangle box-selection (`0x6903e8 == 3`, `0x690438`), destination clip
  padding (`0x6e1f70`/`0x6e1f74`), and `highRes` (`0x6de6d5`).

Descriptor-backed creatures and effects resolve their sprite banks directly by
catalog hash without hardcoded per-type tables (`profiles/forest-quick-battle.json`
keeps `"types": []`). `SceneSession` maintains session-owned per-creature visual
history rings, implements the complete `0x5002a0` sprite printer set (`0..7`,
`10..34`) for artifacts, effects, and creatures, handles two-pass underwater
bottom-split clipping and padded clip destinations, adopts the pre-World GPU
canvas via `SceneStart::retainedCanvas` without GPU readbacks, and supports all
four camera views (`0..3`) across any realm path. Earlier packets retain their
legacy layouts and profile fallbacks.

By default (`MNM_LIVE_SCENE_FOREST_PRESENT=1` with `MNM_LIVE_SCENE_COMPARE_FRAMES`
unset or `0`), the host uses **host-side bypass**: `SceneSession` renders
directly on the resident `GlBlitter` at `MNM_PRODUCER_QUEUE_ENTRY`, skipping
compatibility World draw decoding, binding, and GPU submission in
`WorldRollingSession` with zero GPU readbacks and zero 480k-pixel CPU diffs
(non-World surface/palette producer updates still apply so any refused frame
falls back seamlessly to compatibility rendering on that World, and PE32 still
owns game-side picking and simulation side effects). Partial viewports preserve
outside-viewport pixels via GPU-to-GPU surface copy with zero readbacks.

Set `MNM_LIVE_SCENE_COMPARE_FRAMES=1..96` to opt into **diagnostic pixel-diff
mode**: the native player renders both the compatibility frame and the candidate
`SceneSession` frame (on a separate shared GL context), checks the complete
composed RGB565 frame via two GPU readbacks and a full-viewport pixel diff
before selecting it for import, and falls back to the compatibility frame on any
pixel difference. `MNM_LIVE_SCENE_COMPARE_FRAMES` also sets the cap (1–96) on
per-World import records retained in `samples` and `reload_samples`.

Set `MNM_LIVE_SCENE_PE32_DRAW_BYPASS=1` alongside `MNM_LIVE_SCENE_FOREST_PRESENT=1`
(with `MNM_LIVE_SCENE_COMPARE_FRAMES` unset or `0`) to also bypass the PE32
draw-queue consumer loop (`0x5002a0`) on admitted Worlds whose v24 snapshot is
published and valid. Pre-consumer traversal, picking, and simulation side
effects, SM12's exact three-vtable kind-8 particle-RNG parity, and post-consumer
queue retirement, active target-marker clear, deferred camera rotation, and
ambient water audio all remain active, while PE32 skips the 16-bit software
blitter/capture loop and emits an explicit zero-raster scene-bypass batch
(`MNM_WORLD_BATCH_SCENE_BYPASS`, `MNM_WORLD_RETURN_SCENE_BYPASS`). Unavailable
snapshots fall back per World to original `0x5002a0`.

Set `MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS=1` alongside
`MNM_LIVE_SCENE_PE32_DRAW_BYPASS=1` and `MNM_LIVE_SCENE_FOREST_PRESENT=1`
(with `MNM_LIVE_SCENE_COMPARE_FRAMES` unset or `0`) to also bypass PE32
original-drawing production, queue sorting, and reverse-visibility occlusion
(`0x4f8960` across all four camera views, `0x545990` particles, `0x4e0f50`
trails, `0x4fff60` sort, and `0x5015f0` sweep) via SM14's guarded state-only
visitor (`runtime/terrain-handoff/world_producer_guarded.h`). Zero draw-queue
rows are submitted (`queue.count == 0`) while gameplay-coupled side effects
(occupancy bit 0, effect unlink/cut, local sight discovery, terrain/artifact/
creature/Raise-Dead/box picking, SM12 particle-RNG parity, deferred camera
rotation, active target-marker clear, and ambient water audio) remain active
and PE32 emits `MNM_WORLD_BATCH_FULL_SCENE_BYPASS` /
`MNM_WORLD_RETURN_FULL_SCENE_BYPASS`. Unavailable Worlds fall back per World
to the unmodified PE32 producer path.

`live_scene.forest_presentation` in the resident report records `host_bypass`,
`host_bypass_worlds`, `pe32_draw_bypass`, `pe32_producer_bypass`,
`diagnostic_pixel_diff`, `draw_profile` (per-World `prepare_ms_per_world`,
`render_ms_per_world`, `present_ms_per_world`, and `ResourceCache`
hit/upload/eviction/frame/surface counters), native/compatibility/resumed
imports, per-view native frame counts (`views`), normalized realm counts
(`realms`), and SM09 overlay counts (`sm09_overlays`), alongside
`pe32_draw_bypassed_worlds` and `pe32_producer_bypassed_worlds` at the top
level. Leave shadow and terrain/creature batch options off when using
`MNM_LIVE_SCENE_FOREST_PRESENT=1`.

By default, `LiveSceneWorldPlayer` enables indexed GPU sprite atlasing
(`indexedAtlas=true`, `atlasFrames=4096`), colour-rectangle, additive,
small-sprite, and displacement batching, single-pass `SceneSession::render`
budgets, zero-copy terrain/edit reuse, O(1) sprite-bank binding caches,
unchanged-camera skip, and move-based `SceneRenderer::beginFrame` submission.
Set `MNM_LIVE_SCENE_OPT_BASELINE=1` to force the legacy unoptimized 24-frame
non-atlas path for matched-binary paired benchmarking.

#### SceneSession terrain in the resident draw stream

Set `MNM_LIVE_SCENE_TERRAIN_BATCH=shadow` with the manifest to compare an
ordinary view-zero terrain plan at the one-way placement boundary. Set it
to `1` to use the checked plan in the production resident draw stream.

```sh
MNM_LIVE_SCENE_MANIFEST="$PWD/apps/scene-session/profiles/forest-quick-battle.json" \
MNM_LIVE_SCENE_TERRAIN_BATCH=1 ./run-native.sh --world-delivery independent
```

This mode prepares terrain without requiring SceneSession profiles for the
World's actors and effects. It compares cell identity, frame, projected
anchor, resolved shade and normalized SPR bytes against every one-way
placement before drawing. The placement supplies the mixed operation
position, raster clip and already verified palette table. The resident
renderer consumes the substituted terrain in its existing canvas alongside
the remaining operations. A missing publication or a difference leaves the
complete resident stream available. The report records compared Worlds,
applied Worlds and applied draws under `live_scene.terrain_batch`. The first
refusal in a World identifies the operation and cell when available.

The batch uses the existing PE32 emission, ownership acknowledgement
and return validation. Terrain batch modes draw directly to the resident
surface. The opt-in viewport overlay uses
`MNM_LIVE_SCENE_TERRAIN_BATCH=0` or an unset value.

Replacement mode `1` publishes version 4. It binds the acknowledged map
revision and the existing light publication, then adds changed definitions
and flags from the view-zero camera footprint. The PE32 scan respects
wrapped map coordinates and the inclusive cut. It skips actor and effect
capture, allocation hooks and the full live catalog comparison. The host
applies the deltas over the borrowed map for that World, with no synchronous
terrain planner exchange. The recovered terrain planner computes the ordinary
body plan without building a full scene queue. The adopter matches each
visible placement to an unused body in the plan before admitting the whole
World. The canonical raster already carries the checked frame bytes, anchor,
clip, palette lease and mixed order, so it goes directly to the existing
resident draw pass. The renderer can reuse its last plan when the map lease,
camera, viewport, asset binding, terrain overrides and complete light inputs
match exactly. Every World still checks its own placements. Map retirement
releases that plan.

Set `MNM_LIVE_SCENE_TERRAIN_CHECK=reference` with mode `1` for a fresh plan and
per-World restaging, or set it to `bypass` to decode the identical sideband and
draw the native one-way stream without the terrain check. The diagnostic
controls keep creature mode and the ACK contract. With
`MNM_NATIVE_FRAME_TRACE=1`, the terrain report records per-World plan, check,
draw and ready-to-import wall times, and marks plan reuse and admission. The
bounded timing table records up to 4096 imported Worlds. Delta traffic and
route counts remain in the terrain batch report.

Use `committed` to compare the 180-byte version 2 record on the same build.
Mode `full` runs the rich replacement and `shadow` compares without
replacing placements.

Set `MNM_LIVE_TERRAIN_QUEUE_PROFILE=1` in all three arms and compare the
staged session directories with
`python3 tools/compare-live-terrain-queue.py --scene-preparation DEFAULT FULL COMPACT`.
For the normal default arm, leave both SceneSession variables unset.
The profile measures PE32 from before scene publication through consumer
entry and includes a separate scene-publication bracket. It measures
adjacent advancing updates independently of those brackets.

#### Qualifying committed terrain and committing a complete native plan

The `shadow` mode evaluates the same World's visible one-way placements with
the rich live-cell snapshot and with the acknowledged map alone. Both passes
use the same camera, viewport and light publication. A placement that fails
with the acknowledged map and matches when live edits are applied counts as
`fixed_by_live_edits`. The report keeps the first failed operation and cell,
the expected frame, anchor and shade, and up to eight planned entries for that
cell. A difference that persists is recorded for further planner or input
review. Shadow evaluation leaves the live stream's operation order intact.

The opt-in automatic direct planner uses the same recovered view-zero terrain
planner as the assembly verifier. Select it with
`MNM_NATIVE_TERRAIN_ONE_WAY=0 MNM_NATIVE_TERRAIN_PLAN_WAIT=insertion` on the
normal resident launcher. The PE32 adapter writes checked compatibility
slots at the original appender sites. It enables plan-backed raster
references only when all planned body insertions match. An incomplete plan
uses the regular raster route for that World. The original traversal, mixed
sort, visibility, ground-pick and consumer write sites retain ownership.
The resident World import and later HUD commands consume the same ordered
stream. The live report counts Worlds that carry at least one plan-backed
terrain placement.

[Forest measurements and qualification](../../research/runtime/ledger/archive-2026-10-to-12.md#committed-terrain-qualification-and-native-plan-admission)

#### Creature bodies in the same resident stream

Set `MNM_LIVE_SCENE_CREATURE_BATCH=shadow` with compact terrain mode `1` to
compare supported creature placements. Set the creature option to `1`
to use checked placements in the resident draw stream.

```sh
MNM_LIVE_SCENE_MANIFEST="$PWD/apps/scene-session/profiles/forest-quick-battle.json" \
MNM_LIVE_SCENE_TERRAIN_BATCH=1 MNM_LIVE_SCENE_CREATURE_BATCH=1 \
  ./run-native.sh --world-delivery independent
```

Version 5 appends the version 3 pose layout after the terrain deltas. It
carries one pose for each supported body that the existing native
asset-reference route emits. It uses the actor allocation identity, installed
frame reference, cell anchor and pose from the ordinary appender. SceneSession
computes the projected anchor and depth, then checks the matching resident
draw sequence and raster anchor. It uses the resident sprite and palette
lease. PE32 continues to determine render order, visibility, clipping and
game-side writes. Terrain and creature admission are independent within a
World, so a failed terrain check does not prevent a valid creature draw.

The first slice covers the primary view-zero kind 3, 4 and 5 body calls
for the width-one, non-route pose domain. Untagged draws, including
attachments, trails and special visuals, use the existing stream.
`live_scene.creature_batch` records publication, comparison, replacement
and refusal counts, plus checked neighboring kind-33 terrain depth ties.
Leave the creature option unset for the terrain-only profiling command.

#### Comparing against the original renderer

The migration target is SceneSession producing the ordered resident World
from committed semantic inputs and cached resources. That boundary lets the
host prepare the draw list, visibility and mixed ordering and submit the
result before the later HUD commands. Each cutover also needs an explicit
owner for game-side picking, draw history and other writes. The current
terrain and creature pilots validate parts of the plan against PE32's
existing output and keep the original assembly on the live route. The
`full` setting selects the rich terrain capture used as a comparison control.

For a bounded comparison of the mixed scene produced from the game snapshot,
load a Celtic Forest save through the independent resident player:

```sh
MNM_LIVE_SCENE_MANIFEST="$PWD/apps/scene-session/profiles/forest-quick-battle.json" \
MNM_LIVE_SCENE_SHADOW=1 MNM_LIVE_SCENE_COMPARE_FRAMES=6 \
./run-native.sh --world-delivery independent
```

Leave the separate terrain and creature batch settings unset. The native
candidate takes the pre-traversal camera, terrain and edits, light, and fixed
creature and effect frames. It derives the mixed draw plan and ground pick
from those values. The original queue is observed at consumer entry and the
resident player presents its ordinary World image. The candidate uses a
separate OpenGL context and surface budget. The bounded
`live_scene.shadow.samples` report records the first differing queue
ordinal, hidden rows, equal-depth neighbors, ground XYZ and maximum depth
at the same pointer, and the same-generation World RGB565 pixel differences.
The queue comparison covers depth, anchors and kind in original consumer
order. A ground pick is an observation and performs no game write.
The per-kind membership report counts matching anchors and matching
depth-and-anchor tuples before comparing original and candidate order.
Within-kind ordinals show ordering differences even when other draws shift
the whole queue.
See the [shadow witness contract](../../research/formats/live-scene-world-v1.md#mixed-scene-shadow-witness-version-6).

Set `MNM_LIVE_SCENE_CELL_CREATURES=1` with the shadow settings to exercise
the creature cell snapshot. The source supplies the terrain occupant and
ordered secondary pool slots, player visibility, pose residual and route,
art facing, combat target layer, and the selected body and shadow kinds. SceneSession takes the
same terrain visits used by the candidate and resolves creature admission
and draw coordinates from the source fields. The resident renderer continues
to present the original World during the comparison. See the
[cell creature format](../../research/formats/live-scene-world-v1.md#cell-creature-state-versions-7-and-8).

Set `MNM_LIVE_SCENE_CELL_CREATURES=2` to include owner icons in the Forest
shadow comparison. The native planner uses the admitted actor's first ANI
attachment, selection and action state, current published lighting, and the
army marker selector. The player binds the installed marker sprite catalog
against its published revision.
See the [owner icon format](../../research/formats/live-scene-world-v1.md#creature-owner-icon-state-versions-9-and-10).

Set `MNM_LIVE_SCENE_CELL_CREATURES=3` to include the World particle pool.
SceneSession derives the kind-8 fly rows from pre-traversal position,
visibility, camera and clip state. The candidate uses the installed fly
sprite bank and a copy of the original random state.
See the [particle pool format](../../research/formats/live-scene-world-v1.md#world-particle-pool-versions-11-and-12).

Set `MNM_LIVE_SCENE_CELL_CREATURES=4` with the Forest shadow settings to
build the mixed queue by traversal visit. Each visit emits terrain, linked
cell effects and creature rows. Kind-8 particles append after the visits.
The shadow report compares the candidate and original before sorting and
at the original raster consumer. See the [mixed queue format](../../research/formats/live-scene-world-v1.md#mixed-cell-queue-versions-13-and-14).

Set `MNM_LIVE_SCENE_CELL_CREATURES=5` to include the original clip layer
for kind-1 projected shadows. SceneSession derives each shadow's lower
edge from the actor's fine height and its resolved sprite. The shadow
comparison can also record the first differing raster prefix. Set
`MNM_LIVE_SCENE_RASTER_TICK` to one World tick while running mode 4 or 5.
The diagnostic records the raster comparison and a summary of observed
RGB565 words in the resident report.

The Forest profile's ordinary type-5 and type-19 effects use the current
view-zero cell visit. SceneSession derives the anchor and wrap contribution
from the camera, the effect's cell and fine position, and the displayed ANI
offset. The profile selects ordinary kind 31 for type 5 and half-blended
kind 4 for type 19. Eight retained Forest Worlds match all 14 rows in these
two effect cohorts. See the [scoped replay](../../research/runtime/ledger/archive-2026-10-to-12.md#forest-effect-rows-from-the-world-snapshot-2026-12-11).

The Forest type-8, type-2 and type-13 effects each use one kind-2 queue
row. Their screen anchors follow the same visit and fine residual. Type 8
sorts at the cell centre and layer height, advancing each axis that lands
on a 32-unit boundary, while types 2 and 13 keep their fine-position depth
and use unlit shade (`lit: false`, matching `effects.cfg` `LightSourceAffected = FALSE`).
The profile assumes the four-frame blend setting. SceneSession validates
a contiguous indexed group, sorts and tests visibility once, then draws
the base and three more frames with 75%, 50% and 25% source weight.
Each frame keeps its own origin and palette. The packet does not identify
the global blend setting or per-instance printer. The comparison gate still
controls presentation.

Owner-0 type-4 projectiles in the restored Forest checkpoint also use kind
31 and the current cell visit. The restored-World replay checks the entire
queue for those frames, including the projectile's placement and order.

The Forest baseline compares the original renderer in Wine with the native
resident renderer and the same resident renderer with compact terrain and
creature preparation enabled. The original-display Qt menu fixture accepts
`MNM_ENGINE_CADENCE_TRACE=1` and the same optional
`MNM_ENGINE_CADENCE_CPU=1` used by the resident fixture. The original-renderer
diagnostic stages the same no-draw-skipping settings used for the native
comparison. It keeps original drawing and presentation. The common clock
samples advancing engine updates, which are distinct from displayed FPS.
See the [measured baseline and limitations](../../research/runtime/ledger/archive-2026-10-to-12.md#2026-12-01--scenesession-baseline-against-the-original-renderer).

## Celtic Plains wizard battle

Build the viewer with Qt 6.8 and the installed assets. All commands run from
the repository root. The last command resumes a previously saved battle.

```sh
cmake -S apps/scene-session -B working/battle -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ -DBUILD_TESTING=OFF -DMNM_ENCOUNTER_SCENE_CHECKS=ON -DMNM_BATTLE_PLAYER=ON
cmake --build working/battle --target native-encounter native-encounter-viewer native-scene-session battle-player skirmish-player encounter-scene-test
working/battle/native-encounter-viewer --battle working/game-clean
working/battle/native-encounter-viewer --mana-battle working/game-clean
working/battle/native-encounter-viewer --veterancy-battle working/game-clean
working/battle/native-encounter-viewer --commander-battle working/game-clean --seed 3
working/battle/native-encounter-viewer --roster-battle working/game-clean --seed 17
working/battle/native-encounter-viewer --battle working/game-clean working/fight.mnw
```

The battle starts paused. Press **Play** to run, **Pause** to inspect a frame
or **Step** for one tick. Arrow keys pan. Click an exposed unit to inspect it.
Blue units are yours. Right-click a reachable stand to move, or an exposed
enemy to attack. Shift-right-click while moving to append another move or an
attack. You can issue orders during playback. A plain accepted order replaces
the queue. A gold border marks the selected unit.

**Summon Crocodile** calls a creature to a legal stand near your wizard.
**Cure** needs an injured ally and **Magic Sphere** needs an enemy in range
with a clear shot. Click the target after choosing the spell. Escape cancels
aiming. Costs come from the installed spell data. Each side has one reserved
summon slot. The original `--battle` mode has no active mana producer.
Victory and defeat depend on which wizard dies. The final frame stays available
for inspection and saving.

**Save** and **Load** pause play. A battle save includes the simulation,
orders, mana, effects and AI continuation. Loading starts at the default
camera with your wizard selected if alive. A save restores its battle mode
and seed. **Restart** replays the current battle from tick zero, ignoring
unapplied edits in **Seed**. Enter a number from 0 to 4294967295 and press
**New battle** to change the seed. Each battle mode also accepts `--seed N`
in place of the save path. The default remains 17. Seeds vary the native
random streams on the same crop with the same starting positions.

The player is owner 0.
Owner 1 keeps the wizard planner and the ordinary planner rooted at creature 4.
The human wizard retains spell and mana state but receives no automated tasks.
The normal mixed planner command still runs both sides automatically.

### Controlling the Place of Power

In `--mana-battle`, select a friendly unit and right-click the center of
the gold diamond at (1, 4). Try summoning a Crocodile and sending it there
before pressing Play. The diamond turns blue when one of your units holds it
and red when the enemy does. The bar below the spells shows the holder,
income and ticks to the next payout. You can attack an enemy holder.

A living unit must have its position on the marked stand (1, 4, 3). A large
body merely overlapping it does not count. Leaving or dying releases the
stand immediately. The sole controlling side earns five mana every five
simulation ticks, capped at the wizard's maximum. Control is sampled before
movement on each payout tick. Pausing, panning and loading do not pay mana.
The enemy assigns its second starting Crocodile to the objective, checking
every 20 ticks starting on tick one. Movement and combat still use native
orders. This is an authored rule for the installed crop.

The checkpoint identifies this mode with `MNMPOW01`. It carries the same
installed inputs and command state as the standard wizard format. The
saved positions, health and wizard clock determine ownership and the next
payout. Use a viewer that understands this mode to open these saves.

The 32×32 CPsec01 crop retains its sealed navigation boundary. The renderer
restores art hidden solely by the seal. The wrapped crop can still show seams
where the heights at opposite edges differ. Lighting, camera rotation,
original interface parity and the rest of the spellbook are outside this view.

### Commander controls

Start with `--commander-battle` for the veterancy battle with the command
bar open. **C** toggles the bar in any human wizard battle. A loaded save
keeps its own rules.

- Drag over exposed Crocodile sprites to select a group. Shift-click adds or
  removes a blue Crocodile. **Select all** includes your living summon and
  offscreen Crocodiles. Gold outlines show the current selection.
- Choose **Line** along map X or **Column** along map Y, then right-click
  ground. Destinations share the clicked elevation, include the clicked stand
  and are spaced one creature width apart. Pathfinding, obstacles and combat
  can separate the group. Arrival times can differ.
- Right-click an enemy to focus attacks. Shift-right-click appends a Move or
  Attack behind active movement. If anyone cannot accept the order, the
  entire group keeps its previous orders.
- Choose **Guard** and click another blue unit. Guards follow and can engage
  a visible enemy targeting their ally. A guard cannot serve as a new guard
  target. Choose **Patrol** and click ground to cycle between the assigned
  destination and each Crocodile’s starting stand. Combat can interrupt a leg.
- Guard and Patrol replace orders. Escape cancels aiming. An accepted plain
  Move or Attack replaces Guard or Patrol. Casting selects the wizard.
  The simulation saves orders. Load selects the wizard and clears targeting.

The private display test uses the installed battle and real pointer input.
It checks rejected groups, both formations, focus fire, a guarded wizard,
two obstructed patrols, and a return trip after a fresh-process Load. These
are native controls for the Plains fixture. They make no comparison claim
for the original game's commander interface.

### Creature veterancy

Start with `--veterancy-battle` to play the same Place of Power battle
with experience for Crocodiles on both sides. Send a summoned Crocodile
to the diamond, let it fight the enemy guard and select it again after
casting. The selection bar shows its rank, XP and points to the next
rank. Each gold pip beside the health bar marks one promotion.

| Battle rank | XP required |
| --- | ---: |
| Recruit | 0 |
| Blooded | 20 |
| Veteran | 50 |
| Elite | 100 |

A hostile melee strike earns the requested damage amount, including any
overkill. Wizard spells, healing and movement award no XP. The ranks
above are native distinctions for this short encounter. Health, damage,
AI decisions and mana rules stay unchanged. The original game's Lord and
King bonuses are outside this mode.

A save carries each creature's XP and generation. Loading it restores
the mode and the ranks. A replacement summon starts as a Recruit even
when it takes a fallen veteran's slot. Restart and New battle clear XP.
Progress lasts for one battle.

### Seeded skirmishes

Build both players as shown above. Run from the repository root with fresh
output directories. On the Asahi workstation run the private smoke check
and inspect the session logs before driving the viewer.

```sh
python3 -B tests/run-skirmishes.py working/battle working/game-clean working/sweep --jobs 4 --keep 1 3 8 17 100
tests/test-native-battle.sh working/battle working/game-clean working/seed-smoke smoke
tests/test-native-battle.sh working/battle working/game-clean working/seed-view skirmish working/sweep
```

The first command runs seeds 1 through 100 without a display. Use
`--first N --count 1 --keep N` to isolate a seed. The player observes
the local owner's sight every two ticks, checks mana and spell range,
summons Crocodiles, sends one to the Place of Power when its footprint
fits, orders attacks and chooses between healing and Magic Sphere.
These decisions belong to the test player. The opposing planner is unchanged.

The player saves after damage while holding the site. A fresh process
loads the save and must repeat the decisions, terminal tick and final World
bytes. `runs.sqlite3` records both traces and checkpoint hashes per seed.
The runner exits nonzero on rejected orders, crashes, divergence, a
nonadvancing tick, a missing save, 4000 ticks without a result or a
per-process timeout (180 seconds by default). Failed cases keep their
available saves alongside the selected successes. Run the viewer command
even after a failure to inspect the latest available checkpoint.

The private viewer repeats the retained successes through real controls.
It checks New battle, Restart and Load against the native checkpoints,
including matching battlefield images across Load. For failures it renders
a diagnostic frame and checks that loading preserved the World.

### Multi-species roster and expanded spells

Start with `--roster-battle` for the 10-slot mixed-species Place of Power
battle (`MNMROS01`, `CMD1` version 31) with commander controls and creature
veterancy active. Each side starts with a wizard, one Crocodile (type 17,
width 2, height 2, 360 HP) and one Faun (type 19, width 1, height 4, 90 HP),
plus two dormant summon slots—one Crocodile and one Faun—using stats,
animations and spell costs loaded directly from the installed game files.

- **Summon Faun** (spell 19, 15 mana) summons a Faun into your dormant Faun
  slot alongside **Summon Crocodile** (spell 17, 51 mana). Both species can
  hold the Place of Power, earn veterancy XP and accept Move, Attack, Guard
  and Patrol orders.
- **Blood Lust** (spell 42, 20 mana) targets an allied Crocodile or Faun,
  plays the installed `Effects11` buff animation (effect animation 73) and
  applies the 600-tick melee frenzy timer (`timer94`), doubling melee base
  damage while active. A crimson diamond beside the unit's health bar and
  the selection readout show active Blood Lust and its remaining ticks.
- **Line** and **Column** formations space mixed-footprint selections by each
  unit's footprint width so Crocodiles (width 2) and Fauns (width 1) pack
  without overlap.
- The opposing AI wizard uses the same roster and can summon Fauns and cast
  Blood Lust in addition to Summon Crocodile, Cure and Magic Sphere.

```sh
python3 -B tests/run-skirmishes.py working/battle working/game-clean working/roster-sweep --mode roster --jobs 4 --keep 1 2 5 7 17 100
tests/test-native-battle.sh working/battle working/game-clean working/roster-check roster
tests/test-native-battle.sh working/battle working/game-clean working/roster-view skirmish working/roster-sweep
```

Existing `--battle`, `--mana-battle`, `--veterancy-battle` and
`--commander-battle` modes, their save formats (`MNMENC01/02`, `MNMWIZ01`,
`MNMPOW01`, `MNMVET01`) and `CMD1` versions 1–30 stay unchanged. Ranged
attacks, flying creatures, campaign scripts and original-game equivalence
remain outside this mode.

### Automated checks

Run the smoke check first on the private display and inspect the session
logs for display or portal failures. Use `tactics` for the two extended
battles, or omit the suite argument for all battle checks. Each run needs
a new output directory.

The tactical player starts two seed-17 Commander battles. In the first,
it sends the summon to the Place of Power, directs the other two Crocodiles
to attack the enemy wizard together and spends mana on Cure and Magic Sphere.
At tick 175 it saves while both attackers still target the wizard and the
holder has reached Veteran. It holds back spells until the holder dies and
the AI takes over. The player then summons a new recruit, uses **Select all**
to include the replacement, orders a group attack and resumes casting.
A fresh viewer loads the fight and repeats these decisions. The test compares
World bytes and battlefield pixels at the save, the loss of the holder,
the replacement order and victory.

In the second battle the summon guards the wizard. The other two Crocodiles
move into line and queue an attack. After confirming delivery the player
lets the fight run through defeat. Play drives the long stretches of both
battles. Pause and Step allow precise input at decision ticks. Both runs
use the normal viewer controls, including the Save and Load dialogs.

The full check also covers earlier modes. In the power battle it clicks
the diamond, spends the last mana, saves just before the first payout,
loads in a fresh process and uses earned mana to win. A second continuation
checks the cap, death of the holder, neutral time and recapture by the AI.
The veterancy player saves after the first promotion, reloads in a fresh
process, checks the next promotion and wins. A separate branch checks a
replacement summon and stale orders.

To inspect an AI reference frame or run the automated player on the Asahi
workstation, use a fresh output directory. The X11 driver is optional for
interactive use. The test starts private KWin and Xwayland, checks the M1
renderer, and verifies pointer motion before every click. It needs X11
development headers, libXtst, glxinfo and the installed game.

```sh
working/battle/encounter/native-encounter run-combined-planner working/game-clean 0 0 32 32 17 128 working/reference.mnw
working/battle/native-scene-session --encounter working/game-clean working/reference.mnw working/reference.png
tests/test-native-battle.sh working/battle working/game-clean working/battle-smoke smoke
tests/test-native-battle.sh working/battle working/game-clean working/battle-tactics tactics
tests/test-native-battle.sh working/battle working/game-clean working/battle-check
```

## Native Crocodile encounter

Build the standalone SceneSession targets and generate the ordinary seed-17
checkpoint with the existing native encounter executable.

```sh
cmake -S apps/scene-session -B working/encounter-scene -DBUILD_TESTING=OFF -DMNM_ENCOUNTER_SCENE_CHECKS=ON
cmake --build working/encounter-scene --target native-encounter native-scene-session native-encounter-viewer encounter-scene-test
working/encounter-scene/encounter/native-encounter run working/game-clean 0 0 12 12 17 0 working/crocodiles.mnw
working/encounter-scene/native-scene-session --encounter working/game-clean working/crocodiles.mnw working/crocodiles.png
working/encounter-scene/native-encounter-viewer working/game-clean working/crocodiles.mnw
python3 tests/test-encounter-scene.py working/encounter-scene working/game-clean
```

The viewer opens paused at the checkpoint tick. Step commits one native tick.
Play starts playback and Pause stops it. Arrow keys pan the camera. Click an
opaque Crocodile pixel to select the creature. While paused, right-click
ground to request a Move or an opposing Crocodile's visible sprite to Attack.
A ground click resolves a legal stand for the selected Crocodile's footprint.
An Attack validates both World handles and records the target at the current
tick. Step or Play advances the order. Save pauses playback and writes the
current simulation, including pending orders, to a new checkpoint.
Opening that checkpoint restores the simulation at the default view-zero camera.

The encounter path admits the sealed 12×12 Celtic Plains CPsec01 crop. It
matches the checkpoint's embedded MAP, TTD, ANI and creature inputs against the
installation, then renders the committed terrain and generation-bound creature
poses with the installed Plains and Crocodile sprites. The view-zero body
placement uses the Crocodile footprint, direction and saved motion residual.
Actor picks follow the rendered opaque copy order with clipping and terrain
coverage. The native World checks the slot and generation, and the current
continuation checks whether the creature is alive. The comparison script runs
with an OpenGL-capable Qt display. Its scope is the native encounter and the
installed assets. Original Forest queue and input equivalence remain open.

The ordered seed-17 Attack kills Crocodile (slot 1, generation 1) on tick 758.
The survivor's target clears on that tick, and clicks on the dying sprite
refuse selection and orders. The death animation remains visible through
tick 770. After the sprite is removed on tick 771, the survivor can take a
ground Move and reaches (1, 4, 3) on tick 826. The comparison script saves
at tick 757 and verifies the same transitions, checkpoints, actor draws and
pixels after reopening that save in a fresh process.

At tick 25 of the ordered Attack, the Crocodiles overlap. An opaque pixel
shared by both sprites selects the front actor (slot 1, generation 1).
A transparent pixel in that body exposes the rear actor (slot 0,
generation 1). The picker follows both pixels when the paused camera pans.
The regression reopens the overlap checkpoint in a fresh process and
compares picks and pixels at the default camera and after the same pan.

With the front Crocodile selected at tick 25, right-clicking the shared
opaque pixel refuses the self-attack. Right-clicking through the
transparent patch orders an Attack on the rear Crocodile. The paused
save retains the target handle. A live Step and cold resume match at
tick 26 and at the first hit on tick 48.

While a Crocodile is executing a Move, pause and Shift-right-click an
opponent to queue one Attack behind the Move. Save includes the active
route and the native queue. In the seed-17 test, the Move reaches
(1, 4, 3) at tick 39 and the Attack starts on that tick against
Crocodile (slot 1, generation 1). Reopening the mid-route save
reproduces the same handoff and first hit.

A new accepted ground Move replaces the current destination and clears the
selected Crocodile's queued Attack. The redirect takes effect at the native
movement boundary. A refused click preserves the active route and queue.
The installed check redirects the tick-12 save to (2, 4, 3) and compares
the live and cold-resumed arrival.

Plain right-click on the opposing Crocodile replaces an active Move with
an Attack and clears the queue. The current movement segment finishes first.
Right-clicking the selected Crocodile preserves the route and queue. From
the seed-17 tick-12 save, the replacement Attack takes over at tick 17 and
first hits at tick 74. Reopening the paused save reproduces both transitions.

Shift-right-click a supported ground stand to queue one Move behind the
active Move. In the seed-17 encounter, queue (2, 4, 3) during the first
Move to (1, 4, 3). The first Move arrives and hands off at tick 39,
and the second arrives and drains the queue at tick 55. A tick-12 Save
resumes both legs. A refused click leaves the current order and queue intact.

Select a Crocodile to see its active and queued orders beside the
controls. When you open a checkpoint, selecting the Crocodile shows the
orders saved in it. A direct order waiting for the current movement
segment to finish is marked Pending. The readout updates as you step
through the handoff and arrival.

With an active Move and a waiting Move, Shift-right-click an opponent to
append one Attack. The readout lists both waiting orders in sequence. A
repeat click leaves the queue intact. The seed-17 tick-12 save reaches
(1, 4, 3) at tick 39 and (2, 4, 3) at tick 55, then starts the Attack and
first hits at tick 120.

Reopen that three-order save, select the mover, and plain right-click the
ground at (2, 4, 3). The readout immediately shows the pending replacement
Move and an empty queue. The current segment finishes at tick 17, and the
Crocodile reaches (2, 4, 3) at tick 106. The installed check compares the
live and cold-resumed saves and frames at the request, arrival and tick
120. An invalid ground click preserves the original save byte for byte.

## Native Greenhenge campaign checkpoint

The viewer opens Greenhenge with Cornelius outside the event 8 area. Use
**Move east** to move him one cell and advance one tick. Regus waits until
Cornelius enters the named area. Two east steps from the opening position
reach the area at tick 2, and the kind 5 planner issues Regus's Move once.
**Move west** lets Cornelius leave the area on the same walkable strip.

Open the bounded Greenhenge preview directly from the installed assets.
The viewer reads event 8 and its named markers, regenerates the verified
layout from the installed Celtic region recipe, and assembles the regional
graph and movement and rendering crop on launch. Existing `.mnw` checkpoints and launches with a prepared terrain
input still work.

```sh
cmake -S apps/scene-session -B working/greenhenge/build -DBUILD_TESTING=OFF
cmake --build working/greenhenge/build --target native-encounter-viewer
working/greenhenge/build/native-encounter-viewer --greenhenge working/game-nocd
```

Use **Step** or **Play** to advance time while Cornelius stays in place.
**Save** is available while Regus is on the route. Open another viewer with
the same files and choose **Load** to restore both positions and the saved
route. The interaction completes on arrival and playback stops. The preview
covers CelticScript2 event 8 and Cornelius's four-cell east–west lane.
