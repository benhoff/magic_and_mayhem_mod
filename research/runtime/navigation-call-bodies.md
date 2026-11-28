# Queue and pacer call-body diagnostics

This extends [the same-session baseline probe](navigation-baseline.md) to separate
World queue execution from subsequent caller work, and primary pacer execution
from the remaining path to the next accepted update. It preserves the previous
control limits and uses the same saved-input route. It changes observation and
hook protection restoration, without changing engine pacing or actor policy.

## Boundaries and preservation

Stage captures now emit version 3. The bounded 96-byte row layout, 32768-row cap,
footer checks, F11 markers and F12 sampling switch remain the same. Versions 1/2
stay readable. Kind 10 marks either World queue continuation; kind 11 marks the
primary pacer continuation:

| Site | Guarded original instruction | Resume |
| --- | --- | --- |
| 0x4fd4b0 | mov ecx,0x6a49e0 | 0x4fd4b5 |
| 0x4fd559 | mov eax,[0x6c482c] | 0x4fd55e |
| 0x557408 | mov ecx,[0x6f34e0] | 0x55740e |

The original CALL still pushes its original return address, and the existing
before-call thunk tail-forwards to the same callee. At the original continuation,
a guarded jump records the return observation, replays the displaced MOV once,
and resumes the caller. Both active and inactive paths preserve flags and all
other registers; the active path additionally preserves x87/SSE/MXCSR and
LastError around observation. The callee's stack and observed return PC are
unchanged. Observations bracket all nested original/native adapter work, not
exclusive function self time. The queue interval includes rendering adapters.

The pacer continuation also has an original branch that skips its CALL. Such
unmatched return observations receive no complete-partition credit. Complete
advancing intervals require the exact sequence 6,7,10,8,11, with the same accepted
sequence as the opening boundary and the incremented World counter found at the
next boundary. The accepted store precedes the counter store; these are distinct
identities. Missing, duplicated, reordered or counter-mismatched events refuse
credit. Twenty initial complete intervals remain warmup.

Six disjoint spans cover the complete accepted-update interval:

1. Accepted update to first global ANI.
2. ANI to World queue call.
3. World queue call to its caller continuation.
4. Queue continuation to primary pacer call.
5. Pacer call to its caller continuation.
6. Pacer continuation to the next accepted update.

CPU uses engine-thread GetThreadTimes averages over many intervals. Its
quantization does not establish individual-call CPU p99; wall distributions
include scheduling and observer work. Call-body qualification requires the
existing control/observer limits, at least 100 complete samples per active
window, and zero excluded intervals. Capture success, baseline readiness,
attribution qualification and scale validation remain separate results.

## Protection restoration

Pre-call and return sites can share executable pages, as can the existing
sequence/tick sites. Acquiring write access at one site changes what a later
acquisition on the same page reports as its previous protection. Restoring those
nested acquisitions in forward order can leave that page writable. Installation
now unwinds in reverse on acquisition failure and after publication. It still
preflights all write permissions before changing any hook bytes.

The synthetic page model starts RX, exercises the successful installation, and
denies each of twelve active acquisitions. It checks that every page returns to
RX and every guarded instruction remains original on refusal. Separate tests
compare the actual displaced MOVs and original continuation against both hook
paths, including all registers/flags, 512-byte independent CPU snapshots,
LastError and the original return PC. This is bounded synthetic preservation,
not original-gameplay equivalence.

## Reproduce

Use the command in [the baseline method](navigation-baseline.md). Current
`--profile-stages` admission requires version 3, matching stage/control activation,
and at least 100 complete call-body samples in each active window. The controller
and eight alternating route legs are unchanged. Reuse verified retained seed and
host bytes when comparing diagnostic runs; the host's source-build equivalence
is separately unclaimed. Keep each capture's actual DLL/source/host identity.

A before/after CPU or cadence difference between separate processes is not a
causal speedup. Broad queue/pacer spans still contain nested work and observer
cost. Higher actor counts, multiple groups, opposing traffic, navigation-arm
budgets and blocked-off/recovery-on witnesses remain pending.

## First result (2026-11-25)

[The fresh v3 capture](navigation-call-bodies-live01-20261125.json) completes all
four reloads with twelve sampled living actors, unchanged sources/originals,
matching mode admission and complete uncapped traces. It uses the exact earlier
host executable, all three seed companions, input controller and route fixture.
The native DLL is new; independent processes and host context still prevent a
causal speedup comparison with the prior v2 run.

