# Persistent combat approach intent

This native C++17 policy composes the existing combat-position allocator with
an owned controller. It keeps an attack order and its enemy while an approach
is blocked or planning is unfinished. It changes no live campaign hooks and
does not schedule crowd travel. This is a headless policy milestone.

`Controller::update(request, services)` returns one intent per attacker:

- `holding`: the current position passes standing and melee reach;
- `approaching`: a fighting position has a complete route certificate;
- `blocked`: no candidate is admitted after completed provider checks;
- `waitingForSpace`: admitted candidates conflict with assigned fighting space;
- `planning`: an unassigned actor still has unfinished route checks.

Only holding and approaching include a destination. All results retain the
target identity/position and each actor's lifetime/order binding. Blocking does
not turn an attack into idle, pick another enemy or allocate a waiting-area move.
Blocking is relative to the candidate set and provider domain, not a proof that
the enemy is globally unreachable. No timer or automatic retry exists.

## Providers and bounds

The caller supplies coherent standing, attack-reach and route services. Routes
return `reachable`, `blocked` or `pending`, plus charged work. Reachable means a
complete route to the proposed fighting position; partial progress, endpoint
legality and a nonempty partial route do not suffice. Blocked requires a completed
assessment in the declared domain. Budget exhaustion must remain pending.
Unsupported inputs or unavailable services must be refused, never mapped to a
completed blocked certificate.

Each route call receives the remaining allowance for the entire update, including
other attackers. The allowance is0..4096 work units. Providers charge all search
work, including failed attempts, and may charge zero for already computed proofs.
They define their actual expansion/work unit consistently. Returning excessive
work or an unknown verdict throws. Once no allowance remains, further route
checks stay pending without calling the provider. Existing allocator limits also
bound standing/reach/approach wrapper calls (maximum2048). These are logical work
bounds, not wall-clock limits on arbitrary callbacks.

There is no route search for an admitted current melee position. Known complete
routes may be used even if other candidates remain pending. An unassigned actor
with any pending candidate stays planning, including when some other candidates
are known to conflict with fighting-space claims.

## Stability and invalidation

The controller owns its previous request, plan and result privately. Identical
completed requests reuse the result with zero provider calls and zero route work.
This includes blocked and capacity-waiting intents. Returned values cannot alter
cached state. Unfinished planning is not cached as a completed refusal: another
explicit update can continue provider work.

A nonzero environment revision binds all provider inputs and configuration:
terrain, occupancy and reservations, profile/movement/reach parameters, eligibility
and any fine-position data omitted from the value request. Its owner must advance
it whenever those semantic inputs change and never reuse a revision for different
inputs within a session. Providers may retain computation over unchanged inputs;
pending assessments can become complete without a semantic environment change.
Completed certificates must stay valid throughout that revision.

The request also binds session, map, target lifetime/position/footprint, the full
ordered cohort, each actor's lifetime/order/position/footprint, both budgets and
the explicit cross-layer option.
Any changed binding triggers fresh allocation. Valid prior positions are retained
only after fresh provider checks. Changed orders/lifetimes invalidate their old
claims; departures release fighting space. Reordering input may cause fresh work
but preserves the allocator's stable identity priority. The revision is
conservative: unrelated world changes can cause extra checks, never justify
keeping stale proofs.

Provider exceptions, invalid accounting and allocator exhaustion commit no new
state. Providers are coherent read-only callbacks and must not reenter or mutate
the controller or the world. Use one controller on its owning thread. `clear()`
discards state on cancellation/teardown; an empty cohort must clear the controller
instead of submitting an empty allocation request. The caller supplies living,
hostile, stationary and otherwise eligible actors; loss of eligibility cancels
the intent. No save/wire representation is introduced.

## Scope and verification

The allocator admits1..32 stationary ground actors, widths1/2 and heights1..5
on canonical toroidal XY maps. Same-layer starts are the default. Explicit
`crossLayerApproach` admits other starting heights, target-layer new endpoints
and already usable current-height contact. The [frozen-map adapter](../../apps/combat-approach-replay/README.md)
provides real snapshot movement/reach checks for one ordinary actor, including
the retained layer1-to-layer6 case. This remains headless native policy: moving
targets, arbitrary attack heights, ranged/flight profiles and simultaneous travel
remain separate, without original-equivalence or live-fix claims.

`tools/test-combat-approach.py` runs normal and ASan/UBSan builds, CTest and direct
fixtures, verifies actual compiler dependencies, and retains logs/executables in
SQLite. The independent authored cardinal graph checks whole footprints against
two toroidal walls, an opening/closing gate and peer occupancy. Other cases cover
unchanged blocked frames, successful certificates, preservation and invalidation,
capacity contention, shared work bounds, pending planning, zero budgets, malformed
providers, cancellation and atomic failure. These tests do not execute the game.

Live integration still needs authoritative lifetime/order identities, a coherent
environment revision and complete route/reach providers at a verified engine-thread
point. The observation adapter currently provides neither those live identities
nor an intent-preserving order adapter. Native policy and live replacement remain
separate milestones in the master simulation plan.
