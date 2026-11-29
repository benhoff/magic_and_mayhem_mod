# Minimap terrain channel V1

The little-endian fixed-width layout is defined in
[`minimap_terrain_v1.h`](../../protocols/include/mnm/minimap_terrain_v1.h).
The file consists of a 128-byte header, room for 65,536 three-byte cells,
room for 524,288 background WORDs, and room for 65,536 offset/value reply
pairs. Unused header fields start at zero.

The launcher initializes `MNMMAP01`, version and byte size. The ARM64 worker
publishes readiness. A single PE32 draw thread fills the request header and
copies cells in source order. Each cell is a little-endian packed 16-bit colour
and a hidden byte of zero or one. Grid dimensions, centre, destination root,
orientation, physical stride, row count and packed format accompany the cells.
An optional background upload contains the full physical WORD rows, including
padding. A nonzero session-local background ID identifies that source across
updates.

The producer release-stores the next nonzero request sequence. The consumer
acquire-loads it, validates the inputs, then release-stores the same response
sequence after writing the result, reply count and ARM64 raster duration.
The producer acquire-loads the response before reading the reply. A zero
background upload uses a retained copy of the same ID, where available.
Hidden requests with a missing background refuse. Success contains exactly
one ordered pair per cell. Each pair is two 32-bit values, a byte offset from
the checked destination base and a colour in the low 16 bits. Refusals carry
zero reply count and zero raster duration. After a timeout the producer leaves
the slot untouched for the remainder of the session.
