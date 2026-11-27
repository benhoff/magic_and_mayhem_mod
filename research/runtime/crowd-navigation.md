# Incremental crowd navigation

This is intentional gameplay policy, separate from the recovered No-CD baseline.
The first increment removes overlapping group-move destinations. It does not
replace route search, change creature collision, or solve opposing passage traffic.

## Playable adapter

The normal native launcher enables crowd navigation and bounded idle yielding:

```sh
./run-native.sh
```

The normal launcher supplies the selection-only controls adapter. If overriding
that setting, use `MNM_RTS_CONTROLS=selection` or `1`. Set
`MNM_CROWD_NAVIGATION=0` for original move destinations and no idle yielding,
or `MNM_CROWD_YIELD=0` to disable yielding alone. `MNM_RTS_CONTROLS=0` defaults
both policies off and refuses explicit crowd activation. Conflicting diagnostics
retain their existing hook ownership; standalone research launchers require
explicit activation. No settings or saves are rewritten by this feature.

This first adapter admits unmodified ordinary right-click ground moves for
2..32 selected living player-owned creatures in a settled campaign World. It
accepts ground profiles with widths1/2, heights1..5 and no flying/special-state
override, on canonical toroidal maps up to256x256x32. Mixed profiles can participate
within those bounds. Queued orders, spells, force attacks, actor clicks, other
command modes, single-creature commands and unsupported profiles retain their
original command bytes. Quick Battle and multiplayer are outside this adapter.

The original engine already adjusts group destinations through517a50. Its
4fdad0 callback emits ordinary21-byte opcode5 records, with slot at12, XYZ WORDs
at13/15/17 and two mode bytes at19/20. The adapter lets this callback execute once,
then inspects only its newly appended batch. Original non-overlapping goals remain
unchanged. Conflicts reserve larger footprints first, then assign nearby goals
within six XY cells. Each actor keeps its original destination Z, including
when the original callback places a group on a slope. Approach distance breaks
candidate ties.

Every modified plan must pass original terrain legality4f4900, footprint
occupancy4f47d0 and local terrain connection4f4ba0 from that actor's original goal.
The last check prevents placing an arrival point across an intervening wall merely
because the destination itself is legal. It does not establish a complete route
from the actor's current position. Original search and movement still decide that.
At most512 candidate-provider calls are allowed per batch. Insufficient space or
budget preserves the entire original batch, with no partial formation publication.

Staging verifies the source executable hash40209ca7…b7168 and helper entry bytes.
Runtime guards verify the preferred image base, settled World/input thread,
profile/map dimensions and canonical tables. Before publication the complete
append, command lengths/counts, buffer identity and actor generation/ownership/
profile are rechecked. Only the six destination bytes in each admitted record
can change; timestamps, command order, count, modes and all other bytes survive.
Live map contents remain original-owned inputs, not a separately reconstructed
World. Actor pointers are read afresh on each callback. Retained numeric pool/map/profile
address identities are compared before current storage is read; no stale pointer
is dereferenced across callbacks.

### Completed Move hold

```sh
MNM_CROWD_HOLD_MOVE=1 MNM_CROWD_YIELD=0 MNM_RTS_CONTROLS=1 ./run-native.sh
```

The optional hold applies to eligible creatures in the verified ordinary group
Move batch. It becomes eligible after the original World is observed moving the actor
toward its assigned destination. On arrival the actor's cell, route destination
and home must all agree. The adapter then declines the original world-object
pursuit call at `0x518585` for that idle actor. Earlier autonomy checks and
original route execution still run. Later actor commands, including the Move
and Stop inputs, release the hold. The original header-only pause and resume
records preserve buffered and completed Move orders. World, generation, owner, profile, eligibility
and goal checks constrain the hold to the live actor and its current order.

The hold defaults off. The launch above reproduces the full controls and
yield-disabled setup. Eligibility is sampled independently for each pending
actor while its original order remains eligible. This includes rapid group
orders and right-clicks that end progress tracing. Sampling requires a
captured World and the original engine's live movement, goal, and footprint. Selection-only mode also supports the hold
with the default idle-yield setting.

The trace records the first suppression and later command release. It buffers
up to 256 records and writes them on normal detach. A bounded i386 replay
passes a guarded idle-yield Move through the original Region producer and
observes release for the addressed blocker. [Bounded checks](completed-move-default-final-bounded-20261126.json)

