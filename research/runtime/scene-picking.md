# SM11 — Native-owned ground picking, hover resolution and box selection

## Result

Ground pick depth/state (`scene+0x1ed`), creature pick depth (`scene+0x1e9`),
artifact pick depth (`scene+0x1f1`), proximity fallback state
(`scene+0xb5/+0xb9/+0xbd`) and hover highlight metadata (`0x4fd35e..0x4fd3c4`)
now live in [native-owned state](../../reconstruction/rendering/scene_picking_state.h)
outside PE32 memory, producing the exact six downstream interaction globals
(`0x6c5488`, `0x6c5484`, `0x6cbb64`, `0x656600`, `0x6dbea4`, `0x6a5134`) and
actor box-selection marks (`actor+0x74`) without queuing or consuming original
draw rows or touching rendering-only queue-slot globals (`0x6c3750`,
`0x657d40`).

Across six isolated No-CD `40209ca7` scenarios (14 turns per arm across
`pristine`, `original`, `guarded` and `omitted`), native picking matches all
228 guarded non-rendering boundaries, all 116 pristine reference comparisons,
all 14 hover outcomes, all 4 creature hover-highlight checks and all 4 real
downstream `0x4a3c70` cursor evaluations while withholding all 69 original
draw-queue rows.

## Original write sites and ownership findings on No-CD 40209ca7

| State | Original writers and readers | Native-owned behavior |
| --- | --- | --- |
| Pick initialization & depths (`scene+0x1e9`, `scene+0x1ed`, `scene+0x1f1`, `scene+0xb5/+0xb9/+0xbd`) | `0x4fd315..0x4fd336` initializes all three depths to `-(map->width << 6)` (`map = *(scene+0x25)`). `0x4fcf8a..0x4fcfb4` resets globals (`0x656600=0`, `0x6dbea4=0`, `0x6c5488/84/6cbb64=-1`, `0x6c3750=0`, `0x657d40=0`). `0x4f8401..0x4f841b` sets `proxActive=1`, `proxDx=proxDy=*(scene+0xc1)`. Zero gameplay readers of scene scratch or queue-slot indices. | Owned by `MnmScenePickState` (`mnm_pick_begin`). Leaves PE32 `scene+0x1e9..0x1f4`, `scene+0xb5..0xc0`, `0x6c3750` and `0x657d40` untouched. |
| Ground picking (`0x4f8ae0..0x4f8d48`, `0x57dcf0`) | Tests body, optional first and optional second terrain sprites via RLE scanline hit test `0x57dcf0`. On hit, unconditionally overwrites `0x6c5488/84/6cbb64` (last hit wins) and updates `scene+0x1ed` / `0x6c3750` only when `depth > scene+0x1ed`. | `mnm_pick_sprite_point` and `mnm_pick_test_terrain` replicate exact RLE transparency fall-through, last-hit-wins XYZ and depth-gated `groundDepth`. |
| Artifact picking (`0x4f9637..0x4f99d7`) | First artifact in a cell tests `hypot(dx, dy) < 30.0` (`0x5c7140`) from `(sx + w/2 - ox, sy + h/4 - oy)`; subsequent artifacts in the `0x5437f0` (`art+0x28`) chain test `0x57dcf0`. On hit, unconditionally writes `0x6dbea4` and compares `depth > scene+0x1ed` (ground depth) to update `scene+0x1f1`. | `mnm_pick_test_artifact` uses exact integer `dx*dx + dy*dy < 900` for the first artifact and `mnm_pick_sprite_point` for chained artifacts, matching the ground-depth gate. |
| Creature picking & box selection (`0x4fa340..0x4fa9c2`, `0x57ddb0`) | Eligible iff living (`actor+0xe4 != 0`) or local wizard (`0x466870`) selects Raise Dead (`spell == 52`). Mode 3 (`0x6903e8 == 3`) tests asymmetric AABB overlap `0x57ddb0` (`x0 < right && x1 >= left && y0 < bottom && y1 >= top`) against `0x690438` and sets `actor+0x74 = 1` (cleared pre-pass) without writing `0x656600`. Otherwise exact `0x57dcf0` hit clears `proxActive = 0`, else proximity fallback updates `proxDx/proxDy` when closer; picked creature unconditionally updates `0x656600` / `scene+0x1e9`. | `mnm_pick_actor_eligible`, `mnm_pick_sprite_rect` and `mnm_pick_test_actor` reproduce all three paths and write only `actor+0x74` for box selection. |
| Hover resolution, highlight & downstream consumer (`0x4fd160..0x4fd1c0`, `0x4fd35e..0x4fd3c4`, `0x4a3c70`) | Sets `0x6a5134`: `2` (creature) iff `artDepth < actorDepth && actorDepth > groundDepth && pickedActor`, else `3` (artifact) iff `artDepth > actorDepth && artDepth > groundDepth && pickedArtifact`, else `1` (ground) iff `groundX != -1`, else `0`. Equal `actorDepth == artifactDepth` falls back to ground (`1`). `0x4fd35e..0x4fd3c4` applies `+32` shade and enemy `palette = 2` to `queue[0x657d40]`. `0x4a3c70` reads `0x6c5488/84/6cbb64`, `0x6a5134`, `0x656600` and `0x6dbea4` (zero reads of queue slots `0x6c3750`/`0x657d40`). | `mnm_pick_resolve_hover` and `mnm_pick_commit_interaction_outputs` publish the six interaction globals and native `actorHoverShadeDelta` / `actorHoverPalette`; unmodified `0x4a3c70` produces identical cursors (`0`, `1`, `14`, `17`) in `pristine`, `original` and `guarded`, while `omitted` diverges to `3` on all four turns. |

