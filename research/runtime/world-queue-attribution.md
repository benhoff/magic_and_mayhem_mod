# World queue replay and timing

The resident No-CD route still executes the original `0x5002a0` World
consumer with native raster and surface services. This diagnostic observes
the existing queue, producer and native acknowledgement boundaries.

The existing consumer comparison supplies
[`consumeMutableWorldRows`](../../reconstruction/rendering/world_mutable_consumer.hpp).
The independent [first-World comparison](rendering-first-world-closeout-20261107.md)
supplies ordered raster and pixel expectations for its own historic captures.
The live queue witness adds entry row values, projection and clipping globals,
and the original exit row Y and clip metadata from one call. Private source
addresses are converted to local identities, so no captured address can be
dereferenced by native replay.

## Results

The [saved battle capture](world-queue-replay-live05-20261125.json) supplied one
ordinary World queue. The [retained comparison](world-queue-result01-20261125.json)
matched all 3,123 entry and exit rows, all 3,732 direct raster argument/AX
witnesses and all 24 clip changes in interleaved order. It also compared the
caller-visible clip and return state represented by the probe. The native
walker used recorded lower-raster AX. CPU and software OpenGL rendered
the same joined source requests and agreed on every one of the 480,000 RGB565
words. The historical original-pixel comparisons cover their own captures.
This experiment checks the captured queue state and two native pixel outputs.
Virtual objects, trails, callback effects beyond the witnessed fields, full game
state and independent original pixels need additional observations.

The [coarse timing run](world-queue-timing-live03-20261125.json) used the same
saved inputs, retained Qt host and probe DLL. Its marked gameplay window contains
471 World queue samples and 459 complete update partitions after the update
profiler's warm-up. The following means are milliseconds per World on the
engine thread. Wall time also includes scheduling and time spent waiting.

| Interval | CPU | Wall |
| --- | ---: | ---: |
| Entry setup | 0.17 | 0.27 |
| Original walk and its nested callbacks | 24.59 | 28.17 |
| Batch close, packing and checksums | 2.76 | 3.63 |
| Publish through native acknowledgement polling | 12.14 | 14.93 |
| Acknowledgement through return | 0.76 | 1.05 |
| Whole queue | 40.42 | 48.04 |

Mean CPU outside the pacer was 79.35 ms per complete update. All 479 observed
consecutive advancing update intervals exceeded 50 ms and the 95th percentile
was 153.45 ms. Mean cadence was 9.79 Hz. The earlier approximately 19.7 Hz
call-body window is a different run. There is no paired current probe-off
control for this timing. The failed dense timing arm added a clock call to each
callback edge and substantially changed cadence. Its residual cannot establish
exclusive walk CPU.

The largest measured component is the walk and its callbacks. The existing
native reply wait is the clearest independently measured interval to test for
CPU reduction. An event-signalled acknowledgement would test that boundary
while preserving sequence, timeout and reply validation. A paired test should
measure outside-pacer CPU and the fraction of advancing updates over 50 ms
before judging latency or comparing a live walker. This diagnostic applied no
production replacement.

The [combined-tree replay](world-queue-combined-replay-20261126.json)
rebuilt the native targets with the ordered small-sprite snapshot change
and repeated the complete queue and pixel comparisons. The timing values
remain tied to the retained live binaries.

## Run

Use a stopped owned checkout and the independently hash-verified host and save
companions from [the queue/pacer timing fixture](navigation-call-bodies.md).
Run the original manifest checks around acquisition. The launcher does those
checks, creates a private desktop and save copy, and retains the source and
execution receipts in SQLite.

```sh
clang++ -std=c++20 -O2 -Wall -Wextra -Werror \
  apps/world-queue-replay/main.cpp -o working/build/world-queue-probe/replay
python3 -B tests/test-world-queue-probe.py

python3 -B tools/test-crowd-navigation-live.py \
  --main-root /path/to/main-checkout \
  --output working/tests/world-queue-replay-new \
  --report research/runtime/world-queue-replay-new.json \
  --seed-save working/queue-probe-inputs/navigation.sav \
  --shell working/queue-probe-inputs/mnm-qt-shell \
  --arm original \
  --controller tools/world-queue-controller.py \
  --controller-fixture tests/fixtures/navigation-active-route.json \
  --world-queue-probe 2
```

Use the storage reservation wrapper around the live command. Mode 2 retains the
first admitted queue and a two-World resident source prefix. Supply its
`resident-world/world-queue-probe.bin` and `world-source.bin` to
`tools/replay-world-queue.py --trace … --archive … --walker …`. The comparison
links the captured low AX, arguments and sequence to the actual resident request.
The walker receives recorded backend returns. Its direct calls and exit state
are therefore checked at the recorded service boundary. Independently resolving
nested callbacks, proving original pixels and joining the HUD/finalizer remain
separate obligations.

