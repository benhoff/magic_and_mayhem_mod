# Friendly idle-creature yielding

Intentional gameplay policy, enabled by default with crowd navigation for public
`./run-native.sh` and `./tools/run-qt-shell.sh` launches. Set `MNM_CROWD_YIELD=0`
to disable idle yielding, or `MNM_CROWD_NAVIGATION=0` to disable both policies.
`MNM_RTS_CONTROLS=0` also keeps both off unless explicitly requested. Conflicting
engine-cadence diagnostics default both off; the passive command observer defaults
yielding off. Explicit incompatible requests still fail admission. Standalone
research launchers retain explicit activation. This default changes no validation
milestone: live sidestep completion and corridor recovery remain pending.
The original engine still owns path search, collision, command delivery and AI.

A quiet member of the last admitted group move can ask one friendly idle creature
outside that group to move aside. The contact must cover the next adjacent route
point and remain still for ten game ticks with unchanged numeric identities and
command intent. The blocker must be alive, unselected, nonwizard, owned by the
player, ground-supported, idle, without mana production, targets, engagement, follow, command mode
or queued orders. Unsupported snapshots preserve existing orders.

The native policy checks at most24 locations within two cells on the same layer,
starting perpendicular to the local route. Locations exclude the mover's current
footprint, next route footprint, assigned destination and the group's destinations.
Original terrain4f4900, occupancy4f47d0 and local connection4f4ba0 admit a location.
Each group order permits two attempts, forty ticks apart, and each blocker can be
moved successfully only once. It submits one ordinary move; original movement
returns the creature to idle when appropriate. It does not restore an old location
or issue later commands over player input. Occupied return locations therefore
need no special policy. This does not arbitrate opposing passage traffic.

NoCD40209ca7…b7168 adapter details: the existing46b496 world-counter boundary
samples contact. A separately guarded537bd0 detour replays the exact five bytes
`8b413485c0` (mov/test), then resumes at537bd5 with original flags. It observes
external actor command submissions (including opcode12 queued moves) and cancels
contact dwell; unknown/nested/cast input cancels conservatively. Its synchronous
own command pointer is exempt only during its original producer call. Both
assembly bridges preserve GPRs, flags, x87, XMM0..7, MXCSR and LastError. A failed
hook guard or protection acquisition refuses before publication. Original submit
body537bd0..537c69 copies a record to the enabled current manager6a2898 buffer and
increments its header count. Preflight bounds/writability and exact append checks
surround the call. Unexpected append results disable further yielding.

`crowd-yield.bin` is independently opened on the input path with no overwrite.
Header `<8sII>` is `MNMYELD1`,2,128 (legacy version1 remains readable). Up to64 rows of32little-endian DWORDs are
buffered without tick IO. Normal detach writes rows and `<8sII>` footer
`MNMEND01`,count,0. Row words0..9 are sequence,event(1verified append,2failed
publication,3no space),tick,session,order,mover slot,blocker slot,generation,intent,
attempts;10..15 are old cell and proposed goal;16..22 are provider calls,owner,
width,height,old fine XYZ. Word23 is GetTickCount on the same original process
clock as passive GP samples;24..31 remain zero. Version1 has23..31 zero. The
command prefix remains zero; this clock exists only in the diagnostic row. Trace failure does not change policy.
A command append establishes neither delivery nor successful movement.

Live movement evidence is scoped to the held-blocker crossing below. The private campaign harness uses a cloned stopped Wine
prefix, retained save copy and independent desktop. It never writes simulation
memory or user saves. The baseline input-observer configuration exposed a shared
mouse callback conflict and refused DLL initialization; the probe now runs those
observers separately. No live navigation benefit is claimed from a loaded world
or unverified input. Native host binary provenance is recorded independently.

### Clearing a held creature from an approaching route

A confirmed completed Move hold can yield to another group before impact. The
adapter scans at most four contiguous points from the original mover route.
Each step advances one horizontal cell in either axis and may change one Z
layer. The first occupied footprint must name one current held, friendly, idle
ally outside the group. An earlier ambiguous or unrelated occupant prevents
this approach path.

The sidestep stays on the blocker’s current layer and avoids the entire
inspected prefix as well as the mover and cohort goals. Immediately before the
original append, the adapter rechecks the route, earlier clear footprints,
blocker occupancy and the hold. The cap on provider calls, attempts, and
cooldown remains in force. Ordinary idle yielding keeps its ten-tick stability
check.

