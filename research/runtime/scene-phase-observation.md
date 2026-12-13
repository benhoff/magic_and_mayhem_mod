# Which cell visits can change state without drawing?

[SM02 original comparison](scene-phase-original-20261212.json) extends the
[SM01 ordering controls](scene-mutation-boundary.md) with two consecutive
visits per case to the No-CD `40209ca7` producer at `0x4f8960`. Three cases
matter directly for a drawing bypass.

* An actor in the adjacent cell can acquire sight, share it, record a discovery
  and push an animation while producing zero rows.
* A stale effect can survive in its pool as active after the visit unlinks it.
  The next visit sees the repaired list.
* An attempted body submission with zero capacity still shifts projected
  history and consumes a particle random word. The submission counter advances.

Keep these transitions at their traversal positions before suppressing queue
or raster work. Deriving them from published rows would miss all three cases.

## Original and native comparisons

The [guest fixture](../../tests/scene-phase-probe.c) loads code and read-only
tables from a hash-checked working image into a private i386 process. Writable
data starts at zero with authored cells, pools, descriptors, RNG states and
an increment table. There is no game initialization. One process runs the
untouched cell routine. Another checks each original call target and wraps
nine direct calls in its private copy. The original services execute in both.
The probes record byte deltas across `[0x5d8000,0x800000)`. This includes both
252-word random contexts, pools, queue and discovery storage. It excludes the
stack, code, registers other than selected results and intermediate writes
undone between samples.

[Native replay](../../tests/scene-phase-replay.cpp) seeds each case once.
It runs the recovered WorldCellProducer with fixture-specific service models,
the recovered empty-cell test and Kind8Random. It checks both arms on entry
and exit and checks the observed arm on service entry and return. The inlined
history shift is bracketed by its first and last stores. Only the queue count
and cursor are reset between visits. No service delta is copied into native
state. All 32 visits and 116 service boundaries matched. A changed occupancy
byte, truncated input and trailing bytes were each rejected.

| Cases | Original sites and outcome |
| --- | --- |
| Inactive head, displaced active head, stale middle | `0x4f925c/0x4f951a → 0x49bd20` updates cell +2 or predecessor +0x1a0, clears the removed link to 0xffff and leaves its active word alone. The reload ends this walk. The inactive successor is removed on visit two. Removing the last head sets cell +8 bit 7 in the empty fixtures. |
| Linked types 51 and 66 | `0x4f9009/0x4f92e8 → 0x49a600` are the two monitored cut sites. These cases exercise the head. Type 51 resolves +0x44 and type 66 resolves +0x48. Both cache the actor at +0x198 before returning stop for actor cell level 2 and scene cut 0. |
| First discovery, full queue, missing commander, foreign owner, already seen | Action 1 marks the actor-coordinate cell before `0x4f9a61 → 0x506220`. Only local unseen cases call `0x4f9a87 → 0x466870` and `0x4f9a92 → 0x508ca0`. Source 2 and sharing viewer 3 get 30, viewer 4 without sharing stays unchanged. Viewer 3 loses its observer. Source receives the commander if present. Type 7 gets a discovery bit and an animation push even at 20 queued discoveries, where the (4,7) append is skipped. Visit two does not repeat discovery. |
| Visible jitter, silent draw, zero capacity, mode 1, state 3, disabled | `0x4fa4ef → 0x51fa60` stores Y 80 before `0x4fa546 → 0x54e200`. Particle index 249 wraps. Masked residues 3 and 4 yield Y 77 and 80 respectively, then residue 2 yields 78 on revisit with space. The last three controls suppress the draw from the RNG. Action RNG bytes stay unchanged across all samples. |

This comparison belongs to `NR.scene-phase-observation`. Related contracts
are `RS.world-cell-effect-production`, `TL.effect-cell-cleanup`,
`RS.world-cell-creature-production`, `AI.owner-visibility-production` and
`RS.kind8-rng-context`. The models handle the authored inputs only. There is
no validation here of general effect lists, sight sound paths, real-world
frequencies, later particle consumption or the next advancing simulation
reader. Establish those readers and compare an advancing World before
enabling a live bypass. Earlier evidence and replacement status are unchanged.

## Reproduction

The retained replay requires clang++ and the report payload. Fresh acquisition
also needs clang/lld, muvm/FEX and the pinned working installation. Supply a
fresh `--report research/runtime/<name>.json` to retain a new acquisition.

```sh
python3 -B tools/test-scene-phases.py --replay research/runtime/scene-phase-original-20261212.json
python3 -B tools/test-scene-phases.py --image working/game-nocd/Chaos.exe
```

The initial acquisition pins its own driver and proposed producer mapping.
The No-CD inventory `438a39a2` is unavailable locally. The register leaves
formal mapping and comparison status open. The [current host replay](scene-phase-replay-20261212.json)
uses the same trace payloads and records their parent hash under the narrower
diagnostic contract. To record a new host result, pass a fresh `--report`
path with `--replay` and point it at the original acquisition.