For timing use probe mode 1 with `--profile-stages`, a fresh output/report path
and the same host and seed. The optional CMake switch
`-DMNM_QUEUE_PIXEL_REPLAY=ON` builds `world-queue-pixels` with the Qt shell's
resident renderer. With the standalone walker, a working Xvfb and verified
game assets, run `tools/analyze-world-queue-probe.py` with both SQLite
acquisition records to verify the replay, RGB565 plane, CPU and cadence in
one report. Use a fresh ignored output directory.

Mode 3 is retained to reproduce the failed dense measurement. Mode 1 records six
boundaries per World and mode 3 also measures adapter-entry callbacks. The
profiler starts at generation 48, retains up to 512 turns and writes its bounded
trace on process detach. Detailed timing measures nested callbacks and adds
observable clock overhead to every instrumented callback. Compare coarse and
detailed measurements before attributing the residual to traversal.

| Interval | Included work |
| --- | --- |
| Entry to walk | Queue adapter entry setup and protected destination admission |
| Walk to return | Original traversal, nested services and producer callback work |
| Return to publish | Close and pack the batch and compute its checksums |
| Publish to ACK | Time through the native reply wait, including polling |
| ACK to done | Validate the reply, bind native output, emit return and advance the slot |

The independent queue and pacer probes supply the entered update windows needed
for CPU outside the pacer. Elapsed World-to-World timing includes pacing and
scheduling. CPU and wall metrics are reported separately. Sample means don't
establish individual-call CPU tails, whole-game performance or a causal speedup.

## PE32 source checksum

The continuous producer scans the owned source bytes before publishing their
slot. On PE32 with SSE4.2 it computes CRC-32C over three adjacent 2 KiB
chunks at a time, then joins their states using the reflected Castagnoli
recurrence. This lets independent CRC instructions overlap. The short tail
uses the existing serial instructions. The same published digest, prefix
identity and receiver validation apply. The portable fallback and x86-64 and
ARM64 implementations keep their existing paths.

The focused PE32 fixture compares the initial captured source, a synthetic
4,842,819-byte payload, individual state-transform bits, unaligned starts
and lengths spanning the first two lane boundaries with the portable
recurrence. It times the old and new hardware loops in alternating order.
To reproduce it with local evidence, run

```sh
python3 tools/test-world-queue-crc.py \
  --archive research/runtime/world-queue-replay-live05-20261125-artifact-45.bin \
  --output working/tests/world-queue-crc-controls \
  --report research/runtime/world-queue-crc-controls-new.json
```

Live timing uses the shorter [signalled-reply fixture](../../tests/fixtures/world-reply-wake-route.json)
and mode 1 with call stages. The three launches bind the same host, seed and
scene inputs. The scene DLL changes only with the checksum header. The
comparison uses the first common number of queue samples inside the two
engine-clock markers. Accepted update cadence and CPU outside the pacer use
the full marked windows.

[Matched live results](world-queue-crc-comparison-20261126.json) cover 777
queue samples per launch. Mean source size was 4.82–4.84 MB. Milliseconds
are per World on the engine thread, except the last column.

| Launch | Pack and checksum CPU | Walk and callback CPU | Whole queue CPU | Advancing Hz |
| --- | ---: | ---: | ---: | ---: |
| Opening serial control | 1.38 | 9.73 | 11.43 | 19.96 |
| Parallel PE32 checksum | 0.72 | 10.14 | 11.22 | 19.58 |
| Closing serial control | 1.74 | 10.68 | 12.84 | 19.00 |

The scoped mean savings are 0.84 ms of CPU and 0.74 ms of elapsed time in
packing and checksum. The controls differed substantially in full-frame
cost and late updates. These runs establish the packing-stage gain on the
recorded route. Whole-frame speedup and tail improvements remain unqualified.

The [focused PE32 controls](world-queue-crc-controls-20261126.json) matched the
portable CRC over 5,938,235 captured World-source bytes. The synthetic
4.84 MB benchmark took 1.23 ms with the serial loop and 0.45 ms with three
lanes. Both ARM64 dispatch controls and the five queue-probe tests passed.

## From World queue return to the pacer

Three saved-battle sessions used the same signalled resident World fixture and
12 living actors. They recorded 756, 803 and 757 complete updates inside the
paired F11 markers, with zero excluded intervals. Engine thread CPU uses
`GetThreadTimes`. Each mean includes nested work and observation overhead.
Individual updates are too coarsely quantized for per-call CPU percentiles.

| Work after the queue returns | Final CPU per update | Range across three launches |
| --- | ---: | ---: |
| Scene surface and overlay cleanup | 1.28 ms | 1.13–1.28 ms |
| Finish the main scene method | 0.04 ms | 0.02–0.04 ms |
| Scene caller follow-up at `0x46ec30` | 13.22 ms | 10.66–13.22 ms |
| Remaining message dispatch and pacer entry | 0.17 ms | 0.14–0.27 ms |
| **Total** | **14.72 ms** | **11.96–14.72 ms** |

The whole-screen copy at `0x46b9fc → 0x58bf40` ran earlier in every
update and averaged 0.04–0.08 ms CPU. The final launch split `0x46ec30`:

