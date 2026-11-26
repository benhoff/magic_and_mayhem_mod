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
