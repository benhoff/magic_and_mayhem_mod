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
session lease. An even committed record carries version 2 when the terrain
batch selects `committed` and the creature batch is disabled. Version 2 ends at the 180-byte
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

## Compact creature publication version 3

The header keeps the version 2 terrain and light bindings. Its count at
byte 148 is the number of 104-byte creature pose records. The record stays
bound to the same session nonce, World and queue. The PE32 owner extends
it under the normal sequence guard only when the existing body asset
route emits an ordinary primary World raster. The zero-edits and zero
terrain-art-digest requirements still apply.

Each record carries the resident operation sequence, actor slot, allocation
generation, creature family, local SPR frame, raster kind, and the original
queue anchor and signed depth key. It also carries the cell, fine position,
motion residual, traversal cell anchor, visual layer, animation frame
offset, priority, and the consumer's translation from queue to raster
coordinates. The final word records whether an adjacent kind-33 terrain
row in the sorted queue had the same depth. The protocol header defines the
exact lane order.

The guarded ordinary appender at `0x004fa61d` sees the actor receiver and
validates the installed asset. The primary raster continuations at
`0x00500584`, `0x005005a2` and `0x005005c0` confirm the sorted row, exact
sprite bytes and palette through the existing native asset reference. A raster that
matches more than one captured actor row is omitted from the sideband. Actor
allocation tracking installs the creature store detour at `0x0050639e` and
lazily assigns identities for restored active slots. There is no actor or effect
pool scan. The resident source owner reads the final record before World
acknowledgment.

The host verifies every tagged placement in a World before committing any
creature draw. It checks the family, frame, raster kind, projected anchor
and depth, and the translated anchor at the original operation sequence.
The validated ordered operation keeps its clip, blend, palette and exact
asset lease. Unsupported draws use their existing records. The current
admission covers single-cell bodies without active route projection or
airborne state. The family-17 depth override and alternate views stay on
the existing route. A tagged mismatch leaves the complete creature cohort
available to the resident renderer.

## One-way terrain deltas in versions 4 and 5

Terrain batch mode `1` publishes the version 4 header followed by up to
16,384 sorted 12-byte edits. An edit contains its cell ordinal, definition
index and the original flags8 and flags10 words packed into one DWORD.
The PE32 owner compares the live and acknowledged cells before view-zero
traversal. It scans the wrapped camera span on each axis. Mode zero uses the
inclusive cut and mode one includes every layer. This covers every cell
that the later viewport clip can visit. Ordinals are published in increasing
order even when an axis wraps. Invalid footprints, definition bounds or
overflow refuse the publication.

Version 5 keeps the edit prefix and appends the version 3 creature records
under the same serial and World owner. The terrain-art digest stays zero
for both versions. The normal source lease binds the record, current light
and acknowledged map revision before the existing World ACK. SceneSession
applies the immutable delta overlay only while preparing the ordinary body
plan for this World. Later publications carry their own delta prefix. Only validated
resident operations use the prepared terrain. The source remains one-way
and the resident import keeps the established HUD order.

## Mixed scene shadow witness version 6

`MNM_LIVE_SCENE_SHADOW=1` and a budget of 1 through 32 in
`MNM_LIVE_SCENE_COMPARE_FRAMES` select the larger diagnostic mapping. The
terrain owner still publishes the rich version 1 snapshot before traversal.
At the matching original consumer entry (`0x005002a0`), the resident PE32
adapter appends the witness and commits version 6 under the same serial and
session/World identity. Versions 1 through 5 retain their ordinary mapping.
The witness contains the receiver mouse coordinates, original ground XYZ
and maximum depth, and at most 12,000 post-visibility rows. Each row is four
signed little-endian DWORDs in order: depth, anchor X, anchor Y, kind. Kind 9
publishes zero for both anchors because those fields have different meanings.
Kind −2 marks a hidden row.

The host derives the candidate queue and ground pick from the snapshot.
The witness supplies the comparison only. The report records ordinal
differences, hidden counts, adjacent original depth ties and differences
at tied ordinals. Each `queue_membership` entry counts rows of one kind.
Placement matches use normalized anchors. Row matches also require equal
signed depth. Both counts preserve multiplicity and ignore order. The report
also counts complete tuple matches at the same overall ordinal and at the
same ordinal within that kind. Kind 9 retains its normalized zero anchors.
Identical row tuples can represent different art. A
separate OpenGL context owns the candidate's GPU allocations and readback.
The host compares its RGB565 viewport against the
ordinary resident output for the same World. The renderer presents the
ordinary resident frame throughout. The native pick reads the frame plan's
camera and accepted terrain, preserving the original ground XYZ and depth
distinction. Actor targeting, ground submission-slot identity and
game-side writes remain outside the witness.

