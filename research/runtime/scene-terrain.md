# SM10 — Native-owned terrain flags, reverse visibility and occlusion

## Result

Terrain absent-layer flags (`cell+8 & 0x0004`, `cell+8 & 0x8000`), occluded
body state (`cell+10 & 0x0040`), the five-word view cache (`0x5e4558..0x5e4568`),
the force-visible gate (`0x5e41b0`), map dirty/completion flags (`map+0x66ca`,
`map+0x66ce`), the 14,577-byte diagonal occlusion workspace (`0x38f1`, pitch
43) and the water-layer counter (`scene+0x1f5`) now live in
[native-owned state](../../reconstruction/rendering/scene_terrain_occlusion.h)
outside PE32 memory.

Across six isolated No-CD `40209ca7` scenarios (both 640×480 and 800×600
`tall` modes), native terrain traversal and reverse visibility match all 54
emitted/culled terrain rows, all 14 sweep decisions and all 224 cell-flag
snapshots while leaving PE32 rendering-only bits untouched and preserving
cell gameplay bits (`+8 & 0x0080`, `+10 & 0x0001`) for effect unlinking
(`0x488330`), placement (`0x4f13f0`) and creature detach (`0x5093e0`).

## Original write sites and ownership findings on No-CD 40209ca7

| State | Original writers and readers | Native-owned behavior |
| --- | --- | --- |
| View cache & dirty/complete gates (`0x5e41b0`, `0x5e4558..0x5e4568`, `map+0x66ca`, `map+0x66ce`) | `0x4fd091..0x4fd0fc` clears `0x5e41b0` only when `map+0x66ca==0` and all five cached view fields (`col`, `row`, `cut`, `view`, `player`) match; otherwise sets `0x5e41b0=1` and `map+0x66ce=0`. `0x4fd428` sets `map+0x66ce = (count != capacity)`. `0x4fd5c1..0x4fd5f4` commits the cache when `0x5e140c!=0`; `0x4fd24f` clears `map+0x66ca`. Terrain edits set `map+0x66ca=1` at `0x4ed88b`. Zero gameplay readers. | Owned by `MnmTerrainOcclusionState` (`begin_frame`, `mark_dirty`, `sweep`, `end_frame`). Leaves `0x5e41b0`, `0x5e4558..0x5e4568`, `map+0x66ca` and `map+0x66ce` untouched in PE32 memory. |
| Terrain rendering bits (`+10 & 0x0040`, `+8 & 0x0004`, `+8 & 0x8000`) | `0x4f8960` reads all three under `0x5e41b0==0` for `cutLevel-1 > level`, and writes `+8 & 0x8004` (`!first`) or `+8 & 0x8000` (`!second`) for missing additional layers. `0x5015f0` sets/clears each bit according to `0x5013c0` coverage. Zero gameplay readers. | Stored as a 3-bit native array (`MNM_TERRAIN_OCC_BODY/FIRST/SECOND`) outside PE32 map memory. Authored concealment bits (`+8 & 0x7b`, `+10 & 0x1e00`) and gameplay bits (`+8 & 0x80`, `+10 & 0x01`, `+10 & 0x2000`) stay strictly separated. |
| Reverse visibility & mask (`0x4fd3d1..0x4fd42e`, `0x5015f0`, `0x5013c0`) | Runs when `0x5e140c!=0` and `(!map+0x66ce || map+0x66ca)`. Zeroes `0x38f1` bytes at `queue+0x10`, scans sorted queue backwards from `count-1` down to `1` (excluding row `0`), culls covered rows (`kind = 0xfffffffe`), and stamps only `kind == 0` or `kind == 33`. | `mnm_terrain_occ_sweep` and `mnm_terrain_occ_query_and_stamp` run on a private 14,577-byte mask with identical 640×480 and 800×600 (`0x6de6d5`) bounds, leaving PE32 `queue+0x10` zeroed. |

## Notable original behaviors confirmed

