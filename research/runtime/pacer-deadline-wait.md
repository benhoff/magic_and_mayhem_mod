# Guarded 50 ms pacer wait

The original No-CD loop at `0x4e3f89` calls the clock through ESI, subtracts
the previous tick stored at `0x6e8100`, compares unsigned elapsed time with
EDI, and loops while elapsed time is below the period. This loop contains
clock polling. The enclosing pacer call also includes bookkeeping and other
paths. Every original instruction in that function remains executable. The
[existing pacer guard research](native-portrait-rendering.md) supplies the
original build and clock-loop mapping.

The initial optional `MNM_CAMPAIGN_PACER_DEADLINE=1` policy ran only at the clock
return PC `0x4e3f8b` on the active resident route with an EDI period of
50 ms. A PE32 entry reads the actual return PC and EDI before entering C.
If the game's current deadline is more than 3 ms away, the clock adapter
sleeps for the remaining time minus 3 ms. It then reads the configured
real clock again and returns its actual result with the original LastError
contract. The original comparison still decides whether to loop.

The existing byte guards bind the indirect clock import and the complete
wait-loop instructions. The optional mode also checks the pacer entry and
final clock call, the previous-tick extent and the fine clock's actual
uptime epoch. A bounded versioned session file supplies the experimental
arm and the accumulated sleeps, requested sleep time, and 50 ms clock
commits. Sleep0 mode is a separate experiment. The default uses polling.

## Paired live result

[The corrected saved-battle run](pacer-deadline-abba02-20261126.json) uses
one No-CD process, the same host and seed in every arm, both guarded code
paths, and a fixed twelve-actor sampled population. The exact PE32 DLL
matches the staged build and focused control hash. Reanalysis of the
retained trace and controller database reproduces every reported value.

| Arm | Pacer CPU ms/update | CPU outside pacer ms/update | Advancing Hz | Update wall p95 ms | Intervals over 51 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Poll | 12.90 | 29.68 | 19.34 | 57.15 | 31 / 241 |
| Deadline | 1.79 | 31.79 | 19.56 | 57.26 | 45 / 243 |
| Deadline | 2.18 | 32.84 | 19.69 | 57.37 | 33 / 245 |
| Poll | 10.83 | 31.40 | 19.99 | 50.70 | 8 / 248 |

Mean pacer CPU fell from 11.86 to 1.99 ms per update. Total engine-thread
CPU over the marked epochs averaged 42.47 versus 34.14 ms per update.
The two sleep epochs counted 374 sleep calls. The polling arms counted zero sleeps. The 50 ms
period witnesses and accepted-update counters agree within their
marker boundary allowance. This measures the CPU cost of the
enclosing pacer call with this route.

Cadence remained near 20 Hz and the largest epoch p95 rose from 57.15
to 57.37 ms, within the comparison's 1 ms tolerance. The matched
polling epochs have different tails. Pooling both epochs in each
arm, intervals over 50 ms were 255/489 with polling and 264/488 with
sleeping. Intervals over 51 ms were 39/489 and 78/488. The heavier
observed tail and control drift keep this route opt-in. Longer runs,
dense scenes, diverse machines and scheduling conditions remain
outside this comparison.

## Controls and reproduction

The [PE32 policy controls](pacer-deadline-controls-20261126.json) exercise
near- and past-deadline cases, a different period, natural DWORD wrap, and
the second real clock read and LastError after a sleep. The existing
caller, byte-anchor and original-clock controls also pass.

The [first live trace](pacer-deadline-abba01-20261126.json) retained actual
guarded sleep counters and four controller epochs. Its controller omitted
F12 stage activation and therefore supplied no valid pacer CPU partitions.

Use the private navigation harness with `--arm original --profile-stages
--pacer-deadline`, the retained host from the World reply route and
`tools/world-queue-controller.py` with
`tests/fixtures/navigation-active-route.json`. It uses the exact saved
battle and signalled World replies, starts the v3 accepted-update and
call-body counters, then runs poll, sleep, sleep and poll epochs in one
process. F11 brackets each epoch. Each epoch applies the same two
ground orders. The dense World probe is disabled. Verify accepted engine
cadence, 50 ms and 51 ms interval counts, p95 wall time and CPU inside
and outside the primary pacer using the retained trace and actual control
counters.