The witness reuses the No-CD addresses registered for
`RE.terrain_traversal`, `RE.world-ground-picking` and `RE.sprite_queue`.
The [view-zero traversal](../runtime/terrain-traversal-rotations.md) begins
at `0x004f83f0`, the [ground receiver](../runtime/ray-z-recovery-20261109.md)
runs through `0x004f8960`, and the [queue consumer](../runtime/sprite-queue-order.md)
begins at `0x005002a0`. Those records own the original function mappings.
## Cell creature state versions 7 and 8

Version 7 keeps the version-1 entity rows. Each terrain edit gains a fourth
little-endian word containing the primary creature slot, or `0xffff`.
Edits retain the cell order and include occupant-only changes relative to the
same committed terrain revision. After the edits, six words give the actor
state count, secondary slot count, visibility player (`-1` gives unrestricted
visibility), fog switch, art view, and the active player's shade floor.

One 56-byte state row is supplied for every creature entity. The words
are slot, flags, two signed drawing residuals, three signed route-cell
coordinates, facing, signed airborne state, body and shadow selectors,
two signed shade adjustments and the signed combat target layer.
Flags describe recorded visibility, the primary's occupancy update, a
downward shadow search, usable route state, combat placement, and
unsupported pose branches. A combat layer of `-1` gives the original
out-of-pool target case. Inactive combat placement carries zero. A shadow selector of `-1` denotes
no shadow. The ordered secondary list follows as one slot word per member.
Actor identities and allocation generations are bound by the base entity rows.
The consumer checks the extent, active slot references and duplicate members.

Version 8 appends the original version-6 consumer witness after that complete
version-7 source. The original queue supplies comparison data. SceneSession
constructs body and shadow rows using only the source snapshot and its
installed art. The current path is restricted to view-zero shadow use,
ordinary body printers and kind-1 shadows. Combat relocation uses the
target layer and facing without changing the projected body anchor. Alternate
body animation and draws requiring original jitter remain outside this scope. The original owner still supplies the displayed animation and gameplay.

## Creature owner icon state versions 9 and 10

Version 9 adds four words after the version-7 creature state header. They
supply the normalized marker sprite catalog revision, its frame count, the
signed owner-icon shade floor and the original force-icons switch. Each
56-byte creature row grows by four words. Those words contain flags, the army
marker selector, and the signed X and Y of the first ANI attachment before
the footprint adjustment. Flags record original selection, action three, and
unavailable marker data. An unavailable entry supplies zero in the other
three words. Secondary slots follow the extended actor rows.

SceneSession uses the same per-visit actor admission as for bodies and
shadows. Without the force switch, the icon requires an unselected actor
owned by someone other than the visibility player and a cell shade at least
as high as the threshold. Action three suppresses either path. The marker
frame is the army selector plus 26 with the original frame-zero fallback.
The icon uses the projected actor anchor with the first attachment in place
of the body ANI offset, and cell priority plus eleven without the secondary
body offset. The installed marker SPR must match the normalized catalog.
The current capture excludes rectangle selection, where original sprite
picking can change the shade before the icon gate.

Version 10 appends the separate original consumer witness. Run the shadow
comparison with `MNM_LIVE_SCENE_CELL_CREATURES=2` for versions 9 and 10.
Setting it to `1` retains the versions 7 and 8 body and shadow path. A replay
with owner icons requires the same World's committed light publication.

## World particle pool versions 11 and 12

Version 11 extends version 9 after the ordered secondary creature slots.
Its header carries the active pool count, the particle emitter clip,
the normalized fly SPR catalog revision and frame count, and two R250
indices. The next 250 words are the pre-traversal R250 state. The ordered
pool rows carry signed fine XYZ and class extents, a raster selector,
and the owning actor's visibility bit for the current player. The current
slot ordinal is its identity within the snapshot. Pool slots may be reused
between snapshots.

