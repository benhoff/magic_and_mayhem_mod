# Single-unit combat approach in native play

The native launcher can opt one creature slot into the combat approach planner
for a single-player campaign battle. The slot selects which player-owned unit
may receive an approach proposal. Issue an ordinary attack order in the game.

```sh
MNM_CROWD_YIELD=0 MNM_COMBAT_APPROACH_SLOT=11 ./run-native.sh
```

Choose the slot for the current battle. This initial scope covers living
ordinary ground type-17 creatures and supported stationary hostiles. Staging
requires the native resident World and the RTS controls identity bridge.
The option is off when the environment variable is absent. Idle yielding and
navigation profiling require separate runs. [Combined crowd play](combat-crowd-handoff.md)

The verified combat CALL at `0x51a038` takes a current canonical World snapshot,
source and enemy poses, and the accepted player attack identity. A session
worker uses the existing frozen-map provider to find a legal standing cell
with melee reach and a complete route. Each attempt can expand up to 1,024
nodes and uses one fixed 4 MiB shared payload. The World thread gives the worker
up to 24 ms to reply and starts attempts at least 16 World ticks apart.
Snapshot capture and revalidation are additional bounded work on that thread.

The adapter checks that the same request, attack, source, enemy and exact World
bytes still apply before it forwards the three proposed destination coordinates
to `0x5128a0`. It applies up to one proposal per accepted attack order. A pending
replacement command, unsupported profile or target, missing or late reply,
changed inputs, and requests already at melee contact preserve the original
arguments. The original callee owns the route and its continuations. The
engine continues to own attacks, holding, subsequent route refreshes and
override of an installed path.

The regular launcher owns the native worker and its fresh session channel.
The worker accepts one outstanding request. If the game times out, the worker
must acknowledge the abandoned payload before the game can reuse it. A reply
published after that request returns cannot be applied by another call.

## Checked battle

A normal right-click ordered a group to attack slot 2. The opt-in applied only
to slot 11. On attack order 8 the planner certified a 12-node approach to
`(77, 24, 6)` from the current World. The original route call received the new
coordinates in place of `(79, 23, 6)`, returned ready, and installed four
waypoints. Slot 11 reached the proposed cell and landed eight attributed melee
hits there on the same order. The run used the ordinary native launch path
with scoped combat diagnostics enabled. [Checked capture](combat-route-session-accepted08b-20261126.json)

The channel controls reproduce the retained route, reject malformed and
self-targeted requests, verify a holding reply at contact, and check worker
shutdown. [Channel controls](combat-route-session-controls-master-20261126.json)

This covers one opt-in first approach. Performance and flitting comparisons,
multi-attacker assignment, moving targets, and compatibility with crowd
travel remain open. The original engine can refresh the installed route.