## Notable original behaviors confirmed

1. **Ground last-hit-wins XYZ vs depth-gated `groundDepth`:** When cell 1
   (`depth = 64`, hit via `firstSprite` through a transparent hole in
   `bodySprite`) is followed by cell 4 (`depth = 64`), `0x6c5488/84/6cbb64`
   overwrites to `(0, 1, 0)` even though `64 > 64` is false and `groundDepth`
   remains `64`.
2. **Equal `actorDepth == artifactDepth` tie-break:** Using the authentic
   `0x6e818c[z] = floor(z * 82 / 100)` height table, an artifact at `(0, 0, 15)`
   (`depth = 230`) and an actor at `(3, 3, 0)` (`depth = 230`) over ground
   (`depth = 32`) produce `actorDepth == artifactDepth == 230`, causing
   `0x4fd172..0x4fd194` to reject both creature and artifact hover and fall back
   to `hoverKind = 1` (ground).
3. **Raise Dead dead-creature eligibility (`spell == 52`):** Dead `actor1`
   (`+0xe4 == 0`) is skipped when the local wizard's selected spell is `10`
   (`hoverKind = 1`) and becomes pickable when changed to `52` (`hoverKind = 2`).
4. **Zero gameplay consumers of queue-slot globals (`0x6c3750`, `0x657d40`):**
   Leaving both queue-slot globals and all draw-queue rows untouched while
   publishing the six interaction globals keeps unmodified `0x4a3c70` identical
   across friendly creature (`0`), ground move (`1`), box drag (`14`) and
   artifact pickup (`17`) cursors.

## Validation

The [isolated comparison](scene-picking-20261213.json) runs six scenarios
across four arms (`pristine`, `original`, `guarded`, `omitted`) over 14 turns
per arm:

| Check | Result |
| --- | ---: |
| Guarded non-rendering state boundaries matched | 228 / 228 |
| Pristine original reference comparisons | 116 / 116 |
| Original published rows withheld | 69 |
| Hover outcomes matched (`0x6a5134` & interaction globals) | 14 / 14 |
| Creature hover-highlight checks (`+32` shade, friendly `0` / enemy `2` palette) | 4 / 4 |
| Ground RLE transparent-hole & last-hit-wins checks | 2 / 2 |
| Creature exact-hit vs proximity-fallback checks | 2 / 2 |
| Artifact 30px proximity, secondary RLE & `actorDepth == artifactDepth` tie checks | 3 / 3 |
| Dead creature Raise-Dead (`spell == 52`) eligibility checks | 2 / 2 |
| Mode-3 box-selection mark & stale-mark clear checks | 1 / 1 |
| Real downstream `0x4a3c70` cursor checks (`0`, `1`, `14`, `17`: guarded match / omitted diverge to `3`) | 4 / 4 |
| Side-effect-free guard refusals | 56 |
| Corrupted trace & witness controls rejected | 16 / 16 |

Standalone ASan/UBSan native controls
([scene-picking-state.cpp](../../tests/scene-picking-state.cpp)) and SM03–SM10
replay checks all passed.

## Limits and reproduction

This is an isolated i386 4×4×1 fixture with view-zero traversal, synthetic RLE
sprites, a neutral `GetAsyncKeyState` stub (Ctrl/Alt unpressed) and direct
`0x4a3c70` cursor consumption. Non-zero camera views, live click/order dispatch
(`0x4fdc23..0x4ff000`), Ctrl/Alt modifier cursor variants, consumer
callbacks/trails/clip retirement (SM12), full advancing comparison (SM13) and
live bypass (SM14) remain open. No historical or live replacement status is
promoted.

```sh
python3 -B tools/test-scene-pick-state.py --replay research/runtime/scene-picking-20261213.json
python3 -B tools/test-scene-pick-state.py --image working/game-nocd/Chaos.exe
g++ -std=c++17 -Wall -Wextra -Werror -pedantic -O1 -fsanitize=address,undefined -I. tests/scene-picking-state.cpp -o working/scene-picking-state && ./working/scene-picking-state
```
