# ARM64 enemy task selection

On the pinned resident Linux ARM64 No-CD launch with full RTS controls, start in shadow mode.

```sh
MNM_RTS_CONTROLS=1 MNM_ENEMY_TASK_SELECTION=1 MNM_OWNER_SELECTOR_NATIVE=shadow ./run-native.sh
```

Choose the worker mode with `MNM_OWNER_SELECTOR_NATIVE`.

| Value | Slice entry and evaluator exhaustion | Offer ranking |
| --- | --- | --- |
| `0` (default) | Local | Local |
| `shadow` | Compare and keep local | Compare and keep local |
| `1` | Apply matching worker reply | Apply matching worker reply |
| `transitions` | Use native transition with structural checks | Apply matching worker reply |
| `ranking` | Use native transition with structural checks | Native finite ranking with PE32 draw service |
| `sweep` | Native per-owner continuation and terminal checkpoints | Native chooser state with PE32 draw service |
| `sweep6` | Same continuation with kind 6 evaluation, previous-task filter and search continuations | Native chooser and draw for combined offers, filtered skip without draw, sweep behavior elsewhere |

The existing PE32 selector also needs its own opt-in. This experiment does not change the public primary scorer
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

PE32 runs a reference calculation on every step in shadow and checked
apply. Outside combined kind 6 proposals it owns the source
iterators, previous-task checks, evaluator callbacks, RNG consumption,
cursor storage for fallback, save callback, installation and execution. Shadow
keeps the local result. Apply copies a complete matching worker reply
before publishing chooser fields or invoking save. A refusal keeps the
local result for that step. Transport failure, an 8 ms timeout, changed
request or mismatch stops further exchanges. Fallback uses a local decision for the current step
without repeating the slice or consuming more entropy.

## Combined kind 6 evaluation and ranking

```sh
MNM_RTS_CONTROLS=1 MNM_ENEMY_TASK_SELECTION=1 MNM_OWNER_SELECTOR_NATIVE=sweep6 ./run-native.sh
```

Use this mode with stock kind 6 callbacks. The launcher rejects simultaneous
standalone kind 6 profiling or replacement, preparation, target probes and
candidate hooks. The mode retains the sweep rules below.

Before calling Next at `0x431ce0`, the selector checks the primary bank,
stock slot, ordinary singleton source, fresh prepared target and existing
feature storage. When an active previous task is present (`previous && !previous[0x15]`),
PE32 supplies typed filter inputs (`MnmPreviousFilter`: weighted flag, previous
score, improvement threshold and, when `previous < 1` with positive lifetime,
the original `replacement_progress_below_limit` flag) alongside the typed World,
model, remaining grant and strategic random state. No address crosses the channel.

The [combined worker](../../tools/owner-sweep-kind6-worker.cpp) runs the
[same evaluator and search continuation](../../tools/owner_kind6_evaluation.hpp)
as the standalone kind 6 worker. For proposals it stages a complete
positive-budget candidate, evaluates the previous-task filter, and either
returns `SELECTOR_FILTERED` (committing the candidate without ranking, planner
change or extra RNG draw), ranks the score with the owner's incumbent and takes
any requested draw from the post-evaluation random state, or declines cleanly
(`SWEEP_LOCAL`) when progress is unknown or the candidate does not finish.
When stock Next enters a resumed search at `0x431f69` or a short initial search
(`expansions <= 32`) at `0x4320ab` during an admitted `sweep6` slot, the guest
routes the logical search checkpoint over the same channel (`SELECTOR_KIND6_SEARCH`)
without mutating planner state. Partial-probe completion in one transaction,
preparation, installation and execution remain outside this transaction.

The [V8 channel](../../protocols/include/mnm/owner_selector_v8.h) (1,318,928 bytes)
retains the [V7](../../protocols/include/mnm/owner_selector_v7.h) prefix and adds
`MnmPreviousFilter`, a dedicated 24 ms `kind6_deadline` (keeping 8 ms for ordinary
selector steps), separate `kind6_proposal` and `kind6_search` timing buckets,
`filtered` / `initial_applied` / `resumed_applied` / `search_declined` counters,
and search state/reply payloads. Inspect a closed V4 through V8 channel with:

```sh
python3 -B tools/profile-owner-selector.py --channel /path/to/session/owner-selector-v8.bin
```

### V8 headless and live Apple M1 validation on 2026-12-13

The V8 [six-mode replay](sweep-kind6-v8-stream-20261213.json) used the fresh
[isolated i386 comparison](sweep-kind6-v8-verified-20261213.json) (4,096 direct
and 2,048 grouped cases) and its [paired traces](sweep-kind6-v8-stream-20261213.gz).
All 193,756 steps in each mode matched the reference or took the expected local
refusal with zero failures or disagreements. The expanded
[synthetic V8/V2 comparison](../../tests/owner-selector-kind6.h) checked 6
completed proposals (5 native draws), 2 previous-task filtered proposals
(weighted and failed-progress vetoes with candidate commit and unchanged planner),
4 declined proposals (owner mismatch, short grant, nonfinite bias and unknown
progress) with fallback/retry, 1 short-grant initial search yield, 2 multi-slice
resumed searches reaching target byte-identical to the standalone V2 worker, and
2 search refusals (initial completion and invalid checkpoint). All 882 synthetic
PE32 adapter checks and all 18 selector/profiler unit tests passed, and all seven
prior retained campaign profiles reproduced identically.

