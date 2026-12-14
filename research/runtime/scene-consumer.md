# SM12 — Consumer callbacks, trails, clip state and queue retirement dependencies

## Result

The original draw-queue consumer (`0x5002a0`), particle/trail submission
(`0x545990` / `0x4e0f50`), per-row clip and water-sink state (`0x57dc60` /
`0x5002e1..0x500d32`), queue retirement (`0x4fd5af..0x4fd5c1`), active
target-marker clear (`0x52ab80`), deferred camera rotation
(`0x4fd604..0x4fd774`) and ambient water audio continuation (`0x4ff1d0`) have
been audited on No-CD `40209ca7` and separated into
[native-owned consumer/retirement state](../../reconstruction/rendering/scene_consumer_retire.h).

Across six isolated No-CD `40209ca7` scenarios (13 turns per arm across
`pristine`, `original`, `guarded` and `omitted`), native classification and
post-retirement continuation match all 39 guarded non-rendering boundaries, all
39 pristine reference comparisons, all 13 action-RNG (`0x6e1ac8`) invariance
checks, both `kind == 8` sighted/unsighted RNG boundaries, both two-pass
bottom-split clip and single-pass water-sink clip checks, both trail clipping
checks, queue retirement and active/inactive target-marker clear, deferred
CW/CCW camera rotation (`0x508a10`, `0x464e20`, `0x556330`) and all three
`0x4ff1d0` water audio volume points (`50`, `99`, `100`).

## Consumer and post-retirement dependency classification on No-CD 40209ca7

