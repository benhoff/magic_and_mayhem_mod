# SM09 — Native-owned visual history, attachments and target markers

## Result

Visual history (`+0x754..+0x777`), afterimage attachments (`0x51faa0`),
attachment/corner geometry (`0x507250`, `0x5072c0`, `0x520540`, `0x505aa0`),
target markers (`+0x6e4`) and selected health-bar placement (`+0x6b4+8/+12`,
`scene+0xf5..+0x1e5`) now run in [native-owned state](../../reconstruction/rendering/scene_visual_state.h)
outside PE32 memory. In all six isolated No-CD `40209ca7` scenarios, the
guarded visit leaves those PE32 bytes untouched while matching every derived
afterimage, attachment, corner marker, selection marker and health-bar row
published by the original engine.

Simulation-required side effects stay intact: occupancy bit 0, local sighting
and conditional particle R250 jitter (`0x54e200` on `0x6574c8`) match the
original engine across 283 guarded state boundaries and downstream `0x545e90`
particle construction.

## Original write sites and ownership findings on No-CD 40209ca7

| Visual state | Original writers and readers | Native-owned behavior |
| --- | --- | --- |
| Visual history (`+0x754..+0x777`, 36 B) | Written during draw only by `0x51fa60` (`0x4fa4ef`); read during draw only by `0x51faa0` (`0x4fa87e`, gated by `+0x778` and `!0x6899c9`). Reset in `0x5065e0` (`0x506a96`); copied/serialized in `0x4193a8`, `0x526162..0x5261b0`, `0x528809..0x528861`. | Keyed by `(slot, generation)` in `MnmVisualHistoryStore`. Records pre-jitter `(x, y, frame)` once per advancing tick (`allowRepeat=0` prevents double rotation on repeat presentations) and resets on release/spawn reuse. |
| Attachments (`0x51faa0`, `0x507250`, `0x5072c0`, `0x520540`, `0x505aa0`) | `0x507250`, `0x5072c0`, `0x520540` (using `0x5e586c` table) and `0x505aa0` (using `0x5e4dec` orientation table) are pure reads. `0x51faa0` reads pre-jitter history and resolves sprites from `0x6de0e8 + 36*type`. | Computed read-only from committed actor memory and native history. Exercises 2×2 `0x6e9850` art-view adjustments, all three `0x505aa0` corner tables (`+0x78`, `+0x98`, `+0xb8`), global `0x6899c9` suppression and `+0x8c` kind-3 override. |
| Target markers (`+0x6e4`, `0x51e260`, `0x52ab80`) | Scene prepare `0x4fd29f..0x4fd313` iterates local active slots (`0x506220`) when `0x6e1f0c==0` or all active slots (`0x491270`) otherwise, clearing `+0x74` and calling `0x51e260`. `0x4f8960` (`0x4fb602`) emits four corners (`k+4`). `0x52ab80` (`0x4fd5ff`) clears `+0x6e4` only on active (`+4!=0`) slots. | `MnmTargetMarkerStore` evaluates the exact `0x51e260` predicate read-only, matches local vs `0x6e1f0c` counts, explicitly counts inactive-but-living (`+4==0 && +0xe4!=0`) target hits, and clears cleanly at finish without leaking across frames. |
| Selected health bars (`+0x6b4+8/+12`, `scene+0xf5..+0x1e5`) | `0x4f8960` writes `a+0x6b4` into `scene+0xf5`, calls `0x58f7d0` to store bar XY at `a+0x6b4+8/+12`, and increments `scene+0x1e5`. Consumed only by `0x58f9c0` at `0x4fd50f`/`0x4fd58b`; `scene+0x1e5` resets at `0x4fd28e`. | `MnmNativeBarQueue` records `{slot, x, y}` natively without mutating PE32 `scene+0xf5..+0x1e5` or `actor+0x6b4+8/+12`. |

## Notable original edge cases confirmed

1. **Pre-jitter history vs jittered body:** On case 0 turn 0, particle jitter
   shifts the body row Y from 80 to 77 while both original `0x51fa60` and native
   history record pre-jitter Y = 80 for afterimage `0x51faa0`.
2. **Repeat-presentation double rotation:** Running a second presentation on the
   same World tick (case 5 turn 0) causes original `0x4f8960` to rotate
   `+0x754..+0x777` twice (emitting two afterimages on tick 41). Native history
   suppresses the same-tick repeat (`historyAdvanced == 0`, one afterimage) and
   resets cleanly across `0x506d30` release and generation-2 `0x48f690` spawn.
3. **Inactive target marker leak:** When a selected attacker targets an inactive
   slot (`+4 == 0`) that still has living health (`+0xe4 == 50`, case 3),
   original `0x51e260` increments `+0x6e4` to 1, 2, 3 across three Worlds while
   `0x52ab80` never clears it. Native target markers report `inactiveHits == 1`
   each frame and clear at finish with zero PE32 writes.

## Validation

The [isolated comparison](scene-visual-20261213.json) runs six scenarios across
four arms (`pristine`, `original`, `guarded`, `omitted`) over 18 World updates
per arm using the pinned No-CD binary and its `.data` tables (`0x5e4dec`,
`0x5e586c`):

| Check | Result |
| --- | ---: |
| Guarded state boundaries matched (non-visual PE32 bytes) | 283 / 283 |
| Pristine original reference comparisons | 131 / 131 |
| Original published queue rows withheld | 63 |
| Afterimage attachment rows matched (incl. pre-jitter & respawn) | 17 / 17 |
| Target corner marker rows matched (all 3 corner tables) | 12 / 12 |
| Selection corner & task icon rows matched (2×2 art views) | 10 / 10 |
| Special `0x7cc` attachment & shadow rows matched (`0x520540`) | 4 / 4 |
| Health bar placements matched (`0x58f7d0`) | 2 / 2 |
| Same-tick repeat rotations suppressed natively | 1 |
| Original inactive-target `+0x6e4` leaks reproduced & avoided | 3 |
| Side-effect-free guard refusals | 45 |
| Downstream `0x545e90` particle velocity (guarded match / omitted diff) | 1 / 1 |
| Negative trace & native-witness corruption controls rejected | 12 / 12 |

Standalone native ASan/UBSan controls ([scene-visual-state.cpp](../../tests/scene-visual-state.cpp)),
producer ordering controls ([scene-mutation-order.cpp](../../tests/scene-mutation-order.cpp))
and SM03–SM08 replay checks all passed.

## Limits and reproduction

This is an isolated i386 execution with supplied sprite banks, corner tables,
single-cell view-zero visits, up to three actor slots and restricted World
services. Terrain flags and reverse visibility (SM10), ground/actor picking
(SM11), remaining status overlays, save/load persistence of native history
across process restarts, consumer callbacks/trails/clip retirement (SM12),
pacing and live drawing bypass remain open. No historical mapping or live
replacement status is promoted.

Replay from the repository root or re-acquire against the pinned working image
(requires `clang`, `lld`, `muvm` and `FEXInterpreter`):

```sh
python3 -B tools/test-scene-visual.py --replay research/runtime/scene-visual-20261213.json
python3 -B tools/test-scene-visual.py --image working/game-nocd/Chaos.exe
clang++ -std=c++17 -Wall -Wextra -Werror -pedantic -O1 -fsanitize=address,undefined tests/scene-visual-state.cpp -o working/scene-visual-state && ./working/scene-visual-state
```
