# Native UI surface composition

The host can recompose a single RGB565 UI surface and perform its final copy in
one ordered transaction. The implementation is portable C++ and uses the same
native bitmap, glyph, panel, fill and copy routines as the canvas producer
renderer. It runs without a GPU or Wine. CPU storage is private to the
transaction, so a refusal exposes neither a partial surface nor a partial copy.

## Inputs and outputs

The compatibility entry reuses the [No-CD V1 canvas producer encoding](../formats/canvas-producers-v1.md).
The envelope declares one queue and contains a source-only prefix with no queue
markers. The batch starts with CREATE records for two distinct logical canvases,
followed by the fills, encoded artwork, glyph and panel operations in execution
order. The UI canvas can also receive direct-word icon rasters and tightly
packed RGB565 fades. Fills may initialize the copy destination. The final
record copies the finished UI canvas to the output canvas using the existing
opaque or single-key geometry. Every record agrees with the canvas dimensions
supplied by its CREATE.

The two canvases begin undefined. Artwork and fills establish pixels before
bevel or glyph blending reads them. The final copy samples the completed UI
surface. A keyed copy preserves defined destination pixels where the source
matches the key. Both returned images must be fully defined. The decoder limits
each batch to 4 MiB and 512 records. Named BMP and JPEG sources use the existing
read-only asset resolver under a caller-supplied asset directory. Original
output bytes are excluded from the transaction inputs.

To run a closed packet, build `mnm-compose-ui-surface` from
`compat/legacy/ui-surface` and run
`mnm-compose-ui-surface INPUT.bin ASSET_DIRECTORY NEW_OUTPUT_DIRECTORY`.
The output contains `ui-surface.565` and `ui-output.565` in tight little-endian
row order.

## Verified scope

The release and sanitizer controls exercise fill → DIB → bevel → glyph → keyed
copy, show that swapping artwork and bevel changes the result, and refuse seven
malformed or undefined histories. On AArch64, the retained Quick Battle input
also reproduces all 1,056 packed words of the original 48×22 Control Limit tile
by SHA-256. Its request uses the allocation and fill at `0x4de900`, the No-CD
redraw at `0x4de6c0`, and the copy selected by `0x4de860`. The test replays the
retained fill, BMP, four glyph records and final copy. It rebases the copy to
an authored background the size of the tile. The tile uses no bevel and has no
words equal to its source key. The separate ordered control exercises both.

RGB555 and surfaces that read game-owned history across transactions remain
outside this interface.

## Live Control Limit copy

An original-active No-CD Quick Battle on map 2 with zero items captured the
first two World queues. The tile was created and filled before queue 1. Bitmap
loading returned, the original Lock returned with a 96-byte pitch, and four
glyph draws completed on the same 48×22 logical canvas. The bitmap and glyphs
run inside the redraw at `0x4de6c0`. The pinned instructions call Unlock
after text layout returns. The trace saw no later Lock or release of this
logical generation before the copy returned.

The observed keyed copy entered from `0x4de8a4` immediately after the
pre-copy source checkpoint. It copied to (714, 442) on the 800×600 draw
canvas after World queue 1 returned and before queue 2 entered. The portable
compositor used the captured fill, encoded BMP and glyph inputs. Its tile
matched all 1,056 words of the live source checkpoint, and its final copy
matched all 1,056 words in that rectangle of the live destination checkpoint. The
native request used an authored background. The observed tile had no words
equal to key `0x001f`, so this comparison covers the entire copied footprint.
[Live comparison](native-ui-surface-live-quick-battle-20261129.json) ·
[Retained inputs and tested binaries](native-ui-surface-live-quick-battle-inputs-20261129.bin).

The candidate handoff for this immediate route is after the redraw's final
glyph and successful release of the original write lease, before the keyed
copy reads the surface. The compositor can form a complete private tile at
that point. A live adapter must still demonstrate the Unlock result and
destination ownership at the actual consumer, preserve caller state, and
forward the original work on refusal without applying a partial result.