The V8 [live Apple M1 campaign observation](sweep-kind6-v8-campaign-20261213.json)
(bundled in [sweep-kind6-v8-campaign-20261213-inputs.bin](sweep-kind6-v8-campaign-20261213-inputs.bin))
ran `shadow`, `sweep6` and `local` (`0`) on one private `Apple M1 (G13G B1)`
virtual display with the retained `navigation` seed (12 s dwell each, 2,927
originals verified before and after, clean Realm exit and normal Quit). All
**181 common advancing World ticks** (17,215–17,395) matched identically across
all three arms with zero mismatches:

| Mode | Admitted calls | Candidates | Requests | Kind 6 native work | Stop / fallback |
| --- | ---: | ---: | ---: | --- | --- |
| Local | 506 | 367 | 0 | 0 | none |
| Shadow | 376 | 285 | 632 (`11,452` matched) | 0 | none |
| V8 `sweep6` | 396 | 295 | 1,245 (`11,219` applied) | 2 proposals (2 draws, mean 4.95 ms / peak 5.28 ms), 14 initial + 43 resumed searches (4 declined, mean 1.70 ms / peak 9.92 ms) | `begin` 8.237 ms (`published_after_deadline`) at seq 1,245 under host load (~9–12); 869 clean local steps after stop |

Paired timings over the **181 matched ticks** (median / p95 in ms):

| Mode | Update to pacer | Inside pacer | Scheduler |
| --- | ---: | ---: | ---: |
| Local | 33.609 / 88.619 | 15.906 / 30.196 | 0.0222 / 1.9264 |
| Shadow | 101.964 / 201.372 | 0.0116 / 0.0770 | 0.0267 / 2.4258 |
| V8 `sweep6` | 77.070 / 159.753 | 0.0085 / 4.9714 | 0.0253 / 2.4911 |

A separate pre-batch Apple M1 smoke run of `sweep6` alone ran uninterrupted
(`stop: null`, 2,192 requests, 5 completed kind 6 proposals with 3 draws and
peak 10.53 ms, 27 initial + 71 resumed searches with peak 1.96 ms, zero
mismatches). Because the paired batch ran under high concurrent host load and
observed a `begin` deadline fallback and zero live filtered kind 6 proposals,
no speedup, uninterrupted multi-arm throughput or default activation is claimed.

### V7 headless validation on 2026-12-13

A completed proposal uses one exchange. Separate candidate and selector
workers need two, or three when ranking requires a draw. A declined attempt
costs an extra request over stock Next. The 1,171,328-byte mapping includes
the regional graph and model. Live admission frequency, capture cost and
the 8 ms deadline need a campaign check before drawing performance conclusions.

The [six-mode replay](sweep-kind6-stream-20261213.json) used the
[verified comparison](sweep-kind6-verified-20261213.json) and its
[paired traces](sweep-kind6-stream-20261213.gz). All 193,756 steps in
each mode matched the reference or took the expected local refusal.
The stream contains no kind 6 snapshots. The separate
[synthetic comparison](../../tests/owner-selector-kind6.h) used a
three-actor, eight-region request supplied as wire data. It compared all four proposals with the standalone V2
worker and local ranking calculation, including a losing offer, a winning
offer, a weighted decision and disabled save. The guest checked the full
proposal excluding timing, the RNG after three ranking draws across those
four cases, the ranking fields and the single request per completion.
Owner mismatch, an insufficient grant and nonfinite bias all declined
before an ordinary fallback offer and successful retry.

## Native owner sweeps

```sh
MNM_RTS_CONTROLS=1 MNM_ENEMY_TASK_SELECTION=1 MNM_OWNER_SELECTOR_NATIVE=sweep ./run-native.sh
```

The [portable planner](../../reconstruction/creature-ai/owner_sweep.hpp)
controls admitted count-selector slices at the current, split and merge
call sites. The World runs the callback loop. Its requests identify one
of eight owners and an evaluator slot. The native planner carries the
cursor, incumbent, tie count, weight and winner across a yield.

* On reset, begin a fresh sweep with the supplied incumbent and clear the
  accumulated weight. A resumed call must match the yielded owner, bank
  size, slot and chooser fields. First contact or an external change
  imports the World snapshot. The saved flag covers one call only.
* The worker returns a start command and a table for exhausted evaluators.
  The guest follows intermediate visits locally. When the table indicates
  yield or finish, it sends that exhaustion and remaining grant to the
  worker to checkpoint the owner before returning to the engine.
* The worker ranks from its stored incumbent. An offer cannot set its own
  best, tie count or weight. The guest checks a separate mirror before
  publishing any result. Unsupported scores take the local path. The next
  callback synchronizes the result of that local decision. Only a matching
  pending offer can consume the single draw supplied by PE32.