| Window | Coarse sampling | Advancing Hz | Whole thread CPU ms/update |
| --- | --- | ---: | ---: |
| First control | Off | 19.681 | 48.563 |
| First active | On | 19.680 | 47.070 |
| Second active | On | 19.956 | 48.424 |
| Last control | Off | 19.943 | 48.554 |

The unchanged control cadence ratio is 1.01331 and CPU range 0.00847 ms/update,
within 1.02 and 0.5 ms. Both active windows pass the existing observer limits.
All windows exceed 19 Hz and 500 post-warmup intervals. Active windows contain 962
and 975 complete six-span partitions with zero excluded intervals. Thus this
block records `baseline_stable=true`, `source_attribution_qualified=true` and
`body_attribution_qualified=true`. These are bounded diagnostic conditions for
this block, not a general stability or navigation-scale guarantee.

| Inclusive span | First active CPU ms/update | Second active CPU ms/update |
| --- | ---: | ---: |
| Accepted → ANI | 6.071 | 4.903 |
| ANI → queue | 1.195 | 1.036 |
| Queue call | 17.443 | 17.097 |
| Queue continuation → pacer | 11.933 | 11.108 |
| Pacer call | 10.322 | 14.185 |
| Pacer continuation → accepted | 0.083 | 0.092 |

The former queue-to-pacer span includes two substantial costs: the queue call
and later caller work. The former pacer-to-accepted span lies almost entirely
inside the pacer call. Pacer wall means are 10.849/14.354ms, close to its CPU
means. Read-only [static guards](navigation-call-bodies-static-20261125.json)
identify a repeated clock-polling loop in the original pacer, consistent with
this observation. Call entry/continuation measurements do not isolate that loop
from the pacer's other nested work or identify its selected runtime branch.

Subtracting only the measured primary pacer leaves 36.726/34.236ms average CPU
per matched interval. That still includes rendering, input, original/native work
and observer overhead. It is not simulation-only CPU or a capacity prediction.
A larger navigation workload could consume pacing budget while leaving whole-
thread CPU nearly unchanged; future scale analysis needs an outside-pacer CPU
metric alongside advancing cadence and gameplay recovery witnesses.

The next measurement target is the remaining 11–12 ms between queue return and
pacer entry, plus the queue's nested original/native work. The new reusable
boundaries also enable an opt-in pacer-wait experiment, but no wait, clock,
pacing target, original draw policy or gameplay policy changed here.

[Final focused checks](navigation-call-bodies-controls03-20261125.json) pass native,
sanitized and i386 policy 17878 each, idle-yield 11995 each, adapter 2756+108 and
original-helper 956+108 checks. Seven Python baseline tests cover v2/v3 decoding,
known CPU partitioning, missing/duplicate/unmatched/counter/World refusals,
control drift and observer overhead. The existing nine performance tests and
three live-admission tests also pass. Independent FNSAVE/FRSTOR preservation
passes; the existing ARM/FEX FXSAVE roundtrip limitation remains explicit.
[Retained analysis](navigation-call-bodies-analysis-20261125.json) verifies the
current native/source/host/seed/epoch bindings and reproduces the prior v2
965/971 complete partitions without recollection or historical hash refresh.

`performance_pass=false` and `large_scale_verified=false` remain unchanged.
No larger actor population, simultaneous group, navigation-arm budget, opposing
traffic or blocked-off/recovery-on scenario ran. No original comparison,
integration or replacement status is promoted. Single short active windows and
quantized CPU averages do not provide statistical confidence or exclusive self
time. The earlier separate-process baseline failures remain historical facts.

## Early update and AI planners (2026-11-26)

The optional v7 capture follows the No-CD accepted sequence store at
`0x46b45f`, the World-counter store at `0x46b496` and the first global animation
call at `0x46b74f`. Intermediate boundaries separate two early sequence writes,
the optional work controlled by `0x5e1410`, input dispatch at `0x4a5070`, command
dispatch at `0x537fe0` and the whole creature maintenance loop. The optional
block is `0x46b4a9–0x46b5fe`. Its normal AI path calls `0x415c40` with context
`0x690600` first and `0x644550` second.

| Marker | Site | Measurement boundary |
| --- | --- | --- |
| 26 | `0x46b496` after the store | Advancing World counter |
| 27–28 | `0x46b46b`, `0x46b47c` | Returns from the two sequence writes |
| 29–30 | `0x46b700`, `0x46b711` | Command setup and return |
| 31–32 | `0x46b71d`, `0x46b74a` | Creature maintenance loop entry and exit |
| 33–35 | `0x46b4a9`, `0x46b5fe`, `0x46b613` | Event join, AI branch join and input return |
| 36–38 | `0x46b5be`, `0x46b5d3`, `0x46b5e8` | Budgeted AI entry and two planner returns |