For deferred copies, `0x4de892` supplies kind 1 and priority 1 to
`0x58d5b0`. The queue borrows the source and destination wrappers. At
`0x58d660` the destination status check gates dispatch. The actual keyed copy
returns to `0x58d6f5`, then the drain retires the slot. The destination and
source generation must stay valid through this drain. Enqueue alone supplies
no pixels or ownership lease. Both live observations exercised the immediate
keyed branch. The earlier timing label `copy_4de860_defer` names the immediate
call, and the marker at the actual enqueue site recorded zero calls. The
generic drain marker identifies a drain invocation without identifying a
Control Limit slot. The deferred consumer and its alias lifetime remain outside the immediate cutover.
[Deferred queue contract](cursor-ownership-deferred-lifetime-20261025.md) ·
[Retained call-target review](control-limit-copy-route-review-20261129.json).

## Copy into an owned host destination

`composeUiSurfaceInto` accepts the closed UI sequence, encoded asset
resolver, and the current caller-owned RGB565 destination. The destination
CREATE record describes the existing image. The packet supplies the ordered
source writers and one final copy. Source definition, destination identity,
extent and complete in-bounds copy geometry are validated before publication.
The copy preserves all keyed words in the destination and all pixels outside
the rectangle. Callers keep exclusive ownership of the current image for the
synchronous operation.

The standalone preview accepts
`mnm-compose-ui-surface INPUT.bin ASSET_DIRECTORY NEW_OUTPUT_DIRECTORY --onto FRAME.565 ID WIDTH HEIGHT`.
This mode produces `ui-output.565` in the new output directory from the
caller-supplied tight little-endian RGB565 image. Destination fill records
and copies requiring clipping are outside this call's admission.

The retained Control Limit request publishes all 1,056 original words at
(714, 442) in an authored 800×600 host plane. A whole-plane comparison verifies
all other 478,944 words remain equal to the authored base. Synthetic checks
cover keyed and opaque behavior and publication refusals. Only the source
asset and producer commands feed the compositor. The original pixels serve
as comparison output. A separate retained Quick Battle API trace records
`Unlock` returning zero at `0x4de79e` for a closed 48×22 RGB565 CPU lease
with a 96-byte pitch.
[Retained original API trace](drawing-api-expanded-quick-battle-20261011.json)

The headless API writes a caller-owned CPU image. The resident player uses
its drawing facade and existing keyed copy transaction for destination
publication.

## Earlier Control Limit host publication

The normal native player selects the immediate keyed path automatically on
little-endian Linux when native drawing, the resident renderer and uncaptured
glyph takeover are staged. A worker that cannot be staged, started or admitted
leaves the compatibility drawing available. `MNM_CONTROL_LIMIT_HOST=0` disables the
worker and `MNM_CONTROL_LIMIT_HOST=1` requires explicit startup admission.
The host worker composes the 48×22 RGB565 tile from the staged Control Limit
bitmap, the key-colour fill, and the live glyph frames, positions, tint and
coverage. The request carries copied bytes and the reply carries RGB565 words.
The worker uses the portable canvas producer renderer.

The adapter scopes the glyph sequence to redraw call `0x4de792` and records the
actual HRESULT at `0x4de7a4`. Only the immediate keyed call at `0x4de89f` can
publish the host tile. The drawing facade checks the exact source allocation and
Lock serial, the closed lease, the owned 800×600 destination, RGB565 format, and
key `0x001f`. The pilot compares every host word with the compatibility tile
before publishing. The existing keyed copy then consumes the tile through the
drawing facade. The compatibility composition provides the fallback.

The supervised worker replay matched all 1,056 words of the retained original
source checkpoint and refused three malformed requests. Two resident Quick
Battles on No-CD map 2 then exercised the live path. The original Unlock and
keyed copy both returned zero in each run. The normal run committed all 1,056
host words after full comparison. In the second run, pausing only the host
worker produced one timeout. The compatibility copy succeeded and both games
quit normally. These runs used the resident Qt player with software OpenGL.
The compatibility raster still runs to supply the exact comparison and fallback.
[Live results](control-limit-host-live-quick-battle-20261129.json) ·
[Test inputs and binaries](control-limit-host-live-quick-battle-inputs-20261129.bin) ·
[Earlier launch attempts](control-limit-host-focused-launch-20261129.json)

