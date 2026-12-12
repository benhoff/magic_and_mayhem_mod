# Native Greenhenge graph comparison

The portable graph builder ran on the full captured Greenhenge terrain
(80 × 80 × 23) with wrapping map edges and the installed creature CFG.
It used the captured allocation capacity of 1,345. The original side is
the 342 populated graph records observed during Regus's first planning
visit. The capture records node centers and connections, including all
20 clearance bytes. The retained observation begins at the first planning visit.

A second run gave the same builder the captured node centers in their
original order. Both runs generated their own connections and resolved
region IDs from Regus’s position and the marker coordinates. The
comparison matches the center coordinates on both sides of every
directed connection so that different numbering cannot hide a mismatch.

| Graph or replay measure | Original capture | Native build | Native edges on captured centers |
| --- | ---: | ---: | ---: |
| Nodes | 342 | 308 | 342 |
| Matching node centers | 342 | 232 | 342 |
| Directed connections | 3,540 | 2,868 | 3,444 |
| Matching directed connections by center pair | 3,540 | 1,638 | 3,416 |
| Matching connections with cost and clearance | 3,540 | 1,048 | 1,840 |
| Regus regional cost | 172 | 180 | 188 |

The full native build selects (12, 27, 7) → (17, 27, 6) → (22, 27, 6).
Reusing the captured centers restores the exact 62 → 89 → 115 path.
Its first rebuilt edge costs 100 compared with 84 in the capture, with
identical clearance. The second edge still costs 88. Both placement
and connection generation need to be accounted for before substituting
a graph in the viewer.

The capture contains four decreases in X between successive populated
records. The portable static sort yields nondecreasing X on this map.
The cause and timing of the ordering difference are still open. A paired terrain and graph observation
at original startup, followed by the first-planning observation, could
distinguish differences already present during placement or connection
construction from changes made before planning.

## Reproduction

Use the prepared No-CD installation and the retained graph, terrain and
kind 5 trace. The command checks the original manifest before and after.
Run it twice with the same binary to verify identical comparison data.

```sh
cmake -S tools/greenhenge-regional-graph -B working/greenhenge-graph/build -DBUILD_TESTING=OFF
cmake --build working/greenhenge-graph/build --target greenhenge-regional-graph
python3 -B tools/compare-greenhenge-regional-graph.py \
  working/greenhenge-graph/build/greenhenge-regional-graph \
  --original-root . --output working/greenhenge-graph \
  --report research/runtime/greenhenge-native-graph-local-comparison.json
```

The report records execution success and graph parity separately. The
Greenhenge viewer uses the captured graph, and the existing Save/Load
comparison applies to that viewer route.

[Recorded comparison](greenhenge-native-graph-comparison-20261212.json)

[Existing C++ graph construction](regional-graph-construction.md)
