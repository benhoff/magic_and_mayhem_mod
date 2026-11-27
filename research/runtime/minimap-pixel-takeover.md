# Minimap pixel passes

The fixed-build native DLL splices pixel passes after original preparation:

| Pass | Splice | Completion |
| --- | --- | --- |
| Terrain | `0x553a6f` | `0x5547f3` original Unlock tail |
| Cell marker | `0x553799` | `0x553847` original RET16, after native saved-register pops |
| Creature footprint | `0x553986` | `0x553a13` original marker-list increment |
| Camera0 | `0x55280b` | `0x552a9f` original marker-list preparation |
| Camera1 | `0x552bdc` | `0x552e72` original marker-list preparation |
| Camera2 | `0x552fac` | `0x553242` original marker-list preparation |
| Camera3 | `0x55337c` | `0x553612` original marker-list preparation |

The native C kernels retain four terrain orientations and signed visibility,
cell/ring order and returned pointer,13-WORD creature footprints, camera corners,
and the previously unsupported outer diamond border. Original terrain Lock,
cache invalidation and Unlock remain. Creature lookup, fog filtering, dimension
refresh and coordinate projection remain original nonpixel preparation. Camera
origin updates, RGB colour preparation and ordered marker dispatch remain;
those dispatched cell calls reach the separate native marker pixel splice.

`NativeDrawPlaneV1` resolves current process-local owned CPU surface storage by
its exact base pointer. It returns versioned dimensions/physical WORD stride,
lock state and format, rejects retired or DC-leased storage, and retains no
pointer proof between admissions. Surface registration follows allocation,
release and current flip backing. This is not a shared host-pointer wire.
Minimap pixel bounds include allocated physical padding because the original
border/footprint routines address that storage directly. No GPU history readback
or original output capture is used by these borrowed CPU pixel passes.

Terrain inputs are copied as bounded source colours/visibility before native
writes; its history is the original wrapper's currently locked native auxiliary
surface. Marker/camera inputs are bounded prepared coordinates, colours and
private request fields. Each kernel preflights every output before committing.
Failed geometry, source spans, owned-plane resolution or owner-thread admission
forward once before native pixels change. Original signatures and all affected
page protections are checked before installing any patch; no drawing diagnostic
file I/O or call budget is introduced.

The isolated original comparison passes486 terrain and2,054 overlay native
cases, including756 outer-border cases,133,986,384 physical WORDs, source/object
effects, callback counts and full caller GPR/defined flags/DF/selected FX.
Other-thread forwards and original fog/no-marker returns are separately counted.
Camera fixtures stub their terrain call to isolate the overlay body; the terrain
body is checked independently. The actual camera entry retains that separately
spliced terrain wrapper. These results confirm selected outer-border instruction
order; combined live lifecycle/publication/World timing remains pending.

A proposed per-copy fog-region admission cache was tried on2026-10-23 and removed without a causal improvement claim. The source versions, successful fake-query controls, original-reference loader refusal and subsequent live hover-readiness failure are preserved in NT17 provenance. That trial restored per-access admission.

## Fog source preparation (2026-11-26)

The terrain bridge reuses the last confirmed readable Win32 virtual region
while copying one terrain input on the draw thread. It checks for a
destination alias before admitting each visibility address and reads the
signed visibility byte for every cell. A new region gets the existing
commit/protection/bounds checks. An exact protected-history admission can
handle the current address according to the existing rule. It supplies no
reusable region metadata. The cached range expires at the end of the copy.
Original terrain locking, preparation, pixel writes and release retain their
existing ordering.

The focused check uses real No-CD terrain instructions and the production
PE32 resolver, entry splice and raster kernel in a freestanding i386 test.
All 63 admitted cases match physical pixels (including the row padding),
object state and caller registers, flags and floating-point state under the
supplied APIs. They exercise four rotations, both RGB formats, visibility
patterns, and single-region or alternating-region addresses. The deliberately
unreadable metadata case forwards and matches original output. The separate
release and sanitizer checks exercise malformed ranges, a guarded address
and fresh protection on a second copy. They reduce a contiguous 4,096-cell
test from 4,096 queries to one.

```sh
python3 tools/test-minimap-fog-admission.py \
  --output working/tests/minimap-fog-admission-new \
  --report research/runtime/minimap-fog-admission-new.json
```

### Saved-battle timing

The [matched comparison](minimap-hotpath-repeated-comparison-20261126.json) includes
one opening baseline and two optimized launches of the same twelve-actor
saved battle on ARM64/FEX. The retained host, staged game, other DLLs,
seed and sidecars, Wine template inputs, order fixture and probes match.
The two writer builds differ only in the affected minimap C source and its
new memory helper. Each recorded point is a mean on the engine thread.

| Launch | Complete updates | Minimap call CPU/update | Queue return to pacer CPU/update | Advancing updates/s |
| --- | ---: | ---: | ---: | ---: |
| Baseline | 718 | 11.91 ms | 15.47 ms | 17.51 |
| Optimized | 667 | 4.93 ms | 10.37 ms | 16.27 |
| Optimized repeat | 695 | 4.75 ms | 10.19 ms | 16.90 |

The minimap call saves 6.98–7.16 ms CPU/update (59–60%).
Installed terrain, cell, creature and camera-zero paths handled the
recorded native draws with zero forwards in each launch. Those counters
include startup. Costs in the other frame spans and advancing cadence
varied, so the measured gain applies to the minimap call. See the
[isolated original and sanitizer checks](minimap-hotpath-controls-20261126.json)
for pixel and caller-state evidence.

