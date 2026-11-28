# Combat request and reset observations

This optional diagnostic records the behavior-3 route request at `0x51a038`
and common behavior reset at `0x51a3fb` in the No-CD build whose SHA-256 is
`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`.
It is separate from crowd travel and writes no simulation data. It is disabled
unless the admitted combat launcher explicitly requests decisions.

The installer checks all four original five-byte spans: those two CALLs and
their return sites `0x51a03d` and `0x51a400`. It changes and restores protection
once for their shared 4KiB page. Entry stubs forward exactly once to the original
helpers with the original stack and return address. The inline return probes
restore machine state and reproduce `xor ecx,ecx; cmp eax,2` or the original
unconditional tail jump. They preserve GPRs, flags, x87/SSE state and LastError.
Tests execute the actual assembly with all three route outcomes and test the
production installer against refusal and rollback cases. This is bounded ABI
evidence, not exception/unwind, timing or whole-engine equivalence.

Callbacks only read memory into a bounded buffer. File writes happen outside
the helpers, after the original World update. A World admits at most256 records,
the file at most16384 records/1024 Worlds, and nesting at most16. Read failures,
foreign-thread calls, overflow, unmatched calls or failed writes invalidate the
capture. Only living owned ordinary type17 attackers with explicit hostile
targets qualify. Pointer/profile continuity within a synchronous call is not an
authoritative allocation generation or order serial.

`MNMCDR01` has a16-DWORD header,128-DWORD checksummed records and16-DWORD footer.
Records include paired entry/return IDs, the exact request arguments and EAX,
the existing64-word actor projection, target state, raw route budgets/context,
region pending and scratch waypoint count. World-end records bind the events
to adjacent completed combat snapshots. The strict decoder checks these joins
and reports covered and unobserved post-update sequences separately. Completion
of the file does not imply every update was observed; the first combat sample
arms subsequent observations. Disabled probes remain forwarding after trace
completion until the owned process exits.

The analyzer can establish an observed request result0 followed by the guarded
reset and idle state while the same observed target remains alive. Result0,
budgets and a zero route count alone cannot establish the lower search rejection
or temporary contention. No retry policy is justified by that observation alone.
The regression supplies the captured outcome and goal to the existing recovered
continuation, with controlled visibility/proposal/reset services. It checks only
the result dispatch suffix (0 reset,1 begin,2 pending); it does not compare full
geometry, the search implementation or the reset body to the original engine.

## First qualified observation (2026-11-25)

[Analysis](../../research/runtime/combat-reset-analysis02-20261125.json) joins a
five-unit512-update ordinary-input capture to511 completed observed Worlds, with
no missing post-update coverage after arming. Requests returned0 twice,1 twenty-two
times and2 eleven times. Slot5 at post-update79 requests77,23,6 in mode1, gets0,
then enters reset and changes behavior3/action15 to behavior1/action1 with target2
alive and unchanged. Its global/request budgets remain23/127 after the request,
so this particular loss is not explained by both budgets reaching zero. Slot9
at440 repeats the0/reset/idle sequence in phase2/mode0, with budgets2/0. The target
has changed position by this later window; it is not a stationary whole-trace
claim. Both captured goals/outcomes pass the supplied-service dispatch regression.

This establishes the immediate order-loss path. It does not establish why the
lower request produced no route, whether another approach would work, or whether
waiting would resolve it. A bounded intent-preserving retry remains conditional
on evidence of temporary failure. The next diagnostic boundary is the lower
request/search rejection, with the captured geometry and budgets retained. The
existing position allocator and crowd travel implementations remain separate.

The address links refer to the existing `AI.route-continuation`,
`AI.actor-route-request` and `AI.execution-transition` contracts. This diagnostic
adds no original-function mapping or comparison milestone. The historical pinned
binary inventory is unavailable locally; the rejected proposed mapping and gate
failure remain in `combat-reset-inventory-boundary-20261125.json`. Controls and
retained-data analysis were refreshed for this native diagnostic accounting.
The complete host/observer acquisition closure must match the producer; offline
analyzer changes require fresh controls/reanalysis instead of a new game run.
A retained negative input confirms that changed acquisition code is refused.

## Combined-source acceptance

After integration with master0307d8f4e input routing and order-line V3/retreat
observation, fresh native/sanitized and i386 controls and three affected Qt tests
pass. A fresh qualified five-unit512-update trace has412 stationary target
intervals and511 completed decision Worlds. Returns are0:1,1:26,2:4. Slot5 at79
again requests77,23,6 in mode1, returns0, enters reset and becomes idle with target2
alive; remaining budgets are23/127. Its captured dispatch regression passes.
Slot9 does not supply the earlier second witness in this bounded run; differing
counts imply no deterministic timing or scheduling result. See the
[combined analysis](../../research/runtime/combat-reset-combined-analysis01-20261125.json)
and [scoped summary](../../research/runtime/coverage/summary-combat-decisions-20261125.md).

## V4 Attack continuation recovery

The No-CD behavior-3 continuation at `0x519ae0` clears its route phase
after the `0x51a038` request. The failure branch at `0x51a060` then
reaches the behavior reset at `0x51a3fb`. The V4 adapter can retain the
Attack after a phase-1 request returns zero. It restores phase 1 and
uses the original epilogue at `0x51a571` to wait ten World updates.
The next continuation can request a new standing position for the same
hostile target. Releasing the failed standing position also lets other
attackers consider it when they plan.

