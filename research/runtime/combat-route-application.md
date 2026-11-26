# One-unit combat route application pilot

In a private No-CD battle, a guarded test build supplied a new melee tile to
the original combat route request. Slot 11 kept attack order 6 against slot 2.
The engine received `(77, 24, 6)` in place of `(79, 23, 6)` at tick 17411,
returned ready, and installed four waypoints for the first leg. Later
original combat route calls continued as usual. The unit reached the chosen
tile at tick 17588. The same unit damaged slot 2 there eight times under the
original order, starting at tick 17608. One ordinary attack click supplied
the encounter orders. Crowd travel and yielding were disabled.
[Checked pilot](combat-route-application-pilot-result-20261126.json) ·
[Original capture](combat-route-application-session10-20261126.json)

## Call boundary

The experiment reuses the build-guarded behavior-3 route CALL at `0x51a038`
and its original callee at `0x5128a0`. The private build changes only the
three destination arguments once. It matches one accepted player-owned
ground unit and hostile target, both captured poses, the original request
arguments, and the retained map and profile inputs for the certified route.
Every refusal forwards the original arguments. The original callee runs
with the same actor pointer, remaining arguments, return address, and
simulation ownership. The caller handles the result using its existing
ready, pending, and reset branches.
[Recovered call and continuation](../../runtime/combat-observe/decisions-README.md)

The proposal came from a twelve-node complete frozen route. Its captured
lower-search World shares the same actor pose and World tick as the paired
original request. The candidate passes the standing-footprint and melee-reach
checks. The private build matches the swept cells of that route before
forwarding the new destination. The traced original movement can take a
different path and issue later route requests.
[Baseline decision and lower search capture](combat-route-application-session01-20261126.json)

## Verification and scope

Run the retained-data qualification from the repository root.

```sh
python3 tools/qualify-combat-route-application.py \
  research/runtime/combat-route-application-session10-20261126.json
```

The checker resolves and hashes the actual capture artifacts, joins the
guarded request to the original return, and verifies the same accepted
source and target generations, epoch, and order through arrival and melee.
The damage callback is attributed to slots 11 and 2. Both enclosing
combat frames place slot 11 at the chosen tile. The i386 fixture checked
substitution through the actual call wrapper, both unchanged forwards,
stack cleanup, argument retention, and register and floating-point state.
Both frozen-combat CTest cases passed. The report retains the compiled
overlay sources, generated fixture, driver sources, and binary identities.

This is a separate private build using one captured case. Earlier attempts
retain mismatched poses, a corrected frozen-header decoding error, and
private startup failures. Continuous choice and application of new routes,
runtime invalidation, simultaneous melee allocation, and a normal-play
feature option remain open.
