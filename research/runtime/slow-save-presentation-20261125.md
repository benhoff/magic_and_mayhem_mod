# Slow save: dense blue-effect sprite submission

The user identified the slowdown after a wide blue spell killed six skeletons
and raised graves. Reloading the unchanged save reproduces six original creature
health30→0 transitions within about4.2–4.5seconds of the first gameplay sample
(slots12–14 and16–18). Spell38 Bury matches the installed spell description and
undead deaths, but its initial cast is already in flight: the passive trace does
not establish a newly observed cast38. These observations are separate from
renderer performance and do not change combat rules.

The first captured World contains6517 raster descriptors, including1417 each of
the three half/quarter blend routines and1417 ordinary sprite commands. Native
replay makes2865 GPU draw submissions for that World. Earlier steady-state
measurements started after128 Worlds and missed this burst. Refresh counters and
the normal twenty-Hz game clock did not identify the effect rendering cost.

## Production change

Native World scenes opt into ordered small-sprite batching when at least64
visible simple blend commands are present. SPR frames up to32×32 use their owned
palette, mask, origin and clipped source pixels. The renderer packs up to4096
owned2×2 writes through the existing integer colour-chain GPU kernel. Each
destination pixel retains every source operation and rounding step in order.
Transparent pixels produce no write; opaque zero remains a write. There are no
ordinary destination readbacks. Larger sprites, special effects, ordering
barriers, isolated rendering and sparse scenes retain their established paths.
The existing colour-rectangle API retains its512-write limit.

`MNM_WORLD_SMALL_SPRITE_BASELINE=1` restores the previous path for comparison.
Default native launches enable the change. Source/import order, matching-current
UI policy, original executable, source credits and simulation are unchanged.

## Validation and measured scope

[Apple M1 controls](slow-save-presentation-20261125/sprite-hardware01.json) compare
every native RGB565 word across the same first64 captured Worlds with batching
disabled/enabled in the same compiled renderer. All64 full-frame comparisons
match. Across the first five dense-effect Worlds, GPU draw submissions fall from
8608 to1350 (84.3%). Measured consume CPU wall falls from455.17ms to265.20ms;
excluding the first cold World,204.86ms to89.25ms. These are bounded driver and
scheduling-inclusive measurements, baseline executed first, with diagnostic
reads outside timing; they are not GPU timer results or a universal FPS promise.
Initial asset preparation and original callback/transport costs remain.

The same hardware and [llvmpipe controls](slow-save-presentation-20261125/sprite-software01.json)
pass ten sprite full-frame comparisons against both scalar blend arithmetic and
the established serial path, fourteen existing colour-kernel comparisons and the
scene regression fixture. Domains include indexed/direct SPR, owned palettes,
mask/opaque zero, overlap chains, clipping/extreme anchors, valid unclipped
sprites, draw budgets, larger-sprite/colour barriers, cache release, invalid-batch
atomic refusal, readback counters and storage retirement. Compiler dependency
receipts, exact source bytes, binaries, logs, asset manifest and compressed source
prefix are retained in SQLite. Reproduce with:

```sh
python3 tools/test-small-sprite-batch.py --report research/runtime/<new-id>.json
# In an owned isolated Apple M1 X11 desktop; never DISPLAY=:0:
python3 tools/test-small-sprite-batch.py --hardware --corpus <retained-prefix.bin> --assets <verified-game-input> --report research/runtime/<new-id>.json
```

The compressed archive has64 complete validated contiguous records and no source
chunks. Acquisition ended through bounded cancellation, so its final-capture
snapshot says incomplete; this is prefix replay acceptance, not a complete-run
archive or normal campaign Quit. The source save is SHA-256
`d82d3edd8827c6ccf57b16e4003a6e176a66a5df0aba95150fe5bd26d083269d`.
Original executable build remains
`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`.

A [fresh isolated native-only load](slow-save-presentation-20261125/sprite-smoke01.json) with the tested binary completed97 Worlds,
retained strict matching UI, zero ordinary native/RGBA/World readbacks and no
fallback, then joined the worker through the shell restart control. Its first
cold native World still reaches243.8ms; mean native work13.0ms/World is an
observation, not a matched live speedup comparison. The intended trace flags were
misspelled in that smoke invocation, so no per-generation trace or hitch timing
claim is made. Retain the exact launch settings and this limitation. This does
not establish sustained original game rate, normal Quit or full-game acceptance.

