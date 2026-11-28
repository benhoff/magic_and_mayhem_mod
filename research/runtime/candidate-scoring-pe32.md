# Shared PE32 candidate scoring and owner weighting

On the pinned No-CD build, opt in with `MNM_CANDIDATE_SCORING=1` in a
resident native-rendered session using full RTS controls. The adapter checks
both prologues before installing either entry jump. The hooks replace complete
entry points, so stock callers and other PE32 candidate ports reach the same
functions. The kind 6 completion port uses the same arithmetic directly,
with its original binary32 store between scoring and weighting.

- `0x414ff0` loads the task-kind coefficient row, computes the difference
  between its last and first weighted probabilities, and applies the
  original double-precision upper cap. The x87 return stays extended until
  the caller consumes or stores it.
- `0x40edb0` retains engine commander lookup. Kinds 6 through 14 read
  the corresponding signed percentage at commander offsets `+0x936`
  through `+0x956`. Other kinds retain the numeric owner argument as the
  percentage when a commander exists. Missing commanders and exactly 100
  leave the score alone. An adjusted score is written as binary32, with
  the upper comparison using the intermediate x87 value and the lower
  comparison reloading the stored score.

With `MNM_CANDIDATE_SCORING_OBSERVE=1`, shutdown writes
`candidate-scoring.bin` with the signature `MNMCSS01` followed by two
little-endian 32-bit counts for score and weighting entry calls.

The paired fixture exercises 16 kinds, all nine commander percentage slots,
missing and disabled commanders, invalid commander indices, the owner
sentinel, signed percentages, clamp boundaries, and nonfinite and subnormal
inputs under all x87 rounding modes and three precision settings with exceptions
masked. It compares the 80-bit return, binary32 stores, composed and standalone
weighting, and x87 status and control. The production DLL comparison uses
authored game state in Wine. Campaign behavior and performance remain open.

```sh
python3 -B tools/test-hostile-candidate-pe32.py --candidate-scoring \
  --original-root /path/to/main-checkout --output working/candidate-score-recheck \
  --report research/runtime/candidate-score-recheck.json \
  --wine-prefix working/owned-wineprefix
```