SceneSession visits the pool in reverse slot order. It gates each particle
on the low visibility bits of its terrain cell, clamping the lookup at the
top layer. It then uses the camera's toroidal projection, class extents and
clip, and the original wrapped depth priority. The depth uses the fine
position's cell centre and layer height plus one. The scene keeps a queue
row when the original method would emit no pixels. The fly renderer binds
the installed `Sprites/flys.spr` catalog and advances a local copy of the
R250 state in candidate order. Supported non-raster classes keep their
queue rows without a draw command. An admitted unsupported raster class
refuses the shadow candidate.

Version 12 appends the independent consumer witness. Setting
`MNM_LIVE_SCENE_CELL_CREATURES=3` on the Forest shadow path selects versions
11 and 12. Modes 1 and 2 retain the previous wire formats. The current
particle comparison covers view zero and the RGB565 first-table route.
The candidate's sprite choices depend on its own sort order.


## Mixed cell queue, versions 13 and 14

`MNM_LIVE_SCENE_CELL_CREATURES=4` selects the view-zero Forest mixed
queue shadow. Version 13 extends version 11 with one little-endian u32
per active effect, in entity record order. Each value gives the effect's
zero-based position in the original cell list. The producer follows the
cell's u16 head at offset `+2` and the effect's u16 next slot at
`+0x1a0`. The list terminator is `0xffff`. An effect absent from its
cell's list has the wire value `0xffffffff`.

SceneSession groups its terrain, effect and creature draws by traversal
visit and appends particles after the cell visits. Inside a visit, the
candidate follows linked-effect and creature row order, then passes its
complete queue to the recovered signed-depth sorter. The legacy renderer
continues providing the displayed frame in this mode.

Version 14 first appends the existing consumer witness and then appends
the same number of independently observed pre-sort rows. Both arrays use
the existing depth, X, Y and kind tuples. The pre-sort sample is taken at
the call from `0x4fd3cc` to `0x4fff60`. The consumer sample is after
sort and visibility, at `0x5002a0`. The producer requires the original
queue address, publication serial and row count to agree before
committing version 14. The host shadow requires version 14 before taking
a snapshot in mode 4. Earlier modes keep their own wire formats.


## Projected shadow clip layer, versions 15 and 16

Mode 5 appends one little-endian u32 after the version 13 effect
ordinals. It carries the original primary consumer's clip layer from
`0x6c5c80`. The value `0xffffffff` denotes the software consumer, which
skips this clip step. The primary route here covers zero horizontal clip
padding. Version 16 appends the same two queue witnesses as version 14.

For kind 1, the native producer computes the signed low word of
`fineZ - 16 * clipLayer`. The consumer combines it with the shadow
anchor Y and the resolved SPR height minus origin Y. An edge strictly
inside the viewport replaces the bottom for this draw. The sentinel
`0x8ad0` keeps the base viewport. Kind 1 has no auxiliary draw under the
cut. The source carries the layer, with no per-draw clip or pixel oracle.

## Colour copy and additive particles, version 17

Version 17 was introduced for the 800×600 Forest pilot. It retains the version
15 fields and adds eight bytes to each
particle row. Raster tag 3 carries a 1×1, 1×2, 2×1 or 2×2 RGB565 copy
rectangle as four little-endian pixel words in row-major order. The publisher
reads the uniform channels or the current per-pixel colour plane before
traversal. Raster tag 4 carries an equally bounded additive rectangle using
three low-16-bit RGB channel increments. The fourth word is zero. Other
raster tags leave the complete extension zero.
SceneSession derives clipping, anchors and order from the same particle
placement inputs as the fly rows.

The PE32 publisher admits the recovered colour draw method `0x54ab60`
for the class tables `0x5c7494` and `0x5c74b0` in the primary RGB565
path. It also admits additive methods `0x54ab00`, `0x54aaa0` and
`0x546540` through their recovered class bindings. It reads the current
owner visibility gate for `0x546540`, retaining rows whose gate suppresses
the raster as silent rows. Other particle raster states use compatibility when
admitted to the viewport. Versions 15 and 16 retain their original layouts.
The original raster supplies the same-World RGB565 reference for the
host's composed-frame check before import.


## Creature body palette, version 18

Version 18 keeps the version 17
layout and admits bit 6 in each creature draw-state flag word. The publisher
sets the bit when the pre-traversal creature's 16-bit palette selector at
`+0xcfb` equals one. The No-CD body append reads this field at `0x4fa5cd`.
`0x4ffd99` stores it in the queue entry and the primary draw loads it at
`0x5004a4`. Zero selects the normal palette. Other selector values mark the
pose unsupported in this publication. Versions 7–17 still reserve that bit
where they include creature draw-state flags.