* A stopped exchange falls back at the current step. PE32 already has the
  completed effects and reuses any draw taken for that step. The controller
  does not replace proposal construction, the previous-task filter, engine
  callbacks, installation or execution.

Modes through `sweep` use the [V6 channel](../../protocols/include/mnm/owner_selector_v6.h).
Its 3,432 bytes retain the V5 timing prefix and append a guest mirror,
worker checkpoint, disposition and five guest counters. The winner is a
slot, or 256 when no winner belongs to the bank. No pointer crosses the
channel. After shutdown, inspect `sweeps` and the timing history.

```sh
python3 -B tools/profile-owner-selector.py --channel /path/to/session/owner-selector-v6.bin
```

### Headless comparison on 2026-12-13

The [isolated i386 comparisons](owner-sweep-comparison-20261213.json)
covered 4,096 direct and 2,048 grouped cases. The trace records the initial
winner, owner and incumbent in unused BEGIN fields. The [five-mode replay](owner-sweep-stream-20261213.json)
checked each admitted step against the paired trace. The native worker
and Linux guest peer used an extended 500 ms deadline for the stream.

| Sweep result | Direct | Grouped | Total |
| --- | ---: | ---: | ---: |
| Finished | 4,096 | 1,599 | 5,695 |
| Yielded and resumed | 26,793 | 6,875 | 33,668 |
| Admitted slices | 30,889 | 8,474 | 39,363 |

All five modes handled 193,756 steps without disagreement or transport
failure. Of these, 121,120 were accepted. The 72,636 nonfinite offers
used the retained PE32 answer in the replay. Sweep mode completed all
resumes without importing a changed owner. Separate controls interleaved
two owners, changed a suspended incumbent, rejected a wrong owner during
a slice and forced fallback after a draw.

Sweep mode used 193,388 exchanges, versus 155,560 in ranking mode.
The 37,828 additional exchanges confirmed terminal exhaustion. Another
14,184 exhaustion steps used the local table. This is a request count.
No live campaign timing, speedup or additional replacement is claimed.

Replay the [retained stream](owner-sweep-stream-20261213.gz) on this revision.

```sh
python3 -B tools/replay-owner-selector.py \
  --comparison research/runtime/owner-sweep-comparison-20261213.json \
  --traces research/runtime/owner-sweep-stream-20261213.gz \
  --report research/runtime/owner-sweep-recheck.json
```

## V5 channel diagnostics

The profiler also reads retained channels using [V5](../../protocols/include/mnm/owner_selector_v5.h).
After shutdown, inspect the closed channel in the session directory.

```sh
python3 -B tools/profile-owner-selector.py --channel /path/to/session/owner-selector-v5.bin
```

For a deadline, first check `stop`, then `history.deadline_outcome` and
the last row in `history.exchanges`. Receipt and publication intervals are
milliseconds from the guest's request start. The worker samples receipt
after acquiring the request, then brackets its reply store with two
timestamps. Guest poll times come from the existing deadline checks.
`first_poll_ms` includes notification time. A large gap from
`previous_poll_ms` to `last_poll_ms` can indicate a delayed guest check.

| Outcome | What the timestamps support |
| --- | --- |
| `published_before_deadline` | The worker published before expiry. The guest missed the reply within its budget. |
| `published_after_deadline` | Publication was at or beyond expiry. Check receipt and processing time to distinguish late pickup from time spent handling the request. |
| `overlap` | The publication interval spans the deadline. |
| `unknown` | Missing worker stamps, too few anchors or conflicting clock evidence prevent attribution. |

The 3,360-byte channel retains the [V4](../../protocols/include/mnm/owner_selector_v4.h)
field offsets and adds sixteen 64-byte records indexed by request sequence.
Cached exhaustion decisions consume no records. Guest and worker write
separate words. Only a matching worker sequence written after the final
timestamp admits a worker sample. A stopped worker can leave it missing.
The guest does no cross-clock arithmetic and never waits for this stamp.

The decoder estimates the offset between guest QPC and worker
`CLOCK_MONOTONIC`. It assumes both clocks run at their declared rates with
a stable offset over the retained history. For each completed exchange,
guest start precedes worker receipt and the worker's pre-publication
sample precedes guest acknowledgment. A separate QPC read after the
guest acquires the reply supplies that upper bound. The last poll alone
would be too early. The decoder intersects these constraints with one
guest tick of slack and requires at least two anchors to classify a stop.
This bounds publication under the clock assumptions. It cannot establish
why a thread ran late or measure the cost of instrumentation in Wine.

### V5 headless validation on 2026-12-13

The [replay and delay controls](owner-selector-clock-20261213.json)
used the production worker and guest exchange with Linux stand-ins for
Win32 calls. Each mode processed 193,756 retained steps with the extended
500 ms replay deadline. Each had 121,120 accepted steps, 72,636 expected
refusals, no failures or mismatches and 16 usable clock anchors at close.