## Automatic wait candidate

The current policy takes one timed wait at most between the original initial
clock check and the final clock commit. It wakes 5 ms before the 50 ms game
deadline and returns the next real clock reading to the original comparison.
The wait uses the same original build, import and loop guards. The regular
clock-only path remains available when a launch disables the fine clock,
selects the yielding diagnostic, or cannot admit the automatic wait.

Three wakes past the game deadline within 32 sleeps latch polling for the
session. This reacts to repeated observed late wakes without counting frames
that arrive at the pacer already late. The optional v2 sidecar retains each
requested wake tick, actual wake tick and game deadline, plus separate counts
of late arrivals and final clock commits. Linux-side analysis reads the v2
records only after capture. The regular automatic route requires no sidecar.

### Wake-only fallback trials

The first revision applied the 5 ms margin and a session fallback for repeated
late wakes. Two runs used opposite arm orders. Each reported about 250
advancing intervals per epoch. CPU fell in both, but the update tail exceeded
the proposed default limit in both orders. Every measured sleep in the marked
windows woke by the game's deadline. The worst windows had more frames already
late at the first pacer clock check. These separate observations do not
identify the source of the outside-pacer timing variation.

| Saved-battle order | Mean pacer CPU ms/update, poll → sleep | Intervals over 51 ms, poll → sleep |
| --- | ---: | ---: |
| [Poll, sleep, sleep, poll](pacer-automatic-ordinary03-20261126.json) | 12.82 → 4.03 | 33/487 → 51/484 |
| [Sleep, poll, poll, sleep](pacer-automatic-reverse-20261126.json) | 9.05 → 3.02 | 37/495 → 115/478 |

The dense spell-effect save was measured from the first accepted World
interval in separate [poll](pacer-automatic-poll-load-20261126.json) and
[sleep](pacer-automatic-sleep-load-20261126.json) processes with the same
save, activation and input path. The first 100 consecutive advancing
intervals had 14 versus 5 intervals over 51 ms and 46.90 versus 36.90 ms
engine-thread CPU per update. Their worst intervals were 598.26 and
609.30 ms. The sleep session recorded one wake 1 ms past deadline across
its 205 sleeps. These one-pair startup observations do not establish
reproducibility across save loads.

### Late-arrival guard

The second revision starts with a 16-entry polling countdown. Two arrivals
after the deadline in the last eight updates set a 16-update polling
countdown. The countdown stays armed while the window still shows repeated
late arrivals. The original loop owns those waits. The separate late-wake
fallback remains latched until the process exits. The owned diagnostic
never changes the original comparison, period, or uptime clock.

| Guarded saved-battle order | Mean pacer CPU ms/update, poll → sleep | Intervals over 51 ms, poll → sleep |
| --- | ---: | ---: |
| [Poll, sleep, sleep, poll](pacer-guarded-compare-20261126.json) | 9.19 → 6.23 | 83/476 → 77/481 |
| [Sleep, poll, poll, sleep](pacer-guarded-reverse-20261126.json) | 11.86 → 8.39 | 31/503 → 63/485 |

The guarded trials recorded 277 sleeps in the marked windows and no late
wakes. The slower three sleep-mode updates in the first run spent
179.02–212.35 ms outside the pacer and at most 2.07 ms inside it. The first
guarded run failed the p99 threshold and the reversed run failed the
over-51-ms threshold. The integrated candidate therefore still uses polling
by default. `MNM_CAMPAIGN_PACER_DEADLINE=auto` selects the guarded policy
without a diagnostic file. `1` selects it with wake telemetry and `0`
explicitly selects polling. The [current PE32 controls](pacer-guarded-controls-20261126.json)
cover the pressure countdown and the latched fallback.

