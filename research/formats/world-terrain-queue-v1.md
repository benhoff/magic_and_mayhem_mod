# Live view-zero terrain queue pilot

The pilot uses the pinned No-CD build
`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`.
The [channel header](../../protocols/include/mnm/world_terrain_queue_v1.h)
defines a single producer and worker with a bounded request area and a
separate reply area. The launch stages a new private mapping. The PE32
World owner publishes a complete view-zero request at the call to the
sorter at `0x004fd3cc`. The turn, observed World ordinal, map generation,
terrain revision, tick and normalized live terrain bag revision bind the
request. The map and published light belong to the same pre-traversal
snapshot. The following rows and tags belong to the same World after
traversal and before sorting.

The host checks the live bag against the installed SPR, builds the terrain
plan from the installed SPR/TTD pair and the committed map, and verifies the
traversal's absent-layer flag writes. It fills the body slots reserved by
the adapter, checks their reconstructed values and caller bindings, and
sorts them with the other rows using the recovered signed permutation.
It also checks the original pick coordinates, maximum terrain depth and
admitted body slot. The response carries a permutation of submission
ordinals. Pointer lanes stay in PE32. The adapter verifies the complete
permutation and copies the corresponding raw rows into private scratch.

In `shadow` mode the adapter compares the scratch bytes against the original
sorted queue. In `sort` mode the first admission of each map generation
also runs the original sorter. The host consumes the paired, committed
observations during the session and compares the original visibility result
and consumer-entry queue. A later World can commit the host permutation
only after a matching original sort and a matching consumer-entry
observation in the same map generation. A queue-order mismatch or failed
consumer observation prevents subsequent replacement.

The optional `MNMWTL01` layout replaces body tags in the request. It
contains ordered visit ordinals with frame-local cell tokens and
cumulative legacy row counts, a terrain-frame token table, the physical
queue-tail preimage, and compact legacy rows. The two guarded view-zero
calls at `0x004f8741` and `0x004f87ce` establish visit ownership.
Each cell's leading kind-31/33 rows own that cell. The observer extracts the
remaining ownerless rows and refuses unexpected owners, interleaving, or
a changed backing. Any outer prefix and suffix stay in their original
order. The linked layout fixture uses the original cell producer and two
existing sprite frames in a private copy of the Forest catalog.

The host derives the visit sequence from the map, camera and viewport.
It computes terrain row admission, links, palette, shade and depth from
the committed inputs. Terrain binds the frame token and cell token for
each planned row, derives both marker WORDs as `0x8ad0`, and preserves
the preexisting physical tail for the derived slot. It then inserts
legacy contributions in visit order. Empty visits still consume their
legacy rows. The pre-sort witness compares every normalized lane before
reply. The committed sorted witness compares the entire permutation.
The existing assembly witness also checks visibility and ground picking.
A missing layout or mismatched witness prevents the layout-driven sort.

A cold or mismatched asset, inconsistent terrain or pick, unavailable
worker, malformed reply, or expired request chooses the existing route
before commitment. A timed-out working request stays leased until the
worker releases it. One raw queue copy on the World owner commits a
generation. The adapter then returns to the existing caller and native
resident failure and retirement contract. The original sorter has no
helper calls or non-stack scratch outside the row array in
`0x004fff60..0x00500232`. Its selected caller overwrites AL immediately
and overwrites EAX before using it in the visibility and draw paths.

## Original write sites during the pilot

| State | Original producer and subsequent reader |
| --- | --- |
| Ground pick | The view-zero traversal and caller keep XYZ in `0x006c5488`, `0x006c5484` and `0x006cbb64`, and the submission slot in `0x006c3750`. The receiver holds maximum terrain depth at `+0x1ed`. The adapter snapshots these before sorting and compares them with the recovered picker. The original caller retains ownership of the pick and hover result. |
| Terrain flags | Terrain submission at `0x004f8960` sets absent-layer bits as it visits the cell. The original reverse visibility pass at `0x005015f0` consumes the sorted queue and updates linked owner flags. The host compares the two states using the original preimages and owner identities. |
| Visibility workspace | The caller at `0x004fd3f4..0x004fd40f` clears the workspace before the optional pass. It writes the map queue-space flag at `0x004fd428` afterward. Both execute at their original positions once per qualifying World. |
| Actor draw history | The original cell producer updates the body history through `0x0051fa60` before the sort. Later actor and picking logic continue to observe the original fields. |
| Clip, row metadata and raster returns | Both call sites at `0x004fd4ab` and `0x004fd554` run the original consumer `0x005002a0`, with its clip prelude and finalizer. Its helper AX results, live row mutation and workspace continuations stay with that consumer. |

