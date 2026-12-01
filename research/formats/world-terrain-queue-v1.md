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

The pilot observes at most four view-zero Worlds. Only the sorter can be
bypassed. PE32 still supplies terrain insertion markers and bindings and
executes traversal, appends, visibility and the consumer. The next
ownership boundary needs native placement for skipped and linked rows and
an exact contract for each consumer write. Channel counters report request
count, matching sorts, bypass count, refusals, timeouts, wait milliseconds,
producer CPU in 100 ns ticks and payload bytes. CPU covers request preparation
and reply validation and the commit copy. The pilot sends the full map
snapshot, so its traffic does not qualify a sustained performance cutover.
