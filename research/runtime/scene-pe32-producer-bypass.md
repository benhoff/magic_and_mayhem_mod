# SM14 — Opt-In Live PE32 Original-Drawing Producer, Sort & Sweep Bypass

## Summary

`NR.scene-pe32-producer-bypass` (SM14) layers live PE32 draw-queue producer, sort,
and reverse-visibility sweep decoupling (`MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS=1`)
on top of `NR.scene-pe32-draw-consumer-bypass` (`MNM_LIVE_SCENE_PE32_DRAW_BYPASS=1`)
for pinned No-CD `Chaos.exe` (`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`).

When opted in alongside `MNM_LIVE_SCENE_FOREST_PRESENT=1`,
`MNM_LIVE_SCENE_PE32_DRAW_BYPASS=1`, and host-side bypass
(`MNM_LIVE_SCENE_COMPARE_FRAMES` unset or `0`), `MnmTerrainHandoff.dll` and
`MnmScene.dll` run **zero** PE32 draw-queue row production, sorting, reverse-visibility
occlusion sweeps, or software rasterization while preserving every gameplay-visible
non-rendering side effect established by SM03–SM13.

## Architecture & Guarded Boundary

### PE32 Producer, Sort & Sweep Bypass (`MnmTerrainHandoff.dll`)

`runtime/terrain-handoff/world_producer_guarded.h` (wired via
`runtime/terrain-handoff/{observer.c,world_snapshot.h,live_scene_world.h}` and
exported from `tools/live_terrain_handoff.py`):

1. **Frame-level admission (`live_scene_producer_bypass_begin`):** requires a
   published v24 `LiveSceneWorld` snapshot, owner thread, `edit_depth == 0`,
   `0x6e1f24 == 0`, `0x6e1f88 == 0`, empty queue at traversal entry
   (`queue.count == 0`), committed terrain ring matching `sequence`, valid
   terrain/actor/effect/artifact pool ranges (validated once per frame to avoid
   per-cell `VirtualQuery` syscalls), `local_player < 8 || local_player == ~0u`
   (supporting cutscene/spectator camera frames where `0x644520 == 0xffffffff`),
   `art_view < 4`, and verified callback prologues (`0x54e200`, `0x49bd20`,
   `0x49a600`, `0x506220`, `0x466870`, `0x508ca0`). Any admission failure falls
   back cleanly per World to the unmodified PE32 producer path.
2. **All 8 `0x4f8960` cell-visit call sites across views 0–3**
   (`0x4f8741`/`0x4f87ce`, `0x4fc17f`/`0x4fc222`, `0x4fc70b`/`0x4fc792`,
   `0x4fccc8`/`0x4fcd6b`): replaced with a guarded state-only cell visitor that
   appends **0** draw-queue rows while preserving:
   - Water-layer `nonWaterCount` (`scene+0x1f5`) for `0x4ff1d0` ambient water audio.
   - Terrain RLE ground picking (`reconstruction/rendering/scene_picking_state.h`).
   - Effect stale-head unlink (`0x49bd20`) and cut check (`0x49a600`).
   - Artifact 30 px proximity and chained RLE picking.
   - Creature occupancy bit-0 repair, local first-discovery sight propagation
     (`0x506220`/`0x466870`/`0x508ca0` when `local_player < 8`), fine-position
     creature/Raise-Dead/mode-3 box picking (`actor+0x74`), and conditional
     particle R250 jitter draw (`0x54e200(0x6574c8)`).
3. **Post-traversal hooks:**
   - `0x4fd146 -> 0x545990` (particles): skipped while running SM12's exact
     3-vtable sighted particle-RNG parity scan (`0x5c74e4`/`0x5c74fc`/`0x5c7514`
     -> `0x54e200(0x6574c8)` when `local_player < 8`).
   - `0x4fd15b -> 0x4e0f50` (trails): skipped (zero draw-queue rows).
   - `live_scene_producer_bypass_after_traversal`: publishes pre-hover pick outputs
     (`scene+0x1e9/+0x1ed/+0x1f1/+0x1f5`, `0x6c5488`, `0x6c5484`, `0x6cbb64`,
     `0x656600`, `0x6dbea4`) and sets `0x5e41b0 = 1`, `map+0x66ce = 0` (and
     `MNM_LSW_LIGHTING+8 = 1` in `live_scene_world.h` so `SceneSession` never
     depends on PE32 occlusion bits), allowing native `0x4fd160..0x4fd255`
     hover resolution, `0x4a3c70`/`0x4a5850` cursor update, and `0x4ff1d0`
     water audio to execute unchanged.
   - `0x4fd3cc -> 0x4fff60` (queue sort) and `0x4fd413 -> 0x5015f0`
     (reverse-visibility occlusion sweep): skipped on the empty queue
     (`queue.count == 0`).
   - Native post-consumer side effects (`0x4fd5af..0x4fd774`: queue reset,
     `0x52ab80` active marker clear, deferred CW/CCW camera rotation via
     `0x508a10`/`0x4945f0`/`0x556330`) execute unchanged in `Chaos.exe`.

### Fail-Closed Full-Bypass Wire Contract (`MnmScene.dll` -> `compat/legacy` -> `qt-shell`)

- `protocols/include/mnm/live_scene_world_v1.h`: adds
  `MNM_LSW_PE32_PRODUCER_BYPASS` (`"MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS"`).
- `protocols/include/mnm/world_raster_batch_v3.h`: adds
  `MNM_WORLD_BATCH_FULL_SCENE_BYPASS` (`3u`) and
  `MNM_WORLD_RETURN_FULL_SCENE_BYPASS` (`4u`).
