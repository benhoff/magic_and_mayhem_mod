# Rendering & SceneSession Coverage Ledger

Record new rendering, `SceneSession`, World/canvas drawing, picking, and
OpenGL/Qt presentation milestones here (newest first).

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
