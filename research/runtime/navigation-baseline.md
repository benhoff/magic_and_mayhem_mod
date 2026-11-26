# Same-session navigation baseline diagnostics

This optional probe separates broad engine-thread CPU spans before attempting a
larger navigation workload. It reloads the exact original-created twelve-actor
checkpoint from [the active fixture](navigation-active-fixture.md) four times in
one process, applies the same ordinary input route, and records coarse sampling
**off/on/on/off**. It neither changes pacing nor writes actor state. These are
baseline diagnostics, not navigation performance or gameplay acceptance.

## Reproduce

From an owned checkout with the native Qt shell built:

```sh
python3 tools/test-crowd-navigation-live.py \
  --main-root /path/to/main-checkout \
  --output working/tests/navigation-baseline \
  --report research/runtime/navigation-baseline.json \
  --seconds 600 --seed-save /path/to/retained/navactive.sav \
  --shell working/build/qt-shell/mnm-qt-shell \
  --controller tools/navigation-baseline-controller.py \
  --controller-fixture tests/fixtures/navigation-active-route.json \
  --arm original --profile-stages
```

Use the machine's storage reservation wrapper. The seed's three hashes are pinned
in the fixture. The controller performs real Load UI operations and checks a new
World epoch after each load. Eight alternating five-second route legs make each
measured window about fifty seconds after input acknowledgement overhead. F11
marks the boundaries. F12 toggles coarse sampling only in explicitly authorized
stage sessions; normal launches retain their existing controls. Selection-only,
conflicting bindings, the older cadence observer and incompatible guards refuse
activation. This probe does not change affinity, priority or host power settings.
Read-only host load, CPU-pressure, frequency and temperature observations are
context, not engine-thread CPU placement or proof of a particular host cause.

## Measurement contract

Current stage captures emit [version3 call-body observations](navigation-call-bodies.md),
which add queue/pacer continuations and preserve the limits below. The v2
format and its first result remain readable historical observations.

Version 2 retains the bounded 96-byte row and adds kinds 6–8 before the first global
ANI call, World queue call and primary pacer call. Kind9 records mode changes.
Version 1 traces remain strict and readable. Normal two-marker scale analysis
continues to reject this repeated-window recording.

The call sites are independently mapped in
[the cadence research](engine-cadence.md): 0x46b74f→0x464ec0,
0x4fd4ab/0x4fd554→0x5002a0 and 0x557403→0x4e3e40 in the supported No-CD build.
All twenty original call bytes are guarded before installation. Each thunk
preserves GPRs, flags, x87, SSE, MXCSR and LastError, and tail-forwards to the
original callee once with the original return PC. Inactive thunks retain a short
flag-preserving forwarding path. Their cost remains in every control.

For adjacent accepted updates advancing both counters exactly once, the analyzer
requires precisely ordered ANI/queue/pacer boundaries and unchanged sampling
mode. It discards incomplete/duplicate/out-of-order spans and twenty warmup
updates. The four disjoint spans are:

| Span | Included work |
| --- | --- |
| Accepted update → ANI | Creature maintenance and all other work before global ANI |
| ANI → World queue | Global ANI/scheduler and remaining setup before the queue |
| World queue → pacer | World production plus subsequent caller/adapter work |
| Pacer → next accepted update | Pacing, message handling and remaining caller work |

These include observer bookkeeping and nested original/native calls. They are
not exclusive function self time or isolated simulation CPU. CPU timestamps use
GetThreadTimes; quantization permits averages across many updates, not individual
call CPU tail claims. Wall distributions include waits and scheduling.

Two inactive marker windows must agree within a 1.02 cadence ratio and 0.5 ms whole
engine-thread CPU/update range. Both active windows must stay within those same
limits relative to the inactive controls. All four windows need at least 500
post-warmup advancing intervals and 19 Hz for baseline readiness; qualified coarse
attribution additionally requires 100 complete active spans per window. Every
sampled World population must remain twelve. A successful capture can still fail
these quality gates. No result from this probe grants large-scale verification.

## First result (2026-11-25)

[The completed F12 capture](navigation-baseline-live02-20261125.json) records four
fresh epochs in one process, twelve sampled living actors throughout, complete
footers and unchanged source/original inputs. Its two active windows contain 965
and 971 complete post-warmup boundary partitions, with no excluded updates.

| Window | Coarse sampling | Advancing Hz | Whole thread CPU ms/update |
| --- | --- | ---: | ---: |
| First control | Off | 19.951 | 48.452 |
| First active | On | 19.749 | 48.529 |
| Second active | On | 19.879 | 48.558 |
| Last control | Off | 19.372 | 48.399 |

Active sampling passes both existing observer budgets. The largest active CPU
value is 0.160 ms/update above the lower control. However, the control cadence ratio
is 1.02992, exceeding 1.02, despite a CPU range of only 0.0535 ms/update. Therefore
`controls_consistent=false`, `baseline_stable=false` and
`source_attribution_qualified=false`. The thresholds are unchanged.

The broad active spans supply diagnostic leads, with these post-warmup means:

| Inclusive span | First active CPU ms/update | Second active CPU ms/update |
| --- | ---: | ---: |
| Accepted → ANI | 6.062 | 5.839 |
| ANI → queue | 0.715 | 0.947 |
| Queue → pacer | 28.083 | 29.320 |
| Pacer → accepted | 13.648 | 12.461 |

The largest observed span contains World production and subsequent caller/native
adapter work. Pacer-to-accepted CPU is also substantial and roughly matches that
span's wall mean. This does not isolate pacer self time, prove busy waiting, or
identify a navigation cost. The next useful probe should distinguish production/
adapter work and the pacer body before selecting a change, while preserving the
failed repeatability gate. Merely increasing the actor count would mix those
costs into the navigation measurement.

The earlier separate-process fixture measured slower cadence with a different
native host/source base. No speedup can be attributed to this probe or to same-
process reloads from that comparison. One short repeated block supplies neither
statistical confidence nor a general stable-baseline claim. No navigation arm,
large population, simultaneous group or recovery scenario is promoted.

[The rejected F10 capture](navigation-baseline-live01-20261125.json) had all eight
markers but no kind 9 or stage rows: Qt consumes F10 for the viewport FPS toggle.
The analyzer correctly refused the missing off/on/on/off sequence. F12 fixes the
input collision; this negative capture retains its historical source identities.
[Final focused checks](navigation-baseline-controls03-20261125.json) cover native,
sanitized and i386 policy, call-site byte refusals, CPU/LastError preservation and
identical original return-PC forwarding. The independent FNSAVE/FRSTOR witness
passes on this ARM/FEX host; the existing FXSAVE roundtrip limitation remains
explicit. [Retained analysis](navigation-baseline-analysis02-20261125.json) verifies
the exact current sources, tested DLL, host, seed and controller epochs.
