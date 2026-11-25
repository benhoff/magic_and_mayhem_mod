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

Sampling runs after the existing World callback on its observation thread.
World/top-owner, settled input mode, map, pool, selection/order/target fields,
camera signature and tick are checked before/after projection; changed snapshots
publish unavailable with cleared rows. The observer saves LastError, retains no
actor pointers and adds no selection writes, orders or simulation ticks. It has
no controls-DLL dependency. Unsupported menus/dialogue/casting clear readiness.

## Wire and host lifetime

`protocols/include/mnm/order_lines_v1.h` defines `<menu-channel>.orders`: version1,
6272 bytes, numeric little-endian header/seqlock and at most256 rows. Rows contain
slot+1, kind and signed projected image endpoints. No address or C++ layout
crosses the wire. The session owns mapping creation/closure; widgets receive only
validated values. Wrong headers, torn publications, duplicate/invalid slots,
reserved/nonzero unused rows and incompatible camera/canvas values are refused.
Unchanged publications expire after250ms. Input to the viewport suppresses the
old publication until a fresh sequence arrives; hidden/inactive windows and
wrong frame sizes hide the overlay.

World observation and native displayed frames are asynchronous. The signature
and freshness checks do not pair lines with the exact presented frame. Live
camera/selection/elevation alignment, fast scrolling and visibility transitions
remain a playtest gap. A temporary frame lag is possible. This feature makes no
full rendering, original helper equivalence or multiplayer validation claim.

## Bounded checks

Configure the native Qt build with Clang and BUILD_TESTING=ON, then run
`python3 tools/test-order-lines.py --build OWNED_BUILD --output NEW_WORKING_DIR
--report NEW_RESEARCH_REPORT`. The producer retains immutable SQLite reports,
logs and tested executables. Its isolated i386 synthetic address space executes
through muvm/FEX on ARM, testing move/attack/follow, selected/owned/live and
visibility guards, malformed contexts, max256, snapshot changes, clearing and
LastError/read-only invariants. Qt checks exercise mapped decoding/expiry,
coloured lines/end markers, clipping, scaling, canvas changes, input suppression,
resize and deselection at normal/fractional DPI. Full shell, PE32 observer,
existing idle finder and startup checks are separate regressions. No live game
is launched by this producer.

[Bounded result](order-lines-bounded-20261125.json) passed23556 synthetic observer
checks and30 Qt checks at each scale. Existing idle finder/startup regressions
and full native shell/PE32 compilation passed. The
[combined combat-observer regression](combat-observe-order-lines-20261125.json)
passed normal/sanitized fixture execution, decoder/admission checks and complete
PE32 dependency-closure verification on the changed World callback.
