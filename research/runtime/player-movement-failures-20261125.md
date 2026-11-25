# Player-reported summon and levitation failures

Reviewed 2026-11-25. This note follows three player observations into the original
executable. It identifies inspected paths and candidate mechanisms. None of the
reported incidents has been reproduced or assigned a confirmed root cause. No
engine, configuration, balance or native behavior change is established as a fix.

## Reports and interpretation

| Incident | Player observation | Interpretation and remaining boundary |
| --- | --- | --- |
| Spying Eyes in trees | samadidris recommends burning the narrow garden approach before summoning a row of Eyes, to prevent them getting stuck in trees. | Placement/obstruction candidate. Eyes are stationary by configuration; this is not evidence of a mobile creature failing to find a route out. |
| Adriane on the roof | In Aegea — Elysium Fields, the same walkthrough warns that repeated Levitate casts can strand Adriane on the roof. Defeating her there reportedly puts the exit portal out of reach. | Landing, isolated support and mission-script consequence are distinct questions. The portal producer has not been traced here. |
| Overlord in water/rocks | A player describes levitating the final Chaos Overlord into water or rocks. Near the castle rocks, he reportedly repeats unsuccessful summons toward the Place of Power above him inside the castle. | Displacement and repeated wizard planning are distinct. A single summon task has an issued latch; an endless retry inside that one task is not supported by the inspected instructions. |

Sources, accessed during the 2026-11-25 investigation:

