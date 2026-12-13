# Greenhenge launch from installed assets

The command `native-encounter-viewer --greenhenge ASSET_ROOT` opens the
bounded Greenhenge event-8 preview directly. The viewer reads the installed
CelticScript2 CFG and CPsec01 EVT with the existing native asset decoders.
It selects the Regus LOCATION command, resolves Regus's spawn and target,
resolves Cornelius's original blocker position, and rotates the trigger
bounds into the assembled world.

The original assets-only launch milestone used the seven verified section
placements in their recorded order. The current viewer
[generates those placements](campaign-kind5-greenhenge-generated-layout.md)
from the installed region recipe. It shares the version-seven assembly for startup terrain, regional
graph, endpoint lookup, and the movement and rendering crop. Passing a
prepared input stem to the viewer still exercises the corresponding
version-three through version-seven loader. General campaign section
selection and dynamic occupancy remain outside this preview.

## Validation

The headless comparison checks the event fields, the Unicorn query and
the full movement crop against the version-seven planner package.
Modified local asset controls reject an unsupported event, a missing EVT
marker, and an ambiguous marker. The normal launcher opens from an
empty working directory using just the installed asset root.

The accelerated replay compares the startup terrain and graph, endpoint
probes, and Regus's path and rendered continuation with the version-seven
control. Both use 62 → 89 → 115 at cost 172. Cornelius triggers one Move at
tick 2 and Regus arrives once at tick 74. Fresh-window Load matches 42
frames without another Move, the retained headless checkpoint loads, and
both viewers produce the same tick-33 checkpoint bytes.

## Reproduce

```sh
cmake -S apps/scene-session -B working/greenhenge/build \
  -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=OFF -DMNM_GREENHENGE_VIEWER_CHECKS=ON
cmake --build working/greenhenge/build --target native-encounter-viewer greenhenge-viewer-test
working/greenhenge/build/native-encounter-viewer --greenhenge working/game-nocd
```

For the [private replay](campaign-kind5-greenhenge-viewer-native-startup.md#reproduce),
prepare a [version-seven control](campaign-kind5-greenhenge-installed-movement-crop.md#reproduce)
and use `--assets-only` and `--prepared-launch-terrain` with the prepared stem
in place of `--terrain`.

[Recorded comparison](greenhenge-installed-launch-accepted-20261212.json) · [Installed movement crop](campaign-kind5-greenhenge-installed-movement-crop.md)
