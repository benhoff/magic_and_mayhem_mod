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
camera and validates the backing row for each addressed point. The worker
draws the RGB565 or RGB555 ping footprint and applies the original diamond
clipping. With an empty ping list, phase and half-height are zero.

One reply covers terrain, outer border, camera corners, cell markers,
creature markers and pings in that order. Repeated offsets carry the final
colour. The checked provider validates the count and complete footprint
before publishing any writes. The reply capacity is 65,536 pairs.

The fixed No-CD caller at `0x555ce4` suppresses its original ping pixel
routine after the composed reply commits. PE32 still advances the ping
phase, clears the cell list, supplies visibility, handles click-to-world,
and unlocks the UI surface. Invalid input or a refused or missing reply
uses the existing local path. The comparison at `0x555d14` samples the
locked destination and ordered footprint after the ping calls and before
later UI draws. The previous compare boundary at `0x555c6e` remains the
identity of the historical V2 evidence.