Pass `--pacer-deadline reverse` to the private harness to reverse the four
marked epochs. To measure the dense save, use separate `--profile`
invocations with `--pacer-deadline poll-load` and
`--pacer-deadline sleep-load`. The harness verifies the three retained save
inputs. The analyzer measures the first 100 consecutive advancing intervals;
wake and arrival counts cover each entire owned session.

The guarded [poll](pacer-guarded-poll-load-20261126.json) and
[sleep](pacer-guarded-sleep-load-20261126.json) dense loads used 48.6 and
38.3 ms of engine-thread CPU per update over their first 100 intervals.
They recorded five and six intervals over 51 ms, respectively. The sleep
run's largest interval was 747.31 ms, compared with 589.28 ms in the
polling run. All 172 timed wakes returned by the game deadline. The
startup measurements reinforce the CPU benefit and the remaining
session-to-session tail variability.

## Capped sleep opt-in

Set `MNM_CAMPAIGN_PACER_DEADLINE=short` in the launch environment for
the resident World route. The guarded 50 ms pacer requests one 4 ms sleep
when the measured time remaining is at least 15 ms. The original polling
loop handles the rest of the interval. The arrival countdown and late-wake
fallback also apply to this option. The session records the requested wake,
actual wake and deadline in the existing v2 diagnostic. The default is
polling. The `auto`, `1`, and `compare` settings select the established
5 ms wake-margin policy.

The build-time capped-sleep prototype used the same 18-creature route and
Qt host for both run orders on one ARM64/FEX workstation. Each row shows
polling followed by capped sleep.

| Run order | Mean engine-thread CPU ms/update | Advances/s | Intervals over 51 ms | Worst-window p99 |
| --- | ---: | ---: | ---: | ---: |
| Poll first | 37.25 → 35.25 | 18.09 → 18.40 | 277/891 → 248/914 | 103.06 → 117.04 ms |
| Sleep first | 41.54 → 37.87 | 19.92 → 19.83 | 16/979 → 37/975 | 55.70 → 74.95 ms |

All 1,189 recorded wakes met their deadlines. Both runs passed the cadence
gate. Both failed the tail gate and the 1 ms minimum separation between the
lowest polling and highest sleep-window pacer CPU means. The first run
overlapped CPU-heavy host work. The lower-contention reverse run also
exceeded the p99 budget. The prototype measurements support an experimental
opt-in only. [Prototype results and current selector verification](pacer-short-sleep-opt-in-20261127.json).

The private harness supports `--pacer-deadline short-compare` and
`--pacer-deadline short-reverse`. These interleave polling and capped sleep
over the existing version 2 sidecar using opposite window orders. The
retained route fixture, input controller, seed, and Qt host reproduce the
18-creature comparison. The unit fixture exercises both wait policies,
including the inclusive short-sleep threshold, DWORD clock wrap, the actual
wake read, and LastError forwarding.

## 2026-12-01 current resident battle comparison

The four-owner Celtic Forest Two Quick Battle uses Apple M1 OpenGL and the
current standard resident scheduler with one-way terrain. The guarded wait
and polling share the same original clock. A benchmark-only observer admits
Quick Battle to the existing timing sites and F11 markers. The live controller
verified original setup and switched the existing version 2 sidecar between
two polling and two sleep windows. The campaign check uses the previously
retained dialogue-free Celtic Forest script in an owned game copy. CPU is
measured on the PE32 engine thread.

### Four-owner Quick Battle

The game sampled up to 49 living actors and 77 damaging
cross-owner melee events across the marked phases. The epoch order was
polling, sleep, sleep, polling. The renderer verified 1,281 World returns.

| Arm | Pacer CPU ms/update | Total PE32 CPU ms/update | Updates/s | Update p95 ms | Update p99 ms | Updates over 51 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Polling | 15.30 | 34.02 | 18.42 | 72.87 | 80.39 | 138/351 |
| Guarded sleep | 5.82 | 19.28 | 19.80 | 51.97 | 59.75 | 24/376 |