The [consumer envelope](../runtime/critical-original-recovery-20261020.md#consumer-envelope-prospective-domain)
and the registered mutable-consumer replay describe selected behavior through
consumer exit. Virtual callbacks, trails and independent pixel equivalence
remain separate validation boundaries.

The tagged pilot observes up to four view-zero Worlds. The layout pilot
observes up to four per map generation and up to eight per process. The sorter
is the only PE32 call bypassed by this pilot. The original cell producer,
appender, visibility pass and consumer run once at their original points.

| Later reader or continuation | Writeback dependency |
| --- | --- |
| Ground resolution at `0x004fd1b2` and downstream readers at `0x004fdc23..0x004fdc2e` and `0x004a3c95..0x004a3cc8` | Commit the picked XYZ and depth while traversal owns the pick. The artifact branch at `0x004f9827` can overwrite the submission slot. Preserve the slot writes in producer order. |
| Linked row admission in `0x004f8960` and reverse visibility at `0x005015f0` | Absent-layer writes affect later visits. Visibility consumes those post-traversal flags and updates owner flags before drawing. The workspace clear and later map flag at `0x004fd428` stay with the original caller. |
| Mode-one attachments and history draws | The history call `0x0051fa60` rotates two previous records starting at actor offset `0x754` before writing the current draw. Later attachments can read the history during the same cell production. |
| Primary and auxiliary raster dispatch inside `0x005002a0` and the caller after `0x004fd554` | Lower raster AX can change row metadata during the walk. Auxiliary branches can read updated metadata, Y and clip state. The caller reads the active clip pointer at `0x004fd559`. Clip workspace words are written at `0x0057dc60` and read at `0x0057dc90` and `0x0057dcc0`. Keep the finalizer in the original consumer. |

The resident exit replay uses recorded lower-call AX values. Its bounded
observations cover ordered raster arguments, row mutations and clip calls.
Virtual callbacks, trail state, and independently producing lower-call
results for a replacement consumer remain open.

Channel counters cover request count, matching sorts, bypasses, refusals,
timeouts, wait milliseconds, producer CPU in 100 ns ticks and payload bytes.
CPU covers request preparation, reply validation and the commit copy. The
diagnostic visit hooks and layout encoding fall outside those counters.
The full map snapshot and row witnesses are bounded diagnostic traffic.

## Layout validation on ARM64 Wine

The linked Forest fixture matched 7,496 ordered rows, including 344 linked
terrain rows, across eight Worlds. The camera moved and the original reset
changed cell 25,762 from definition 519 to 0 at tick 2. The snapshots carry
the changed definition across Save, retirement and Load into map generation 2.
The bounded headless fixture exercises kind-31 terrain and malformed layout
inputs. [Live observation](../runtime/world-terrain-layout-20261201.json)

Four opening consumer-entry queues joined their original and native
producer-return canvases by exact row sequence and frame-local identity
mapping. All 1,228,800 RGB565 pixels agreed. This source-only raster replay
covers that producer stream before Load. It does not extend direct
SceneSession pixel equivalence or test a replacement drawing consumer.

Stock Forest Quick Battle ran one original sort before using the host
layout-derived permutation. The worker was killed after the commit copy.
The committed World reached the consumer and the next two Worlds used the
original sorter. The owner recorded 20 ms total waiting, 10 ms coarse queue
CPU and 4,814,428 payload bytes over two requests. The consumer replay
covered 1,060 rows, 1,243 direct raster calls and six interleaved clip calls
using the recorded lower-call AX values. The stock launcher later reached
its deadline, so this run covers the observed Worlds and worker-loss
boundary. [Retained inputs](../runtime/world-terrain-layout-20261201-inputs.bin)

## Automatic direct terrain shadow

`MNM_LIVE_TERRAIN_QUEUE=auto` stages the shadow on the resident automatic
one-way terrain asset route with shared published light. It uses the same
native executable as the existing terrain planner and a separate private
queue mapping. A missing worker or shared light leaves the direct terrain
route available. The explicit `shadow` and `sort` diagnostic modes still use
their bounded original journals.

The owner publishes the compact `MNMWTR02/03` prefix before the guarded
view-zero traversal. The prefix references the acknowledged terrain sequence
and the even published-light serial. It carries the map generation, World
ordinal, camera, viewport, shading settings, sparse live flags and definition
deltas. A dense live-flags encoding is available when smaller. The channel
binds the prefix to the captured tick and original terrain bag digest. The
worker validates both references, takes owned copies of the needed inputs,
and starts the existing terrain planner independently of the engine thread.

At the sorter call PE32 records the compact layout and the normalized
pre-sort queue. After the original sort it records the sorted witness.
The owner packs the two absent-layer flag bits per cell at traversal return.
At consumer entry it appends the existing visibility input and original
consumer rows with zero legacy body bindings. The worker assembles the
mixed queue from its plan and the legacy rows by visit, checks every
pre-sort and sorted row, then replays visibility and ground picking.

`MNMWQS01` marks the observation suffix and commits at consumer entry.
The owner publishes a single immutable prefix per turn. It can complete
the turn or drop it. The worker releases the mapping after either terminal
state, and a busy worker leaves later Worlds unsampled. The owner waits
zero times for queue work. The limits are four turns per map generation
and eight per process. The combined traffic counter includes both the
compact request and sampled witnesses. The original queue and raster writes
execute through the existing production path in every automatic shadow World.

The ARM64 Wine campaign matched all 4,114 rows across its four sampled
Worlds. It completed normal Quit with 21 verified resident returns and
16,694 direct terrain draws. The earlier stock Quick Battle matched another
5,417 sampled rows and reached its test harness deadline after gameplay.
The live prefix sizes ranged from 308 bytes to 11,260 bytes. Sample totals
include the original ordering and visibility witnesses. Retained linked
Forest replay matched 7,496 rows in eight Worlds and refused three controls
covering stale terrain, stale light and changed sorted order. The next valid
turn was accepted. [Compact shadow evidence](../runtime/world-terrain-auto-shadow-20261201.json)

## Guarded sort on the direct terrain route

`MNM_LIVE_TERRAIN_QUEUE=auto-sort` applies the host permutation in the
ordinary native player. Each map generation and acknowledged terrain revision
first runs the original sorter, visibility and consumer-entry comparison.
Qualification is published only after the host verifies that witness.

A qualified frame publishes the same early terrain and light reference.
The sorter call adds the `MNMWQC01` suffix with packed traversal flags,
normalized pre-sort rows, the original pick and the compact visit layout.
The worker reuses the layout assembler, exact mixed sort and ground picker.
It checks the current light and terrain revision again before publishing
submission indices and a release-stamped turn. The owner verifies the turn,
row count, queue address, unique indices, signed key order and current map,
tick and light references. It stages the original raw rows in private
memory before one copy replaces the original sorter call.

The owner gives the worker up to eight milliseconds from the pre-sort
publication. Unqualified, busy, stale or refused turns use the original sort.
Once copied, the full permutation is local. The original traversal, appends,
terrain flags, ground picks, visibility, clip workspace and consumer own all
remaining writes and return values. The current resident World import still
owns output delivery through Quit.

Set `MNM_LIVE_TERRAIN_QUEUE_PROFILE=1` in each comparison arm. The optional
`terrain-handoff/queue-profile.bin` is a bounded World journal with a
committed row count. It measures original engine-thread CPU and wall time
from the admitted view-zero traversal through consumer entry, plus wait,
traffic and sort outcome. It also records camera and a pointer-free consumer
order fingerprint for workload pairing. Use the `auto` arm for the original
sorter. The analyzer excludes the first 16 measured Worlds from the steady
window so the bounded opening comparisons in that arm do not enter the
timing comparison.

```sh
python3 tools/compare-live-terrain-queue.py <original-session> <guarded-session>
```

Use `--worker-loss <session>` to compare committed and subsequent original
sorts in one profiled process. This comparison requires the same map
generation, revision, tick, camera, row count and consumer-order fingerprint.

### Forest comparison

The matched ARM64 Wine capture held one Forest tick and camera. It measured
340 owner Worlds with a committed guarded sort over 16.95 seconds, followed
by 422 original-sort Worlds over 21.05 seconds after the worker stopped.
Both groups shared the map revision, camera, row count and consumer-order
fingerprint. Mean engine-thread CPU through consumer entry was 5.12 ms with
guarded sorting and 0.28 ms with original sorting. Mean wall time was 5.17 ms
and 0.44 ms respectively. Guarded sorting waited 3.91 ms and sent 153,412
bytes per World on average. In the original arm both measurements were zero.

The independently taken native viewport captures differed in four of 811,200
pixels, all inside the minimap. Exact retained-input replay matched 7,496
original sorted rows across eight Worlds, including the linked edit, pan and
Save/Load inputs. A separate live worker-loss journey committed 12 sorts
before withdrawal and used original sorting for the next 955 Worlds before
normal Quit. The matched timing run reached its tutorial/menu deadline after
both measurement windows. Separate original and guarded runs completed
normal Quit, with 907 sorter bypasses in that guarded run.

The measured guarded sort stays opt-in. Active-tick performance across more
maps and a new live terrain-edit and Save/Load journey remain open.
[Guarded sort evidence](../runtime/world-terrain-auto-sort-20261201.json)

## Automatic shadow versus queue off

Run the normal native launcher with `MNM_LIVE_TERRAIN_QUEUE_PROFILE=1`
and queue mode `0` in one arm and `auto` in the other. Both use the
one-way direct terrain route. The queue-off profile records owner timing
without opening a host queue channel. The profiles and the resident
retirement reports are read by:

```sh
python3 tools/compare-live-terrain-queue.py --auto <queue-off-session> <auto-session>
```

The ARM64 Wine Forest pair kept the native launcher and independent World
delivery in both arms. Both the original reset at tick 2 and the restored
tile at Load were checked from the acknowledged terrain ring. Cell 25,762
changed from definition 519 to 0 and loaded as 0 in both arms. The physical
Right pan after Load moved from camera column/row (10, 71) to (11, 70).
Both arms used the original Save and Load callbacks, verified the saved
bytes and retired all resident Worlds on normal Quit.

The auto worker matched all 12,106 sampled rows in eight Worlds, including
16 mixed-depth tie neighbors, with zero refusals or drops. The sampled
Worlds covered both map generations and the edited terrain revision.
The physical pan was witnessed by the camera profile. The shadow already
had its opening samples for the restored generation when the pan began.

| Metric | Queue `0` | Queue `auto` |
| --- | ---: | ---: |
| Completed Worlds | 1,442 | 1,368 |
| Mean engine-thread CPU through consumer entry | 0.492 ms | 0.512 ms |
| Mean queue wait per World | 0 ms | 0 ms |
| Mean queue payload per World | 0 B | 1,835 B |
| p95 adjacent advancing update interval | 59.55 ms (494 intervals) | 72.91 ms (454 intervals) |
| p95 post-Load update interval | 51.05 ms (131 intervals) | 51.47 ms (137 intervals) |
| Original sorts bypassed | 0 | 0 |

Update timing measures view-zero entry to the next view-zero entry.
It includes pacing and excludes repeated ticks, skipped ticks, and
map or revision changes. The overall interval may include a menu dwell
between adjacent ticks. The post-Load column uses the final generation.
The independent runs shared six exact profile workload signatures.
That diagnostic does not establish identical workloads across both runs.

The default-on gate failed. The automatic shadow supplied exact behavior
observations and executed the original sorter for every World. The
measured p95 was higher in the automatic arm.
[Live paired evidence](../runtime/world-terrain-auto-ab-20261201.json)

## Original sort cost ceiling

With queue mode `0` and `MNM_LIVE_TERRAIN_QUEUE_PROFILE=1`, the
`MNMWQP02` profile also brackets the original sort at `0x004fff60`
through the view-zero caller at `0x004fd3cc`. The elapsed bracket includes
the adjacent error-preservation calls, timer uncertainty and any scheduling
delay. It therefore bounds the PE32 CPU available to remove in this call.
The profile counts nonterrain rows and adjacent equal-depth terrain and
legacy pairs at sort return, before the original visibility pass.

```sh
MNM_LIVE_TERRAIN_QUEUE=0 MNM_LIVE_TERRAIN_QUEUE_PROFILE=1 ./run-native.sh --world-delivery independent
python3 tools/compare-live-terrain-queue.py --sort-cost <queue-off-session>
```

The analyzer admits single view-zero Worlds on adjacent ticks in the same
map generation and revision. Existing `MNMWQP01` profiles remain readable
for their previous comparisons.

The ARM64 Wine native player measured stock Forest on Initiate and the
existing actor fixture on Adept. Both runs completed original Save/Load
and normal Quit. The actor fixture increased mean nonterrain queue rows
from 64 to 378. Those counts include actors and other legacy rows.

| Advancing World cohort | Stock | Actor fixture |
| --- | ---: | ---: |
| Sort samples | 462 | 194 |
| Worlds with mixed-depth ties | 462 | 160 |
| Mean original sort bracket | 0.095 ms | 0.082 ms |
| p95 original sort bracket | 0.153 ms | 0.108 ms |

The earlier matched held-World comparison measured 5.165 ms guarded and
0.439 ms original wall time through consumer entry. Subtracting the
measured 3.911 ms mean wait still leaves a 0.815 ms wall-time difference
on that workload. That arithmetic estimates the effect of removing the
wait alone. A standalone sorter bypass can recover at most the original
sort bracket, so the current handoff does not justify a zero-wait
prototype for this slice. [Measured sorter cost](../runtime/world-terrain-sort-cost-20261201.json)


## SceneSession preparation profile

Profile version 3 (`MNMWQP03`) moves the PE32 sample start to before scene
publication at view-zero entry. The final time still brackets consumer
entry. It appends the scene-publication wall clock ticks and the bytes of
the successfully committed scene record to the version 2 row. A zero byte
count records no publication. The existing analyzer still accepts versions
1 and 2 for their original scopes.

Run the normal one-way default, the full capture replacement, and the compact
capture replacement on the same build with queue mode `0` and the profile
enabled. The analyzer compares successful publication cost, the scope-bound
PE32 bracket and whole-session World bytes. It reports adjacent advancing
update intervals separately and attempts to match exact World signatures
across the arms. Shared map/light data and its transport are outside the
scene-record byte count.

## Native terrain assembly pilot

`MNM_NATIVE_TERRAIN_ASSEMBLY=1` selects the cached direct plan and the
`MNMWTD03` catalog suffix. The plan adds one-based rank-to-ordinal and
ordinal-to-rank tables stamped with the same turn as the draw rows. The
host builds the terrain order with the recovered World assembler. The
ordinary plan validates geometry, frame, style, and the original caller
state before using a row. The compatibility append supplies the return
slot, count, tail, and original counters. Original traversal supplies
ground picks and terrain flags. Original sort and visibility preserve the
mixed permutation and determine which raster calls run.

A 20-byte run gives its first logical raster sequence, first plan rank and
count. The writing owner coalesces adjacent ordinary kind-33 calls only
when their checked plan ranks follow consecutively, their raster context
matches, and both the byte position and logical sequence still belong to
the previous record. The same raster inputs, compatibility effects and
digest entry are applied per call. Raw raster and special placement records
remain in their original sequence and end the current run.

The resident decoder checks session catalog identity, current plan turn,
rank extent, inverse rank and uniqueness across both runs and individual
placements. It resolves each ordinary source through the existing catalog
and expands it into its logical operation before World import. Each draw
therefore participates in the existing World acknowledgement and return
validation. A committed run that fails validation uses the resident
failure path. The renderer publishes the World before the later HUD
commands through the existing import.

The pilot moves ordinary terrain row values and contiguous submission
runs across the host boundary. General host ownership of mixed sorting
and visibility, exact independent live pixel comparisons, and performance
qualification against the shipping one-way terrain route remain open.

## Host mixed queue assembly

`auto-assemble` uses the cached native plan and the plan-backed resident
terrain runs. The plan worker and mixed-queue worker use separate existing
channel leases. Both reference the committed map and published light.
The mixed-queue worker first checks a full original witness for each
map revision, including consumer entry.

A qualified request uses the `MNMWQD01` suffix. After the original
post-traversal flag bits it carries four bytes per pre-sort slot, followed by
the existing visit layout. The layout carries the normalized nonterrain rows
and the binding tokens, and supplies the positions at which legacy rows enter
the traversal. The worker independently builds all terrain slots, including
linked and kind-31 rows, then checks the exact original depth key at every
reconstructed slot. The recovered mixed sort depends on those signed keys
and the original insertion order. Its reply remains a release-stamped
permutation. The original pointer lanes stay in PE32.

The adapter requests the permutation only after all planned body appends
match. It validates the reply before copying the reordered compatibility rows
and bypassing the original sorter. Original visibility, picking, flags,
draw history, clip and raster return state keep their original call sites.
The resident World continues to import ahead of HUD. Loss of either worker,
an incompatible layout, or a stale reference before commitment selects the
existing path. After the copy, the queue is local to PE32.

This slice moves mixed ordering and ordinary terrain row values to the host.
It also replaces full pre-sort normalization for qualified commits with an
exact depth witness and legacy-row normalization. The original cell traversal
still computes its caller arguments. Visibility replacement and removal of
that argument preparation are separate ownership changes.


## Ordinary terrain argument cutover

The one-World Forest pilot builds on `auto-assemble`. Set
`MNM_NATIVE_TERRAIN_APPEND=1` to observe the original appender or `2`
to use the host instructions. The option is off by default. Both arms
qualify the committed terrain revision through an original consumer-entry
witness. The pilot also requires a ready plan for the current turn, the
same camera and viewport snapshot, and matching map and published light.

The two sites at `0x004f8b96` and `0x004f8c89` are after the ordinary
kind-33 admission and shade selection. At each site the plan validates
the cell, frame, anchors, depth and style. The replacement appends the
host row at the current visit position and updates the compatibility
slot, queue extent and original append counter. It resumes at
`0x004f8d49` or the pick-depth continuation at `0x004f8d2c`.
The latter receives the submission slot in EAX. Both paths leave the
physical row tail in place. The original terrain links, kind-31 rows,
creatures and effects contribute at their original visits.

The bounded comparison uses the full mixed queue witness. The host
derives insertion positions from the committed terrain inputs and the
legacy visit layout, checks each row before and after the original
sorter, then independently replays visibility and ground picking.
Original game-side writes and World import keep their existing sites.
A cold plan keeps the original appender. A missing row or witness after
the first host append takes the existing session failure exit. The
resident import still precedes HUD composition.

The `MNMWAE01` sidecar has a 64-byte little-endian header followed by the
unmodified compact request prefix and full `MNMWQS01` observation suffix.
After the magic, ten 32-bit values record the arm, ordinary append
count, picking-branch count, bypass count, game tick, queue turn, plan
turn, prefix size, suffix size and map generation. The last two
64-bit values bind the resident World generation and session nonce.

The correctness fixture can select one advancing tick with
`MNM_TERRAIN_APPEND_TICK`. With `MNM_TERRAIN_APPEND_FIXED_PARTICLES=1`,
the pilot checks the two clock reads at `0x004e4478` and `0x00557802` and
substitutes the original constant seed used by the other particle
initializer. This makes the two independent launches comparable while
the original particle simulation, queue publication and rendering remain
active. This fixture setting is off unless explicitly selected.

## Ordinary terrain cell visit cutover

Mode `MNM_NATIVE_TERRAIN_APPEND=3` requests a visit section in the existing
compact plan request. The request identifies the committed map revision,
World turn, and published light. The host writes version-1 visit data in the
reserved end of the mapped plan region. The existing plan release-store
publishes that section together with the ordinary terrain body plan. It
contains physical cell ordinals, cumulative terrain row ends, the two
preimage flag words, the predicted absent-sprite flags, concealment and
player-gate decisions, the original mask-test frame ordinals, and the
unquantized shade used by the engine stack. Each planned row carries sprite
frame ordinal, depth, anchors, packed style, kind, and an optional 1-based
body ordinal. The reply contains no PE32 pointers.

At the first original cell visit, the owner requires the qualified revision,
matching World inputs, a complete section for the current turn, and the
original first cell. The pinned entry at `0x004f89c9` runs after the
original light sample. Each invocation validates the cell, preimage flags,
anchors, queue extent and body ordinal. The adapter runs the original mask
routine at `0x0057dcf0`, writes the terrain rows in order, preserves each
slot tail and the append counter, and applies the original ground-pick
coordinates, depth winner and absent-sprite flags. It reconstructs the
local values read by the original continuations. It resumes at
`0x004f8e94` (water) or `0x004f8f8d` (concealment). Water, creatures and effects
continue at their original points, followed by mixed sort, visibility,
consumer and original World import before HUD. The owner verifies that it
consumed the complete visit and terrain row ranges before delivery.

The `MNMWAE01` witness in this arm counts all host-built terrain rows,
including linked and kind-31 rows. The original comparison arm continues
to count ordinary kind-33 appends. Its layout and queue witnesses cover
all visits and rows. `MNM_TERRAIN_APPEND_VISIBILITY_FIXTURE=1` asks the
original sort caller to run the optional visibility pass on the witness
World via the existing map dirty flag. The normal game still owns the
visibility grid and writes. The fixture is off unless selected.

## Continuous Forest terrain cell visits

Mode `MNM_NATIVE_TERRAIN_APPEND=4` uses the same visit reply and pinned
entry as mode 3. It uses the original sorter and an original consumer
observation to qualify the current Forest map generation, committed revision
and terrain art. The queue worker leases offset 124 as the qualified art in
`auto-assemble` and publishes it on successful observation before releasing
the queue state to IDLE. Forward modes continue to use offset 124 for the
request's plan turn.

On a qualified revision the owner requests one visit plan and does the
existing bounded pickup before the first visit. It checks the echoed plan
turn, current tick and published light, and the first original cell. A missed
or rejected plan preserves the original route for the whole World. On a
body-less visit with a player gate, the adapter resolves the gate against
the current original cell link words. After the first visit, all visits and
rows must match, and the worker and plan must still be current at original
consumer entry. A failure takes the existing session failure path. Admitted
Worlds avoid the separate queue shadow and the full one-World capture by
default. With `MNM_TERRAIN_APPEND_TICK` set, the already qualified selected
World opens a full queue observation before any visit is applied. The
`MNMWAE01` header identifies mode 4 and the resident nonce and generation. The
observer writes one completed record through the original visibility and
consumer sites. The original sorter and the continuous visit completion
checks still run. Later Worlds use the ordinary continuous admission rules.

With queue profiling enabled, `MNMWQP05` appends four 32-bit fields to the V4
row. They record the admission outcome, consumed visits, bypassed terrain
appends and the visit section's reply bytes. The compact profile still stops
at the original consumer entry. The last three fields are zero for Worlds
using the original terrain path. Other modes retain V4 output.

## Forward mixed terrain placements

`auto-forward` runs the queue observer in the terrain plan process. Both
operations bind to the same plan turn and exact pre-traversal input bytes,
apart from the queue lease turn. The captured input includes the committed
map and light revision, camera and viewport. The worker checks the terrain
art revision and shares its decoded input, layout and body ordinals. The
ordinary terrain plan reference tables use those same ordinals.

The worker qualifies each observed map revision with the original full
queue and consumer witness. Later `MNMWQF01` requests carry the ground
pick, post-traversal flag bits and visit layout. They have no pre-sort row
or depth-key array. PE32 continues immediately to compatibility sort,
visibility and the original consumer after publishing the lease. The
worker derives the mixed permutation with the recovered assembler and
verifies the ground result and current map and light before forwarding.

`MNMWTD04` extends the nonce-bound source catalog with two release-stamped
tables. PE32 records the one-based mixed slot of each uniquely matched
plan body. The worker publishes body ordinals at the mixed slots it derived
from committed inputs. When starting plan draw decoding, the resident
resolver checks both plan stamps, row counts and the entire ordinal binding.
If the tables are ready and match, the renderer resolves the plan draws
through the host order table. A late, missing or incompatible table keeps
the existing plan resolver for the complete source block. Once decoding
selects the table, the normal source ownership lease and resident failure
path apply. The imported World still precedes HUD.

The forward route covers plan-backed terrain placements in the mixed
stream. Original sort and visibility supply the compatibility writes, and
the original consumer still emits the operation stream, including
interleaved actor and effect work. Removing those calls needs a separate
ownership change.


## Reuse a ready mixed order

Mode 7 uses the forward queue channel and the same full original
qualification. The worker publishes a complete permutation and its exact
signed depth vector in original insertion order while it holds the lease.
Depths and the map generation, revision and terrain art stamp occupy a
reserved tail of the request area. Slot indices occupy the existing reply
area. The commit stamp precedes release to idle. Variable-size requests
stay below the reserved reply data.

A later view-zero World can borrow this reply while it holds the input
lease, before it publishes a suffix. The adapter requires a complete current
terrain plan, the current qualified map generation and revision, art, tick
and light identity, and the same row count. It stages the current local raw
rows while comparing every exact input key in its submission slot. The
permutation must contain each slot once in ascending signed depth order.
The complete insertion-order key sequence determines the original
quicksort's tie permutation. Raw pointers, row payloads and the tail
lane always come from the current local queue.

The only store to the compatibility queue is the complete staged
permutation. The owner then releases the turn with the reused state. It
runs the original visibility and consumer with the current rows, and the
existing resident source and world acknowledgement contracts still apply.
The owner checks an already available reply with a single attempt. When
the check fails it runs the original sort and permits a fresh observation
on a later World. An exact key hit skips that frame's legacy layout
packet and flag witness. Full qualification compares original consumer entry. Refresh checks
committed terrain, visit layout, flag writes and ground pick. There is no extra worker wait before sort, and no changes to
the existing terrain plan pickup policy.

## Ordinary terrain draw bypass

`MNM_NATIVE_TERRAIN_DRAW_BYPASS=1` admits the resident `auto-forward` and `auto-ready` routes.
The private PE32 splice verifies the six-byte indirect CALL at `0x005003c3`
and the ten-byte continuation at `0x005003c9`. It reconstructs the exact
five-argument cdecl entry frame with the original return address. It
checks the selected `0x0059603e` producer, current batch owner, active
destination, checked plan ordinal and already prepared source. The live
frame and palette comparison and recovered family-3 workspace, flags,
floating state and AX contract stay in use. The caller's clip setup and
AX continuation execute at their original points. Each admitted raster
contributes the same canonical descriptor and palette/frame checksum to
the existing World acknowledgment.

The producer sends a V3 packet extension for an ordinary bypass placement.
The twelve-byte form carries a size, the logical operation sequence, and
`0x4d54` above the one-based 16-bit plan ordinal. Consecutive ranks from
the same route use the usual 20-byte run extent tagged `0x3252544d`.
The decoder requires a resident terrain context, bounded unique ordinals,
an ordinary raster and its zero AX class. It resolves the same plan frame,
placement and palette as the established format at the same sequence.
An interleaved operation closes the current run. The existing World
import orders the completed World ahead of HUD.

Missing preparation, a stale ordinal, special palette or clipping
dispatch, source disagreement, and diagnostic hooks use the checked
original indirect target before the adapter changes the stream.
Once a placement is emitted, resident validation and the existing
failure path own completion. Compatibility terrain rows, visibility,
picking, and game-side history retain their original ownership.

### Ready terrain plan on the one-way route

The opt-in one-way catalog keeps the `MNMWTA01` dictionary at its original
offset and appends a `MNMWTAR1` table at `MNM_TA_PLAN_OFFSET`. The suffix
uses the V2 draw rows and the two rank tables. A separate `MNMWTP01` slot
holds the current committed map and published-light reference. The source
worker is the sole writer of the source dictionary and the plan rows. The
engine owner supplies the rank tables from the original sorted rows before
emitting any run. Ranks count the matched terrain rows. An intervening
record still ends a run.

The original owner submits before view-zero traversal. It checks once at
sort return for the current turn and exact live row bindings. Every ordinary
planned row needs a prepared source and a unique live match for depth, frame,
anchor, shade, palette and cell. Failed or late requests leave the default cell
route available and in-flight requests remain leased until the worker replies.
Accepted plan rows remain readable through the resident World acknowledgement.
The decoder can use one context of each type in the same stream. Both types
retain their original positions relative to other draws and later HUD
commands. Original queue construction, sort, visibility, picks and the
recovered raster side effects remain with PE32.

### One-way cell placements from the raster splice

`MNM_TA_BYPASSED_PLACEMENT` has the same 20-byte record as
`MNM_TA_PLACEMENT`, with the logical sequence, immutable source handle and
cell ordinal. The existing one-way context supplies the projection,
translation, canvas and clip. The tag accounts for successful admission at
the pinned ordinary raster call site. Both records decode through the
existing source and projection checks in the same mixed draw order.

The splice validates the live kind-33 queue row, canonical frame and
palette, prepared runs and recoverable caller state before it can publish
the compact cell. The native path commits the original zero return and
workspace effects. Any refusal resumes the selected general raster.