The combined candidate includes the independently integrated optional
completed-Move navigation policy. A fresh run with automatic navigation
policies inactive confirms the same optimized writer and zero minimap
forwards over 744 complete World updates. The
minimap averaged 4.26 ms CPU/update in this
[combined observation](minimap-hotpath-combined-validation-20261126.json).

The final combined candidate includes the independently integrated opt-in
combat launcher. A fresh default launch confirms the same optimized writer
and zero minimap forwards over 770 complete World updates. The
minimap averaged 3.49 ms CPU/update in this
[final combined observation](minimap-hotpath-final-validation-20261126.json).

## Batched terrain stores

The terrain splice prepares the same ordered RGB565 or RGB555 WORD writes
from current colours and fog history. It submits byte offsets from the public
surface base to `NativeDrawCpuStoreWordsV1`. The provider checks the
current lock, physical storage and every offset under one lifetime lease.
It writes to ordinary storage or its protected private view and tracks the
same dirty bytes. Writes include physical padding and preserve order even
when offsets repeat. The batch descriptor is local to the PE32 process.

An invalid terrain plan forwards before pixels change. A missing batch
service, scratch allocation failure or provider refusal uses the scalar
terrain writer. Original terrain preparation and Lock/Unlock still run.
Set `MNM_MINIMAP_BATCH_STORES=0` to use scalar terrain stores for the session.

The saved-battle comparison uses `tools/test-crowd-navigation-live.py` with
`--profile-stages --world-queue-probe 4 --minimap-batch-control` and the
existing `tests/fixtures/world-reply-wake-route.json` route. It assigns four
updates to each path per eight advancing ticks, requires a completed store
observation for each marked minimap call, and measures the original
`0x555990` call before the pacer. Only this diagnostic writes the bounded
minimap store trace on process exit.

The [isolated i386 comparison](minimap-batch-controls04-20261127.json)
matches the original terrain output and caller state for 63 admitted cases.
The batch service commits 32 cases and the scalar path handles 31 forced
provider refusals. Both groups cover all four rotations and both pixel
formats. One invalid fog region forwards to the original. Provider
controls check private backing, padding, repeat stores, dirty tracking,
and rejection before partial writes.

The [live ARM64/FEX comparison](minimap-batch-live06-20261127.json) covers
one 12-actor saved battle using the current World acknowledgement host.
Each sampled minimap update writes 10,000 terrain WORDs. Every admitted
batch in the marked window commits.

| Per-update measure | Scalar | Batch |
| --- | ---: | ---: |
| Complete updates | 264 | 263 |
| Mean minimap elapsed | 6.59 ms | 4.29 ms |
| Mean minimap engine CPU | 5.15 ms | 3.95 ms |
| Minimap elapsed p95 | 13.58 ms | 8.11 ms |
| Pre-pacer elapsed p95 | 103.93 ms | 99.62 ms |
| Advances over 50 ms | 200/264 | 198/263 |

The minimap call saves 2.30 ms elapsed and 1.20 ms engine CPU on this route.
The 50 ms miss rates are close, at 75.8% and 75.3%. The comparison measures
an instrumented saved-battle window on one host. The earlier interrupted
run retained 223 successful batches before the storage guard stopped it
with one open timing marker. [Interrupted capture](minimap-batch-live05-interrupted-20261127.json)

The [fresh combined-tree comparison](minimap-batch-live07-20261127.json)
repeated the fixture with the same minimap and draw-provider DLLs after
integrating the ordinary Move comparison. Across 324 scalar and 323 batch
updates, mean minimap elapsed fell from 3.15 to 1.90 ms and engine CPU from
3.21 to 1.67 ms. Minimap elapsed p95 fell from 4.69 to 2.93 ms. Pre-pacer
elapsed p95 was 44.46 and 43.58 ms, and 158 and 161 advances exceeded
50 ms, respectively. Each marked batch committed all 10,000 words.

## Incremental terrain traversal

The terrain planner computes the orientation at each row start. It advances
the source row and column with bounded wraparound and steps the destination
along the same isometric diagonals. The same traversal feeds the ordered
batch plan and the two-pass scalar fallback. Each cell still checks its
destination and reads the current colour or the admitted history WORD.

In eight paired ARM64/FEX i386 samples, median thread CPU for planning
10,000 WORD stores fell from 88.0 to 61.5 µs, a 30% reduction. Four
orientations, five grid shapes and four wrapped centres gave 80 identical
ordered plans and scalar outputs against the parent. The production splice
also matched the original in 63 admitted terrain cases and one invalid-fog
forward, including physical padding, caller state and object state.
[Planner timing](minimap-traversal-benchmark-20261127.json) ·
[Original terrain comparison](minimap-traversal-host-20261127.json).

The first storage reservation refused the live replay. A later launch
reached six Moves before the deadline cut the timing window short. A retry
with the warmed private prefix completed with 923 timed updates from an
18-creature saved battle. The minimap averaged 3.55 ms engine CPU, the
first interface group 3.23 ms, and surface and overlay cleanup 1.93 ms.
The replay used the retained Qt host with the current minimap writer at
the feature source snapshot. A matched live comparison remains pending.
[Replay preflight](minimap-traversal-live-reservation-20261127.json) ·
[Interrupted and completed replays](minimap-traversal-live-20261127.json).
