# Consecutive World updates with state-only cell visits

[SM04](scene-advance-20261213.json) advances the [No-CD World](world-tick-loop.md)
four times per authored scene. In this isolated fixture, the [SM03 state
visit](scene-state-visit.md) withheld all ten body rows and preserved the
state seen by the next original owner-visibility update.

## When visibility reads the result

In the tested branch, World calls [owner visibility](owner-visibility.md)
at `0x46bb89` before the [scene gates](draw02-update-interval-accounting.md)
and the scene call at `0x46bbd3`. The fixture keeps both actors in their
original slots. Capacity 20 gives two visibility phases. A living owner-3
observer in slot 1 is locked onto slot 0 and first selected on update 2.
The game advances the phase. The harness never calls a separate reader
between updates or restores a prior endpoint.

| Update | Original World route | Observation |
| --- | --- | --- |
| 1 | Draw admitted | The special-layer loop visits indices 0, 1, 4, 5. In three discovery cases, cell 0 reveals the actor and shares sight with owner 3. |
| 2 | Global suppression at `0x46bb9d` | Owner 3 has sight 30. The guarded and original visits leave its observer null. Omitting the visit lets the locked observer refresh sight to 30 and store its own pointer. |
| 3 | Draw admitted | Camera starts at (3, 3). The ordinary loop wraps both axes, visiting indices 15, 12, 3, 0. |
| 4 | Transition byte at `0x46bba5` | The pointer difference persists in the same three cases. In the foreign-owner control both paths decay to 28 and retain the same observer. |

These are six observations of three differences. They show a dependency
even when the following update skips drawing. They do not establish a change
in awarded sighting credit. The first reader among omitted subsystems remains
unknown.

## Exact comparison

Each of four arms starts from the same 16 [fixture cases](../../tests/scene-phase-cases.h).
The [guest](../../tests/scene-advance.c) first leaves both cell calls untouched.
It then observes both calls, delegates the occupied origin to the guarded visit
with three checked empty neighbors, or omits all four producers. All arms run
the original orientation-zero [camera traversal](terrain-world-traversal.md).
The two sites are `0x4f8741` and `0x4f87ce`. The camera change and two gates
are authored inputs. The grid, pool slots, history, commands, RNG and visibility
carry across updates.

The [checker](../../tools/test-scene-advance.py) reconstructs byte changes over
`[0x5d8000,0x800000)`. The two original arms agree at every common boundary.
The guarded arm matches 544 boundaries including 64 World returns, 64 visibility
returns and entry and return for 128 cell visits. During publication only,
the reference projects one 36-byte row and its cursor/count to their empty
values. Guarded and omitted arms must keep those bytes empty throughout.
Submission attempts and jitter advance even in the zero-capacity case. Six
controls damage the tick, cell order, observer, queue, length and end of trace.

## Limits and reproduction

The pinned working image runs in private i386 memory. World `0x46afc0` runs
from entry to return, including original command admission `0x5383c0` with
ready local input, sequence forwarding, tick increment, packet processing
`0x537fe0`, scheduler and secondary pass. Both scheduler phases advance from
5 to 9. Search budget is zero and the living slot falls outside the selected
work phases. An [initial fixture failure](scene-advance-empty-ring-20261213.json)
preceded the two-slot packet ring.

The guest verifies direct calls before redirecting them. Creature maintenance,
active effect updates, map services and selected UI, audio and other subsystem
calls are neutralized or gated out. The scene call is replaced by traversal
and explicit queue retirement. Preparation, sorting, reverse visibility, picking,
consumer callbacks and rasterization are outside the comparison. There is no
message loop, pacer, performance sample or live hook. Historical applicability
and inventory data were unavailable. This is a fresh isolated comparison with
no promotion of historical claims.

Run from the repository root. Replay reads the SQLite payload. Acquisition
requires clang, lld, muvm and FEX. Supply a new report path with `--report`
for a separate immutable acquisition.

```sh
python3 -B tools/test-scene-advance.py --replay research/runtime/scene-advance-20261213.json
python3 -B tools/test-scene-advance.py --image working/game-nocd/Chaos.exe
```

The next check is to restore original actor maintenance and active effect
processing before visibility and compare the first affected reads across
pool release and reuse. Full scene preparation and retirement need their
own checks before a live bypass.
