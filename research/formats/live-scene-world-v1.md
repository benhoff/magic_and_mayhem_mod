# Live SceneSession World v1

The No-CD PE32 terrain owner captures the scene at the call from
`0x004fd112` to the view-zero traversal at `0x004f83f0`. The resident Scene DLL
lends the identity of the World it is about to deliver. Queue entry verifies the
receiver before that World can reach the host. The original executable hash
must match `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`.

The fixed-size `.scene` mapping beside the resident World channel is initialized
by the host for one session nonce. The producer gives each publication an odd
serial while writing and releases an even serial on commit. The source thread
copies only the record belonging to its current V5 request, **before** the
existing acknowledgement allows PE32 to proceed. It also copies the matching
published light bytes and borrows the acknowledged terrain ring sequence from
the existing cache worker. The producer supplies sparse cell-definition and
flag differences since that terrain publication. Packet lengths, row bounds,
session nonce, World generation, map generation, terrain sequence and light
serial/tick/geometry are checked independently. The
[wire header](../../protocols/include/mnm/live_scene_world_v1.h) defines field
offsets, bounds and refusal codes.

The camera fields come from the pinned World receiver and the viewport from
the current traversal call. The source binds the resident target size as well
as the viewport. The original caller adds 32, 16, 32 and 80 to the four edges
at `0x004fcfcc` before traversal. The host retains that box for scene traversal
and derives the render clip used for the GPU import. The published player
selects terrain admission for each snapshot. In camera mode one, a cell whose
low two flag bits exceed that player is excluded. The World terrain policy
covers player values 0 through 3. The host resolves the terrain SPR/TTD using
the map label.
The terrain SPR revision covers the ordered normalized frame bytes of the
active bag. The bounded entity rows carry a logical type and owner, fixed
display frame and offsets, fine and cell positions, a normalized frame
fingerprint and the revision of its complete frame catalog. The host checks the
preferred resource in the SceneSession manifest, then permits an unambiguous
match among explicitly configured resources of the same kind. This keeps the
resource ID stable across display frames even when the stock game assigns
different wizard skins to the same actor type and owner. Fingerprints omit the
legacy palette-pointer lane.

The creature active store at `0x0050639e` and the effect active store at
`0x0049433a` increment the generation of an inactive slot before the unchanged
store runs. The observer verifies both instruction sequences before installing
either detour. An already-active receiver preserves its allocation identity.
PE32 storage addresses remain local. An entity is identified by family, slot
and allocation generation within its map lifetime. After map creation or
restoration, active slots receive fresh identities on the first admitted scan.
The details of the original pools and activation writes are documented in the
[entity lifetime map](../runtime/entity-lifetimes.md).

| Lifecycle event | SceneSession admission |
| --- | --- |
| Pause or repeated tick | The resident owner can repeat the last completed image. A new publication at the same tick refreshes the imported poses and can redraw a changed camera. |
| Camera-only World | A view-zero publication uses the current original camera and viewport. An extent change recreates the scene. Other views use the resident compatibility frame. |
| Skipped ticks or tick regression | A fresh presentation epoch starts from the current displayed poses, terrain and published light. The host does not advance animation or lighting for the missing ticks. The serial wrap from UINT32_MAX to zero is a normal adjacent tick. |
| Save and Load | Save keeps the current scene identity. Restored terrain creates a fresh map generation and scene, including when the new scenario has the same dimensions or tick. |
| Map retirement | The acknowledged release or a newer map generation drops scene resources, even when no further World is imported. Previously sealed presentation frames keep their ordinary lease. |
| Unavailable publication or unsupported input | The generation uses the completed native resident compatibility frame. The next available scene reconstructs presentation from its own snapshot. |

The opt-in path currently imports terrain, fixed creature body poses and
generic single-display effects. A null generic effect display publishes an
entity identity with no draw. Special effect bags at types `0x17` and `0x21`
and actors with unresolved visibility publish their identity and an explicit
unsupported display status. The renderer uses the compatibility frame for a
snapshot with an unsupported display. It still runs the
original queue and the existing native compatibility renderer. Pixel parity
for picking-dependent output, attachments, visibility-dependent actors, other
effect branches, and map-linked objects needs additional recovery and live
comparisons. The adapter is scoped to synchronous GPU production on the owned
V5 route. Full-scene and default-player replacement remain pending.

## Resident terrain batch

The optional resident terrain batch consumes the same pre-traversal snapshot
and the acknowledged one-way terrain placements. It joins the native terrain
body plan to the visible subset that PE32 submitted in the mixed stream. The
host retains each placement's cell, frame, style and coordinate translation
after decode. It checks the render extent, cell, frame, anchor relative to the
view origin, shade and exact SPR body bytes with the palette pointer lane
normalized. It uses the resident operation's established clip, selected
palette, order and destination surface.

The original batch and return are verified before the render owner selects
the candidate. The host prepares every replacement before applying any.
A refused World continues with its original native resident stream. After
commitment the resident owner renders the stream once and uses the existing
World import and failure path. The pilot preserves previous canvas pixels,
later HUD operations, the wire, the PE32 queue and its caller-visible writes.
`MNM_LIVE_SCENE_TERRAIN_BATCH=shadow` enables comparison and
`MNM_LIVE_SCENE_TERRAIN_BATCH=1` enables substitution. See the
[launcher instructions](../../apps/scene-session/README.md#scenesession-terrain-in-the-resident-draw-stream).


## Terrain-only publication version 2

The `.scene` mapping still opens with its version 1 marker and the same
session lease. An even committed record can carry version 2 when the
terrain-only replacement mode is selected. Version 2 ends at the 180-byte
header. The actor/effect count, edit count and full terrain art digest are
zero. It carries the frame count, acknowledged map revision, shared light,
current camera and canvas extent. The same original World owner and queue
identity guard apply.

The version 2 consumer borrows the immutable acknowledged map. It
reconstructs ordinary candidate rows from these inputs and checks the
entire visible cohort against the existing one-way cells, frame ordinals,
anchors, shades and normalized sprite data before substitution. The
selected clip, palette, return validation and authoritative mixed order
come from the existing route. Exact matching allows the renderer to keep
the byte-identical sprite and palette lease instead of reconstructing a
second payload. If the live state has outrun the committed inputs, a
mismatch refuses before rendering. Selection uses the existing native
resident stream for that World. The full-scene consumer requires version 1.
