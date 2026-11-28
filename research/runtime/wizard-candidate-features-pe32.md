# PE32 kind 8 and kind 9 candidate features

Set `MNM_KIND8_FEATURES=1` or `MNM_KIND9_FEATURES=1` with full RTS controls
in a resident native-rendered session on the pinned No-CD build. Each option
works with either the original or the PE32 probe path. The corresponding
`_OBSERVE=1` options produce `kind8-features.bin` and `kind9-features.bin`.
The eight-byte signatures `MNMWF801` and `MNMWF901` precede two little-endian
32-bit counts for native builds and calls forwarded to the original tail.

| Tail | Feature construction |
| --- | --- |
| Kind 8 at `0x435124` | Choose the closest observation child with squared distance below 100, keeping the first on a tie. Use the prepared context when no child qualifies. Take the greater of travel and 400 plus the truncated exponential draw. Request the 67 common features, then append distance to observation, observation radius, travel, average path danger, average starting danger and the destination check in that order. |
| Kind 9 at `0x4372e0` | Preserve the original x87 lifetime calculation with the exponential draw and path travel. Request the same 67 common features, then append travel, path danger, starting danger and the destination check in that order. |

Both tails call the shared feature producer at `0x40b420` and preserve
engine vector growth at each append. x87 calculations and the two tails'
distinct rounding orders are preserved. Inference, score adjustment and
success return run at the original continuations `0x435a33` and `0x4375f5`.
The detours check the displaced bytes. Nonresident or timed calls and
unsupported x87 or vector contexts forward to the engine.

## Validation

The isolated i386 and packaged Wine fixtures each matched 15,360 paired
candidate calls. Exact comparison includes all 73 kind 8 or 71 kind 9
model words, the score bits, candidate state, shared RNG, budgets, x87
state and vector allocation behavior. There were 492 kind 8 and 312 kind 9
completions, including 377 and 225 native feature builds. Half the starting
cases also enabled the native probe path. Regional search, vector operations,
score evaluation and owner weighting ran in the original image. The fixture
supplied the common feature producer and inference using deterministic
inputs, along with the existing probe and allocation services. Campaign
behavior and performance remain unverified.

Use fresh output and report paths and an initialized, owned Wine prefix
under `working/` for a release comparison.

```sh
python3 -B tools/test-hostile-candidate-pe32.py --wizard-candidate-features \
  --original-root /path/to/main-checkout --output working/wizard-features-recheck \
  --report research/runtime/wizard-features-recheck.json \
  --wine-prefix working/wizard-features-wineprefix
```
