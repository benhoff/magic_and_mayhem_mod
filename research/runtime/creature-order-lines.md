# Selected creature order lines

The native player draws one line for selected living owned creatures sharing
an order type and projected destination, from their average screen position to
the shared movement destination, attack target or follow target. A single
creature keeps its individual line; different destinations or order types keep
separate subgroup lines. Movement uses a
cyan line/circle, attack a red line/cross, follow a green dashed line/diamond.
The overlay passes mouse and keyboard input through to the game and stays below
the existing idle finder, titles and dialogue controls. Only the World rectangle
inside the displayed image is painted; HUD and letterboxing are clipped.

This is an intentional presentation policy for the pinned No-CD layout, not a
recovered original feature. It observes active commands only. Queued chains,
spell/casting targets, actual pathfinding routes and shortest wrapped-map lines
are not displayed. Unsupported/invalid orders are omitted rather than guessed.

## Original inputs and observation boundary

No-CD executable SHA-256
`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`:
creature pool/count/capacity `6def58/6df180/6def5c`, stride `e4b`, local owner
`644520`. Selected flag `+68`, fine XYZ `+14/+18/+1c`, owner `+174`, live/type
checks `+4/+e4/+a8`. Active behavior `+5ec`: move2, attack3, follow1/2 with
non-sentinel `+906`; attack reference `+64c`, movement cell destination
`+96b/+96f/+973`. Move cells use XY*32+16 and Z*16, matching the existing
[queued marker reconstruction](../../reconstruction/creature-ai/order_markers.cpp).
The adapter invokes unchanged original camera projection `4f80f0`, guarded by
its expected entry bytes, with camera `689930` and map `camera+25`. Existing
[selection fixture](../../tests/rts-controls-bridge-test.c) separately exercises
that projection body across four views, elevation and map seams; this change's
new observer fixture uses an explicit projection peer and grants no new original
comparison credit. No original code bytes or original input files are modified.

Only live owned primary selections qualify; hover flags do not. Targets must be
live slots, distinct from the source. Foreign targets additionally require a
nonzero recovered per-owner visibility age `+24+owner*4`. Owner is limited to
0..7, the actual visibility-array bound. This input does not prove complete
render occlusion/line of sight, especially across visibility transitions.
Coordinates and map dimensions must fit the bounded canonical map domain;
unusual noncanonical/flight states can be omitted.

Sampling now runs at the actual scene World queue entry, after the original
camera/scene preparation and before drawing the queue. The optional numeric
`MenuOrderLinesFrameV2(owner,genLo,genHi,nonceLo,nonceHi)` peer resolves lazily;
missing Menu/channel leaves rendering unchanged. The prior post-tick sampling
and separate33ms widget timer caused the reported scrolling lag and are removed.
World/top-owner, settled input mode, map, pool, selection/order/target fields,
camera signature and tick retain their before/after checks. No actor pointers,
selection writes, commands or simulation ticks are added; LastError is preserved.

## Wire and presentation identity

Historical `protocols/include/mnm/order_lines_v2.h` defined the .orders version2 ring:
16 immutable root DWORDs and16 slots of1572 DWORDs (100672 bytes total). Each
slot has its own seqlock, the existing numeric camera/owner/endpoint data, and
exact64-bit World generation/session nonce. Unavailable observations clear their
slot. Wrong headers, torn publications, duplicate/invalid slots, nonzero reserved
or unused rows and incompatible camera/canvas values are refused. Matched frame snapshots no longer expire by wall clock. Version1 remains
historical, with no fallback.

The command renderer latches the World generation at actual completed PRESENT,
including deferred movie presentation. At that render-owner boundary, the worker
reads the matching V2 packet through a separate read-only mapping and copies its
validated numeric values. The source file can be created after presentation
startup: the reader retries until first available, never creating/truncating it.

`OrderLinesFrameCapture` retains one immutable World snapshot keyed by generation,
nonce and canvas size. Repeated presentations of that World reuse the owned
copy. New identities clear the cache before lookup; missing/invalid observations
cannot inherit another frame's arrow. The completed image, identity and shared
const snapshot travel together through the two-lease export and GUI pickup.
Source mappings stay owned by the render thread and close there during teardown.
Only copied numeric values cross to the GUI, not game pointers or mapped bytes.

