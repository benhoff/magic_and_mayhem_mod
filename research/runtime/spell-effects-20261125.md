# Additional spell effect profiling, 2026-11-25

All six candidate spells have an admitted original Quick Battle cast: Meteor
Shower, Inferno, Chain Lightning, Storm, Apocalypse and Lucifer's Farewell.
Four retained prefixes passed 7,100 complete native-frame comparisons with the
existing small-sprite optimization disabled/enabled. These cases show no new
material draw reduction from that optimization. A separate eight-texture upload
candidate passed correctness controls but its speedup did not repeat, so it was
removed. This batch adds a reproducible profiler and findings; the production
renderer remains unchanged.

## Captures and measurements

[Original observations](spell-effects-20261125/original-observations01.json)
retain ordinary private-display input, offered inventory/setup snapshots, original
cast/gameplay traces, launch manifests, staged executable/hooks and source
receipts. Admit a cast only with player caster identity (type0/owner0), original
return1 and a positive mana debit. Failed targeting attempts are retained as
attempts, not validated engine refusals. Slot numbers are reused after death;
the helper checks the living caster's identity before each case.

| Captured prefix | Compared Worlds | Source chunks | Accepted requested casts |
| --- | ---: | ---: | --- |
| [Meteor](spell-effects-20261125/meteor-replay02.json) | 1800 | 256 | Meteor Shower34 |
| [Inferno](spell-effects-20261125/fire-replay01.json) | 800 | 61 | Inferno58 |
| [Lightning](spell-effects-20261125/storm-chain-replay01.json) | 2600 | 21 | Chain Lightning87, Storm88 |
| [Apocalypse/Farewell](spell-effects-20261125/apocalypse-lucifer-replay01.json) | 1900 | 17 | Apocalypse62, Lucifer's Farewell79 |

Each comparison checks every native output WORD, with diagnostic reads outside
World timing. Source-only chunks retain resource history. Asset catalogs and
actual compiler/configuration inputs are hash-verified; tested source bytes and
binaries remain in SQLite. The unchanged C++ codec rejects six malformed controls,
independent Python rejects ten, and the new archive wrapper rejects wrong magic
and truncated headers. Ordinary World destination readbacks remain zero.

Approximate original phase intervals give these CPU wall medians. The intervals
also contain terrain, units and NPC combat; they are not isolated spell costs.

| Phase | Baseline ms | Small-sprite optimization ms | Baseline/candidate draw totals |
| --- | ---: | ---: | ---: |
| Meteor, Worlds 1300–1687 | 22.80 | 24.82 | 58650 / 58657 |
| Inferno, Worlds 318–677 | 6.57 | 6.37 | 43573 / 43262 |
| Chain Lightning, Worlds 1040–1247 | 35.26 | 36.16 | 19201 / 19201 |
| Storm, Worlds 2151–2532 | 20.22 | 19.65 | 43377 / 43377 |
| Apocalypse, Worlds 582–747 | 6.63 | 6.61 | 18957 / 18957 |
| Lucifer's Farewell, Worlds 1609–1802 | 12.11 | 12.25 | 22508 / 22508 |

Small draw-count differences can arise from timed batching boundaries and do not
demonstrate a useful additional spell optimization. Corrected geometry samples
include tall Meteor frames such as32x165 and Inferno frames such as53x75, outside
the dense small-sprite kernel's32x32 domain. The existing production fix is
selected by rendering commands, not spell name; other spells using its dense
small-sprite path already receive it.

The enchanted living Redcap subsequently reached health0 in the captured Farewell
interval. No returned direct explosion dispatch90 was observed, so this does not
establish an isolated explosion-function cost. UI names come from the offered
inventory: old CFG text differs, including62 “Super Fireball” versus Apocalypse
and58 “Fire” versus Inferno. Storm and Inferno share an item and therefore use
separate legal loadouts. No save was loaded or modified for these cases.

## Upload-pool experiment rejected

Storm-containing frames sometimes show large additive upload/draw spans. One
sample had a100.65ms upload span within233.34ms World CPU wall; these are perturbed
CPU/driver spans, not identified GPU busy time. We tested rotating eight bounded
128x128 scratch sources instead of rewriting one source after each composite.
Generic scenes retained one source; the experimental native override used eight.

[Exploratory trial](spell-effects-20261125/upload-pool-trial01.json) and
[source-bound controls](spell-effects-20261125/upload-controls01.json) passed104
scalar/serial comparisons covering sprites/rectangles, opaque zero/holes,
clipping, wrapping increments, barriers, budgets, pool wrap and resource release.
The source-bound run also built the full shell, checked codec/archive guards and
compared64 native Worlds plus their historical native hashes.

However, six alternating one/eight-source synthetic trials did not give a
repeatable speedup. Median completed32-frame work improved416.72→382.96ms (8.10%)
in the exploratory run, then changed294.34→299.72ms (1.83% slower) in the second
run. Scratch allocation and final completion readback are included. The
[decision](spell-effects-20261125/upload-pool-decision01.json) rejects production
admission. Correctness `success` in the experiment reports is not performance
acceptance. All candidate source/binary bytes and its transient contract are
retained, but its code, test changes and controls are absent from the final tree.
These unregistered experiment reports grant no current renderer validation.

