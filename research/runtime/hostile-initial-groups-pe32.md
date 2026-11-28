# PE32 initial hostile-memory groups

Set `MNM_HOSTILE_INITIAL_GROUPS=1` in a resident native-rendered No-CD
campaign with full RTS controls. Set `MNM_HOSTILE_INITIAL_GROUPS_OBSERVE=1`
to record builds, wrappers, filtered observations and forwarded misses at
shutdown in `hostile-initial-groups.bin`.

The PE32 stage begins at the verified cache-miss branch `0x41336d` inside
`0x413330`. It admits living hostile singleton kind 6 sources in count mode,
with at most 125 memory records and valid map extents. It keeps memory order,
skips zero-health snapshots and allied owners, and requires the current
observation marker in the current-only cache bank.

It creates a root, snapshot leaf and singleton wrapper through the engine
factories and uses the original vector insert when attaching each child.
Coordinates wrap on each horizontal axis. The unsigned age and copied field at `+0xb63`
produce the original squared uncertainty, and the region and movement fields
come from the snapshot. The result enters the merge boundary at `0x41357e`,
where the independent merge opt-in can run. Cache hits go directly to the
engine's task-owned clone path. The engine owns allocation, cache invalidation
and retirement.
[Original grouping contract](owner-grouped-planner.md)

The [isolated comparison](hostile-initial-groups-pe32-compare.json) matched
1,024 paired misses and 1,024 cache hits. It covered both cache banks,
signed coordinate wrapping, retained empty-bank capacity and forwards.
The original factories and clone routine ran in both arms with supplied
allocator and reachability endpoints. The comparison checks the packed
cache and cloned objects, allocation and release order, and reachability
calls. It exercised the native builder alone and with the native merge.

The [live replay](hostile-initial-groups-pe32-live.json) exercised the
builder alongside the merge, preparation, candidate, feature, winner,
replacement, probe and install hooks.
The Griffin replay recorded 6 native cache builds, 27 singleton wrappers,
0 filtered observations, and 258 forwarded misses over 579 World updates.
The game shut down normally.
Broader campaign equivalence and performance remain open.

[Combined original comparison](hostile-initial-groups-pe32-combined-compare.json)
and [combined live replay](hostile-initial-groups-pe32-combined-live.json)
exercise the merged sources.
The combined Griffin replay recorded 6 native cache builds, 27 singleton
wrappers, 0 filtered observations, and 271 forwarded misses over 579
World updates. The game shut down normally.