Kind 36 includes the configured AI time system from `0x6e1f64` in the final
DWORD. Zero selects notional counts and one selects real time. Kind 37 includes
the total allocation from `0x5e15f4` immediately before the original code reloads
it for the second context. The two sequence writes, calls and loop preserve
their original state effects. The final AI continuation is also reached after
the full refresh branch. Only the ordered budgeted entry and both returns count
toward the per-planner timings. The report counts skipped and refresh updates
separately.

The owned saved-battle driver uses `--profile-stages --world-queue-probe 1
--pre-animation-profile` with `tests/fixtures/world-reply-wake-route.json`
and the source and save bindings retained by the report. The analyzer requires
one settled 12-actor marker window, a contiguous accepted-update chain and at
least 100 complete partitions. Pre-pacer p95 measures elapsed time from the
accepted sequence store to pacer entry. The late cohort contains intervals over
51 ms between consecutive accepted updates. Mean CPU is sampled on the engine
thread. The spans include the protection thunks, nested calls, plan evaluation,
and any scheduling delays in the elapsed column. A matched probe-off control and
the rest of the campaign are outside these timing results.

Kinds 39–42 bracket the regional danger and deduction gates at
`0x415c58`, `0x415c68` and `0x415c78`, and the transition to task execution
at `0x41639d`. The planning span includes queue and snapshot work. The original
first-context branch skips both regional passes in this route.

### Saved-battle result

The final trace contains 785 complete updates, with 122 (15.5%) over 51 ms.
All budgeted calls used notional mode with total allocation 30. The original
caller divides that total by two for each context. Elapsed values below are
means in milliseconds. CPU values are mean engine-thread milliseconds.
[Final live trace and source bindings](pre-animation-planner-20261126.json).

| Span | Mean elapsed | Mean CPU | Late-update mean elapsed | Late-update mean CPU |
| --- | ---: | ---: | ---: | ---: |
| Accepted update to first animation | 8.16 | 7.16 | 18.92 | 16.23 |
| Primary AI call | 6.85 | 6.61 | 16.62 | 15.66 |
| Primary planning and queue work | 6.74 | 6.54 | 16.39 | 15.57 |
| Primary task execution | 0.08 | 0.06 | 0.18 | 0.08 |
| Secondary AI call | 0.27 | 0.23 | 0.52 | 0.33 |
| Creature maintenance loop | 0.52 | 0.06 | 1.03 | 0.08 |

The two regional passes together averaged 0.06 ms elapsed in the secondary
context. Pre-pacer wall p95 was 58.23 ms. Earlier exploratory runs bracketed the
optional block and then the two planner calls. The quieter call-only window
had 817 updates, five over 51 ms and 5.49 ms mean for the primary planner.
The other two windows had 178 of 678 and 311 of 689 over 51 ms. These changing
host and probe conditions provide attribution and a comparison baseline for a
future matched test. They cannot support a change in frame time.
[Coarse run](pre-animation-ordinary-20261126.json) ·
[Branch split](pre-animation-refined-20261126.json) ·
[Planner-call split](pre-animation-ai-20261126.json).

