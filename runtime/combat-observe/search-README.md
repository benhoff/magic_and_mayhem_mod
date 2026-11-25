# Lower combat search diagnostics

Explicit `MNM_COMBAT_SEARCH_ACTIVE=1` plus a slot0..255 and decision tracing
admits the read-only lower diagnostic in the pinned40209ca7 image. It records
one supported owned type17 attacker's outer request, search entry/return,
coarse result, endpoint legality/adjustment, region IDs/route result and original
search termination checkpoint. The existing reset diagnostic supplies the
separate failure-to-idle witness. Crowd travel and simulation data are untouched.

The nine sites are byte-guarded in search_sites.h. Entry54b800 and its sole
shared epilogue54be3f preserve the original caller return PC and RET24. The
checkpoint54bb95 observes the original initialization byte, remaining budget
and open-queue count after the original loop's branches. Completed flag plus
empty queue means queue-empty; completed plus nonempty queue means target-bound;
uncompleted flag and nonpositive budget means budget exit. These are observations
of the loop, not an explanation of a movement rejection.

Other checkpoints preserve the exact displaced instructions, flags, branch
destinations and stack effects. Each of three original pages is protected once,
all guards pass before installation, and flush failure rolls bytes back. Stubs
remain forwarding until the owned process exits; exception/unwind and arbitrary
concurrent patching are outside the proof. The expanded i386 fixture tests all
nine stubs,14 callbacks, both branch directions and RET16/RET24. It deliberately
clobbers GPR/flags, x87, all tested SSE state and MXCSR in callbacks.

That expanded fixture exposed a nonempty-stack x87 preservation failure in the
previous FX-only wrapper on this execution host. The corrected decision and
search wrappers save/reset x87 with FNSAVE, save SSE/MXCSR with FXSAVE, then
restore SSE/MXCSR and finally the original x87 environment with FRSTOR. The
failure, original fixture/source/executable and state bytes remain retained;
previous captures keep their historical source and limitations. Fresh controls
and acquisition are required for the changed runtime.

MNMCSR01 uses a16-DWORD header,320-DWORD checksummed records, and16-DWORD footer.
Records retain a617-byte original search context, exact actor projection and
arguments, budgets and checkpoint registers. Other common searches within a guarded World advance a
serial, preventing continuation replay across an omitted call. Calls outside
those guarded invocations are not counted. World ends bind
to complete post-update combat frames. Before the first main frame, guarded
World records explicitly retain prior=0; this captures search initialization
that post-trigger tracing could miss. No allocation generation/order is inferred.

MNMCSW01 retains at most16 full MNMWLD01 inputs,64MiB total and32MiB queued per
World. They include canonical rows/layers, cells and terrain, the actor0xd07
projection, scalar profile, actual generator record, mutable scalar globals,
actual search destination/mode and the offered budget. Each input binds to its
entry event by call/World/actor/tick/checksum. Collectors only read memory;
all file writes happen after the original World returns. Overflow/read/IO/thread
or balance failures invalidate the trace.

The unchanged route-world native replay consumes each observed fresh/resumed
call and its own captured map. Missing initialization, intervening unobserved
searches, exceptions or mismatches grant no exact replay credit. Reports compare
all131 route DWORDs, remaining budget, flag, best node/heuristic/priority and stop.
A frozen geometry result cannot prove a peer will depart or that a retry works.
This is native diagnostic accounting under existing AI.actor-route-request and
MV.search contracts, with no new original-function mapping or broad comparison.

## First qualified result (2026-11-25)

The fresh five-unit512-update trace has425 stationary-target intervals and no
rejected/duplicate frames. It includes slot5's search initialization before the
first main sample. All four captured search calls16,17,25,26 match unchanged
native replay: all131 route DWORDs, remaining budget, flag, best node/heuristic/
priority and stop classification. ASan/UBSan replay produces identical outputs.

The first search from64,34,4 consumes53 then42 expansions, exhausts the queue and
returns a seven-waypoint partial route ending68,29,1. On arrival, the second
search from68,29,1 consumes53 then30 expansions, exhausts the queue and returns
zero waypoints. Its final global/request budgets remain23/127. The exact lower
failure joins the existing reset/idle witness at post-update79 while enemy2
is alive. Goal77,23,6 passed endpoint legality; region IDs483 and532 were found,
but the regional route and coarse/direct attempt returned0. Those outcomes
alone do not establish which movement predicate cuts the route.

Controlled offline fresh searches of the last exact map still stop with zero
waypoints at budgets210 and4096. Clearing selected friendly occupancy, and then
all other occupancy, leaves the same result. Twelve same-level perimeter goals
also fail. Hypothetical width1 profiles progress only to69,29,1; lowering height
alone makes no progress. These modified inputs are counterfactual probes, not
original verdicts or proof of global unreachability for every possible attack
position. They point to a terrain/profile/accessibility constraint rather than
ordinary peer occupancy or an exhausted planning budget in this captured case.
A stable blocked/unreachable-approach state and reachability-aware attack-position
selection are better next candidates than an unconditional short retry.

## Combined candidate check

Against master40401c235, the fresh five-unit512-update capture has413
stationary-target intervals. All four captured searches9,10,17,18 match the
full native replay again. Slot5 again resets to idle at update79 after an empty
queue and zero returned waypoints, with23 global budget remaining. Retained
ASan/UBSan replay agrees with normal output. This checks the combined diagnostic
build, without promoting a gameplay fix or broad original equivalence.

The capture now checks every staged RTS manifest source against its initial
source hashes and verifies the actual RTS DLL hash. The complete four-unit
compiler dependency closure is declared. Two earlier combined startup attempts
lost the private X display socket before game admission and provide no engine
validation; their reports and screenshots remain retained. The capture harness
now establishes the public Xwayland display before allocating private Xvfb.
