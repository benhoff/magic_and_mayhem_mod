# SM08 — Movement interruption during World dispatch

## Result

No visit in the six cases found an idle actor still standing on the freed
source. The [SM07 forced-idle control](scene-movement.md) remains useful for
rejecting that input. Neither an idle request nor a new move order produced
it through the original dispatch path tested here.

The [guest](../../tests/scene-interrupt.c) spawns one actor at X 1, issues a
move to X 0 and supplies an accepted westbound route. Step setup reserves
X 0 before the first World. Each case runs five consecutive updates. One
runs uninterrupted. Four call reset 50ab30 before update 1, 2, 3 or 4. The
update 3 reset also tests zero queue capacity. A sixth case calls 50fae0
with X 2 before update 3. The actor keeps its installed behavior, action
and callback throughout dispatch. No direct completion call is needed.

## Observed order on No-CD 40209ca7

World 46afc0 runs maintenance 509e50. The indirect call at 50a8b7 uses
+600 and the +604 receiver adjustment. Movement action 5104b0 consumes
one supplied 48-unit sample per update until progress reaches 192.

| World | Current X at visit | Fine X | X residual | Reservation +618 | History XY |
| --- | --- | --- | --- | --- | --- |
| 1 | 1 | 24 | 8 | 1 | 123, 96 |
| 2 | 1 | 16 | 16 | 1 | 123, 96 |
| 3 | 1 | 8 | 24 | 1 | 123, 96 |
| 4 | 0 | 0 | 0 | 0 | 91, 80 |
| 5 | 0 | 0 | 0 | 0 | 91, 80 |

1. The interrupt sets pending selector +5f0 to 1 for idle or 2 for a
   redirect. Active +5ec stays 2. The redirect records X 2 at +96b.
2. On World 4 the call at 510949 enters 512460 with current X 1,
   fine X 0 and residual 32. Completion clears +618 before 51256b calls
   5070e0. The position becomes X 0 before the route cursor advances to 2.
   Completion returns with the old selector and the pending request intact.
3. In each interrupted case 510c35 now calls 50aa30. Reset selects idle
   action 1 and callback 50f090. Redirect selects waiting action 15 and
   callback 50f7c0. The uninterrupted case also reaches idle. The original
   terrain legality check at 510d4b succeeds with +104 clear. The next
   World retains the selected action through its visit.
4. Placement 4f13f0 rejects only the destination after reservation and
   after every World. Explicit release 506d30 detaches X 0 at 506d7c.
   No saved-row retry occurs. All three one-tile requests then succeed.

## Guard and comparison

The [guard](../../reconstruction/rendering/scene_step_visit.h) accepts
only the reviewed moving and arrived states. The source stays free during
movement. After arrival the actor's cell already has bit 0 set. The guard
therefore leaves both cells untouched and uses fine X plus its residual
for view-zero projection. History and the attempt count advance even when
no row can fit. An early idle selector, an inconsistent post-arrival
reservation or a changed residual causes refusal before the update.

The [isolated comparison](scene-interrupt-20261213.json) runs 30 Worlds
and 144 explicit placement reads per arm. Added probes match 210 shared
points against the original reference. Guarded traversal matches 568
boundaries with 25 rows withheld. The only projection removes one live
36-byte publication and its cursor/count. Across the same boundaries the
omission arm differs from the guard only in the 36 history bytes and
submission counter. The checker verifies the visit history and absence
of attempts on omission. It also checks 60 guard refusals and rejects
ten corrupted traces. The SM03–SM07 replay checks passed.

[Development traces](scene-interrupt-development-20261213.json) include
terrain refusals with missing clearance or support, a +104 control and
an incomplete guest run that stopped after the position return. The
accepted fixture initializes one level and a supported destination before
spawn, with the terrain +c8 sentinel set to ffffffff. No terrain
transformation or lower raster call is required in this case.

## Limits and reproduction

This is a private i386 execution with the SM06 catalog and restricted
World services, one actor, view zero, an authored route and supplied
admission, rate, sample and asset inputs. Commands enter directly between
updates. The redirect is checked through waiting for a route. This does
not establish how often these inputs arise, how a second route executes,
or how other interrupts, map layers, footprints, picking, consumer callbacks
or pacing interact. No live drawing bypass is enabled. The historical
applicability lookup reported an archive hash mismatch. This new comparison
uses its own recorded sources and grants no historical promotion.

Replay from the repository root. Fresh acquisition needs clang, lld, muvm,
FEX and the pinned working image.

```sh
python3 -B tools/test-scene-interrupt.py --replay research/runtime/scene-interrupt-20261213.json
python3 -B tools/test-scene-interrupt.py --image working/game-nocd/Chaos.exe
```