| Work inside the scene follow-up | Final CPU per update |
| --- | ---: |
| First conditional interface group | 1.65 ms |
| Minimap update and draw at `0x555990` | 11.27 ms |
| Adjacent conditional call at `0x4dac90` | 0.08 ms |
| Other setup, interface calls, tooltip, overlay and copy drain | 0.22 ms |

The minimap call includes the known [orientation dispatch and overlay
writers](native-minimap-live.md). Its caller transfers at `0x46edc4` and returns
at `0x46edc9`. In the second run the two adjacent branches were timed together
at 9.08 ms CPU. In the final run the minimap window alone contained roughly 77%
of the measured time from queue return to pacing. The [native pixel
counters](world-spans-minimap-counter-summary-20261126.json) show 850 terrain, 9,350
cell, 4,250 creature and 850 view-zero camera native admissions in the final
session with zero forwards across those seven hooked routes. These counters
include startup outside the measured window. Original minimap preparation,
composition and lifecycle still run around the active native pixel writers.
A follow-up can split terrain input preparation and paint from cell/creature
overlays, composition and locking before choosing a cache or a narrower change.

## World traversal callback share

Mode 4 samples the elapsed duration of outer producer C bodies during the
walk on the owning thread. Half of the World generations run without
per-callback clocks. The other generations interleave pseudo-random 1/32 and
1/64 cohorts. Each estimate subtracts a measured empty clock pair and weights
the selected sum by its inverse selection rate. In the final session about
3,890 outer callback entries were eligible per World. There were 23,015 timed
calls in the 1/32 cohort and 11,376 in the 1/64 cohort.

| Launch | Walk elapsed and estimated C bodies at 1/32 | Walk elapsed and estimated C bodies at 1/64 | Walk CPU without per-callback timing |
| --- | ---: | ---: | ---: |
| First | 13.37 / 12.80 ms | 12.94 / 12.38 ms | 12.30 ms |
| Follow-up | 10.34 / 10.01 ms | 10.46 / 9.85 ms | 10.02 ms |
| Final | 13.15 / 12.95 ms | 13.17 / 12.70 ms | 12.35 ms |

The sampled bodies account for about 94–99% of their cohort's elapsed walk.
The remaining 0.2–0.6 ms includes traversal, assembly entry and return work,
unhooked helpers, original forwarded bodies and sampling effects. This residual
is approximate. The measurement provides no exact walker-only CPU total and
does not predict a port's speedup. A walker swap retaining the same callbacks
has a small measured target here. Reducing repeated callback preparation or
the number of C crossings has more room within the queue. The minimap is the
strongest separately measured optimization boundary on this route.

[First launch](world-spans-first-20261126.json) ·
[Follow-up](world-spans-followup-20261126.json) ·
[Individually timed minimap and adjacent call](world-spans-final-20261126.json).
The launches pin their own diagnostic source versions. They reproduced a
similar distribution with different aggregate frame cost.

To reproduce the final diagnostic in an owned checkout with the retained host
and seed, including its two sidecars, run:

```sh
python3 tools/test-crowd-navigation-live.py \
  --main-root /path/to/main \
  --output working/tests/world-spans-new \
  --report research/runtime/world-spans-new.json \
  --shell working/inputs/mnm-qt-shell \
  --seed-save working/inputs/navigation.sav \
  --arm original --profile-stages --world-queue-probe 4 \
  --controller tools/world-queue-controller.py \
  --controller-fixture tests/fixtures/world-reply-wake-route.json --seconds 180
```

## Terrain callback publishing (2026-11-26)

The sampled World v6 diagnostic splits the admitted `0x59603e` terrain
callback into packet preparation, caller-state preparation, and publishing
through state commit. It preserves the v5 measurement rows and adds fixed
three-duration/count rows. Four clocks per selected terrain callback are
charged to measurement and removed approximately from the enclosing callback
estimate. Both rates retain their original unsampled turns.

Publishing was the largest of the three intervals. The continuous sender now
compares the bytes of owned sprite and palette packets in 64-byte groups on
SSE2-capable hosts. The first vector supports early rejection and each load
stays within the logical byte count. Short spans and hosts without SSE2 use
the scalar code. Admission still requires equality of every byte of the
current snapshot with its owned source definition. The writer preserves packet
IDs, wire data, draw order, checksums and original caller-state reconstruction.

The [one-process comparison](terrain-callback-paired-20261126.json) uses
the same twelve-actor saved battle and equal method/rate assignments within
eight-update blocks. It changes only the chosen packet comparison while each
measured World is in progress. It retains the normal comparator elsewhere.

| Measured value | Scalar | SSE2 |
| --- | ---: | ---: |
| Complete accepted updates | 407 | 408 |
| Terrain publishing elapsed per World, 1/32 sample | 4.10 ms | 3.35 ms |
| Terrain publishing elapsed per World, 1/64 sample | 3.69 ms | 3.16 ms |
| World queue CPU per update | 11.40 ms | 10.66 ms |
| CPU per update outside the pacer | 22.92 ms | 22.08 ms |
| Accepted updates over 50 ms | 206/407 | 209/408 |

