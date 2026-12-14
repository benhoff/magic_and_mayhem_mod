# Magic & Mayhem (1998) — Native Modernization & Reverse-Engineering Toolkit

Play the 1998 PC classic **Magic & Mayhem** on modern Linux (`x86_64` and `aarch64` / Apple Silicon) with a native Qt/OpenGL renderer, quality-of-life RTS controls, and an incrementally rebuilt open-source engine.

> **Project status:** Today's playable campaign runs the original 1998 Windows simulation under Wine while replacing presentation with our native Qt/OpenGL host and isolated adapters. A standalone, asset-free **Skirmish** arena and native simulation libraries are already playable and testable without Wine or original files. Full native engine replacement, commander orders, creature veterancy, and mana economy enhancements are ongoing milestones—see the [coverage ledger](research/runtime/coverage-ledger.md) for verified scope and remaining boundaries.

## What works today

| Mode | What you get | Original game required? |
| --- | --- | --- |
| **Native-renderer campaign** (`./run-native.sh` / `./run-x86.sh`) | Play the original campaign on Linux `x86_64` and `aarch64` through our native Qt/OpenGL viewport with Ctrl-click/double-click unit selection, group destination spreading, idle yielding, completed-Move holds, an idle creature finder (**F2**), hover creature titles, and optional native CD music. Wine still runs the original PE32 simulation; full-game rendering equivalence remains in progress. | Yes |
| **Original renderer** (`./run-x86.sh --original-renderer` / `./tools/run-game.sh`) | Launch the prepared 1998 No-CD executable directly through Wine (and `gamescope` by default). | Yes |
| **Native Skirmish arena** (`make build PRESET=skirmish`) | A small, playable native Qt arena with authored rules and a recovered ordinary-health backend—great for trying the native stack immediately. | **No** |
| **Headless simulation & tests** (`make build PRESET=game`) | Native C++17 simulation, combat, campaign, and checkpoint harnesses with zero Qt or Wine dependencies. | **No** |
| **Coverage Atlas** (`make coverage-ui`) | Local web dashboard (`http://127.0.0.1:8786`) exploring every reverse-engineered subsystem, verified behavior, and open gap. | **No** |

---

## Option A: Try it in 2 minutes (no game files required)

If you want to explore the project or build native C++/Qt code before tracking down the 1998 game files:

### 1. Play the native Skirmish arena
Requires CMake ≥ 3.21, a C++17 compiler, `make`, and Qt ≥ 6.8 (Widgets):

```sh
make build PRESET=skirmish
./working/build/skirmish/mnm-skirmish
```

See the [Skirmish guide](apps/skirmish/README.md) for controls, the two-duel native campaign (`--campaign`), and CLI checkpoints.

### 2. Run the headless native simulation tests (no Qt required)

```sh
make build PRESET=game
make test-native PRESET=game
```

### 3. Browse the interactive reverse-engineering Coverage Atlas (Python 3 only)

```sh
make coverage-ui
# Open http://127.0.0.1:8786 in your browser
```

---

## Option B: Play *Magic & Mayhem* (1998) on Linux

### Step 1 — Prerequisites

Supported hosts are **Linux `x86_64`** and **Linux `aarch64`** (including **Fedora Asahi Remix** on Apple Silicon).

* **Native host & Qt shell:** CMake ≥ 3.21, C++17 compiler (`clang++` or `g++`), `make`, Python 3, **Qt ≥ 6.8** development packages (`Widgets`, `OpenGL`, `Multimedia`), XCB headers, `libzstd` ≥ 1.4 development headers, and an OpenGL driver.
* **Injected PE32 adapters:** `clang`, `lld-link`, `llvm-dlltool`, and `llvm-readobj` (LLVM/Clang toolchain).
* **Media extraction & Wine runtime:** `unshield` (to extract InstallShield `data1.cab`), `7z`, `Xvfb`, and 32-bit **Wine** (`wine`, `wineboot`, `wineserver`). Add `gamescope` if you also want the default original-renderer launcher (`./tools/run-game.sh`).
* **Fedora Asahi Remix (`aarch64`):** Run `./run-asahi.sh --setup-only` to check/install `gamescope`, `unshield`, `fex-emu`, `muvm`, and ARM64EC Wine (`lacamar/wine-arm64ec` COPR) interactively.

### Step 2 — Get the original game and place it in `original/`

Copyrighted game assets and binaries are **not** included in this repository (`original/` is ignored by Git and treated as read-only input).

You can download *Magic & Mayhem* (1998) from:
* **My Abandonware:** <https://www.myabandonware.com/game/magic-mayhem-a4k> (or use your own 1998 retail CD).

Because our native renderer hooks target a specific PE32 build, you need:
1. The 1998 CD contents (either an `.iso` image, an extracted CD folder containing `data1.cab`, `Realms/`, `FMV/`, and `DirectX6/Win95/Dx6eng.exe`, or an existing Windows install), and
2. The pinned No-CD `Chaos.exe` and `CDROMDrive.cfg`:

```sh
sha256sum /path/to/Arcane_Nocd/Chaos.exe
# Expected:
# 40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168
```

