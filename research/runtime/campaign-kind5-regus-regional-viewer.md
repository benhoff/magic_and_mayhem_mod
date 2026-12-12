# Greenhenge kind 5 regional endpoint lookup

CelticScript2 event 8 sends Regus from his committed World position to
the installed EVT marker `CP1 Unicorn2`. On the first qualifying visit,
the native viewer resolves both coordinates using the recovered regional
lookup. It searches the retained graph before issuing the Move.

## Original inputs and native binding

In the pinned No-CD executable, the kind 5 evaluator reads the actor's
cached navigation region at `0x440d25` and tests the destination terrain
via `0x4f4900` at `0x440dc5`. The call at `0x440eb4` resolves the
destination with `0x53d7d0` and zero directional hints. The native
preview derives the start from Regus's current position because it owns
the committed World position and does not run the original region-cache
scheduler. The destination comes from the EVT marker, transformed into
the assembled map coordinates during preparation.

The existing `AI.regional-navigation` coverage record owns the original
lookup and index mappings for this build.

The graph observer read the allocation count at manager offset `+4`.
Lookup and its X index helper `0x53e520` use the active count at
offset `+8`. The retained allocation has 342 populated nodes followed
by 1,003 empty records. Preparation keeps the populated prefix, including
its captured order, node IDs and edges. The `MNMREGUS3` planner input
carries the marker and graph without resolved endpoint IDs.

The lookup uses the full captured 80×80×23 terrain with actor occupancy
cleared. The native callbacks supply terrain legality, creature line tests
and a fresh bounded tile probe to the recovered endpoint selector. The
movement crop remains byte-identical, so its checkpoint identity and
active-route encoding are unchanged.

## Verified coverage

Regus at (13, 29, 7) resolves to region 62. The marker at (23, 29, 6)
resolves to 115. The native planner selects [62, 89, 115] at cost 172
in both the normal and delayed trigger runs. The normal run saves at
tick 33 and cold-loads into 42 matching frames through one arrival at
tick 74. The delayed run arrives at tick 79. Cold Load issues zero Moves,
and the legacy checkpoint remains readable.

This check reuses the retained original graph, terrain and movement
trace. Native construction and maintenance of the Greenhenge graph,
the shared region cache and PE32 replacement remain outside this scope.

[Launch instructions](../../apps/scene-session/README.md#native-greenhenge-campaign-checkpoint)

[Window replay evidence](native-campaign-regus-regional-combined-20261212.json)
