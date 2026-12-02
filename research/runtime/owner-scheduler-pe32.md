# PE32 owner scheduling

Set `MNM_OWNER_SCHEDULER=1` in a resident native-rendered No-CD campaign
with full RTS controls. Set `MNM_OWNER_SCHEDULER_OBSERVE=1` to write
scheduler counts to `owner-scheduler.bin` on normal shutdown.

The detour starts at `0x415c9c` inside `0x415c40`. The engine has already
advanced the owner clock, marked observations, run brain 1's preplanning
checks and honored the brain-disable flags. The PE32 stage admits the
two original brain families in count mode.

- Split the allocation into planning and execution budgets. Planning
  receives integer division by two. Execution receives the remainder
  of the original allocation, independent of planning use.
- Process the general, wizard, other and root planning queues from
  their tails in that order. A general entry with an installed task
  is removed without a planning call. Other entries get a planning
  call before the budget check. When a call spends its last unit,
  retain its phase and source for the next slice.
- Reuse pending roots across slices and refill from the source manager
  when required. Preserve the engine's deque-block release points.
  After a resumed plan finishes, restore its snapshot and run retirement,
  source maintenance, snapshot refresh and perception in original order
  before the next planning item.
- Refill the pending execution map from the installed map when empty
  or reset. Walk the original map order while the execution budget is
  positive. Skip expired, completed or unavailable tasks and remove
  each visited entry. Keep the unvisited remainder for the next slice.
  Write the inverted body result to task byte `+0x14`.

The engine owns retirement, perception, maintenance, snapshots, planning
and task bodies. Timed scheduler modes follow the original function.
[Original scheduler contract](owner-task-scheduler.md)

The isolated i386 comparison matched 4,608 calls in 192 episodes.
It checked both brain families, disabled slices, signed and odd allocations,
all queue classes, deque-block boundaries and raw pending state. Real engine
map copying, erasure, retirement and source traversal ran with supplied
planning, body, perception, snapshot and allocator endpoints.
[Comparison report](owner-scheduler-pe32-compare.json)

The Griffin replay recorded 1830 scheduler slices, 2999 planning calls, 78
completed resumes, 2550 task-body calls and 1008 retirement passes over
868 World updates. It recorded 260 skipped pending entries, 1280
execution-map refills and 0 original forwards. The game shut down
normally.
[Saved Griffin replay](owner-scheduler-pe32-live.json)

## One native primary count-mode slice

```sh
MNM_RTS_CONTROLS=1 MNM_OWNER_NATIVE_SLICE=1 ./run-native.sh
```

The Linux ARM64 resident No-CD session offers the first primary count-mode
slice with pending work to the native C++17 worker. The original clock,
perception and disable gates run before the offer at `0x415c9c`. The
channel carries the World tick, owner clock, count and held phase as fixed
little-endian words. The worker supplies the budget split, entry snapshot
action, all phase and queue occupancy decisions, and masks for planning,
continuation and execution.

The bridge checks and copies the program before any scheduler effects. It
applies the decisions with the original allocator, pending queues and maps,
planner callbacks, perception, snapshots, task retirement and task bodies.
The result reports plan and task calls, budget remainders, pending work, and
fingerprints of the original owner RNG state. The worker handles one offer
per session. A missing, refused or late reply leaves the original scheduler
available before any scheduling effects. Subsequent slices, secondary
owners, forced planning and timed slices follow the existing route. The
scoring worker has its own launch policy.

On Apple M1 under FEX, the isolated comparison exercised 192 episodes and
4,608 original driver calls per arm. The native program committed 71 slices,
including 64 with a retained phase. It made 184 planning calls and visited
136 execution entries. All 12 refused offers followed the original path.
The fixture compared byte-level queue and task state, callback order and
allocation across each full episode. It supplied bounded planning, task
body, snapshot, perception and allocator endpoints.