Two independent controls forced an 8 ms stop on request 25 after ring
reuse. Holding the guest after notification delayed the first poll until
25.081 ms. Publication fell within 0.001909–0.011740 ms. Holding the
worker through guest fallback put publication within 8.265754–8.277334 ms.
Both counted one subsequent local decision. The report retains both raw
channels. All seven older campaign profiles reproduced their counters
and timings. No original campaign has run under V5 in this validation.
Neither earlier V3 nor V4 stops can be attributed retroactively.
Run this historical command on `5d7a7a94d`, before the trace format change.

```sh
python3 -B tools/replay-owner-selector.py \
  --comparison research/runtime/owner-selector-rank-comparison-20261213.json \
  --traces research/runtime/owner-selector-stream-verified-20261212.gz \
  --report research/runtime/owner-selector-clock-recheck.json
```

## V4 channel diagnostics

The profiler also decodes retained V4 channels. V5 preserves the following
guest stop and aggregate timing fields.

```sh
python3 -B tools/profile-owner-selector.py --channel /path/to/session/owner-selector-v4.bin
```

The same diagnostics appear under each worker's counters in a V4 campaign
profile. A null `stop` means the guest recorded no terminal fault. An
unsupported offer can still fall back for one step without closing the
channel. A worker that never opened has no timing configuration. The
decoder rejects that file.

When the channel stops, read `stop.reason` and `stop.event` first.
For example, a deadline at `begin` concerns slice entry. A deadline at
`resolve` concerns a follow-up after the guest drew a strategic word.
`draw_already_taken` tracks that V4 ranking handshake, including a zero
draw. The guest reuses the draw if the local calculation calls for one.
`local_after_stop` counts later selection steps on the same World thread
that bypassed the stopped worker. It excludes the triggering step.

| Observation | Interpretation |
| --- | --- |
| `before_send` | The sequence is the last issued request. No new exchange started for this event. |
| `sent` | The guest published that sequence, even if notifying the worker failed. |
| `batch` | The guest read an exhaustion decision from the current table without a new exchange. |
| `wake_seek`, `wake_write`, `wake_short` | Notification failed. The first two include the Win32 error. |
| `start_clock`, `wait_clock`, `deadline` | Initial clock failure, polling clock failure or elapsed time at least the deadline. |
| `stale_header`, `reply_header`, `draw_header`, `changed_input` | The channel or request failed validation before sending, after replying or across a draw. |
| `batch_context`, `batch_missing` | The guest rejected a stale table context or a missing table for a new slice. |
| `rank_context`, `draw_shape`, `rank_shape`, `transition_shape` | An offer or reply failed structural validation. |
| `sequence_limit`, `disagreement` | The session exhausted its request allowance or a checked decision differed. |

The guest checks elapsed time **before** accepting a reply. It snapshots
`reply_at_stop` on the failure path. A larger `final_reply` shows subsequent
publication. Equal values cannot establish when the worker replied.
A deadline observation alone cannot distinguish host scheduling delay,
notification latency or worker processing time.

V4 adds 116 bytes to the V3 layout. The guest writes frequency and deadline
in counter ticks at byte 2,220. From 2,228 it keeps four groups of sample
count, peak and low/high total ticks, in event order. Timings cover the
initial guest clock read through the poll that observed the matching
sequence, including notification. They include refused and subsequently
rejected replies. A batch lookup makes no exchange. The decoder reports
means and peaks in milliseconds. At 2,292 the guest preserves ten words
describing the first stop and one counter for later local steps. The stop
time is unavailable for unsent requests, failed notifications, clock
errors and table lookups. The worker never writes this suffix.

### Diagnostic validation on 2026-12-13

The [headless replay](owner-selector-diagnostics-20261213.json) checked
193,756 logical steps in each of four modes using the retained i386 traces.
Ranking timed 39,363 slice starts, 102,381 offers and 13,816 follow-ups.
All 52,012 exhausted transitions used the table. No mode stopped.
The Linux peer used a 500 ms test deadline. Separate controlled cases used
an 8 ms boundary across clock wrap and distinguished an already visible
reply from a later publication. Other controls covered clock and wake
failures, altered input, stale batches, checked disagreement and fallback
after a draw. These cases use the production guest code with simulated
Win32 calls. They do not establish live reliability.

The previous V3 failure remains unresolved. Five retained campaign
profiles reproduced their prior counters and timings, including that
failure. The archive-wide applicability check reported a database hash
mismatch. The replay used individually verified SQLite payloads.
No new original-game run or live promotion is claimed.

## V3 native offer ranking

The [V3 channel](../../protocols/include/mnm/owner_selector_v3.h)
`owner-selector-v3.bin` is 2,220 bytes. It retains the V2 prefix and adds
three little-endian words at offset 2,208. These describe whether the
final save uses weighted callback ordering, the number of draw follow-ups
and the number of native ranks accepted. Request numbers count both
round trips. Logical decision counters count a completed offer once.

Mode 4 sends the raw offer with a zero draw field. The worker checks the
domain and computes the exact-one filter, biased comparison, weight or tie
update and need for entropy. A complete reply can be applied immediately.
If the worker requests entropy, the engine thread draws once. The worker
accepts only the next request for that same offer with a 31-bit draw. It
uses its pending comparison to decide whether to save and update the
incumbent. No request contains a pointer or a callback.

