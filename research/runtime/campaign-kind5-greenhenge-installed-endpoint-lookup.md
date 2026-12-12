# Greenhenge endpoint lookup from installed terrain

The version-six Greenhenge preview uses the terrain assembled from the
installed MAP, TTD, MPS and ANI data for both graph startup and endpoint
lookup. Preparation with `--native-startup` produces the frozen movement
crop and its `.planner` file. The viewer consumes the recorded section
placements, event binding and installed assets when it opens. Versions
three through five still read the endpoint lookup terrain from their
`.regional` sidecar.

The startup adapter projects its cell kinds, occupants, links, flags and
TTD validity into the immutable input used by the existing regional
lookup services. The services keep their terrain legality, line traversal
and 12-expansion bounded-route behavior. Endpoint selection still runs
through the [regional lookup contract](campaign-kind5-greenhenge-startup-graph.md)
before the native kind 5 candidate search. The graph and lookup share the
assembled terrain fields. This preview uses the scene's startup terrain
through the one event. Its tile movement and rendering still use the
frozen crop, and the original regional lookup cache remains outside the
preview. The [version-seven viewer](campaign-kind5-greenhenge-installed-movement-crop.md)
also generates the crop from installed assets.

## Viewer replay

The comparison uses the version-five tick-2 lookup as its control, with
the same native startup graph and identical crop bytes. It checks the
order, coordinates and results of all ten legality and three line probes.
The event reached both endpoints using lines. Four direct bounded-route
controls agreed on two nearby routes, one unreachable in-bounds candidate
and one out-of-bounds rejection. The original
tick-zero capture supplies the startup terrain projection, and the
retained original trace supplies the movement and arrival oracle.

Regus resolves `(13,29,7)` to region 62 and `(23,29,6)` to region 115.
The route is 62 → 89 → 115 at cost 172. Cornelius's entry activates it at
tick 2, and Regus arrives once at tick 74. The tick-33 Save and fresh-window
Load match 42 displayed frames and issue zero additional Moves.

## Reproduce

At commit `9a27b7b81`, use the preparation for the version-six and captured-graph
fixtures. Generate the version-five lookup control with the preparation
script pinned to the prior installed-terrain commit.

```sh
python3 -B tools/prepare-greenhenge-viewer.py --native-startup working/greenhenge/installed.frozen
python3 -B tools/prepare-greenhenge-viewer.py working/greenhenge/captured.frozen
PYTHONPATH=tools python3 -B -c '
from pathlib import Path
from subprocess import check_output
script = Path("tools/prepare-greenhenge-viewer.py").resolve()
source = check_output(["git", "show", "ee687c28f:tools/prepare-greenhenge-viewer.py"])
exec(compile(source, str(script), "exec"), {"__file__": str(script), "__name__": "__main__"})
' --native-startup working/greenhenge/retained-lookup.frozen
```

Run the [private viewer replay](campaign-kind5-greenhenge-viewer-native-startup.md#reproduce)
with `--terrain working/greenhenge/installed.frozen`,
`--captured-terrain working/greenhenge/captured.frozen`, and
`--retained-lookup-terrain working/greenhenge/retained-lookup.frozen`.

[Recorded accelerated comparison](greenhenge-installed-endpoint-lookup-accepted-20261212.json) · [Startup terrain assembly](campaign-kind5-greenhenge-installed-startup-terrain.md)
