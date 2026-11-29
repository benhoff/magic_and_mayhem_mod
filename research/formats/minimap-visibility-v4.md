# Minimap visibility channel V4

The little-endian [V4 layout](../../protocols/include/mnm/minimap_visibility_v4.h)
uses magic `MNMMAP04`. It keeps the ranges and overlay ordering of
[V3](minimap-composition-v3.md). One trailing reserved word distinguishes the
mapped extent. The terrain-only V1 channel retains resolved visibility flags.

A V4 request carries the fog enable bit and the original signed 32-bit
concealment value. The third byte of each terrain cell is its raw published
light sample. The third word of each creature holds its raw sample in bits
0–7 and the adapter's checked destination-row binding in bit 8. The adapter
samples creature positions through the original paired-layer lookup. It
copies values while the original minimap update owns the surface. The
packet carries no game pointers.

The C++ worker interprets a sample as a signed byte. With fog enabled, an exact
match against the full concealment value hides the cell or creature. Hidden
terrain uses the auxiliary background. A full physical background is read
at the original linear word offset, with the offset checked against the
allocation. This preserves the original read when a rectangular map crosses
a background row boundary. Hidden creatures emit no writes and
may omit a valid destination row. A visible creature requires a checked row.
The terrain and marker raster APIs continue to receive resolved flags.

The worker reports the number of hidden terrain cells, the ordered terrain
mask hash and the number of visible creatures with its completed reply. The
producer checks the reported counts and exact expected reply size before
committing through the existing surface provider. Fog-enabled updates upload
the auxiliary background at most once per accepted background generation.
A timeout leaves the published slot intact while the local fallback resolves
its own copy. Map reloads advance the background identity even when the
dimensions stay the same.

The native World terrain planner reads the signed field through the same
portable published-field contract. World shading and minimap concealment
each use the original policy for that view. The legacy engine still publishes
the source light field and controls when it refreshes. Cached World planning and native composition can also use the
[shared publication](published-light-v1.md) through the V5 request.
