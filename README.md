# Magic & Mayhem reverse engineering and native modernization

A reproducible reverse-engineering and modding toolkit for Magic & Mayhem
(1998), with an incremental native port of selected engine systems. The campaign
host combines Qt/OpenGL presentation with the original PE32 game through Wine
and isolated adapters. Native sandboxes and labs exercise bounded simulation
and recovered contracts separately.

Implementation, original comparison, integration, and live replacement are
separate milestones. Use the [coverage ledger](research/runtime/coverage-ledger.md)
for demonstrated scope and remaining boundaries. Commander orders, veterancy,
and mana economy enhancements remain longer-term gameplay objectives.

## Start here

| Task | Entry point |
| --- | --- |
| Common local commands (run, test, hooks, worktrees) | `make help` (root [Makefile](Makefile)) |
| Understand responsibilities and dependencies | [Project architecture](docs/architecture.md) |
| Contribute code or research | [Contributor rules](AGENTS.md) and [coverage accounting workflow](research/runtime/coverage/README.md) |
| Play with our native renderer | `./run-x86.sh` or `./run-native.sh`; see [native player launch](docs/native-player-launch.md) |
| Use group destination spreading, idle yielding and completed-Move holds | Enabled by `./run-native.sh`. [Crowd navigation controls and scope](research/runtime/crowd-navigation.md) |
| Repeat the same moving renderer workload | `./tools/render-replay.py`; see [recording and offline replay](docs/render-replay.md) |
| Launch the prepared original game | `./tools/run-game.sh`; see its `--help` for launch, check, and smoke modes |
| Use the native Qt host | [Qt shell guide](apps/qt-shell/README.md), starting with `./tools/run-qt-shell.sh` |
| Explore progress and remaining work | [Coverage atlas](apps/coverage-ui/README.md), launched with `python3 tools/serve-coverage-ui.py` |
| Find checks and experiment protocols | [Test guide](tests/README.md) and the relevant component README |
| Understand rendering takeover scope | [Live drawing replacement plan](docs/live-drawing-replacement.md) |
| Plan native single-player engine completion | [Simulation scope, gaps and delivery stages](docs/native-simulation-plan.md) |

For an unprepared checkout, inspect `./tools/prepare-working.sh --help` and follow
the storage rules below before creating an installation. The root
`run-x86.sh` now defaults to strict native graphics, with a dedicated persistent
Wine prefix for the original simulation. Use `./run-x86.sh --original-renderer`
for the original renderer. `run-asahi.sh` retains its host-specific setup/launch
workflow. Their `--help` describes requirements and options.

## Directory map

| Location | Responsibility and guide |
| --- | --- |
| `apps/` | Application entry points, presentation, controllers, and diagnostic harnesses; see the application guides below |
| `game/` | [Native simulation and checkpoint ownership](game/README.md), including bounded movement and combat services |
| `assets/` | [Read-only native asset access and format loaders](assets/README.md); [resource identities](assets/resources/README.md) |
| `audio/` | [Native PCM storage, mixing, playback, and audio bridges](audio/README.md) |
| `renderer/` | [Native OpenGL surface operations and replay](renderer/README.md); [shared scene rendering](renderer/scenes/README.md) |
| `protocols/` | [Versioned wire contracts, schemas, and generated bindings](protocols/README.md) |
| `compat/legacy/` | [Host-side original scene adapters and replay](compat/legacy/README.md) |
| `runtime/` | Code injected into the original PE32 process: observation hooks and bounded adapters; [render hooks](runtime/render/README.md) and [pathfinding shadow capture](runtime/shadow/README.md) |
| `reconstruction/` | Build-specific recovered algorithms, separate from native policies; local guides for [pathfinding](reconstruction/pathfinding/README.md), [motion](reconstruction/motion/README.md), [animation](reconstruction/animation/README.md), [creature AI](reconstruction/creature-ai/README.md), [audio](reconstruction/audio/README.md), and [rendering](reconstruction/rendering/README.md) |
| `tools/` | [Curated active tool index](tools/README.md) (preparation, launch, worktrees, coverage, validation); place new one-off scripts in [tools/campaigns/](tools/campaigns/README.md) |
| `tests/` | [Automated checks, independent references, fixtures, and manual protocols](tests/README.md); experiment runners also live under `tools/` |
| `research/formats/` | [On-disk structures and wire-format research](research/formats/README.md) |
| `research/runtime/` | [Runtime findings, original addresses, evidence, and confidence](research/runtime/README.md) |
| `research/runtime/coverage/` | [Behavior register, source census, exact reviews, and preserved accounting history](research/runtime/coverage/README.md) |
| `docs/` | Architecture, rendering replacement, [integration workflow](docs/integration-workflow.md), and [evidence retention](docs/evidence-retention.md) |
| `patches/` | [Patch specifications and release metadata](patches/README.md) |
| `original/` | Immutable source media and supplied binaries; read-only input |
| `working/` | Generated installations, builds, captures, worktrees, and retained experiment outputs; ignored by Git |

