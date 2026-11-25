# Passive combat movement trace

This opt-in observer prepares diagnosis of several creatures attacking one enemy.
It extends the existing menu observer's post-World callback, after the original
`0x46afc0` returns. It adds no hook site, engine call, movement command, occupancy
write, route search or crowd-travel dependency. Default launches collect nothing.
The executable is admitted by its full SHA-256 in `prepare-menu-observer.py`;
the trace's `40209ca7` tag alone is not executable provenance.

## Acquisition

Use an owned task checkout, storage reservation and private stopped-prefix loan.
Keep originals verified before/after the run. With verified shared inputs already
provisioned and an appropriate unchanged save available:

```sh
python3 tools/prepare-menu-observer.py --campaign-observe --original-gameplay --combat-trace
MNM_COMBAT_TRACE_ACTIVE=1 python3 tools/run-menu-observer.py PATH_FROM_PREPARE --prefix OWNED_PREFIX
```

Import/load the save through ordinary controls and issue an ordinary attack order.
The launcher admits an explicitly staged passive original-display profile or a
resident native profile (actions, native render/draw and campaign observation).
The latter can retain existing RTS controls, which are necessary for issuing
explicit group attack orders. Pass `--combat-trace` to that profile's preparation
and `MNM_COMBAT_TRACE_ACTIVE=1` to its launcher. Record which controls/policies
were active; native runs do not establish an unmodified original baseline. It rejects
inherited output paths, unstaged activation, incomplete profiles and existing
files or dangling symlinks. The DLL uses `CREATE_NEW`. Preparation alone does not
launch the game. Capture starts when two observed living attackers with the same
owner have behavior `3`, the same living enemy target and a zero original owner
relation byte. The trigger does not require a large creature or stationary target;
those properties must be checked in the resulting case.

All active actors are sampled together after each distinct observed World tick,
up to 256 slots and 512 frames (maximum 33,620,096 bytes including headers/footer).
Each record includes footprint/profile, cell/fine positions, target, chosen and
movement destinations, route cursor/count/next point, progress/step/duration/
accumulator, actions, engagement, displacement and selected state bytes. Offsets
follow `tests/paired-encounter-state.hpp` and the existing crowd profile reader.
Only a valid route cursor/count permits reading the next point. No route is
executed, and terrain cells are not captured.

The adapter requires the settled World receiver/owner and one observation thread.
Unreadable active actors/profiles or changed pool/map/dimensions/tick during a
sample reject the whole frame. Rejected/unsettled samples, pool/map changes and
tick rollback break observational continuity. Equal ticks are skipped. These
checks do not prove an engine snapshot transaction, exhaustive lifetime tracking,
or absence of an intra-update spawn/despawn or same-address reload.

`MNMCBT01` is a little-endian versioned file: 16-word header, repeated 16-word
frame header + N 64-word actor records + 16-word checksum trailer, then a 16-word
completion footer. `capture.h` defines wire positions and `combat_trace.py` names
the actor fields. The trailer is FNV-1a over header/actor bytes; it detects damage,
not authenticity. Footer reason 1 means the 512-frame bound; reason 2 means DLL
detach. Reason 3 is a thread failure and is rejected. Partial writes/forced exits
without a footer are rejected. A completed zero-frame file means no accepted
triggered capture, not successful combat validation. The host report hashes the
entire file; retain its source/staged executable, DLL and input provenance with it.

## Analysis and limits

```sh
python3 tools/analyze-combat-trace.py PATH/combat-trace.bin --report research/runtime/UNIQUE-combat-analysis.json
```

The strict reader checks bounds, sequence, epochs, receiver thread, declared
lengths, unique slots, route metadata, checksum and completion before analysis.
It describes repeated same-target cohorts, large-attacker frames, observed target
changes, chosen/movement destination changes, unchanged movement, route cursor
resets, raw action transitions, target health decreases and occupied next-route
footprints, including toroidal seams. A stationary-target destination-change
counter additionally requires the target's observed cell/fine position to stay
fixed and its motion field to be zero in both samples. Counts are not causes or
recovered decisions: a cursor reset is not proof of a pathfinder call; footprint
contact is not proof of blocking; health loss is unattributed.

Continuity uses observed slot/type/owner/profile/footprint/form and epochs. It is
not an authoritative generation or order serial. No previous allocator plan can
be carried across these samples on that basis. Within-update changes may be
missed. Diagnostic overhead prevents performance conclusions. File bytes alone
cannot distinguish a synthetic fixture from a live run; acquisition provenance
is required separately.

Every analysis explicitly refuses shadow allocation: snapshot-bound terrain,
melee reach and viable approach providers are missing. Legal endpoint geometry
alone cannot establish a route. Next work is a fresh large-attacker/single-enemy
capture, then independently bounded read-only provider capture/replay. The
allocator in `game/combat-positioning` and the crowd movement bridge are unchanged.

## Current validation

`tools/test-combat-observe.py` retains normal and ASan/UBSan/LeakSanitizer native
fixtures, strict decoder/admission and existing passive-profile regressions, plus
the actual observer PE32 build with its dependency hashes. Fixtures exercise two
large attackers, read-only source bytes, hostile triggering, malformed reads,
mid-sample mutation, map/tick boundaries, route bounds, all 256 actors and the
512-frame ceiling. They do not execute the DLL in an original game or establish
live hook equivalence. Live large-unit reproduction and shadow evaluation remain
pending. The retained save loaded in bounded original-display attempts, but its
owner/population differs from the old first-mission input driver assumptions.
No qualifying explicit-order cohort or complete trace resulted; the reader
rejects those header-only files. See the coverage ledger for negative evidence.
Synthetic runs use a 0.125 GiB reservation; bounded private live attempts
use 0.75 GiB after admission under the local 10 GiB free-space floor.
