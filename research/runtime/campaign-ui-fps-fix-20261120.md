# Campaign UI constant-fill performance fix

The loaded overhead campaign map slowed down inside our PE32 rendering adapter.
A bounded sample of the owned original main thread found 360 of 400 samples in
`MnmRender.dll`; 335 samples hit the nested byte-fill loop in
`game_blit_after`. This refines the [earlier delivery diagnosis](campaign-fps-diagnosis-20261119.md):
that trace located the delay before Qt, while this profile identifies adapter
work on the original game thread.

## Change

`runtime/render/constant_fill.h` initializes packed constant pixels with bulk
stores for indexed8/RGB16/RGB32. RGB24 seeds one pixel and doubles disjoint
initialized prefixes with the existing bulk copy helper. Both the full owned
fill payload and the destination's first filled row use it. Remaining rows keep
the existing ordered row copies.

The old loops repeatedly extracted and stored each pixel byte, including a
full-surface source buffer for each admitted fill. This cost accumulated during
campaign-map updates. The new helper produces the same complete payload and
keeps allocation, clipping, command ordering, failure handling, original clock
and gameplay behavior unchanged. It touches ordinary owned storage only and
requires no CRT or SIMD state.

## Measured result

The same private `Ben.sav` input and native M1 presentation settings were used
before and after. The final 20-second trace windows give:

| Measurement | Before | After |
| --- | ---: | ---: |
| Eligible displayed viewport swaps | 165 | 372 |
| Display FPS from consecutive eligible swaps | 8.385 | 18.839 |
| Source PRESENTs in the worker window | 165 | 380 |
| Completed in-mission World generations | 0 | 0 |
| Main-thread samples in MnmRender.dll | 360 / 400 | 71 / 400 |

This is a 2.247-fold observed display-rate improvement. After optimization,
282 samples fall in Wine's `NtQueryPerformanceCounter` stub, replacing the old
fill-loop concentration. Clock polling is a separate remaining pacing cost;
this patch does not change the original pacing target or promise 60 FPS.
Worker-window counts and eligible GUI events have different boundary/filter
rules and need not be identical. These are native host observations, not physical
monitor scanout or exclusive CPU self-time measurements. Brief external
suspend/context/resume sampling perturbs the process.

The [comparison report](campaign-ui-fps-20261120/comparison-01.json) retains the
analyzer and sampler sources, exact raw profiles, source identities and trace
references. [Adapter build identities](campaign-ui-fps-20261120/adapter-builds-01.json)
bind each loaded DLL to its compiler inputs. The [custody manifest](campaign-ui-fps-20261120/support-custody-01.json) identifies the surviving local SQLite store for tested binaries, exact session inputs/outputs, profiles, private configuration and failure logs. The original save was copied
privately and remained unchanged; original media checks passed before and after
both runs and owned Wine processes stopped.

## Validation and limits

- [3,696 PE32 controls](campaign-ui-fps-20261120/fill-controls-01.json) independently
  compare every byte, including all four pixel sizes, zero/small/tail/full-screen
  lengths, unaligned destinations, surrounding sentinels and LastError.
- [Eight complete fill-session scenarios](campaign-ui-fps-20261120/fill-sessions-01.json)
  pass 17 independent full-frame comparisons through native GPU presentation and
  command replay: indexed8, RGB16/24/32, failed, partial, subsequent rectangular
  and complete session fills. Payload bytes, high RGB32 bits, ordering and final
  surface lifetime checks pass.
- A pre-existing Clang misleading-indentation error in the live-channel test was
  corrected without changing its behavior. Initial build/target/path setup
  failures remain recorded; the successful replay uses the rebuilt current test.

The two enclosing loaded-save storage collectors still **fail** their broader
acceptance deadline because that harness expects an in-mission World. Their
retained UI-only traces support the targeted measurement, not successful
Save/Load, normal Quit or a full campaign journey. An opening-map attempt stops
at its missing OCR dependency; it supplies no dialog-specific FPS acceptance.
The first profile arm never fired because the moving map leaves the menu-ready
lane inactive; its failed attempt is retained separately.

The optimized fill path is shared by UI drawing, including dialog backgrounds,
but an actual held-dialog before/after rate is unverified. Whole-game frame
rates, every animation, original pixel equivalence and full renderer replacement
remain outside this patch's evidence. Historical results retain their original
source fingerprints and statuses.
