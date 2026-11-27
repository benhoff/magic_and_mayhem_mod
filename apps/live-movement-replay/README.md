# Captured World native tile planning

`mnm-live-movement-replay` runs the existing native tile search against a frozen
`MNMWLD01` capture from the No-CD game. It uses the position and ground profile
in the captured creature and takes an explicit movement destination. It keeps
the captured terrain and occupancy and uses wrapped XY neighbors. Goal tiles
receive the same occupancy check as other tiles. Each slice can consume 53
frontier entries, with up to 128 slices per invocation.

The adapter accepts canonical maps through 256×256×32 and currently admits
living, active Redcap or Crocodile ground profiles. A reached path reports the
ordered cells after the start and the cost under the captured step provider.
Blocked means the frontier exhausted for that capture. Pending means the
supplied slice limit was reached.

```sh
cmake -S apps/live-movement-replay -B working/build/live-movement-replay
cmake --build working/build/live-movement-replay -j4
ctest --test-dir working/build/live-movement-replay --output-on-failure
working/build/live-movement-replay/mnm-live-movement-replay WORLD.bin X Y Z
python3 -B tools/test-live-movement-capture.py \
  working/build/live-movement-replay/mnm-live-movement-replay
```

The retained replay uses four 100×100×25 original World captures collected
during an earlier Crocodile attack experiment. It supplies two adjacent
movement destinations and tests the four captured search goals under
ordinary occupancy checks. The result describes replay on captured geometry.
The original World continues to own live input, route publication and motion.