The guarded arm recorded 383 timed wakes, 0 past the game deadline.
The polling epochs differed enough that the highest sleep-window pacer CPU
exceeded the lowest polling-window value. The cadence, wake and update-tail
budgets passed for this crossover.
The first polling epoch measured 28.19 ms pacer CPU at 19.80 updates/s. The final polling epoch fell to 17.04 updates/s and had only 0.43 ms of pacer CPU to save. That phase drift prevents a matched-tail conclusion from the pooled battle numbers.

### Celtic Forest fixture

The game sampled up to 4 living actors and 0 damaging
cross-owner melee events across the marked phases. The epoch order was
sleep, polling, polling, sleep. The renderer verified 1,369 World returns.

| Arm | Pacer CPU ms/update | Total PE32 CPU ms/update | Updates/s | Update p95 ms | Update p99 ms | Updates over 51 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Polling | 31.50 | 45.94 | 19.71 | 50.51 | 50.69 | 4/534 |
| Guarded sleep | 6.50 | 25.55 | 19.75 | 53.54 | 65.96 | 50/532 |

The guarded arm recorded 428 timed wakes, 0 past the game deadline.
CPU, cadence and wake checks passed. The update-tail check failed on
p95, p99 and the share of intervals over 51 ms. These data support an
opt-in for users prioritizing CPU use.

The loaded campaign pilot paused its simulation after tick 101. The other
pilot records cover startup and storage refusals. The active timings cover
this hardware and these live battle phases. Input-to-display latency and
additional machines require their own measurements.

For a normal launch with the guarded deadline wait, set the existing option.

```sh
MNM_CAMPAIGN_PACER_DEADLINE=auto ./run-native.sh
```

[Paired trace, workload and replay inputs](pacer-current-resident-20261201.json).

## 2026-12-01 same-tick replay in both orders

Four fresh Apple M1 OpenGL launches use the same player executable, three
save artifacts, dialogue-free Celtic Forest script and ordinary input actions.
Pair A starts with polling. Pair B starts with guarded sleep. The same
801 accepted updates per arm cover ticks 300 through 1100, including the
scripted deployment at ticks 500 and 501. Each measured update has a complete
six-span PE32 timing partition. All pairs match the observed actor roster, sampled population and accepted sequence.

| Arm | Pacer CPU ms/update | Total PE32 CPU ms/update | Updates/s | p95 ms | p99 ms | Updates over 51 ms | Late wakes / sleeps |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| A polling | 31.70 | 45.21 | 19.73 | 50.43 | 55.14 | 14/801 | 0/0 |
| A guarded sleep | 4.86 | 21.51 | 19.78 | 50.63 | 51.57 | 14/801 | 0/1143 |
| B guarded sleep | 6.83 | 26.88 | 19.63 | 51.23 | 65.51 | 45/801 | 0/1049 |
| B polling | 25.99 | 42.87 | 19.63 | 50.76 | 61.22 | 29/801 | 0/0 |

Pair A passed all checks. Its p95 and p99 differences were +0.21 and -3.58 ms. Pair B missed p99. Its p95 and p99 differences were +0.47 and +4.29 ms. The timing and workload checks do not qualify automatic selection for this fixture.
The checked budgets allow 2% lower cadence, 1 ms more at p95, 2 ms more at
p99 and 2 percentage points more above 51 ms. The native trace joins a subset of the accepted ticks. The table uses the complete PE32 cohort.

The sleep sessions recorded 0 late wakes across 2,192 timed waits.
Of the 59 sleep-mode intervals over 51 ms, 39 had already
used at least 50 ms before entering the pacer. The scripted deployment remains visible in all four runs. Tick 500 took 223–348 ms and tick 501 took 157–232 ms.
As a sensitivity check, omitting those two deployment ticks puts the
reverse-order p99 difference at +5.59 ms.
The measured executable is the prior `23d9b2e32` baseline. The later opt-in
minimap notification change is outside this measurement.

[Same-tick comparison and replay inputs](pacer-matched-resident-20261201.json).

## 2026-12-01 Forest p99 stall attribution