A selection-only replay with both policies enabled held the two destinations
through 260 World updates. Ordinary replacement Move records released the
earlier holds, and the zombies moved to their new goals. An earlier full-
controls replay also exercised Stop. In the calibrated crossing the two
crocodiles received their original ground Moves. Both zombie holds released
before that order. The producer trace below identifies the intervening pause.
The hold stays opt-in.
[Selection replay](completed-move-default-final-contact-20261126.json) · [Ground crossing trial](completed-move-default-final-ground-crossing-20261126.json)

The earlier paired profiles had inconsistent hold-off cadence and CPU. The
later hold-off run with the minimap changes reached 19.65 World updates per
second across the 12-creature route. The exact final pair measured 19.96 Hz
with the hold off and 19.87 Hz with the hold on. Mean outside-pacer CPU changed
by +1.31 ms per World update. The pair exceeded the 1 ms added CPU budget. The
mean update interval changed by +0.46%. Army-scale timing remains open.
[Rollout analysis](completed-move-default-rollout-review-20261126.json)

Normal play keeps destination spreading and bounded idle yielding enabled.
Completed Move holds remain available through `MNM_CROWD_HOLD_MOVE=1`.
The retained temple crossing qualifies one held-blocker approach. Existing
coverage includes the two-mover full-controls cadence passes. The selection-only
shuttle reached 19.863 updates/s, with seven of eight inputs admitted as ground
Moves. The stricter replay withheld the click at an unstable ground pick.
[Selection-only validation](navigation-performance.md#selection-only-navigation-defaults)

### Pause handling and hold dispatch

The original producer trace identifies World pause as the source of the two
releases. The call at `0x46ee4e` submits a zero-tag opcode 26 with a 12-byte
header. The following opcode 5 records target only the two crocodiles. The hold
now preserves this exact pause record and the existing opcode 27 resume record.
Player actor orders and unrecognized headers retain their release behavior.
[Original producer trace](hold-command-diagnostic-20261126.json)

The selector checks the actor pointer against the original pool and the slot’s
hold state before saving floating-point state. Ineligible slots take the
original path. Eligible slots still pass through the original guarded state
preservation and World checks.
[Combined adapter checks](hold-command-final-checked-20261126.json)

The combined temple replay kept both holds across pause and the unrelated
crocodile order. One zombie remained at its held destination. The original
engine relocated the other during the crossing. The replay recorded no verified
native sidestep by a held blocker.
[Combined temple replay](hold-command-final-crossing-20261126.json)

The matched timing runs used 12 creatures, eight group orders and idle yielding
in each arm. The pairs measured 20.00 to 20.00 Hz and +2.40 ms outside-pacer
CPU per World update. The earlier counterbalanced series and the current pair
are recorded separately. Rollout timing remains unqualified. Army-scale timing
remains open.
[Rollout analysis](hold-command-review-20261126.json)

### Completed Move hold CPU budget

The held-blocker approach checks for an overlap between the route prefix and
the live cells of held creatures before validating the map and reading its
occupancy. The first possible contact still goes through the existing checks
for map identity, intervening occupants, actor lifetime and command admission.
The overlap uses the largest supported footprint and wrapped coordinates.

The selector rejects out-of-pool and non-slot pointers using the modular
inverse of the original actor stride. It saves x87, MXCSR and the eight XMM
registers using the same layout as the World tick bridge. The FEX fixture
checks registers, flags and floating-point state on fallback and successful
suppression. The original-helper fixture includes the held-blocker crossing.
[Focused controls](hold-budget-controls-entry-20261127.json)

The first matched pair with the route-prefix filter measured 19.020 and
18.525 updates/s with the hold off and on, respectively. Mean engine-thread
CPU outside the pacer increased by 5.346 ms per update.
[Route-prefix filter pair](hold-budget-comparison-20261127.json)

The fresh pair with the faster selector used the same 12-creature checkpoint,
host artifact, full controls, idle yielding and eight ordinary Moves. Both
actors reached their exact goals on every Move. The hold-on capture witnessed
16 holds and 14 releases.

| Metric | Hold off | Hold on |
| --- | ---: | ---: |
| Advancing World updates/s | 19.967 | 19.992 |
| Mean engine-thread CPU outside the pacer | 16.529 ms | 19.233 ms |
| Mean CPU from accepted update to animation | 5.263 ms | 6.759 ms |

The 2.704 ms increase exceeds the 1 ms budget. The earlier pair used a
different source base. Both pairs include original and native work across the
update, so they leave the selector's exclusive cost unresolved. The hold
remains opt-in.
[Faster selector pair](hold-budget-entry-comparison-20261127.json)

### Clearing a held creature from an approaching route

The temple replay recorded one original sidestep command for the zombie at (21,
46, 4). It walked to (22, 46, 4) and settled before the crocodile reached (20,
45, 4). The other zombie kept its held cell. The crocodile reached the
inspected waypoint after 45 World updates in this replay and 50 in the matched
baseline. This is one campaign crossing. Performance at scale, active player
interruption and general passage recovery remain pending.
[Yield policy and replay](idle-yield.md#clearing-a-held-creature-from-an-approaching-route)

## Reusable policy and diagnostics

`game/navigation/crowd_navigation.*` owns allocation and progress observation
over numeric snapshots. It has no executable offsets, Qt, Wine, original-memory
layout or pathfinding-library dependency. Build it independently:

```sh
cmake -S game/navigation -B working/build/crowd-navigation
cmake --build working/build/crowd-navigation --parallel 2
ctest --test-dir working/build/crowd-navigation --output-on-failure
```

`runtime/crowd-navigation/adapter.h` is the build-specific binding, composed with
the existing controls DLL and staged launch authorization. The build cache also
pins both native input and navigation policy sources. Future native simulation
can consume the same policy with its own standing/connection provider.

An activated session opens `crowd-navigation.bin` beside its staged session
metadata at the first admitted order. The header is written on that input path;
at most4096 rows (768KiB) accumulate in DLL-owned memory. Normal process detach
writes rows and a completion footer. There are no tick-path file writes. A crash,
forced termination or failed/partial flush leaves an unfinished trace, which the
reader rejects. No existing file is overwritten. Diagnostic failure does not
alter commands. The cap is shared by all orders in the session.

The private live harness opts into `MNM_CROWD_TRACE_INPUT=1`: each admitted input
flushes the buffered prefix, without repeating rows. Tick callbacks still only
append to memory. This allows checking the original command's ground layer
before treating a click as a crossing. The reader accepts whole unfinished
prefixes only with `inspect(data, complete=False)` and marks them incomplete;
recovery analysis rejects them. Normal detach must still supply the verified
footer. Public launches leave prefix streaming off.

Version2 uses16-byte `<8sII` header `MNMCRWD1`, version2, row size192; rows contain
48 little-endian DWORDs. A16-byte `<8sII` footer is `MNMEND02`, row count, zero.
The maximum file is786464 bytes. The reader also supports historical version1
input-triggered128-byte rows without a footer.

| DWORDs | Meaning |
| --- | --- |
| 0..7 | Sequence, kind1 plan/2 sample, game tick, original session/order/slot/generation/owner |
| 8..13 | Original goal XYZ, assigned goal XYZ |
| 14..22 | Observed cell XYZ, fine XYZ, current engine destination XYZ |
| 23..30 | Policy/observation result, provider calls, changed-goal count, width, height, route count, behavior, last progress tick |
| 31 | Source:0 input plan,1 world-counter boundary,2 lifecycle invalidation |
| 32..36 | Contact status, route cursor, selected route point XYZ |
| 37..46 | Unique occupant slot/generation/owner/idle/behavior/XYZ/width/height; slot=`0xffffffff` and remaining fields zero when unresolved |
| 47 | Reserved zero |

The guarded tick bridge verifies and replays the five original bytes at0046b496
(`mov [006c4830],eax`), then observes at most once per five counter ticks on the
already-established input owner thread. This is the counter store before the
rest of that advancing update, not an end-of-update or wall-clock sample. It
preserves all registers/flags, x87, XMM0..7, MXCSR and LastError. The x87 path uses
FNSAVE/FRSTOR plus explicit SSE preservation: a bare FXSAVE/FXRSTOR round trip
showed x87 stack drift in the local FEX fixture. The accepted thunk must pass the
same512-byte state comparison against an independent unhooked counter store.
Engine-cadence diagnostics own the same marker and cannot be staged concurrently.

The current group retains numeric order/lifetime identities; a new right click
retires the previous cohort. Pending, moved, quiet, arrived, replaced and
identity-changed outcomes remain separate. World/owner/map/pool/session changes,
rollback, slot reuse, death and unsupported or changed profiles retire affected
tracking. Retirement rows retain the original cohort identity and omit raw fields
from a different lifetime. No input callbacks are needed to continue observations.

For quiet samples only, the adapter inspects the route point selected by actor
`+0x977` from `+0x97f+28*cursor`, with count `+0x97b` bounded to16. Only an adjacent,
different, same-Z point on the canonical toroidal map is admitted. It scans at
most20 footprint cells per actor, using cell flags `+0x0a & 3` and unsigned token
`+4`; self and `0xffff` are exempt. A unique foreign token must resolve to a live
actor whose supported footprint actually covers the observed cell. Its numeric
lifetime, owner and conservative idle predicate are recorded. Multiple distinct
occupants are ambiguous; missing/nonlocal routes, invalid maps/tokens and stale
footprints remain unresolved. The samples distinguish friendly idle occupancy
from enemy or active occupancy without changing either creature.

A route-point conflict is an observed occupancy witness, not proof of why motion
stopped, a complete next-step decision, sustained blocking or deadlock. Tokens
may also reserve movement cells; unresolved/nonlocal segments must stay explicit.
No commands, map writes, AI state changes, route searches or random calls occur
in the observer. It supplies evidence for a later bounded yielding policy.

```sh
python3 tools/crowd_navigation_trace.py /path/to/session/crowd-navigation.bin --summary
```

## Acceptance and next increments

`tools/test-crowd-navigation.py` binds both new contracts prospectively, runs
native/sanitized/freestanding32 policy checks, the actual configured adapter
against synthetic service peers, and the same adapter with unchanged original
terrain/occupancy/line helper bytes on an authored map. It also builds the PE32
DLL, checks default controls/launch/configuration and trace decoding, stages a
guarded import-only executable and verifies immutable originals before/after.
Generated reports and tested artifacts remain SQLite-backed.

The fixtures cover overlapping group arrival, mixed footprints, narrow legal
arrival space, a separating wall, toroidal seams, insufficient space, work-budget
exhaustion, order replacement and lifetime changes. Adapter cases cover malformed
and duplicate records, ownership/profile changes, producer rotation/count drift,
modifier preservation, one original callback, original result/LastError and
bounded diagnostic failure. Existing distinct formations are unchanged.

The previous destination-only [bound result](crowd-navigation-launch-path-bounded-20261125.json) passed17517
policy checks on native64, ASan/UBSan and freestanding32;760 synthetic adapter
checks and187 checks with unchanged original map helpers. Each adapter run also
passes104 existing controls checks. The standalone CTest, nine configuration
checks, two trace-reader checks, public-launch regressions and PE32/import staging
pass. That historical DLL SHA-256 is
`886d32c44463f42220d2d7ec0b17cf05db75e5c7597c513ba244d52a93f1e340`.
The earlier bound results retain their original hashes before the final publication
rechecks and explicit Wine trace-path authorization; they supply no final-source
validation credit. The launcher maps the trace explicitly through Wine Z:.

The [tick/contact bound result](crowd-navigation-tick-accepted-bounded-20261125.json) binds
the current sources prospectively. It adds execution through the actual installed
tick bridge with no subsequent input callbacks, independent counter-store and
x87/SSE/flags/register/LastError comparisons, every tick guard byte, protection
refusal, duplicate/near ticks, rollback, lifecycle/identity/order/profile/map
changes, local/seam occupancy, self/empty/stale/enemy/ambiguous contacts and strict
version2 footer/identity decoding. Original-helper fixtures still use an authored
map: the new blocker observations are not compared with live original movement.

These are bounded offline checks. Live campaign input, completed group movement,
performance, save/load lifecycle and longer sessions remain pending. No broad
live navigation or gameplay-equivalence status is claimed. Playback acceptance
should compare group arrival, an idle doorway blocker, same-direction passage
traffic and opposing traffic; this increment improves only destination conflicts.
The remaining scenarios expose the next work rather than promise automatic
recovery. A running user's other session is not stopped for this validation.

Next validate real campaign traces for this observation increment, then add bounded
friendly idle yielding that preserves prior intent, followed by stable passage
priority and circular-wait recovery. Reuse the numeric identities, admission provider and bounded publication;
keep each intervention separate from recovered baseline rules.


Binary coverage boundary: this native host policy does not implement the original
World-update, route-consumption or occupancy function bodies. The No-CD ABI and
instruction pins above identify adapter inputs, not additional recovered-body
coverage. A draft attempt to add those original-body associations could not be
accepted because the historical build inventory payload438a39a2… is unavailable
in locally retained stores. The existing native-policy mapping scope remains
empty; no inventory coverage or full audit is claimed. Exact source PE, marker
bytes, host policy execution and adapter acceptance remain independently tested.


The [combined-tree result](crowd-navigation-tick-combined-bounded-20261125.json)
rebinds the same native-policy contracts after retaining the independently landed
cooperative Menu/RTS keyboard callback and delayed hover title. The tick fixture
resets installation state only in its authored test setup; production retains the
callback cycle guard and known-peer admission. The combined code reruns the full
bounded crowd suite, including the incoming keyboard-composition controls. Live
DLL initialization order and campaign play remain pending.


The [final contact-guard result](crowd-navigation-tick-contact-guard-bounded-20261125.json)
adds explicit canonical peer-position/vertical-extent and owner-domain checks
before overlap can certify a contact. The reusable allocator deliberately treats
malformed coordinates as a conflict to reject placement; the observation adapter
must not mistake that conservative result for a trusted peer witness. Negative
peer coordinates and an out-of-domain owner are covered by dedicated fixtures.
This tightens diagnostics and leaves movement-command publication unchanged.

## Idle-yield increment and live admission correction

[Friendly idle yielding](idle-yield.md) builds on the same numeric
policy and guarded original-command adapter. Public launches enable it alongside
crowd navigation; `MNM_CROWD_YIELD=0` disables it. It performs one short move per
admitted blocker, with bounded contact dwell, candidate checks and attempts.
Ordinary player orders retain priority; there is no automatic home restoration.

The live probe found that rejecting nonzero profile+0x44 excluded the campaign's
crocodiles. Modes0..3 now pass unchanged into the recovered22byte parameter's
+0x0c field. Other profile and publication guards remain independent. Capped
`crowd-admission.bin` input records diagnose refusals even when no group plan is
admitted; use `tools/crowd_admission_trace.py` to decode them. Completed baseline
and yielding traces remain different from successful movement or crowd recovery.


## Slope admission and bounded live follow-up (2026-11-25)

The pre-fix [admission capture](crowd-doorway-off01-20261125.json) records a
100x100x25 map with anchor75,21,6 and valid original actor destinations including
74,22,5 and75,23,5. Requiring every goal to equal the anchor's Z rejected the
whole group. The allocator now bounds the XY radius while retaining each actor's
original Z for every candidate. Canonical bounds, vertical footprint overlap,
provider admission, probe cap and atomic fallback remain enforced. This introduces
no vertical route search. The Z65535 adapter fixture is an authored negative,
not an observed campaign coordinate.

The [retained on/off analysis](crowd-doorway-analysis-20261125.json) binds the
same initial save bytes, native source fingerprints, copied host and ordinary
input script. Completed traces record original-engine movement and arrivals;
the on arm includes two spread destinations. Combat and differing later actor
states prevent treating this as a controlled doorway obstruction. No idle-blocker
recovery is established. Neither a no-space plan (which preserves original
commands), an append, nor ordinary group movement establishes yielding benefit.

[Final bounded checks](crowd-doorway-bounded03-20261125.json) cover mixed-height
placement, disjoint vertical footprints, failed same-layer admission and original
helper/producer fixtures. [Shared selection checks](crowd-doorway-selection01-20261125.json)
exercise the unchanged Region/projection instructions and configured bridge.
Historical applicability planning encountered an existing archive hash mismatch;
no historical freshness or full-corpus audit credit is inferred. Broad live
integration, corridor recovery and player-order interruption remain pending.

The hold is pinned to No-CD build `40209ca7…b7168`. Its controller call at
`0x518585` belongs to the [original autonomy controller](creature-autonomy.md).
Actor commands enter the [original Region producer](rts-controls.md) at
`0x537bd0`. The original resume path uses the 12-byte constructor at
`0x473870` before the producer call at `0x46cf5a`.
[Replay and original call-site evidence](completed-move-hold-analysis-20261126.json)
