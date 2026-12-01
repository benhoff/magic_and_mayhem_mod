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
