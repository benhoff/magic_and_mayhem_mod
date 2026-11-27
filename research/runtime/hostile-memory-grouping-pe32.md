# PE32 hostile-memory grouping

Enable the guarded kind 6 merge loop in the No-CD native-rendered campaign
with full RTS controls.

```sh
MNM_RTS_CONTROLS=1 MNM_HOSTILE_GROUPING=1 ./run-native.sh
```

The switch works with hostile preparation and candidate completion. With
`MNM_HOSTILE_GROUPING_OBSERVE=1`, normal shutdown writes the admitted loop
entries, forwarded loop entries and native merges to the owned session's
`hostile-grouping.bin`.

## Cache-miss boundary

The detour verifies the ten original bytes at `0x41357e` inside `0x413330`.
The existing original function mapping is `AI.owner-memory-grouping`.
On cache misses, the engine creates the root, filters remembered actors
and builds singleton wrappers before entering the merge loop. The
compiled loop admits count-mode living hostile singleton sources with
bounded map geometry and a valid root child vector. Refused loop entries
replay the displaced instructions and resume at `0x413588`. The original
loop returns to the same guarded entry after each original merge.

The PE32 loop uses the engine iterators and reachability services to find
the first closest reachable same-movement pair. It preserves the signed
average of the wrapped uncertainty sum, quarter-height distance, strict
tie ordering, inclusive threshold of 100 and shortest wrapped midpoint.
The original child detach and append helpers perform each merge. The
compiled loop rejoins the original clone call at `0x413928`. Cache hits
reach the same clone call through the original cache path. Allocation,
cache invalidation and retirement use the engine's existing routines.

## Verification

The [isolated i386 comparison](hostile-memory-grouping-pe32-compare-final.json)
runs the complete original builder and then the same builder with the
detour installed. Both arms use supplied reachability and allocator
services. The 1,024 paired fixtures match cache and task-clone bytes,
iterator state, allocation/release order and ordered reachability calls.
They include both cache banks, 1,024 cache hits, 256 admitted loop entries,
1,947 forwarded loop entries and 461 native merges. Forwarded entries
include repeat visits after merges performed by the original loop.

The [saved Griffin battle](hostile-memory-grouping-pe32-live-final.json) ran
grouping, preparation and candidate completion together with the original
selector. The Griffin battle recorded 7 admitted cache builds, 14 native merges, 670 forwarded loop entries, 10 successful preparations and 9 candidate completions across 824 advancing World updates. The game shut down normally.
Broader campaign equivalence and timing remain open.
