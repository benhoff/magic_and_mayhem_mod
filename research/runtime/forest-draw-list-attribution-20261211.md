# Remaining Forest draw-list producers

The retained view-zero snapshots contain enough source data to associate 121 of
168 candidate creature body-and-shadow pairs with a single captured actor slot.
The same association and installed ANI attachment records identify 113
candidate owner icons by exact queue depth, X and Y. These results are geometric
attributions. The consumer witness has no source identity, and the original
producer's admission, selected frame and palette still need independent checks.

| Forest tick | Original rows | Body/shadow pairs | Pairs with one actor candidate | Known effects | Owner-icon candidates | Other kind 31 | Kind 8 | Kind 3 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 53 | 1,556 | 21 | 16 | 0 | 15 | 5 | 6 | 2 |
| 54 | 1,556 | 21 | 15 | 0 | 14 | 6 | 6 | 2 |
| 55 | 1,553 | 21 | 15 | 0 | 14 | 5 | 6 | 0 |
| 56 | 1,553 | 21 | 15 | 0 | 14 | 5 | 6 | 0 |
| 57 | 1,555 | 21 | 15 | 2 | 14 | 5 | 6 | 0 |
| 58 | 1,556 | 21 | 15 | 3 | 14 | 5 | 6 | 0 |
| 59 | 1,557 | 21 | 15 | 4 | 14 | 5 | 6 | 0 |
| 60 | 1,558 | 21 | 15 | 5 | 14 | 5 | 6 | 0 |

Each row count includes 1,486 ordinary terrain rows. Each pair accounts for two
draw rows. At tick 60 the partition adds up to 1,558 rows. Each unpaired
kind-31 row has a body partner five depth units below it after accounting for
the already validated type-5 effect. Depth ties give several possible partners
for many rows. Matching the actor's first ANI attachment point distinguishes
14 of the 19 auxiliary rows at this tick. The other five may include the same
owner-icon producer on unresolved bodies.

## Evidence and boundaries

The analyzer restores the saved 80 by 80 by 24 cell grid, applies each World’s
published cell edits, and traverses the result using the native terrain code.
It predicts body tuples from each captured actor's cell, fine position, width
and displayed frame offset, allowing for the visited cell's wrap priority.
The hypothesis uses zero additional drawing residual and omits route advance,
special facing corrections and per-cell admission. It groups observed kind-31
and kind-1 rows at the recovered ordinary body/shadow relation and consumes each
queue ordinal once. Actor- and icon-candidate lists retain ambiguous matches.
Owner-icon coordinates come from installed ANI records with the same frame
number and body offset as the snapshot. The source asset and owner-icon gate
remain unproven by the numeric witness.

The pinned No-CD body append at `0x4fa61d` uses cell priority plus six and the
shadow append at `0x4fa840` uses plus three. The owner-icon append at
`0x4fb345` uses cell priority plus eleven and the first attachment helper
`0x507250`. These are existing mappings within
[the reconstructed cell producer](native-world-cell-producer-20261020.md).
The stock Forest scene still uses the previously integrated effect path and
generic creature layers. Mixed ordering, art, shade, pixels and live cutover
remain open.

## Snapshot inputs needed to finish the draw list

| Producer | Source data to carry into the native planner | Original comparison to retain |
| --- | --- | --- |
| Creature body and shadow | Primary cell occupant and ordered secondary actor membership, visibility/admission facts, current drawing residual, active route cell, facing/animation view, raster selectors and shadow surface height | Same-World actor identity at both append sites and source sprite/palette identity. Include a secondary actor, a moving creature, a two-cell actor and a height change. |
| Owner icon and other overlays | Selection, hostility and visibility inputs to the owner-icon gate, current displayed ANI attachment points, owner badge identity, and the active overlay or child animation state | Actual append site and actor identity. Resolve the five tick-60 auxiliary rows whose source identity remains open. |
| Kind 8 | Virtual object's concrete class and per-instance state, with stable lifetime and ownership | Correlate the existing read-only [kind-8 receiver diagnostic](native-world-kind8.md) with the same World's six kind-8 ordinals. Distinguish whoever enqueues the object from its raster method. |
| Early kind 3 | Frame/channel identity, the producing actor or effect, and its displayed animation/visibility state | Retain the append site and identity on ticks 53–54, plus the first tick without the rows. |
| Full mixed order | Relative insertion sequence from the native cell visits and producers, followed by the recovered mixed sort and visibility handling | Compare original pre-sort insertion and consumer order for the same World, including equal-depth ties. |

Build with `cmake -S tools/forest-draw-list -B working/build/forest-draw-list -G Ninja`
and `cmake --build working/build/forest-draw-list --target analyze-forest-draw-list`.
Extract the save and eight World packets from
[the retained inputs](forest-cell-effect-draws-20261211-inputs.bin) through
`coverage_evidence.read_bytes`. Pass the installed game root, the Forest profile,
the save, and the eight packets in tick order to `analyze-forest-draw-list`.
The [SQLite-backed result](forest-draw-list-attribution-20261211.json) records
the exact inputs, native source fingerprints, and all per-row candidates.
