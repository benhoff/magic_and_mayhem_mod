# Use the player’s Attack group for combat approaches

Enable automatic combat approaches in the native campaign.

```sh
MNM_CROWD_YIELD=0 MNM_COMBAT_APPROACH=1 ./run-native.sh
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
gameplay and RTS controls. Idle yielding and navigation profiling require a
separate run. Automatic approaches are available through explicit opt-in.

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
