# Greenhenge viewer startup from installed sections

[Installed terrain startup](campaign-kind5-greenhenge-installed-startup-terrain.md)
now supplies the startup grid from assets in version-five preparations.
This page records the earlier version-four viewer replay.

The native Greenhenge viewer can build the active regional graph when the
window opens. Preparation in native startup mode writes a version-four
`.planner` sidecar with the installed event binding, graph capacity and
seven recorded section placements. The sidecar contains no node or
connection records. The adjacent `.startup` file projects the retained
tick-zero terrain. The `.regional` file supplies full-map terrain for
endpoint lookup, and the original frozen movement crop supplies the
bounded actor movement and display inputs.

At startup the session loads the installed NOD, MAP and MPS assets and
the creature profiles. It assembles the NOD seed, selects the two
authored MPS power points, and runs the portable finalizer against the
startup terrain. The kind 5 selection path takes the resulting graph
from the session and uses the existing native endpoint and regional
search code. Old version-three sidecars still load their captured graph.
Existing campaign checkpoints restore through the same session path.

## Recorded viewer replay

The native app opened a window on a private KWin/Xwayland display with
direct Apple M1 OpenGL. The replay checked the graph in all six
native-startup processes. Every process used 342 regions and 3,542
directed connections, with all 177,840 projected bytes matching the
retained original final graph.

The event triggered at tick 2 and selected **62 → 89 → 115**, cost
**172**. Regus received one Move and arrived once at **tick 74**. Save at
tick 33 and fresh Load produced 42 matching frames through arrival,
with no reissued Move. The delayed-entry and legacy-checkpoint controls
passed their expected continuation checks. An uninterrupted viewer run
using the captured graph matched the native-startup run’s route, poses,
status and pixels. The private server reported the requested XTest
pointer coordinates before QtTest sent input to the visible controls.

The proof uses the retained Greenhenge terrain and section layout.
The original per-point lookup cache and general terrain reconstruction
remain separate.

## Reproduce

Use the preparation script at commit `a0f493b58` for a version-four
comparison. The current `--native-startup` preparation writes a
version-five package. Supply the stock No-CD installation and retained
evidence in either case.

```sh
python3 -B tools/prepare-greenhenge-viewer.py --native-startup working/greenhenge/native.frozen
python3 -B tools/prepare-greenhenge-viewer.py working/greenhenge/captured.frozen
cmake -S apps/scene-session -B working/greenhenge/build \
  -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=OFF -DMNM_GREENHENGE_VIEWER_CHECKS=ON
cmake --build working/greenhenge/build --target native-encounter-viewer greenhenge-viewer-test
working/greenhenge/build/native-encounter-viewer --greenhenge working/game-nocd working/greenhenge/native.frozen
```

Run the following on the private accelerated display described in the
machine supplement. Pass that display's `glxinfo -B` output and the
checked XTest pointer witness. The witness contains `requested` and
`observed` root-window coordinate arrays, each `[137, 181]` for this run.

```sh
python3 -B tools/test-greenhenge-viewer.py working/greenhenge/build \
  --terrain working/greenhenge/native.frozen \
  --captured-terrain working/greenhenge/captured.frozen \
  --output working/greenhenge/replay \
  --glxinfo working/greenhenge/glxinfo.log --xtest-check working/greenhenge/pointer.json \
  --report research/runtime/greenhenge-viewer-startup-local-comparison.json
```

[Recorded viewer replay](greenhenge-viewer-native-startup-comparison-20261212.json) · [Headless finalizer comparison](campaign-kind5-greenhenge-regional-startup.md)
