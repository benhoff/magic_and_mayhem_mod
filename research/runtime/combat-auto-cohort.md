# Use the player’s Attack group for combat approaches

Enable automatic combat approaches in the native campaign.

```sh
MNM_COMBAT_APPROACH=1 ./run-native.sh
```

Select two to five creatures and right-click one enemy. The guarded RTS
adapter observes submissions during that one original World right press.
The combat adapter waits for every corresponding original Attack to be
accepted, then sends the roster to the planner. A new eligible accepted
batch replaces the previous roster. Selection changes alone leave an issued
Attack in effect. Over-limit, modified or unqualified inputs follow the
original route behavior.

The observer binds each member to its exact submission, accepted order and
generation. A different submission, Move, target lifetime or World
interrupts eligibility. The current planner covers ordinary ground type-17 creatures and supported
stationary enemies. It checks standing, melee reach, distinct footprints and
a complete route.
The original engine owns command acceptance and route installation.

The V3 channel begins empty. It uses the existing group packet extent and
publishes a validated roster together with the request after the worker
acknowledges the preceding request. The V1 single-slot and V2 fixed-group
options continue to use their own launch settings. Choose one option for a
session. The automatic option requires native resident single-player
gameplay and RTS controls. It works with the normal crowd destination
spreading and idle yielding settings. Navigation profiling requires a
separate run. Automatic approaches remain opt-in.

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
identity. Several different battles and live sidestep recovery with automatic
combat still need coverage before general rollout.

[Campaign evidence](combat-normal-crowd-repeat-qualified-20261126.json) ·
[Combined controls](combat-normal-crowd-controls-20261126.json)