A refusal uses the PE32 calculation for that offer. A malformed final
reply, stale sequence or timeout stops the channel. If the draw already
happened, fallback reuses it even if its value is zero. The adapter
publishes chooser state and runs any save callback just once. A weighted
save observes the old incumbent before the post-callback comparison.
A maximum-score save observes the new incumbent. The guest checks the
reply's structure without recalculating the rank. A plausible but wrong
choice or draw request can escape these checks. Only the checked modes
or an external reference can establish agreement.

## V2 evaluator batches

At slice entry the C++ worker publishes both exhaustion outcomes for each
remaining evaluator. The adapter uses the signed budget **after** the
callback to select the nonpositive or positive column. It checks the
originating request, evaluator count and expected slot before reading the
entry. A yield or finish ends the batch. A resumed slice gets a fresh one.
Offers still need individual exchanges because scores and draws arrive
during the visit. A stale table or a differing decision stops worker use.

The 2,208-byte [V2 channel](../../protocols/include/mnm/owner_selector_v2.h)
`owner-selector-v2.bin` uses little-endian fields. Request and reply count
synchronous exchanges. The five counters at byte 128 count logical matches,
applications, refusals, failures and mismatches. Byte 148 starts the batched
lookup count, offer request count and originating slice request. At byte
160 the 256 pairs of four-byte entries encode a 16-bit next slot (including
256 for finish), action and preparation flag. V1 captures remain readable
by the profiler. New launches use V6. The profiler still accepts V2 through V5.

## V1 headless validation on 2026-12-12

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

## V2 replay on 2026-12-12

The [batched replay](owner-selector-batch-stream-20261212.json) used the
same retained stream and command above with a fresh report path. Each mode
needed 141,744 exchanges for 193,756 steps. The 52,012 table lookups saved
26.84% of exchanges. All 102,381 offers still crossed the channel, including
72,636 nonfinite refusals. Both modes agreed on 121,120 decisions without
a mismatch or transport failure. The earlier test driver omitted its `--batch` argument
when starting the guest. The dedicated batch controls first ran in the
corrected transition suite below. This checks the new transport on retained inputs. The
original comparison belongs to the earlier fixture. Archive verification
reported a catalog hash mismatch during applicability planning, so the
affected SQLite payloads were verified individually and the changed
worker and campaign paths were exercised again.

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

The V1 [campaign profile](owner-selector-campaign-20261212.json) uses build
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
most 2.33%. This concentration motivated the V2 batch. The V1 counters
give no branch-specific proof to retire local ranking.

Replay the measurements with the retained SQLite payload available.

```sh
python3 -B tools/profile-owner-selector.py research/runtime/owner-selector-campaign-20261212-inputs.bin
python3 -B tests/test-owner-selector-profile.py
```

### V2 live observation on 2026-12-12

The [V2 campaign](owner-selector-batch-campaign-20261212.json) used the
planner changes on base `d84711011` with the same save and requested
12 second dwell. Shadow, apply and local each returned through the Realm
and quit normally. All 2,927 original files verified before and after.
The [retained inputs](owner-selector-batch-campaign-20261212-inputs.bin)
include the driver, seed, configurations, manifests, channels and traces.
The timing applies to the recorded host binary, before the concurrent
Forest rendering integration.

| Mode | Admitted calls | Forwarded | Candidates | Checked steps | Batched | Offers | Round trips | Updates |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Local | 459 | 233 | 328 | 0 | 0 | 0 | 0 | 222 |
| Shadow | 604 | 306 | 424 | 18,137 | 17,142 | 391 | 995 | 293 |
| Apply | 616 | 312 | 430 | 18,485 | 17,472 | 397 | 1,013 | 299 |

Both modes avoided **94.5%** of the exchanges required by one request per
step on their respective streams. Apply sent 616 starts and 397 offers.
No mode reported a refusal, failure or mismatch at the 8 ms deadline.
The timing comparison uses all **222 matched advancing ticks** from
17,215 through 17,436. Durations are median / p95 in milliseconds.

| Mode | Update to pacer | Inside pacer | Scheduler |
| --- | ---: | ---: | ---: |
| Local | 79.512 / 127.811 | 0.0098 / 1.3593 | 0.0334 / 1.5100 |
| Shadow | 23.263 / 36.542 | 26.6565 / 34.4527 | 0.0190 / 0.8703 |
| Apply | 35.882 / 75.552 | 14.0332 / 25.9217 | 0.0200 / 1.4430 |

Paired update-to-pacer differences against local were −55.307 / −24.657 ms
for shadow and −43.879 / +5.434 ms for apply. The local run advanced fewer
ticks and spent very little time in the pacer. With one launch per mode,
variable host load and no simultaneous V1 control, elapsed time cannot
establish a speedup from batching. Verification remains enabled for every
step. Neither the counters nor the timing prove downstream task installation.

```sh
python3 -B tools/profile-owner-selector.py research/runtime/owner-selector-batch-campaign-20261212-inputs.bin
```


## Native transition authority, 2026-12-12

