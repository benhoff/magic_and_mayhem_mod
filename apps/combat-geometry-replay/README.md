# Frozen combat geometry replay

This tool captures geometry and evaluates stationary melee positions offline. It
issues no orders and changes no movement, crowd navigation, combat state or saves.
The existing native policy in `game/combat-positioning` remains unchanged.

Enable combat tracing as documented in `runtime/combat-observe/README.md`, with
`MNM_COMBAT_GEOMETRY_ACTIVE=1` as an additional explicit opt-in. The launcher owns
the fresh `combat-geometry.bin` path; inherited paths, stale output and activation
without a staged combat trace are rejected. The usual trace alone stays unchanged.
The collector calls no game functions and reads only at the existing settled
post-World engine-thread observation point. It samples trace sequences
1,64,78,79,80,128,256,512, with a32MiB packet buffer and64MiB total file ceiling.
The buffer lives until the owning injected process exits. Allocation or IO failure
refuses the capture; partial/missing/failed completion never supports replay.

Each snapshot contains the exact64-word actor projections already in its combat
frame, actual player owner/hostility, canonical row/layer tables, all12-byte map
cells, and terrain records through the highest referenced16-bit terrain ID.
The40209ca7 layout sources are the existing `capture.h` actor/global projection,
`tools/route-world-snapshot.py` (map receiver0x6c5490, rows0x6cb942, layers0x6cb8c2,
plane0x6c54a0, boundary0x6c5c80, cells0x6c54dc, terrain0x65660c), and recovered
pathfinding/combat contracts. No new original-body equivalence is claimed.

The collector rereads map/pool/tick/dimensions/owner/table identities, canonical
row/layer values, and all active actor projections before emitting a packet.
This guards a synchronous observation; it is not a general concurrent-memory
transaction. The parser requires an exact complete paired combat trace and byte
identical actor projections, with sequence/epoch/tick/thread/map/pool bindings.
First-frame stationarity is unproven. Later target admission requires unchanged
observed identity, logical/fine position and no motion/command mode across the
immediately preceding combat update. Changes within an update may be missed.

## Replay policy

The legacy adapter composes unchanged recovered code, not copied approximations:

- Full footprint validity0x4f46b0/0x4f3440, terrain support0x4f4330/0x4f32e0,
  movement0x4f3990 and occupancy0x4f47d0/0x4f3550 certify standing. The standing
  check conservatively requires a self-to-self movement admission; it is not an
  equivalence claim for the original0x4f4900 wrapper.
- `meleeReach`0x50bd60 uses its directional source-to-target `test_creature_line`
  0x4f4ba0 callback with the original dedicated parameters1,1,1,3,0,0,0
  (not the attacker footprint). This is the same recovered movement composition, including
  diagonal terrain checks. Current work admits same-layer target geometry only,
  so candidate fine-height does not decide a cross-layer reach branch.
- A separate native breadth-first search explores only same-layer8-neighbor
  steps, up to4096 expanded nodes per eligible attacker. Every returned path
  follows recovered `accept_creature_move`0x514360, endpoint occupancy, and an
  additional conservative peer-footprint overlay. The BFS is intentional replay
  policy, not the original search order or its route-selection oracle.

Living owned ordinary type17 melee attackers with explicit hostile targets are
admitted only with widths1/2,
heights1..5, fitting canonical same-layer ground positions, no flight/form/special
movement and no active motion/command mode. Type22 and unknown movement modes are
refused. Moving/different-layer/unsupported attackers are reported as excluded;
this is a subset evaluation, never a whole-pack claim. The allocator rejects
intersecting admitted initial footprints rather than silently dropping members.
All living peers keep their current footprints, including cohort members; moving
peers also reserve their valid observed next footprint, or movement destination
when no next route point is present. Unknown peer reservation geometry refuses
standing/paths. Captured cell occupants remain authoritative blockers too. No peer
is assumed to leave, yield, change layer or follow a proposed assignment.

