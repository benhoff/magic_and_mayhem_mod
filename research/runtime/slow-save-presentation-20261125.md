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
