# Use the player’s Attack group for combat approaches

V4 automatic combat approaches are enabled by default in the native campaign
with the normal RTS controls and crowd movement settings. Use
`MNM_COMBAT_APPROACH=1 ./run-native.sh` to select V3, or use this command
to keep the original combat route choices.

```sh
MNM_COMBAT_APPROACH=0 ./run-native.sh
```

Select two to eight ordinary ground melee creatures and right-click one enemy. The guarded RTS
adapter observes submissions during that one original World right press.
The combat adapter waits for every corresponding original Attack to be
accepted, then sends the roster to the planner. A new eligible accepted
batch replaces the previous roster. Selection changes alone leave an issued
Attack in effect. Over-limit, modified or unqualified inputs follow the
original route behavior.

The observer binds each member to its exact submission, accepted order and
generation. A different submission, Move, target lifetime or World
interrupts eligibility. The automatic planner covers eligible ground melee
creatures and visible supported ground enemies. It checks standing, melee
reach, distinct footprints and a complete route.
The original engine owns command acceptance and route installation.

The automatic channel begins empty. It uses the selected version's group packet extent and
publishes a validated roster together with the request after the worker
acknowledges the preceding request. The V1 single-slot and V2 fixed-group
options continue to use their own launch settings. Choose one option for a
session. The automatic option requires native resident single-player
gameplay and RTS controls. Ordinary crowd destination spreading and idle
yielding can run alongside it. The public default applies to the staged
resident gameplay profile with crowd movement enabled. Navigation profiling,
engine cadence tracing and the passive command observer skip the automatic
default. An explicit combat setting or either manual slot option takes
precedence.

The channel controls exercise exact commit matching, later roster replacement,
stale orders and lifetimes, and clearance of inherited raw activation.
They run the V1 and V2 compatibility checks.
[Controls](combat-auto-cohort-controls-exact-20261126.json)

## Checked campaign Attack

The native campaign ran with combat diagnostics enabled and crowd movement
disabled. Its V3 roster was empty before input. One right-click on hostile
slot 2 produced five contiguous submissions and five accepted Attacks on
the same World tick. The automatic roster then matched all five creatures
selected in the game. The worker answered five route requests, and the
original engine installed a four-waypoint approach toward `(77, 24, 6)` for
slot 11 under its accepted Attack.

The x86 observer test also samples a creature between submit and commit and
verifies that the pending submission survives until acceptance. Fresh
validation covers this one live roster and the controlled replacement
roster. [Campaign evidence](combat-auto-cohort-qualified-live-20261126.json)


## Repeated Attack and Move with normal movement settings

Crowd and combat share the guarded original command producer at `0x537bd0`.
Crowd spreading preserves the pending Move identity while adjusting its
verified queued destination. An idle ally’s sidestep uses a separate
same-thread notification after the producer confirms the original Move append.
That Move fences combat activity for its actor and stays outside player
right-click capture. The original engine still decides which order commits.

In a private campaign, five large creatures attacked one enemy, received a
spread ground Move and attacked the same enemy again. The sequence ran twice.
Both Moves committed distinct destinations for all five creatures and changed
four destinations from the original queued coordinates. Three accepted Attack
batches used fresh orders. Before the first Move, the original engine
installed a four-waypoint route for slot 11 under its first Attack, using
the planner’s destination at `(77, 24, 6)`. A separate attempt accepted the
Attack group without applying a route during the observed interval.

The live run used full RTS shortcuts to select the group. Idle yielding was
enabled. Its trace ended at the header, so the live proof covers coexistence
and the original Attack/Move handoff. The x86 fixtures cover an actual original
producer append for a sidestep and its effect on the addressed actor’s Attack
identity. That earlier campaign did not encounter an eligible sidestep.

[Campaign evidence](combat-normal-crowd-repeat-qualified-20261126.json) ·
[Combined controls](combat-normal-crowd-controls-20261126.json)


## V4 public default validation

The public launcher chooses V4 with the normal selection controls, crowd
movement, idle yielding and completed Move holds. In the private Misty
Marshes fixture, the player selected both summoned ground attackers by
double-clicking one of them. A single right-click produced two original
Attack orders on a grounded Crocodile. The game installed V4 approaches
for both attackers. The retained application receipt for the first
attacker placed it one layer below the Crocodile. The second attacker
received a later route after the enemy changed layers.

The fixture relocates the player start and uses defensive settings to keep
the Crocodile on the shelf. This check covers launch and route installation
under those conditions. The launcher controls also exercise explicit V3,
off, manual groups and incompatible profiles.

[Default-launch replay](combat-v4-default-qualified-campaign-20261127.json) ·
[Launcher controls](combat-v4-default-controls-20261127.json)

## Earlier V3 public default validation

The public Qt launcher picked automatic combat, crowd destination spreading and
idle yielding without a combat override. Five crocodiles used fresh accepted
Attacks through two interruptions by spread Moves. The original engine
installed a certified route for an active Attack. A three-zombie group and a
single crocodile kept their original accepted Attack orders without automatic
route requests.

A separate temple replay used the public selection controls and explicitly
enabled completed-Move hold to create the blocker. A held zombie at
`(21, 46, 4)` received an ordinary sidestep Move. The combat observer saw its
submission and matching original commit. The zombie settled at `(22, 46, 4)`
before the crocodile passed the inspected route point. The automatic channel
stayed active during the crossing.

The probes use two retained campaign saves. The battle probes use full RTS
shortcuts for repeatable selection and explicit diagnostics for order receipts.
This earlier rollout covered stationary approaches and the shared movement
settings. Multiplayer and frame pacing need separate evidence.