The Forest profile binds the installed creature's blue-tint palette using the
same 16-table shade count as its normal palette, with the blue lighting levels
and the original session's binary64 arithmetic. SceneSession applies the
selected palette to the creature body in its existing queue position.
The independently recorded original compatibility raster serves as the
comparison. This field covers primary creature body selection. A sprite
crossing the roof clip still requires the separate lower pass.

## Blended colour particles, version 19

Version 19 keeps the version 18
layout and adds three raster tags to the particle row. The traversal
publication leaves the destination size zero. At matching World queue
entry the producer commits the bound surface dimensions under the serial
before host acquisition. A prior dialogue or HUD target may still be bound
during traversal. Mismatched queues, generations or missing queue targets
invalidate the packet. This step reads no draw entries.

For the two colour
classes handled by `0x54ab60`, the publisher reads the mode at object
offset `+0x1c` before traversal. The four little-endian words hold the same
row-major RGB565 source plane as tag 3, with zero in each unused word.

| Original mode | Wire tag | Composition |
| --- | --- | --- |
| 0 | 3 | Copy |
| 1 | 5 | Quarter destination |
| 2 | 6 | Half source and half destination |
| 3 | 7 | Quarter source |

SceneSession applies the existing RGB565 rectangle blend at the particle's
sorted position. The destination comes from the canvas at that point in
the queue. Tag 4 remains additive. Versions 17 and 18 reject tags 5–7.
The 1–2 pixel bounds on each axis still apply. Unrecognized modes publish
tag 0 and force compatibility if the row is admitted for drawing.

## Creature under the pointer, version 20

In version 20 the final word
after the clip layer is zero for no hit or the creature slot plus one.
Traversal reserves it as `UINT32_MAX`. The matching World queue entry
publishes the resolved value and destination dimensions under the same
serial. An unresolved word, an unknown slot, or a slot without creature
draw state invalidates the snapshot. Versions through 19 have no such word.

In this NoCD build, the original picker at `0x004fcf50` supplies a class
at `0x006a5134` and a candidate at `0x00656600`. For class 2 the producer
checks the candidate against the active pool at `0x006def58` with stride
`0xe4b` and verifies its slot, type and owner against the published entities.
The producer reads no draw rows. Rectangle selection remains outside the
Forest snapshot domain.

The original pre-sort adjustment at `0x004fd35e–0x004fd3c4` adds 32 to
the body's queued shade, capped at 127, and selects palette mode 2 when
the owner differs from the player. SceneSession applies this after light
quantization and leaves the shadow, owner marker and depth unchanged.
The Forest profile builds the red table with binary64 rounding. An own
creature keeps its previous palette. Simulation and picking remain in the
original game.

## Linked artifacts, version 21

Version 21 introduced the artifact section. After the clip
layer and before the final creature hit, read the following little-endian
32-bit words.

| Words | Meaning |
| --- | --- |
| 2 | Number of displayed artifacts (0–2048), signed exclusive light threshold (−129 when disabled) |
| 11 per artifact | Slot, linear cell index, printer kind, fine lift (0–15), frame, signed X and Y animation offsets, frame bytes, normalized frame hash, art hash, frame count |
| 1 | Picked artifact slot plus one, or zero |

The producer walks cells in physical index order and preserves each
chain's link order. NoCD traversal at `0x004f8960` starts at cell +6.
Slots index the pool at `0x006b1248` with stride `0x7e`. Follow the
16-bit link at +0x28 as in `0x005437f0`. Stop at 0xffff or an inactive
slot. Leave any repair to the game. Validate membership and reject repeated
active slots. Objects without a display contribute no pose. The artifact
candidate at `0x006dbea4` is independent of the final creature hit class.
Both hit words start at UINT32_MAX and resolve at matching queue entry.
Unknown or unresolved picks invalidate the snapshot.

The view-zero planner applies the cell fog and light gates and inserts
artifacts between effects and creatures at visit priority +2. It uses
cell centers for depth and keeps offscreen submissions in the sort.
A pointer hit adds 32 before light quantization. The player checks the
bank and frame fingerprints. Unsupported printers and missing palette
bindings refuse native presentation. Older versions supply no artifacts.