`NR.ordered-small-sprite-batches` records scoped native implementation and
headless integration, with no original comparison or live replacement promotion.
Shared historical renderer/hosting evidence keeps its exact hashes and remains
source-stale where affected; these fixtures do not renew wider domains.

## Rejected experiments

Storage reuse, repeated completed World/UI pairs and ready-command draining did
not improve new-image delivery. The last approach's
[negative result](slow-save-presentation-20261125/drain-live-negative01.json)
measured matching-UI seal32.137ms baseline versus33.749ms candidate. None of
these experimental source changes is in the production candidate. Their exact
patches and negative results remain SQLite-backed with the task custody.

The diagnostic launcher uses the standard owned native-only chain through
`tools/run-game.sh`, substituting the retained prebuilt shell for its build
wrapper. All input was restricted to private virtual desktops. No physical
scanout/input-latency, arbitrary save, full original destination or long-session
equivalence claim is made. Supporting evidence remains in local custody through
observed integration plus fourteen days; no publication is required.

## Combined candidate

[Fresh combined-tree controls](slow-save-presentation-20261125/sprite-combined01.json)
rebuild the shell with current master (including crowd navigation, dialogue Skip,
creature hover and its saved preference). The same64 captured outputs remain
word-identical and first-five draw counts remain8608→1350. This is fresh
current-source native replay, not a renewed original-game capture or live smoke.
The feature's original control reports and source identities remain historical;
the combined report supplies current native proof. An independent retrospective
receipt ID collision preserved identical byte pairs but different explanatory
labels: the [manual resolution](slow-save-presentation-20261125/combined-receipt-resolution01.json)
retains both original accepted bodies, keeps the exact master record canonical
and adds an explicitly pending custody alias, with no execution credit.

## Sprite-batch snapshot follow-up

The two most recent completed incident sessions at review time had 24 distinct
retained native World updates over 30 ms. Scene submission was the largest
phase in 23. Generation 1060 in the later session spent 37.15 ms of 44.54 ms
in scene submission, with 356 GL draws and 1,253,303 pixels copied into
snapshots. The historical incident rows record an aggregate snapshot count.
The caller breakdown below comes from the separate retained blue-effect replay.

On the Apple M1, the replay attributed every scene snapshot pixel to a caller.
Small-sprite batches accounted for 26,922,423 of 31,757,985 pixels across all
64 Worlds (84.8%), including all 26,699,970 pixels in the first five. The
small-colour rectangle path accounted for the remaining 4,835,562. The
attribution counted pixels passed through the shared scratch snapshot operation
and reconciled the caller totals against the scene counter for each World.

The tile experiments grouped pixel chains into occupied tiles and took a tight
snapshot of each tile's written extent. All RGB565 words matched. Each tile
size took longer to submit Worlds 2–5 in its paired run. The unpartitioned
batch used 1,013 GL draws and copied 19,107,126 pixels in those Worlds.

| Tile pixels per side | Scene pixels copied in Worlds 2–5 | GL draws in Worlds 2–5 | Scene submission, baseline → tiled |
| ---: | ---: | ---: | ---: |
| 64 | 4,223,650 | 2,501 | 77.17 → 281.56 ms |
| 128 | 3,974,562 | 2,065 | 81.31 → 216.96 ms |
| 256 | 7,710,082 | 1,454 | 70.18 → 125.55 ms |

The production change uses the renderer's existing OpenGL texture-barrier path
for small-sprite chains. Each emitted fragment samples its own destination texel
once and computes that texel's final word in operation order. The barrier orders
preceding writes before the batch reads the attached texture. Software rasterizers
and contexts without the capability use the rectangle snapshot. The separate
small-colour rectangle entry point uses its existing snapshot.

The initial llvmpipe trial with feedback enabled matched every word but took
806.23 → 921.76 ms to submit Worlds 2–5. The final llvmpipe control confirms
the software renderer uses the original snapshot counts and matches the pixels.
[Initial software feedback trial](slow-save-presentation-20261125/sprite-snapshot-feedback01.json).