The recovery uses the accepted group Attack, both creature generations,
the current hostile target and the existing ordinary ground profile
checks. V4 still requires sight for a new standing position. When the
target is out of sight, the engine can retry its last known destination. A newer pending command, replaced order, target loss,
unsupported phase or non-empty route uses the original branch. The
adapter allows at most three deferrals per accepted order. Exhausting
the deferrals uses the original reset. The optional diagnostics still
record the original request result and any reset the engine performs.

On a deferred failure, the adapter records the destination actually passed
to the original search in the same World update. For 32 World updates,
the same attacker can send that destination in a V4 repair row when the
enemy is visible. The worker can keep existing melee contact or certify
a different fighting position while honoring other attackers' reservations.
The original route call still owns installation, including the fallback
when the worker declines or times out.

## V4 waits for reserved fighting space

When the V4 planner completes its free-position checks and finds a
reachable position covered by a peer's existing reservation, it can
reply with a capacity wait. It uses the remaining route and provider
work allowance to certify that position. Unfinished checks, terrain
refusals and uncommitted peer allocations follow the normal route call.

A stationary phase-1 attacker with an empty or fully consumed route can
keep its position and Attack for ten World updates. The adapter rechecks the accepted Attack, visible
target, peer reservations, arguments and captured World before taking the
verified original epilogue at `0x51a571`. Each wait needs a fresh reply,
and the same Attack gets at most six waits. A freed position can produce a
new approach on the next call. A changed order, expired reply or exhausted
wait budget returns control to the original route call.

### One step into waiting space

A stationary V4 attacker that has already waited for a reservation can
take one cardinal step on its current layer during the same Attack.
The worker completes the same fighting-space checks first. It chooses
the waiting step only while a reachable fighting position is reserved.
The attacker starts four to six cells away, measured between the nearest
edges of the footprints. The step must close the distance while leaving
a two-cell gap, and pass standing and the complete one-step route check. Other fighting
reservations and in-flight waiting positions exclude overlapping cells.

The original call receives the waiting destination and owns the route
result. A pending order, changed target lifetime, expired reply or
changed snapshot cancels the handoff. The game reserves the waiting
footprint for peers while its original route is active. Walking into
waiting space uses a separate status from applying a fighting route.
A later request can still route to a free fighting position.

### Retry a fighting destination after a rejected first leg

The original game can install a fighting route and fail its first movement
check before it moves. The normal fallback at `0x51a038` then uses mode 0.
For automatic V4 after a capacity wait, the adapter can offer the reserved
fighting destination to this original retry. The new continuation must pass
current standing, melee reach, occupancy and complete-route checks. The
engine must still hold the unstarted route for the same Attack and unchanged
visible target. The retry can run during the first sixteen World updates
following the fighting-route application, with one group proposal per World.

A forwarded call retires this retry window so successive original searches
keep one destination. Stop, retarget, target displacement, the loss of a
valid certificate or a changed original route all forward normally. The
adapter keeps mode 0. The original routine determines the result and owns
movement and recovery.

### Replan an occupied fighting reservation

A stationary automatic V4 attacker at a phase-1 mode-1 request can seek
another fighting cell after it has followed part of its reserved route.
The live route must still name the reserved destination. The Attack,
visible target pose and attacker identity must still match the reservation.
A living attacker from the same cohort must physically overlap the reserved
footprint. The overlap check uses the two widths, vertical extents and
wraparound on the current map.

V4 sends an occupied-repair row with the occupied cell as the excluded
anchor. The row uses the existing V4 framing. The worker uses its existing route budget and checks standing,
melee reach and peer reservations. The adapter resamples the World and
cohort before it gives the original search a different destination. Each
Attack can receive one replacement through this path. Peers see the new
reservation once the engine's destination agrees with it.

Declined, timed-out or stale replies leave the original request in charge.
Stop or retarget invalidates the Attack binding. The original routine
installs the route and owns movement. This case uses phase 1 and keeps the
separate phase-2 first-leg retry window tied to the initial approach from a
capacity wait.

### Wait for an occupied fighting reservation

After checking for a free approach, the worker can return the existing
capacity-wait result for a blocked occupied repair. The installed anchor
must be blocked by one cohort member with a sampled physical position.
On a private copy of the World, the worker removes only that member's
occupancy in its sampled footprint. If the original anchor then passes
standing, melee reach and complete-route checks within the remaining
budget, the worker returns a wait with zero goal and route length. A
pending search, unresolved occupant, peer pin overlapping the anchor,
or unsuccessful release probe leaves the original request in control.

The adapter checks the original partly traversed route, phase, caller,
Attack, visibility and current snapshot before taking the same ten-World
epilogue as a reservation wait. The same six waits per Attack cover
both cases. On a later eligible request the worker can certify an
approach after the occupant clears. The original engine installs it.

### Wait for the known blocker to finish leaving

A certified occupied wait records the sole overlapping cohort member's
slot, lifetime, Attack and body shape. A pending or accepted Move can
start one departure window per waiting Attack. The adapter keeps
checking the known ground footprint through that Move. It uses the
original ten-World epilogue while the footprint still overlaps, for up
to 64 World updates. Fine-position changes reset the 32-update stall
limit. Order, lifetime, profile, target pose and route checks apply at
each eligible call.

After clearance, a V4 departure continuation names the same installed
goal. It works with the caller alone after the other attackers have
left. The worker checks current standing, melee reach, reservations and
the complete route. The adapter rechecks the blocker and World before
giving the original search its certified destination. When the original
request already names that destination, the certificate completes the
handoff without a stack write. Both paths retain the existing first-leg
retry for an eligible original mode-0 call. A failed check leaves the
original request in control.
