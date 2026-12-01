# Native minimap composition

## Minimap reply notifications

On little-endian Linux, V5 shared-light composition uses notifications by
default. Set `MNM_MINIMAP_REPLY_WAKE=0` to force polling. V1 and V4 use polling
by default and accept `MNM_MINIMAP_REPLY_WAKE=1` to enable the same sidecar.
The native worker publishes
the response sequence before writing to the private notification file. PE32
rearms the directory notification and checks the shared response sequence.
A missing notification costs at most one requested 2 ms wait before polling
resumes for that reply. Setup, notification and rearm failures retain the polling
route under the same 75 ms deadline. The existing timeout handling retains the
immutable outstanding slot and forwards to the PE32 minimap fallback.

In three matched Apple M1 Quick Battles, 888 updates per mode showed mean
reply elapsed of 1.35 ms with polling and 0.79 ms with notifications. The
typical matched block saved 0.53 ms from World return to pacer entry.
Median full ticks stayed near 50 ms. Engine-thread CPU after World return
averaged 5.85 and 6.15 ms, with uncertainty spanning zero. The default is
based on the recurring elapsed time after World return.

A fresh V5 Quick Battle with the override unset completed 108 World returns
and 108 minimap commits with the sidecar active. The run ended at diagnostic
close. Release and sanitizer controls matched the same ordered writes and
refusals with the default and with explicit polling.
[Matched timing and default activation checks](minimap-reply-wake-default-20261201.json).

The earlier opt-in trial used four alternating windows in one Apple M1 Celtic Forest Two Quick Battle
matched 174 polling replies and 170 notification replies to the original
engine tick. Mean reply elapsed time fell from 1.09 to 0.64 ms and p95 from
2.04 to 1.27 ms. The original queue-return-to-pacer span averaged 8.09 and
7.81 ms elapsed, with 5.80 and 6.12 ms of engine-thread CPU, respectively.
The arms saw different live combat and rendering work. The comparison
supports a reply-latency improvement in that run.

The original cast 12 player summons and recorded 60 cross-owner melee hits.
All 948 Worlds and minimap commits returned before the diagnostic close.
Release and sanitizer worker controls matched ordered words and refusals
in both modes. The focused wait model covers early and unrelated wakes,
notification failure, rearm failure, missing notification and deadline wrap.
[Timings, controls and replay](minimap-reply-wake-20261201-checks.json).

## V4 portable visibility

The [V4 channel](../formats/minimap-visibility-v4.md) sends the published light
samples and fog controls for the same minimap update. The portable worker
produces the visibility flags and uses them for terrain and creature markers.
The native World terrain planner uses the portable paired-layer reader for
light from its own committed frame. The engine remains the source of published
light and refresh timing for these live paths.

V4 preserves the original view-specific policies. The minimap uses the exact
full signed concealment value. World terrain uses its existing shade and
visibility overrides. The local fallback resolves the samples in a separate
buffer, so a timed-out worker can finish reading its immutable request.

Release and ASan/UBSan matched 106 V4 compositions and 161,293 ordered writes
per build, with 12 malformed requests refused. These controls exercise signed
light, fog transitions, creature layer samples, and same-size reloads. The
local i386 fixture renewed 63 original terrain comparisons, one forwarded
refusal, and 7,168 ping comparisons. The current World planner matched four
retained original pre-visibility frames.
[Worker controls](minimap-v4-visibility-worker-20261129.json) ·
[Original fallback controls](minimap-v4-visibility-original-20261129.json) ·
[World field replay](visibility-world-field-controls-20261129.json).

The private saved-battle comparison was stopped twice by the 10 GiB storage
guard during startup. The V4 live visibility comparison is pending.
[Initial run](minimap-v4-visibility-live-20261129.json) ·
[Retry](minimap-v4-visibility-live-retry-20261129.json) ·
[Prior replay applicability](minimap-v4-visibility-applicability-20261129.json).

## Shared light with World

When the cached World planner is staged, the default minimap worker can
request the same complete published light field through V5. The engine
still controls projection, fog, history, marker admission, and Unlock.
The [shared channel](../formats/published-light-v1.md) documents the
identity and the fallbacks.

