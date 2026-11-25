# Map-load palette cache

The original loader rebuilds colour/lighting lookup tables when creating map
resources and reloading saved maps. A bounded read-only thread sample on this
ARM64/FEX workstation exposed repeated original x87 conversions in these table
builders. Sampling identifies a candidate boundary, not an additive CPU-time
account. A scoped FISTTP conversion experiment matched 240,000 original inputs
but did not improve elapsed loading; it was rejected and is not shipped.

Native-only sessions now retain up to 128 exact completed constructor outputs
for `582440`, `582a80`, `588730` and `588bf0`. The key contains all 768 source
RGB bytes, table count, colour format, complete profile inputs and x87 control
word. The two pairs of power-result globals are excluded from the key and
replayed as outputs. Each hit still calls the original allocator and publishes
a distinct node; the unused final allocation DWORD remains untouched. Source
mutation modes, invalid counts, unmasked FP exceptions, aliased inputs and
concurrent cache use take the original path. Eviction is bounded; worst-case
cache payload plus keys is below 17 MiB. Original instructions are byte-guarded
before in-memory entry hooks; disk executable bytes are not changed.

`MNM_PALETTE_CACHE_BASELINE=1` retains the original path for comparisons.
`MNM_MAP_LOAD_PROFILE=1` writes an optional bounded `events.bin.timing` beside
the private session journal. Header `MNMMLP01`, version 1 and stride 16 precede
a sequence-zero install witness and records `(menu sequence, event, Wine tick,
screen)`. Statistics use event `fffffffe` for hits/misses and `fffffffd` for
payload bytes/evictions. At most 256 menu observations are emitted. This is a
private diagnostic file, not a changed menu wire contract. Analyze it with
`tools/profile-map-load.py`; original callback/World-entry times exclude final
native drawing and monitor scanout.

## Validation

The [direct original comparison](map-load-performance-20261125/cache-test08.json)
executes all four unchanged PE32 constructors and their original positive power/
truncation arithmetic. A named guarded-buffer malloc endpoint supplies storage.
Across 256 cases, counts 2..256, RGB555/565 and four finite palette/profile
variants, cold and warm paths compare 16,588,800 complete allocation bytes plus
profile/RGB state. All 256 warm hits agree. Tests also check fresh ownership,
allocation failure before power-cache mutation, invalid-count forwarding,
128 evictions, buffer guards, preserved LastError and atomic hook refusal.
Original allocator internals, arbitrary/nonfinite profiles, exceptional trap
handlers and a whole-engine equivalence claim remain outside this fixture.

Actual-game timing and final source accounting are recorded separately below.
Private virtual displays, a task-owned prefix/save store, the unchanged public
host ELF and bounded original input are used; the host renders through llvmpipe.
This timing diagnostic does not assert hardware rendering, normal game Quit,
physical latency or universal speedup. The restart driver originally used a zero source/frame baseline for Load,
so it could mistake already displayed pre-load Worlds for a resumed mission.
It now snapshots the actual counters before submitting Load and requires three
fresh generations. Earlier checkpoint-unavailable diagnostic failures are kept;
they are not complete restart passes.

## Measured loading boundaries

The [uncached route](map-load-performance-20261125/baseline12.json) and
[cache route](map-load-performance-20261125/candidate13.json) use the same
cache-capable adapter and original first-Celtic-map recipe on this workstation.
Original fresh-map callback to first World tick changed 7.529 to 6.776 seconds.
Original saved-map callback to completed regeneration changed 4.368 to 0.316
seconds. The cached run recorded 20 hits, 62 misses and 2,368,232 retained bytes.
Earlier uncached/cached reloads observed 3.026/0.339 seconds. These are bounded
observations, not a multi-map distribution or final-frame latency measurement.
Only the final corrected-driver run can establish complete restart passage.

The [freshly built corrected-driver run](map-load-performance-20261125/feature-validation.json)
passes fresh-map entry, original Save/Load, fresh post-load Worlds and two
original level restarts. Its [timing](map-load-performance-20261125/candidate14.json)
records 7.022 s first-map entry, 0.410 s saved load and 0.500 s warm second
restart. There were 63 hits, 62 misses and 2,368,232 retained bytes.
The test uses bounded termination rather than normal Quit.

## Combined current-master acceptance

The [combined controls](map-load-performance-20261125/combined-acceptance01.json)
repeat the 256-case exact-allocation fixture and the complete original
Save/Load/two-restart route after combining current combat and navigation work.
All source/contract/scenario identities are pinned again. The historical
applicability planner could not read an unrelated archive; these new bounded
executions grant no archive repair, full-audit or wider original-equivalence credit.
The paired combined timings remain original loader boundaries, excluding final
presentation, and the cache remains process-local.

The final paired combined observations measured saved-loader stages of
3.410 s uncached and 0.521 s cached (about 85% less). Cold first-map entry was
6.095 s uncached and 6.428 s cached; this does not establish a consistent cold
load improvement. The cache-enabled route passed Save/Load and both restarts.
The uncached route completed its measured Load, then hit the separate bounded
Mini-input retry limit; it is not an uncached restart/normal-Quit pass.

The final candidate also includes master `26bc26eca` (stable navigation fixture
and control-consistency gates). Its nine non-report files do not intersect the
536-source palette/launcher/host acceptance closure; every source hash still
matches the fresh bounded execution. The [combined review](map-load-performance-20261125/disjoint-v4-review.json)
records this boundary. Navigation performance or scale is not requalified by
this map-loading change.
