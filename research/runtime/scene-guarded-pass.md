# SM13 — Unified guarded state-only scene pass over advancing gameplay

## Result

All SM03–SM12 native-owned scene subsystems have been composed into a single
freestanding guarded pass
([scene_guarded_pass.h](../../reconstruction/rendering/scene_guarded_pass.h))
and compared against the unmodified No-CD `40209ca7` `World 0x46afc0` advancing
loop with zero original draw-queue submission (`scene+0x231 == 0`, `0x6e8db0 == 0`).

Across four integrated multi-tick advancing scenarios (10 advancing World ticks
per arm across `pristine`, `original`, `guarded` and `omitted`), the unified
guarded pass matches all 50 non-rendering boundaries (`[0x5d8000, 0x800000)`
projecting only the accounted SM09–SM12 rendering-only regions), all 50 pristine
reference comparisons, all 10 real downstream placement (`0x4f13f0`) checks, all
10 real cursor (`0x4a3c70`) checks, all 10 action-RNG (`0x6e1ac8`) invariance
checks and all 10 zero-queue-submission checks, while the `omitted` arm diverges
on 8 gameplay-coupled axes (occupancy/placement, stale effect unlink, sight
discovery, active marker clear, box selection, deferred CW/CCW rotation,
ambient water audio and artifact/Raise-Dead picking).

## Integrated advancing-gameplay scenarios

| Scenario | Ticks | Combined SM03–SM12 behaviors verified |
| --- | ---: | --- |
| `gAdvanceMovePick` | 3 | Moving/spawning creature (`0x48f690`, `0x50fae0`, `0x510010`, `0x512460`, `0x506d30`), occupancy bit-0 repair & SM07 repaired-bit persistence across `0x4f13f0` placement (`3 -> 3 -> 2` vs `omitted 1 -> 1 -> 0`), native visual history (`+0x754` untouched), creature -> ground hover transition & `0x4a3c70` cursor. |
| `gSightEffectAndBox` | 2 | Stale inactive effect unlink (`0x49bd20`), local first-discovery sight propagation (`0x506220`, `0x466870`, `0x508ca0`), active target-marker clear (`0x52ab80`), stale `actor+0x74` clear -> mode-3 box select (`actor+0x74 = 1`, `0x656600 = 0`, real `0x4a3c70 == 14`). |
| `gOccludeRotateAndWater` | 3 | 4×4×2 map with native SM10 3-bit terrain occlusion sweep (zero PE32 occlusion-bit writes), water-layer `nonWaterCount` (`4 -> 4 -> 3` after dirty terrain edit) driving real `0x4ff1d0` ambient water volume (`-4367 -> -4367 -> -4400` dB*100), and deferred CW (`0 -> 1`) -> steady (`1`) -> CCW (`1 -> 0`) camera rotation (`0x508a10`, `0x556330`). |
| `gArtifactTieAndRaiseDead` | 2 | 30px proximity artifact pick (`hoverKind == 3`, `0x6dbea4`, real `0x4a3c70 == 17`) while dead creature is ineligible, followed by wizard selecting Raise Dead (`spell == 52`) making the dead creature eligible and picked (`hoverKind == 2`, `0x656600`). |

## Validation

The [isolated advancing comparison](scene-guarded-pass-20261213.json) runs four
multi-tick scenarios across four arms (`pristine`, `original`, `guarded`,
`omitted`) over 10 advancing World (`0x46afc0`) ticks per arm:

| Check | Result |
| --- | ---: |
| Guarded non-rendering boundaries matched | 50 / 50 |
| Pristine original reference comparisons | 50 / 50 |
| Zero original draw-queue submission checks (`scene+0x231 == 0`, `0x6e8db0 == 0`) | 10 / 10 |
| Real downstream placement (`0x4f13f0`) matches | 10 / 10 |
| Real downstream cursor (`0x4a3c70`) matches | 10 / 10 |
| Action RNG (`0x6e1ac8`) invariance checks | 10 / 10 |
| `gAdvanceMovePick` / `gSightEffectAndBox` / `gOccludeRotateAndWater` / `gArtifactTieAndRaiseDead` | 3 / 2 / 3 / 2 |
| Omitted-arm gameplay divergences confirmed | 8 / 8 |
| Side-effect-free guard refusals | 40 |
| Corrupted trace & witness negative controls rejected | 18 / 18 |

Standalone ASan/UBSan native controls (`clang++` on
[scene-guarded-pass.cpp](../../tests/scene-guarded-pass.cpp)) and SM03–SM12
replay checks all passed, and `original/` verified cleanly (2,927/2,927 files)
before and after recording.

## Limits and reproduction

- **Scope boundary:** Isolated i386 advancing-World (`0x46afc0`) fixture on
  No-CD `40209ca7` with stubbed `GetAsyncKeyState` (`0x5c5290`), neutral
  movement isolation probes and silent audio manager (`audioMgr+0x1c == 0`).
  Live DirectDraw/DirectSound runtime injection and live original-drawing bypass
  over a full supported gameplay scenario remain pending for SM14.
- **Immutable record:** `SM13.scene-guarded-pass-20261213` at
  [scene-guarded-pass-20261213.json](scene-guarded-pass-20261213.json)
  (SHA-256 `756ba8eaa995c19cb7aa3bedb050fcfb65f5769960326cd01e859d452970aa34`,
  24,479 bytes in SQLite evidence storage).
- **Replay:**
  `python3 -B tools/test-scene-guarded-pass.py --replay research/runtime/scene-guarded-pass-20261213.json`