## Committed redraw handoff

The V4 inline and V5 shared-light routes send the same ordered terrain,
outer diamond border, camera corners, cell markers, creature markers and
pings to the portable C++ worker. The checked destination lease must
successfully apply the full reply before any of the original walks can
be skipped.

The camera splices return through their verified original epilogues after
the original terrain call and origin preparation. This skips the cell
drawing walk while leaving the outer marker-table reset at `0x555c6e` in
place. The outer creature call at `0x555c69` updates the two original grid
fields and skips the creature walk. The ping handoff at `0x555cb2` rejoins
at `0x555cf6`, where the engine advances the original phase. Click
conversion, earlier ping list updates, later UI draws, and Unlock remain
with the original caller. A refused or late worker request takes the
original walks, and `compose-compare` runs them for the live comparison.
The shared-light fallback unpacks the checked original light planes into
a private buffer and uses the same local terrain writer as an inline
request. This also keeps the worker's outstanding request immutable.

### Active pings and rectangular border

For an interior ping ring, the adapter checks the bounded row range and
exact write count for the phase. The C++ worker walks and draws the ring.
Rings that touch the diamond edge use the existing point-by-point
preflight for clipping and row binding. The worker draws them in the same
ordered batch after the cell and creature markers.

The original fog loop reads a linear word offset into its fully owned
background. A rectangular grid can put that offset in an adjacent
physical row. The native worker and local fallback check the full
allocation before reading that word. Destination stores still use their
checked coordinates and original surface ownership.

A private 80×100 map with two test-inserted pings matched 8,408 ordered
writes in the first complete border redraw. The default path committed
the same layout. The World renderer stopped both rectangular journeys
after that redraw. On the stock map, Quick Battle returned from both
World visits and reached normal Quit. [Live comparisons and inputs](minimap-live-layers-20261129.json).

### Rectangular World delivery

The resident World recorder used to refuse the outer border at the camera
producer, even when the minimap batch matched. Operation 24 now carries
the border condition from object offset `+0x6207`, tested by the original
view-zero camera routine at `0x55280b`. The C++ replay
draws the border before the corners, then applies the later marker
operations in their recorded order. A zero flag preserves the meaning of
earlier recordings.

The private 80×100 Greek Forest Quick Battle completed two World visits,
Results and normal Quit in both modes. Comparison matched 1,455,776
ordered 16-bit writes across all 173 redraws. The default V5 compositor
committed all 141 redraws with zero PE32 fallbacks. All observed redraws
used orientation zero and included the outer border.

### Pings from original gameplay

The first Celtic campaign's original `PORTAL` event generated a ping on
redraw 20 after 19 redraws with an empty list. A private test script
scheduled the event at the existing CF54 PoP location to make deployment
repeatable. The engine created the portal and updated its ordinary ping
list. The fixture supplied neither ping coordinates nor list entries.

Comparison matched 407,364 ordered writes across 63 redraws, including
44 with the active ping. The default V5 path committed all 58 redraws,
including 39 with the active ping, with zero PE32 fallbacks. Both runs
observed phases 1–15 and reached normal Quit. Live execution used an
AArch64 Linux host with the original No-CD engine.

An unmodified retained save supplied two game-created pings in all nine
observed orientation-three redraws after the original Load. The save
loaded and presented through the native renderer. The run stalled on
return to the Realm screen and yielded no completed PE32 comparison
profile. Stock save pixel parity remains open.

[Live report](minimap-rectangular-game-pings-20261130.json) ·
[Retained inputs](minimap-rectangular-game-ping-inputs-20261130.bin).

After the V2 terrain-light default landed, the exact combined launcher
repeated both default journeys. It committed all 147 rectangular
redraws and all 61 Celtic redraws, including 42 with the active ping.
Both reached normal Quit with zero minimap or lighting fallbacks. The
first combined campaign attempt lost its menu adapter before entering
World. The comparison figures above come from the earlier checked
feature tree. [Combined default validation](minimap-terrain-light-v2-combined-default-20261130.json).

## V3 border, ping and marker coverage