1. **Row-0 exclusion:** In both `tall=0` and `tall=1`, `0x5015f0` stops before
   index 0 (`at > 1`), leaving a covered cell-0 row unculled (`kind == 33`)
   and its `+10 & 0x40` bit clear.
2. **Sticky additional-layer flags (`0x4f8d4c`):** Once `0x5015f0` sets
   `+10 & 0x40`, `+8 & 0x04` and `+8 & 0x8000` on an occluded tile, a later
   dirty revisit (`0x5e41b0 == 1`) with the front occluder changed to
   translucent `kind == 31` re-emits and un-occludes the body (`+10 & 0x40`
   clears: `7 -> 6`), but `0x4f8d4c` tests `!(cell+8 & 4)` without checking
   `0x5e41b0`, so `+8 & 0x04` and `+8 & 0x8000` stay set until explicitly
   cleared. Native traversal reproduces this exact boundary.
3. **Capacity-full incomplete visibility (`0x4fd428`):** When `count == capacity`
   (case 3 turn 0), `map+0x66ce` stays 0, forcing reverse visibility to re-run
   on the next frame even with an unchanged camera; once `count < capacity`,
   `map+0x66ce` becomes 1 and subsequent unchanged frames skip the sweep.
4. **Gameplay-bit isolation:** On cell 0 and cell 1 with active terrain
   occlusion, keeping occlusion bits native preserves `+10 & 0x01` (so
   `0x4f13f0` blocks before `0x5093e0` detach and frees after) and stale effect
   removal (so `0x488330` empties cell 1), whereas omitting the visit breaks
   both readers.

## Validation

The [isolated comparison](scene-terrain-20261213.json) runs six scenarios
across four arms (`pristine`, `original`, `guarded`, `omitted`) over 14 World
updates per arm:

| Check | Result |
| --- | ---: |
| Guarded non-rendering state boundaries matched | 225 / 225 |
| Pristine original reference comparisons | 113 / 113 |
| Original published rows withheld | 55 |
| Terrain rows matched (depth, sprite, XY, kind, cell) | 54 / 54 |
| Reverse-visibility sweep decisions matched | 14 / 14 |
| Culled rows matched (`kind == 0xfffffffe`) | 16 / 16 |
| Per-cell native vs PE32 occlusion flag snapshots matched | 224 / 224 |
| Row-0 exclusion checks (`tall=0` and `tall=1`) | 2 / 2 |
| Capacity-full incomplete visibility re-sweep checks | 1 / 1 |
| Un-occlusion & `0x4f8d4c` stickiness checks (`tall=1`) | 1 / 1 |
| `cutLevel - 1 > level` & concealment wall checks | 1 / 1 |
| Side-effect-free guard refusals | 28 |
| Gameplay reader checks (`488330`, `4f13f0`, `5093e0`: guarded match / omitted diff) | 1 / 1 |
| Corrupted trace & witness controls rejected | 13 / 13 |

Standalone ASan/UBSan native controls ([scene-terrain-occlusion.cpp](../../tests/scene-terrain-occlusion.cpp)),
SM09 native controls and SM03–SM09 replay checks all passed.

## Limits and reproduction

This is an isolated i386 4×4×1 fixture with supplied sprite occlusion masks,
view-zero traversal, synthetic terrain edits and restricted World services.
Non-zero camera views, multi-layer vertical occlusion across cut levels,
ground/actor picking (SM11), consumer callbacks/trails/clip retirement (SM12),
pacing and live drawing bypass remain open. No historical or live replacement
status is promoted.

```sh
python3 -B tools/test-scene-terrain.py --replay research/runtime/scene-terrain-20261213.json
python3 -B tools/test-scene-terrain.py --image working/game-nocd/Chaos.exe
clang++ -std=c++17 -Wall -Wextra -Werror -pedantic -O1 -fsanitize=address,undefined tests/scene-terrain-occlusion.cpp -o working/scene-terrain-occlusion && ./working/scene-terrain-occlusion
```