The standard native-only player also completed Quick Battle on map 2 with
independent World delivery and native music disabled. It published one host
tile, recorded successful Unlock and keyed-copy returns, and retired the
renderer on normal Quit.
[Native-only player run](control-limit-host-native-player-20261129.json)

With the setting unset, the native-only player published the tile and completed
the keyed copy. A staged worker without execute permission and a paused live
worker each led to a successful compatibility draw. The resident hard restart
published once in each of its distinct gameplay generations and quit normally.
In the paired native-only map 2 software OpenGL runs, the observed warm native
frame interval p95 was 40.8 ms with automatic publication and 63.8 ms with the
worker disabled. The two runs sampled different mixes of World and UI output.
[Default validation and timing](control-limit-default-live-20261129.json)

The combined master-based candidate repeated the normal native-only Quick
Battle with the setting unset. The host tile published after a successful
Unlock, the keyed copy succeeded, and normal Quit retired the session.
[Combined launch validation](control-limit-default-combined-20261129.json)

## Default Control Limit redraw

For the immediate keyed 48×22 RGB565 Control Limit tile, the guest intercepts
the bitmap call at `0x4de6fd` before either pixel writer runs. It checks the
source and destination drawing allocations and collects glyph positions by
running the original layout on a private font copy. The exact glyph call at
`0x4a612e` records glyph inputs without rasterizing them. The portable C++
worker composes the verified installed bitmap, key-colour fill and glyphs into
one tile. The drawing facade takes the complete tile under the original source
Lock. The original formatter, font-layout state, Unlock and destination keyed
copy retain their roles. Deferred and opaque copies still use the compatibility
composition.

The live No-CD map 2 comparison matched all 1,056 host tile words against the
earlier original source checkpoint. The host reply led to one successful
Unlock and keyed copy with zero PE32 bitmap calls and zero PE32 glyph raster
calls. A paused worker led to one timeout, one compatibility bitmap call, four
compatibility glyph raster calls, and one successful Unlock and keyed copy.
The default native-only launch and the paused-worker resident run both
completed Quick Battle and normal Quit under Wine and software OpenGL.
[Live results](control-limit-redraw-live-20261129.json) ·
[Test inputs and binaries](control-limit-redraw-live-inputs-20261129.bin)

The combined candidate repeated both live paths and the original pixel
comparison after incorporating the terrain source change.
[Combined live validation](control-limit-redraw-combined-20261129.json)

## Gameplay tooltip backdrop and border

The HUD worker also composes the gameplay tooltip backdrop and frame. The
No-CD constructor at `0x4dba60` measures the original text and binds the
original writable RGB565 tooltip surface. At `0x4dbbd6` the adapter supplies
the selected nine-frame direct atlas and canvas dimensions to the shared
worker. The portable C++ compositor tiles the center first, then paints the
edges and corners in original order. The drawing facade copies the finished
rectangle into the checked source Lock and preserves the surrounding storage.
The adapter restores the raster workspace and continues at `0x4dc06c`, where
the game renders text before Unlock and the existing tooltip copy.

The live boundary admits the gameplay tooltip object and style zero. It
requires the existing HUD worker, a supported direct-word backend, an opaque
center tile and a matching owned write lease. A refused or late reply
continues into the original backdrop and frame raster. Set
`MNM_HUD_TOOLTIP_HOST=0` to use compatibility drawing for the tooltip panel.

The independent PE32 fixture executes the original panel span with both
direct-word backends. It checks 24 panel cases, including the 151×53 live
portrait tooltip, 291,610 pixels, 7,976 guard words, and all 16 raster
workspace words per case. The live worker uses the same boundary and leaves
the tooltip's text and placement under original control.
[Live validation and original comparison](hud-tooltip-panel-live-20261129.json)

