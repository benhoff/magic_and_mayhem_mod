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
