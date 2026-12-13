# Greenhenge movement crop from installed terrain

The Greenhenge viewer's version-seven preparation writes only a
`.planner` file. The event and marker bindings come from the installed
CelticScript2 CFG and section EVT. The recorded seven section placements
still identify the admitted 80 × 80 × 23 world. Startup uses the installed
MAP, TTD, MPS and ANI data to supply the regional graph and endpoint
lookup. The same assembled terrain now supplies the 20 × 12 × 16 movement
and rendering crop at `(8,23,0)`.

The portable crop builder seals the XY edges and reserves the four-cell
column at Cornelius's original `CP1 Mana Sprite` position. This is the
existing fixed blocker in the Regus replay. Regus owns his starting
footprint in the native World. The installed creature CFG and Unicorn
ANI supply his movement dimensions, acceleration, samples and maximum.
The crop still uses the bounded movement adapter and fixed scenario
constants, including its original boundary and scalar settings.

## Compatibility comparison

The headless comparison checks all 3,840 cells. Terrain definitions,
occupancy, movement flags, and links apart from the rendering cache bits
match the retained tick-2 crop. All 1,675 TTD records, cell offsets,
Unicorn profile and adapter fields match byte for byte. The original
rendering pass set the missing-child cache bits `0x8004` in 231 cells.
The retained crop also contains reference 125 at Regus's start and
reference 5 at Cornelius's original cell. The installed crop starts
without the producer's cached bits and uses the viewer's owned actors.
The movement contract admits the generated crop by its own fingerprint
and uses the established checkpoint identity for that verified input.

The accelerated replay compares against the retained version-six crop
and captured-graph preparations. Regus takes 62 → 89 → 115 at cost 172,
starts at tick 2, and arrives once at tick 74. Tick-33 Save and
fresh-window Load reproduce 42 frames and issue zero additional Moves.
The version-six and version-seven viewers produce byte-identical
checkpoints. The retained headless checkpoint also loads.

This remains the bounded event-8 Greenhenge viewer. The four-cell player
lane and fixed obstacle are the admitted gameplay scope. The
[assets-only launch](campaign-kind5-greenhenge-installed-launch.md) also
loads the event and markers directly when the viewer opens.

## Reproduce

Prepare the version-seven viewer control with the stock No-CD installation available
under `working/game-nocd`.

```sh
python3 -B tools/prepare-greenhenge-viewer.py --native-startup working/greenhenge/installed.frozen
cmake -S apps/scene-session -B working/greenhenge/build \
  -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=OFF -DMNM_GREENHENGE_VIEWER_CHECKS=ON
cmake --build working/greenhenge/build --target native-encounter-viewer greenhenge-viewer-test
working/greenhenge/build/native-encounter-viewer --greenhenge working/game-nocd working/greenhenge/installed.frozen
```

The `.frozen` argument is the input stem in this mode. Only the adjacent
`.planner` file exists. For the comparison, prepare the retained crop
with the script at commit `9a27b7b81` and pass its stem via
`--retained-crop-terrain` to the
[private viewer replay](campaign-kind5-greenhenge-viewer-native-startup.md#reproduce).
The script runs the headless crop comparison before opening test windows.

[Recorded comparison](greenhenge-installed-movement-crop-accepted-20261212.json) · [Installed endpoint lookup](campaign-kind5-greenhenge-installed-endpoint-lookup.md)