In the reverse-order run, tick 1065 set the 65.51 ms guarded-sleep p99.
It reached the pacer after 65.25 ms and spent 0.084 ms inside it. In the
polling replay, tick 1065 took 50.36 ms. Comparing the same 25 ticks from
1001–1100 that exceeded 51 ms in the guarded-sleep arm places the largest
increase before animation. The wake trace has zero timed deadlines in the
interior of that window after allowing 40 ms at each edge for the clock join.

| Original reverse-order span | Polling elapsed / PE32 CPU, ms | Guarded sleep elapsed / PE32 CPU, ms |
| --- | ---: | ---: |
| Accepted update to animation | 26.70 / 25.60 | 39.71 / 34.00 |
| Animation to World queue | 2.53 / 1.20 | 4.33 / 2.00 |
| World queue | 4.08 / 1.20 | 7.37 / 3.60 |
| Queue return to pacer | 4.13 / 2.40 | 6.31 / 4.80 |
| Pacer | 12.37 / 14.00 | 2.27 / 2.00 |
| Pacer return to next accepted update | 0.23 / 0.00 | 0.34 / 0.00 |

A separate Apple M1 OpenGL replay used the same saved route, one-way
terrain, original AI and v7 early-update probes. Each arm has 100 complete
partitions for ticks 1001–1100, with the same sampled population and AI
mode and allocation on every paired tick. The seven ticks over 51 ms
in the sleep arm include two from the original burst, 1002 and 1023.

| Mean across those same seven ticks | Polling elapsed / PE32 CPU, ms | Guarded sleep elapsed / PE32 CPU, ms |
| --- | ---: | ---: |
| Full update | 50.58 / 42.86 | 58.29 / 54.29 |
| Accepted update to animation | 32.91 / 30.00 | 42.11 / 41.43 |
| First AI call, `0x415c40` (context `0x690600`) | 31.69 / 30.00 | 41.10 / 41.43 |
| Task planning inside first AI call | 31.57 / 30.00 | 40.91 / 41.43 |
| Task execution inside first AI call | 0.09 / 0.00 | 0.15 / 0.00 |
| Second AI call | 0.38 / 0.00 | 0.39 / 0.00 |
| Pacer | 2.40 / 5.71 | 0.13 / 0.00 |

Engine-thread CPU comes from 10 ms accounting samples. Means over a
small cohort can therefore exceed the span's mean elapsed time. The whole
100-tick v7 window registered 12 slow updates under polling and seven
under guarded sleep. The v3 capture establishes the original pre-animation
timing. The v7 repeat identifies the planner as the dominant early work
on its slow ticks. The capture cannot isolate a causal effect of the wait
policy on how much AI work the original game scheduled.

The separate v11 guarded-sleep launch brackets grouped evaluation
(`0x423590`), task selection (`0x4284e0`), and original inference
(`0x4766b0`). Of the 100 target ticks, 87 took over 51 ms. The extra probes
and different timing of this run make it suitable for locating work
within the original planner. Its throughput is a separate diagnostic.

| Inclusive mean on the 87 slow v11 ticks | Elapsed ms | PE32 CPU ms |
| --- | ---: | ---: |
| Accepted update to animation | 45.00 | 27.82 |
| First AI call's task planning | 40.85 | 26.44 |
| Grouped evaluator | 39.98 | 26.32 |
| Task selector within grouped evaluator | 38.72 | 25.63 |
| Task inference within the selector | 32.22 | 23.91 |
| Pacer | 0.34 | 0.34 |

All measured inference calls in this window entered with x87 control word
`0x023f`. The inclusive means locate the dominant PE32 cost in the
inference called by the original task selector. The older v3 trace
does not expose evaluator, selector or inference boundaries at tick
1065. The v11 run averaged 16.00 accepted updates/s in the marked
window, and its late wakes (1 and 2 ms) occurred outside the target
window's clock interior.

