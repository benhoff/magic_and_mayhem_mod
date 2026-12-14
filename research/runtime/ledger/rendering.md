# Rendering & SceneSession Coverage Ledger

Record new rendering, `SceneSession`, World/canvas drawing, picking, and
OpenGL/Qt presentation milestones here (newest first).

## Opt-in PE32 `0x5002a0` draw-consumer bypass and paired Apple M1 benchmark, 2026-12-14

`NR.scene-pe32-draw-consumer-bypass` adds opt-in PE32 `0x5002a0` draw-queue
consumer decoupling (`MNM_LIVE_SCENE_PE32_DRAW_BYPASS=1`, requiring
`MNM_LIVE_SCENE_FOREST_PRESENT=1` and host-side bypass with
`MNM_LIVE_SCENE_COMPARE_FRAMES` unset or `0`) in `MnmScene.dll`
(`runtime/scene/{entry.S,observer.c,live_scene_world.h,world_raster_batch.c,canvas_producers.c}`)
and enforces a fail-closed zero-raster wire contract
(`MNM_WORLD_BATCH_SCENE_BYPASS=2`, `MNM_WORLD_RETURN_SCENE_BYPASS=3`) across
`protocols/include/mnm/`, `compat/legacy/`, and `apps/qt-shell/`. When the v24
`LiveSceneWorld` snapshot is published for the current World generation and
admission guards pass (`0x54e200` prologue, `0x6e1f24 == 0`, `0x6e1f88 == 0`),
`MnmScene.dll` skips `0x5002a0`'s 16-bit software blitter and 61-hook raster
capture loop via `entry.S` `ret`, preserves SM12's exact 3-vtable kind-8
particle-RNG parity (`0x5c74e4`/`0x5c74fc`/`0x5c7514` -> `0x54e200(0x6574c8)`),
and leaves pre-`0x5002a0` traversal and post-`0x5002a0` side effects (health
bars, deferred CW/CCW camera rotation, active target-marker clear, ambient water
audio) native in `Chaos.exe`, falling back per-World to original `0x5002a0` if
admission fails.

The [live observation report](../forest-pe32-draw-consumer-bypass-20261214.json)
(`LSW.forest-pe32-draw-consumer-bypass-20261214`, SHA-256
`2676df6cad5e60a011a2338035ca01ee52d39da109e86ad75a41d7d2b2e1de95`, 13,699 bytes;
bounded inputs archive `fe09ed50e99499d01403ccce898141851ceb2ede159fd2957c5b134bb61227ad`,
127,881 bytes) records on Apple M1 (`Apple M1 (G13G B1)`, Mesa 26.2.7, private
1440x1000 KWin + Xwayland virtual display, `original/` 2,927/2,927 verified):
- PE32 `MnmScene.dll` (`--selftest` and production `37650bdf...`) and all four
  Apple M1 GPU unit tests (`menu-storage-bridge-test`,
  `menu-resident-quit-test`, `live-scene-world-test`,
  `native-render-worker-test`) passed.
- Non-Forest Quick Battle (`Realms/Celtic/Plains`, `Celtic Plains One (small)`):
  120/120 PE32-bypassed Worlds, `0` rasters, `0` readbacks, `0` fallbacks,
  normal Quit.
- Live Forest views 0–3 + SM09 overlays (`actor-guard-checkpoint`, Save/Load/Resume/Quit):
  388/388 PE32-bypassed Worlds, `0` rasters, `0` readbacks, `0` fallbacks, all
  four camera views rotated on attempt 1 (`views=[371, 5, 6, 6]`),
  `selected_frames=349`, `target_marker_frames=339`, `stage=12`.
- Matched-binary paired Forest `MNM_ENGINE_CADENCE_TRACE=1` benchmark
  (`mnm-qt-shell` `3cd53b16...`, `MnmScene.dll` `37650bdf...`, `worldDwell=12000`):
  Arm A (host-bypass only, 145 Worlds, 55 advancing updates) vs Arm B
  (host + PE32 draw-consumer bypass, 133 Worlds, 50 advancing updates):
  - PE32 rasters `232,005 -> 0` (-100%), World wire bytes `430.3 -> 31.1 KB/World`
    (-92.8%), `VirtualQuery` syscalls `99.04 -> 10.74/World` (-89.2%), source
    decode `0.7277 -> 0.0115 ms/World` (-98.4%), handoff `0.2206 -> 0.0042 ms/World`
    (-98.1%).
  - Engine-thread `time_to_pacer_ms`: Arm A median `154.60 ms`, p95 `284.01 ms`
    (inside pacer median `0.0075 ms`, p95 `0.0226 ms`) vs Arm B median `172.12 ms`,
    p95 `190.82 ms` (-32.8%; inside pacer median `0.0064 ms`, p95 `0.0234 ms`).
  - Remaining ~163 ms queue-to-pacer latency is back-pressure from host
    `LiveSceneWorldPlayer::drawScene` (`144.76 ms/World` Arm A, `159.60 ms/World`
    Arm B, `source_high_water=2`), isolating host `SceneSession::drawScene`
    optimization as the next throughput bottleneck. No `live_equivalence` or
    `live_replacement` status is promoted.

## SM13 — Unified guarded state-only scene pass over advancing gameplay, 2026-12-13

[NR.scene-guarded-pass](../scene-guarded-pass.md) composes all SM03–SM12
native-owned subsystems into one unified guarded scene pass
(`reconstruction/rendering/scene_guarded_pass.h`) and verifies it against
unmodified No-CD `40209ca7` across four multi-tick advancing `World 0x46afc0`
scenarios (10 advancing ticks per arm across `pristine`, `original`, `guarded`
and `omitted`) with zero original draw-queue submission (`scene+0x231 == 0`,
`0x6e8db0 == 0`).

The [isolated advancing comparison](../scene-guarded-pass-20261213.json)
(`SM13.scene-guarded-pass-20261213`, SHA-256
`756ba8eaa995c19cb7aa3bedb050fcfb65f5769960326cd01e859d452970aa34`, 24,479 bytes)
matched 50/50 guarded non-rendering boundaries, 50/50 pristine reference points,
10/10 zero-queue checks, 10/10 real downstream `0x4f13f0` placement checks,
10/10 real `0x4a3c70` cursor checks (`0`, `1`, `14`, `17`), 10/10 action-RNG
(`0x6e1ac8`) invariance checks, 8/8 omitted-arm gameplay divergences, 40
side-effect-free guard refusals and 18/18 corrupted-trace negative controls
covering movement/occupancy repair, stale effect unlink, local first-discovery
sight, active marker clear, mode-3 box selection, native SM10 occlusion with
dirty terrain edit, deferred CW/CCW camera rotation (`0x508a10`, `0x556330`),
real `0x4ff1d0` ambient water volume (`-4367 -> -4400`) and artifact/Raise-Dead
picking. Native `clang++` ASan/UBSan controls, SM03–SM12 replays and
`original/` manifest verification (2,927/2,927) all passed. Live
original-drawing bypass over a supported gameplay scenario remains open for
SM14; no historical or replacement status is promoted.

Earlier entries (2026-10 through 2026-12-13) live in
[archive-2026-10-to-12.md](archive-2026-10-to-12.md).
