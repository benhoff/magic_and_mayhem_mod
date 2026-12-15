# Creature AI & Combat Coverage Ledger

Record new creature AI, task selection, targeting, casting, and combat
validation milestones here (newest first).

## 2026-12-15: Dual-brain `0x4766b0` native scoring + `k6`/`k8`/`k9`/`k13` regional A* takeover (`0x415c40`)

- **Implementation**: Extended `MNM_PRIMARY_AI_NATIVE` (`runtime/crowd-navigation/stages.h`, `runtime/crowd-navigation/ai_energy_eval_guest.h`) to both strategic AI brains (`brain0` `0x690600` and `brain1` `0x644550`) and added a `0x477060` training-epoch model cache so unchanged models skip per-call 200 KB weight rescans and `VirtualQuery` sweeps. Routed strategic AI evaluator regional A* searches (`k6` `0x431ce0`, `k8` `0x434500`, `k9` `0x4369d0`, `k13` `0x43b4c0`) through `mnm-pathfinding-worker` (`MNM_PF_OP_EVAL_REGIONAL`, `protocols/include/mnm/pathfinding_v1.h`, `runtime/rts-controls/pathfinding_guest.h`) with 16 independent pending-continuation slots, zero-payload regional dynamic caching, and fail-closed PE32 fallback.
- **Shadow parity (Apple M1 hardware OpenGL, Celtic Swamp large, 20 s dwell, `rc=0`)**: `ai-energy-v1.bin` `68/68` raw + normalized bit-for-bit matches (`0` disagreements, `49/71` cache hits); `pathfinding-v1.bin` `819/819` bit-for-bit matches (`0` mismatches, `0` declined, `0` faults).
- **Live apply & benchmarks (Apple M1 hardware OpenGL, 25 s dwell, `rc=0`, SQLite evidence `research/runtime/native-ai-pathfinding-takeover-20261215.json` sha256 `2b3fb37d...`)**:
  - Celtic Forest large I (`N=730` vs `N=731` baseline): `time_to_pacer` p95 `36.768 -> 32.330 ms` (`-4.438 ms`), p99 `43.577 -> 36.726 ms` (`-6.851 ms`), median `27.680 -> 28.051 ms`; `inside_pacer` median `22.261 -> 21.925 ms`, p95 `34.390 -> 31.646 ms`; `395` native `0x4766b0` applications (`365/474` cache hits, `0` disagreed) and `1,393` native `k6`/`k8`/`k9`/`k13` regional searches (`0` faults).
  - Celtic Swamp large (`N=673` vs `N=721` baseline): `tick_to_maint_ai` p95 `7.559 -> 7.155 ms` (`-0.404 ms`); `110` native `0x4766b0` applications (`137/149` cache hits, `0` disagreed) and `921` native `k6`/`k8`/`k9`/`k13` regional searches (`0` faults); note Quick Battle RNG produced a busier battle in the takeover arm (`maint_509e50` p95 `10.175 ms` vs `0.660 ms` baseline; `time_to_pacer` median `48.663 ms` / p95 `66.690 ms` vs `37.715 ms` / `45.042 ms`, `inside_pacer` median `0.300 ms` / p95 `25.919 ms` vs `12.244 ms` / `30.130 ms`).
- **Remaining boundaries**: `brain1` tactical spell-casting voxel/LOS search (`0x42ed60` -> `0x40ad00` -> `0x57c730`) inside `0x4571c0`, `0x45ff50`, and `0x45f230` remains in PE32 and accounts for the remaining `4–7 ms` p95 in `0x415c40`.

Earlier entries (2026-10 through 2026-12-13) live in
[archive-2026-10-to-12.md](archive-2026-10-to-12.md).