V2 mode 3 (`transitions`) asks the worker first. On success the PE32
[dispatcher](../../runtime/rts-controls/owner_selector_step.h) returns
before computing the local debit, yield decision or next slot. For a
batched exhaustion it selects the column from the actual remaining grant.
The guest still validates the session and batch identity, legal actions,
bank bounds, forward progress, debit and preparation flags. It never
dereferences the finish sentinel. A malformed transition or failed
exchange disables further requests. A refusal falls back for that step.
PE32 computes the current transition once on fallback. It retains every
callback, cursor write, RNG draw, winner publication and installation.
Offer ranking still requires exact comparison.

Structural checks cannot catch a legal but incorrect choice such as an
early yield. The new control injects that choice and requires the guest to
honor it. Other controls force a stale batch, nonadvancing visit, invalid
entry, refusal, timeout and ranking disagreement. The launcher now passes
the test arguments to the guest for every mode.

The [new isolated comparison](owner-selector-transition-comparison-20261212.json)
reproduced the retained direct and grouped trace hashes in 4,096 and 2,048
cases. The [three-mode replay](owner-selector-transition-stream-20261212.json)
compares each transition **after** dispatch against the captured reference.
Each mode processed 193,756 steps, with 39,363 starts, 52,012 batched
exhaustions, 29,745 accepted rankings and 72,636 refused nonfinite offers.
All 91,375 transitions agreed. There were zero transport failures or
disagreements. These file-backed peers used the 500 ms test deadline.
The applicability planner encountered an archive hash mismatch. The
individual input hashes were checked through SQLite and the affected
comparisons rerun. No earlier execution is promoted.

```sh
python3 -B tests/test-owner-selector.py
python3 -B tests/test-owner-selector-profile.py
python3 -B tools/replay-owner-selector.py \
  --comparison research/runtime/owner-selector-transition-comparison-20261212.json \
  --traces research/runtime/owner-selector-stream-verified-20261212.gz \
  --report research/runtime/owner-selector-transition-stream-NEW.json
```

### Native transitions in a live campaign

The [campaign profile](owner-selector-transition-campaign-20261212.json)
covers the selector changes with the resident host built on `3d84bb4ad`.
The checkout advanced to `73a08605b` for storage tooling before the measured
runs. All pinned sources matched. The [inputs](owner-selector-transition-campaign-20261212-inputs.bin)
include the driver, seed, configurations, manifests, raw cadence and selector
channels. Two earlier startup attempts lacked the checkout's input catalog
and installation manifest respectively. They reached no gameplay and are
excluded. All 2,927 original files verified before and after the campaign.

The three measured launches loaded the same save in shadow, transitions
and local order, ran with the same primary scorer and a requested 12 second
World dwell, then exited through the Realm normally. The production deadline
was 8 ms. Counts cover the entire session.

| Mode | Admitted calls | Forwarded | Candidates | Table lookups | Offers sent | Exchanges | Updates |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Local | 636 | 322 | 440 | 0 | 0 | 0 | 309 |
| Shadow | 602 | 305 | 423 | 17,087 | 390 | 992 | 292 |
| Transitions | 626 | 317 | 435 | 17,747 | 402 | 1,028 | 304 |

Shadow matched 18,079 decisions. Native authority covered 626 starts and
17,747 exhausted evaluators. PE32 still verified all 402 rankings. Neither
worker reported a refusal, failure or mismatch. In transitions mode the
mismatch counter applies to rankings. No independent PE32 comparison ran
for the 18,373 native transitions. The 317 forwarded calls stayed with the
original selector.

All **292 common advancing ticks**, 17,215 through 17,506, passed the workload
checks above. Each cell shows median / p95 in milliseconds.

| Mode | Update to pacer | Inside pacer | Scheduler |
| --- | ---: | ---: | ---: |
| Local | 25.6924 / 39.1440 | 24.1546 / 31.9327 | 0.0231 / 1.2113 |
| Shadow | 27.1071 / 62.8084 | 22.6991 / 31.8286 | 0.0259 / 0.6501 |
| Transitions | 28.6397 / 73.7228 | 21.1667 / 30.2029 | 0.0178 / 0.9982 |

Paired differences in time to pacer against local were +1.660 / +21.058 ms
for shadow and +4.161 / +44.106 ms for transitions. This run showed longer
time to pacer with the worker. A single launch per mode under variable load
cannot isolate the cause or establish a repeatable performance effect.
Installer delivery, unverified ranking and general mission parity remain open.

```sh
python3 -B tools/profile-owner-selector.py research/runtime/owner-selector-transition-campaign-20261212-inputs.bin
```

## Native ranking validation, 2026-12-13

The [direct and grouped comparison](owner-selector-rank-comparison-20261213.json)
reran 4,096 direct and 2,048 grouped i386 fixture cases. Both traces had
the same SHA-256 as the retained comparison. The applicability planner
reported an archive hash mismatch. The input and report payloads were
checked individually through SQLite. Both affected scenarios were selected
for fresh execution.

