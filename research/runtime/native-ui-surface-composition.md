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
order. Each of those operations names the UI canvas. Fills may also initialize
the copy destination. The only COPY is last, from the UI canvas to the output
canvas. It uses the existing opaque or single-key copy geometry. Every record
agrees with the canvas dimensions supplied by its CREATE.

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
Control Limit slot. The public game continues to use the PE32 writers while
the deferred consumer, alias lifetime and refusal behavior remain open.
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

The player still uses the PE32 Control Limit redraw and copy. Native
publication in the player needs an authoritative destination generation at
the actual consumer, with source Unlock, copy observation and refused
handoff accounted for in the same live execution. The host API consumes a
current owned CPU image. The resident GPU command path has its own
publication and history authority.