The same-paint controller reads only the delivered immutable snapshot; it never
queries the source ring during painting. It keeps the snapshot as long as that
image is displayed, including beyond250ms, source-ring overwrite and source
closure. A new image supplies new/empty metadata, and painting separately checks
exact image generation/nonce/canvas and active session/menu/media state. Thus
retention cannot draw an older arrow over a newer camera image. Generic viewport
scaling/clipping and input behavior are unchanged. No separate timer or widget
intercepts input. The steady-state live set is one render-owner cache and at
most the current/queued/displayed image snapshots; old values retire by shared
ownership rather than an unbounded generation history.

The ring is bounded and never blocks rendering to obtain an arrow. Synthetic
pairing is separate from live captured-pixel equivalence, complete visibility,
actor sprite anchors/flight/elevation transitions and physical scanout proof.

## Bounded checks

Configure the native Qt build with Clang and BUILD_TESTING=ON, then run
`python3 tools/test-order-lines.py --build OWNED_BUILD --output NEW_WORKING_DIR
--report NEW_RESEARCH_REPORT`. The producer retains immutable SQLite reports,
logs and tested executables. Its isolated i386 synthetic address space executes
through muvm/FEX on ARM, testing move/attack/follow, selected/owned/live and
visibility guards, malformed contexts, max256, snapshot changes, clearing and
LastError/read-only invariants. Qt checks exercise mapped decoding/owned lifetime,
coloured lines/end markers, clipping, scaling, canvas changes, same-paint frame identity,
resize and deselection at normal/fractional DPI. Full shell, PE32 observer,
existing idle finder, worker and startup checks are separate regressions. No live game
is launched by this producer.

Historical V1 [bounded result](order-lines-bounded-20261125.json) passed23556 synthetic observer
checks and30 Qt checks at each scale. Existing idle finder/startup regressions
and full native shell/PE32 compilation passed. The
[combined combat-observer regression](combat-observe-order-lines-20261125.json)
passed normal/sanitized fixture execution, decoder/admission checks and complete
PE32 dependency-closure verification on the changed World callback.

## Frame synchronization correction (2026-11-25)

The original bounded result below remains a historical test of the timer-based
implementation. User playtesting reported a visible scrolling mismatch. The new
frame-keyed tests deliberately publish a newer camera observation while painting
an older image, then advance the image immediately and check the corresponding
arrow pixels in that same paint. They also test absent packets, ring overwrite,
64-bit identities, session mismatch and both renderer transports/display scales.
This does not retroactively renew the older result's sources or live limits.

[Frame synchronization result](order-lines-frame-sync-final-20261125.json)
passes23617 synthetic i386 checks,52 actual viewport checks at each of four
OpenGL/raster and normal/fractional-DPI combinations, optional peer normal and
ASan/UBSan checks, worker/idle/startup regressions, and native/Menu/Scene builds.
[Shared observer regression](combat-observe-order-frame-sync-20261125.json)
passes its bounded sanitized/normal fixture and PE32 dependency checks.
Attempt01 (`order-lines-frame-sync-20261125.json`) retained a worker trace
assertion failure because the producer omitted that fixture's documented
MNM_NATIVE_FRAME_TRACE=1 environment; attempt02 supplies the documented worker
settings. The failed attempt retains its own source fingerprints and supplies
no passing acceptance credit. No original game was launched by these checks.

A final queue review also pins identity at completed PRESENT, rather than
re-reading the possibly advanced command recipe when a held image is exported.
The completed-export retry regression exercises two-lease backpressure and a
partial newer surface update without publishing that unfinished image.

[Final delivery result](order-lines-frame-sync-delivery-20261125.json) repeats
all four viewport/scale combinations,23617 i386 controls, peer sanitizers,
worker movie-pause, completed-export retry, idle/startup regressions and builds
on the final command-PRESENT/deferred-image/worker-lease identity bytes. The
intermediate `order-lines-frame-sync-present-20261125.json` retains its own
source hashes and is not substituted for this final delivery evidence.

