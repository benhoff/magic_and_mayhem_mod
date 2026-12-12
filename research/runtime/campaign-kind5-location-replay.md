# Forest of Pain kind 5 location replay

In a New Game on Apprentice difficulty, the original No-CD game deployed
Camulos at the Place of Power. The shipped `CelticScript1.CFG` event 15
uses `CommandCharacter = Camulos` and `DestinationLocation = CF54 PoP`.
The original binds actor slot 3, owner 1, species 24 to event-table index
14. It resolves the named location to the world cell (43, 27, 5) on the
80 by 80 map. The selected actor was already there.

| Observed at World tick 501 | No-CD code site | Result |
| --- | --- | --- |
| Resolve target in the kind 5 candidate helper | `0x440d0b` | Actor 3, target (43, 27, 5) |
| Publish candidate | `0x441525` | Route cost 0, candidate duration 75 |
| Install saved winner | `0x4416cf` | Same actor and target, event state 1 |
| Complete the interaction | `0x564d60` | Event state 0, repeats -1, remaining post-delay 100 |

The native C++17 replay feeds the observed actor and resolved world cell
to the recovered general queue. The portable regional search computes
the zero-cost route on a one-region graph. The native queue selects
kind 5, sends the movement request to the same actor and destination,
and returns the repeatable record to the observed rearmed state. A zero
initial count grant pauses the native queue before publication. A new
process restores the pending checkpoint and reproduces the uninterrupted
result. The checkpoint is specific to this replay harness.

The original location resolver provided the world coordinates. Region
topology, script loading, movement between cells, the application World
snapshot and live planner replacement remain outside this comparison.

[Original observation](original-campaign-kind5-20261211.json) ·
[Portable comparison](native-campaign-kind5-20261211.json) ·
[Original trace](native-campaign-kind5-20261211-trace.bin)

## Reproduce

Stage the observer in a disposable copy with
`tools/prepare-kind5-campaign-observer.py --original-root MAIN --output WORK`.
Use the staged executable in an owned game session. Set
`MNM_KIND5_TRACE` to a fresh writable Windows path. The observer checks
all four entry byte sequences before installing the hooks and writes
at most 512 rows. It forwards the original candidate, installation and
completion code. The raw rows contain slot and table indices without
process addresses.

Launch the original game on a private display with an owned Wine prefix.
Choose New Game, Apprentice and Enter Region. Dismiss the opening Hermes
cards and let the original run until the trace shows the completed Camulos
command. Use the closed trace with the portable runner. Both the staging
tool and the replay runner check the original-media manifest before and
after their work.

```sh
python3 -B tools/test-kind5-campaign-replay.py --original-root MAIN \
  --trace working/capture/events.bin --output working/kind5-replay \
  --report research/runtime/kind5-replay-fresh.json
```
