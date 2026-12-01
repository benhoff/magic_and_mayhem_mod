# Native quadratic scoring in the primary AI planner

On the pinned No-CD build, `MNM_RTS_CONTROLS=1 MNM_PRIMARY_AI_NATIVE=1 ./run-native.sh` requests
native ARM64 scoring for budgeted primary-owner planning in the resident player.
`MNM_PRIMARY_AI_NATIVE=shadow` computes host results and compares them with the
original arithmetic throughout the session. Both modes use the ordinary game
input, renderer and pacing policies.

The PE32 adapter verifies the original primary planner's entry at `0x46b5be`,
its return at `0x46b5d3`, and the transition to task execution at `0x41639d`.
It confines the handoff to the original notional-budget planning call. Inside
`0x4766b0`, the original evaluator prepares activations and selects a model
layer. The hook at `0x4769f9` verifies the row table and copies the activation
vector and full coefficient matrix to a versioned shared file. One request
covers the entire layer. The worker returns the final score bits and a
precision indicator. PE32 retains feature generation, normalization, persistent
planner state, RNG, task decisions, task installation and execution.

The worker executes the same ordered binary64 operations and stores a binary32
score after each term. The first 32 supported layers in apply mode compare the
final score bits and all six sticky x87 flags against the original loop. The
hook calibrates the precision flag in the guest's masked 53-bit arithmetic
mode. It commits the score and reproduces the original row-loop register
endpoints before continuing through `0x476a15`. The [versioned wire](../../protocols/include/mnm/ai_energy_v1.h)
carries a single request/reply ordinal, a bounded dimension and numeric values.

