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

This is a host composition entry and retained-input verification. The public
game still executes the PE32 writers. A live cutover needs a proven boundary
that closes all sources and destination ownership for the chosen surface and
preserves the PE32 caller and copy behavior through refusal and transitions.
RGB555 and surfaces that read game-owned history across transactions remain
outside this interface.
