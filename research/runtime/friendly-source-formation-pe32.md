# Friendly source formation in PE32

The resident controls bridge redirects the pinned No-CD entry `0x416590` for
brain families 0 and 1. Activate it with
`MNM_RTS_CONTROLS=1 MNM_FRIENDLY_SOURCE_FORMATION=1 ./run-native.sh`.
The formation flag can be used with native source queue admission,
maintenance, and split/merge commit.

Formation preserves the controller, owner, network, and actor eligibility
checks. It counts active unparented roots in traversal mode 3, checks their
owner using the caller’s restored mode, and consumes the original strategic
RNG draw when the root threshold requires one. A grouping search uses
wrapped squared distance, keeps the first equal-distance candidate, and
consults the actor’s terminal source. Formation creates a leaf, appends it to
an existing group, or creates a group around the selected singleton and
transfers its recipient. It respects both currently evaluated source exclusions
and relocates active child cursors after vector growth.

The bridge uses the engine’s allocator, vector insertion, traversal, actor
binding, and queue-admission functions. It preserves the initializer byte at
node offset `0x25`, including the original argument, traversal result, and
coordinate temporary address cases. If the allocator refuses a leaf, formation
leaves the source list and binding intact. If it refuses the new group,
formation registers the already-created leaf on its own.

Set `MNM_FRIENDLY_SOURCE_FORMATION_OBSERVE=1` to write
`friendly-source-formation.bin`. The record starts with `MNMFSM01` followed
by ten little-endian 32-bit counters for native calls, forwarded calls,
blocked actors, RNG draws, leaves, new groups, existing-group joins,
recipient transfers, registration calls, and node allocation refusals.
[Recovered source controller](creature-services.md#logical-source-controller-grouping-ns50)

The isolated i386 fixture and packaged DLL in Wine each matched 1,024 paired
calls. Half the comparisons enabled native queue admission. The formation
hook recorded 403 new groups, 115 joins to existing groups, and 116 recipient
transfers. The comparison covered the packed source and actor state, allocator
call order, cursor relocation, queue state, RNG, x87 stack and control word,
and LastError. Node allocation used a fixture arena. Two separate tests
checked the native recovery paths after injected node allocation failures.
Campaign execution and performance remain unverified.
[Original and release comparison](friendly-source-formation-pe32-wine.json)

The synthetic installer passed 183 checks, including the formation entry’s
byte guard and rollback on cache publication failure. The same release DLL
also passed the source queues, split/merge commit, and grouped selector
comparisons.
[Installer checks](friendly-source-formation-pe32-adapter-guard.json)
[Queue regression](friendly-source-formation-pe32-source-queue-regression.json)
[Split/merge regression](friendly-source-formation-pe32-friendly-source-commit-regression.json)
[Grouped selector regression](friendly-source-formation-pe32-grouped-selector-regression.json)
