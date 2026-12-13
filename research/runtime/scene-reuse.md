# What survives a scene visit when the slot is reused?

[SM05](scene-reuse-20261213.json) extends the [SM04 World fixture](scene-advance.md)
through two lifetimes of creature slot 0. It also exercises two release paths
for an active type-66 effect in slot 1. The [guarded visit](scene-state-visit.md)
withheld five body rows and matched the original at all 370 observed boundaries.

**A missed visit can leave a map cell pointing to a different creature.**
In the relocation case, original release cleared the old cell. Omitting the
visit left index 0 there. When the fixture reused slot 0 two cells away,
the two cells both named the new occupant. The stale index remained after
the replacement's release. This demonstrates a possible alias on authored
inputs. Its frequency in a running game is unknown.

## Which operations depend on the visit?

| Omitted operation | First measured consequence | Control |
| --- | --- | --- |
| Set occupancy bit 0 in the actor's cell | Detach at `0x5093e0` leaves the old index at cell +4. | Two initial states differ only at cell +10, 0x40 versus 0x41. With the bit already set, detach succeeds even after omission. The zero-capacity queue still needs the bit. |
| Remove the stale inactive effect head | Unlink at `0x488330` removes the live successor through the stale predecessor. The head stays 0 and the empty-cell flag at +8 stays clear. | Reuse via `0x493f20` attaches the new effect behind stale slot 0. With the guarded visit, the new head is 1 and release leaves 0xffff. |
| Rotate the actor's visual history | The first descriptor's coordinates (91, 80) remain in the released record. Omitting the visit leaves the prior value 17 in the first field. | Original slot reset clears all 36 history bytes before reactivation. The visible replacement starts with (107, 72) and an empty previous entry. |

The creature detach branch compares the index at `0x509432` and tests mask
0x83 at `0x509437`. Only bit 0 varies here. The test observes the cleared index
before active +4 falls to zero. The effect path reads the head at `0x48833f`
and can follow +0x1a0 at `0x488377`. The omission arm has four stale actor
observations across three cases and four stale effect observations across two
cases. Repeated observations are not independent incidents.

## Original order and comparison scope

The [guest](../../tests/scene-reuse.c) runs `0x46afc0` on pinned No-CD
`40209ca7`. It restores the two World calls neutralized in SM04 and uses a
fixed camera to separate lifetime changes from wrapping. Each arm runs six
cases of four consecutive updates. Updates 1 and 3 admit traversal. The
engine's global and transition gates skip drawing on updates 2 and 4.

* Creature maintenance `0x509e50` reduces +0xcff from 10 to 5 to 0 with
  +0x750 already set. Cleanup `0x51f5e0` leaves the record active. Release
  `0x506d30` detaches the cell and shrinks the high-water bound.
* In case 0, effect update `0x4970e0` follows the released target and calls
  `0x4943f0` at `0x499bd1`. In case 1, actor cleanup releases the same effect
  earlier at `0x51f88a` because +0x4c is 0x32. The subsequent effect loop
  sees the reduced bound. The comparison covers six active effect updates,
  four effect releases and twelve creature releases per instrumented arm.
* Between updates 2 and 3 the original free-slot search `0x52a640` and reset
  `0x5060a0` run. Activation fields are authored. Body cases attach through
  `0x509230`. Effect cases reserve the inactive head and the original
  `0x49cec0` selects slot 1. Placement, type binding and updates use original
  code with a private two-instruction clip. See [entity lifetimes](entity-lifetimes.md).

The [checker](../../tools/test-scene-reuse.py) reconstructs ordered byte
changes in `[0x5d8000,0x800000)`. The original arm without the additional
cell and lifetime probes matches the observed original at 126 shared points.
During a publication the guarded comparison projects only the reference
row and its cursor/count back to empty. Eight damaged traces exercise packet
bytes, event order, reset history, both detach results, unexpected publication,
truncation and trailing data.

The [development record](scene-reuse-development-20261213.json) preserves
an incomplete effect fixture, preliminary runs and a command-buffer difference
before the first visit. The local packet builder at `0x53811e..0x538153`
assigns header offsets 0, 4, 8 and 16 before copying 20 bytes. The guest
initializes private stack scratch before each World call and compares all
packet bytes, including offset 12.

This is isolated execution with fixed reset allocations, an inert actor
action callback, zero search budget and authored reactivation. Original
spawn, general AI, arbitrary effects and attachments, full scene preparation,
consumption and retirement, live replacement and the pacer remain outside
scope. The historical applicability lookup failed archive verification.
SM05 uses fresh execution and grants no historical or inventory promotion.

## Reproduce

Replay uses the retained SQLite payload. Fresh execution requires clang, lld,
muvm and FEX. Use a new report path with `--report` for a new acquisition.

```sh
python3 -B tools/test-scene-reuse.py --replay research/runtime/scene-reuse-20261213.json
python3 -B tools/test-scene-reuse.py --image working/game-nocd/Chaos.exe
```