You can either place them under `original/`:

```text
original/
├── MagicMayhem_CD/           # Extracted CD contents
└── Arcane_Nocd/
    ├── Chaos.exe             # Pinned No-CD executable
    └── CDROMDrive.cfg
```

…or keep them anywhere on disk and pass their paths directly in Step 3 (`--from-iso`, `--cd-dir`, `--nocd-dir`, or `--from-installed`).

### Step 3 — Prepare the working installation

For end users (validates only the required game files and `Chaos.exe` / `Dx6eng.exe` hashes, without requiring a full 2,927-file `research/original-files.tsv` match):

```sh
# If you placed MagicMayhem_CD/ and Arcane_Nocd/ under original/:
./tools/prepare-working.sh --player

# Or directly from an ISO image and a No-CD directory anywhere on disk:
./tools/prepare-working.sh --from-iso /path/to/MagicMayhem.iso --nocd-dir /path/to/Arcane_Nocd

# Or from an already-installed game directory:
./tools/prepare-working.sh --player --from-installed /path/to/installed-game --nocd-dir /path/to/Arcane_Nocd
```

This extracts `working/game-clean` and `working/game-nocd` under ignored `working/` without ever modifying `original/` (contributors running full reverse-engineering manifest checks can omit `--player`).

### Step 4 — Launch and play

On **Linux `x86_64` or `aarch64`** (native Qt/OpenGL renderer + Wine simulation):

```sh
./run-native.sh
```

On `x86_64`, `./run-x86.sh` is an equivalent wrapper for `./run-native.sh`. If no prepared CD-audio track catalog is present at `working/assets/native-cd-audio-20261012`, `./run-native.sh` automatically launches with `--no-native-music` and prints a short notice.

To launch with the **original renderer** instead:

```sh
./run-x86.sh --original-renderer          # x86_64 (Wine + gamescope)
./tools/run-game.sh                       # direct launcher (see --help for windowed/scaling options)
./run-asahi.sh                            # Fedora Asahi Remix helper (original renderer)
```

On the first `./run-native.sh` launch, the script automatically creates a dedicated Wine prefix under `working/native-player/wineprefix`, builds `mnm-qt-shell` and the injected adapters, and enters the game automatically.

#### Useful controls and launch options

* **Modern unit selection (enabled by default):** `Ctrl`-click adds/removes units; double-click selects all visible units of the same type. Set `MNM_RTS_CONTROLS=0` for original selection, or `MNM_RTS_CONTROLS=1` for the wider [RTS shortcut pack](research/runtime/rts-controls.md).
* **Crowd navigation (enabled by default):** Group destination spreading, idle yielding, and completed-Move holds ([controls and scope](research/runtime/crowd-navigation.md); disable holds with `MNM_CROWD_HOLD_MOVE=0`).
* **Idle creature finder:** Click **Idle: N (F2)** or press **F2** to cycle through idle summons.
* **Enemy creature titles:** Hover over a creature for ~1 second (toggle under **Preferences → Show creature titles**).
* **Skip intro movies:** `./run-native.sh -- --skip-movies --no-native-music`.
* **Scene renderer profile:** Little-endian Linux launches default to `SceneSession` with full PE32 draw/producer bypass (`--scene-session auto`). Use `--scene-session off` (or `MNM_SCENE_SESSION=off`) for the legacy resident path, or `--scene-session draw-bypass` / `host` for diagnostics.
* **Manual shell launch:** Set `MNM_AUTO_LAUNCH=0` to open the Qt shell without auto-starting the game.
* **Fullscreen:** Press **F9** or use the toolbar **Fullscreen** button.
* **Performance & bug diagnostics:** Press **Ctrl+Shift+P** to inspect recorded performance episodes or **Ctrl+Shift+M** to mark an incident ([performance incidents](docs/performance-incidents.md); disable with `MNM_PERFORMANCE_RECORDING=0`).

See [docs/native-player-launch.md](docs/native-player-launch.md) and [apps/qt-shell/README.md](apps/qt-shell/README.md) for the full list of environment variables, ARM64 independent World delivery options, and diagnostic flags.

---

## Common commands

Run `make help` (root [Makefile](Makefile)) to see all local shortcuts:

| Task | Command / Entry point |
| --- | --- |
| Build a native CMake preset | `make build PRESET=game` (`game`, `native-core`, `qt-shell`, `skirmish`, … in [CMakePresets.json](CMakePresets.json)) |
| Run native CTest suite | `make test-native PRESET=game` |
| Launch native-renderer game | `make run` (`./run-native.sh`) |
| Launch original-renderer game | `make run-original` (`./tools/run-game.sh`) |
| Launch native Qt host directly | `make qt-shell` (`./tools/run-qt-shell.sh`) |
| Browse Coverage Atlas | `make coverage-ui` (`python3 tools/serve-coverage-ui.py`) |
| Replay a recorded renderer workload | `./tools/render-replay.py` ([recording and offline replay](docs/render-replay.md)) |
| Verify `original/` immutability | `make verify-originals` (`./tools/original-manifest.sh verify`) |

---

