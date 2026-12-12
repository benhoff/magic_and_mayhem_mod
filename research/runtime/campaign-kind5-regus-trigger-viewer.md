# Greenhenge event 8 activation from Cornelius’s native position

The Greenhenge preview starts at tick 0 with Cornelius at (24, 33, 6).
A directional button advances one cell and one tick on the captured
four-cell lane. The fixture checks the named area after the native
World commits Cornelius's position. While he is outside it, Regus
remains at (13, 29, 7) and the kind 5 planner has no order to install.

## Original location rule

In the pinned No-CD image, the parser binds the dependent character and
location from their respective keys. The evaluator resolves the named
character in `0x5654e0` and reads the location at record offset `0xbc`.
The positive location branch at `0x565941` calls `0x56b790`. That helper
matches the name in the 72-byte assembled EVT table and tests successive
cells of the actor's horizontal width and vertical height. The
`0x56ba50`–`0x56ba8e` comparisons and the Z checks at
`0x56b968`–`0x56b978` establish inclusive bounds. The Greenhenge lane
and its area fit in an unwrapped part of the map.

CelticScript2 event 8 names Cornelius and `CP1 Unicorn Trigger`. The
installed CPsec01 EVT endpoints are (4, 31, 5) and (11, 26, 7).
The captured assembly maps section coordinates by `(y, 39-x, z)`.
Preparation checks that transform against both captured Regus markers
and the relocated Cornelius footprint. The normalized trigger spans
(26, 28, 5) through (31, 35, 7). The capture has a one-cell horizontal,
four-layer vertical footprint at Cornelius's known inside placement
(27, 33, 6). The preview checks overlap using that footprint.

## Native continuation

The planner selects once on the first overlapping visit. Regus's first
movement tick follows activation, using the same captured graph and
native terrain route profile. Moving Cornelius out and across the area
again leaves the installed order in place.

The `MNMLOC02` payload keeps all 11 little-endian location continuation
words used by `MNMLOC01` and appends four words for the activation tick
and Cornelius's committed global X, Y and Z. The envelope and the
Regus route encoding are the same. Fresh Load validates the clock and
route together and checks that the restored position belongs to the
lane. A legacy `MNMLOC01` checkpoint uses its original install clock and
places Cornelius at the captured inside position (27, 33, 6). The existing
headless save caller still writes the original format.

## Verification

- Two steps east activate at tick 2, and holding Cornelius just outside
  first delays activation to tick 7. Regus reaches (23, 29, 6) at ticks
  74 and 79 respectively, with the same relative movement as the
  original trace and one Move imposed in each arm.
- The viewer saved at ticks 33 and 38 while Regus was between cells and
  Cornelius was back outside. Both fresh loads restored the existing
  order and Cornelius's saved position. The 42 frames from each Load
  to arrival matched uninterrupted playback, with zero new Moves.
- An existing legacy save resumed through arrival, and the headless
  compatibility check preserved the accepted checkpoint bytes and all
  45 comparison frames. A truncated checkpoint left the waiting scene
  usable.

The original rule is backed by the pinned static disassembly and the
captured placement. The native window tests cover the bounded event
and lane. General event scheduling, broader wizard controls, wrapped
EVT areas, original trigger cadence and PE32 handoff remain open.

[Launch instructions](../../apps/scene-session/README.md#native-greenhenge-campaign-checkpoint)

[Native and static evidence](native-campaign-regus-trigger-viewer-20261212.json)
