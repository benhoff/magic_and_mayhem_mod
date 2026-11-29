# Minimap composition channel V3

The fixed-width little-endian [V3 layout](../../protocols/include/mnm/minimap_composition_v3.h)
uses magic `MNMMAP03` and retains the V1 terrain, background and reply
ranges. It retains the [V2](minimap-composition-v2.md) outline fields and
per-marker encoding. V3 reserves 255 cell-marker records, whose fields consumed by the overlay pass fit
in the original inline marker table, followed by 1,024 creature records.

Four words after the creature range carry the outer-border flag, ping count,
animation phase and diamond clip half-height. Up to 64 ordered ping records
carry signed projected column and row relative to the validated original row
origin. The PE32 adapter resolves wrapping and rotation from the original
camera. For an interior ring it validates the bounded range of backing rows
and the phase's exact write count. At the diamond edge it checks the rows
addressed by the clipped points. The worker draws the RGB565 or RGB555 ping
footprint and applies the original diamond clipping. With an empty ping list,
phase and half-height are zero.

One reply covers terrain, outer border, camera corners, cell markers,
creature markers and pings in that order. Repeated offsets carry the final
colour. The checked provider validates the count and complete footprint
before publishing any writes. The reply capacity is 65,536 pairs.

On the current fixed No-CD adapter, a checked commit skips the camera
tail's cell draw walk, the creature draw walk at `0x555c69`, and the full
ping draw walk from `0x555cb2` to the phase advance at `0x555cf6`. The
initial V3 adapter suppressed the ping pixel routine at
`0x555ce4`. PE32 owns the creature grid refresh, the ping phase, cell-list
clearing, visibility inputs, click-to-world, and Unlock. Invalid input or a
refused or missing reply uses the original draw walks. The comparison at `0x555d14` samples the
locked destination and ordered footprint after the ping calls and before
later UI draws. The previous compare boundary at `0x555c6e` remains the
identity of the historical V2 evidence.
