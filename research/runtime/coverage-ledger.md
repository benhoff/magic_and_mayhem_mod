# Reverse-Engineering Coverage Ledger

This file indexes the per-subsystem coverage ledgers so parallel tasks record
evidence, measured baselines, and remaining boundaries without colliding on a
single monolithic log.

Record new entries in the matching subsystem ledger below (newest first) rather
than appending to this index or the historical archive.

## Active Subsystem Ledgers

| Subsystem | Ledger | Scope |
| --- | --- | --- |
| Rendering & SceneSession | [ledger/rendering.md](ledger/rendering.md) | `SceneSession`, World/canvas/raster drawing, OpenGL/Qt presentation, picking |
| Creature AI & Combat | [ledger/ai.md](ledger/ai.md) | Creature AI, task selection, targeting, casting, combat behavior |
| Navigation & Pathfinding | [ledger/navigation.md](ledger/navigation.md) | Tile movement, ordinary Move search, regional corridors, crowd navigation |
| Native Simulation & Spells | [ledger/simulation.md](ledger/simulation.md) | Native simulation, spell dispatch/effects, campaign persistence, world state |
| Hosting, PE32 & Launcher | [ledger/hosting.md](ledger/hosting.md) | PE32 observation/hooks, Wine/X11 adapters, menu/resident hosting, input |
| Audio | [ledger/audio.md](ledger/audio.md) | PCM decoding, audio playback, sound effects, music |
| Tooling & Accounting | [ledger/tooling.md](ledger/tooling.md) | Coverage accounting, evidence storage, sharding, worktree/integration tooling |

## Historical Archive

All entries recorded before **2026-12-14** (43,275 lines, covering 2026-10 through
2026-12-13) are preserved verbatim in:

- [ledger/archive-2026-10-to-12.md](ledger/archive-2026-10-to-12.md)

## Related Accounting Contracts

- Sharded behavior register: [`research/runtime/coverage/register.json`](coverage/register.json)
  (manifest) and [`research/runtime/coverage/subsystems/`](coverage/subsystems/)
  (32 subsystem shards; read/write via `tools/coverage_register.py`).
- Review receipts: [`research/runtime/coverage/change-reviews.json`](coverage/change-reviews.json)
  (`receipt_index_mode: "directory"`) and [`research/runtime/coverage/review-receipts/`](coverage/review-receipts/).
- Binary-to-behavior accounting rules: [`research/runtime/coverage/README.md`](coverage/README.md).
