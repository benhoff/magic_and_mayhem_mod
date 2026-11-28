# PE32 creature-memory updates

Set `MNM_CREATURE_MEMORY=1` in a resident native-rendered No-CD campaign
with full RTS controls. Set `MNM_CREATURE_MEMORY_OBSERVE=1` to write the
cache, sighting and matching counts to `creature-memory.bin` on shutdown.

- Before mode dispatch at `0x4181f5`, walk all eight owners and both
  cache banks in original order. Release each cached group through the
  engine and reset the vector end while retaining its storage.
- In mode 1 at `0x4189a0`, mark records seen at or after the previous
  sweep. Mode 2 admits new sightings at `0x41870b` when the engine's
  living actor is visible, nonallied and unmatched. The engine owns
  the new key, snapshot construction, map insertion and task credit.
- Mode 2 selects the nearest visible same-owner, same-type match at
  `0x4183bd` using the original wrapped fine distance and x87 allowance.
  Pool order resolves ties. Old-memory matches can include an allied
  or zero-health actor. The engine refreshes its own snapshot. At
  `0x418678` the new branch advances the cursor and calls the engine
  erasure routine when the signed age exceeds 1,024.

The engine retains owner scheduling, visibility production, snapshot
resource ownership and task notification processing. The match scan
uses the original path for unsupported x87 control words or larger
actor pools. [Original creature knowledge contract](owner-creature-knowledge.md)

The isolated i386 comparison ran 192 episodes with 4,416 updates per
arm. It compared the original with the cache-only and full detours
using the original group destructor, snapshot helpers, actor and
record iterators, and observation tree. It checked backing capacity,
packed memory and cursor state, allocation and release order, and
signed clock boundaries. [Comparison report](creature-memory-pe32-compare.json)

The Griffin replay recorded 3724 cache invalidations, 4634 cached group
releases, 19419 freshness marks, 24 new sightings, 6399 old-memory
matches, 0 stale-memory erasures and 0 original forwards over 1157 World
updates. The game shut down normally.
[Saved Griffin replay](creature-memory-pe32-live.json)