Providers expose candidate clearance, reach and positive path certificates.
Skipped checks are null. A false route certificate means **unproven**, including
budget exhaustion; it does not establish global unreachability. Searches and
footprint allocations describe a frozen map, not a simultaneous executable travel
schedule or freedom from path crossings/deadlock. The allocator holds admitted
current contact before assigning alternatives. Candidate paths include explicit
steps, and the report includes the original chosen approach destination.

Each allocation is independent with `previous=nullptr`. Nonzero binding fields
required by the allocator are explicitly snapshot-local evaluation tokens, not
recovered lifetime generations or order serials. They are never carried to another
sample or the game. This work cannot validate cross-update assignment retention,
reduced churn or live movement improvement. It also reports short windows around
observed exits from explicit attack; these do not identify the original branch
reason. Control-flow capture remains necessary before asserting a cause.

## Build and run

```sh
cmake -S apps/combat-geometry-replay -B working/build/combat-geometry -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release
cmake --build working/build/combat-geometry --parallel 3
python3 tools/replay-combat-geometry.py --geometry PATH/combat-geometry.bin --trace PATH/combat-trace.bin --replay working/build/combat-geometry/combat-geometry-replay --report research/runtime/UNIQUE-geometry-replay.json
```

The Python entry point validates trace pairing and stationarity before invoking
the C++ decoder/providers/allocator. Direct C++ use requires those external
admission checks; its FRAME:TARGET argument is not a stationarity certificate.
Reports and their exact paired input bytes use the SQLite evidence writer. Run
`tools/test-combat-geometry.py --output working/tests/UNIQUE --report
research/runtime/UNIQUE-controls.json` for normal/sanitized capture, parser,
provider, route-certificate, allocation and launcher controls. Use the local
storage reservation wrapper around producers.

## Wire format

All integers are little-endian32-bit words; pointers are diagnostic tokens only.
File header16 words: `MNMCGM01`, version1, header_words16, max_records8,
cell_stride12, terrain_stride0x164, build_tag0x40209ca7, file_limit_MiB64,
packet_limit_MiB32, then six zero words.

Packet header32 words: tag1, packet_bytes, combat sequence, epoch, World tick,
thread, pool, cells, capacity, actor_count, dimensionsXYZ, player owner, hostile
owner mask, plane stride, boundary, terrain pointer, terrain_count, then five
block byte lengths(rows,layers,cells,terrain,actors), guarded flag1, seven zeros.
Payload concatenates those blocks. Row/layer offsets must be canonical and terrain
count1..4096. Actor block contains exactly the paired combat actor bytes.
Trailer4 words: tag2, sequence, packet_bytes, FNV1a32 over header+payload.
File footer16 words: tag3, emitted, attempted, reason(1bound/2normal stop/3error),
rejected, byte-budget refusals, then ten zeros. Completed readers reject reason3,
reserved bits, missing/trailing bytes, invalid spans/tables/indexes/checksums and
packet/trace mismatches. Retained malformed fixtures do not constitute live proof.

## Bounded native result (2026-11-25)

The fresh five-unit capture supplies eight complete geometry packets. Normal and
sanitized replay agree: five stationary-target cases, with two snapshots actually
running allocation. They hold one then two current positions and certify16
candidate routes (13 nontrivial). The two units at the later snapshot occupy
distinct admitted positions despite sharing the original chosen approach goal.
Other snapshots/attackers are excluded explicitly; this is not a dense whole-pack
acceptance or a newly assigned live approach. See the coverage ledger and paired
`combat-geometry-native-replay-binding-ready-20261125.json` report for exact provenance.

The repeated slot5 attack exit follows a completed route segment: cursor7/count7,
action15, route phase1, cooldown0 at78, then idle behavior/action and cleared route
at79 with the same enemy reference. A failed request followed by reset in the
recovered `continueCreatureRoute` case3 matches those prerequisites. Its branch
result was not captured, so this remains a focused hypothesis, not a causal finding.

Combined order-line master acceptance repeated the complete capture and controls.
Normal/sanitized replay agree on five independent holding allocations for slot9
and45 candidate route certificates (40 nontrivial), with all other restrictions
reported. The original chosen goal79,25,8 differs from the valid current fighting
position79,24,6. Source/input joins are in
`combat-geometry-combined-binding-20261125.json`. This remains offline evidence.