## Reproduction and limits

### Early retirement of raw replay captures

On 2026-11-28, the user explicitly authorized early retirement of the four
frozen MNMPROF4 inputs below to reclaim workstation space. The recorded
integration of `2bd95e5d19d081c018e490be36d9dc091e0e8694` was
2026-11-25 at 16:02:07 UTC. Its ordinary retention window ends on 2026-12-09.

| Capture | SHA-256 | Input bytes |
| --- | --- | ---: |
| Meteor Shower | `5dd4a66d0f2edbe524e2e5ba2ca6b9c05b7e14c316e8cda91b75cec1b3c629f6` | 611093812 |
| Inferno | `3883dcd54bc8c31c02a09ba06f9527c1f4b3e6f8215e3ed0bec770caa2893145` | 325052105 |
| Chain Lightning and Storm | `3972d6d9f19a7b213b94f2a0b3010403a0e27b4d6cb3a5816e92d2a647a56f6e` | 762157301 |
| Apocalypse and Lucifer's Farewell | `c5cb2d081b825074ce50c6c9a763a71c21d6c53c6fce81279f9a6a2d77bfd182` | 616133418 |

The retirement review checked report references and active processes. The four
objects are raw replay inputs. The reports preserve the
7,100 historical comparisons, their exact identities, and the original cast
observations. The retained Chain Lightning and Storm input also supplied the
combined, current-c3, and upload controls. Removing it ends exact replay of
those controls too. Running a new comparison requires reacquiring the relevant
capture and using the command below. Existing reports, tested source and
executables, configuration, and all other archive objects stay available.

### Procedure for a new capture

From an owned checkout with verified shared game/assets and a caller-owned Apple
M1 X11 display (`DISPLAY` other than:0 and `XDG_RUNTIME_DIR` under/tmp/mnm-spell-),
collect an original Quick Battle capture using the recorded setup, cast receipts,
and input manifests in [Original observations](spell-effects-20261125/original-observations01.json).
Run the profiler with the newly collected compressed input.

```sh
python3 tools/profile-spell-effects.py --corpus PATH_TO_FROZEN_MNMPROF4 \
  --worlds 2600 --report research/runtime/NEW_SPELL_RUN.json
```

The tool builds its opt-in target, verifies inputs/source stability, retains
results through `coverage_evidence.write_report`, and refuses another driver.
Use `coverage_evidence.read_json` to read report references. Use
`Store.copy(sha256, size, output_stream)` to read available artifacts.

World timing excludes source decode, geometry/hash accounting, source-only chunk
work and diagnostic reads. It includes cold preparation, driver/scheduler waits
and synchronization from previous readbacks. Baseline runs first. Meteor replay
also overlapped another owned game session and used an earlier diagnostic wrapper;
its source-drift boundary remains explicit. Later replays used a profile-only
private desktop, and their native implementation bytes match the restored
pre-experiment code. The subsequent combined CMake configuration creates explicit
source-closure drift; see the combined check below. No original destination oracle, live FPS, scanout,
simulation speed or whole-game equivalence is claimed.

The first unregistered triage read word14 as backend; word14 is mode/tag and
word15 is backend. Its geometry is not used here. The registered replays use the
correct classifier. An initial fixture build failed on a Qt SDK C++26 header
extension; the rerun suppresses that specific warning. The
[failed report](spell-effects-20261125/meteor-replay01.json) remains separate.

The original-manifest alias was missing in an initial setup invocation, before
original input consumption. After correcting it, all 2,927 originals verified
before acquisition and after the final original run. Processes were stopped
before frozen-input replay; selected prefix records are verified independently
of pre-destructor capture-report flags. Normal game quit is not claimed.
The applicability-plan CLI encountered an unrelated unavailable archive while
reading global applicability records. Routine scoped accounting remains separate
from a full-corpus audit; no unavailable proof or changed native source receives
preservation credit.

## Combined check

The candidate includes observed master6f541ae8 and preserves the independent
dialogue, combat-positioning/observation and idle-finder work.
[Fresh combined controls](spell-effects-20261125/combined-replay01.json) rebuilt
the profiler/configuration, passed the codec and archive guards, and compared64
cold-prefix native Worlds exactly on Apple M1. This targets the affected tooling
and build changes; it does not refresh six-spell event timing or original runs.
The [scoped accounting snapshot](coverage/summary-spell-effects-combined-20261125.md)
keeps earlier report hashes and source drift explicit. Only the profiler target,
its tool code and research/accounting differ from observed master; no renderer
body or default is changed by this batch.

Master subsequently added bounded idle yielding atc3c5ee76. The candidate was
repaired outside admission with master as first parent.
[Fresh current controls](spell-effects-20261125/c3-replay01.json) again pass the
profiler/configuration, codec/archive guards and64native Worlds on the retained
input. The same narrow validation boundary applies; idle-yield semantics remain
the incoming work's independent claim. Duplicate retrospective receipt annotations
were reviewed by preserving the whole master record and archiving the alternate;
the ledger now preserves master's complete prefix and appends exact spell tails.

The [current scoped accounting snapshot](coverage/summary-spell-effects-current-20261125.md) records current-c3 proof and all retained source drift.
