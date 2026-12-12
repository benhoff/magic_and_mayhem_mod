# Greenhenge startup navigation terrain from installed sections

A version-five Greenhenge preparation records the event and the seven
section placements. The viewer reads the installed assets and assembles
the navigation terrain for graph startup when it opens. This mode takes
no `.startup` sidecar. Version-three captured-graph and version-four
retained-terrain preparations are still readable. The movement crop and
the full-map endpoint lookup input `.regional` still come from the
retained replay terrain. The [version-six viewer](campaign-kind5-greenhenge-installed-endpoint-lookup.md)
also uses installed startup terrain for endpoint lookup.

## Base terrain and authored power points

The startup adapter uses the existing rotated section copy and ordinary
terrain initialization for the 80 × 80 × 23 grid. The MAP tiles provide
the cell definitions and initial flag words. The TTD supplies the
rotated definitions, surface predicates and navigation validity fields.
A layer above a shorter section starts with the allocation defaults.
The whole-grid surface pass runs before the authored terrain writes.

The 18 terrain-kind differences from the original startup capture are
the two 3 × 3 power-point stamps. The already selected campaign artifact
placements in CPsec01 and CPsec00 supply centers `(18,16,9)` and
`(20,59,2)` and variants 1 and 0. At `0x4ecc80`, the original uses
terrain ANI sequence 16 for the center. The installed first display
record selects definition 285. The eight surrounding definitions come
from the offset and variant tables at `0x5e41d8` and `0x5e4218`.
The reconstruction uses the existing linked-frame write and local
surface refresh at each position.

The class-16 center causes the artifact to be placed one layer above
the stamped terrain. The original registration at `0x543a7a` clears
the empty bit in the upper cell’s link word. The startup adapter
reproduces that link change for both points. The original grid also
contains seven auxiliary artifact-list indices at byte offset +6.
The native navigation input uses the kind, occupant, links and flags;
artifact-list slots belong to the original placement runtime.

## Viewer comparison

The accelerated viewer test compares an explicit little-endian
projection of all 147,200 navigation cells and 1,680 used TTD validity
records. All 1,191,040 bytes match the equivalent projection of the
retained tick-zero capture. The native loader emits the projection before it finalizes the
graph. The test checks it and all 177,840 graph bytes in every native
startup process.

Regus selects 62 → 89 → 115 at cost 172 and arrives once at tick 74.
The tick-33 Save and fresh Load match 42 displayed frames and issue no
additional Move. The uninterrupted replay also matches the captured-graph
and retained-startup-terrain control arms on the same accelerated
display.

## Reproduce

From the main checkout with the stock No-CD assets and retained movement
and lookup inputs available, run the following commands at commit
`ee687c28f` to reproduce the version-five path.

```sh
python3 -B tools/prepare-greenhenge-viewer.py --native-startup working/greenhenge/installed.frozen
python3 -B tools/prepare-greenhenge-viewer.py working/greenhenge/captured.frozen
cmake -S apps/scene-session -B working/greenhenge/build \
  -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=OFF -DMNM_GREENHENGE_VIEWER_CHECKS=ON
cmake --build working/greenhenge/build --target native-encounter-viewer greenhenge-viewer-test
working/greenhenge/build/native-encounter-viewer --greenhenge working/game-nocd working/greenhenge/installed.frozen
```

Run the [private viewer replay](campaign-kind5-greenhenge-viewer-native-startup.md#reproduce)
with `--terrain working/greenhenge/installed.frozen` and
`--captured-terrain working/greenhenge/captured.frozen`. Add
`--retained-startup-terrain` with an existing version-four input to
exercise the intermediate viewer path. The retained startup capture is
the test oracle for the assembled terrain.

[Recorded accelerated comparison](greenhenge-installed-startup-terrain-comparison-20261212.json) · [Terrain geometry initialization](terrain-map-initialization.md) · [Original graph startup observation](campaign-kind5-greenhenge-startup-graph.md)
