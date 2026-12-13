# Checked ARM64 enemy task selection

On the pinned resident Linux ARM64 No-CD launch with full RTS controls, start in shadow mode.

```sh
MNM_RTS_CONTROLS=1 MNM_ENEMY_TASK_SELECTION=1 MNM_OWNER_SELECTOR_NATIVE=shadow ./run-native.sh
```

Set `MNM_OWNER_SELECTOR_NATIVE=1` to use matching worker decisions. The
default `0` leaves the worker off. The existing PE32 selector also needs
its own opt-in. This experiment does not change the public primary scorer
default or the separate owner count scheduler.

The original owner driver calls the count selector at `0x4284e0` for
current, split and merge proposals. The [three guarded sites](grouped-enemy-task-selection-pe32.md)
share the same C++17 worker. At slice entry it chooses the first or resumed
slot, initial preparation, root debit and action. Each exhausted evaluator
produces a yield, advance or finish decision. Each eligible offer supplies
the raw score, bias, incumbent, weight, tie count, flags and any required
strategic draw. The worker compares the binary64 biased value before storing
binary32, checks the exact-one filter and decides whether to save. A slot
is an index into the current evaluator bank. The wire carries no engine pointers.

PE32 still runs a reference calculation on every step. It owns the source
iterators, previous-task checks, evaluator callbacks, RNG consumption,
persistent cursor, save callback, installation and execution. Shadow
keeps the local result. Apply copies a complete matching worker reply
before publishing chooser fields or invoking save. A refusal keeps the
local result for that step. Transport failure, an 8 ms timeout, changed
request or mismatch stops further exchanges. The local decision is ready
without repeating the slice or consuming more entropy. The V1 channel
`owner-selector-v1.bin` ends with five little-endian counters for shadow
matches, applications, refusals, failures and mismatches. This verification
stage still pays for both computations and a synchronous exchange per step.

## Headless validation on 2026-12-12

The [isolated comparison](owner-selector-native-3-20261212.json) checked
the local selector against the supplied original with synthetic evaluator
callbacks. The direct fixture covered 4,096 cases and 30,889 calls. The
grouped fixture covered 2,048 cases and 10,775 calls, including 2,301
forwards. Original media verification passed before and after. The first
[build](owner-selector-native-20261212.json) included C declarations in the
assembly unit. A [second attempt](owner-selector-native-2-20261212.json)
lost trace bytes because the recorder failed to account for the write
syscall's return register. The corrected recorder checks a single whole-row write.

The [worker replay](owner-selector-stream-combined-20261212.json) ran 193,756
steps in each mode. Both matched 121,120 decisions including 29,745
rankings. The 72,636 refused steps had a nonfinite offer or incumbent
in the stress fixtures. Neither mode recorded a disagreement or transport
failure in this replay. The Linux file API peers use a 500 ms test deadline.
Separate controls inject timeout and disagreement, reject stale or mismatched
staging, and check thread ownership. The synthetic PE32 adapter passed 882 checks.

Replay the [retained stream](owner-selector-stream-verified-20261212.gz) on ARM64
with fresh output paths.

```sh
python3 -B tools/replay-owner-selector.py \
  --comparison research/runtime/owner-selector-native-3-20261212.json \
  --traces research/runtime/owner-selector-stream-verified-20261212.gz \
  --report research/runtime/owner-selector-stream-NEW.json
```

To regenerate the input, run `tools/test-owner-selector.py --original-root
/path/to/installation-checkout --output working/selector-NEW --report
research/runtime/owner-selector-NEW.json` with Python 3 and supply the
new report and trace directory to the replay. The earlier applicability
catalog had an unavailable historical payload. Targeted inspection of both
original fixtures found source drift, so these comparisons reran from the
verified executable. No prior result was relabeled.

## Campaign measurement

The baseline enables the local count adapter and leaves its ARM64 worker
off. Shadow and apply use the same adapter, native primary scorer, campaign
save and companion files. Each starts with a new save store on the same
private accelerated Apple M1 display. The campaign loads the save from
Main, runs the World, then exits through the battle and Realm menus.
The timing window includes all comparable advancing updates during the run.

The profiler matches World ticks across all three runs. It requires equal
update state words 7–10, animation, scheduler, maintenance and queue event
counts, and the scheduler state words 15–18 at entry and return. The clock
starts at accepted World update entry and ends at the next pacer entry
on the engine thread. Time spent inside that pacer is separate. Scheduler
time is the sum of its calls in that update. Each paired difference is
computed before taking the median or p95.

The channel counts whole-session steps across slice starts, exhausted
evaluators and ranked offers. The adapter counts admitted selector calls,
forwards, candidates, calls saving at least once and completed sweeps.
These counters cannot attribute a given rank or saved choice to an installer
call. An equal tick and scheduler state also cannot prove identical candidate
streams. The profile measures the cost of checked selection in this session.
It cannot isolate transport from scheduling noise or qualify removal of the
PE32 reference by itself.

### Live observation on 2026-12-12

The [campaign profile](owner-selector-campaign-20261212.json) uses build
`nocd-40209ca7` at revision `256b5858e`. The three launches ran in order
of shadow, apply and local, with a requested 12 second World dwell. All
returned from the Realm and quit normally on the same virtual display.
The primary scorer ran in apply mode throughout. Earlier attempts hit a
free-space guard during Wine setup, missing OCR command, interrupted Realm
presentation and a startup timeout during host memory pressure. The
[retained inputs](owner-selector-campaign-20261212-inputs.bin) include the
excluded launch records, seed, driver, configuration, session manifests,
channel snapshots and raw cadence traces. Only the completed trio is timed.

| Mode | Admitted calls | Forwarded | Candidates | Worker steps | Advancing updates |
| --- | ---: | ---: | ---: | ---: | ---: |
| Local | 592 | 300 | 418 | 0 | 287 |
| Shadow | 594 | 301 | 419 | 17,847 matched | 288 |
| Apply | 614 | 311 | 429 | 18,427 applied | 298 |

Both workers reported zero refusals, failures and disagreements at the
production 8 ms deadline. Forwarded calls went to the original selector
before worker admission. The following durations are in milliseconds,
shown as median / p95 over the **287 matched ticks** from 17,215 to 17,501.
The whole-session counts above include different end ticks.

| Mode | Update to pacer | Inside pacer | Scheduler |
| --- | ---: | ---: | ---: |
| Local | 27.117 / 71.602 | 22.727 / 31.807 | 0.0229 / 0.7607 |
| Shadow | 33.934 / 71.819 | 15.834 / 28.843 | 0.0189 / 1.5420 |
| Apply | 25.579 / 52.886 | 24.199 / 31.364 | 0.0189 / 0.7421 |

Paired update-to-pacer differences against local were +5.440 / +40.657 ms
for shadow and −1.343 / +19.441 ms for apply. With one run per mode and
variable machine load, these measurements establish no reliable speedup.

Each admitted call starts at most one slice and each candidate can trigger
at most one ranking. At least 18,427 − 614 − 429 = **17,384** apply requests
therefore handled evaluator exhaustion (94.3%). Rankings accounted for at
most 2.33%. The next performance experiment should reduce synchronous
exchanges at those evaluator boundaries and retain comparison for offers.
The current counters give no branch-specific proof to retire local ranking.

Replay the measurements with the retained SQLite payload available.

```sh
python3 -B tools/profile-owner-selector.py research/runtime/owner-selector-campaign-20261212-inputs.bin
python3 -B tests/test-owner-selector-profile.py
```
