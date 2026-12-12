# Greenhenge startup regional graph observation

The original reaches its startup navigation branch at World tick 0
with **340 active regions and 2,892 directed connections already
present**. The first node is active and regional navigation is enabled.
That selects the existing-graph finalizer at `0x53f710` from
`0x470be3`. The static construction call at `0x470c08` belongs to the
empty-graph branch.

Finalization completes at tick 0 with **342 regions and 3,542 directed
connections**. It leaves the captured terrain cells, validity catalog
and creature shape table unchanged across the branch. All emitted active
node records, including the ordered connection slots, costs, clearance
bytes and node parameters, are byte-identical between the post-branch
capture and the first Regus planning visit at tick 2. Between those
observations the cell kinds and validity catalog stay the same, and
8,602 raw cells change one or more other fields, mainly link words.

Regus still selects 62 → 89 → 115 at cost **172**, with edge costs
**84** and **88**. The first edge is already 84 immediately after
finalization. The command installs at tick 2 and completes once at
tick 74. The command trace matches the earlier trace byte for byte.
The new tick-2 graph has 282 centers and 2,780 directed center-pairs in
common with the previous capture, so the exact graph result is scoped
to this launch. Both captures have 342 active nodes and the same
Regus route and cost.

Running the native static builder against the captured startup grid and
validity records, with the verified 28 installed creature profiles,
produces **306 regions and 2,828 connections**. The result is the same
before and after the original finalizer. The rebuilt route costs **180**.
The original startup path starts from a populated graph and finalizes it.
The portable static builder starts from terrain. This comparison identifies
the missing startup input and operation without attributing the graph
difference to a terrain change or to the first two gameplay ticks.

The [portable NOD importer](campaign-kind5-greenhenge-nod-seed.md)
reproduces the populated input graph for this launch. The individual
effects of the finalizer's authored-boundary and reconnection passes
remain open. The viewer continues to use the captured planning graph.

## Capture and comparison

The pinned No-CD observer checks the bytes at `0x470bbc` and
`0x470c0d`. It observes the graph before the branch, immediately after
it, and again at the guarded first-planning site `0x440f7f`. The snapshot
records the graph enable condition, first-node activation, allocation and
active counts, the 80 × 80 × 23 grid, indexed validity fields, 28 creature
shapes, and the active node values. Runtime addresses stay inside
the observer.

Stage a fresh observer and the documented near-trigger Greenhenge
fixture. Use the normal launcher with a disposable Wine prefix and private
display. The launcher verifies the prepared stock game. Its
`--runner` wrapper then verifies the staged executable and observer DLL,
changes to the staged game's directory and runs
`wine explorer /desktop=MagicMayhem,800x600 "$PWD/Chaos.exe"`. Set `MNM_KIND5_WATCH=Regus`
and assign fresh Wine-visible paths to `MNM_KIND5_STARTUP`,
`MNM_KIND5_TRACE`, `MNM_KIND5_GRAPH` and `MNM_KIND5_TERRAIN`.
At 800 × 600, the observed menu input selected New Game at (400, 330),
Apprentice at (234, 102), Enter Region at (187, 535), and dismissed
Hermes's mana card at (400, 170). Allow the command to complete.

The comparison accepts the original streams or their SQLite references.
For the recorded inputs, run the following from the main checkout after
building `greenhenge-regional-graph` as in the
[offline comparator instructions](campaign-kind5-greenhenge-native-graph.md).

```sh
root=research/runtime/greenhenge-startup-observation-20261212
python3 -B tools/compare-greenhenge-startup.py \
  --binary working/greenhenge-graph/build/greenhenge-regional-graph \
  --original-root . \
  --startup "$root-startup.bin" --planning "$root-planning.bin" \
  --terrain "$root-terrain.bin" --trace research/runtime/native-campaign-regus-20261211-trace.bin \
  --output working/greenhenge-startup \
  --report research/runtime/greenhenge-startup-local-comparison.json
```

[Recorded startup and native comparison](greenhenge-startup-observation-20261212.json)

[Existing startup finalizer boundary](regional-graph-maintenance.md#runtime-boundary)