The sampled publishing gain is 0.52–0.75 ms per World. Engine-thread CPU
outside the pacer fell by 0.84 ms. Deadline misses were similar on this route.
The earlier separate launches showed more frame-to-frame variation, so the
CPU saving above comes from the interleaved control. The opening phase
estimates can also be reproduced from the retained raw traces with the
current decoder, which corrects its initial update-count and observer-cost
summary fields. Per-stage callback clocks measure elapsed time. The engine
thread's coarse CPU clock is averaged over complete updates.

The [i386 equality controls](terrain-callback-equality-20261126.json)
replay all 2,258 terrain packet source decisions from the retained first
World. Both paths select identical earlier definitions in the exact order.
They also test equal bytes and each possible single-byte mismatch at lengths
0–257 immediately before an unreadable guard page.

```sh
python3 tools/test-world-packet-equal.py --main-root /path/to/main \
  --output working/tests/terrain-equality-new \
  --report research/runtime/terrain-equality-new.json --muvm
```

For the same-process comparison, use the saved-battle World v6 diagnostic
recipe above and add `--world-equal-control`. The control option selects
measurement cohorts only. The capability check selects the normal path.

The [fresh default-path replay](terrain-callback-replay-check-20261126.json)
matches 3,123 normalized entry/exit rows and 3,732 ordered raster payloads with
the retained scalar capture. The walker also matches 24 clip changes and the
recorded caller-visible AX and clip state. Publication sequence IDs differ
across captures. The check reports four non-terrain tag-25 shade fields that
differ and retains their values. Independent native CPU and software GL
replays match all 480,000 RGB565 words in both captures with the same final
pixel digest. This is a native replay and observed-state comparison on the
selected World.

The [fresh combined run](terrain-callback-combined-validation-20261126.json) exercises
the same optimized scene writer after the independent command-ownership
integration, with navigation policies inactive. Its 407 scalar
and 408 SSE2 updates averaged 11.55 and
11.35 ms of World queue CPU, respectively.
Engine CPU outside the pacer was 24.40 and
23.70 ms. The counts over 50 ms were
211 and 212.

## Terrain palette packing (2026-11-26)

The continuous World adapter for the indexed terrain callback at `0x59603e`
selects a live lighting palette and copies the low 16 bits of each of its 256
DWORD entries into the raster request. SSE2 packs eight entries at a time
after the existing full-span check. CPU capability selects the method at
startup. The scalar fallback reads the same current palette bytes.

World probe mode 4 now writes v7. The inclusive request timing contains
separate samples of sprite copy, palette lookup and palette packing. The
analyzer adjusts for the additional clocks using empty-pair calibration.
The [same-process saved-battle comparison](terrain-palette-paired-20261126.json)
uses `--world-palette-control` and keeps the SSE2 packet comparator enabled
in both arms.

| Measured value | Scalar | SSE2 |
| --- | ---: | ---: |
| Complete accepted updates | 384 | 384 |
| Palette packing elapsed per World, 1/32 sample | 0.99 ms | 0.22 ms |
| Palette packing elapsed per World, 1/64 sample | 1.09 ms | 0.24 ms |
| Sprite copy elapsed per World, across sampling rates | 2.28–2.34 ms | 2.32–2.33 ms |
| Palette lookup elapsed per World, across sampling rates | 0.44–0.56 ms | 0.45–0.51 ms |
| World queue engine CPU per update | 14.61 ms | 13.49 ms |
| Engine CPU per update outside the pacer | 30.05 ms | 29.22 ms |
| Accepted updates over 50 ms | 215/384 | 218/384 |

Palette packing saved 0.77–0.85 ms of estimated elapsed work per World.
The inclusive request estimate in the SSE2 1/64 sample arm contains a
20.11 ms sampled request outlier at World generation 123. Its three
measured request subintervals total only 0.22 ms. The report preserves the
outlier and the full accepted-update CPU and deadline counts.

The [i386 control](terrain-palette-i386-20261126.json) exercises all 65,536
low WORDs, varied high WORDs, unaligned buffers and edits at a reused palette
address. It checks exact output and runs with unreadable pages immediately
after the 1,024 input and 512 output bytes. Its report retains the compile
command and FEX launcher.

The [default-path first-World replay](terrain-palette-replay-check-20261126.json)
matches all 3,123 queue rows and 3,732 ordered raster payloads from the
previous capture after normalizing publication sequence IDs. It also matches
the recorded caller AX and clip fields, queue return state and 24 interleaved
clip calls. Independent native CPU and software GL replays match all 480,000
RGB565 words from each capture. Original completed pixels remain outside
this replay's scope.

The [latest combined run](terrain-palette-latest-paired-20261126.json) repeats
the controlled window after the independent held-movement change. Scalar and
SSE2 sample estimates were 0.76 and 0.18 ms per World
at 1/32. The sparse SSE2 arm has a clock-calibration outlier at World 719.
The [calibration sensitivity check](terrain-palette-latest-calibration-20261126.json)
uses the median World calibration and estimates 0.74 ms for scalar and
0.14 ms for SSE2 at 1/64. The live report retains the pooled estimate
and all accepted updates.
Queue CPU averaged 10.71 and 9.80 ms per
update, and CPU outside the pacer averaged 22.83 and
21.76 ms. The counts over 50 ms were
202/406 and 206/408.
The [fresh combined replay](terrain-palette-latest-replay-check-20261126.json)
verifies the same first-World payloads, observed state and native RGB565 digest.