## Gameplay tooltip text

For a supported gameplay tooltip, the adapter runs the original font layout
at `0x4a5ce0` on a private font object. It uses the current tooltip string and
the original layout rectangle and flags. The original glyph call site supplies
the encoded frame, position and coverage to a bounded glyph list. The host
paints that list after the backdrop and border in the same request.

The successful path restores the font cursor, contour and line records, then
continues at the original Unlock sequence at `0x4dc087`. An unsupported layout
can keep the host panel and original text. A refused or late worker reply
uses the whole compatibility redraw. `MNM_HUD_TOOLTIP_TEXT_HOST=0` keeps the
host panel with compatibility text. In the diagnostic `compare` mode, the
host reply is compared with the untouched compatibility pixels before Unlock.
The comparison also verifies the font-layout state.

The immediate tooltip copy at `0x4db970` already uses the native drawing
facade through `0x58c4a0`. The game selects the source and destination
rectangles. It also owns the deferred branch at `0x4db95d` and its queue
lifetime.
[Live glyph comparison and fallback](hud-tooltip-glyphs-live-20261129.json)

## Gameplay portrait selection markers

The portrait path at `0x4d3c90` locks and immediately unlocks the surface
before it draws. The handoff at `0x4d3d0f` keeps those original calls and
passes the clip and four encoded RGB565 frames from `Sprites/markers.spr` to
the native worker. The worker applies the sprite origins, clip and draw order.
Its reply contains only the final opaque RGB565 words and their canvas
coordinates. Transparent runs leave the portrait beneath them intact.

The drawing facade checks the original alias, pointer, pitch, format and lock
generation. It takes a fresh lock, applies the sparse reply and releases the
lock before the caller resumes. Successful publication bypasses the four
PE32 raster calls at `0x4d3d35`, `0x4d3d9b`, `0x4d3e01` and `0x4d3e64`.
The adapter preserves the original raster workspace and rejoins the original
epilogue. Refused or late requests proceed through the original four calls.
The game owns portrait selection, health updates and the surrounding artwork
and copy. The guard admits the pinned resident RGB565 direct-colour path.
[Live marker comparison, default and timeout](hud-portrait-decorations-live-20261129.json)

## Combat HUD spell slots, portrait health and mana

The spell panel at `0x4d69e0` updates its timers before calling the spell slot
renderer at `0x4d4310`. The slot binds its original Lock and clip before the
handoff at `0x4d4388`. For a direct RGB565 slot, the adapter supplies the
selected base frame, the animation frame when present, and the overlay in
paint order. Disabled slots use the recovered direct-word grayscale rule.
Vertically clipped draws still convert to grayscale. Horizontally clipped
draws copy the original colour words. The host worker clips and composes
these layers, and the drawing facade applies the covered words during the
original Lock. For an enabled slot with a count greater than one, the V8
batch adds the decimal `markers.spr` digits after the artwork at the
original five-pixel advance. An admitted batch skips the original artwork
and badge raster calls and rejoins the slot at Unlock. A disabled slot
follows the original grayscale sequence and omits the badge.

The portrait's immediate keyed copies at `0x4d3a56` and `0x4d3b7d` split
the face artwork at the game's computed health threshold. The face bitmap
loaded by `0x4d30e0` holds side-by-side full and drained artwork. The worker
composes both strips for a complete refresh or applies the affected strip
for a health update. The facade verifies the offscreen destination and
acquires a fresh write lease for the covered words. The original health
update, selection markers, mana artwork and final copy follow in order.
Deferred copies use the compatibility queue.

The portrait mana pass at `0x4d2e50` uses the lower and upper bounds
computed by the game. Under its own original Lock, the host composes the
yellow, dull-yellow and black runs in order using the selected sprite
frames and the live RGB565 palettes. The drawing facade checks the same
lease before applying the sparse patch. The original Unlock, cached mana
update and final surface copy follow. A refused or late reply returns to the
original paint path.