| Area | Original behavior and write sites | Gameplay / continuation status |
| --- | --- | --- |
| Queue consumer kinds `0..7, 9..35` (`0x5002a0`) | Pure 16-bit RGB555/565 software pixel blitters (`0x6c4e3c`, `0x689b78`, `0x6903dc`, `0x57de00..0x581200`). Writes transient return code into `row+0x1e` (`0x500848`). Diagnostic telemetry under `0x6e1f24` calls `0x4d8ab0` and zeroes `0x6e8db0/b4/b8`. | **Pure rendering / telemetry.** Safe to withhold; zero simulation or action-RNG writes. |
| Kind `8` virtual callbacks (`0x5006a2`: `call *0xc(%eax)`) | 17 particle/trail vtables (`0x5c73a8..0x5c752c`). Zero callbacks mutate `this`, pools, map cells or action RNG (`0x6e1ac8`). Three classes (`0x5c74e4` -> `0x5492b0`, `0x5c74fc` -> `0x549730`, `0x5c7514` -> `0x549ba0`) draw 1 word from particle R250 RNG (`0x6574c8` via `0x54e200`) when the owner actor is sighted by `localPlayer` (`0x644520`) and the bank header has `frameCount != 0`. Particle lifetimes advance separately in `0x545910`, not during `0x545990` or `0x5002a0`. | **Rendering-only (particle RNG only).** Classified by `mnm_consumer_classify_kind8`; action RNG untouched. |
| Trails (`0x4fd14b..0x4fd15f` -> `0x4e0f50` -> `0x4e0480` -> `0x4df9a0`) | Zeroes `0x6db796`, reads `0x6cd792` (`count = *(0x6cd792 + 0xa000)`), clips world/screen segments using `0x6e2648..0x6e265c` and `0x4df9a0` against viewport clip globals (`0x6e0008/6a49b8/6cbb6c/656618`), optionally draws particle RNG (`0x6574c8`) for lightning jitter, and submits `kind == 9` rows. Never modifies `0x6cd792`, actors, effects or action RNG. | **Rendering-only (reads clip rect).** Native `mnm_consumer_trail_visible` matches `0x4df9a0`. |
| Clip & water-sink state (`0x57dc60`, `0x6c482c`, `0x5002e1..0x500d32`) | `row+0x1c != -30000` is a **two-pass horizontal split clip**: pass 1 draws in `[vp.top, splitY]`, pass 2 (`0x50085c..0x500cf5`) draws in `[splitY, vp.bottom]`, then `0x500d05` restores `*(0x6c482c)`. `row+0x1e != -30000` (water sink) adjusts `row.y = rowY - sinkDelta + spr.h`, draws once in `[vp.top, rowY - spr.oy + spr.h]`, then restores `*(0x6c482c)`. | **Rendering-only with viewport restore invariant.** Modeled natively by `mnm_consumer_eval_row_clip`; viewport clip globals stay clean at `*(0x6c482c)`. |
| Queue retirement & active marker clear (`0x4fd5af..0x4fd5c1`, `0x52ab80`) | `scene+0x231 = 0`, `scene+0x22d = scene+0x229` (preserving capacity `scene+0x235`). `0x52ab80(0x6def58)` clears `actor+0x6e4 = 0` on active slots (`0..pool+0x228`) while skipping inactive slots. | **Required cleanup when PE32 queue/markers are populated.** Preserved by `mnm_consumer_retire_and_finish`. |
| Deferred camera rotation (`0x4fd604..0x4fd774`: `scene+0x221` CW, `scene+0x225` CCW) | CW takes priority over CCW when both are pending (clearing only the consumed flag). Updates `scene+0x31`, `scene+0x23d`, `scene+0x35 = 0`, `scene+0x99 = 3`, `0x6e9850`, `0x5fed78`; calls `0x508a10` on active actors (updating `actor+0x60c` and `0x464e20` clip direction), `0x4945f0` on active effects, and `0x556330` on `0x689b80` (`+0x8d = 0`, `+0xc5 = newView`). | **Mandatory non-rendering continuation.** Omitting it leaves view, actor facing/clips and minimap view stale. Preserved by `mnm_consumer_retire_and_finish`. |
| Ambient water audio (`0x4fd255` -> `0x4ff1d0`) | Reads `scene+0x1f5` (SM10's `nonWaterCount`) to compute `0x6e8188` (`count >= 100 ? -1666 : floor(count * 20000 * 0x1b4e81b5 / 2^38) - 4500`, e.g. `50 -> -2834`, `99 -> -1200`, `100 -> -1666`) and update water channel `scene+0x1f9`. | **Mandatory audio continuation from SM10 count.** Driven directly from native `nonWaterCount` in `mnm_consumer_retire_and_finish`. |

## Validation

The [isolated comparison](scene-consumer-20261213.json) runs six scenarios
across four arms (`pristine`, `original`, `guarded`, `omitted`) over 13 turns
per arm:

| Check | Result |
| --- | ---: |
| Guarded non-rendering boundaries matched | 39 / 39 |
| Pristine original reference comparisons | 39 / 39 |
| Action RNG (`0x6e1ac8`) invariance checks | 13 / 13 |
| Kind-8 `0x5492b0` sighted/unsighted particle-RNG classification checks | 2 / 2 |
| Two-pass bottom-split clip (`[20,125]` + `[125,380]`) & water-sink (`Y=228`, `bot=230`) checks | 2 / 2 |
| Trail `0x4df9a0` clip & `0x4e0f50` source-list (`0x6cd792`) invariance checks | 2 / 2 |
| Queue retirement, `0x52ab80` active/inactive marker & `0x6e1f24` telemetry checks | 2 / 2 |
| Deferred CW/CCW camera rotation (`0x508a10`, `0x464e20`, `0x556330`) checks | 2 / 2 |
| Real `0x4ff1d0` ambient water audio volume checks (`50`, `99`, `100`) | 3 / 3 |
| Omitted-arm sensitivity divergences (`52ab80`, CW/CCW rotation, `4ff1d0`) | 6 / 6 |
| Side-effect-free guard refusals | 52 |
| Corrupted trace & witness negative controls rejected | 16 / 16 |

Standalone ASan/UBSan native controls (`clang++` and `g++` on
[scene-consumer-retire.cpp](../../tests/scene-consumer-retire.cpp)) and
SM03–SM11 replay checks all passed.

## Limits and reproduction

This is an isolated i386 fixture exercising `0x5002a0`, `0x5492b0`, `0x4df9a0`,
`0x4e0f50`, `0x52ab80`, `0x508a10`, `0x464e20`, `0x556330` and `0x4ff1d0` with
a stubbed pixel blitter (`0x6903dc`), stubbed diagnostic logger (`0x4d8ab0`)
and silent audio manager (`audioMgr+0x1c == 0`). Integrating the complete
guarded state-only pass over advancing gameplay (SM13) and enabling live
original-drawing bypass (SM14) remain open. No historical or live replacement
status is promoted.

```sh
python3 -B tools/test-scene-consumer.py --replay research/runtime/scene-consumer-20261213.json
python3 -B tools/test-scene-consumer.py --image working/game-nocd/Chaos.exe
clang++ -std=c++17 -Wall -Wextra -Werror -pedantic -O1 -fsanitize=address,undefined -I. tests/scene-consumer-retire.cpp -o working/scene-consumer-retire && ./working/scene-consumer-retire
```
