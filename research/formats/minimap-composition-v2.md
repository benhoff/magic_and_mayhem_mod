# Minimap composition channel V2

The fixed-width little-endian [V2 layout](../../protocols/include/mnm/minimap_composition_v2.h)
retains the terrain header, cell triplets, background and reply ranges from
[V1](minimap-terrain-v1.md). Its magic is `MNMMAP02`. An appended request area
beyond the V1 extent holds overlay input. Header word 24 selects the terrain-only
operation (0) or the complete terrain and overlay operation (1).

The first 16 words of the appended area hold the selected outline entry,
rotation extents, viewport extent, packed counts, eight signed corner
directions and the prepared origin. The outline entry and stored terrain
orientation can differ. The low half of the count word holds the cell-marker
count and the high half holds the creature count. A nine-word palette follows.
Cell records carry X, Y, palette index and a resolved ring bit in original
draw order. Creature records carry X, Y and a resolved hidden bit. The
fixed ranges hold 64 cell markers and 1,024 creatures.

One acknowledged result covers terrain, camera corners, cell markers and
creature markers in that order. Offsets can repeat. The reply contains the
final colour for every addressed slot, including repeated offsets. The total
number of writes fits the existing checked provider's 65,536-pair limit.
The worker publishes no partial reply on refusal.

PE32 binds the minimap object at the No-CD dispatcher at `0x555c3c`.
It snapshots inside the terrain entry while the destination and auxiliary
source are locked, checking outline support, marker lists and creature row
bindings. Visibility and
click-to-world state remain original. The composed reply enters the checked
surface writer before the original overlay call sites continue their caller
state handling. The main-surface Unlock at `0x555ded` publishes through the
existing native UI command path. The adapter clears its suppression state at
`0x555dde` before that Unlock.

The original route handles unsupported callers, borders, ping lists, source
layouts and worker refusals. A timeout disables future worker submissions.
The Linux ARM64 player selects V2 with normal batch stores. The same native
worker is selectable on other supported little-endian Linux hosts. The
`compose-compare` diagnostic checks a V2 reply against the ordered PE32
writes and the locked UI surface at `0x555c6e`, just after the selected passes.
The original caller can draw more UI before Unlock.