[Live integration sequence](../../docs/native-simulation-plan.md#ordinary-movement-replacement)

## Shadow an accepted ordinary Move

In an owned No-CD RTS session with resident World rendering and crowd control
disabled, enable `MNM_COMBAT_TRACE_ACTIVE=1`, `MNM_COMBAT_LIVE_ACTIVE=1`,
`MNM_COMBAT_LIVE_SLOT=<slot>` and `MNM_ORDINARY_MOVE_SHADOW=1`. Use a single
player-owned ground Redcap or Crocodile slot. The launcher creates
`ordinary-move-shadow.bin` in the session directory. The private capture
harness also accepts `--live-slot <slot> --ordinary-move`.

```sh
python3 tools/observe-live-move-shadow.py OWNED_SESSION/ordinary-move-shadow.bin \
  BUILD/mnm-live-movement-replay --seconds 120
```

The observer matches an ordinary player producer submission to the original
Move commit at `0x50fc67` or `0x50fc99`. It copies the accepted destination,
World, and actor after an original update. The host prints one bounded
53-entry planning result per admitted order and a retirement event when its
identity or order ends. The existing RTS S action commits a Move to the
actor's current cell. It retires a preceding result when the accepted
destination matches the actor's cell at the commit.

The versioned stream uses a 64-byte header and 64-byte little-endian record
headers. Capture records include a bounded, checksummed `MNMWLD01` payload
with the committed target. The outer key is World epoch, actor slot, observer
generation, and accepted order. A replacement, pending submission, actor
reset, World boundary, or closure retires that key. The original game
continues to execute its own routes. A one-slice `pending` result is an
incomplete diagnostic. Capture is capped at eight snapshots and 32 MiB
of payload. Sampling overhead and the original lower search caller at
`0x54b800` are outside this measurement.

## Compare the original search call

In the same owned session, set `MNM_ORDINARY_SEARCH=1` with the accepted Move
shadow enabled. The private capture harness exposes `--ordinary-search`.
This selects the three common search probes and requires exclusive ownership
of those sites. The launcher assigns the `ordinary-search.bin` output.

```sh
python3 tools/compare-ordinary-search.py OWNED_SESSION/ordinary-search.bin \
  OWNED_SESSION/combat-live.bin BUILD/mnm-live-movement-replay \
  --recovered BUILD/pathfinding/route-replay
```

Each completed record associates the selected player's accepted Move with the
original `0x54b800` entry, termination point, and return. It contains the actual
entry World and search budget, original stop and best cell, and all 524 bytes of
returned route scratch. The observer admits initialized calls with a requested
goal matching the accepted destination. It admits the return PCs `0x5131b8` and
`0x512852`, and caps capture at four complete calls. The private live comparison
observed the cached `0x5131b8` return.

The tile planner uses the captured actor, terrain, occupancy, and endpoint
with its conservative ground policy. The optional recovered replay uses the
original request arguments and budget. The report shows the original budget
debit, native frontier counts, path steps, and recovered route scratch
agreement. These counters describe search work. Stopwatch and frame cadence
measurements require a separate run. A budget-exhausted original prefix
describes that call's partial progress.

## Deliver a complete route in the original campaign

For an owned resident No-CD RTS session with crowd navigation, crowd yield and
combat approach disabled, set `MNM_COMBAT_TRACE_ACTIVE=1`,
`MNM_COMBAT_LIVE_ACTIVE=1`, `MNM_COMBAT_LIVE_SLOT=5` and
`MNM_ORDINARY_ROUTE=1`. The private capture harness accepts
`--live-slot 5 --ordinary-route`. The launcher stages and supervises
`mnm-ordinary-route-worker` alongside the game. Use an eligible player-owned
Crocodile and a normal right-click Move. Leave the Move shadow and lower-search
diagnostics off for this session.

This mode admits initialized mode-1 calls from the cached Move wrapper at
`0x5131b3`. It sends the current World and caller budget to the native
recovered search. A complete result can contain up to 16 waypoints and must
leave positive budget. The hook rechecks the accepted order, actor, World bytes
and call arguments before publishing route scratch. The original game debits
the search budget, copies the route to the actor and updates its markers.
Unsupported calls and declined or late replies continue through the original
search. Each accepted order can submit one request, with eight requests per
session and a 32 ms reply deadline.

The launcher writes `ordinary-route-events.bin` and the single-slot channel
`ordinary-route.bin` to the session directory. Retain each acknowledged
channel reply before the next request replaces it. The trace verifier uses
those replies, `combat-live.bin` and the recovered `route-replay` tool to
check the accepted order, all 524 route bytes, stock budget debits, route
markers, actor movement and a subsequent original-search fallback.

## Observe a cached search across gameplay ticks

Enable the original search comparison profile and add
`MNM_ORDINARY_CONTINUATION=1`. The private capture harness accepts
`--ordinary-move --ordinary-search --ordinary-continuation --live-slot 5`.
The two route delivery modes require separate sessions.

```sh
python3 tools/observe-ordinary-continuation.py \
  OWNED_SESSION/ordinary-search.bin OWNED_SESSION/combat-live.bin \
  OWNED_SESSION/ordinary-move-shadow.bin BUILD/pathfinding/route-replay
```

The observer accepts up to 16 completed cached calls and 56 MiB of packets.
It follows the original zero initialization flag back to the preceding
exhausted call for the same actor generation, order, start, goal and World.
Each native slice uses the newly recorded World and the budget supplied by
the original caller. One owned reconstruction process preserves the queue
and node records across the paired calls. It checks all 524 route bytes,
budget, stop, flag and best node fields against the original. The observer
retires pending results on the original Move and World fences. For an
acquisition with a search footer, `--compare-only` repeats the comparisons
from the retained files. Add `--allow-sealed-prefix` for a stopped capture
whose complete packets end at EOF before the footer.

The continuation observer produces diagnostic results. The original search
owns gameplay continuation and route publication in this mode.

## Deliver a resumed route in the original campaign

Add `MNM_ORDINARY_ROUTE_RESUME=1` to the opt-in route delivery profile.
The v2 channel retains the native search queue for the same accepted order.
After a budget stop, the original search runs with its own queue. The
adapter checks its cache key, budget debit, best fields and all 524 route
bytes before authorizing the next native slice. The next slice must belong
to a later World tick under the same actor generation, submission, start,
goal and map. The original route scratch must still match the verified
cache. A complete resumed route returns through the stock caller, which
debits the new slice and copies the result to the creature.

The private harness accepts `--ordinary-resumed-route`. Its separate
`--ordinary-budget-fixture` option replaces the World budget instruction's
53 with 5 in the staged executable after checking the expected bytes. This
makes the saved reachable Move span two ticks. Leave that fixture off for
ordinary campaign play. The versioned observer writes `MNMORD02` records
and accepts up to 24 worker requests with the existing 32 ms reply deadline.
Retain acknowledged channel replies before the next request overwrites them.

```sh
python3 tools/verify-ordinary-resumed-delivery.py \
  OWNED_SESSION/ordinary-route-events.bin OWNED_SESSION/combat-live.bin \
  BUILD/pathfinding/route-replay --replies ticket-1.bin ticket-2.bin
```

For a stock-budget run, leave `--ordinary-budget-fixture` unset. The
stock-budget verifier checks the staged scheduler instruction, follows a
resumed route through the first waypoint and arrival, and replays declined
continuations through the original fallback. A busy World can leave fewer
than 53 expansions for the selected creature's first slice.

```sh
python3 tools/verify-ordinary-stock-budget.py OWNED_SESSION \
  BUILD/pathfinding/route-replay --replies ticket-*.bin --baseline ORIGINAL_SESSION
```

### Test automatic ordinary routing

`MNM_ORDINARY_ROUTE=auto` selects the production candidate in the resident
No-CD campaign with RTS controls. `MNM_ORDINARY_ROUTE=0` selects the
original pathfinder. The v3 channel identifies the creature by the
accepted player submission, World epoch, actor generation and order.
The guarded caller can offer one search slice per World tick. Distant
targets, unsupported actors and other callers keep their original search.

The worker admits a complete route only after the original identity and
the captured World bytes still match. Automatic requests carry a wrapped
41-by-41 cell window through all 25 layers. Any search that needs a cell
outside the window returns to the original pathfinder. Partial slices require the original
search to confirm its continuation cache. Startup refusal, a stale or
missing reply, and a missed five-millisecond deadline use the original
search. Two consecutive misses retire the worker from gameplay for the
session. The channel records capture, wait, validation, compute and copy
counters without writing per-request World or movement logs in this mode.

The second-save selection-controls comparison uses
`tools/ordinary-selection-controller.py` with
`tools/test-crowd-navigation-live.py`. Use the exact save and host recorded
in the matched report, then pass `--controls-mode selection --arm yield
--hold-completed-move` with `--ordinary-route-arm candidate` or
`--ordinary-route-arm original`. The private controller checks the
original picker before each Move and records creature positions and
World cadence. The report includes the handoff counters for each leg.
[Matched selection-control observations](../../research/runtime/ordinary-selection-route-20261127.json)
The follow-up measures startup page preparation and the wide byte copy
with the same save, and records the native deliveries and fallback.
[Snapshot copy benchmark and matched campaign](../../research/runtime/ordinary-route-latency-20261127.json)
