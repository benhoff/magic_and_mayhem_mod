# Greenhenge regional graph startup finalization

The portable startup finalizer reproduces the original post-branch graph
from the installed NOD, MAP and MPS sections, the recorded section
placements and the retained tick-zero terrain. It starts with the
340-region, 2,892-connection seed and emits **342 regions and 3,542
directed connections**. All **177,840 projected bytes** match the
original, including node order, all 18 connection slots per node, costs,
destinations, clearance bytes and parameters. The same bytes appear in
the retained first planning observation. Native endpoint lookup and
regional search select Regus’s route **62 → 89 → 115**, with edge costs
84 and 88 and total cost **172**.

## Inputs and stages

The comparison uses the seven captured section placements from the
[NOD seed import](campaign-kind5-greenhenge-nod-seed.md). The original
MPS placement path at `0x4f0758–0x4f0825` records kind-5, item-61
placements with weight 100 in this campaign mode. CPsec01 supplies
`(18,16,9)` and CPsec00 supplies `(20,59,2)` in world coordinates.
The startup branch’s terrain-classification check at `0x53f7ac`
adds one to each elevation for this fixture. The native adapter reads
the two placements from the installed MPS files.

- `0x53f7cc–0x53f85d` appends the two points in authored order and
  runs the existing local reconnection helper `0x53c070` after each
  append.
- `0x53ee10` resolves nonzero-cost destinations to their positions,
  sorts as in `0x53d710`, then resolves those positions back to node
  IDs. The portable finalizer preserves the inactive slots.
- `0x53fbc0` considers a node with a wide ground connection, or a
  wide free connection when there is no ground connection. If the
  current center is unsuitable, it checks the section’s rotation,
  scans a wrapped two-by-two XY footprint, and considers elevations
  from one below to one above. Candidate checks include footprint
  legality and the original bounded center scan. In this launch 33
  seed positions change, with their sorted IDs retained.
- `0x53bb40(1,1)` preserves the graph. It visits ordered pairs across
  sections, and visits selected existing links at the rotated inner
  boundaries inside a section. The portable path reuses the existing
  descriptor calculation and writes both endpoints only when both have
  an existing or vacant slot.
- The finalizer can drain caller-supplied maintenance state with the
  existing `0x5404a0` reconstruction. The retained startup witness
  covers the final graph projection. It contains no pre-drain queue
  or per-slice records. The headless comparison supplies an empty queue.

The scope is the active graph fields under the recorded Greenhenge
layout and retained terrain. The original’s per-power-point lookup
cache at the end of `0x53f710` and arbitrary placement selection remain
open. The independent Regus route comparison exercises the finalized
graph through the existing native lookup and search path. The
[Greenhenge viewer startup](campaign-kind5-greenhenge-viewer-native-startup.md)
also builds and uses this graph from the installed assets.

## Reproduce

From the main checkout with the stock No-CD installation and retained
startup, planning, terrain and command inputs available, build the two
headless targets and run the comparison.

```sh
cmake -S tools/greenhenge-nod-seed -B working/greenhenge-seed-build \
  -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build working/greenhenge-seed-build --target greenhenge-nod-seed
cmake -S tools/greenhenge-regional-startup -B working/greenhenge-startup-build \
  -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build working/greenhenge-startup-build --target greenhenge-regional-startup
python3 -B tools/compare-greenhenge-regional-startup.py \
  --seed working/greenhenge-seed-build/greenhenge-nod-seed \
  --binary working/greenhenge-startup-build/greenhenge-regional-startup \
  --original-root . --report research/runtime/greenhenge-regional-startup-local.json
```

[Recorded native comparison](greenhenge-regional-startup-comparison-20261212.json) · [Original startup capture](campaign-kind5-greenhenge-startup-graph.md) · [Runtime maintenance contract](regional-graph-maintenance.md)