`MNM_HUD_SPELL_HOST`, `MNM_HUD_HEALTH_HOST` and `MNM_HUD_MANA_HOST` each
accept `0` for compatibility drawing or `compare` to compare the covered
host words with the live compatibility result.
[Spell count badge and portrait mana validation](combat-hud-tail-live-20261129.json)
[Earlier spell artwork and portrait health validation](combat-hud-live-20261129.json)

## Chat Console

The original constructor at `0x4dc8b0` selects the dimensions. The redraw
uses the 436×108 PCX call at `0x4dcacd` or the 400×100 RGB565 fill at
`0x4dcaf2`. The adapter checks the chosen allocation and runs the original
layout on private copies of the recipient and draft fonts. The portable C++
worker paints the selected background, each direct-word icon and its label,
then the draft glyphs. It places the cursor wash at x = 21 + the original
layout's horizontal advance.

The game still binds and clips the surface and Unlocks at `0x4dcc9d`.
The adapter restores the font and raster workspace that the original draw
would leave. The original game still owns typing, message state and redraw
scheduling. Unavailable worker replies, unsupported artwork or glyphs, and
unavailable leases use the compatibility sequence before any native paint
is committed. Set `MNM_UI_CHAT_CONSOLE_HOST=0` for compatibility or
`compare` to check the whole tile, cursor geometry and original font state.

## HUD display copies

The game still selects direct keyed, direct opaque or queued copies and their
order. These return addresses identify the selected routes on the pinned
No-CD executable.

| Surface | Enqueue | Direct keyed | Direct opaque |
| --- | --- | --- | --- |
| Portrait | `0x4d6b96` | `0x4d6ba4` | `0x4d6bc4` |
| Spell panel | `0x4d6c0c` | `0x4d6c1c` | `0x4d6c3e` |
| Chat Console | `0x4dca79` | `0x4dca86` | `0x4dcaa5` |
| Gameplay tooltip | `0x4db962` | | `0x4db975` |
| Control Limit | `0x4de897` | `0x4de8a4` | `0x4de8ba` |
| Auxiliary HUD canvases | `0x463dcd`, `0x4d97b3`, `0x4de1f7` | `0x463ddb`, `0x4d97c0`, `0x4de204` | `0x463dec`, `0x4d97df`, `0x4de21a` |

The original queue at `0x58d5b0` stores wrapper identities. The resident
cursor adapter already owns that queue and retains separate surface
generation pins before publishing a slot. The HUD copy worker takes the
admitted job's source bytes at drain time. The facade uses that same job's
pinned destination before either pin is released. Priority, busy retry,
cancellation and retirement stay with the queue owner. Control Limit also
keeps its earlier combined redraw and immediate keyed-copy handoff when
eligible.

A keyed request sends a bounded RGB565 source rectangle and its current key
interval. An opaque request needs only its dimensions. Portable C++ returns
ordered spans. The facade validates the whole reply before writing any
span. Keyed holes preserve the current destination. Compare mode starts
from the footprint's pre-copy bytes and checks the result of the existing
copy. Other formats, stretched or clipped copies, and unavailable replies
retain their existing routes. Set `MNM_HUD_COPY_HOST=0` for compatibility
copying or `compare` to run the pixel oracle.

## Full-screen display transition fade

The pinned display-loop caller at `0x5597af` fades the pixels present when
the game locks its display surface. The scene recorder's active fade
frame identifies the caller when it owns the return address. On the resident
800×600 RGB565 path,
the drawing facade snapshots that exact Lock into the V9 shared staging
plane after the earlier menu paint and UI copies. The portable C++ worker
applies one original packed-word fade step. The facade checks the same
surface, storage and Lock before publishing the completed plane. The game
then Unlocks, advances the transition and publishes the display in order.

