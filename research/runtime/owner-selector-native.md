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

Live campaign behavior, the production deadline, time to pacer, the
installer handoff and removal of the PE32 reference remain open.
