# Native minimap composition pilot

`MNM_MINIMAP_HOST=compose ./run-native.sh` selects the bounded pilot on a
supported little-endian Linux host. The worker builds for the host architecture.
The [V2 request](../formats/minimap-composition-v2.md) groups terrain, camera
corners, cell markers and creature markers in their original draw order.
PE32 supplies the prepared colours, signed visibility decisions, camera state
and ordered marker inputs. Click-to-world remains in the original engine.
The native worker returns one completed set of writes. The checked surface provider
commits them under one lease, and the original Unlock sends the finished
surface changes through the host UI stream.

The signature-checked dispatcher at `0x555c3c` binds the current update.
The terrain splice at `0x553a6f` snapshots the marker list before the
original clear and checks creature row addresses against the owned stride.
The overlay splices
retain their caller state handling and skip stores for the admitted batch.
The adapter clears that state before the main-surface Unlock at `0x555ded`.
Outer diamond borders, unsupported marker layouts and active ping lists
use the existing path. The public default remains the V1 terrain worker.

The ARM64 release and ASan/UBSan controls each compare 66 full updates and
64,284 ordered reply entries against the recovered C terrain and overlay
writers. They cover overlapping cell and creature markers, RGB565 and
RGB555, separate outline and terrain orientations, changing fog, a same-size
background change and six malformed overlay requests.
[Current worker checks](native-minimap-composition-worker-20261129.json)

On a synthetic 100×100 update with eight cell markers and twelve creatures,
160 samples per arm interleaved the terrain request and the full bundle.
The current ARM64 run measured median worker raster of 0.121 ms for terrain
and 0.106 ms for composition. An earlier run measured 0.146 ms and 0.155 ms.
The corresponding host-only median round trips were 0.336 and 0.329 ms in the
current run. These timings cover the worker and host polling. PE32 capture,
surface commit, UI delivery and engine tick cadence require the live replay.

`compose-timing` interleaves the existing ARM64 terrain path and the bundled
path in one saved-battle process. The measured minimap call includes the
outer Unlock. A refused selected update invalidates the timing comparison.

The live ARM64 run completed all 391 worker updates, including 195 bundled
replies. The advancing tick join retained 170 terrain-only and 169 composed
samples. The route used orientation 2 and a fixed mask with 1,301 hidden cells.

| Mean time | Terrain-only | Terrain and overlays |
| --- | ---: | ---: |
| Prepared input capture | 0.211 ms | 0.274 ms |
| Worker round trip | 1.899 ms | 1.592 ms |
| Worker raster | 0.249 ms | 0.251 ms |
| Checked surface commit | 0.770 ms | 0.875 ms |
| Original minimap call CPU | 3.71 ms | 3.91 ms |
| Original minimap call wall | 7.15 ms | 7.45 ms |
| Advancing engine tick wall | 97.03 ms | 98.09 ms |

The full bundle added 0.20 ms of engine CPU and 0.29 ms of minimap wall time
per measured update. It remains opt-in. The launcher selection is tested on
ARM64 and x86-64 Linux. Live timing is available for ARM64.
[Live timing](native-minimap-composition-live-20261129.json)

The original i386 compatibility route also matched 63 terrain and caller-state
cases and the forwarded refusal. The selected overlay writes are compared in
the worker controls. Full live pixel comparison, changing fog and additional
providers remain open. [Current fallback check](native-minimap-composition-i386-20261129.json)