Six paired M1 runs, evenly split between baseline-first and candidate-first,
compared the existing rectangle snapshot to ordered feedback with sprite
batching active on both sides. Each pair matched all 64 RGB565 frames word for
word and matched the prior combined replay's hashes. The first five Worlds
dropped from 26,699,970 scene snapshot pixels to zero with the same 1,350 GL
draws. Across all 64 Worlds, scene snapshot pixels fell from 31,757,985 to
4,835,562 and GL draws held at 5,300. The median summed scene submission for
dense Worlds 2–5 fell from 81.94 to 66.08 ms, with each pair faster and a median
paired reduction of 21.89 ms. World 1 is reported separately because it includes
cold setup. The paired measurements for Worlds 6–64 were close.

The M1 no-barrier control reproduced the snapshot counts and all pixel words.
The llvmpipe replay, the serial sprite replay and the focused small-sprite,
small-colour and scene fixtures also passed. The timing is CPU wall time spent
in the scene submission phase and includes driver/scheduling waits. Diagnostic
readbacks are outside timing. The result covers this retained source prefix and
does not measure a new live campaign session.
[Caller attribution, failed tile trials, paired measurements and source identities](slow-save-presentation-20261125/sprite-snapshot-feedback02.json).

Run `small-sprite-capture-test FLAT_PREFIX ASSETS --snapshot-baseline` with the
same verified inputs to reproduce the snapshot comparison. Add
`--candidate-first` for reversed order. `MNM_WORLD_SPRITE_SNAPSHOT_BASELINE=1`
enables the old sprite-batch snapshot path when the renderer is created.


## Live campaign A/B, 2026-11-26

Four pairs used the pinned `slow.sav`, the Apple M1 driver Mesa 26.2.7, and the
same instrumented host binary built from `11c5e30bb`. Each arm
started a private original game process from a fresh clone of the same Wine
prefix. The operator automation opened Load and pressed Return, then supplied
no camera or gameplay input through World 256. The snapshot baseline and
default feedback alternated in AB, BA, AB, BA order. Worlds 2–5 matched
source-record, visible-draw and GL-draw counts in all eight arms. World 1
matched visible and GL draws, with variable startup source-record counts.
The later Worlds progressed independently in live play. Exact visible-draw
counts matched for 126–140 of the 255 warm Worlds
per pair.

| Path | Worlds over 30 ms | Native p95 (ms) | Native peak (ms) | Scene p95 (ms) | Scene p99 (ms) | Scene peak (ms) | Scene snapshot pixels | GL draws |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Rectangle snapshot | 13 | 19.35 | 60.04 | 10.23 | 20.56 | 37.77 | 169,253,823 | 70,293 |
| Texture feedback | 21 | 23.54 | 71.61 | 13.15 | 20.99 | 51.21 | 78,577,412 | 66,611 |

Each row covers 1,020 Worlds from generations 2–256. Cold World 1 ranged
from 178.83 to 283.09 ms with snapshots and
147.26 to 356.45 ms with feedback. Feedback removed all
26,699,970 snapshot pixels from the first five Worlds in each pair and
kept their 1,350 GL draws. Across the warm window it removed all sprite-batch
copies. Small-colour rectangle batches accounted for every remaining snapshot
pixel, including all 1,199,243 pixels
in the feedback arm's slow updates.

| Pair | Snapshot Worlds over 30 ms | Feedback Worlds over 30 ms | Snapshot scene submission, Worlds 2–5 (ms) | Feedback scene submission, Worlds 2–5 (ms) |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 6 | 9 | 76.62 | 82.84 |
| 2 | 2 | 11 | 98.74 | 143.92 |
| 3 | 2 | 1 | 65.81 | 46.57 |
| 4 | 3 | 0 | 90.59 | 50.14 |

The warm slow-update count increased overall and went in both directions across
pairs. The matched opening also went in both directions. Summed over the 16
matched warm opening Worlds per arm, the sprite destination-acquisition bracket
was 67.96 ms with snapshots and
73.77 ms with feedback. Sprite
buffer setup, upload and draw calls fell from
64.51 to
27.54 ms. Brackets report CPU
wall time and include driver and scheduler effects. Scene submission was
the largest phase in 17 of the
21 slow feedback Worlds. The copy saving reproduced in live play. A reduction in frame hitches remains
unconfirmed.
[Paired live measurements, source identities and raw artifacts](slow-save-presentation-20261125/sprite-snapshot-live01.json).

