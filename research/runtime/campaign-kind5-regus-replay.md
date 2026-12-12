# Greenhenge kind 5 command replay

In the original No-CD Apprentice campaign, Celtic script 2 event 8 sends
Regus to `CP1 Unicorn2` when Cornelius enters `CP1 Unicorn Trigger`. The
observer recorded selection and installation at World tick 2. Regus started
at (13, 29, 7), the original candidate reported regional cost 172 and
duration 141, and the original executor finished at (23, 29, 6) on tick 74.
The one-shot interaction entered state 2 with no repeats or remaining delay.

The disposable fixture loads the shipped Greenhenge region recipe and
unmodified script through the New Game region 1 slot. It relocates
Cornelius's starting placement to the shipped `CP1 Mana Sprite` cell inside
the trigger. Regus, his command, and the Greenhenge terrain retain their
shipped inputs. Normal menu and dialogue clicks advance the fixture. This
setup bypasses the Forest-to-Greenhenge campaign transition.

## Original observations

The No-CD observer reuses the guarded goal, candidate, installation and
completion sites documented in [the Forest replay](campaign-kind5-location-replay.md).
The optional graph capture at `0x440f7f` records the two region indices,
the movement profile used by the search, and all 1,345 region centers and
ordered connections. The execution entry at `0x441770` records the actor's
position, queued destination, action and motion for ticks 2 through 74.
Completion at `0x564d60` joins the installed event and actor slot. Trace
version 2 adds the execution observations and retains the version 1 row
width. The separate graph stream contains indices and values.

The first moving run reached tick 74, but reading the reused search stack
produced an invalid graph profile. The accepted recapture reads the active
actor profile and includes the graph and complete movement trace from the
same run. The observed profile is height 3, width class 2, special flag 0
and movement kind 1.

## Portable comparison

The C++17 harness supplies the observed actor binding, goal and endpoint
regions to the portable general queue. It searches the captured graph,
recomputes cost 172 on the route 62 → 89 → 115, and matches the original
duration 141. The installed task issues one move to the original
destination. For each tick, the harness checks that order and passes the
original actor pose, action and motion into the portable executor. The
executor stays active through tick 73 and produces state 2 on arrival at
tick 74.

The harness limits the first regional probe to two expansion attempts.
The search commits its first expansion, leaves the next one queued, and
yields. A test checkpoint retains the scan cursor, consumed budget, seven
frontier entries and nine regional records. A separate process restores
the checkpoint and matches the uninterrupted route, order and final event
state. This is a test checkpoint format. The captured actor poses supply
the movement backend, and the replay supplies resolved map and script
inputs. Native World movement, campaign Save/Load and live planner
replacement remain open.

## Reproduction

Build a fresh disposable observer installation with
`tools/prepare-kind5-campaign-observer.py`, then run
`python3 tools/stage-kind5-greenhenge.py <disposable-game> --near-trigger`.
Use the observed copy with `tools/run-game.sh`, a private display and
Wine prefix, `MNM_KIND5_TRACE` and `MNM_KIND5_GRAPH` set to fresh
Wine-visible paths, and `MNM_KIND5_WATCH=Regus`. Choose New Game,
Apprentice and Enter Region. Dismiss Hermes's opening cards and mana sprite
dialogue, then close once Regus has arrived.

The native comparison accepts the retained trace and graph through their
SQLite references. Run this from the checked source with fresh output paths
and a prepared No-CD installation under the original root.

```sh
python3 tools/test-kind5-campaign-replay.py --original-root . \
  --trace research/runtime/native-campaign-regus-20261211-trace.bin \
  --graph research/runtime/native-campaign-regus-20261211-graph.bin \
  --output working/regus-replay --report working/regus-replay/result.json
```

[Original observation](original-campaign-regus-20261211.json) ·
[Portable comparison](native-campaign-regus-20261211.json)
