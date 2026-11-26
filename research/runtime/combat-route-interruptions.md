# Interruption checks for a certified combat route

The route application guard ties a complete proposal to the observed attack
order, both creature generations, World epoch and map, both grid and fine
poses, and a revision of the complete route-provider inputs. The producer
supplies that revision after checking terrain, occupancy, standing, and reach.
It advances the revision when those inputs change. An unsupported or
unavailable observation clears the proposal.

A newer pending command closes the old ticket before the engine commits the
command. An accepted reattack, target or actor reuse, loss of eligibility,
and a World identity change also close the old ticket. Returning to an earlier
pose or to identical map bytes after a witnessed gap creates a new ticket.
A worker can deliver a late or duplicate proposal for an old ticket without
changing the route request.

At the synchronous original CALL, the guard checks the fresh observation
and all five original arguments. A valid proposal can replace the three
destination coordinates once. A refusal passes all five arguments to the
original callee exactly as supplied. The original engine owns any routes it
has already accepted. A later valid proposal must have a fresh complete
certificate. This lets a planner choose whether to hold the same fighting
tile, certify a detour, or hand the next request back to the original engine.
[Prior one-unit application](combat-route-application.md)

## Checks

The retained-input controls replay slot 5's original accepted attack,
pending Stop, accepted move and reattack. They arm a test proposal to check
the invalidation, using the actual observed order identities as input.
The occupancy replay constructs the three exact frozen Worlds from the
prior captured map and authored crossing-cell change. It advances the
revision on both insertion and removal. The stale certificate stays
retired through both transitions under the same attack identity.
[Original Stop capture](combat-live-combined-analysis-20261126.json) ·
[Occupancy fixture](combat-reachable-crossing-fixture-20261126.json)

Native and ASan/UBSan runs cover actor and target cleanup and reuse, reload,
in-cell target motion, source displacement, map replacement, invalid
samples, pending and mismatched commands, stale occupancy, and same-ticket
replay. The actual i386 CALL wrapper passes unchanged arguments after a
pending command or changed occupancy and applies a fresh offer in the
middle control. The fixture checks return values, stack cleanup, and
register and floating-point restoration.
[Executed controls](combat-route-interruption-controls02-20261126.json)

The runtime policy is exercised with the private CALL fixture and retained
traces. Automatic certificate publication and integration into ordinary
battles are separate work. The held-route guard does not withdraw movement
the original engine has already accepted.

## Original and guarded behavior

| Run | Observed commands | Combat route request |
| --- | --- | --- |
| Original engine, tracked slot 5 | Attack 4, Stop move 9, reattack 18 | The original engine accepted the move-to-current-cell and the later attack. |
| Private guard rehearsal, tracked slot 11 | Attack 6, Stop move 11, reattack 19 | Stop cleared ticket 1. A delayed proposal for `(77, 24, 6)` under attack 6 was refused. The real combat CALL received its original five arguments `(79, 23, 6, 1, 1)` and returned ready. |

The comparison isolates command precedence while a prior route proposal is
held. It uses different tracked attackers, so there is no timing or visible
flitting comparison. Live target death, mid-attack reload, and a moving
peer crossing an applied route need their own original-game comparisons.
[Comparison and retained build inputs](combat-route-interruption-comparison-20261126.json) ·
[Private original-game result](combat-route-interruption-live-result01-20261126.json)