## Terrain sprite snapshot copy (2026-11-26)

The continuous terrain callback at `0x59603e` copies the current frame into
owned scratch after the existing readable-span check. For spans of at least
64 bytes, the SSE2 path transfers 64-byte groups, then exact 16-byte groups
and byte tails. Short spans and hosts without SSE2 use the existing copy.

The [guarded i386 comparison](terrain-sprite-copy-bench-20261126.json) reuses
341 distinct frames across 2,258 ordered terrain draws. Each replay copies
5,043,360 frame bytes into scratch. Median guest thread CPU per replay was
1.119 ms for `rep movsl` and 0.109 ms for SSE2.
The bounds check covers lengths 0–4095 with an unreadable page after each
source and destination plus independently unaligned endpoints.

World probe v8 marks the `--world-sprite-control` test and keeps the existing
sample row sizes. The [one-process saved battle](terrain-sprite-copy-paired-20261126.json)
selects the method in balanced blocks while both cohorts retain the optimized
palette packer and packet comparison.

| Measured value | Existing copy | SSE2 |
| --- | ---: | ---: |
| Complete accepted updates | 400 | 404 |
| Sprite-copy elapsed per World, 1/32 sample | 1.78 ms | 0.31 ms |
| Sprite-copy elapsed per World, 1/64 sample | 1.70 ms | 0.30 ms |
| World queue CPU per update | 10.15 ms | 8.61 ms |
| CPU per update outside the pacer | 21.57 ms | 19.88 ms |
| Accepted updates over 50 ms | 199/400 | 194/404 |

The [fresh default-path replay](terrain-sprite-copy-replay-check-20261126.json)
matches 3,123 observed queue rows and 3,732
ordered raster payloads, recorded AX and clip state, and the queue return
state from the previous selected World. Independent native CPU and
software GL replay match all 480,000 RGB565 values for both inputs.

## Terrain caller-state preparation (2026-11-26)

The continuous indexed terrain callback at `0x59603e` validates each frame
with the existing row and run guards. The fused path records the last
visible opaque run when clipping can affect the final workspace. All
vertically visible rows consume their full width, so the terrain state
can be reconstructed from the validated bounds and that run. The caller
registers and scratch are committed through the same checked path.

World probe v9 separately samples the validation and workspace spans. Its
state comparison starts at the first World so the dense opening has a
complete accepted-update join. The [first dense attempt](terrain-caller-state-dense-20261126.json)
opened before the inherited generation-48 cutoff and the strict join
rejected 22 warmup intervals. It carries no paired timing credit.

The [ordinary comparison](terrain-caller-state-paired-current-20261126.json)
gives the following sampled elapsed estimates in ms per World.
The [calibration sensitivity](terrain-caller-state-paired-current-calibration-20261126.json)
uses the median World empty-counter calibration. The fused workspace is
small enough that a corrected estimate can be near the timer resolution.

| Path and sample | Frame validation | Workspace | Entire caller state |
| --- | ---: | ---: | ---: |
| Two passes, 1/32 | 5.95 | 2.74 | 10.59 |
| Fused, 1/32 | 4.91 | 0.31 | 6.34 |
| Two passes, 1/64 | 4.88 | 3.63 | 11.22 |
| Fused, 1/64 | 6.17 | 0.27 | 8.22 |

The [dense load](terrain-caller-state-dense-current-20261126.json) uses the
retained spell-effect checkpoint and records the first marked advancing
window. Both fixtures alternate the two paths in one process.

| Fixture and path | Queue CPU ms | Outside-pacer CPU ms | Pre-pacer wall mean ms | Pre-pacer wall p95 ms | Updates over 51 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Ordinary, two passes | 17.72 | 38.09 | 61.47 | 101.83 | 207/320 |
| Ordinary, fused | 15.75 | 36.90 | 61.59 | 102.31 | 215/313 |
| Dense opening, two passes | 3.64 | 10.83 | 14.66 | 21.15 | 0/132 |
| Dense opening, fused | 2.82 | 10.31 | 14.53 | 22.93 | 0/131 |

The [sanitized comparison](terrain-caller-state-state-check-20261126.json)
exercises 28,000 synthetic and 4,516 captured and clipped terrain state cases.
It compares admission, general registers and flags, scratch words, and
x87/SSE state after commit. The [current first-World replay](terrain-caller-state-replay-check-20261126.json)
checks 3,732 ordered raster payloads and the observed queue return state.
CPU and software OpenGL native replay produce the same 480,000 RGB565 words.

## Exact reuse of terrain run validation (2026-11-27)

The continuous indexed terrain callback at `0x59603e` now reuses validation
of the frame header, row table and run controls. A hit compares every byte
through the start of the first colour row with a privately owned prefix from
successful full validation. The header includes the frame extent. The validator checks pixel bounds
from the recorded offsets. The raster payload takes its palette and colour
values from the current draw.