The worker only writes to staging, so a late or refused reply leaves the
display available to the existing PE32 fade. The host route requires an
owned, tightly packed RGB565 display. Set `MNM_DISPLAY_FADE_HOST=0` for
compatibility or `compare` to compare the host words with the intact
original PE32 loop before Unlock.
[Live comparison and cutover](host-display-fade-live-20261129.json)

## Off-World destination groups

These logical surface IDs come from the retained original-active Quick Battle
capture. The fade record at `0x5597af` targets the same display canvas as HUD
copies and menu raster and text draws. Its paint history includes the pixels
present when the transition starts. [Retained producer stream](native-ui-surface-live-quick-battle-inputs-20261129.bin).

| Surface in the capture | Ordered work on that surface |
|---|---|
| 16, 436×108 | Chat Console background, interleaved icons and labels, then cursor wash. The resident worker owns the admitted repaint. |
| 52, 48×22 | Control Limit fill, bitmap, and text. The resident path also has a checked immediate keyed copy. |
| 20, 204×140, and 21, 596×140 | Combat HUD canvas copies from portrait and spell-slot sources. Canvas 20 also receives raster overlays. The spell-slot and portrait handoffs cover their separately validated portions of this paint sequence. |
| 12, 598×36 | Image initialization, followed by repeated copies from the other 598×36 canvas at `0x4dc662`. |
| 2, 800×600 | Display composition with incoming UI surface copies, panel effects, text and 25 transition fades. The resident worker paints the admitted display fade steps. |

## Minimap

The minimap has its own host compositor, with compatibility on refused updates.
[Minimap composition](native-minimap-composition.md)

## Loading strip and alternate UI layouts

The pinned No-CD loader constructs two 598×36 canvases. Its JPEG sources use
the existing native source decoder. At 0x4dc65d the advancing rectangle copies
from the second canvas into the first. The queued form is submitted at
0x4dc652 and preserves its original queue position. At 0x4dc671 the completed
strip copies to the current display before the original publication step.
The host now services the opaque copies in that order. The scene adapter
checks the source and destination wrapper identities, the rectangle and the
loading call sites. The native Draw facade checks and holds both surface leases
through the copy. V11 appends a counter for each of the three routes.

Control Limit uses the same native tile paint before its immediate keyed,
immediate opaque or queued final copy. The draw mode stays with the original
copy and queue. The lease checks an exact blue key for the keyed surface and
an unkeyed surface for the opaque route. HUD final-copy leases admit 640×480
and 800×600 display
destinations and matching RGB555 or RGB565 storage. They still check pitch,
clipping and nonoverlap. Unsupported copies use the compatibility path.

V11 also supplies the physical word count and mask to the display transition
worker. The original DWORD loop at 0x58edb0 processes
`(width & ~1) * height` consecutive words. A padded surface uses that physical
prefix, including any padding in the prefix. The worker leaves the remaining
storage untouched. The original Lock, Unlock and display publication retain
their order. The V1 facade export keeps its original tight RGB565 contract.

In the stock Map 2 comparison, 48 loading merges and 48 display copies matched
1,542,168 words with zero differences. In the default run, the host committed
48 merges and 48 display copies without a copy fallback. Both runs completed
the original battle and Quit. The isolated fade worker matched the original
DWORD rule for tight RGB565, padded RGB555 and an odd-width RGB565 surface.
The 800×600 opaque run committed its Control Limit tile and compared 185
copies and 35 fades with zero differences. The 640×480 run committed the
Control Limit tile and compared 1,066 HUD copies. All 22,412,608 compared
words matched. The latter run did not take the display fade path. Neither
setting took the two deferred copy paths. See
[the execution record](off-world-loading-layouts-20261130.json).

After the lighting launcher update, fresh stock runs repeated 96 matching
loading-strip copies and 35 matching display fades. The default run committed
96 strip copies and 35 fades without fallback, and both runs reached normal
Quit. [Combined execution record](off-world-loading-combined-20261130.json).

The stock comparison and default runs also passed with the new native
creature sprite references. [Current execution record](off-world-loading-roster-20261130.json).