The [four-mode replay](owner-selector-rank-stream-20261213.json) checked
193,756 logical steps per mode. It compared final native results against
the captured PE32 reference **after** dispatch. For ranking mode, the
guest withheld each draw until the worker requested it. The test checked
the number consumed on each admitted offer, the weighted save flag and
all result words. Nonfinite stress inputs checked refusal without a draw
and retained the captured local result. The peer deadline was 500 ms.

| Mode | Transitions | Finite ranks | Refusals | Draw follow-ups | Exchanges |
| --- | ---: | ---: | ---: | ---: | ---: |
| Shadow | 91,375 | 29,745 | 72,636 | 0 | 141,744 |
| Checked apply | 91,375 | 29,745 | 72,636 | 0 | 141,744 |
| Transitions | 91,375 | 29,745 | 72,636 | 0 | 141,744 |
| Ranking | 91,375 | 29,745 | 72,636 | 13,816 | 155,560 |

There were no failures or mismatches. The earlier modes send an offer
after the PE32 reference has determined whether to draw. Ranking mode
uses an extra exchange for each requested draw. The controls include a
structurally valid alternative decision, an invalid rank, refusal,
a stale or changed follow-up, a weighted boundary that rounds to one
on spill, and failed writes after zero and nonzero draws.

```sh
python3 -B tests/test-owner-selector.py
python3 -B tests/test-owner-selector-profile.py
python3 -B tools/replay-owner-selector.py \
  --comparison research/runtime/owner-selector-rank-comparison-20261213.json \
  --traces research/runtime/owner-selector-stream-verified-20261212.gz \
  --report research/runtime/owner-selector-rank-stream-NEW.json
```

### Live ranking observations

Each comparison used the same navigation save, primary scorer, private
1440 × 1000 Apple M1 display and 12-second World dwell across its three
launches. The channel deadline stayed at 8 ms per exchange. Mode order was
shadow, ranking, local. Counts cover the session. Timings below use only
common advancing World ticks and the following pacer on the same engine
thread. Each cell gives the median and p95 in milliseconds.

In the [first comparison](owner-selector-rank-fallback-campaign-20261213.json)
on base `e37804372`, shadow matched 18,717 decisions including 401 offers.
Ranking applied 6,072 transitions and 160 offers with 116 draw follow-ups.
The channel recorded one failure and stopped. Its final snapshot contained
a slice start with request and reply 476. The snapshot cannot establish
when that reply arrived or which check failed. The local selector continued
through normal exit. The [first inputs](owner-selector-rank-fallback-campaign-20261213-inputs.bin)
preserve that failure. These timings include the fallback.

| Mode | Ticks 17215–17506 | World to pacer | Inside pacer | Scheduler |
| --- | ---: | ---: | ---: | ---: |
| Local | 292 | 25.702 / 54.242 | 24.076 / 34.763 | 0.021 / 0.783 |
| Shadow | 292 | 19.135 / 34.829 | 30.813 / 36.134 | 0.017 / 0.512 |
| Ranking with fallback | 292 | 24.635 / 52.870 | 25.294 / 33.363 | 0.019 / 0.554 |

The [repeat](owner-selector-rank-campaign-20261213.json) used a rebuilt
host on base `4d9d95eae` following the Forest read-ahead integration.
The campaign fixture's dwell limit changed from 60 to 120 seconds.
Both comparisons used 12 seconds. Shadow matched 19,297 decisions including
411 offers. Ranking applied 17,119 transitions (16,537 from batches)
and 380 offers, including 318 draw requests. Both modes finished with
zero recorded refusals, mismatches or failures. All six launches quit
normally. Original manifest checks verified 2,927 files before and after
each comparison.

| Mode | Ticks 17215–17496 | World to pacer | Inside pacer | Scheduler |
| --- | ---: | ---: | ---: | ---: |
| Local | 282 | 24.340 / 46.897 | 25.461 / 33.670 | 0.020 / 0.584 |
| Shadow | 282 | 23.531 / 43.311 | 26.267 / 35.437 | 0.019 / 0.558 |
| Ranking | 282 | 23.751 / 54.474 | 26.202 / 33.877 | 0.020 / 0.731 |

The paired ranking minus local time to pacer had median −0.686 ms and
p95 +18.406 ms. Local, shadow and ranking provided 318, 313 and 282
advancing updates respectively. With one save, different session lengths
and a higher ranking p95, the result does not establish a speedup.
Native ranking skips the local reference. Its counters establish application
and channel health within this run only. They cannot confirm semantic
equivalence, task installation or command delivery.

Replay the [repeat inputs](owner-selector-rank-campaign-20261213-inputs.bin)
and the earlier observation with the same profiler.

```sh
python3 -B tools/profile-owner-selector.py research/runtime/owner-selector-rank-campaign-20261213-inputs.bin
python3 -B tools/profile-owner-selector.py research/runtime/owner-selector-rank-fallback-campaign-20261213-inputs.bin
```

## Sustained V4 campaigns on 2026-12-13

Two saves ran for 90 seconds each in local, shadow and ranking modes on
`da0db751a`. Shadow kept the PE32 decision and checked the worker.
Ranking used the worker result without evaluating a local reference.
The counts below cover the whole session, including entry and exit.
Across the two saves, shadow matched 254,669 decisions. Ranking applied
253,642 decisions, including 5,465 offer rankings. No channel recorded
a refusal, mismatch or failure at the production 8 ms deadline.