## Secondary creature printers, version 22

In version 22 each creature state
row grows from 72 to 80 bytes. Immediately after the 16-byte owner icon
state, read two signed little-endian 32-bit printer kinds. The separate
creature traversal list and both trailing pointer hits keep their previous
layout. Versions through 21 omit both kinds.

The No-CD cell producer reads two banks at offsets 120 and 240 from the
table at actor +0xcf7. The same mode at +0xbf3 indexes each 30-word bank.
A value of -1 skips that slot. The slots keep priorities +7 and +8 even
if the first is absent. The publisher sends neither pointers nor raster
commands. The existing World tick at byte 48 supplies the phase.

For kinds 15–22 the native player derives amplitude as kind minus 14.
For horizontally contained sprites it uses the sine table from `0x5806f0`
with binary64 precision and period twice the amplitude. Horizontally
clipped sprites use the 16-row triangular wave and whole opaque runs.
The pass samples the destination through the body mask. An out-of-bounds
sample retains the destination word under the native edge policy.
Other secondary kinds on admitted creatures are unsupported. Comparison
covers the observed amplitudes 3 and 6, with no general claim about
other floating-point environments or a split crossing a visible body.

## World terrain tint, version 23

Version 23 introduced the underwater terrain tint block. After the signed
clip layer and before the artifact count, read 24 bytes containing red,
green and blue coefficients in that order. Each is a little-endian IEEE
754 binary64 value. Reject truncated packets, nonfinite values and
magnitudes above 1,000, consistent with the terrain source catalog.
Both picked slots remain the final two words.

The No-CD publisher samples the same three doubles starting at
`0x005e15d8` as the terrain source channel. This is World input, so
neither the tick nor the map revision determines the tint. The opening
captures use (-0.1, 0.1, 0.6). The later checkpoint and combat captures
use (-0.3, 0.1, 0.7).

SceneSession applies the three values to the existing refreshed terrain
palette below the camera's special layer for eligible kind-33 draws.
The profile still supplies the intensity and saturation settings and the
fallback tint for earlier versions. Returning to an older packet restores
that profile tint even if the resident sprite has not changed.

## Extensible tagged sections and 4-view scope, version 24

`MNM_LIVE_SCENE_FOREST_PRESENT=1` selects version 24 (`MNM_LSW_EXTENSIBLE_VERSION`),
the extensible TLV envelope that replaces one-off monolithic version bumps.
After the v23 24-byte terrain tint block and the artifact header/rows, and
immediately before the final two pointer-hit words, read a little-endian
32-bit section count (0–64) followed by tagged sections bounded to 256 KiB
(`MNM_LSW_EXT_MAX_BYTES = 262144`) total payload:

| Header word | Meaning |
| --- | --- |
| 0 | Non-zero unique section tag |
| 1 | Payload byte length |
| 2 | Flags: bit 0 (`MNM_LSW_EXT_REQUIRED`) requires decoder understanding; upper bits must be zero |

Decoders refuse unknown required sections, duplicate tags, or unknown flags,
and skip unknown optional sections cleanly. Future engine descriptors append
new section tags without incrementing the packet version.

### Tag 1 (`MNM_LSW_EXT_EFFECT_DRAW`, required)

Carries one little-endian 32-bit global flag word followed by one 8-byte row
per active effect entity (`family == 1`) in entity-row order:

| Offset / Field | Meaning |
| --- | --- |
| Global word bit 0 | Global effect-blend toggle (`0x006de6e1 != 0`); upper bits must be zero |
| Row word 0 | Effect `SpritePrinter` kind (`entity + 0x21e`) |
| Row word 1 | Bitmask: bit 0 lit (`0x0049a5f0` / `LightSourceAffected`), bit 1 visible (`entity + 0x22a != 0`), bit 2 always visible (`0x0049aa30` + `0x00506220`), bit 3 height clipped (`0x0049a600` read-only mirror without the `+0x198` cache write); upper bits must be zero |