The cache retains the last opaque run at or before each row so a draw can
reconstruct the terminal run for its current vertical clip. Each callback
computes its own placement, horizontal clip, flags and scratch state. The
cache holds 256 entries of up to 1,024 prefix bytes and 64 rows. Larger
frames, missing entries and changed prefixes use the existing full check.
A rejected check leaves no partial summary available for reuse.

The twelve-actor saved-battle test interleaves fresh validation and prefix
reuse in balanced eight-update blocks in one process. Both use the fused
caller-state reconstruction and the same draw and World protocol. The
table reports mean milliseconds per accepted update. The queue wall
means use the engine call entry and the matching caller continuation. The
callback samples use the two interleaved sampling rates.

| Measure | Fresh validation | Prefix reuse |
| --- | ---: | ---: |
| Complete updates | 363 | 362 |
| Frame validation elapsed, 1/32 sample | 3.61 | 2.66 |
| Frame validation elapsed, 1/64 sample | 3.92 | 1.13 |
| World queue elapsed | 25.07 | 22.53 |
| World queue engine CPU | 13.17 | 10.19 |
| Engine CPU outside the pacer | 31.85 | 28.12 |
| Elapsed before the pacer | 49.42 | 45.65 |
| Elapsed before the pacer, p95 | 82.62 | 82.24 |
| Full updates longer than 51 ms | 117 of 363 | 97 of 362 |

The mean World queue saving was 2.54 ms elapsed and 2.97 ms engine CPU in
this run. The p95 before the pacer moved by 0.38 ms. Wider campaign and
hardware timings remain open. [Paired saved-battle data](terrain-prefix-paired-20261127.json).

The sanitizer fixture compares 28,000 synthetic and 4,516 retained and
clipped cases with both caller-state implementations. It also exercises
changed prefix bytes, pixel-only mutations and refusal after a cache hit.
[State controls](terrain-prefix-state-check-20261127.json).

A separate default-path first-World capture matched 3,123 normalized queue
rows, all 3,732 ordered raster payloads and the observed caller AX and clip.
Independent native CPU and software OpenGL replay matched all 480,000
RGB565 words. [Default-path replay](terrain-prefix-replay-check-20261127.json).

## Palette-keyed World source publishing (2026-11-27)

A continuous indexed raster with a canonical 512-byte palette samples four
32-bit words at offsets 0, 128, 256 and 384. The key and original frame
identity select a bucket in the same per-slot source table. Candidate hits
still compare the complete palette and frame bytes and select the newest
eligible exact source definition. Other packet shapes use the frame bucket.
The lookup policy is fixed when the slot enters WRITING and applies
through any source-only prefixes. Payload ownership follows the checked
slot return.

The i386 replay checked all 2,258 terrain draws from the retained first
World. It matched each source choice and reduced exact comparison
candidates from 9,537 to 908. The guarded-page fixture changes an unsampled
palette byte and verifies that the resulting key collision still fails
exact comparison. In 48-replay timing blocks, the median elapsed per
replay was 0.365 ms with the previous lookup and 0.222 ms with the key.
[Exact i386 replay and timing](terrain-palette-index-controls-final-20261127.json).

The live comparison uses `--world-palette-index-control` with mode 4.
It measures frame and palette lookup policy as the sole switch and uses
the existing exact comparator in both arms. Eight-generation blocks balance
both arms at each of the two callback sampling rates. The publishing
interval includes lookup, source definition and raster record emission,
descriptor hashing and caller-state commit. The call span and pre-pacer
time are measured separately.

| Same-process comparison | Previous | Palette-keyed |
| --- | ---: | ---: |
| First run, complete updates | 387 | 387 |
| First run, publishing mean, 1/32 sample | 5.33 ms | 5.49 ms |
| First run, publishing mean, 1/64 sample | 6.53 ms | 5.31 ms |
| First run, World queue elapsed mean | 20.21 ms | 19.74 ms |
| First run, pre-pacer elapsed p95 | 68.05 ms | 67.25 ms |
| First run, full updates over 51 ms | 74 of 387 | 86 of 387 |
| Repeat, complete updates | 401 | 401 |
| Repeat, publishing mean, 1/32 sample | 4.51 ms | 3.81 ms |
| Repeat, publishing mean, 1/64 sample | 4.09 ms | 3.91 ms |
| Repeat, World queue elapsed mean | 15.22 ms | 14.59 ms |
| Repeat, pre-pacer elapsed p95 | 52.75 ms | 51.05 ms |
| Repeat, full updates over 51 ms | 28 of 401 | 22 of 401 |

Both runs used the same 12-actor saved battle, the same host, and the same
scene DLL. Queue elapsed fell by 0.47–0.63 ms per update. The first run's
1/32 estimate rose while the other three publishing estimates fell. The
full-update deadline counts moved in opposite directions.
[First paired capture](terrain-palette-index-paired-20261127.json)
· [Paired repeat](terrain-palette-index-repeat-20261127.json).

