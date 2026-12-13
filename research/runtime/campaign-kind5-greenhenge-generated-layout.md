# Generated Greenhenge startup layout

The assets-only Greenhenge launch loads Celtic `REGION2` from the
installed `Celtic.cfg` and runs the existing native region generator
over its Specific and Random MAP candidates. The selected default seed
is **100**. It reproduces the captured layout on the first attempt.
The retained launch records the selected terrain and regional graph.
Its original campaign generation seed is unknown. Seed 173 produces
the same layout, and seed 0 produces a different one.

The generator works in 20 × 20 blocks. The Greenhenge adapter
groups the blocks into whole MAP sections, resolves the lower
corner after rotation, and walks the grid column-first. The original
map loader at `0x4eda90` appends section data at source block `(0,0)`.
The same rule determines the order of the native NOD append. A rotated
anchor may sit away from the section's lower corner.

The ordered result matches the [retained layout and NOD comparison](campaign-kind5-greenhenge-nod-seed.md).

| Section | Origin (x, y) | Rotation |
| --- | --- | --- |
| CPsec01 | (0, 0) | 3 |
| CPsec00 | (0, 40) | 3 |
| CPsec03 | (40, 0) | 0 |
| CPsec14 | (40, 40) | 0 |
| CPsec21 | (40, 60) | 1 |
| CPsec11 | (60, 40) | 0 |
| CPsec22 | (60, 60) | 1 |

## Validation

The headless check compares section IDs, origins, rotations and NOD load
order against the version-seven fixture. The default and alternate
seed controls agree with that fixture, and the seed-zero control
changes the layout. The accelerated assets-only viewer uses the
generated layout and matches the retained crop, startup graph, endpoint
probes and checkpoint bytes. Regus takes 62 → 89 → 115 at cost 172,
receives one Move at tick 2 and arrives once at tick 74. Existing
checkpoints open and fresh Load reproduces the same 42 frames.

The preview still covers Greenhenge event 8 at this reproduced layout.
Campaign seed selection and other generated layouts in gameplay have
separate validation boundaries.

[Recorded comparison](greenhenge-generated-layout-accepted-20261212.json) · [Assets-only launch and reproduction](campaign-kind5-greenhenge-installed-launch.md#reproduce)