[Attribution and replay inputs](pacer-early-stall-20261201.json) ·
[Original AI call sites and inference controls](navigation-call-bodies.md#campaign-inference-acceleration-on-arm64-fex).

## 2026-12-01 Forest timing with guarded SSE2 inference

Four fresh Apple M1 OpenGL launches replayed the same Celtic Forest save,
script and input actions in polling, sleep, sleep, polling order. The standard
resident scheduler used one-way terrain. Each launch measured original
accepted ticks 300–1100, including the scripted deployment at ticks 500 and
501. Both modes used the existing guarded pacer code with a telemetry sidecar.

The launch guard normally suppresses guarded SSE2 inference whenever the
navigation profiler is enabled. A private diagnostic variant allows both and
records the applied-row counter at each accepted tick. The original
arithmetic, shadow check, pacer and render DLL retain their existing behavior.
Replay decodes the extra counter separately and checks the remaining trace
against the standard v3 parser.
All four runs completed the 1,000-row shadow check and reported zero
disagreements. The measurements include the v3 observer and use full RTS
controls to expose the timing markers.

| Arm | PE32 CPU ms/update | Pacer CPU ms/update | Updates/s | p95 ms | p99 ms | Over 51 ms | Late wakes / sleeps | SSE2 rows in window | First fast tick |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| A polling | 35.69 | 21.00 | 19.21 | 56.99 | 85.59 | 111/801 | 0/0 | 155,147 | 504 |
| A guarded sleep | 21.34 | 4.92 | 19.62 | 51.52 | 53.19 | 73/801 | 0/1122 | 163,688 | 504 |
| B guarded sleep | 22.17 | 6.75 | 19.48 | 50.83 | 63.95 | 31/801 | 2/1060 | 156,461 | 504 |
| B polling | 40.97 | 30.30 | 19.56 | 51.16 | 83.43 | 47/801 | 0/0 | 156,461 | 504 |

The warm window uses ticks 505–1100, starting after all four launches
recorded fast rows. The fixed full window remains the primary gate.
The same thresholds allow up to 2% lower update cadence, 1 ms higher p95,
2 ms higher p99 and 2 percentage points more over 51 ms. They require at least
1 ms less pacer CPU per update, actual timed sleeps without a fallback latch,
and matching sampled actor identities, population and accepted sequences.

| Polling to guarded sleep | p95 change | p99 change | Share over 51 ms change | Gate |
| --- | ---: | ---: | ---: | --- |
| Full A | -5.47 ms | -32.39 ms | -4.74 pp | Pass |
| Full B | -0.33 ms | -19.48 ms | -2.00 pp | Pass |
| Warm A | -10.56 ms | -35.00 ms | -6.71 pp | Pass |
| Warm B | -0.93 ms | -22.34 ms | -3.69 pp | Pass |

Both full-window comparisons met the timing gate on this Forest fixture.
Total PE32 CPU saved was 14.36 and 18.80 ms per update. The two late wakes
were 5 and 2 ms past their deadlines. Only the 5 ms wake fell in the
conservative interior of the scored window. The fallback latch stayed clear.

World queue p99 changed from 51.93 to 22.02 ms in pair A and from 56.20 to
25.05 ms in pair B. The paired full-tick p99 results include this native
delivery variability. The comparison qualifies the tested Forest fixture
on this host and uses the standard SSE2 arithmetic from `615767b03` with
the retained private observer patch. The measured sessions used polling
minimap replies. The default V5 notifications integrated later in
`78d298186` are outside this measurement.
[Attribution, exact replay and private observer patch](forest-fast-pacer-20261201.json).

## 2026-12-01 Forest guarded sleep with default V5 minimap notifications

Four fresh Apple M1 OpenGL launches replayed the same Celtic Forest save,
script and input actions in polling, sleep, sleep, polling order. The standard
resident scheduler used one-way terrain. Each launch measured original
accepted ticks 300–1100, including the scripted deployment at ticks 500 and
501. Both modes used the existing guarded pacer code with a telemetry sidecar.

The launch guard normally suppresses guarded SSE2 inference whenever the
navigation profiler is enabled. A private diagnostic variant allows both and
records the applied-row counter at each accepted tick. The original
arithmetic, shadow check, pacer and render DLL retain their existing behavior.
Replay decodes the extra counter separately and checks the remaining trace
against the standard v3 parser.
All four runs completed the 1,000-row shadow check and reported zero
disagreements. The measurements include the v3 observer and use full RTS
controls to expose the timing markers.

All arms staged V5 shared light with the notification override unset. The
live sidecar and advancing reply counts bracket the measured window.
The terminal notification byte agrees with the final V5 response sequence.
These counters verify notification publication by the worker.

| Arm | PE32 CPU ms/update | Pacer CPU ms/update | Updates/s | p95 ms | p99 ms | Over 51 ms | Late wakes / sleeps | SSE2 rows in window | First fast tick | V5 marked replies |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| A polling | 45.53 | 37.53 | 19.86 | 50.54 | 50.81 | 2/801 | 0/0 | 150,110 | 504 | 1,145 |
| A guarded sleep | 18.83 | 5.56 | 19.83 | 50.63 | 50.80 | 3/801 | 0/1022 | 144,197 | 504 | 1,119 |
| B guarded sleep | 19.10 | 6.43 | 19.74 | 50.74 | 62.48 | 16/801 | 1/1262 | 144,416 | 504 | 1,141 |
| B polling | 44.00 | 33.83 | 19.54 | 50.81 | 81.98 | 24/801 | 0/0 | 155,147 | 504 | 1,131 |

The warm window uses ticks 505–1100, starting after all four launches
recorded fast rows. The fixed full window remains the primary gate.
The same thresholds allow up to 2% lower update cadence, 1 ms higher p95,
2 ms higher p99 and 2 percentage points more over 51 ms. They require at least
1 ms less pacer CPU per update, actual timed sleeps without a fallback latch,
and matching sampled actor identities, population and accepted sequences.

| Polling to guarded sleep | p95 change | p99 change | Share over 51 ms change | Gate |
| --- | ---: | ---: | ---: | --- |
| Full A | +0.09 ms | -0.01 ms | +0.12 pp | Pass |
| Full B | -0.07 ms | -19.50 ms | -1.00 pp | Pass |
| Warm A | -0.05 ms | -0.03 ms | +0.17 pp | Pass |
| Warm B | -0.07 ms | -19.50 ms | -1.17 pp | Pass |

Both full-window pairs and both warm comparisons passed. Total PE32 CPU
saved was 26.70 and 24.89 ms per update. The two guarded arms recorded one
2 ms late wake across 2,284 sleeps. It fell in the scored window, and
the permanent fallback latch stayed clear.

Both reverse-order launches had slow clusters before the pacer. Tick 908
set guarded sleep p99 at 62.48 ms after 61.17 ms before the pacer and
0.45 ms inside it. Tick 890 set polling p99 at 81.98 ms after 79.80 ms
before the pacer and 0.10 ms inside it. These timings describe the
observed clusters on the fixed route. The build was `b36b7ce33` with
the retained private observer patch. It used the standard in-process
SSE2 scorer and predates the later spell-slot reply cache and opt-in
native scoring worker.
[Attribution, exact replay and private observer patch](forest-v5-pacer-20261201.json).

## 2026-12-01 Linux ARM64 resident default

The public Linux ARM64 player selects the existing guarded `auto` policy
for independent World delivery. Explicit `MNM_CAMPAIGN_PACER_DEADLINE=0`
selects polling. The launcher keeps explicit overrides, and automatic
admission uses the existing original instruction, precise-clock and
resident-route checks. The original 50 ms deadline and the late-wake
polling fallback govern the wait.

Two isolated public-launch Forest sessions on Apple M1 OpenGL delivered
706 verified Worlds each with standard SSE2 and V5 notifications. A
read-only witness matched the installed PE32 clock callback to the
staged renderer's guarded entry when the override was unset and to the
poll entry with `=0`. The sessions used a bounded diagnostic close.
The 59 launcher controls and the PE32 deadline and fallback fixture passed.
The earlier V5 paired comparison remains the performance measurement.

[Default activation and replay evidence](guarded-pacer-default-activation-20261201.json).
