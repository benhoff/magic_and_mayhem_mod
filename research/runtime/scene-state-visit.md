# Cell visits without drawing

[SM03](scene-state-readers-20261213.json) compares a guarded traversal with
[SM02](scene-phase-observation.md) on the same 16 authored cases, two visits
each. It withheld all ten published rows. The guard matched 116 service
boundaries, 32 visit results and 32 subsequent reader results. Omitting the
visit entirely changed a selected reader output in 18 of 32 visits.
These are sensitivity tests on deliberately chosen inputs. They do not measure
the frequency of those paths in a running game.

## What a later operation observes

| Original continuation | With the guarded visit | With no visit | Visits with different selected outputs |
| --- | --- | --- | ---: |
| Unlink the successor at `0x488330` | After a stale head was removed, unlinking the successor leaves an empty cell with flag 0x80. | The stale head remains and prevents empty-cell cleanup. | 6 / 10 |
| Update owner visibility at `0x52b540` | In the three discovery cases, owner 3 retains sight 30 with no observer. | The locked observer refreshes sight to 30 and becomes the observer. | 6 / 10 |
| Construct a particle at `0x545e90` | The first jitter case yields velocity (0, 0, 16). | The same constructor yields (2, 0, 14). | 6 / 12 |

**Effects.** The [movement parent](effect-cell-transitions.md) and
[release path](entity-lifetimes.md) use the unlink service. It reads the
head at `0x48833f` and follows +0x1a0 at `0x488377`. SM03 asks it to unlink
slot 1, or slot 2 in the interior case. The measured outputs are head, cell
flag byte and slot 0's link. Calling the helper directly leaves the natural
timing of movement and release open. Neither linked-type control establishes
a gameplay use for the cached +0x198 actor.

**Sight.** Each visibility continuation configures two active slots, capacity
ten, no local player and one owner-3 observer locked onto slot 0. It runs
the original [pool update](owner-visibility.md). At `0x52b62f..0x52b64d`
shared sight avoids decay. Sight above 15 at `0x52b6f8` skips the refresh
at `0x52b7a9`. Comparing only timers would miss the observer difference.
The [sighting-credit path](../../reconstruction/creature-ai/owner_observation_tasks.hpp)
reads this pointer at `0x418866` and follows its task source at `0x418874`.
That link is static here. No actual change in awarded credit was tested.

**Randomness.** The particle constructor consumes six draws from
`0x6574c8` and changes its velocity even on the silent-jitter and zero-capacity
controls. Both indices and all 250 words are compared, along with action RNG
storage. This establishes a downstream particle dependency. Gameplay use of
the resulting velocity remains open.

## Guard and comparison boundary

The [state visit](../../reconstruction/rendering/scene_state_visit.h) runs in
an isolated i386 process. It never routes through the original cell producer,
sprite resolution, queue appender or rasterizer. It retains original cleanup,
cut, local-owner, commander, sight and particle RNG services. It marks the
actor-coordinate cell before testing sight, shifts history natively before
jitter and accounts for attempted submissions even without queue space.

The backend owns the entire private input. Only the pinned fixture setup and
its immediately preceding accepted return can enter the next visit. The
snapshot comparison detects intervening edits. It cannot establish that an
arbitrary new scene is safe. Structural checks restrict the path to the empty
origin, separate short effect chains or a single action-1 actor, and simple
stationary body descriptors. A refusal leaves state untouched. A failure
after the first mutation requires discarding the private candidate. Tests
exercise 16 preimage changes, 16 structural refusals and a history failure
after occupancy changes. No live hook or fallback is installed.

The [fixture](../../tests/scene-state-readers.c) gives each reader a private
copy of its arm's endpoint and restores the pre-reader state before the next
visit. The reference arm loads SM02 pristine deltas. The guarded and omitted
arms start from authored setup. The [checker](../../tools/test-scene-state.py)
compares every captured byte in `[0x5d8000,0x800000)` after projecting exactly
one 36-byte row, the write cursor and row count back to their empty values in
the reference. The candidate must keep these bytes empty. It also checks
service order, receiver and defined result against the instrumented SM02 arm.
Four negative controls corrupt a reader result, insert a row byte, truncate
the trace or append data.

An [early entry-point failure](scene-state-entry-negative-20261213.json)
stopped before comparison. The final build selects the new entry point and
discards the unused SM02 producer entry. The pinned SM02 capture is input
only. Its acquisition driver has since changed. The reused fixture sources
and input payload are checked by hash. Historical applicability data and
the build inventory are unavailable locally, so no historical status,
formal original mapping or live replacement is promoted.

## Reproduce

From the repository root with the retained SM02 and SM03 payloads available,
run the first command to replay. The second runs fresh original services
using the working No-CD image, clang/lld and muvm/FEX. Add `--report` with
a new path under `research/runtime/` for an immutable record.

```sh
python3 -B tools/test-scene-state.py --replay research/runtime/scene-state-readers-20261213.json
python3 -B tools/test-scene-state.py --image working/game-nocd/Chaos.exe
```

The next boundary is an advancing World with real visit order, pool lifetimes
and actual first readers. Terrain and picking, reverse visibility, attachments,
consumer callbacks, and state across preparation and retirement still need
their own preservation checks. SM03 grants no permission to omit those phases.