## Native applications and labs

All native C++ components can be built from the repository root with [CMakeLists.txt](CMakeLists.txt) and [CMakePresets.json](CMakePresets.json) into ignored `working/build/<preset>`:

| Application | Purpose and guide |
| --- | --- |
| [Skirmish](apps/skirmish/README.md) | Playable native arena with authored rules and a recovered ordinary-health backend; **no Wine or original assets required** |
| [Qt shell](apps/qt-shell/README.md) | Native Qt/OpenGL host for live game sessions, menus, audio, and capture/replay diagnostics |
| [Coverage atlas](apps/coverage-ui/README.md) | Local web UI inspecting reverse-engineering coverage, evidence, and remaining gaps |
| [Melee lab](apps/melee-lab/README.md) | Two-creature ordinary melee and checkpoint continuation using an installed profile |
| [Creature lab](apps/creature-lab/README.md) | Bounded targeting, footprint reach, melee, stun, and encounter continuation |
| [World scene](apps/world-scene/README.md) | Diagnostic terrain/creature presentation and native movement controls |
| [Terrain preview](apps/terrain-preview/README.md) | Terrain, region, and lighting diagnostics |
| [Sprite scene](apps/sprite-scene/README.md) | Sprite queue and scene diagnostics |
| Drawing session | Legacy drawing observer and presentation diagnostics ([CMake entry point](apps/drawing-session/CMakeLists.txt)) |
| World & [combat sandboxes](apps/combat-sandbox/README.md) | Headless ownership, movement, combat, and checkpoint harnesses built through [game/](game/README.md) |

---

## Repository map

| Location | Responsibility and guide |
| --- | --- |
| `apps/` | Application entry points, Qt presentation, controllers, and diagnostic harnesses |
| `game/` | [Native simulation and checkpoint ownership](game/README.md), including bounded movement and combat services |
| `assets/` | [Read-only native asset access and format loaders](assets/README.md); [resource identities](assets/resources/README.md) |
| `audio/` | [Native PCM storage, mixing, playback, and audio bridges](audio/README.md) |
| `renderer/` | [Native OpenGL surface operations and replay](renderer/README.md); [shared scene rendering](renderer/scenes/README.md) |
| `protocols/` | [Versioned wire contracts, schemas, and generated bindings](protocols/README.md) |
| `compat/legacy/` | [Host-side original scene adapters and replay](compat/legacy/README.md) |
| `runtime/` | Freestanding PE32 DLLs injected into the original process: [render hooks](runtime/render/README.md) and [pathfinding shadow capture](runtime/shadow/README.md) |
| `reconstruction/` | Build-specific recovered algorithms: [pathfinding](reconstruction/pathfinding/README.md), [motion](reconstruction/motion/README.md), [animation](reconstruction/animation/README.md), [creature AI](reconstruction/creature-ai/README.md), [audio](reconstruction/audio/README.md), and [rendering](reconstruction/rendering/README.md) |
| `tools/` | [Curated active tool index](tools/README.md) (preparation, launch, worktrees, coverage, validation); one-off scripts go in [tools/campaigns/](tools/campaigns/README.md) |
| `tests/` | [Automated checks, independent references, fixtures, and manual protocols](tests/README.md) |
| `research/formats/` | [On-disk structures and wire-format research](research/formats/README.md) |
| `research/runtime/` | [Runtime findings, original addresses, evidence, and confidence](research/runtime/README.md) |
| `research/runtime/coverage/` | [Behavior register, source census, exact reviews, and preserved accounting history](research/runtime/coverage/README.md) |
| `docs/` | [Project architecture](docs/architecture.md), [live drawing replacement plan](docs/live-drawing-replacement.md), [native simulation plan](docs/native-simulation-plan.md), [integration workflow](docs/integration-workflow.md), and [evidence retention](docs/evidence-retention.md) |
| `patches/` | [Patch specifications and release metadata](patches/README.md) |
| `original/` | Immutable user-supplied game media and binaries; ignored by Git, read-only input |
| `working/` | Generated installations, builds, captures, worktrees, and retained experiment outputs; ignored by Git |

---

## Contributing

Contributions are welcome across playtesting, bug reports, native C++/Qt development, documentation, and reverse engineering:

* **Players & testers:** Try `./run-native.sh` on your Linux setup and report visual, audio, or control bugs (use `./tools/render-replay.py` or **Ctrl+Shift+M** to capture reproducible traces).
* **C++ / Qt developers:** Work on `apps/skirmish/`, `apps/qt-shell/`, `game/`, `renderer/`, or `audio/`—much of the native codebase builds and tests without Wine or original media.
* **Reverse engineers & modders:** Launch `make coverage-ui` to find open behavior gaps, undocumented formats, or longer-term gameplay goals (commander orders, creature veterancy, mana economy).

Before submitting code, research, or contract changes, read **[CONTRIBUTING.md](CONTRIBUTING.md)** and **[AGENTS.md](AGENTS.md)** for the repository's worktree workflow, storage guard, finite evidence retention policy, SQLite evidence store (`python3 tools/evidence-store.py`), and coverage accounting hooks.
