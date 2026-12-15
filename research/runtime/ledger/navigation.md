# Navigation & Pathfinding Coverage Ledger

Record new pathfinding, tile movement, ordinary Move search, regional corridor,
and crowd navigation milestones here (newest first).

## 2026-12-15: `pathfinding_v1` v2 tactical spell stand-search (`0x42ed60`) & headless parity fixture

- **Implementation**: Bumped `pathfinding_v1` to `MNM_PF_VERSION = 2` (`HEADER_WORDS = 84`, adding `stand_applied`, `stand_pending`, `stand_declined`, `stand_full_retries`), added `MNM_PF_OP_STAND_SEARCH`/`MNM_PF_OP_STAND_LOS` and 16 stand-search continuation slots (`19..34`) in `apps/live-movement-replay/pathfinding_worker.cpp` + `spell_stand_search.hpp`, and hooked `0x40b257`/`0x40b3c1` in `runtime/rts-controls/pathfinding_guest.h` with `+10/+12` wrapped cell windowing and lossless `MNM_PF_NEED_FULL_MAP` undo/retry.
- **Verification**: `tests/test-stand-search-parity.py` (`367/367` LOS + `181/181` stand steps, zero rendering/Wine, RelWithDebInfo + ASan/UBSan), `tests/test-pathfinding-worker.py` (`4/4`), CTest `live-movement-replay` (`2/2`), `148/148` launcher/AI/owner unit tests, and `892/892` live Apple M1 OpenGL shadow matches (`0` mismatches, `0` declines, `0` full retries, `0` faults; SQLite evidence `research/runtime/native-ai-spell-stand-search-20261215.json`).

## 2026-12-15: Universal native ARM64 pathfinding takeover (`0x52a780` / `0x54b800` / `0x53e5e0`)

- **Implementation**: Added versioned `pathfinding_v1` wire (`protocols/include/mnm/pathfinding_v1.h`), zero-copy ARM64 worker (`apps/live-movement-replay/pathfinding_worker.cpp`, `mnm-pathfinding-worker`), guest hooks (`runtime/rts-controls/pathfinding_guest.h`), and launcher supervision (`tools/pathfinding_launch.py`, default `MNM_NATIVE_PATHFINDING=auto` on eligible Linux ARM64 resident launches; opt-out `MNM_NATIVE_PATHFINDING=0`). Covers `0x54b800` (`0x5131b3` cached `0x6c4bd0` & `0x51284d` fixed `0x690148`) with midpoint `init == 1` windowing, frontier-bbox `init == 0` windowing + lossless undo/retry, and multi-tick `MNM_PF_PENDING` continuations; plus `0x53e5e0` regional A* (`0x512f5c`, `0x521bfd`, `0x523825`, up to 4,096 regions) with cached static graph and zero-payload `MNM_PF_RF_DYN_ZERO`/`MNM_PF_RF_DYN_CACHED` dynamic reuse.
- **Verification**:
  - Unit & integration: `tests/test-pathfinding-worker.py` (`3/3`), CTest `live-movement-replay` (`2/2`), `tests/test-native-player-launcher.py` (`84/84`), `tests/test-campaign-ai-launch.py` (`41/41`).
  - Live shadow parity (Apple M1 hardware OpenGL, Celtic Swamp large, 20 s dwell, `rc=0`): `819/819` bit-for-bit matches (`0` mismatches, `0` declined, `0` timeouts, `0` faults, `1` full-map window retry recovered and matched; `98.8 µs` avg worker time).
  - Live apply (Apple M1 hardware OpenGL, 25 s dwell, `rc=0`, SQLite evidence `research/runtime/native-ai-pathfinding-takeover-20261215.json` sha256 `2b3fb37d...`):
    - Celtic Forest large I (`N=730` vs `N=731` baseline): `sched_52a780` median `0.043 -> 0.038 ms`, p95 `1.111 -> 0.893 ms` (`-19.6%`); `time_to_pacer` p95 `36.768 -> 32.330 ms` (`-4.438 ms`), p99 `43.577 -> 36.726 ms` (`-6.851 ms`), median `27.680 -> 28.051 ms`; `inside_pacer` median `22.261 -> 21.925 ms`, p95 `34.390 -> 31.646 ms`; `93` tile applied (`22` pending, `15` resumed, `5` full retries), `81` `0x53e5e0` regional applied, `1,393` evaluator regional applied (`69.2 µs` avg worker time, `0` faults/timeouts/declined).
    - Celtic Swamp large (`N=673`): `45` tile applied (`3` pending, `3` resumed), `53` `0x53e5e0` regional applied, `921` evaluator regional applied (`63.4 µs` avg worker time, `0` faults/timeouts/declined).
- **Remaining boundaries**: First-tick static regional graph upload (~4,096 regions) and occasional `tile_full_retries` still copy ~1.9–2.0 MB once per event (`sched_52a780` max ~8.1 ms on cold upload); `0x518420` minor scheduler work remains in PE32.

Earlier entries (2026-10 through 2026-12-13) live in
[archive-2026-10-to-12.md](archive-2026-10-to-12.md).
