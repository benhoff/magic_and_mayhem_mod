# World drawing and simulation dependencies

This is the first control for removing original drawing after game state.
It covers No-CD `40209ca7`. The [write and reader inventory](../formats/world-terrain-queue-v1.md#original-write-sites-during-the-pilot)
remains the starting point. The findings below distinguish writes that escape
a single invocation from writes a later visit can read even if cleanup restores
the original bytes.

## Repeated scene endpoints

[Analysis SM01](scene-mutation-endpoints-20261212.json) uses the four retained
[repeat experiments](scene-production-repetition.md). They run extra production
within an update. They cannot establish what happens if an advancing World
omits its first production pass. A failed source run remains failed.

| Original series | Extra Worlds | Protected byte changes | Other unique changed bytes across cases |
| --- | ---: | --- | --- |
| [Full](scene-production-full-negative-20261011.json) | 2 | 5 history bytes in slots 0 and 3 | 4 submission counter, 1 cursor |
| [Slice before retirement](scene-production-slice-negative-20261011.json) | 1 | 1 history byte in slot 0 | 2 queue cursor, 2 queue count, 2 submission counter, 1 cursor |
| [Prepared](scene-production-prepared-titan-20261012.json) | 16 | 0 | 32 submission counter, 19 cursor |
| [Prepared timing](scene-production-timing-performance-negative-20261012.json) | 16 | 0 | 32 submission counter, 28 cursor |

The 35 pairs had identical primary and repeat row bytes. Of 133 reported
differences, four repeat the same queue bytes in the module and renderer views.
The earlier slice left 762 rows and advanced the write cursor by 27,432 bytes
(762 × 36). The two prepared series skipped repeated history rotation and ran
through retirement. Neither series establishes the safety of skipping the first
rotation. The timing series retains its performance failure.

The table names storage, without inferring which thread changed it. For example
[cursor clients](../../reconstruction/rendering/cursor_clients.hpp) read and write
the delay, frame and source rectangle. Cursor timing can change during the
observation interval. The submission DWORD at `0x6e8db0` advanced by the extra
row count in each case. The [producer](../../reconstruction/rendering/world_cell_producer.hpp)
counts attempts before capacity admission. The [consumer](all-original-recovery-results-20261020/decompile/c/005002a0.c)
can pass counts to [sprite diagnostics](all-original-recovery-results-20261020/decompile/c/004d8ab0.c)
and reset them under `0x6e1f24`. Keep those branches separate from queue
retirement and from any inference about capacity pressure.

## Where a drawing bypass must preserve ordering

| Phase | State and first known reader | Boundary to test on the original engine |
| --- | --- | --- |
| Prepare | `0x51e260` increments target `+0x6e4`. The producer tests it for four corner markers. `0x52ab80` clears active slots after consumption. | Sample at preparation, marker read and finish. Check inactive targets separately because the prepare and cleanup predicates differ. |
| Effect visit | `0x49bd20` receives a stale effect and the cell. The loop reads effect `+0x1a0` after the call. `0x49a600` can stop the walk. | Preserve original calls until actual list edits, callback writes and later pool readers are known. Observe head, successor, cell and pool before and after each service. |
| Creature visit | Action 1 can set bit 0 at actor-coordinate cell `+10`. `0x506220` and the local sighting word can lead to `0x466870` and `0x508ca0`. Only then does the producer reload the visited cell and check body admission. | Preserve this order even for zero rows. Record actor slot, both cells, observer, sighting words, shared owners and the next simulation reader. The [owner visibility projection](owner-visibility.md) excludes local first-discovery consequences. |
| Body and attachment | `0x51fa60` rotates projected history. Conditional jitter then advances particle R250 at `0x6574c8`. Body publication can use adjusted Y while attachment `0x51faa0` reads pre-jitter history. | Compare both indices and all 250 words before traversal, after admitted jitter calls and after particle consumption. The [repeat probe](../../runtime/scene-production/state_audit.h) protects action RNG at `0x6e1ac8`. Particle state lies inside the broader module view. An unchanged endpoint leaves branch coverage and independence unresolved. |
| Consumer and retirement | Auxiliary raster reads can see prior AX, clip and row writes. Caller `0x4fd559` reads the active clip pointer. `0x4fd5ad..0x4fd5c1` zeroes count and resets the write cursor to base. | Keep the original finalizer until callbacks, trails and caller continuations are bounded. Check cursor, count and capacity before the next submission. |

The [original cell export](all-original-recovery-results-20261020/decompile/c/004f8960.c)
and recovered producer establish the ordering above. The [native control](../../tests/scene-mutation-order.cpp)
executes the recovered producer, preparation, retirement and finish against
owned memory. Authored services change the successor link, supply a sighting
and inspect intermediate history. One case deliberately separates the visited
cell from the actor's cell and produces zero rows. This tests service calls
and timing assumptions. The stub values supply no proof of original service
internals or frequency during Forest play.

## Reproduction

Run from the repository root with the relevant retained reports available.

```sh
python3 -B tests/test-scene-mutations.py
python3 -B tests/test-scene-production-decoder.py
python3 -B tools/scene_mutations.py research/runtime/scene-production-slice-negative-20261011.json
mkdir -p working
clang++ -std=c++17 -Wall -Wextra -Werror -pedantic -O1 tests/scene-mutation-order.cpp -o working/scene-mutation-order
working/scene-mutation-order
```

The analyzer accepts the report or a raw MNMSPR01 repeat trace. It rejects
observe-only and budget series, refusals, inconsistent aliases and incomplete
byte witnesses. The observer caps samples at 16 per region and 4,096 total.
Unknown fields remain visible. Add `--compare <candidate>` for matched
repeats from the same scenario and pool lifetimes. It compares case identity,
row counts, within-case row difference totals, history call counts and changed
bytes. Pool keys use slot and offset. Unchanged bytes, row contents across
runs, pointees and writes undone before the endpoint remain unobserved.
Neither a match nor the absence of unknown labels authorizes a live bypass.