The saved Celtic Forest battle committed one native scheduling program at
World tick 501 with the default ARM64 evaluator active. It divided 15
units into 7 for planning and 8 for execution, made three planning calls,
executed one task and reported three planning units left. The complete
slice witness, including both RNG fingerprints, matched the earlier pilot
with SSE2 scoring forced. Gameplay continued through both input replays.
[Live replay and exact sources](owner-count-slice-live-20261201.json)
[Isolated comparison](owner-count-slice-pe32-20261201.json)


## Matched live PE32 baseline

Two runs per arm loaded the same Celtic Forest save on Apple M1 and
measured the primary slice at World tick 501. Both arms used the in-process
SSE2 scorer with the reconstructed PE32 scheduler override disabled.
The control continued through the original scheduler body at `0x415ca2`.
The ARM64 arm requested the portable program and used the existing bridge
to run the same engine services.

The common private observer measured elapsed guest QPC from the
post-prologue scheduler entry to the shared return at `0x41651c`. It
recorded the same initial and final phase, queue and task counts,
snapshot flags, execution remainder and RNG fingerprints in all
four runs. The original executable hash and matched shell/configuration
were verified for each replay.

| Scheduler | Pair A | Pair B | Median |
| --- | ---: | ---: | ---: |
| Original PE32 | 43.038 ms | 42.110 ms | 42.574 ms |
| ARM64 program with PE32 services | 39.420 ms | 39.581 ms | 39.501 ms |

The ARM64 arm took 3.073 ms less at the median (7.2%). Its
request and reply validation took 0.202 ms at the median, included
in the elapsed slice time. The runs used PE32, ARM64, ARM64, PE32 order.
The evidence covers this saved battle and one count-mode slice per run.
[Result and archived probe](owner-count-slice-pe32-baseline-20261201.json)

## Repeated slices under default selection controls

A private prototype used 128 independent request slots. Both delivered
runs for each save used the same instrumented RTS adapter, the standard
selection-only controls policy, the default ARM64 scorer and stock
No-CD game files. The control forwarded to the original scheduler.
The probe compared the count budget, initial and final phase and queue
state, map counts, snapshot flags, execution remainder and RNG
fingerprints at the same World ticks.

| Save | Matched scheduler records | Scheduler median (ms) | Adjacent World p95 (ms) | Qt swap p95 (ms) |
| --- | ---: | ---: | ---: | ---: |
| Forest | 128/128 | 0.117 → 0.153 | 50.069 → 50.019 | 53.149 → 51.674 |
| Griffin | 128/128 | 0.130 → 0.151 | 50.278 → 50.068 | 52.168 → 56.070 |

Each timing cell shows original PE32 followed by the ARM64 scheduling
program. The adjacent World intervals use guest QPC at the same
post-prologue boundary. The Qt intervals use distinct export swaps from
visible warm World generations in each trace window. The replays cover
one test window per arm per save on release base `475af5c95`. The later
terrain-plan cutover is outside this timing evidence.

In the Forest delay replay, the worker slept for 20 ms on offer 5. The
guest waited 8.003 ms, ran the original scheduler
and left the eventual reply uncommitted. The replay committed
123 later offers and matched
128 of
128 observed stock states.
The repeated transport and the timing probe are retained in the
benchmark inputs. The shipped scheduler still offers one slice.
[Timing distributions, state comparisons and probe sources](owner-count-repeat-selection-20261201.json)

## Cached primary count-mode scheduling

On supported Linux ARM64 resident No-CD launches, set
`MNM_OWNER_NATIVE_SLICE=cached ./run-native.sh` to opt in. The portable
C++17 generator writes the fixed queue rules once at staging. The PE32
adapter validates them during setup and reuses them throughout the session.
The hot path computes the dynamic budget locally and uses the existing
PE32 planning, task and World service calls. Timed, forced and secondary
owner slices use their existing routes. The cached path needs no live
scheduler worker. The original scheduler remains the default and
`MNM_OWNER_NATIVE_SLICE=1` still selects the one-shot worker.

