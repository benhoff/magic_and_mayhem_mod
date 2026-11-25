# Selected creature order lines

The native player draws a line from each selected living owned creature to its
current movement destination, attack target or follow target. Movement uses a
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

`protocols/include/mnm/order_lines_v2.h` defines the .orders version2 ring:
16 immutable root DWORDs and16 slots of1572 DWORDs (100672 bytes total). Each
slot has its own seqlock, the existing numeric camera/owner/endpoint data, and
exact64-bit World generation/session nonce. Unavailable observations clear their
slot. Wrong headers, torn publications, duplicate/invalid slots, nonzero reserved
or unused rows and incompatible camera/canvas values are refused. Matching
publications retain250ms expiry. Version1 remains historical, with no fallback.

The command renderer latches the World generation at its actual completed
PRESENT callback and preserves it alongside any movie-deferred image. The worker
captures that delivered generation and the World session nonce and retains them with the completed image across export
backpressure and later command imports. It copies the nonce alongside the generation
already attached to its immutable output lease. The GUI viewport receives all
three together. Its generic same-paint decoration callback runs after the image
in the OpenGL/raster paint pass, under the same scale/letterbox geometry. The
order controller asks only for that generation and nonce. A newer observation
cannot move a line over an older World; a newly delivered image needs no timer
or swap callback to acquire its matching line. Frozen/repeated frames retain
only their matching lines. Missing/overwritten/stale data hides; menus and
untagged images carry no eligible identity. No separate widget intercepts input.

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
LastError/read-only invariants. Qt checks exercise mapped decoding/expiry,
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
