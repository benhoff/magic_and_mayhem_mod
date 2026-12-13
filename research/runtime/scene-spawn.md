# Does spawning require the cell visit to establish occupancy?

**The creature already occupied its cell before the first World update.**
[SM06](scene-spawn-20261213.json) exercised the original creatorless branch
of the effect spawn service on a one-tile type. Skipping the visit left
occupancy intact through release and reuse in both the same cell and a cell
two tiles away. The [SM05 alias](scene-reuse.md) required an additional
condition here. We had to clear bit 0 on purpose before skipping the visit.

This narrows the search for the dependency. A renderer cutover still needs
to account for the repair until movement, saved positions, loading and
other paths that change the map index have been checked.

## When the writes happen

The private No-CD 40209ca7 fixture calls `0x48f690` with type 7,
creator index −1 and one eligible army (2). Each case uses two generations
of creature slot 0. Only the initial pool setup invokes `0x5060a0`.

| Observation | State at the boundary |
| --- | --- |
| Placement `0x4f13f0`, search `0x52a640` | Empty cell accepted. Both calls leave the observed memory unchanged. |
| Position `0x5070e0`, activation `0x506290` | The request has a borrowed slot pointer. Tile X and presentation X are X and 32×X. |
| Attachment `0x509230` at `0x50636f` | Cell +4 changes from 0xffff to 0 and +10 from 0x40 to 0x41. A previously emptied cell loses bit 0x80 at +8. Active and high-water are still zero. |
| Baseline `0x5065e0` | Active and high-water are now 1. Old history is present at entry. On return all nine history words are 0xffffffff, health is 50 and owner sight is 30. |
| Spawn return and immediate second request | Slot 0 is published to request +0x48. Refresh at `0x4f2dd0` leaves 0x5e41a8 set. Placement rejects the duplicate before slot search, with no observed state change. |
| Detach `0x5093e0` within `0x506d30` | Normally the index returns to 0xffff, occupancy clears and +8 gains 0x80 before active falls to zero. |

Each lifetime includes a healthy World update with traversal disabled,
then a controlled expiry with one traversal and one draw-suppressed release.
The [guest](../../tests/scene-spawn.c) sets health to zero, starts the
expiry counter at 10, and supplies the stationary descriptor and jitter
inputs. It never resets the slot between generations.

### Two single-field controls

* Removing occupancy bit 0 after the first healthy update reproduces the
  stale index on omission. Both cells then name slot 0 when it reappears
  at X=2. Original and guarded traversal repair the bit in time for detach.
* Actor +0x750 survives cleanup, release and activation. With the first
  timer decrement, maintenance calls `0x49d070` at `0x50a1ca` and sets
  +0x750 even though `0x49cdb0` finds no eligible effect slot in the
  three-entry pool. The next generation skips the request. Clearing only
  +0x750 before its timer runs restores the call. All traversal modes
  agree. Treat the flag separately from the adjacent history at +0x754.

## Comparison and limits

The [checker](../../tools/test-scene-spawn.py) compares ordered deltas
over [0x5d8000, 0x800000). Five cases cover same-cell reuse, relocation,
zero publication capacity and the two controls. Each arm advances 30 World
updates. The reference without the added service probes matches 160 shared
points. Guarded traversal matches 524 points with six body rows withheld.
The projection removes only the published 36 bytes and cursor/count while
the row is live. Eleven damaged traces are rejected.

This is isolated execution. The request, catalog, support result, allocations,
animation and expiry inputs are supplied. Registration, style, histogram and
action services are limited. The original World uses the
[SM04 subsystem boundaries](scene-advance.md) with SM05 maintenance and
effect dispatch restored. The test does not cover ordinary gameplay frequency,
an allocated expiry effect, a complete scene consumer, pacing or live bypass.
[Preliminary runs](scene-spawn-development-20261213.json) document the staged
restoration of owner sight, refresh, healthy updates and expiry requests.
Historical applicability lookup stopped at an archive hash mismatch. The new
execution supplies its own comparison and grants no historical mapping credit.

Replay the retained comparison or run the guest on a host with clang, lld,
muvm and FEX. Use a new report path for a new acquisition.

```sh
python3 -B tools/test-scene-spawn.py --replay research/runtime/scene-spawn-20261213.json
python3 -B tools/test-scene-spawn.py --image working/game-nocd/Chaos.exe
```