After an OpenGL and XTest smoke check, each trio used one private KWin
1440 × 1000 output with rootful Xwayland, disposable settings and desktop
portal backends disabled. All six runs confirmed Apple M1 rendering,
loaded the requested save from a fresh store, returned from Realm and
quit normally. Both batches verified 2,927 original files before and after.
Each input bundle includes the seed, driver, environment, manifests,
closed channels and low-frequency samples. The profiler reads the closed
channels. Live samples roughly one second apart cannot time an exchange.

Times are median / p95 in milliseconds. Each sample runs from entry of an
accepted advancing World update to the next pacer entry on the same
engine thread. The table gives time inside the pacer and scheduler
duration separately. Comparisons keep only common ticks with matching
World and scheduler witnesses. That filter does not prove identical game
state or align individual requests across modes.

### Navigation

[Results](owner-selector-sustain-navigation90-20261213.json) · [Replay inputs](owner-selector-sustain-navigation90-20261213-inputs.bin)

Save `d82d3edd8827`, local, shadow, ranking in that order.
Matched 1,855 of 1,855 common ticks within 17,215–19,069.

| Mode | Available | Matched | World to pacer | Inside pacer | Scheduler |
| --- | ---: | ---: | ---: | ---: | ---: |
| Local | 1,855 | 1,855 | 22.167 / 37.362 | 27.660 / 35.398 | 0.017 / 0.182 |
| Shadow | 1,891 | 1,855 | 22.738 / 44.823 | 27.096 / 35.206 | 0.017 / 0.162 |
| Ranking | 1,864 | 1,855 | 22.818 / 34.780 | 27.031 / 35.441 | 0.017 / 0.178 |

The median paired difference in time to pacer (ranking minus local) was +0.834 ms, with p95 +11.228 ms.

Shadow matched 123,652 decisions across 6,453 exchanges.
The largest observed exchange time was 6.3438 ms.

Ranking applied 121,878 decisions, including 119,321 transitions and 2,557 ranks.
It made 8,722 exchanges and requested 2,352 draws.
The largest observed exchange time was 4.0370 ms.

### Temple

[Results](owner-selector-sustain-temple90-20261213.json) · [Replay inputs](owner-selector-sustain-temple90-20261213-inputs.bin)

Save `9239ec5f24fb`, ranking, shadow, local in that order.
Matched 1,861 of 1,861 common ticks within 20,335–22,195.

| Mode | Available | Matched | World to pacer | Inside pacer | Scheduler |
| --- | ---: | ---: | ---: | ---: | ---: |
| Local | 1,868 | 1,861 | 34.182 / 43.572 | 15.708 / 29.577 | 0.032 / 0.062 |
| Shadow | 1,861 | 1,861 | 31.099 / 41.518 | 18.814 / 27.711 | 0.020 / 0.084 |
| Ranking | 1,873 | 1,861 | 34.474 / 51.036 | 15.400 / 27.826 | 0.020 / 0.104 |

The median paired difference in time to pacer (ranking minus local) was +1.456 ms, with p95 +21.857 ms.

Shadow matched 131,017 decisions across 6,397 exchanges.
The largest observed exchange time was 3.1213 ms.

Ranking applied 131,764 decisions, including 128,856 transitions and 2,908 ranks.
It made 9,170 exchanges and requested 2,739 draws.
The largest observed exchange time was 3.6629 ms.

### Exclusions and scope

The [interruption record](owner-selector-sustain-interruption-20261213.json)
preserves separate attempts outside both comparisons. An earlier ranking run
stopped at the 10 GiB storage guard before cadence flushed. It had applied
8,613 decisions. No paired timing is available.

A preliminary navigation series had desktop portal startup crashes.
The local control lost its input channel and a separate retry reported an
interrupted presentation producer. The preliminary ranking run applied
121,822 decisions. After 73,027 matches the preliminary shadow run
stopped checking at slice start 3,808. The guest measured 8.4841 ms and
saw reply 3,808 at the stop. It counted 45,250 later local steps. This
identifies a deadline check. It cannot separate late worker publication
from a delay in guest polling, connect the stop to the display issues or
explain the older V3 failure.

Two clean 90-second comparisons cannot establish a speedup, long-session
reliability, task installation or command delivery. Ranking remains opt-in.
[V5 diagnostics](#v5-channel-diagnostics) now bound publication and
record poll times. A fresh campaign is needed to test them under Wine.

Replay both input bundles with the checked profiler. The archive-wide
applicability check still reported a database hash mismatch. These results
use fresh trials and individually verified SQLite payloads. The recorded
revision and host hash identify the tested build. Later changes to the
renderer and other subsystems received no live coverage from this run.

```sh
python3 -B tools/profile-owner-selector.py research/runtime/owner-selector-sustain-navigation90-20261213-inputs.bin
python3 -B tools/profile-owner-selector.py research/runtime/owner-selector-sustain-temple90-20261213-inputs.bin
```