## Frame lifetime correction (2026-11-25)

The previous implementation queried the live ring every paint and rejected a
matching record after250ms. That could blink off an unchanged displayed frame
or lose its arrows when the producer reused the ring slot. The new regression
paints a held image past650ms, overwrites its source slot, repeats its completed
presentation and checks the arrow pixels remain present. The next image, empty
selection, inactive session and mismatched identities still clear/hide correctly.
The actual native worker two-lease regression now injects authored immutable
metadata into its queued image and verifies GUI delivery before presentation,
retention across backpressure, and clearing with the next untagged image.
These are bounded host fixtures, not original-game visual reproduction.

[Owned-frame result](order-lines-owned-frame-20261125.json) passes70 viewport
checks in each normal/fractional-DPI OpenGL/raster variant, the real queued-image
metadata delivery/clearing regression under two-lease backpressure, worker movie
pause, idle/startup regressions,23617 unchanged i386 observer controls, peer
sanitizers and native/Menu/Scene builds. No live game was launched by this
producer; earlier timer/live-ring evidence keeps its original source identity.

## Combined save-menu review

Master advanced to d4c88f38 during this fix. Its save metadata changes and the
flicker implementation are disjoint source changes. Whole central records and
append-only ledger tails are unioned; a deterministic retrospective-journal ID
covered the same prior file transition with differing review reasons. The active
journal keeps the already integrated master body unchanged, while the exact
feature body remains in `order-line-flicker-journal-collision-20261125.json`,
its feature commit and review SQLite. No historical engine validation is inferred.

[Combined owned-frame checks](order-lines-owned-frame-combined-20261125.json)
repeat the70-check viewport variants, queued metadata and full production builds.
[Combined observer checks](combat-observe-owned-frame-combined-20261125.json)
refresh its synthetic/sanitized/PE32 closure for the incoming storage header.
[Save controller diagnostic](order-line-flicker-storage-controls-20261125.json)
passes qt-save-game-details and qt-menu-storage with exact project compiler/test
inputs. Incoming original-adapter source hashes are unchanged; no original run
is repeated. Older save host proof retains its main/session source drift rather
than being relabeled as current original equivalence.

## Shared group indicators (2026-11-25)

The same-paint controller builds one presentation line per exact projected
endpoint/order-kind pair when an immutable snapshot arrives. Each group averages
all source positions in canvas coordinates before clipping and display scaling,
including offscreen members. It paints the existing color, arrow and one endpoint
marker once per group. No per-creature spokes are drawn. Group traversal is
deterministic and preserves fractional centers; source observations stay intact.
Clearing/replacing the snapshot clears/rebuilds its grouped geometry. The existing
frame/session/canvas checks and owned-frame lifetime still govern painting.

V2 carries projected coordinates rather than target or command-group identities.
Consequently different targets at precisely the same projected position coalesce,
while even nearby distinct endpoints remain separate. Formation-assigned distinct
destinations remain distinct; no distance threshold invents shared intent. This is
a host display policy, with no observer, wire, selection or simulation changes.
Wrapped-map group centers remain outside the claim.

[Grouped presentation checks](order-lines-grouped-20261125.json) exercise actual
viewport pixels for shared move/attack/follow orders, absent individual rays,
separate destinations/kinds,256 members, order invariance, offscreen contributions,
returning to a single creature and empty snapshot/selection clearing. Existing
frame-pairing/held-image/ring-reuse controls, worker/idle/startup regressions and
production builds retain their bounded scope. No live original game is launched.

## V3 status extension (2026-11-25)

Current observation and decoding use the232000-byte V3 order/status ring. The
V1/V2 definitions/results above remain historical. Frame ownership and grouped
order styling remain; the same immutable packet also carries all-owned retreat,
escape and return status rows. See [creature status feedback](creature-status-feedback.md)
for exact fields, labels, pulse policy, refusal and validation boundaries. The
numeric scene callback export retains its V2 ABI; no simulation commands change.