[Campaign suite](combat-default-combined-qualified-20261126.json) ·
[Launch controls](combat-default-combined-controls-20261126.json)


## Moving ground enemies

An automatic Attack can keep a destination while a visible ground target
moves. A same-layer target step of at most one cell in either horizontal axis
keeps the arrival reservation eligible for recertification. The worker uses
the current target pose to check that the old cell still provides melee reach,
legal standing, and a complete route. Larger displacements release the old
reservation. When recertification declines after a target step, the planner
can propose a fresh destination at a later original route request.

The code works at the original behavior-3 route CALL at `0x51a038`. It binds
the current world, accepted Attack, creature and target lifetime, and exact
inputs before applying any destination. It uses the original per-owner
target-access field and refuses unsupported profiles. A moving target with
command mode 1 needs a valid current route point. The planner attempts at
most one group request per World tick and spaces requests for each attacker
by at least sixteen ticks. The original engine owns route execution.

The native temple replay used the public automatic setting. One right-click
gave two crocodiles an Attack on the same ground enemy. During that Attack,
the enemy began moving. The planner supplied `(77, 24, 6)` in place of the
crocodile's earlier destination at `(79, 23, 6)`. The original route call
accepted it and installed four waypoints. The recorded Attack order stayed
the same. In a repeat on the updated adapters, both crocodiles received
fresh certified destinations as that enemy changed position. Each kept its
original Attack throughout the observed replans.

The controls recertify an arrival against a nearby target step, decline the
old destination after a larger displacement, and certify a new route for
that displaced target. They also cover map wrapping and order interruption.
Predictive interception, airborne targets, other attacker types and frame
pacing stay outside this scope.

[Initial campaign replay](combat-moving-qualified-20261126.json) ·
[Current campaign replay](combat-moving-current-qualified-20261126.json) ·
[Moving-target controls](combat-moving-current-controls-20261126.json)

## Larger attack groups

V4 accepts up to eight creatures from one original Attack input. The
`MNM_COMBAT_APPROACH=large ./run-native.sh` override explicitly selects the
same mode. The explicit V3 mode covers two to five Crocodiles.

For six to eight attackers, the planner checks a route for the creature whose
original route request is running. It includes the valid arrival reservations
of all other cohort members and uses the existing per-request work budget.
The original engine handles requests when the planner cannot certify a
destination. A group of nine or more follows the original route behavior.

The launcher and worker controls exercise six through eight members. They
include routing the last member and avoiding that member’s reserved footprint.
The PE32 adapter builds with the same channel definitions. Live campaign
behavior and pacing for these group sizes remain unverified.
[Channel and admission controls](combat-larger-group-current-controls-20261126.json)

## Larger ground enemies

The V4 planner can approach a ground enemy with a 2×2 footprint from the
surface one layer above or below
its base. The original loader caps horizontal creature footprints at two
tiles. New approaches prefer the enemy’s own layer. A previously reserved
destination remains eligible while it still passes the route checks.

At each candidate the planner checks the attacker’s full body, original
melee reach and a complete path. Distinct arrival reservations and the
existing work budget also apply on neighboring layers. The raised-platform
fixture produced two distinct approaches on the lower surface. The controls
also exercise the upper surface, overlapping body volumes at different
layers and the existing flat-ground routes. The public replay above verifies
installation of a lower-layer approach in a live campaign.

[Controls](combat-wide-target-layer-controls-20261126.json) ·
[Recovered profile bounds](native-creature-profile.md)

## Redcaps and Zombies

V4 also lets ordinary ground Redcaps and Zombies use the
automatic Attack planner alongside Crocodiles. Each attacker keeps its own
footprint, height and movement profile. The same accepted Attack, target
identity, standing, melee-reach and complete-route checks apply to mixed
groups and to continuing an existing approach.

The staged worker tests route a Redcap and a Zombie to distinct positions
around the same raised enemy. They also exercise a retained approach, a
six-member mixed roster and refusal of flying or unsupported profiles.

In a campaign replay, two Zombies accepted one Attack and submitted twelve
route requests to the opt-in planner. The game kept its original routing
throughout that encounter. Live installation of a planner route for the
new creature types remains unverified.

[Worker controls](combat-more-creatures-controls-20261126.json) ·
[Campaign admission](combat-more-creatures-zombie-qualified-20261126.json)

## Ordinary ground melee attackers

The V4 automatic Attack policy in `MNM_COMBAT_APPROACH=large ./run-native.sh`
uses each attacker’s current ground profile. Creatures with supported
footprints can use the same approach planner across a mixed selection.
The route hook requires a live actor in the original Attack behavior and
the existing original approach request. The planner certifies standing,
melee reach and a complete route against the same target before an arrival
cell can be used. Each reservation covers the attacker’s full footprint.

The hook and worker share the profile check. Wizard classes, flying
profiles, active special movement and the special water-transition profile
remain on original routing. Ordinary movement refuses type 22, and type
27 has separate handling. Amphibious ground attackers such as Crocodiles
retain their supported profile. Normal native campaign play uses V4.

Staged tests cover a newly eligible 2×2 attacker and 1×1 attacker reaching
distinct positions around a raised enemy, a mixed six-attacker selection,
and refusal of unsupported profiles and earlier wire versions. The PE32
hook builds with the shared check. Campaign route installation for the
newly eligible profiles and its effect on pacing remain unverified.

[Profile and channel controls](combat-ground-profile-controls-20261127.json) ·
[Recovered wizard classes](creature-services.md#ownership-transfer-and-leaf-comparisons-ns45ns46)
