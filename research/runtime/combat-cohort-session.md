# Small groups attacking one enemy

The native single-player launcher can opt two to five creature slots into the
combat approach planner. Select those units in the battle and issue an ordinary
attack on one enemy.

```sh
MNM_CROWD_YIELD=0 MNM_COMBAT_APPROACH_SLOTS=9,11 ./run-native.sh
```

Choose slots for the current battle. This mode applies to ordinary player-owned
ground type-17 creatures and supported stationary hostiles. Use a single
selection option per launch. Both options are off by default. Idle yielding
and navigation profiling require separate runs. [Combined crowd play](combat-crowd-handoff.md)
[Single-slot launch](combat-route-session.md) · [Automatic Attack groups](combat-auto-cohort.md)

At each eligible original route request, the current World and the configured
creatures with accepted orders on the same target form one bounded input. The
planner considers legal standing, melee reach and a complete route. It gives
already engaged creatures their occupied positions and assigns distinct
footprints to the remaining approaches. Only the calling creature can use the
result. A fresh call rechecks the same World, accepted orders, lifetimes,
profiles and target before forwarding the proposed coordinates to the original
engine.

A later planning call excludes the full footprint of an earlier applied
destination while its owner, attack order and stationary target still qualify
for that plan. A supported original route refresh can retain the same
destination after a fresh standing, reach and complete-route check.
If a plan has no certified destination, the original engine receives the
original arguments. [Route refresh scope](combat-approach-stability.md)
It owns subsequent movement, commands, attacks and contact. The exclusion
applies to proposals under this option. Other engine routes can still contend
for the same area.

The channel carries one map plus bounded actor profiles. The planner has up
to 2,048 total node expansions shared across the remaining attackers. A
single reply may wait up to 24 ms. Group mode starts at most one attempt per
World tick and spaces attempts for the same creature at least 16 ticks apart.
Snapshot capture and revalidation add bounded work on the World thread.

## Checked encounter

In the live battle, the allocator kept slot 9 at `(79, 24, 6)` and certified
a separate approach for slot 11 at `(77, 24, 6)`. The original engine returned
ready and installed four waypoints for slot 11. The two 2×2 footprints are
disjoint, and both creatures were attacking the same hostile. A separate
channel test evaluated two moving starts and verified that a later route
avoids an earlier reservation even when the anchors differ.
[Live capture and qualification](combat-cohort-session-qualified03-20261126.json)
[Channel controls](combat-cohort-session-controls02-20261126.json)

The live replay covers one holding creature and one approach. A paired
campaign run measured route churn with all five attackers opted in. It
witnessed one applied approach. Several simultaneous live approaches,
moving targets and repeatability remain open.
[Paired play comparison](combat-cohort-play-comparison.md)