A separate default startup matched the retained original first World on
all 2,258 normalized terrain source choices, 3,123 queue rows, and 3,732
raster arguments and payloads. The ordered walker reproduced original
AX and clip state with recorded lower-call returns. CPU and software OpenGL
replay of both captures agreed on all 480,000 RGB565 words.
[Default-path replay](terrain-palette-index-replay-20261127.json)

The combined candidate rebuilt the exact scene DLL from both live runs
and reproduced their timing summaries from the retained raw traces.
The intervening navigation changes affect dedicated production cadence
and confirmed ground moves. Both measurements used the original arm
with ordinary clicks and the World route controller.
[Combined source and retained analysis](terrain-palette-index-combined-20261127.json)

## Animation and setup before World queue entry (2026-11-27)

The opt-in No-CD v13 profile divides the interval from the first global ANI
call at `0x46b74f` to the original queue call at `0x4fd4ab` or `0x4fd554`.
Nineteen original boundaries separate the global animation group, scheduler,
missile/effect scan, map work, outer drawing preparation and the setup inside
scene method `0x4fd280`. The additional CALL thunks preserve the original
caller PC, and the JMP thunks replay their guarded instructions. Existing
accepted-update, queue return and pacer boundaries establish the sample order.
[Exact byte guards and regression controls](animation-queue-profile-controls-20261127.json).

The completed ARM64/FEX run used the fixed 12-actor saved battle and yielded
543 complete updates. All 625 session Worlds were verified on return and
imported at the diagnostic close. The host reported zero source-only chunks.
There were 145 accepted-update intervals over 51 ms. The repeat stopped before
measurement at the workstation storage floor.
[Live capture](animation-queue-profile-live01-20261127.json) ·
[Retained cohort analysis](animation-queue-profile-cohorts-20261127.json).

| Span | Mean elapsed | Mean engine CPU | On-time mean elapsed | Late mean elapsed |
| --- | ---: | ---: | ---: | ---: |
| First ANI to queue entry | 6.97 ms | 2.36 ms | 3.75 ms | 15.83 ms |
| Eight global ANI calls | 0.12 ms | 0.06 ms | 0.07 ms | 0.26 ms |
| Missile/effect loop via `0x4970e0` | 2.60 ms | 0.18 ms | 1.28 ms | 6.21 ms |
| Scene method `0x4fd280` before the queue | 2.25 ms | 1.31 ms | 1.35 ms | 4.75 ms |
| View build at `0x4fcf50` inside the scene method | 1.04 ms | 0.77 ms | 0.69 ms | 1.99 ms |
| Subsequent view and surface work inside the scene method | 0.81 ms | 0.44 ms | 0.46 ms | 1.75 ms |

The overall first-ANI-to-queue median was 3.77 ms. The missile/effect loop
accounted for the largest elapsed interval and averaged 0.15 ms of engine CPU
in the 398 on-time updates and 0.28 ms in the 145 late updates. This profile
leaves the source of that elapsed gap open. The original loop walks active
records in the missile and effect pool. [Original effect dispatch](creature-ai-combat-spells.md).
The scene method was the largest measured engine-CPU cost inside the interval.
The view builder initializes frame-local hit-result candidates and dispatches
by camera orientation. Both are inclusive spans, and engine CPU is quantized.
[Scene producer accounting](coverage-ledger.md).

Run `tools/test-crowd-navigation-live.py --arm original --profile-stages
--world-queue-probe 1 --animation-setup-profile` with the retained saved battle,
the World queue controller and its `world-reply-wake-route.json` fixture.

## Terrain request and validation split after direct append (2026-11-28)

The paired saved-route probe separates the frame readability check, the sprite
copy, palette lookup and palette packing from exact run-prefix validation.
The first 18-creature replay measured 650 complete intervals. The table uses
medians of sampled per-World estimates, calibrated with the median empty
bracket at each rate. The two rates sample one in 32 and one in 64 callbacks.
Mean empty brackets were sensitive to host delay in this session, particularly
at 1/64. The medians describe this replay and the individual rows need not
sum to the median total.

| Terrain request or caller-state interval | 1/32 | 1/64 |
|---|---:|---:|
| Entire request | 4.18 ms | 3.00 ms |
| Frame readability and extent | 0.34 ms | 0.26 ms |
| Sprite copy | 0.70 ms | 0.62 ms |
| Palette lookup | 0.74 ms | 0.67 ms |
| Palette pack | 0.31 ms | 0.21 ms |
| Frame run validation | 1.56 ms | 1.44 ms |
| Validation on cache misses | 0.96 ms | 0.96 ms |

The existing 256 buckets each keep the last two selected frame addresses.
An address selects an entry and the complete current prefix still has to match
before validation is reused. On a mismatch, the current runs are validated
before the entry is updated. Coordinates, clipping and workspace are computed
for every draw. Sprite pixel and palette data are copied from current bytes.
The additional cache storage is 356 KiB.

In a second replay, 665 advancing intervals alternated the single-entry and
two-entry versions in balanced blocks. Both used the same diagnostics and wire.
The miss rate fell from 2,469/13,016 (19.0%) to 708/13,218 (5.4%) across the
sampled validation calls.

