# SM07 — Movement reservations across a cell visit

## Finding

A creature can still have coordinates in a free cell during a move.
The cell containing its slot is already reserved elsewhere. In this
one-tile step the original visit leaves the old cell free, including
when the creature has requested idle. Applying idle too soon creates a
placement blocker that outlives the creature.

[NR.scene-movement](coverage/register.json) follows the
[SM06 spawn experiment](scene-spawn.md) on No-CD 40209ca7.
The placement reader 4f13f0 checks three one-tile requests at X 0, 1 and 2
with Y and Z zero and excluded slot fffe. The table shows which X values
it refuses. Each case begins with the same spawn at 1 and reservation at 0.

| Case | After spawn | After reservation | After World | Before release | After release |
| --- | --- | --- | --- | --- | --- |
| In transit, deferred idle, zero capacity | 1 | 0 | 0 | 0 | none |
| Segment completion | 1 | 0 | 0 | 0 | none |
| Adjusted landing | 1 | 0 | 0 | 2 | none |
| Forced idle, original and guarded | 1 | 0 | 0 and 1 | 0 and 1 | 1 |
| Forced idle, omitted | 1 | 0 | 0 | 0 | none |

## Original ordering

1. Move 50fae0 selects behavior 2 and action 15. With a supplied route,
   510010 enters 510e80. Call 5112d9 detaches X 1 via 5093e0 and 5112eb
   attaches X 0 via 509230. The destination already has slot 0 and flags
   0041 before +618 is set. Current X stays 1 and fine X stays 32.
2. Reset 50ab30 requests idle. The pending selector +5f0 becomes 1
   while +5ec stays 2 through World 46afc0. At 4f8960 the creature is
   found through X 0. Its current X 1 has slot ffff, flags 0040 and
   +8 equal to 128. Only the paired control changes +5ec to 1. This
   makes the visit set bit 0 at X 1 without replacing ffff.
3. Completion 512460 clears +618 before 51256b calls 5070e0. Current
   X becomes 0 before the route cursor advances from 1 to 2. In the
   separate landing case, supplied adjustment at 510352 chooses X 2.
   Calls 510379 and 5103af try current X 1 and then saved X 0. Only the
   second frees a reservation. Calls 5103c0 and 5103ca position and
   attach X 2. The saved-position flag remains set on this path.
4. Release 506d30 tries current XYZ at 506d7c, then saved XYZ at 506db4
   if +618 remains set. The latter uses row 1 of the 28-byte route,
   with a distinct unused row 0. Landing therefore retries the freed
   reservation. Completion needs only the current detach. In the forced
   control, the source no longer owns the index and detach leaves the
   stray bit intact. This differs from the [SM05 stale index](scene-reuse.md)
   produced by deliberately clearing a bit on an indexed cell.

## Evidence and limits

The [recording](scene-movement-20261213.json) covers six independent World
updates in each of four arms. The reference without the added movement
and cell probes matches 66 shared boundaries. The guarded
[visit](../../reconstruction/rendering/scene_motion_visit.h) matches
170 boundaries in the writable fixture. The only projection while a row
is published removes its 36 bytes and cursor/count. Five rows are withheld.
Even with no queue capacity, history advances to (123, 96, 0) and the attempt
counter increments. Omission loses both. The guard rejects four out-of-scope
inputs per case. Ten trace corruption checks pass.

The [guest](../../tests/scene-movement.c) uses the SM06 supplied catalog,
assets and limited World services. Route, admission, rate and animation
inputs are supplied. The action callback is held across one World visit.
Completion, adjusted landing with neutral damage, and release are entered
explicitly. The paired idle change is synthetic. These runs cannot establish
whether a real interruption changes the selector before release. The next
test should let original action dispatch advance the step through an
interruption and sample the selector at successive visits. Other directions,
multi-tile footprints, full scene consumption, pacing and live bypass remain
open. Historical applicability planning hit an archive hash mismatch.
This fresh isolated comparison grants no historical or live promotion.

[Development traces](scene-movement-development-20261213.json) retain
the preliminary cases. Replay or execute from the repository root with
clang, lld, muvm and FEX for acquisition.

```sh
python3 -B tools/test-scene-movement.py --replay research/runtime/scene-movement-20261213.json
python3 -B tools/test-scene-movement.py --image working/game-nocd/Chaos.exe
```
