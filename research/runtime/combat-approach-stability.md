# Keep the planned combat destination through route refreshes

A retained campaign trace showed an ordinary Attack installing a four-waypoint
route toward the planned cell `(77, 24, 6)`. The original caller reached the
end of that local segment at `(81, 31, 7)`, then requested the enemy's tile
`(79, 23, 6)`. It kept the same accepted Attack. The original route could
therefore switch away from the planned destination before the creature reached
it. [Paired campaign comparison](combat-cohort-play-comparison.md)

The opt-in group adapter now checks an already applied destination when the
original engine calls `0x51a038` in its supported `(1, 1)` mode. The engine
destination must still match the planned cell. The same accepted attack,
actor and enemy lifetimes, stationary enemy pose, and creature footprint
must still qualify. The local route cursor must be within the captured route
extent, including its end. The worker uses the current World to check
standing, melee reach, a complete route to that exact cell, and overlap
against other reserved destinations.

The original callee at `0x5128a0` still runs once and owns the installed route.
If the checks fail, the original arguments proceed. Once the creature is in
melee reach, the worker leaves its current action to the original engine.
A peer reservation is eligible while the engine's destination still binds it.
The worker uses the existing group work, wait and per-actor cadence bounds.
This policy applies to the explicit group option on stationary targets.

## Verified refreshes

In the saved campaign battle, five selected creatures attacked hostile slot 2.
Slots 9 and 11 were opted into planning. Slot 9 held its position, and the
original engine installed four waypoints toward `(77, 24, 6)` for slot 11.
Four later calls under that same Attack kept the destination. One call
followed an exhausted segment, and three refreshed routes before the local
segment ended. The original engine installed each route, slot 11 reached
the cell, and it landed five observed melee hits in the first 360 ticks.

Within that window, slot 11's one observed movement destination change was
the initial application. The earlier comparison recorded two changes in its
planner arm. The runs differ in starting details and configured slots.
Observed route stability outside those 360 ticks, frame pacing and moving
enemies have separate validation scopes.

The channel controls give two moving attackers distinct complete approaches.
Both keep their own goal in a fresh request from a closer position. The worker
declines a stale order binding, a peer reservation conflict and an occupied
hostile tile. The single-slot path also passes its existing controls.
[Channel controls](combat-approach-stability-controls-checked-20261126.json)

Two further native starts used ordinary commands to reposition slot 9 before
the group Attack. In one, the engine installed and reached slot 9's planned
cell `(80, 24, 6)`. The other recorded zero applications. Each native run
applied approaches to at most one creature. The channel controls above
witnessed two simultaneous approaches.
[Three native captures and original route decisions](combat-approach-stability-qualified-live-20261126.json)