- [samadidris, GameFAQs walkthrough](https://gamefaqs.gamespot.com/pc/143328-magic-and-mayhem/faqs/54771): Elysium Fields and the Spinoza/Felerina garden passage. These are two reports in one walkthrough, not independent corroboration.
- [Lab. Room 19, August 16, 2016](https://laboratoryroomnineteen.wordpress.com/2016/08/16/magic-mayhem-a-delicatesse-for-the-wizards-mind/): final-level Overlord exploit. The post includes a 1.1 image, but does not establish the exact executable used for the described incident.

These concern the original game. Complaints about ignored orders or nearly
useless follow commands in reviews of the 2001 sequel must not be imported as
evidence for these cases. The reports give no save, input trace, precise affected
cell or verified executable hash. Source URLs locate the accounts; this task
retains paraphrases, not full copies of the external pages.

## Build, method and retained static evidence

All addresses are preferred-image VAs in No-CD PE32/i386 `Chaos.exe`, base
`0x00400000`, SHA-256
`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`.
This address map must not be assumed to apply to the reporters' unverified
versions or to runtime host pointers. Function names here are descriptive.

[Static inspection report](player-movement-failures-20261125/static-01.json)
retains bounded original disassembly, the decoded switch mapping, input hashes,
selected configuration sections, tool/source identities, acquisition source and
immutable-manifest results. It is an immutable SQLite-backed report, readable
with `coverage_evidence.read_json`; it is not an original/native execution test.
Collection uses the immutable original No-CD executable and shared installed
encrypted CFG inputs without copying an installation. Original manifest
verification brackets collection. CFG decoding checks packed/plain checksums;
the fresh decoded payloads also match the existing decoded files byte for byte.
The report pins encrypted and decoded SHA-256 values independently.

Example read-only inspection from an installation containing the exact hash:

```sh
objdump -d -M intel --start-address=0x48b4ee --stop-address=0x48b532 working/game-nocd/Chaos.exe
objdump -d -M intel --start-address=0x521dd0 --stop-address=0x5221fa working/game-nocd/Chaos.exe
objdump -d -M intel --start-address=0x4426d0 --stop-address=0x442e90 working/game-nocd/Chaos.exe
```

The report contains the full bounded command set and collector source. Only
instruction-aligned disassembly and decoded switch entries support the findings
below. Full function discovery, indirect callers and all map-data semantics are
not claimed.

## Spying Eye placement

Spell 22 is named Spying Eye; creature section `CREATURE_22` has `TileHeight=2`,
`TileSizeXY=1`, `CanFly=FALSE`, `WanderDist=0`, `GroundSpeed=0` and
`FlyingSpeed=0`. Treating this report as evidence that an Eye should walk out of
trees was an incorrect initial interpretation.

The effect dispatcher `0x48b0f0` reads spell ID from effect `+0x4c`. Its byte
translation table at `0x48ead0` and jump table at `0x48ea2c` map summon IDs
0–26, including 22, to `0x48b4ee`:

| Instruction/callee | Inspected operation |
| --- | --- |
| `0x48b4ee..0x48b4ff` | Delivery types 6/7 enter this summon arm; other types branch elsewhere. |
| `0x48b502 → 0x48f490` | Adjust summon placement using the selected creature configuration. |
| `0x48f545 → 0x491280` | Build the packed 22-byte movement/placement descriptor from configuration. |
| `0x48f552 → 0x4f5230` | Search placement with actor-slot argument `-1`; zero returns failure from `0x48f490`. |
| `0x48b517 → 0x48f690` | Attempt creature admission after successful placement. |
| `0x48f6c8 → 0x4f13f0` | Check footprint occupancy; subsequent paths also check owner limits and allocation. |
| `0x48f74c → 0x5070e0` | Initialize the allocated creature's position/footprint. |

The shared placement search visits bounded local candidates, with outer XY
radius through 5 (`0x4f59d1`), and local vertical checks. Finding a suitable
cell here does not itself establish an escape route or a clear firing line.

An explicit Eye exception exists in terrain support `0x4f3320`: for qualifying
terrain, `(terrain.flags_b0 & 8) || descriptor.type_index == 22` admits support.
See [support rules](pathfinding-cell-support.md) and
[`test_cell_support`](../../reconstruction/pathfinding/route_cell_support.cpp).
It does not bypass every clearance, classification or occupancy check. The
placement search also checks type 22 at `0x4f5842/0x4f5967` on fallback paths;
those instructions alone do not establish tree semantics.

**Confidence:** high for CFG values, inspected calls, dispatch and type exception;
low for attributing the reported tree problem to that exception. The exact tree
cell, classification/flags, placement result and line-of-fire obstruction remain
unknown. A stationary Eye obscured by foliage would fit the wording without
demonstrating a pathfinding defect.

## Levitate, descent and isolated roofs

Spell 80 is Levitate (`ManaCost=12`, `Duration=700`, `Data1=3` in decoded CFG).
These values do not establish a duration-in-seconds formula. The switch maps it
to `0x48bcd6`. After target/status/health admission it resets selected actor
state through `0x50ab30`, then calls `0x522880` at `0x48bd8b`. That helper starts
the platform animation when appropriate, or updates the existing Levitate timer.
[Platform artwork identification](levitate-platform-20261112.md) supplies no
proof of the roof incident.

Maintenance polls the platform at `0x50a3bf`. Animation event 2 reaches
`0x50a504 → 0x520c70`; for the applicable non-flying configuration branch,
`0x520d01` enables actor `+0x104`. The helper chooses an elevated target,
calls placement search at `0x520df5`, and on success requests movement through
`0x50fae0` at `0x520e4e`. This is not a direct teleport from the spell case.
Timer expiry reaches `0x520e70`, whose airborne branch requests behavior 16 and
therefore descending action 24 at `0x521dd0`. Other branches can reset earlier.

The descending callback first tries one layer below, with occupancy,
passability, support and waterline conditions. When that path cannot descend,
it attempts adjusted landing using the shared placement search:

```text
0x521fb1: temporarily clear actor flight-capability field +0x104
0x52206a: set descriptor movement kind to 3
0x522072: set descriptor selector byte to 1
0x522077: call 0x4f5230
0x52207c: test eax,eax
0x52207e: je 0x522135
```

On search failure the callback does not relocate. At `0x522135..0x522162` it
sets destination to current position, restores `+0x104`, and clears airborne
field `+0x108`. A living actor without a pending response reaches
`0x5221af → 0x50ab30`; fall-damage processing follows. This is a candidate for
recovery ending at an undesirable location. Successful landing on a legal but
disconnected roof is a separate candidate. Neither proves the specific incident.
Readable control flow: [`tickDescendingAction`](../../reconstruction/creature-ai/special_flight_actions.cpp).

Separate ascending action `0x5217e0` includes five random relocation attempts
when direct ascent fails. Its wizard-class regional checks and missing-source
region exception are documented in [special actions](creature-special-actions.md).
Its existence must not substitute for proof that the reported Levitate episode
actually dispatched that action.

**Confidence:** high for the landing failure branch and its writes; provisional
for its role in Adriane's stranding. No script bytes have been identified here
that place the exit portal at her final coordinates. A reachability check or
omission in that portal producer is not established.

## Overlord summon task and missing success feedback

Wizard task kind 15 uses constructor `0x41af10`, vtable `0x5c53f4`, preparation
`0x4420d0`, candidate enumeration `0x4422a0`, initialization `0x442680` and
execution `0x4426d0`. These match the discovery family in
[wizard AI research](wizard-ai.md); full original controller composition remains
pending.

| Instruction/callee | Inspected operation |
| --- | --- |
| `0x4426ac` | Initialization clears task byte `+0x279`, the issued latch. |
| `0x4426e1..0x4426f9` | Execution skips issuance when that byte is already set. |
| `0x44270e → 0x51e530` | Query readiness for the selected summon and count 1. |
| `0x442742 → 0x51d570` | Mana-item path when readiness allows but current mana is insufficient. |
| `0x442827/0x442adf/0x442db0 → 0x417350` | Candidate-position adjustment on different selection paths. |
| `0x442899/0x442b51/0x442d92 → 0x40af00` | Candidate cast query, not confirmation that a creature was created. |
| `0x442e75 → 0x57c6e0` | Submit the cast descriptor. |
| `0x442e7a` | Set issued latch immediately after submission, without inspecting a success result. |

`0x57c6e0` either queues the packed cast or calls admission `0x57b710` directly,
depending on the global mode. Creature placement/creation can subsequently fail
in the summon effect path above. The inspected task body does not receive a
creature-creation acknowledgement before setting its latch.

This identifies a plausible feedback gap, not a demonstrated infinite loop.
Repeated attempts need reinitialization/replacement, another task or a different
caller. The exact controller cycle, whether it reselects the same Place of Power,
the failed gate, mana/refund behavior and displaced coordinates remain unobserved.
The latch rules out the simple explanation that this body unconditionally casts
on every subsequent visit.

## Follow-up proof and coverage boundary

Acquire one bounded original reproduction per incident, retaining a starting
save/configuration, exact build, RNG/input sequence and relevant map cells.
Record summon requested/adjusted XYZ, descriptor, placement/occupancy/admission
returns and created slot. For Levitate, record timer, behavior/action, flight
fields, route destination, landing returns and portal event coordinates. For the
Overlord, track task identity, initialization, issued latch, selected target,
cast outcome and subsequent replacement/replan. Distinguish legal isolated
landing, failed landing, intended immobility, collision/line-of-fire obstruction
and script progression failure.

Related contracts: `SP.022`, `SP.080`, `PF.cell_support`,
`AI.special-flight-actions` and `AI.wizard-controller`. This note does not widen
their contracts, register the incidents as validated scenarios, or promote
understanding, implementation, comparison, integration or replacement. Existing
evidence identities, historical results and source-drift limits remain unchanged.
Static instruction/CFG inspection is the only new proof; incident reproduction
and original/native equivalence remain pending.