| Paired replay metric | One entry | Two entries |
|---|---:|---:|
| Median frame-validation estimate, 1/32 | 1.45 ms | 0.97 ms |
| Median frame-validation estimate, 1/64 | 1.84 ms | 0.87 ms |
| Mean engine CPU in the walk, untimed Worlds | 12.29 ms | 11.26 ms |

The average within-block walk CPU saving was 1.02 ms. ACK variation accounts
for part of the full-cycle elapsed difference in this run. The replay verifies
748 original returns and imports up to the diagnostic close. It measures one
saved battle and supplies no campaign-wide cadence or normal Quit result.

The production observer captured 3,196 queue rows and 3,810 draws. The native
walker reproduced their order, recorded lower-call AX and clipping. The host
verified and imported 25 Worlds. Address collisions, eviction, and changed
bytes at the same address passed the sanitizer caller-state controls.

[Request split and clock sensitivity](terrain-request-preparation-20261128-split-typical-analysis.json) ·
[Paired timing and exact diagnostic patch](terrain-request-preparation-20261128-paired-analysis.json) ·
[Production controls](terrain-request-preparation-20261128-controls.json) ·
[Combined production replay](terrain-request-preparation-20261128-combined-validation.json).

## Celtic Forest deployment stalls on Apple M1 OpenGL (2026-11-30)

The Forest fixture schedules Camulos's deployment in `EVENT_7` at tick 500.
Two pairs used the same saved inputs, standard scheduler and Apple M1 OpenGL
on a private KWin virtual output. Each pair disabled only `EVENT_7` in its
private control script. The setup probes split animation entry through World
queue entry. The early probes split the interval before animation, including
both original calls to `0x415c40`.

| Tick | Probe and event state | Full update ms | Before pacer ms | Before animation ms | Animation to queue ms | World ACK ms | World request kB | Direct terrain draws |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 500 | setup | 116.83 | 116.70 | 0.11 | 109.08 | 0.86 | 3200.8 | 0 |
| 500 | setup-control | 50.02 | 10.34 | 0.09 | 4.34 | 1.02 | 104.9 | 1458 |
| 500 | early | 117.75 | 117.67 | 0.35 | 109.31 | 1.55 | 3118.8 | 0 |
| 500 | early-control | 98.23 | 97.62 | 4.56 | 16.71 | 43.08 | 104.2 | 1451 |
| 501 | setup | 138.70 | 138.59 | 127.18 | 2.11 | 2.69 | 3200.8 | 0 |
| 501 | setup-control | 49.97 | 9.65 | 0.09 | 3.36 | 1.37 | 105.0 | 1458 |
| 501 | early | 138.48 | 138.39 | 128.91 | 1.82 | 0.91 | 3118.8 | 0 |
| 501 | early-control | 67.27 | 67.02 | 1.99 | 17.69 | 32.69 | 104.2 | 1451 |

The existing setup probe placed 107.02
ms at tick 500 in the two consecutive effects/scenario calls. The timed V2
lighting invocation took 1.28 ms. At tick
501 the existing early probe measured the first budgeted AI call at
38.83 ms and the second at 89.88 ms.
That update used a total notional allocation of 30. Both original broad
probes recorded an empty native terrain request at the two event-associated
ticks and temporary loss of compact direct draws.

A fifth replay used the combined timing overlay. At tick 500 the first
effects call `0x564e90` took 106.14 ms and
scenario dispatch `0x564b40` took 0.04 ms.
The sixth replay timed action `0x566d80` at the selector-one dispatch site `0x564eff`. Its longest invocation was 106.88 ms.
At tick 501 the first AI planning phase took 39.37 ms and the second took 88.36 ms.
The primary task selector took 33.99 ms inclusively. Its original inference calls took 15.71 ms.
Timed primary planner calls totalled general evaluator 1.19 ms, grouped evaluator 37.58 ms, planning snapshot 0.02 ms.
Timed secondary planner calls totalled general evaluator 0.01 ms, grouped evaluator 88.23 ms, planning snapshot 0.02 ms.

Both controls restored direct terrain and removed the measured effects and
planner stalls. The early-probe control had distinct World ACK delays of
43.08 and
32.69 ms at the same ticks.
Its full update times include those waits. Its AI pair took
0.76
ms at tick 501. With the setup probe the two control updates took about 50 ms.

The setup launch's generic completion check assumed a fixed actor count and
flagged the scripted window after capture. Replay accepted the actual changing
population, checked original marker order and kept the diagnostic outcome.
The renderer was verified on every run. The source and wire capture retains
the applied probes, staged script variants and raw joined records. These
results localize the two stalls on this fixture. Navigation tracing selects
the original AI inference path. Normal eligible ARM64 launches can enable
guarded SSE2 inference, so the recorded planner times apply to the measured
diagnostic route. [AI launch selection](../../tools/rts_controls_launch.py).
[Timing results](forest-early-stalls-20261130.json) · [Retained trace and replay](forest-early-stalls-20261130-inputs.bin).