Two startup attempts produced zero measured Worlds. One lost its private X11
socket before original launch admission and the other timed out at the menu.
The remaining pairs used reserved high-numbered private displays and confirmed
the menu transition before proceeding. Samples stop before the diagnostic
shutdown controls. Original files and the seeded save were verified throughout.
[Socket admission failure](slow-save-presentation-20261125/sprite-snapshot-live-launch-negative01.json).
[Menu selection timeout](slow-save-presentation-20261125/sprite-snapshot-live-launch-negative02.json).

A separate default-feedback run split the remaining scene work with a second
instrumented binary. Across its 4 submission-dominant Worlds over 30 ms,
the scene submission total was 155.41 ms. Small-colour
batches used 0.00 ms including 0.00 ms
in destination snapshots. Regular copy and masked-blend flushes used
19.18 ms. Small-sprite batch packing, destination acquisition and
submission used 60.59 ms. The remaining untimed scene
work took 75.64 ms. Of the timed small-colour
snapshot, small-colour upload/draw and copy/blend flush calls,
9.85 ms elapsed outside render-thread CPU time. That
difference includes blocking and scheduler delay.

The slowest 13 Worlds from generation 7 onward used
21.94 ms in small-colour snapshots out
of 128.45 ms of scene submission. Small-colour copying
is a measurable post-effect cost. The separate submission-dominant
dense-opening hitches ran without small-colour batches. GPU completion and
scanout remain outside the scope.
[Residual scene profile and per-World timing](slow-save-presentation-20261125/sprite-snapshot-live-residual01.json).

## Scene submission and frame lease, 2026-11-26

A temporary exclusive wall-clock probe split scene submission into 28 phases.
Two Apple M1 save loads used default sprite feedback and sampled the first 64
native Worlds. Worlds 2–5 matched the retained replay’s per-World GL draw counts
(266, 264, 254 and 229) and copied zero snapshot pixels. Their scene submission
times were 49.55 and 55.73 ms. The phase clocks accounted for elapsed time to
within 0.007 ms per four-World window.

| Work in Worlds 2–5 | First load | Second load |
| --- | ---: | ---: |
| Sprite source preparation, pixel expansion, sorting and chain construction | 18.59 ms | 21.35 ms |
| Sprite destination acquisition | 10.33 ms | 12.33 ms |
| Regular copy setup and masked-blend planning, including their flushes | 5.01 ms | 5.27 ms |
| Small-colour kernel | 0 ms | 0 ms |
| Other scene phases | 15.63 ms | 16.78 ms |
| Synchronous GPU-frame presentation after scene submission | 0.291 ms | 0.284 ms |
| Resident frame lease replacement after presentation | 1.54 µs | 1.63 µs |

Across both live windows the largest observed lease assignment was 0.834 µs
and the largest synchronous presentation call was 1.340 ms. The assignment
timer covers moving in the new resident frame and releasing that owner’s
previous reference. Deferred release on other owners, GPU completion and display
scanout fall outside these timers.

The warm updates peaked at 25.74 and 26.01 ms. The new measurements cover
the recurring cost of the matched dense scene. The additional 75.64 ms in the
earlier submission-dominant hitches remains unassigned. The wall timers include driver calls and
scheduler delay.

Five replay pairs matched every RGB565 word across all 64 Worlds and reproduced
the prior frame hashes. With the same feedback path on both sides, enabling the
wall probe changed dense submission by +3.8% and about 0% across the two run
orders. Adding thread CPU clocks increased it by 67.6% and 63.6%. The live
observations used wall clocks only. The two wall-clock replay controls put the
same sprite preparation group at 17.89 and 18.27 ms and sprite destination
acquisition at 9.89 and 9.65 ms. The probe was removed after measurement.
[Per-phase timings, replay controls, source identities and raw artifacts](slow-save-presentation-20261125/sprite-scene-attribution01.json).
