# Navigation performance and scale validation

This harness measures cost and refuses missing workload coverage. It does not
establish that navigation succeeds at army scale. Use the
[settled active fixture](navigation-active-fixture.md) for twelve living actors
and two movers with repeated calibrated ground orders. The
[18-creature temple-floor route](#eighteen-creatures-and-two-movers-on-the-temple-floor)
uses the same ground points with a fixed startup warmup. The earlier
fourteen-actor checkpoint used combat and had a falling population.

## Reproduce

Use an owned task worktree and its built Qt host. Restore the original-created
checkpoint and companions as described in [navigation-active-fixture.md](navigation-active-fixture.md).
Run producers under the local storage policy and reserve 2 GiB for private live
sessions, or 1 GiB for bounded checks. Use fresh output/report names.

```sh
python3 tools/test-crowd-navigation.py --original-root /path/to/main \
  --output working/tests/navigation-controls \
  --report research/runtime/navigation-controls.json
python3 tools/benchmark-navigation.py --output working/tests/navigation-kernels \
  --report research/runtime/navigation-kernels.json
python3 tools/run-navigation-scale.py --main-root /path/to/main \
  --shell working/build/qt-shell/mnm-qt-shell \
  --seed-save working/checkpoint/navactive.sav \
  --fixture tests/fixtures/navigation-active-route.json \
  --output working/tests/navigation-matrix \
  --report research/runtime/navigation-matrix.json \
  --seconds 40 --repeats 2 --population 12 --group-size 2 --groups 1
```

The requested workload must match its calibrated fixture; larger demands need
a corresponding fixture/controller. Exit 0 means the requested performance budget
passed, 1 means collection/analysis failed, and 2 means complete measurements
failed a budget or coverage requirement. The runner prints each measured arm’s
advancing World updates per second and whether it met the policy minimum. Reports
separately expose collection
`success`, `performance_pass`, and always-false `large_scale_verified` /
`gameplay_success_verified`. Preserve failed runs. A successful retry does not
erase a startup failure or establish reliability.

The runner orders input-only control, original/spread/yield, then reverse-order
repeats, then input-only control. All arms explicitly pin both navigation options,
save bytes, executable/DLL, host binary, configuration, controller, template
configuration, source hashes and exact input sequence. Timing follows actual F11
markers in settled World state, not launch or load time. The controller drives
ordinary private X11 input only. Different checkpoints require a reviewed
controller with calibrated ground destinations. The supplied repeated-click/Stop
script exhausted its moving group and could not qualify sustained activity. The
current controller alternates two calibrated points without Stop, verifies all
save companions, and records a fixed input count. Measured-window movement and
fixed-population qualification are additional gates.

## Instrumentation boundary

`MNM_NAV_PERFORMANCE=1` is opt-in and requires full RTS controls. It composes with
the existing tick hook; the independent engine-cadence profiler is incompatible.
The No-CD hash is `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`.
Verified stores at `0046b45f` (accepted sequence) and `0046b496` (conditional World
counter) replay once. Synthetic independent-original thunks compare GPR, flags,
all 512 FX image bytes, x87, SSE/MXCSR and LastError. FNSAVE/FRSTOR plus explicit
SSE preservation follows the existing tick contract; local FEX's FXSAVE roundtrip
does not substitute for the independent-original comparison.

These two recovered store mappings remain owned by the existing
`NR.engine-cadence-observation` contract. This host diagnostic policy adds no
new original-function classification or recovered simulation behavior. A draft
duplicate mapping was removed when scoped accounting correctly required the
unavailable historical binary inventory; its absence grants no new original
mapping, original equivalence or whole-corpus validation.

Profiling allocates one 32768 x 96-byte buffer. It performs no per-tick allocation
or file write. Overflow, foreign thread, failed clocks, missing footer, malformed
records or invalid measurement markers fail closed. QPC measures navigation
C-body duration and the entire original-plus-owned mouse callback. These body
durations exclude the outer CPU-preservation thunk. GetThreadTimes over contiguous
20-update blocks includes that thunk, all original thread work, rendering/input
and observer cost. CPU clock quantization is reported; block p99 is not individual
simulation-update CPU p99. Wall intervals include original pacing. Timer-pair
calibration measures only two clock calls, not total observer cost.

`MNM_NAV_PERFORMANCE=control` requires navigation/yield off and installs neither
sequence nor tick hook. Two F11 input markers capture whole-thread CPU, elapsed
time and counter advancement. This estimates aggregate observer overhead but
retains the normal RTS bridge and two markers. F11 is consumed only in explicit
profiling sessions and configured F11 bindings refuse profiling. Public defaults
do not enable profiling or reserve F11.

## Budgets and coverage

[The authored policy](../../tests/fixtures/navigation-performance-policy.json)
sets navigation-body p99 <= 1 ms, mouse-callback p99 <= 2 ms, added mean engine
thread CPU <= 1 ms/update and mean accepted interval <= baseline x 1.02. Observer
controls have separate 2% cadence / 0.5 ms CPU limits. At least two controls must
also remain mutually consistent within those limits and meet the throughput
floor; drifting controls refuse cost attribution. Require >= 19 advancing
updates/sec, >= 500 accepted adjacent updates after 20 warmup updates, >= 10 mouse
callbacks, >= 100 ticks with the requested tracked cohort and >= 25% ticks with
active tracking. These are initial engineering limits, not demonstrated product
capacity or statistical significance.

Living population is sampled from bounded readable original actor slots every
20 accepted boundaries and at markers; unknown samples refuse coverage. Require
the minimum sampled population, not pool capacity or peak population. Tracking
counts are observations of pending orders, not evidence that actors are blocked
or successfully recovering. The current adapter tracks only the latest group;
requests for multiple simultaneously tracked groups refuse. A timing pass cannot
certify multi-group gameplay.

The optimized native and actual i386/FEX benchmark exercises 60 authored kernel
cases across populations 16/64/128/256, cohorts 2/8/16/32, open/overlapping/sparse/
rejected destinations and synthetic constant-cost providers. It checks provider
bounds and cross-architecture checksums, with 8 warmup plus 56 measured rounds.
Batches model all groups, unlike the current adapter. This is useful for algorithm
cost regression only: it excludes Wine, original path routing, real map geometry,
thread scheduling and the complete engine.

Before a scale-success claim, obtain stable original-created fixtures for the
population/cohort/concurrent-group matrix and open, crowded, narrow passage,
opposing traffic, unreachable-goal and command-burst scenarios. In addition to
the performance gate, require independently joined blocked-off / recovery-on
witnesses, arrivals, player-command interruption and no inappropriate yielding.
Neither cost measurements nor producer appends grant gameplay success.

## Observed limitations

The first matched live collection completed input-only, original and spread arms,
then refused yielding during load: the menu adapter retired and World markers /
trace completion were absent. Initial admission succeeded. Cause is unresolved;
it is retained as a startup failure, not assigned to navigation without proof.
The completed ~52-second windows observed 18.94 / 19.70 / 19.13 advancing Hz,
and ~49 / 48 / 48 ms engine-thread CPU per update. This baseline is already near
the nominal 50 ms interval. Spread recorded only two unchanged plans and its
cohort soon became inactive. Population fell to 12/13. The small C-body durations
therefore cannot support an active-navigation or army-scale pass.

The settled active fixture now supplies repeated movement and a stable sampled
population. A confirmed eligible blocked contact and gameplay recovery witnesses
remain pending. Existing original-goal calibration and recovery gates remain
necessary. Existing cost suspects
are actor capture before the five-tick throttle and continued capture after the
last tracked order retires. Measure a qualifying active workload before claiming
an optimization or widening tracked-group ownership.

The shorter yielding retry completed at 19.99 Hz with fourteen sampled living
actors, but only five tracked ticks (about 1% of its measured window), zero
provider calls and zero yield appends. It has fewer inputs than the matrix arms
and cannot substitute into that comparison. Current strict
[retained-capture analysis](navigation-scale-analysis02-20261125.json) refuses a pass.
Owner binding was subsequently hardened with an atomic compare/exchange; current
[bounded checks](navigation-scale-controls05-20261125.json) pass, while historical
capture hashes retain that native drift. No current live equivalence is inferred.

The quiet final [kernel smoke](navigation-kernel04-20261125.json) completed all
60 cases on each architecture with equal checksums. Worst observed batches were
1.19 ms native / 4.07 ms i386/FEX, exceeding the hypothetical 1 ms batch budget
in some cases. They model multiple groups using synthetic providers, so neither
number is the cost of one actual navigation tick. Earlier overlapping/failed
iterations remain retained; no stable tail-latency claim from 56 samples.

The next [same-session baseline diagnostic](navigation-baseline.md) adds optional
coarse CPU boundaries and repeated saved-input controls. Its capture succeeds
and active sampling passes observer budgets, but the before/after cadence ratio
of 1.02992 still fails the 1.02 repeatability limit. The largest inclusive spans
are World-queue-to-pacer and pacer-to-next-accepted-update work. These findings
guide narrower profiling; they grant no stable-baseline or navigation-scale pass.

[Version3 call-body diagnostics](navigation-call-bodies.md) qualify one twelve-
actor baseline block under the unchanged limits and separate queue, later caller,
pacer and post-pacer work. The pacer consumes 10–14 ms CPU per observed interval;
CPU outside it averages 34–37 ms and still includes rendering/input/observers.
Whole-thread CPU can hide added work that consumes pacing budget. Future scale
budgets need this separation alongside cadence and gameplay witnesses; no larger
population or navigation-arm performance pass is established by this probe.

### Timing the held-blocker fix (2026-11-26)

The four-arm hold comparison used staged binaries from `a28c5c3d2` on the
fixed 12-creature route. Both settings kept idle yielding and full controls
enabled. Each accepted arm verified the same save, Wine template settings,
host binary, staged game images and input script. The qualified route
requires all eight original group Moves.

| Pair | Hold off Hz | Hold on Hz | Added CPU outside pacer per World update | Mean update interval change |
| --- | ---: | ---: | ---: | ---: |
| On then off | 19.74 | 19.65 | +2.20 ms | +0.46% |
| Off then on | 20.00 | 20.00 | -0.87 ms | +0.00% |

The first pair missed the 1 ms outside-pacer CPU budget. The hold-off CPU means
differed by 1.64 ms per update. The 0.50 ms repeatability limit was exceeded.
The incremental hold timing comparison did not qualify for rollout.

The separate temple profile recorded the genuine held-blocker sidestep on
update 5 of the marker window. The navigation callback body took 0.781 ms on
that update. The original blocker walked to the side cell and settled before
the crocodile passed. The callback measurement includes all navigation work in
that call. This diagnostic used the input and gameplay observers and supplies
no isolated added-cost or army-scale timing claim.
[Matched timing and crossing analysis](held-blocker-timing-review-20261126.json)

### Eighteen creatures and a seven-crocodile group (2026-11-26)

Six ordinary in-game summons increased the settled campaign checkpoint from
12 to 18 living creatures. The original Save UI wrote `anavcrowd.sav` and
its two companions. The preparation controller expected `navcrowd.sav` and
reported a filename timeout. The next private restores verified all three
actual saved payloads and sampled 18 living creatures throughout both timed
runs. A double-click selected seven local crocodiles, and an ordinary team
binding kept the measured orders on those seven actors.

The two timed arms used staged binaries from `d1127378a`, identical save,
DLL, host, prefix configuration, controller and input sequence, and ordinary
idle yielding enabled. The controller alternated eight clicks between two
calibrated ground points. The admitted group orders differed even with the
same input sequence. At least one moving arrival was observed for each of the
seven creatures in both arms.

| Completed Move holds | World updates/s | Complete CPU spans | CPU outside pacer ms/update | Recorded group Moves | Moves with no legal spread |
| --- | ---: | ---: | ---: | ---: | ---: |
| Off | 16.20 | 888 | 32.62 | 6 of 8 | 3 of 6 |
| On | 17.29 | 927 | 35.02 | 7 of 8 | 1 of 7 |

Both fell below the 19 updates/s floor. The navigation callback p99 was
0.176/0.178 ms, within the 1 ms budget. Mouse callback p99 was 3.334/1.145 ms,
so the off arm also missed the 2 ms budget. The observed difference of 2.39 ms
outside the pacer includes different admitted work and cannot be attributed to
the hold toggle. Population and arrival were observed at this size. Sustained
matched cost, successful completion of all legs, higher populations and
concurrent-group coverage remain open.
[Retained larger-crowd analysis](held-blocker-passage-scale-review-20261126.json)

### Eighteen creatures and two movers on the temple floor

The [18-creature route](../../tests/fixtures/navigation-active-route-18.json)
uses the same campaign save as the hillside run and recalls the two zombies on
the temple floor. It binds all three save hashes, checks that 18 creatures are
sampled throughout the measurement, and requires eight ordinary group Moves
with the exact calibrated goals for both movers in the nominal 40-second workload.
The controller lets the
resumed World run for 20 seconds before the first marker. It then measures
every advancing World update from the first marker to the last against the
existing 19 updates/s minimum. The fixture's startup warmup is separate from
the timing analyzer's per-update warmup for callback and CPU distributions.

Restore `navigation.sav` and its two companions from the `seed` records of
the [retained 18-creature run](held-blocker-scale-profile-off-b-20261126.json)
using `coverage_evidence.Reader`. Verify the hashes against the route. Use the
same matrix command above with `--fixture tests/fixtures/navigation-active-route-18.json`
and `--population 18 --group-size 2 --groups 1`. The route measures one active
group. Seven active movers and the incremental cost of completed Move holds
require their own matched results.

| Run | Startup warmup | World updates/s | Accepted group Moves | 19 Hz route gate |
| --- | ---: | ---: | ---: | --- |
| Initial replay | 1 s | 18.31 | 8/8 | Fail |
| Warmup replay | 20 s | 9.52 | 4/8 | Fail |
| Warmup, CPUs 4–7 | 20 s | 15.96 | 6/8 | Fail |

The initial replay admitted all eight Moves. A passing live run must meet the
route and cadence gates in the same window.
Both RAM-backed attempts stopped during private session setup. The fast-core
run used `taskset -c 4-7` on this ARM host. Completed Move holds were off in
all measured runs. The independent timing and movement verdicts come from
the same untrimmed marker window.
[Retained captures and qualification](navigation-nineteen-review-20261126.json)

### Gameplay cadence with the production AI path

The lightweight saved-route benchmark uses ordinary idle yielding. Under full
RTS controls it also verifies the guarded campaign AI on ARM64 FEX. It keeps
the original 18-creature checkpoint,
two movers, eight scheduled Moves and the 20-second startup warmup. It times
the complete route with the session-relative advancing World counter and the
host monotonic clock. Route waits and ground confirmation take place inside
that measured window. In full-controls runs the guarded AI report must show
successful startup comparisons and use of the fast path during the session.

For each point, the controller sends ordinary pointer motion and waits for an
original World-return sample after the motion callback. The observed pick must
match the calibrated cell before the original right press is sent. Each leg
keeps the usual five-second wait. Fresh gameplay snapshots can extend the
active leg by up to three seconds while either creature is short of its
standing goal. A leg that exhausts that bound fails. The return
pick is on layer 3 and produces submitted standing goals on layer 4. The
completed crowd trace must show all eight orders in sequence, both exact
original goals for each order and both actors arriving. The verifier joins
plans and arrivals to the absolute original World ticks of the observed
picks, with a final original World sample taken before timing ends. The
gameplay trace checks sampled population throughout the measured window.

The first replay stopped before the menu with a DLL initialization failure.
The Region observer owned the same original mouse vtable entry the RTS controls
expected. The RTS adapter now accepts the exact exported `MenuWorldMouseV1`
entry from the staged menu module and calls it once. The observer forwards the
original Region callback with its existing argument, return and LastError
contract. Unknown vtable entries still refuse; the existing production staging
order loads the menu observer before the RTS controls.
[Startup refusal](navigation-production-first-20261127.json) ·
[Picker calibration](navigation-production-composed-20261127.json)

The calibrated run measured 957 advancing updates in 49.859 seconds
(19.194 updates/s), 18 living actors in 176 population samples and 122,753
fast AI rows with zero disagreements. Its completed raw trace shows all eight
original group orders and sixteen individual arrivals. The initial verifier
used session-relative ticks to filter the original Move trace and reported zero
orders. The guarded follow-up ended during staging when the workstation fell
below its 10 GiB floor.
[Calibration replay](navigation-production-calibrated-20261127.json) ·
[Storage interruption](navigation-production-verified-20261127.json)

With the corrected clock join, the fixed-wait replay passed at 20.007 updates/s.
Its matched repeat reached 18.895 updates/s, recorded all eight exact Moves and
arrived on seven legs. On leg four, slot 19 was still one tile short when the
next Move was sent. After adding the bounded arrival wait, the first replay
passed at 19.998 updates/s with eight exact Moves and eight group arrivals.
[Fixed-wait repeat](navigation-production-repeat-review-20261127.json) ·
[Arrival-gated replay](navigation-production-settled-20261127.json)

Use the same retained checkpoint and host as the temple-floor benchmark above.
Run the command in an owned checkout under the workstation storage guard.

```sh
python3 tools/test-crowd-navigation-live.py --main-root /path/to/main \
  --shell working/checkpoint/mnm-qt-shell --seed-save working/checkpoint/navigation.sav \
  --controller tools/navigation-scale-controller.py \
  --controller-fixture tests/fixtures/navigation-active-route-18.json \
  --arm yield --production-cadence --measure-seconds 40 --seconds 330 \
  --output working/tests/production-cadence \
  --report research/runtime/production-cadence.json
```

Exit 0 means the full window met both the Move and 19 updates/s requirements.
Exit 2 records a completed collection that missed either requirement.
Exit 1 reports an incomplete collection, including missing AI proof or an
unconfirmed ground pick. This benchmark measures end-to-end gameplay cadence
with light observers. The original/spread/yield timing matrix remains the
separate test for added engine-thread CPU and seven movers need their own
calibration and throughput result.

Two further fresh launches used the refreshed base with terrain validation
reuse, the same guarded AI, the same exact save and launcher inputs, and
arrival confirmation before each subsequent Move.

| Replay | Advancing updates | Elapsed seconds | Updates/s | Exact Moves | Group arrivals |
| --- | ---: | ---: | ---: | ---: | ---: |
| Initial | 986 | 49.578 | 19.888 | 8/8 | 8/8 |
| Repeat | 989 | 49.459 | 19.996 | 8/8 | 8/8 |

Each full-controls run sampled 18 living creatures throughout the window and
applied the guarded campaign AI with zero disagreements. These runs meet the
19 updates/s floor for the two-mover saved route under full controls.
[Matched inputs and results](navigation-production-repeat-review-current-20261127.json)

### Selection-only navigation defaults

The runs in this section use selection-only RTS controls with group destination
spreading and idle yielding enabled. The private benchmark pins completed Move
holds off. The guarded campaign AI acceleration requires full controls on
the supported ARM64/FEX path. This benchmark uses original terrain lighting
and skips native music and movies.

The cadence captures below precede the batched minimap terrain store
integration. The combined checkout rechecks the benchmark controls. The rates
describe their captured runtime and retained host artifact.

The selection-only fixture uses the saved group and the original `V` camera
key. It keeps the group selected for all eight Moves so a second group recall
cannot move the camera. Before the right press, two successive original World
returns must confirm the calibrated ground pick. Each actor may reach its
assigned cell at a different time during the leg. Slot 19 reached its first
goal before slot 20 and then resumed ordinary movement. The controller uses
fresh gameplay samples during the leg, and the completed trace independently
grades all eight original plans and their arrivals in the untrimmed window.
[Initial selection-control replay](navigation-closeout-default-b-20261127.json) ·
[Original picker calibration](navigation-closeout-calibration-20261127.json) ·
[First confirmed Move](navigation-closeout-selection-pair-b-20261127.json)

The first full selection-only window advanced 940 updates in 47.324 seconds
(19.863 updates/s). The eighth input saw ground in one World return and a
creature in the next. The right press used the creature pick, so the completed
trace recorded seven exact Moves and seven group arrivals. The route failed
even though it met the cadence floor. That observation prompted the two-return
ground check. In the fresh replay with that check, the return endpoint kept
alternating between ground and creature picks. The controller withheld the
second click and no cadence grade was produced. This route has no qualified
selection-only pass.
[Single-return replay](navigation-closeout-selection-pair-d-20261127.json)
· [Two-return replay](navigation-closeout-selection-pair-e-20261127.json)

Use the exact 18-creature checkpoint and the retained native host. Run from an
owned checkout under the workstation storage guard.

```sh
python3 tools/test-crowd-navigation-live.py --main-root /path/to/main \
  --shell working/checkpoint/mnm-qt-shell --seed-save working/checkpoint/navigation.sav \
  --controller tools/navigation-scale-controller.py \
  --controller-fixture tests/fixtures/navigation-active-route-18-selection.json \
  --arm yield --controls-mode selection --production-cadence \
  --measure-seconds 40 --seconds 240 --output working/tests/selection-cadence \
  --report research/runtime/selection-cadence.json
```

### Seven active movers

A separate replay selected crocodiles 6, 7, 9, 10, 12, 13 and 14 from the same
18-creature save. It ran with full controls, live allocation tracing, and
completed Move holds and navigation profiling disabled. Calibration found
two individually admissible points. The eight-input shuttle advanced 1,077
updates in 53.983 seconds (19.951 updates/s). Five inputs produced a group
plan, three matched the calibrated original goals with successful allocation,
and no order recorded all seven arrivals. Some endpoint allocations returned
`no_space`. This establishes cadence for the actual exploratory session.
Qualification of a sustained seven-mover workload remains open.
[Seven-mover replay and grading](navigation-closeout-seven-review-20261127.json)

### Holds-on profile of an 18-creature battle (2026-11-27)

The 18-creature temple-floor fixture ran with two active movers, full RTS
diagnostic controls, destination spreading, idle yield and completed Move
holds. The 50.068-second measurement recorded 922 advancing updates
(**18.415 updates/s**) against the 19 updates/s target. It recorded all eight
group Moves and both arrivals on each. The hold trace recorded 16 holds and
14 later command releases. The original media verified before and after the
normally closed run.
[Live profile and input receipts](busy-battle-detail-20261127.json).

| Engine span | Mean CPU ms/update |
| --- | ---: |
| Accepted update to first animation call | 2.90 |
| Animation to World queue entry | 2.42 |
| World queue call | 12.61 |
| World queue return to pacer | 8.55 |
| Pacer return to next accepted update | 0.21 |
| **Total outside the pacer** | **26.68** |

The table uses 901 complete update partitions after discarding the first 20.
Of those, 234 (26.0%) took over 51 ms, and the accepted-update interval p95 was
76.12 ms. The World queue and post-queue work accounted for 79% of the engine
CPU outside the pacer. The World queue also had the largest wall-time increase
between the on-time and late cohorts, at 12.21 ms per late update.

Inside the marked window the World walk and callbacks averaged 10.51 ms of
engine CPU. Packaging and checksums took 1.37 ms. The request-to-acknowledgment
CPU span averaged 0.08 ms. The two callback sample rates estimated 5.96 and
6.08 ms of elapsed time per World for terrain publishing. Each estimated
roughly 3,700 terrain callbacks per World. The next optimization target is
repeated source lookup and raster emission within that publishing interval.
Time those steps separately on the same route, then compare a batching or
reuse candidate against the current publisher with identical source bytes,
draw order and caller state.

The minimap call at `0x555990` averaged 3.03 ms engine CPU. The first
conditional interface group averaged 2.95 ms. Both are secondary targets.
Existing minimap terrain batching is active in the profile. Its remaining
preparation, lock and overlay costs need their own breakdown before selecting
a change. The navigation tick C-body p99 was 0.067 ms. This timing applies to the tick C body alone.

On the separate retained 18-creature hillside route with seven selected
movers, the holds-on capture recorded 17.295 updates/s and 35.02 ms mean
engine CPU outside the pacer. The same two broad rendering spans accounted
for about 79% of that CPU. The route admitted seven of eight attempted Moves
and recorded zero complete seven-mover arrivals. The two routes and host
builds differ. Use each for attribution within its own window.

[Stage and deadline analysis](busy-battle-attribution-20261127.json) includes
the exact host, route, probe and retained-input identities. The live capture
uses the retained checksum-index Qt host and the PE32 sources at `961710657`.
The combined decoder re-read the immutable v6 profile after the independent
v13 animation diagnostic landed. Timing applies to this instrumented route.
The two initial attempts stopped at the storage floor before gameplay.
The completed run cloned the stopped, already-updated private Wine prefix.
[First interruption](busy-battle-temple-18-20261127.json) ·
[Second interruption](busy-battle-temple-retry-20261127.json).

### Detailed post-queue costs in the 18-creature battle

A private ARM64/FEX No-CD replay reused the temple-floor save, eight-leg
ground Move route and retained Qt host. The clock window contained 833
advancing updates in 62.52 seconds. The detailed probe sampled each fourth
advancing tick and recovered 208 complete queue-return-to-pacer partitions.
The probe recorded its time on the engine thread using QPC and
`GetThreadTimes`. Original media verified before and after the replay.
[Measured spans and raw traces](post-queue-profile-detail-20261127.json).

| Top-level span | Mean engine CPU | Mean elapsed |
| --- | ---: | ---: |
| Queue return to pacer | 13.03 ms | 22.33 ms |
| Scene surface and overlay cleanup | 2.84 ms | 4.09 ms |
| Finish main scene method | 0.10 ms | 0.24 ms |
| Scene caller follow-up | 9.81 ms | 17.30 ms |
| Remaining message dispatch | 0.29 ms | 0.51 ms |
| Message drain to pacer | Below CPU resolution | 0.19 ms |

The detailed updates averaged 13.03 ms of coarse engine CPU after the queue.
The other 624 updates averaged 11.12 ms in that same coarse span. The empty
clock pair averaged 0.13 ms elapsed. These differences include probe cost
and workload variation. CPU stamps are quantized, so compare means over
the sample window. There were only 17 detailed intervals at or below
51 ms, which fell short of the 20-sample minimum for a late-cohort contrast.

#### Surface and overlay cleanup

| Component | Mean engine CPU | Mean elapsed |
| --- | ---: | ---: |
| Surface Unlock at `0x4fd5a7` and its immediate continuation | 2.26 ms | 2.78 ms |
| Overlay dispatch loop | 0.24 ms | 0.42 ms |
| Clip bounds | 0.05 ms | 0.14 ms |
| Other setup and bookkeeping | 0.29 ms | 0.76 ms |

The alternate queue route entered its surface lock before the queue, so that
lock belongs to an earlier engine span. The primary post-queue lock and the
`0x594508` helper had no sampled calls. The cleanup Unlock and the minimap's
main Unlock both load the surface interface from the wrapper at `0x6a49e0`
and dispatch through slot `+0x80`. The timing spans together contained
4.90 ms of measured engine CPU. These caller markers leave the provider's
inner work unresolved.

#### First interface group

| Scoped call | Mean engine CPU | Mean elapsed |
| --- | ---: | ---: |
| Virtual call at `0x46ed96` through the gameplay object at `+0x100b3` | 2.40 ms | 3.16 ms |
| `0x4d69e0` | 1.11 ms | 1.43 ms |
| `0x4d9770` | 0.19 ms | 0.31 ms |
| `0x463d70` | 0.10 ms | 0.46 ms |
| `0x4de860` | 0.05 ms | 0.21 ms |
| `0x4d3680` and the two `0x463cb0` getter spans | Below CPU resolution | 0.43 ms |
| Branches and other work between calls | 0.24 ms | 0.78 ms |

The whole group averaged 4.09 ms CPU. The two largest calls account for
about 86% of that measured mean. The `0x463d70`, `0x4d9770`, and
`0x4de860` surface wrappers selected the immediate keyed copy at `0x58c140`,
measuring 0.10, 0.14, and 0.05 ms CPU inside their enclosing calls. The
retained profile labels those markers `defer`. Its `register` markers identify
the actual enqueue at `0x58d5b0` and had zero calls. The immediate opaque
branches also had zero calls. The conditional
`0x4dca40` and `0x4de1c0` calls were also unobserved. The resolved identity
and inner work of the expensive virtual call are still open.
[Retained call-target review](control-limit-copy-route-review-20261129.json).

#### Minimap and remaining caller work

| Minimap component | Mean engine CPU | Mean elapsed |
| --- | ---: | ---: |
| Main-surface Unlock and return | 2.64 ms | 3.06 ms |
| Camera, terrain and camera overlays | 1.25 ms | 2.75 ms |
| Final composition | 0.72 ms | 1.22 ms |
| Main-surface lock | 0.10 ms | 0.21 ms |
| Initial layout | 0.05 ms | 0.09 ms |
| Creature markers, marker-state clear, other marker loop | Below CPU resolution | 0.34 ms |
| Other work between markers | 0.14 ms | 0.43 ms |

The minimap call averaged 4.90 ms CPU. The camera phase includes the 1.06 ms
terrain wrapper and 0.19 ms of camera overlays after terrain returns. Inside
terrain, the ordered provider submission span averaged 0.29 ms CPU, color
and fog source copy 0.19 ms, plan generation 0.14 ms, auxiliary lock
0.14 ms and scratch release 0.05 ms. Auxiliary Unlock and return averaged
0.20 ms elapsed with CPU below resolution. The terrain-only remainder
averaged 0.24 ms CPU. The provider submission marker covers the call path.
The probe did not log the provider's outcome.

Composition's first draw route covered 0.43 ms CPU, with 0.10 and 0.14 ms
at its two clip calls. The unconditional interface and tooltip calls,
the following conditional interface call, and the deferred-copy drain
measured 0.07, 0.09, 0.11 and 0.14 ms elapsed. The adjacent interface and
late overlay branches were unobserved. The retained analysis includes
invocation counts and all measured boundaries.

The sampler source, exact PE32 diagnostic patch, build manifests, traces
and analyzer are retained with the report. The first private launch refused
initialization. The successful diagnostic moved the terrain marker from
the shared callee to its four original camera call sites.
[First launch](post-queue-profile-refusal-20261127.json) ·
[Warmed prefix inputs](post-queue-profile-prefix-20261127.json).

### Shared main-surface Unlock

The scene cleanup call at `0x4fd5a7` and the minimap call at `0x555ded`
both reached the same 800×600 RGB565 surface object through
`MnmDraw.dll+0x16040` (`live_ns_unlock`). A symbolized rebuild matched the
staged provider byte-for-byte. The original code and both calls stayed in
place. The holds-on 18-creature route advanced 1,003 times in 62.36 seconds
and contributed 251 complete wrapper samples at each site.

| Stage | Scene cleanup | Minimap |
| --- | ---: | ---: |
| Full wrapper mean engine CPU | 2.07 ms | 2.19 ms |
| Native provider and borrow release, median elapsed | 0.045 ms | 0.034 ms |
| Native provider and borrow release, mean elapsed | 0.210 ms | 0.262 ms |
| Snapshot copy, median elapsed | 0.218 ms | 0.219 ms |
| Dirty-mask preparation, median elapsed | 0.495 ms | 0.509 ms |
| Dirty-region scan, median elapsed | 0.258 ms | 0.277 ms |
| Full command session mean engine CPU | 1.27 ms | 1.71 ms |
| Pixels within emitted regions per call | 600 | 13,999 |

Engine CPU was sampled with a quantized thread clock. The native provider
span recorded no CPU increment in this window. The elapsed measurements
include descheduling and clock overhead. The mask scan and command
publication are inside the command session.

The existing bridge expands a 120,000-byte private bitmap into 960,000
byte flags per sparse update. The prototype copies the packed bitmap,
reads the two dirty bits for each RGB565 pixel and keeps the existing
rectangle planner and wire format. It also copies each packed RGB565
color row in one operation. On eight captured surface inputs the bitmap
route produced the same ordered regions and dirty pixel flags. It
matched the baseline on another 5,187 synthetic layouts and masks.
The independent row-copy test checked every emitted color and flag
byte on those captured regions and a synthetic odd-width payload.

| Isolated PE32 test under Wine/FEX | Scene cleanup | Minimap |
| --- | ---: | ---: |
| Mask preparation and scan, existing → packed | 0.378 → 0.220 ms | 0.385 → 0.253 ms |
| Payload packing, existing → row copy | 0.0045 → 0.0015 ms | 0.123 → 0.018 ms |

Each entry is the median of per-fixture median times over ten paired
rounds. Seven captured inputs had pending writes and one had no
changes. The isolated benchmarks exclude surface ownership, publication
and queue waits. Their results establish the local savings on matching
inputs.

The live comparison alternated both paths in four-invocation blocks
within the same warm replay. The 62.22-second window advanced 1,128
times and captured 141 samples per caller and path. Both paths passed
the same recorded surface scopes and emitted region counts and areas
with the same distributions.

| Live combined prototype | Scene cleanup | Minimap |
| --- | ---: | ---: |
| Full mean engine CPU, existing → prototype | 2.27 → 0.99 ms | 2.13 → 1.70 ms |
| Full median elapsed, existing → prototype | 2.14 → 1.64 ms | 2.41 → 1.54 ms |
| Mask preparation median elapsed, existing → packed | 0.329 → 0.029 ms | 0.265 → 0.028 ms |

The two sampled calls saved 1.70 ms in summed mean engine CPU. These timings
apply to the instrumented, interleaved replay on ARM64/FEX. The experiment
measured the two callbacks and did not measure an all-prototype frame rate.
The saved fixtures cover the observed dirty input domains. The run used the
diagnostic window-close path, so the retained World report records terminal
cancellation after all accepted work returned. Production adoption needs a
versioned packed lease contract and the supported rendering and shutdown
controls.
[Timing, samples, build identities and prototypes](main-surface-unlock-20261127.json).

#### Production packed-mask path

The render bridge negotiates `NativeDrawCpuLeaseBitmapV1` at load time.
Resident Unlock consumes that bitmap directly, with a fallback to
expanded masks on older providers. Bulk color-row copies retain the
existing MASKED_UPDATE payload and order. See the
[lease contract](native-cpu-lease-coherence.md#packed-dirty-flags-at-unlock).

The production PE32 same-input benchmarks compared the current shared
planner and row packing with their earlier implementations. Mask
preparation and scanning fell from 0.485 to 0.288 ms for cleanup and
0.498 to 0.292 ms for the minimap. Minimap payload packing fell from
0.113 to 0.034 ms. The tests matched the rectangle order, flags and
identical payload bytes. The production DLLs also completed a fresh
saved-battle replay with 1,144 advancing updates in the measurement
window. The benchmark measures components and the live run exercises
the production path. Both runs use the isolated ARM64/FEX setup.
[Production controls and original replay](main-surface-unlock-production-20261127.json).
The shortened replay on the newer launcher and RTS baseline loaded
byte-identical production renderer and DirectDraw DLLs and completed
the original 18-actor window. Both replays used the diagnostic window
close. [Combined-tree witness](main-surface-unlock-production-combined-20261127.json).

[Current byte-identical rebuild and sanitizer checks](main-surface-unlock-production-current-20261127.json).

### End-to-end engine-loop baseline

This capture rebuilt the Release Qt host and staged the PE32 adapters at
`3a543ac54`. It reused the 18-creature temple save, two
active movers, full RTS diagnostic controls, idle yield and completed
Move holds. The ARM64/FEX replay advanced 1,236 times in
62.09 seconds at 19.91
updates/s. The tables use the same 1,215 complete accepted-to-accepted
partitions after dropping the first 20.
[Traces and reproduction inputs](engine-loop-baseline-20261127.json).

| Stage | Mean engine CPU (ms) | Mean elapsed (ms) |
| --- | ---: | ---: |
| Early update to first animation call | 2.18 | 2.69 |
| Animation and scene setup to World queue | 1.51 | 2.96 |
| World queue call | 8.89 | 14.16 |
| Post-queue rendering and messages | 5.37 | 6.35 |
| Pacer call | 22.92 | 23.81 |
| Pacer return to next accepted update | 0.18 | 0.27 |
| Accepted update to next accepted update | 41.05 | 50.23 |

Outside the pacer, the engine thread used 18.12 ms
CPU across 26.43 ms elapsed on average.
The full interval median was 50.00 ms and
p95 was 50.68 ms. 23 of
1,215 intervals exceeded 51 ms.

The pacer accounted for about 56% of engine-thread CPU. The World
queue and post-queue work used about 79% of the CPU outside pacing.
In the 23 intervals over 51 ms, the World queue averaged 10.96 ms
more elapsed time than in the other intervals. The pacer averaged
14.07 ms less elapsed time in that cohort. These are descriptive
differences within the marked window.

#### Inside the World queue

| Stage | Mean engine CPU (ms) | Mean elapsed (ms) |
| --- | ---: | ---: |
| Entry setup | 0.08 | 0.08 |
| World traversal and callbacks | 7.38 | 7.64 |
| Batch packaging and checksums | 0.88 | 1.01 |
| Request to ACK | 0.12 | 4.88 |
| ACK to queue probe completion | 0.35 | 0.41 |
| Outer queue boundary remainder | 0.07 | 0.13 |

#### After the World queue

| Stage | Mean engine CPU (ms) | Mean elapsed (ms) |
| --- | ---: | ---: |
| Scene surface and overlay cleanup | 1.14 | 1.22 |
| Finish scene method | 0.06 | 0.12 |
| Interface follow-up | 4.03 | 4.78 |
| Remaining message dispatch | 0.12 | 0.19 |
| Message drain to pacer | 0.02 | 0.05 |

#### Inside interface follow-up

| Stage | Mean engine CPU (ms) | Mean elapsed (ms) |
| --- | ---: | ---: |
| DC and initial setup | 0.01 | 0.05 |
| First conditional interface group | 1.89 | 2.03 |
| Conditional `0x4d84b0` | 0.04 | 0.11 |
| Interface call `0x4da460` | 0.03 | 0.05 |
| Minimap | 1.94 | 2.27 |
| Conditional `0x4dac90` | 0.02 | 0.10 |
| Tooltip | 0.06 | 0.06 |
| Overlay and copy setup | 0.02 | 0.04 |
| Deferred copy drain | 0.02 | 0.07 |

The queue table subdivides the queue-call row. The two post-queue tables
subdivide the post-queue and interface-follow-up rows. Engine CPU is
thread-local and quantized. Elapsed time includes waiting and descheduling.
Host-worker activity can overlap the engine spans. The trace retains
the interleaved callback sampling cohorts and clock overhead context.
These are inclusive instrumented timings on this workload. Early
update and animation spans include adjacent work and do not isolate
individual simulation or animation functions.

### Engine-loop timing and transfer baseline (2026-11-30)

The pinned No-CD Celtic Forest save on `f63eaeb0c` used
independent resident World delivery, cached terrain planning, direct terrain,
lighting V2 and shared-light minimap composition under ARM64/FEX, Xvfb and
llvmpipe with four renderer threads. The same 347 complete engine updates
in a 27.96-second settled window support the timing and traffic tables.
Each path exchanged data once per interval. The joins matched both the
original tick and the PE32 performance clock.
[Result](engine-loop-transfers-20261130.json) ·
[Traces, instrumentation and replay](engine-loop-transfer-inputs-20261130.bin).

| Engine-thread span | Mean CPU (ms) | Mean elapsed (ms) |
| --- | ---: | ---: |
| Early update to animation | 0.09 | 0.32 |
| Animation and setup to World queue | 3.20 | 7.41 |
| World queue call | 5.01 | 66.03 |
| World return to pacing | 4.78 | 6.48 |
| Pacer | 0.06 | 0.15 |
| Pacer return to next update | 0.12 | 0.19 |
| Full accepted-to-accepted interval | 13.26 | 80.59 |

The game advanced at 12.41 updates/s. Median elapsed was 79.52 ms and
p95 was 103.22 ms. Inside the 66.03 ms World queue span, traversal
averaged 3.95 ms, packing and checksumming averaged 0.18 ms and
request-to-ACK wait averaged 61.07 ms. The ACK records ownership of
accepted input. GPU completion and presentation have separate lifetimes.
The lighting call averaged 2.15 ms and minimap publication to reply took
1.23 ms. These nested observations overlap the spans in the table.

| Path | PE32 → native / update | Native → PE32 / update | Both ways at measured rate |
| --- | ---: | ---: | ---: |
| World | 166.92 kB | 80 B | 2.072 MB/s |
| Terrain planner | 12.13 kB | 47.23 kB | 0.737 MB/s |
| Shared published light | 76.80 kB | 0 B | 0.953 MB/s |
| Lighting V2 | 67.99 kB | 276 B | 0.847 MB/s |
| Minimap | 16.24 kB | 51.53 kB | 0.841 MB/s |
| Total of measured paths | **340.09 kB** | **99.12 kB** | **5.45 MB/s** |

The directions averaged 4.22 MB/s out and 1.23 MB/s back. At 20
updates/s with the same workload and payload, that would be 6.80 MB/s
out and 1.98 MB/s back.

The census counts used shared-memory payloads. World includes producer
stream chunks, descriptors and 80-byte acknowledgements. The terrain
reply uses 1,476 rows of 32 bytes each. Shared light counts the
76,800-byte sample plane once per publication. Lighting uses encoded
V2 bodies. Minimap counts used request and reply fields and eight bytes
per returned store. Minimap and terrain account for nearly all measured
inbound bytes. The window contained no terrain ring revision.

HUD/control, menu, input, audio, operating-system and GPU traffic and
startup asset transfers are outside the byte total. The November 29
transfer census omitted the lighting worker and dedicated minimap packets.
The November 27 timing baseline used an 18-creature temple route.
Closing the private window cancelled a single resident import after the
measured window. All measured World acknowledgements completed and their
generations preceded the last completed import. These are measurements
from one instrumented software-renderer session.

### World delivery timing and native import backpressure (2026-11-30)

The instrumented Celtic Forest rerun at `d18a87550` joined 57 accepted engine
updates to the same World generations over 27.35 seconds.
The engine advanced at 2.08 updates/s with 479.80 ms
mean and 614.56 ms p95 elapsed per update. PE32 sent a mean of 164.93 kB
per World across source, descriptors and closing records. The reply
carried 80 B. Native owned World delivery, cached terrain planning, direct
terrain and lighting V2 remained active. The host ran ARM64/FEX, Xvfb
and four-thread llvmpipe.

| Request-to-ACK stage | Mean ms | p95 ms |
| --- | ---: | ---: |
| Wait for the capture owner to release the preceding World | 0.00 | 0.00 |
| Wait for an outstanding World to be imported | 443.56 | 582.58 |
| Eligible request to native pickup | 0.45 | 2.76 |
| Copy and checksum source and descriptor bytes | 0.07 | 0.23 |
| Decode owned source records | 0.79 | 1.68 |
| Prepare and validate ownership | 0.25 | 0.82 |
| Encode and publish the ACK | 0.00 | 0.02 |
| ACK publication to PE32 observation | 0.78 | 2.49 |
| **Request publication to PE32 ACK observation** | 445.90 | 584.43 |

World delivery allows two outstanding generations. The native capture owner
stops picking up requests when both are outstanding. The native render-command
consumer returns a slot on an ordered World import. The slot wait exceeded
1 ms on 57 of 57 updates and accounted for 99.5% of
mean ACK time. Pickup through native ACK publication averaged
1.11 ms.

During the slot wait, the older World spent 0.01 ms
on average queued for the render owner, 47.89 ms
inside native World consumption and 395.66 ms
between consumption returning and the render-command import. These are the
overlapping portions on the waiting PE32 generation's critical path. The
render-command interval can include command transport, earlier FIFO work and
render-owner scheduling. The PE32 scene adapter queues the World's command
during ACK handling, before publishing the closing records that allow native
consumption. Capture points for command-ring publication and ordered command
execution would split that interval.

Ordered request, ACK and PE32 return observations constrained the two clocks.
Placing the offset at the midpoint leaves at most 202.1 μs of
cross-clock alignment uncertainty. Native consumption is render-owner wall
time through `consumeResident`. GPU completion and presentation are outside
the measured ACK. The first timed-start attempt reached the trace warm-up
during its window and was excluded. The rerun began after
128 imports. Its 2.08 Hz software-rendered cadence fell below the broader
live runner’s update-count threshold. The joined traces establish the path
under this load. The earlier transfer baseline ran at 12.41 Hz. Measuring
the same split at that cadence or on a hardware renderer requires another
capture.
[Timing result](world-delivery-timing-20261130.json) ·
[Trace and replay](world-delivery-timing-inputs-20261130.bin).

### Bounded World command catch-up (2026-11-30)

Set `MNM_WORLD_COMMAND_CATCHUP=1` on the native player to select this policy.
When a rendered World is waiting for its ordered import, the active render
owner can service up to two extra FIFO polls in that turn. Each poll retains
its command and byte caps. The owner starts another poll only when the prior
poll advanced the command stream, pending work is available and less than
2 ms has elapsed since command polling began. The time check runs between
non-preemptible polls. The ordinary presentation and control stages follow.

The same instrumented host and PE32 DLL, built from `dfd059dd3` with the
recorded profiling overlay, ran two settled Celtic Forest windows
on ARM64/FEX, Xvfb and four-thread llvmpipe. The control joined
225 updates at 8.07/s.
Catch-up joined 379 at 13.57/s
and issued 4,733 extra FIFO polls across its
whole capture. Each measured World imported in order, using the two outstanding
slots and the 80-byte ownership ACK.

| Stage | Statistic | Control (ms) | Catch-up (ms) |
| --- | --- | ---: | ---: |
| PE32 enqueue to shared-ring publication | mean | 0.20 | 0.08 |
| Render-owner waits after World rendering during the slot stall | mean | 19.84 | 7.35 |
| World request to ACK | p95 | 240.61 | 68.67 |
| End-to-end engine update | p95 | 265.93 | 90.71 |
| Import to first observed Qt swap | p95 | 273.67 | 122.35 |

The Qt swap statistic uses the last ten seconds of each joined window, where
the bounded GUI trace covers every selected import. It measures Qt's observed
swap event. The control had a mean of
63.6
commands ahead of the World at decode. Of the mean
83.10 ms
blocked after native World consumption, the render owner spent
55.52 ms
polling commands and
19.84 ms
between turns. The command clocks associate the PE32 queue and shared-ring
publication with native decode and import by sequence and generation.

This is one sequential software-rendered pair. Native World consumption also
varied between the two arms. Repeated or interleaved runs on the standard
renderer are needed to establish the size of the scheduler effect and broad
launch readiness.
[Paired result](world-command-catchup-20261130.json) ·
[Replay and profiler inputs](world-command-catchup-inputs-20261130.bin).
