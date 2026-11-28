# PE32 source queues and maintenance

`MNM_SOURCE_QUEUE_ADMISSION=1` enables the guarded `0x416fe0` entry.
`MNM_SOURCE_MAINTENANCE=1` enables the guarded `0x417580` entry.
Each works independently with full RTS controls in a native-rendered,
resident No-CD World. Both use the original entries outside that context.

- Admission puts an unassigned source at the front of the general queue
  when absent. It walks the source tree for the first eligible, unblocked
  wizard and drains the remaining traversal before admitting the source
  once to the wizard or other queue. The engine manages deque storage.
- Maintenance keeps sources protected by an assigned task, a traversable
  active member, or a current planning source in their ancestry. It swaps an unprotected source with the last list entry,
  removes its references from all pending deques and vectors, clears
  matching actor roots, and dispatches the original destructor.
  Traversal mode is restored after the pass.

Set the corresponding `_OBSERVE=1` option to capture native and forwarded
calls alongside queue insertions or maintenance outcomes on DLL shutdown.
[Original source lifecycle](actor-session-source-lifecycle-20261022.md)

The isolated fixture and release DLL loaded in Wine each matched 1,024
paired admission calls and 512 paired maintenance calls. The Wine run
recorded 910 native admissions and 455 native maintenance calls, with
939 pruned sources. The fixture covered both brain families, cursor
draining, duplicate entries, single- and cross-block deques, map growth,
task and planner protection, and allocator release order. It used
authored source forests and an arena allocator. Campaign behavior and
performance remain unmeasured.
[Original comparison](source-queue-pe32-compare.json)
[Release Wine comparison](source-queue-pe32-wine.json)
