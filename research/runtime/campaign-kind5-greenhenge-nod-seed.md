# Greenhenge regional graph seed from installed NOD sections

Seven installed Plains NOD files reproduce the populated regional graph
at World tick 0, before the startup finalizer runs. The portable C++
importer reproduces all **340 regions**, **2,892 directed connections**
and **176,800 bytes** in the captured active records. The comparison
includes all 6,120 ordered connection slots, costs, rebased destinations,
clearance bytes and node parameters.

The section order and placement below are for the retained near-trigger
Greenhenge launch. Origins are the lower-coordinate corners of the
rotated section footprints in the 80 × 80 world. The paired MAP files
supply the section dimensions.

| Section | First region | Regions | Rotation | Origin (x, y) | MAP width × height |
| --- | ---: | ---: | ---: | --- | --- |
| CPsec01 | 0 | 95 | 3 | (0, 0) | 40 × 40 |
| CPsec00 | 95 | 92 | 3 | (0, 40) | 40 × 40 |
| CPsec03 | 187 | 74 | 0 | (40, 0) | 40 × 40 |
| CPsec14 | 261 | 22 | 0 | (40, 40) | 20 × 20 |
| CPsec21 | 283 | 17 | 1 | (40, 60) | 20 × 20 |
| CPsec11 | 300 | 21 | 0 | (60, 40) | 20 × 20 |
| CPsec22 | 321 | 19 | 1 | (60, 60) | 20 × 20 |

The section files were identified by matching contiguous blocks of
elevation, parameters and ordered connection data against 65 installed
NOD candidates. Coordinates resolved the rotation and origin for each
block. Independently, the same placements reproduce the top nonempty
terrain kind and height in **6,382 of 6,400** world columns after applying
the TTD rotation table. Nine columns differ in CPsec01 and nine in
CPsec00. The graph comparison uses the installed assets and placements
to assemble the seed before comparing it with the retained capture.

## Original loader and portable scope

The No-CD section loader calls the NOD reader `0x53eaa0` at
`0x4ee572` with graph manager `0x6eaf08`. At `0x53eb5e–0x53eb77`,
the reader gets the existing active count and requires at least one
unused slot after the append. It places each NOD record in a 660-byte
runtime slot. It copies each of 18 connections into the corresponding
28-byte slot, with 17 metadata bytes following the cost and destination.
The final three clearance bytes are zero in the observed fresh graph.
The file word at +478 becomes the node parameter at runtime +524.

At `0x53ece3`, rotations 0 through 3 map `(x,y)` to `(x,y)`,
`(height−1−y,x)`, `(width−1−x,height−1−y)`, and
`(y,width−1−x)`. The loader translates and wraps X and Y at
`0x53ed32–0x53ed87`. Elevation stays unchanged. The loop at
`0x53ed8f–0x53ed99` adds the existing active count to the targets
of connections with nonzero cost. The appended count is published at
`0x53edb4–0x53edbd`.

The importer takes decoded, active-only section records in caller order
and returns value-type regional navigation records. The command-line
tool uses the existing NOD and MAP loaders and emits the same
little-endian field projection as the observer. Separate controls cover
half-turn wrapping on both axes and rejection when an append would fill
the original capacity.

The [portable startup finalizer](campaign-kind5-greenhenge-regional-startup.md)
uses this seed and the recorded section bounds to reproduce the graph
at the end of `0x53f710`. Random section selection and general
boundary registration at `0x53faf0` remain open. The viewer continues
to use the verified captured planning graph.

## Reproduce

From the main checkout with the stock No-CD installation and retained
startup input available, build the importer and compare it with the
original observation. The comparison verifies the original manifest
before and after running.

```sh
cmake -S tools/greenhenge-nod-seed -B working/greenhenge-nod-seed \
  -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build working/greenhenge-nod-seed --target greenhenge-nod-seed
python3 -B tools/compare-greenhenge-nod-seed.py \
  working/greenhenge-nod-seed/greenhenge-nod-seed --original-root . \
  --report research/runtime/greenhenge-nod-seed-local-comparison.json
```

[Recorded comparison](greenhenge-nod-seed-comparison-20261212.json) · [Original startup observation](campaign-kind5-greenhenge-startup-graph.md) · [NOD format and read-only loader](../formats/nod-native-loading.md)