The [V3 channel](../formats/minimap-composition-v3.md) extends the default
batch to the diamond border and active pings, and raises the cell-marker
limit from 64 to 255. PE32 prepares the same visibility and ping phase and
retains input, state mutations, list retirement and Unlock. The initial V3
adapter skipped the ping pixel body at `0x555ce4` after a checked commit.
A failed or refused reply leaves the original writers available.

The release and ASan/UBSan worker controls compare 98 composed requests and
153,436 ordered reply entries per build. They exercise 255-marker batches,
the border and overlapping ping writes in both formats, all terrain and
outline orientation pairs, and ten malformed requests. The freestanding
FEX fixture compares 7,168 full surfaces against unmodified No-CD ping
entry `0x556380` across four rotations, 16 phases and two diamond heights.
It also repeats 63 original terrain/splice comparisons and one forwarded
refusal. These controls leave ordinary live border and ping admission,
natural marker overflow, and live x86-64 acceptance pending.
[Worker controls](minimap-v3-edge-controls-20261129.json) ·
[Original comparison](minimap-v3-original-20261129.json).

## V2 implementation and live evidence

`./run-native.sh` selects composition on little-endian Linux with normal batch
stores. The worker builds for the host architecture.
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
The V2 handoff forwarded outer borders, unsupported marker layouts and
active ping lists. Set `MNM_MINIMAP_HOST=off` for the PE32 minimap writer.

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
per measured update in that pilot. The launcher selection is tested on
ARM64 and x86-64 Linux. Live timing is available for ARM64.
[Live timing](native-minimap-composition-live-20261129.json)

The original i386 compatibility route matched 63 terrain and caller-state
cases and the forwarded refusal. [Compatibility check](native-minimap-default-i386-final-20261129.json)

`compose-compare` leaves writes to the PE32 terrain and overlay writers. It
checks the ordered footprint and final RGB565 words at `0x555c6e`, just after
the selected passes on the locked main UI surface. The original caller can
draw more UI before Unlock. A trace from the earlier comparison boundary
showed that all 10,141 writes agreed even though the later surface snapshot
contained different words. [Boundary investigation](native-minimap-default-footprint-20261129.json)

The live ARM64 comparison at the selected boundary matched 8,562,364 entries
over 844 updates. It covered all four rotations, two live visibility masks
with 1,297 and 1,301 hidden cells, and a same-size save reload that advanced the
background generation. A Workshop minimap click moved the original camera
center from `[18, 39]` to `[90, 46]`.
[Saved-battle parity](native-minimap-default-selected-20261129.json)

The public ARM64 launcher selected composition with no minimap override in a
private saved-battle replay using the pinned prebuilt Qt renderer. All 796
observed updates used the complete composition. The replay covered the same
rotations, camera click and reload, and closed normally.
[Default launcher replay](native-minimap-default-public-20261129.json)

The current paired ARM64 replay kept 288 terrain-only and 289 composed
advancing ticks. Both arms used the same original process and saved route.

| Time per update | Terrain-only | Composition |
| --- | ---: | ---: |
| Input capture, mean | 0.113 ms | 0.151 ms |
| Worker round trip, mean | 1.324 ms | 1.263 ms |
| Native raster, mean | 0.232 ms | 0.228 ms |
| Checked commit, mean | 0.570 ms | 0.592 ms |
| Minimap CPU, mean | 2.71 ms | 2.28 ms |
| Minimap wall, mean | 4.12 ms | 4.08 ms |
| Minimap wall, p95 | 6.52 ms | 6.55 ms |
| Advancing engine tick, mean | 56.55 ms | 57.49 ms |
| Advancing engine tick, p95 | 75.81 ms | 75.85 ms |

[Current paired timing](native-minimap-default-timing-20261129.json)

The V2 saved-battle route used the admitted overlay geometry and retained the
PE32 path for outer borders and active pings. Live x86-64 validation remains
open.

Launcher controls exercise the default with simulated ARM64, x86-64, i686 and
RISC-V host identifiers, explicit overrides, and the Linux and byte-order
requirements. The live pixel and timing evidence was collected on ARM64.
[Default selection controls](native-minimap-default-all-linux-launcher-20261129.json)
