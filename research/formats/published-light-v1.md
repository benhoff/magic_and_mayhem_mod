# Shared published light

The pinned No-CD terrain adapter reads the original published light buffer at
`0x6c5c5c` on the game thread. The first eligible World terrain or fog-enabled
minimap request for a map generation and World tick publishes the complete
paired-layer field. A later consumer on the same tick checks the live bytes
against the publication before referencing it. Changed bytes, missing
publication or an unsupported layout use the existing request or original
rendering path. Gameplay light calculation and refresh still belong to the
game.

The session-local `MNMLIT01` mapping has a 64-byte little-endian header. It
carries the extent, serial, map generation, World tick, and dimensions. An odd
serial marks an in-progress write. Both native workers map it read-only, bind
the serial and dimensions to the request, and recheck the serial after use.
Samples are signed bytes in paired-plane, row, column order. Up to 128 by 128
cells with 32 map layers fit the mapping. The PE32-only adapter interface uses
the original address to check minimap selectors. The cross-process formats
carry integers and bytes.

- `MNMWTR02` replaces inline light in a committed-map World request with a
  four-byte serial. The World request supplies the map generation and its
  enclosing plan supplies the tick. The original inline reference and
  diagnostic journal formats remain valid.
- `MNMWTR03` carries sparse terrain flags. A zero light byte count selects
  the same four-byte serial, and a nonzero count selects the inline field.
- `MNMMAP05` carries the serial, generation, tick and map layer count.
  A shared terrain request packs RGB565 colours and a four-bit paired-plane
  selector per row-major cell. Creature records name the paired plane for their
  X and Y and retain their checked row flag. A zero serial selects the inline
  V4 layout. A refused shared reply leaves the original minimap writers in use
  for that update.

The shared mapping is enabled when the staged native launcher uses both the
cached World planner and native minimap composition. Each publication is a
full copy. Dirty regions require accounting for every original writer.

The optional V2 lighting shadow probe records both the World planner and minimap
acquisition points. The comparison journal lives in the lighting session's
diagnostic lane. [Published-field shadow comparison](../runtime/terrain-light-normal-session.md#published-field-shadow-comparison)