The next native boundary is primary planning inside `0x415c40`. Measure the
`0x423590` evaluator separately from queue and snapshot maintenance, then compare
the hot component with an identical ordered input snapshot, posted budget debits,
persistent queue position, RNG cursor and task or order output. The recovered
count driver provides an offline reference for the specified queue behavior.
It still uses supplied services for campaign planning and related state.
[Existing count-mode scope](owner-native-skirmish.md#original-count-driver).

### Evaluator calls inside planning

The evaluator extension uses `--planner-evaluator-profile` with the same v7 saved-route
arguments. It measures each original `0x421f70` general evaluator call and
each of the three `0x423590` grouped call sites inside `0x415c40`. The capture
also measures two directly bracketed mode-2 snapshot refresh calls to
`0x4181d0`. The call at `0x416009` contributes to the remaining planning span
because its caller continuation lies four bytes before the existing branch
target at `0x416012`.

The first development capture failed before the settled route after a probe
overwrote that branch target. The corrected run uses the original control flow
at that site. Both captures retain their exact input and DLL identities.
[Initial capture](planner-evaluator-route-20261126.json).

The v8 exploratory trace measured 655 complete updates. The primary grouped
evaluator averaged 8.88 ms elapsed and 7.95 ms engine CPU per update, or 95%
of the primary planning time. The general evaluator averaged 0.009 ms elapsed.
[Evaluator call split](planner-evaluator-route-safe-20261126.json).

The v9 capture also brackets three calls to the task selector `0x4284e0` inside
the primary grouped evaluator. Both outcomes reach a common guarded join after
the original result check and any corresponding stores. The task-selector
span includes nested evaluator work. v9 records merge-distance calls to
`0x429270` in the primary context and validates each subcall against its enclosing
grouped evaluation.

| Primary span | Calls | Mean elapsed per update | Mean engine CPU per update |
| --- | ---: | ---: | ---: |
| Entire planning slice | | 8.75 ms | 7.56 ms |
| Grouped evaluation | 773 | 8.41 ms | 7.37 ms |
| Task selection and its callbacks | 773 | 8.14 ms | 7.24 ms |
| Merge-distance calculation | 0 | 0 ms | 0 ms |

The v9 route supplied 579 complete updates, including 468 over 51 ms. The
task selector averaged 9.80 ms elapsed and 8.70 ms engine CPU on those late
updates. The instrumented route identifies task selection and its callbacks
as the largest live opportunity. The native merge-shortlist improvement applies
to the skirmish implementation and has a separate component benchmark.
[Detailed original capture](planner-evaluator-detail-20261126.json) ·
[Native shortlist benchmark](owner-native-skirmish.md#native-merge-shortlist-timing-2026-11-26).

### Campaign inference acceleration on ARM64 FEX

The callback-target profile identified three wizard task callbacks
(`0x434500`, `0x4369d0` and `0x43b4c0`) that call the original inference routine
`0x4766b0`. The first callback census overflowed. A filtered capture measured
336 inference calls across 564 complete updates. Inference averaged 6.61 ms
elapsed and 5.92 ms of engine CPU per update. Every measured call entered with
x87 control word `0x023f`. [Filtered capture](campaign-ai-inference-profile-20261126.json)
· [Overflowed census](campaign-ai-callback-profile-20261126.json).

The guarded hooks at `0x4769f9` and `0x476a15` run the inner row sum with SSE2.
The routine keeps the original term order and the binary32 score rounding at
each term. It uses the same 53-bit, nearest-even rounding for the two
multiplications and the addition. Unsupported arithmetic state, row bounds,
special operands and extreme scores use the original path. Shadow mode compares
the score's 32 bits and all six sticky exception flags. The first live trial
qualified zero rows because it required a precision flag FEX leaves clear.
The corrected guard compares the actual flags produced by both paths.
[First trial](campaign-ai-energy-trial-20261126.json)
· [i386 comparison](campaign-ai-energy-kernel-20261126.json).

In the profiled trial, all 6,078 shadow rows matched. Subsequent updates were
assigned to one of the two paths in the same process using a hash of the update
tick. The original arm had 333 complete updates and 251 inference calls. The
SSE2 arm had 335 updates and 261 calls, and applied 56,619 fast rows with no
refusals.

| Metric | Original x87 | Guarded SSE2 |
| --- | ---: | ---: |
| Mean inference elapsed per call | 11.47 ms | 0.39 ms |
| Mean inference engine CPU per call | 10.40 ms | 0.31 ms |
| Pre-pacer elapsed p95 | 75.0 ms | 63.8 ms |
| Full updates longer than 51 ms | 131 of 333 (39.3%) | 60 of 335 (17.9%) |

These timings come from the instrumented single saved route. The separate
normal-launch run measured path use after adding production launch wiring.
[Profiled A/B trial](campaign-ai-energy-corrected-20261126.json).

The normal native-rendered, resident-World ARM64 launch with full RTS controls
now verifies the original bytes, SSE2 support and 1,000 matching runtime rows
before applying the fast path. A disagreement during startup keeps the
original path. `MNM_CAMPAIGN_AI_SSE2=0` disables the feature for the run. The
unprofiled saved route logged 1,000 matching rows followed by 127,034 fast rows,
with zero refusals or disagreements. Other campaign saves and executable
builds remain outside this validation scope.
[Normal launch](campaign-ai-normal-20261126.json)
· [Adapter and staging checks](campaign-ai-production-controls-20261126.json).

Selection controls also admit the same guarded inference path on the native-rendered resident ARM64 FEX launcher. The existing startup comparison must match before the fast path runs. The six-Move replay exercised the guard with both ordinary routing providers. [Selection-mode measurements](ordinary-loop-profile-20261127-paired.json).