## Native applications and labs

| Application | Purpose and build guide |
| --- | --- |
| [Skirmish](apps/skirmish/README.md) | Playable native arena with authored rules and a recovered ordinary-health backend; no Wine or original assets required |
| [Melee lab](apps/melee-lab/README.md) | Two-creature ordinary melee and checkpoint continuation using an installed profile |
| [Creature lab](apps/creature-lab/README.md) | Bounded targeting, footprint reach, melee, stun, and encounter continuation |
| [World scene](apps/world-scene/README.md) | Diagnostic terrain/creature presentation and native movement controls |
| [Terrain preview](apps/terrain-preview/README.md) | Terrain, region, and lighting diagnostics |
| [Sprite scene](apps/sprite-scene/README.md) | Sprite queue and scene diagnostics |
| Drawing session | Legacy drawing observer and presentation diagnostics; [CMake entry point](apps/drawing-session/CMakeLists.txt) |
| World and [combat sandboxes](apps/combat-sandbox/README.md) | Headless ownership, movement, combat, and checkpoint harnesses, currently built through [game/](game/README.md) |

Build native components from the repository root using [CMakeLists.txt](CMakeLists.txt)
and [CMakePresets.json](CMakePresets.json) (e.g., `cmake --preset game`,
`native-core`, `qt-shell`, or `skirmish`, or `make build PRESET=game` /
`make test-native PRESET=game`), or directly from any component's CMake source
directory. Build outputs go under ignored `working/build/<preset>`. Keep native
host builds separate from injected PE32 build tooling, and use the storage guard
for large builds and experiments.

## Original inputs and working storage

Read [AGENTS.md](AGENTS.md) before changing the repository. Never modify
`original/`; verify its manifest before and after experiments that consume it:

```sh
./tools/original-manifest.sh verify
```

Supporting evidence is kept through observed integration plus 14 days under the
[finite retention policy](docs/evidence-retention.md); pending integration does
not expire by age. Respect the machine's configured free-space floor
(`working/storage-policy-local.json` when present, falling back to
`tools/working-retention.json`), and run large builds or storage-producing
experiments through:

```sh
python3 tools/working-retention.py run --reserve-gib <estimated-output> -- <command>
```

See [evidence retention](docs/evidence-retention.md),
[storage consolidation](docs/storage-consolidation.md), and
[working retention](docs/working-retention.md) for inventory, worktree closeout,
protected inputs, and optional archive restoration. Cleanup requires ownership
and pin review; generated output can still be referenced evidence.

For changed code, tests, research, or coverage metadata, follow the
[coverage accounting workflow](research/runtime/coverage/README.md), including
the scoped check and staged pre-commit gate. Preserve historical evidence and its
recorded hashes; directory or documentation changes do not establish new behavior
validation.

## Evidence storage

Git stores small SQLite evidence references and a SHA-256-pinned archive
manifest. Routine source clones and local checks use targeted locally verified
payloads and do not need to fetch the entire archive corpus; run
`python3 tools/evidence-store.py fetch --verify` when performing a full-corpus
audit. The audit, coverage UI and research readers resolve original report bytes
directly from SQLite, without expanding thousands of JSON files. Export an
individual report with
`python3 tools/evidence-store.py export <research-path> --output <new-file>`.
Configuration, schemas, fixtures and editable registers remain JSON. Original
report bytes and source fingerprints remain unchanged. See
[the storage workflow](research/runtime/coverage/README.md#sqlite-evidence-and-automated-bookkeeping).
