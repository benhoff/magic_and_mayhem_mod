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
