# PE32 general-queue candidate generation

Set `MNM_GENERAL_QUEUE_CANDIDATES=1` with full RTS controls in a resident
native-rendered session on the pinned No-CD build. The candidate hooks can
run with either the original or the [native queue evaluator](general-queue-evaluator-pe32.md).
All eight patches must match the original instruction bytes. Calls outside
the supported resident count-budget and x87 context resume the original
instructions.

| Candidate callback | Native blocks | Original continuations |
| --- | --- | --- |
| Kind 5 at `0x440960` | Interaction-table admission at `0x440a4c`, count refund and route result at `0x441360`, and candidate publication at `0x441436` | Resolve the interaction goal at `0x440af1`, advance at `0x4413ef`, or use the original miss, yield or success path. |
| Kind 12 at `0x43a000` | Rank retreat regions at `0x43a5e1`, refund and aggregate each reached member path at `0x43ad12`, and build features at `0x43aefc` | Normalize the chosen point at `0x43a744`, resume member traversal at `0x43aec5`, and score at `0x43b1cf`. The yield branch saves the original phase and enumeration cursors. |
| Kind 14 at `0x43c800` | Refund and aggregate each reached member path at `0x43cdbb` and select observation context and build features at `0x43cf75` | Resume member traversal at `0x43cf32`, save the yield phase at `0x43d129`, and score at `0x43d3aa`. |

Kind 5 preserves the interaction checks, including the busy-actor gate,
the unsigned travel-based lifetime, the score threshold and the candidate
fields used by the saver. Kind 12 skips blocked regions, minimizes risk and
uses distance to break equal-risk ties. Kinds 12 and 14 preserve the path
risk updates, the original x87 lifetime draw, the request for 67 common
features and the ordered suffix. Kind 14 keeps the first observation at the
lowest squared distance below 100 and falls back to the prepared context
when no observation qualifies. Interaction goal resolution, region
enumeration, pathfinder calls, initial budget grants and model scoring run
in the engine.

With `MNM_GENERAL_QUEUE_CANDIDATES_OBSERVE=1`, shutdown writes
`general-queue-candidates.bin`. The `MNMGQC01` signature precedes 13
little-endian 32-bit counters in declaration order in
`general_queue_candidates.h`.

## Validation

The isolated i386 and packaged Wine comparisons each exercise 1,024 paired
block calls. They compare interaction decisions, exact published task
fields, region ordering, probe refunds and resume state, complete feature
vectors, score bits, RNG and x87 state. Kind 5 also composes the native
refund and publication paths. Fixtures supply world inputs and selected
engine dependencies, including the common feature producer and inference.
Campaign behavior and performance remain unverified.

Use fresh output paths and an initialized, owned Wine prefix under
`working/` to repeat the comparison.

```sh
python3 -B tools/test-hostile-candidate-pe32.py --general-queue-candidates \
  --original-root /path/to/main-checkout --output working/general-candidates-recheck \
  --report research/runtime/general-candidates-recheck.json \
  --wine-prefix working/general-candidates-wineprefix
```