The isolated scheduler comparison exercised 192 episodes of 24 calls per
arm. All 1,607 cached primary slices matched the original episode results
and callback order, including queue, task, budget and allocation state.
[Isolated comparison](owner-count-cached-pe32-20261201.json)

### Live scheduler and pacer comparison

Two pairs of saved No-CD games ran on Apple M1 with selection controls,
the standard ARM64 scorer and the same instrumented RTS and cadence
adapters. The observed scheduler state matched at all 128 sampled ticks
per save. The pacer measurement paired 127 accepted, advancing World
updates per arm with the following pacer entry on the same engine thread.
The final scheduler sample writes the probe buffer before pacer entry,
so it is omitted from the pacer and in-call measurements.

| Save | Route | Scheduler median (ms) | Time to pacer median / p95 (ms) | Inside pacer median / p95 (ms) | Qt swap p95 (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| Forest | Original PE32 | 0.260 | 52.16 / 107.08 | 0.01 / 19.18 | 51.48 |
| Forest | Cached ARM64 rules | 0.111 | 23.12 / 29.54 | 26.84 / 29.20 | 47.44 |
| Griffin | Original PE32 | 0.120 | 15.94 / 24.95 | 34.01 / 35.78 | 54.42 |
| Griffin | Cached ARM64 rules | 0.127 | 17.30 / 79.72 | 32.66 / 35.58 | 95.37 |

Time to pacer improved in Forest and regressed in Griffin. The median
difference inside the scheduler was under 0.15 ms in either save. With
one replay per arm per save and larger variation outside the scheduler,
these measurements cannot attribute the full engine-loop differences
to the scheduler change or support changing the default. The run order
was Forest PE32, Forest cached, Griffin cached, Griffin PE32. The report
pins the measured source base and probe inputs.
[Matched timings and state results](owner-count-cached-pacer-20261201.json)
[Raw trace and reproduction inputs](owner-count-cached-pacer-20261201-inputs.bin)

### Where the timing differed

Reanalysis of the retained four traces matched World ticks, scheduler
witnesses, creature maintenance call counts, animation call counts,
World queue caller and the 50 ms pacing target. It divided the existing
time-to-pacer sample into nonoverlapping intervals. The primary scheduler
has its own probe between the World tick marker and creature maintenance.
The later cadence scheduler marker covers the separate creature budget
pass at `0x52a780`.

Each pair contains 127 updates per arm. Values show original PE32
followed by cached ARM64 rules.

| Save | Primary scheduler median / p95 (ms) | Queue entry to pacer median / p95 (ms) | Time to pacer over 50 ms |
| --- | ---: | ---: | ---: |
| Forest | 0.260 / 2.423 → 0.111 / 0.570 | 43.43 / 86.30 → 19.65 / 22.93 | 71 → 1 |
| Griffin | 0.119 / 0.584 → 0.127 / 0.929 | 12.64 / 14.39 → 13.17 / 48.88 | 1 → 14 |

In Forest the median paired saving was 28.76 ms before pacer, including
24.19 ms between queue entry and pacer entry and 0.113 ms in the primary
scheduler. The cached arm also spent more time inside the pacer, where
the median rose from 0.01 to 26.84 ms.

The late Griffin burst added queue and maintenance delays. At tick
17375 the cached update took 79.72 ms to reach the pacer. Its queue-entry
interval accounted for 67.50 ms and its primary scheduler accounted for
0.14 ms. At tick 17378 creature maintenance and the queue-entry interval
accounted for 60.94 and 68.55 ms respectively of the 139.18 ms update.

The archived frame trace supplies coarse guest capture and acknowledgement
completion times for a subset of the same World ticks. A clock-range join
matched 65 Forest and 64 Griffin ticks across arms and excluded one
ambiguous frame. In Forest the median capture and publish-to-ACK-completion
times fell from 3 to 0 ms and 16 to 0 ms on the coarse clock. In Griffin
publish-to-ACK-completion p95 rose from 0 to 16 ms. ACK completion
accounts for only 6 ms at tick 17375. Queue entry to pacer also includes
later queue work, the remaining update and any main-loop message dispatch.
The traces have no queue-return marker or thread CPU samples for this
interval, so they localize the difference without distinguishing engine or
driver work from waiting and host descheduling.

[Per-tick attribution, timing checks and analysis source](owner-count-cached-pacer-attribution-20261202.json)

### Balanced crossover benchmark

The benchmark adapter alternates PE32 and cached scheduling within each
saved-game replay. After 64 eligible warm-up updates, each four-update block
uses ABBA or BAAB order. A second replay of the same save reverses the
assignment at every World tick. The two treatments each see the same 256
ticks, and each replay supplies two observations per treatment within each
block. This balances replay-wide timing offsets and limits the effect of
slow drift. Both routes use the same diagnostic adapter and ARM64 scorer.

The analyzer requires matching World ticks, owner state and RNG witnesses,
update mode and pacing target, and creature-maintenance and animation call
counts. It measures from the accepted update to the following pacer entry,
and separately reports the pacer call. The World probe adds queue entry,
publish, acknowledgement and completion on the same guest QPC clock. It
also adds engine thread CPU samples, which are quantized at 10 ms in these
Wine/FEX replays. The final scheduler trace flush is outside the comparison.

Run `python3 tools/compare-owner-scheduler-crossover.py PHASE_ZERO PHASE_ONE`
with the two session directories. The analysis reports medians and p95s
per treatment, the median balanced four-tick contrast, and its 95% interval
from resampling 16-tick sequences. These intervals describe the measured
replays. The analyzer reports differences in World payload size and also
summarizes whole blocks with equal payload sizes in both replays. The
primary comparison keeps every matched tick.

Each Apple M1 save pair matched all 256 scheduler and update witnesses.
Within each cell, PE32 is followed by cached ARM64 rules.

| Save | Time to pacer median / p95 (ms) | Inside pacer median / p95 (ms) | World queue median / p95 (ms) |
| --- | ---: | ---: | ---: |
| Forest | 27.81 / 54.60 → 28.09 / 53.08 | 22.14 / 28.20 → 21.85 / 28.19 | 13.89 / 27.04 → 13.86 / 27.39 |
| Griffin | 26.39 / 39.56 → 26.50 / 39.10 | 23.52 / 30.11 → 23.37 / 29.85 | 8.22 / 12.24 → 8.38 / 12.16 |

The paired contrast is cached minus PE32. Brackets show the 95% block
resampling interval for the median four-tick contrast.

| Save | Time to pacer (ms) | Through pacer return (ms) | Primary scheduler (ms) |
| --- | ---: | ---: | ---: |
| Forest | −0.441 [−0.675, −0.164] | 0.000 [−0.005, +0.003] | +0.006 [−0.009, +0.021] |
| Griffin | −0.028 [−0.689, +0.680] | +0.050 [−0.009, +0.073] | 0.000 [−0.015, +0.024] |

The earlier large timing differences did not recur in these balanced
comparisons. In Forest, the earlier arrival was absorbed by additional
pacer time. Both saves put the typical primary scheduler difference
within a few hundredths of a millisecond, with the interval spanning zero.
World payload sizes differed on 93 Forest ticks and 148 Griffin ticks.
Restricting the comparison to equal-size whole blocks gave median time-to-pacer
contrasts of −0.675 ms across 29 Forest blocks and −0.126 ms across 19
Griffin blocks. The cached scheduler remains opt-in.

The paired captures and exact diagnostic overlay are in the
[input bundle](owner-count-crossover-20261202-inputs.bin). Decode it
without expanding it to disk using
`python3 tools/compare-owner-scheduler-crossover.py --bundle research/runtime/owner-count-crossover-20261202-inputs.bin --save forest`
or use `--save griffin`.
[Distributions, CPU samples, and whole-replay display summaries](owner-count-crossover-20261202.json)