The temple replay recorded one original sidestep command for the zombie at (21,
46, 4). It walked to (22, 46, 4) and settled before the crocodile reached (20,
45, 4). The other zombie kept its held cell. The crocodile reached the
inspected waypoint after 45 World updates in this replay and 50 in the matched
baseline. This is one campaign crossing. Performance at scale, active player
interruption and general passage recovery remain pending.
[Route and movement evidence](crowd-blocker-analysis-20261126.json) · [Bounded tests](crowd-blocker-combined-20261126.json)

## Current checks and remaining limits

[Bounded execution](crowd-yield-publish-guard-bounded-20261125.json) passes17517 existing
crowd-policy checks and11995 yield-policy checks in each native, sanitizer and
freestanding i386 run;2239 synthetic adapter checks and487 original-helper/producer
checks, plus108existing control checks in each fixture. The installed producer
hook matches an independent original mov/test path for GPRs, flags and all512
FX-state bytes. Configuration, strict trace decoders, independent CMake/CTest,
PE32 build and source/byte-preserving staging also pass. These are authored-state
checks, not complete original-game or live movement equivalence.

Live admission diagnostics identified profile+0x44=3 in the retained campaign's
crocodile. The previous adapter rejected every nonzero value. The corrected
binding admits modes0..3 and copies that opaque DWORD into parameter+0x0c, as
recovered by5143b2..514418 and4f5a40. Modes above3, flying profiles and special
states still refuse. Existing original helper fixtures now exercise0..3. No
new gameplay label for this field is inferred from the parameter layout.

The independent `crowd-admission.bin` stream opens on a right-click and writes at
most64input rows of128bytes; it never runs from the tick path. Header `<8sII>` is
`MNMCADM1`,2,128 (legacy1,64 remains readable); normal-detach footer is `MNMEND01`,count,0. Row words0..15 are
sequence,stage,tick,mask,XYZdimensions,layerlimit,planestride,pickingclass,inputmode,
cohortcount,failedslot(or0xffffffff),profile3c,profile44,height. Stages1..9 refuse
input modifiers,World/thread,picking,pointer/viewport,actor snapshot,map,command
buffer,actor/profile,cohort size;10admits the initial frame;11refuses the complete
append;12refuses the policy's domain;13publishes a plan. Unreported later
transactional guards remain conservative refusals. A partial stream can diagnose
a refusal but cannot establish normal shutdown or a completed navigation trace.

The original move constructors4fe696,4fef03,4ff038 initialize the first DWORD
from zeroed EBX on those ordinary move-construction paths. The yielding command retains that zero
prefix; it does not invent a timestamp. [Retained construction disassembly](crowd-yield-command-construction-20261125.bin)
and manifest checks pin this build-specific encoding. Final publication also
rechecks the enabled state and exact current mover cell/route point after the
original map helpers. Synthetic helper mutations verify cancellation at that
boundary. No original delivery or complete route comparison is inferred.

The combined RTS DLL also exposes the incoming idle-finder peer. Both exports
remain present. Yield eligibility additionally excludes nonzero actor+0xfc mana
production and types24..26, matching the finder boundary without changing its
selection policy. All standalone adapter runners link the new native policy;
combined tests execute the existing idle-finder and controls fixtures too.


Admission version2 keeps words0..15 unchanged. At stage12, one bounded record
per rejected actor adds anchor XYZ at16..18, position at19..21, raw original goal
at22..24, width,height,generation,session,order at25..29;30..31 remain zero.
Other stages have16..31 zero. Raw diagnostic coordinates need not be valid goals.
The cap remains64 records across the entire stream.

The [bounded live on/off comparison](crowd-doorway-analysis-20261125.json) did
not establish idle-blocker recovery. `tools/crowd_recovery.py` requires an exact
prior idle contact outside the cohort, a verified append, subsequent mover
progress and sampled blocker arrival at its proposed goal within30seconds on
the same process clock. Missing legacy clocks, death/owner changes or missing
witnesses refuse recovery credit. The GP stream does not independently carry
allocation generation; sampled identity continuity is a bounded witness only.
The campaign's combat and incidental contacts are not a controlled doorway test.

The private harness pins crowd navigation on and yielding explicitly on/off,
uses fresh stopped prefix/save copies and retains actual host/EXE/DLL bytes.
It closes the exact private backend game window with WM_DELETE_WINDOW to flush
normal-detach trace footers before owned cleanup. This does not prove the native
application's full Main/Quit acknowledgement lifecycle. Stop commands are retained
as ordinary input; without an active sidestep they do not validate interruption
of yielding. No additional original session is needed to reanalyze these inputs.