- `MnmScene.dll` queries `TerrainHandoffProducerBypassV1(queue)` (`stdcall`) at
  `0x5002a0` entry, verifies `queue.count == 0`, skips duplicate kind-8 RNG
  scanning (already performed by `world_producer_particles`), and emits batch
  mode `3` / return mode `4`.
- `compat/legacy/` and `apps/qt-shell/` enforce fail-closed validation (zero
  rasters, published v24 `LiveSceneWorld` snapshot, accepted host `SceneSession`
  draw) and report `pe32_producer_bypassed_worlds` alongside
  `live_scene.forest_presentation.pe32_producer_bypass`.

## Combined-Tree Live Apple M1 Validation (`13da2ac06` + SM14)

All checks ran on `Apple M1 (G13G B1)` (Mesa `26.2.7`, `direct rendering: Yes`,
`Accelerated: yes`, private `1440x1000` KWin + rootful Xwayland virtual display,
XTest verified at `(420, 290)`, `original/` 2,927/2,927 verified, zero crashes
in KWin logs or user journal). Recorded in immutable SQLite evidence report
[forest-pe32-producer-bypass-20261214.json](forest-pe32-producer-bypass-20261214.json)
(`LSW.forest-pe32-producer-bypass-20261214`).

- **Unit & DLL checks:** `MnmScene.dll` (production + `--selftest`),
  `MnmTerrainHandoff.dll` (`-Wall -Wextra -Werror`), and all 4 Apple M1 GPU unit
  tests (`live-scene-world-test`, `menu-storage-bridge-test`,
  `menu-resident-quit-test`, `native-render-worker-test`) passed.
- **Forest views 0–3 + live picking/SM09 overlays + Hermes cutscene**
  (`Realms/Celtic/Forest`, `actor-guard-checkpoint`, Save/Load/Resume/Quit):
  `441/441` published Worlds (**100%**) full PE32 producer-bypassed (`completed=443`,
  2 pre-traversal `publication_unavailable` fallbacks during initial load),
  `views=[394, 21, 5, 21]`, `selected_frames=346`, `target_marker_frames=86`,
  `total_native_readbacks=0`, `VirtualQuery/World=5.63`, `stage=12`,
  `normal_quit=true`.
- **Non-Forest Quick Battle (`Realms/Celtic/Plains`, `Celtic Plains One (small)`):**
  `229/229` Worlds (**100%**) full PE32 producer-bypassed, `0` rasters, `0`
  fallbacks, `0` readbacks, `0` cache evictions (`4` surfaces),
  `VirtualQuery/World=5.00`, `render_ms=3.04 ms`, `native_ms=10.91 ms`,
  `engine_fps=19.28 FPS`, `native_render_fps=44.12 FPS`, normal Quit.
- **Matched-binary paired Apple M1 `MNM_ENGINE_CADENCE_TRACE=1` benchmark**
  (exact same `mnm-qt-shell`, `MnmScene.dll`, `MnmTerrainHandoff.dll`, and
  `MnmEngineCadence.dll` SHA-256 across both arms on the same virtual display,
  `actor-guard-checkpoint`, `worldDwell=15000`, `62` counter-advancing updates
  per arm):

| Metric | Arm A: Consumer-only (`PE32_PRODUCER_BYPASS=0`) | Arm B: SM14 Full Bypass (`PE32_PRODUCER_BYPASS=1`) | Delta |
|---|---:|---:|---:|
| Completed / full-bypassed Worlds | `429` / `0` | `433` / **`433` (100%)** | +433 full-bypassed |
| PE32 rasters / fallbacks / readbacks | `0 / 0 / 0` | `0 / 0 / 0` | — |
| `VirtualQuery` / World | `13.83` | **`5.10`** | **-63.1%** |
| `time_to_pacer_ms` median / p95 (62 samples) | `21.10 ms` / `98.70 ms` | `24.11 ms` / **`75.40 ms`** | p95 **-23.6%** |
| Inside pacer `advancing_update_pacer_wait_ms` median / p95 | `28.82 ms` / `37.98 ms` | `25.67 ms` / `37.18 ms` | ~51% idle headroom |
| `update_to_queue_enter_ms` median / p95 | `9.18 ms` / `24.94 ms` | `11.26 ms` / `29.44 ms` | — |
| `queue_enter_to_pacer_ms` median / p95 | `10.51 ms` / `22.57 ms` | `10.94 ms` / **`20.99 ms`** | p95 -7.0% |
| `engine_fps` / `native_render_fps` | `19.98` / `41.37 FPS` | `19.92` / `36.91 FPS` | Full 20 Hz cadence |
| GPU cache evictions / surfaces | `0 / 8` | `0 / 8` | `681,403` hits |

## Scope Limits

- Opt-in only (`MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS=1` requiring
  `MNM_LIVE_SCENE_PE32_DRAW_BYPASS=1`, `MNM_LIVE_SCENE_FOREST_PRESENT=1`, and
  `MNM_LIVE_SCENE_COMPARE_FRAMES` unset or `0`); default launches are unchanged.
- Paired cadence dwell captures 62 counter-advancing updates per arm (below
  `engine_cadence.summarize`'s 100-update floor; decoded directly via
  `engine_cadence.decode` / `update_pacer_samples`). Both arms already operate
  at full 20 Hz real-time cadence with ~26–29 ms median idle pacer wait.
- Any `SceneSession::drawScene` refusal on unmapped assets fails closed cleanly
  when PE32 bypass is active.
- No `live_equivalence` or `live_replacement` status is claimed.
