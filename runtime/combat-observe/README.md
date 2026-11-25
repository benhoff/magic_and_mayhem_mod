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

Trace-only analysis explicitly refuses allocation: the trace alone lacks terrain
and route/reach providers. The separate opt-in frozen geometry capture and offline
replay in `apps/combat-geometry-replay/README.md` now evaluate admitted stationary
type17 subsets with recovered providers and bounded certified paths. No previous
plan crosses snapshots. Broader packed cohorts, authoritative lifetime/order IDs,
original verdict comparison and live movement integration remain pending. The
allocator in `game/combat-positioning` and the crowd movement bridge are unchanged.


## Native RTS capture driver

`LiveMenuSession` forwards `--campaign-observe --combat-trace` only when
`MNM_COMBAT_TRACE_ACTIVE=1` and resident native rendering/drawing are enabled.
Unset is the default. Invalid activation or an inherited trace output path
refuses launch. The Python admission assigns all three fresh output paths and
rejects stale files, dangling links and inherited path overrides.

Build the owned checkout's native shell and startup control before acquisition:

```sh
cmake -S apps/qt-shell -B working/build/qt-shell -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++
cmake --build working/build/qt-shell --target mnm-qt-shell menu-startup-resources-test --parallel 3
```

Run the bounded session producer under the machine's storage guard, using a
fresh output/report name. It creates a private KWin/Xwayland desktop, a private
legacy X server and a disposable admitted Wine prefix. It imports a fresh copy
of the retained save and its two sidecars into that session's own save store.
The template, shared inputs and user desktop remain outside the input queue.
The default seed is an explicitly identified retained test fixture, not a
promise that the old evidence corpus is permanently available.

```sh
python3 tools/test-combat-capture-session.py --main-root MAIN_CHECKOUT --output working/tests/combat-UNIQUE --report research/runtime/combat-UNIQUE-session.json --seconds 600
```

After the producer reports `desktop-start` and its input queue exists, run the
consumer from a second terminal in the same owned checkout:

```sh
python3 tools/capture-native-combat.py --session-output working/tests/combat-UNIQUE --report research/runtime/combat-UNIQUE-case.json
```

The consumer opens the native Load menu through ordinary input and waits for
three coherent discovery samples. It uses the actual player owner, observed
hostility table and profiles, rather than assumed wizard/enemy roles. Selection
is verified after F1, F3 and Ctrl+T. It focuses the selected large actor nearest
the enemy, calibrates client coordinates against the native input wire and
requires an exact original hover witness before one physical right-click attack.
Its menu-click calibration currently targets the default1100x850 public window;
this is a test UI heuristic, not a general accessibility/geometry contract.
Gameplay projection is a search heuristic guarded by the observed enemy hit.

The supported discovery owner domain is0..7. A large candidate has width2,
height1..5, live ownership and the admitted non-flight state fields. Type+44 is
recorded as an opaque movement parameter: observed ordinary profiles have values
1 and3, so nonzero is not treated as a Boolean flight flag. This discovery
filter is not a terrain, reach, route or full movement-eligibility certificate.
The whole selected type must match the discovered group; it is never silently
trimmed. Actor/order identity remains observational.

`combat-discovery.bin` uses the same checked actor-frame layout as the main
trace, sampled every500ms from the settled World point even before an attack.
It is explicitly discovery, not evidence that a qualifying attack occurred.
`combat-context.bin` is `MNMCCX01` version1: a64-byte header and up to512
128-byte little-endian rows, plus a128-byte completion footer. Rows contain
sequence/epoch/tick, player owner,256 selection bits, thread/count, hostile-owner
bits, readable-state marker, original cursor/ground, viewport/camera fields,
hit-classification mode, reserved zero and FNV-1a over the first124 bytes. They bind to actor
frames by sequence/epoch/tick/thread/count. Ground/cursor data guides heuristic
input only; it does not establish renderer synchronization or legal movement.

Discovery streaming readers accept only verified complete frame/row prefixes
and mark them incomplete until both footers arrive. Incomplete prefixes cannot
enter final analysis. Main attack capture still starts at the existing two-actor
hostile behavior-3 trigger and closes at512 updates. The final consumer separately
requires the requested large-unit cohort and stationary target intervals;
unrelated automatic triggers cannot qualify the requested case. Discovery is
bounded to about256 seconds; all actor files together are bounded to about64MiB.

Older input/order diagnostics are deliberately disabled in this harness: their
mouse-callback hook competes with the RTS adapter. Combat discovery supplies the
needed state without changing that adapter. Crowd navigation is explicitly off.
No pathing or attack policy is replaced.

## Observed case

The first qualified native case sent five owner1 width2/type17 creatures against
hostile owner4 slot2/type25, initially at79,23,6 on a100x100x25 map. All five
retained that target reference. Four kept behavior3 throughout512 updates; slot5
left behavior3 after78 updates and later entered behavior11, with the reference
unchanged. The trace contains14 chosen-destination changes, five during stationary
target intervals,23 cursor resets and277 next-footprint contact samples. These
are descriptive counts, not proof of a pathfinder call or collision rejection.

Most contacts occurred with the motion field unset; for example slot9's258
contact samples all had motion unset. The raw action values are retained. The
capture therefore does not justify calling every contact a blocked path.
The target was initially stationary and had406 stationary consecutive-sample
intervals, but also moved. Two attackers began near it while others approached
from farther away; this is one five-unit case, not a dense large-army stress test.
See `combat-native-qualified-current-20261125.json` and the coverage ledger for
source-bound provenance and per-unit records. Additional fresh-save and combined
candidate observations are recorded separately, without asserting identical
counter values or deterministic live timing.

## Current validation

`tools/test-combat-observe.py` retains normal and ASan/UBSan/LeakSanitizer native
fixtures, strict decoder/admission and existing passive-profile regressions, plus
the actual observer PE32 build with its dependency hashes. Fixtures exercise two
large attackers, read-only source bytes, hostile triggering, malformed reads,
mid-sample mutation, map/tick boundaries, route bounds, all 256 actors and the
512-frame ceiling. The original synthetic report does not execute the DLL or establish hook
equivalence. The native driver now has a scoped live observation; shadow
evaluation and broader hook equivalence remain pending. The retained save loaded in bounded original-display attempts, but its
owner/population differs from the old first-mission input driver assumptions.
Those earlier attempts produced no qualifying explicit-order cohort or complete
trace; the reader rejects their header-only files. See the coverage ledger for negative evidence.
Synthetic runs use a 0.125 GiB reservation; bounded private live attempts
use 0.75 GiB after admission under the local 10 GiB free-space floor.