The No-CD publisher reads all fields before traversal without invoking
mutating helpers, including special effect bags `type == 0x17` (falling terrain
block from `0x0068995d` / `Terrain.spr`) and `type == 0x21` (totem/guardian
marker from `0x006593e0` / `markers.spr`). `LiveSceneWorldPlayer` uses
per-instance `creatureDraw` and `effectDraw` descriptors to resolve sprite
banks directly by catalog hash across `profile.assets` without requiring
hardcoded per-type tables. Both effects and artifacts use the shared
`SpritePrinter` (`0x005002a0`) emitter covering copy (`0`/`31`), shadow (`1`),
2-pass/4-pass effect (`2`, `0x0057e8e0`), alpha blends (`3`–`5`), water (`6`),
run/tinted outlines (`7`, `12`–`14`), additive (`10`), shimmer (`11`),
displacement (`15`–`22`), row-effect sampling (`23`–`30`), and `32`–`34`.
In `SceneSession`'s mixed-cell effect loop, v24 effects follow the exact
`0x004f8960` cell-chain semantics: a height-clipped effect breaks out of
the remaining chain for that cell, and admission requires
`(visible && (ownShadeFloor < cellLight + 15 || alwaysVisible)) || (first && player < 0)`.
Absent-display v24 effects remain in the cell chain so height-clip breaks
and first-entry spectator rules match the original traversal.

### Tag 2 (`MNM_LSW_EXT_CREATURE_VISUAL`, required)

Carries one little-endian 32-bit global flag word (bit 0 = `0x006899c9 != 0`
afterimage suppression) followed by one 15-word (60-byte) SM09 visual
descriptor per active creature in entity-row order:

| Words | Meaning |
| --- | --- |
| 0 | Bitmask: bit 0 haste (`+0x778`), bit 1 flag8c (`+0x8c`), bit 2 targeted (read-only mirror of `0x0051e260`/`0x004fd29f`, never mutating `+0x6e4`), bit 3 allied, bit 4 valid vertical bar (`+0x6b4`), bit 5 valid secondary attachment & corners |
| 1 | Signed task icon index (`+0x8e9`, `-1` when absent) |
| 2–3 | Signed raw secondary attachment pair (`display + 0x24`, `display + 0x28`, matching `0x005072c0`) |
| 4–11 | Four signed corner `(x, y)` pairs from `0x006a5f80 + type * 0x5c9` selected by `(view, facing)` (`0x00505aa0`/`0x005e4dec`) |
| 12–14 | Vertical health bar `(width, height, fill)` from `actor + 0x6b4` (`2..64`, `fill <= height - 2`) |

`SceneSession::compose` maintains a session-owned 3-entry per-`(slot, generation)`
visual history ring (without double-rotating on same-tick recompositions) and
renders afterimages (`kind` 5/4/3, or 3 for type 13/`flag8c`), target corner
markers (frames 4–7 from `owner-markers` at `wrap + 5000`), selection corners
and task icons (base `0`/`8`/`12`/`34` + optional `task + 16`), and post-queue
clipped RGB565 vertical health bars via `mnm_vertical_bar_pixel` (`0x0058f890`).

### Tag 3 (`MNM_LSW_EXT_CREATURE_EXT`, required)

Carries one 5-word (20-byte) extended creature state row per active creature in
entity-row order:

| Word | Meaning |
| --- | --- |
| 0 | Bitmask: bit 0 Levitate jitter (`actor+0x798 != 0 && actor+0xa0 != 1`), bit 1 electrocution history frame override (`actor+0x855 != 0`), bit 2 reset secondary shade (`actor+0x821 != 0`), bit 3 box-select eligible (`actor+0x89d != 0 && owner == player`) |
| 1 | Palette index (`0..6`, full `0x00505730..0x00505778` chain: base, underwater, greyscale, bright, frozen, desaturated/green-recolour, red enemy) |
| 2 | Signed `waterSinkDelta` (`actor+0xcff` Y shift for underwater two-pass splits) |
| 3 | Signed `historyFrameOverride` (SPR frame for electrocution history/afterimage rows when bit 1 is set) |
| 4 | Reserved (must be zero) |

`planCreatureCellDraws` supports all `0x005002a0` creature body/secondary
printers (`0`, `2..7`, `10..32`, `34`), box-selection AABB `+32` cascade
(suppressing the enemy red palette inside an active mode-3 rectangle), pre-jitter
history rings, Levitate jitter advancing the shared `Kind8Random` state before
sorted `kind == 8` particles, full 7-node palette chains loaded via
`CFG/Encrypted/tables.cfg`, and two-pass underwater bottom-split clipping
(`allowTwoPass` with negative `clipOffset` and `waterSinkDelta`, emitting Pass 2
continuations with `paletteIndex = 1` for indexed-8 printers `{0, 2, 3, 4, 5, 31}`
when `shade != -127`).