A worker startup failure, unsupported operands, a guarded-byte mismatch or an
incompatible guest arithmetic mode uses the existing scorer. An arithmetic mismatch latches the session
to the existing scorer. A 500 µs response timeout uses the existing scorer
for the rest of that planning slice. Later slices can submit fresh work once
the worker releases the buffer for the discarded request. Host scoring stays opt-in while its
transport cost is compared with the current [in-process SSE2 path](navigation-call-bodies.md#campaign-inference-acceleration-on-arm64-fex).

## Apple M1 replay

The guarded four-owner Celtic Forest Two replay completed 1,133
verified Worlds, 9 accepted player summons and
125 cross-owner melee returns in its measured window.
It matched 32 complete original x87 layers, applied
1,257 native layer scores and recorded 0 disagreements.
There were 66 response timeouts. A controlled pause of the owned
worker left request 101 outstanding with 64
applications. After the worker resumed, request 104 had
advanced and the application count reached 67. The original
game files verified before and after the replay.

The focused checks cover 20 exact native layers across five dimensions, operand
and shape refusals, 2,048 i386 row comparisons under FEX, and the existing
launch and early-update controls. The replay used a bounded diagnostic close.
[Timing and recovery observation](native-primary-ai-20261201.json) ·
[Replay inputs and exact binaries](native-primary-ai-20261201-inputs.bin).

An earlier live acquisition matched all 32 startup layers and applied 607
native scores before its first response timeout latched the local scorer. The
recovery change allows later original planning slices to request a fresh score.
[Earlier cutover evidence](native-primary-ai-before-recovery-20261201.json).

## Matched SSE2 and ARM64 replay

Four independent Apple M1 OpenGL launches used the same saved Celtic Forest
campaign battle, three save artifacts, dialogue-free script and ordinary
input actions. The order was SSE2, ARM64, ARM64, SSE2. The two pairs each
matched 801 original World ticks and accepted sequence values from 300
through 1100. The two modes used the same staged executable, PE32 bridge,
cadence observer, host renderer and polling pacer. They matched the observed
actor roster and damage records and per-tick engine call counts.

| Launch order | Update p95 ms | Update p99 ms | Before animation median ms | Before animation p95 ms | Before animation p99 ms | Updates over 51 ms | ARM64 scores / timeouts |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| A · SSE2 | 50.26 | 50.73 | 0.50 | 1.13 | 3.70 | 8/801 | — |
| A · ARM64 | 50.01 | 50.25 | 0.60 | 1.45 | 8.01 | 2/801 | 3610 / 0 |
| B · ARM64 | 50.29 | 50.88 | 0.87 | 2.62 | 13.49 | 5/801 | 3274 / 83 |
| B · SSE2 | 50.01 | 50.26 | 0.42 | 0.77 | 1.42 | 2/801 | — |

ARM64 changed the pre-animation median by +0.11 ms in pair A and
+0.45 ms in pair B. For ticks 502–1100 after the scripted deployment,
it changed the pre-animation p95 by +0.17 ms and +2.01 ms.
Full-update p99 moved by -0.48 ms and +0.63 ms. The medians of
full updates stayed near 50 ms under the polling pacer. The matched runs leave an update-latency improvement unproven.
The option remains opt-in. The capture measures elapsed time with observers
and covers one saved campaign battle. Thread CPU and the initial four-owner
Quick Battle hitch remain separate measurements.

[Matched run report](native-primary-ai-matched-20261201.json) ·
[Exact trace and replay inputs](native-primary-ai-matched-20261201-inputs.bin).

## Portable scorer and worker polling

The scorer and polling policy use C++17 and build with Clang and GCC. The
Linux worker keeps ownership of the mapped channel. The scorer converts the
activation vector once per layer, keeps the original addition order and rounds
to binary32 after each term. Compile the scorer with floating-point contraction
and fast math disabled, using binary64 intermediate precision. The checks
include 14,000 comparisons per compiler against the earlier scorer, plus wire
requests that exercise exact scoring, inexact scoring and refusals.

After replying, the worker polls for up to 120 µs for the next layer in a
planning slice. It returns to its 20 µs sleep interval after that window.
The guest still owns the response deadline and stale-reply recovery.

In a local shared-memory control with the client and worker on separate
cores, four requests per burst and a 20 µs gap within each burst, median
follow-up latency went from 64.8 to 17.4 µs. Follow-up p95 went from 76.1 to 97.5 µs.
The first request median went from 48.7 to 57.3 µs.
Worker CPU per request went from 29.4 to 90.7 µs, including
the 2 ms idle period between bursts. Isolated kernel medians were 17.59 µs
for the retained scorer and 17.43 µs for the revised scorer. The two
73-input layers came from the earlier matched run archive.

Four saved Celtic Forest runs used the same Apple M1 renderer, inputs,
accepted update identities and 801 World ticks per arm. The retained
worker ran first in A, and the revised worker ran first in B.

| Revised worker minus retained worker | Pair A | Pair B |
| --- | ---: | ---: |
| Before animation median | -0.05 ms | -1.66 ms |
| Before animation p95 | -0.03 ms | -6.96 ms |
| Full update p99 | +0.75 ms | -47.26 ms |

Every run applied native scores with zero recorded disagreements. The
retained worker recorded 10 and 162 timeouts. The revised worker recorded
15 and 7. The size of the pre-animation difference varied, and full-update
p99 moved in opposite directions. Pacing kept the full-update median near
50 ms. At the time of this comparison the worker was opt-in, with SSE2 as the default. Whole-game CPU and the earlier Quick Battle hitch remain open.

[Scorer controls and paired replay](native-primary-ai-opt-20261201.json) ·
[Exact traces and inputs](native-primary-ai-opt-20261201-inputs.bin).

## Revised ARM64 worker versus SSE2

Four fresh Apple M1 OpenGL launches used the same saved Celtic Forest battle,
original executable, controller actions, renderer build, cadence probes and
polling pacer. The order was SSE2, revised ARM64, revised ARM64, SSE2. Each
run covered the same 801 accepted updates, World ticks 300–1100. The two pairs
matched the observed actor roster, damage records and per-tick engine call
counts. The ARM64 binary digest matched the retained C++17 worker with bounded
request polling.

| Run | Before animation median ms | Before animation p95 ms | Before animation p99 ms | Full update p95 ms | Full update p99 ms | Updates over 51 ms | ARM64 timeouts / requests |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| A · SSE2 | 0.44 | 0.97 | 1.80 | 50.01 | 50.01 | 2/801 | — |
| A · revised ARM64 | 0.59 | 1.34 | 8.02 | 50.01 | 50.01 | 2/801 | 6/3618 |
| B · revised ARM64 | 0.57 | 1.38 | 7.99 | 50.01 | 51.04 | 9/801 | 0/3645 |
| B · SSE2 | 0.75 | 3.56 | 6.13 | 50.49 | 54.46 | 28/801 | — |

Revised ARM64 minus SSE2 pre-animation median was +0.14 ms in
pair A and -0.18 ms in pair B. Pre-animation p95 changed by
+0.36 ms and -2.18 ms. For ticks 502–1100 after
deployment, the p95 differences were +0.43 ms and −1.68 ms.
SSE2 had the lower pre-animation p99 in both pairs by 6.22 ms and 1.86 ms.
Full-update p99 was within 0.01 ms in A and 3.42 ms lower with ARM64 in B.
Worker counts cover the complete launches. SSE2 was the default for this comparison.
The guarded-sleep pacing mode, whole-game CPU and the original Quick Battle
hitch remain open.

[Direct comparison](native-primary-ai-rematch-20261201.json) ·
[Exact traces and replay inputs](native-primary-ai-rematch-20261201-inputs.bin).

## Portable whole-evaluator scoring

Run `MNM_RTS_CONTROLS=1 MNM_PRIMARY_AI_NATIVE=1 MNM_PRIMARY_AI_EVALUATOR=1 ./run-native.sh`
to select the evaluator explicitly. Set the evaluator option to `shadow` with
`MNM_PRIMARY_AI_NATIVE=1` to compare without applying evaluator responses.
The evaluator and layer handoff tracing are separate modes. See the
[public ARM64 default](#public-arm64-default) for automatic selection.

After the original model lookup in `0x4766b0`, the adapter validates the
selected coefficient matrices, node records, activation inputs and output
range. A bounded, versioned [channel extension](../../protocols/include/mnm/ai_evaluator_v1.h)
holds four model slots. Exact comparison of current model words against
the slot permits reuse across requests without recopying an unchanged
model. The original descriptor address is a PE32-local cache hint. The
worker receives bounded integer features and numeric model data. It
computes all activations and quadratic layers in one request with
[portable C++17](../../reconstruction/creature-ai/primary_evaluator.cpp)
and supplies binary32 scores, the minimum and a candidate normalized
output.

The adapter compares the first 32 usable raw answers against PE32
scores and x87 sticky flags before applying the native results. The
in-process SSE2 path retains its independent original-row calibration.
The evaluator checks
normalization against the original on each new raw score vector. It
commits native normalization only when a bounded witness cache records
the same exact raw and normalized words, bounds and incoming sticky
flags. The epilogue still runs the original scratch cleanup. A witness
may authorize the observed precision flag transition. PE32 retains
feature production outside the evaluator, both brain contexts, RNG,
task decisions and all task commits. Refusals and expired requests use
the existing local scorer. A score disagreement latches local scoring
for the rest of the session.

## Handoff timing on guarded sleep

With `MNM_PRIMARY_AI_NATIVE=1 MNM_PRIMARY_AI_TRACE=1`, the
[bounded trace extension](../../protocols/include/mnm/ai_energy_trace_v1.h)
captures PE32 request preparation and wait, the first observed worker pickup,
and worker computation. The guest and worker measure intervals with their
own clocks. Six distinct exact coefficient matrices covered 2,357 requests
in Celtic Forest World ticks 300–1100. Median preparation was 49.4 µs,
median reply wait was 27.4 µs and median host arithmetic was 24.5 µs.
The 131.37 ms pre-animation tick spent only 0.78 ms in measured request
preparation and waits. The remainder of that interval is outside this
handoff measurement. [Trace results](native-primary-ai-handoff-20261201.json) ·
[Exact trace and launch inputs](native-primary-ai-handoff-20261201-inputs.bin).

## Guarded-sleep comparison

The qualified Apple M1 Forest pair covered 801 World updates from ticks
300 through 1100. It matched accepted updates, the observed actor roster,
damage records, input actions and per-tick engine call counts. The SSE2
and evaluator arms recorded no late wakes. The evaluator arm's controller
finished the window before a diagnostic close error. The recovered close
flushed the complete cadence and gameplay traces, and the post-run
original-file manifest verified.

| Observed per-update metric | SSE2 | ARM64 evaluator |
| --- | ---: | ---: |
| Pre-animation p99 | 5.78 ms | 2.72 ms |
| Full-update p99 | 52.74 ms | 50.14 ms |
| PE32 engine-thread CPU | 21.12 ms | 14.83 ms |
| PE32 engine thread + worker CPU upper bound | 21.12 ms | 21.42 ms |

The CPU bound includes the 5.28 seconds of worker CPU through the end of the
controller run, including time outside the measured ticks. It leaves a CPU
win unproven. The other SSE2 launch latched polling before the scored window
after three late wakes. The first evaluator launch applied 1,177 raw results
and 1,144 exact normalized results. It recorded two model uploads, 1,213
model reuses, six reply timeouts and zero scoring or normalization
disagreements. [Scoring and timing results](native-primary-ai-evaluator-20261201.json) ·
[Exact replay inputs](native-primary-ai-evaluator-20261201-inputs.bin).

The four-owner Quick Battle used the same map, rules and initial four
wizards. Both arms accepted 12 player summons. The sessions ended with
75 and 59 observed cross-owner melee hits and different rosters. Creature
maintenance call counts differed on 533 of 601 sampled ticks. The timing
comparison measures two different resulting workloads. In that battle
the ARM64 evaluator applied 326 raw results and 28 exact normalized
results. It recorded 80 model uploads, 279 reuses, one reply timeout and
zero scoring or normalization disagreements. SSE2 was the default for this comparison.

## Tick-aligned engine and worker CPU

The fresh Apple M1 Forest pair matched 801 accepted World updates from
ticks 300 through 1100. Both arms used guarded sleep without latching
polling. The controller inputs, observed roster and damage records, and
counts of engine calls matched across the measured updates.

A private cadence observer wrote a marker immediately before and after
each engine CPU sample at the two window boundaries. Linux worker process
CPU readings on either side of those markers bound the worker's CPU over
the same engine window. The marker brackets took 2.07 and
2.06 ms of host elapsed time. The native worker binary was
identical to the one in the earlier evaluator replay.

| Per-update metric | SSE2 | ARM64 evaluator |
| --- | ---: | ---: |
| Engine and worker CPU | 14.22 ms | 16.984–16.985 ms |
| Pre-animation p99 | 2.11 ms | 1.79 ms |
| Full-update p99 | 50.07 ms | 50.07 ms |
| Updates over 51 ms | 2/801 | 2/801 |

The ARM64 worker consumed 2.244–2.245 seconds of CPU
inside the measured window. The engine and worker CPU sum was
higher for this pair. SSE2 was the default for this comparison.
[CPU comparison](native-primary-ai-cpu-window-20261201.json) ·
[Exact replay inputs](native-primary-ai-cpu-window-20261201-inputs.bin).

## Worker CPU attribution and paired arithmetic

A fresh Apple M1 Forest replay with the existing scalar evaluator and an
isolated CPU probe covered the same 801 accepted updates. The worker used
2.258 s of CPU. The evaluator body used 46.4 ms across 667–668 calls, or
2.05–2.06% of worker CPU. The remaining 2.212 s includes request polling,
sleep and wake overhead, dispatch, and the measurement probes. Eliminating
the whole evaluator body would save at most 0.058 ms of worker CPU per
update in this window.

The offline control compared two independent score accumulators built as
plain C++17 and as explicit two-lane SIMD using the experimental standard
library interface. Clang and GCC used strict floating-point build flags.
Each compiler and variant matched the reference in 1,347 comparisons of
acceptance, energy words, minimum, aggregate inexact status, and normalized
words. This covers retained Forest and Quick Battle model slots, perturbed
features and synthetic inputs and refusals.

| Toolchain and paired implementation | Forest evaluator CPU | Quick Battle evaluator CPU |
| --- | ---: | ---: |
| Clang plain C++17 | 50.10 → 33.62 µs | 48.76 → 32.71 µs |
| Clang NEON | 50.09 → 47.67 µs | 48.76 → 46.39 µs |
| GCC plain C++17 | 49.10 → 33.17 µs | 47.80 → 32.28 µs |
| GCC NEON | 49.09 → 32.99 µs | 47.79 → 32.10 µs |

The table uses medians of nine blocks per arm with alternating order and
1,800 evaluations per block. Assembler output confirms packed binary64
arithmetic in both NEON variants and scalar arithmetic in the plain C++17
variants. The paired implementations remain replay experiments.
[Profile and controls](native-primary-ai-worker-profile-20261201.json) ·
[Exact traces and prototype source](native-primary-ai-worker-profile-20261201-inputs.bin).

## Blocking request notification

For an explicitly selected whole evaluator, set `MNM_PRIMARY_AI_WAKE=1`
to enable request notification.
The PE32 adapter publishes the request ordinal, then overwrites the
four-byte hint in the owned [sidecar](../../protocols/include/mnm/ai_request_wake_v1.h).
The native worker blocks on a file-change notification and reads requests
from the score channel. The ordinals still govern buffer ownership.
The scored CPU path includes the engine thread that sends the hint and the
worker that consumes it. The PE32 reply deadline is 500 µs. A watchdog
checks for missing signals every 20 ms and resumes polling when a
published request lacks a notification. Headless controls exercised an
unrelated hint, a missed hint, and a subsequent valid polling reply.

The Apple M1 replay used the same saved Forest inputs, original game,
adapter, renderer, guarded sleep, actor roster, damage and per-tick calls.
The three arms matched accepted World ticks 300–1100. Both ARM64 arms
ran the same worker executable.

| Arm | Worker CPU in window | Combined CPU per update | Pre-animation p99 | Full-update p99 | Updates over 51 ms | Session timeouts |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| PE32 SSE2 | 0.0 ms | 14.29 ms | 2.26 ms | 50.07 ms | 2/801 | — |
| ARM64 polling | 2259.2 ms | 17.49 ms | 2.01 ms | 50.08 ms | 2/801 | 0 |
| ARM64 notification | 56.2 ms | 14.19 ms | 1.76 ms | 50.07 ms | 2/801 | 0 |

The notification arm recorded 1,355 file-change notifications
for 1,355 requests, with zero missed hints. The worker CPU numbers here
use the tick window. Request counters cover the full sessions. Repeated
and heavier matched replays remain open.
[Measurements and recovery scope](native-primary-ai-request-wake-20261201.json) ·
[Exact replay inputs](native-primary-ai-request-wake-20261201-inputs.bin).

## Public ARM64 default

The public launcher automatically selects the portable C++17 whole evaluator
with blocking request notification on little-endian Linux ARM64 with independent
World delivery. The route requires the pinned No-CD build, the menu-action
bridge, native rendering, resident World, selection or full RTS controls, and an
available local SSE2 fallback. Sessions with navigation profiling use their
existing path. Linux and Wine APIs are confined to the transport, outside the
portable score arithmetic.

Set `MNM_PRIMARY_AI_NATIVE=0` to force the in-process SSE2 scorer. Set
`MNM_PRIMARY_AI_WAKE=0` to use polling with the automatically selected
evaluator. Explicit scoring selections retain their existing meanings.
SSE2 stays active when the worker cannot start. PE32 keeps the score
acceptance guards and the original deadline.

The public-launch replay started the worker with all primary AI options unset.
It observed all 1,350 request notifications, applied 1,317 evaluator responses
and 1,284 normalization responses, and recorded zero scoring or normalization
disagreements. The original fallback handled one timed-out request. Explicit
zero ran the SSE2 control without a worker. Both runs quit normally.

| Apple M1 Celtic Forest, 801 updates | Combined CPU per update | Pre-animation p99 | Full-update p99 | Updates over 51 ms |
| --- | ---: | ---: | ---: | ---: |
| Forced SSE2 | 14.94 ms | 5.03 ms | 52.61 ms | 14 |
| ARM64 default | 14.06 ms | 1.85 ms | 50.07 ms | 2 |

The two runs matched actor roster, actions, damage and per-tick engine calls
with guarded sleep. CPU covers the PE32 engine thread and score worker. This
single saved-game pair leaves repeated and heavier workload comparisons open.
[Public launch replay](native-primary-ai-arm64-default-20261201.json) ·
[Exact inputs and measurements](native-primary-ai-arm64-default-20261201-inputs.bin).