### Tag 4 (`MNM_LSW_EXT_PARTICLE_EXT`, optional)

Carries Cure (`0x006f2268`), Subvert (`0x006f21e8`), and fading-gib
(`0x005c752c`) sprite catalog revisions/frame counts followed by one 5-word
(20-byte) extended particle descriptor for each pool slot marked
`MNM_LSW_PT_EXTENDED (8)` in the base particle table:

- Subkind 1 (Cure) and Subkind 2 (Subvert): `<= 50` RNG skip gate plus second
  RNG draw selecting the frame in `Cure.spr` / `Subvert.spr`.
- Subkind 3 (Fading gib): resolves the matching `Creatures/BodyParts/*.spr`
  bank by catalog revision and selects the fade printer across all four
  original lifetime thresholds.
- Subkind 4 (Colour rectangle) and Subkind 5 (Additive rectangle): supports
  arbitrary `1..64` pixel widths and heights with original palette/RGB565 color
  and additive-blend semantics.

### Tag 5 (`MNM_LSW_EXT_TRAILS`, optional)

Carries the normalized `Sprites/Lines.spr` (`0x006ddd30`) catalog revision,
frame count, and up to 1,024 active 3D world-space trail segments (`kind == 9`).
`SceneSession` performs the exact `0x004e0480` / `0x004dfd00` / `0x004df9a0` /
`0x004df840` toroidal unwrap, 3D voxel AABB clipping (`z -> x -> y` outcode
order, endpoint-relative multiply-before-divide with truncate-after-add),
wrap-jump rejection, 2D screen clip, and Bresenham additive stamping with
`Lines.spr` (`shading.count = 2` per `0x0046a611`). Note that unpatched
`Chaos.exe` (`0x004e0758..0x004e075c`) passes `0, 0` instead of the `-30000`
(`0x8ad0`) sentinel when pushing `kind == 9` rows to `0x004ffd30`, causing
`0x005002e1` to read `subseg[k].x2 - subseg[k+1].x1` from stale trail buffer
memory as `clip.bottom`; native `SceneSession` deliberately does not replicate
that out-of-bounds stale-memory clip bug.

### Tag 6 (`MNM_LSW_EXT_SCENE_CONTROLS`, optional)

Carries scene-level control state captured before traversal:

| Words | Meaning |
| --- | --- |
| 0 | Flags: bit 0 `runVisibility` (`*(u8*)0x005e140c != 0 && (word(MAP+0x66ca) != 0 || word(MAP+0x66ce) == 0)`, matching `0x004fd3d1..0x004fd42e`), bit 1 `boxSelectActive` (`0x006903e8 == 3`), bit 2 `highRes` (`0x006de6d5 != 0`); upper bits must be zero |
| 1–4 | Signed box-selection rectangle `(left, top, right, bottom)` from `0x00690438` when `boxSelectActive` is set |
| 5–6 | Signed destination clip padding `(clipPadX, clipPadY)` from `0x006e1f70` / `0x006e1f74` |

`SceneSession` gates its visibility pass on `runVisibility`, applies `clipPadX`
to sprite destination clipping, and adopts the pre-World GPU canvas via
`SceneStart::retainedCanvas` (`SceneRenderer::adoptGpuCanvas`) with zero GPU
readbacks so uncovered terrain cracks retain the prior canvas pixel exactly as
the original `CanvasWorld` does.

### Multi-view (`0..3`) and realm-independent live presentation

Both PE32 publication (`live_scene_inputs` / `live_scene_publish`) and host
decoding/planning (`LiveSceneWorldSource`, `SceneSession`,
`planCreatureCellDraws`, `planParticleCellDraws`, `prepareTerrain`) accept
all four isometric camera views (`0..3`) using the recovered 4-view
projection, wrap-priority, route, combat-depth (`0x004eadf0`), width-2,
type-8, and type-17 formulas. `ResidentLiveScene` lifts the
`"Realms/Celtic/Forest"` and fixed `800×600` presentation locks, admitting
any non-empty realm path (normalizing Windows backslashes for `Terrain.spr`
and `Terrain.ttd`) and valid surface up to `2048×2048` under host-side bypass
or the opt-in diagnostic pixel-diff gate. Versions through 23 retain their
previous wire layouts and profile fallbacks.
