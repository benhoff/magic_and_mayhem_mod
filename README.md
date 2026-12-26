# Magic & Mayhem (1998) — Pure-Native Open-Source Engine & Toolkit

Play the 1998 PC classic **Magic & Mayhem** natively on modern Linux (`x86_64` and `aarch64` / Apple Silicon) with **no Wine required** — powered by our pure-native C++17 simulation, OpenGL renderer, PCM audio mixer, and Qt 6 UI (`mnm-native`).

> **Project status:** `./run-native.sh` launches the **Wine-free pure-native `mnm-native` engine** by default — including the full 37-region single-player campaign (Celtic, Greek, and Medieval realms, Apprentice/Sorcerer/Wizard difficulties, optional UK SP1 balance), 2–8 wizard Quick Battles, real-TCP lockstep multiplayer, Grimoire, Replay Viewer, and `.sav`/`.vas` campaign save import. Legacy Wine-hosted PE32 mode remains available via `./run-native.sh --wine-hosted` for differential verification against the original 1998 binary. See [docs/architecture.md](docs/architecture.md) and [docs/retail-bug-fixes.md](docs/retail-bug-fixes.md) for engine architecture and intentional fixes for historic retail bugs.

## What works today

| Mode | What you get | Wine required? | Original game assets required? |
| --- | --- | --- | --- |
| **Pure-native engine** (`./run-native.sh` / `./run-x86.sh`) | Full 37-region campaign + Hermes Tutorial, 2–8 wizard Quick Battles, TCP lockstep multiplayer, in-battle Grimoire (**F4**), Replay Observer Mode + one-click **Watch Replay** & Match Stats, `.sav`/`.vas` import & mid-battle resume, **F1** Controls overlay, modern RTS controls & idle finder (**F2**), native OpenGL lighting/FOW/VFX, and native WAV/CD audio in `mnm-native`. | **No** | Yes (assets only; no No-CD `Chaos.exe` needed) |
| **Native Skirmish arena** (`make build PRESET=skirmish`) | Standalone playable native Qt arena with authored rules—great for trying the native stack immediately without game assets. | **No** | **No** |
| **Headless simulation & tests** (`make build PRESET=game`) | Native C++17 simulation, combat, campaign, and checkpoint tests with zero Qt or Wine dependencies. | **No** | **No** |
| **Legacy Wine-hosted / original renderer** (`./run-native.sh --wine-hosted`, `./tools/run-game.sh`) | Run the original 1998 No-CD PE32 executable under Wine (with either our native Qt/OpenGL host or the original renderer) for oracle comparison. | Yes | Yes (+ pinned No-CD `Chaos.exe`) |

---

## Option A: Try it in 2 minutes (no game files required)

If you want to explore the project or build native C++/Qt code before tracking down the 1998 game files:

### 1. Play the native Skirmish arena
Requires CMake ≥ 3.21, a C++17 compiler, `make`, and Qt ≥ 6.8 (`Widgets`):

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

---

## Option B: Play *Magic & Mayhem* (1998) Natively on Linux (No Wine!)

### Step 1 — Prerequisites

Supported hosts are **Linux `x86_64`** and **Linux `aarch64`** (including **Fedora Asahi Remix** on Apple Silicon).

* **Native engine (`mnm-native`):** CMake ≥ 3.21, a C++17 compiler (`clang++` or `g++`), `make` (or `ninja`), Python 3, **Qt ≥ 6.8** development packages (`Widgets`, `OpenGL`, `OpenGLWidgets`, `Multimedia`, `Network`), XCB headers, `libzstd` ≥ 1.4 development headers, and an OpenGL 3.3+ driver.
* **Media extraction (one-time setup):** `unshield` (to extract InstallShield `data1.cab` from the 1998 CD) and/or `7z` (if extracting directly from an `.iso`). Not needed if copying from an already-installed Windows folder via `--from-installed`.
* **Optional (legacy Wine-hosted / oracle tools only):** 32-bit Wine (`wine`, `wineboot`, `wineserver`), `Xvfb`, `lld-link`, `llvm-dlltool`, and `gamescope`. Not needed for `./run-native.sh`.

### Step 2 — Supply the original 1998 game assets

Copyrighted game assets are **not** included in this repository (`original/` is ignored by Git and treated as read-only input).

You can use your own 1998 retail CD, an `.iso` image, an extracted CD folder (containing `data1.cab` and `Realms/`), or an already-installed Windows directory (for example from <https://www.myabandonware.com/game/magic-mayhem-a4k>).

**No cracked/No-CD `Chaos.exe` or DirectX 6 installer is required for pure-native play.** You can place extracted CD contents under `original/MagicMayhem_CD/` or keep your `.iso` / folder anywhere on disk and point Step 3 at it.

### Step 3 — Extract the game assets once

```sh
# From original/MagicMayhem_CD/:
./tools/prepare-working.sh --player

# Or directly from an ISO image anywhere on disk:
./tools/prepare-working.sh --from-iso /path/to/MagicMayhem.iso

# Or from an extracted CD directory anywhere on disk:
./tools/prepare-working.sh --cd-dir /path/to/MagicMayhem_CD

# Or from an already-installed Windows game directory:
./tools/prepare-working.sh --player --from-installed /path/to/installed-game
```

This extracts the read-only game assets into `working/game-clean` without ever modifying `original/`. (Contributors running legacy Wine-hosted or PE32 differential oracle checks can also supply `--nocd-dir` or omit `--player`.)

### Step 4 — Verify readiness and launch

```sh
./run-native.sh --doctor
./run-native.sh
```

On the first launch, `./run-native.sh` automatically builds `mnm-native` under `working/build/qt-shell/` and opens the native Main Menu (Campaign, Quick Battle, Multiplayer, Grimoire, Replay Viewer, Preferences). On `x86_64`, `./run-x86.sh` is an equivalent wrapper for `./run-native.sh`.

#### Useful pure-native launch options

* **Check readiness:** `./run-native.sh --doctor` (or `--doctor --json` for scripts).
* **Play the interactive Hermes Tutorial (Celtic Region 9):** `./run-native.sh --tutorial`
* **Play back a recorded `MNMREP01` battle replay directly:**
  ```sh
  ./run-native.sh --replay path/to/battle.mnr
  # Or positional shortcut (also used by desktop file association):
  ./run-native.sh path/to/battle.mnr
  ```
* **Import an original 1998 `.sav`/`.vas` campaign save (including mid-battle resume):**
  ```sh
  ./run-native.sh --import-sav /path/to/save.sav
  # Or import and launch straight into the campaign shell:
  ./run-native.sh --import-sav /path/to/save.sav --campaign
  ```
* **Jump directly into a standalone battle:** `./run-native.sh --spellbook` or `./run-native.sh --battle-realm Celtic/Forest/CFsec01`
* **Custom save or CD-music directory:** `./run-native.sh --campaign-saves working/my-saves --music-dir /path/to/music-catalog`
* **Silent audio / fullscreen / scaling:** `./run-native.sh --no-battle-audio -- --fullscreen --scaling sharp`

#### In-game controls & hotkeys (`F1` in battle)

Press **F1** at any time during a live battle or replay to toggle the built-in **Controls & Hotkeys** reference overlay (scrollable at 800×600 and full two-column at 1280×920+).

| Category | Key / Action | Effect |
| --- | --- | --- |
| **Battle & Units** | `L-Click` / Drag / `Ctrl`-Click / Double-Click | Select unit, box-select army, add/remove unit, or select visible units of the same species |
| | `R-Click` / `Shift + R-Click` | Move, attack, or cast armed spell / queue waypoint or attack order |
| | `1`–`9` / `Ctrl` or `Alt + 1`–`9` | Cast spell/summon slot / assign or recall control groups (with health & composition pills) |
| | `S` / `G` / `P` / `F2` (`Tab`) | Stop / Guard / Patrol selected units / cycle next idle creature |
| **Camera & View** | `WASD` or Arrows / `Q`, `E` / `Home` / `R` | Pan camera / rotate 90° / center on wizard / toggle roof removal |
| | Minimap click / drag | Pan battlefield (edge-clamped) with animated order, attack, and Place of Power pings |
| **Session & QoL** | `F1` / `F3` / `F4` | Controls overlay / Performance HUD (FPS & frame ms) / In-Battle Grimoire (context-smart jump) |
| | `Space` / `F5` / `F8` / `F9` | Tactical pause (`PAUSED` banner) / Quick-Save / Quick-Load / Toggle fullscreen |
| | `Ctrl + M` / `F12` / `Esc` | Instant audio mute/unmute toast / Skip active dialogue / Cancel aim or Pause Menu |
| **Replay Observer** | `Space` / `.` `,` / `[` `]` / `Shift + Home` | Play-Pause / Step +1 tick or back 1s / Speed `0.5x`–`4x` / Restart from tick 0 |
| | `F` / `V` / `C` | Reveal-All Fog of War / Cycle wizard perspective (`All` / `P1`..`PN`) / Follow wizard camera |

Post-battle Victory and Defeat screens in Campaign and Quick Battle include a **Match Stats** breakdown (duration, casts, summons, kills/losses, mana & Places of Power) and a one-click **Watch Replay** button.

#### Optional Linux desktop launcher & `.mnr` replay association

To add **Magic & Mayhem (1998)** to your Linux application menu (with an extracted Cornelius medallion icon, Quick Actions for Tutorial and Spellbook Battle, and double-click `.mnr` replay association via `application/x-mnm-replay`):

```sh
python3 tools/install-desktop-entry.py --dry-run   # preview paths without writing
python3 tools/install-desktop-entry.py             # install under $XDG_DATA_HOME (~/.local/share)
python3 tools/install-desktop-entry.py --uninstall # cleanly remove all installed files
```

#### Legacy Wine-hosted and original-renderer modes (optional)

For differential parity testing against the original 1998 PE32 binary (requires Wine + pinned No-CD `Chaos.exe` SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`):

```sh
./run-native.sh --wine-hosted             # Original PE32 simulation + native Qt/OpenGL renderer
./run-x86.sh --original-renderer          # x86_64 original renderer via Wine + gamescope
./tools/run-game.sh                       # Direct Wine launcher (see --help)
./run-asahi.sh                            # Fedora Asahi Remix Wine helper (original renderer)
```

See [docs/native-player-launch.md](docs/native-player-launch.md) and [apps/qt-shell/README.md](apps/qt-shell/README.md) for the full list of diagnostic and legacy Wine-hosted options.

---

## Common commands

Run `make help` (root [Makefile](Makefile)) to see all local shortcuts:

| Task | Command / Entry point |
| --- | --- |
| Check pure-native readiness | `make doctor` (`./run-native.sh --doctor`) |
| Launch pure-native game (no Wine) | `make run` (`./run-native.sh`) |
| Install Linux app menu & `.mnr` handler | `python3 tools/install-desktop-entry.py` (`--uninstall` to remove) |
| Build a native CMake preset | `make build PRESET=game` (`game`, `native-core`, `qt-shell`, `skirmish`, … in [CMakePresets.json](CMakePresets.json)) |
| Run native CTest suite | `make test-native PRESET=game` |
| Launch original 1998 game via Wine | `make run-original` (`./tools/run-game.sh`) |
| Launch native Qt host directly | `make qt-shell` (`./tools/run-qt-shell.sh`) |
| Replay a recorded renderer workload | `./tools/render-replay.py` ([recording and offline replay](docs/render-replay.md)) |
| Verify `original/` immutability | `make verify-originals` (`./tools/original-manifest.sh verify`) |

---

## Native applications and labs

All native C++ components can be built from the repository root with [CMakeLists.txt](CMakeLists.txt) and [CMakePresets.json](CMakePresets.json) into ignored `working/build/<preset>`:

| Application | Purpose and guide |
| --- | --- |
| [Qt shell / `mnm-native`](apps/qt-shell/README.md) | Wine-free pure-native game (`mnm-native`) plus the legacy hybrid Qt/OpenGL host (`mnm-qt-shell`) |
| [Skirmish](apps/skirmish/README.md) | Playable native arena with authored rules; **no Wine or original assets required** |
| [Melee lab](apps/melee-lab/README.md) | Two-creature ordinary melee and checkpoint continuation using an installed profile |
| [Creature lab](apps/creature-lab/README.md) | Bounded targeting, footprint reach, melee, stun, and encounter continuation |
| [World scene](apps/world-scene/README.md) | Diagnostic terrain/creature presentation and native movement controls |
| [Terrain preview](apps/terrain-preview/README.md) | Terrain, region, and lighting diagnostics |
| [Sprite scene](apps/sprite-scene/README.md) | Sprite queue and scene diagnostics |
| World & [combat sandboxes](apps/combat-sandbox/README.md) | Headless ownership, movement, combat, and checkpoint harnesses built through [game/](game/README.md) |

---

## Repository map

| Location | Responsibility and guide |
| --- | --- |
| `apps/` | Application entry points (`mnm-native`, `mnm-qt-shell`, `mnm-skirmish`), scene session, native encounter, lockstep networking, and labs |
| `game/` | [Native simulation and checkpoint ownership](game/README.md), including movement, combat, spells, campaign runner, and lockstep |
| `assets/` | [Read-only native asset access and format loaders](assets/README.md); [resource identities](assets/resources/README.md) |
| `audio/` | [Native PCM storage, mixing, playback, and audio bridges](audio/README.md) |
| `renderer/` | [Native OpenGL surface operations and replay](renderer/README.md); [shared scene rendering](renderer/scenes/README.md) |
| `protocols/` | [Versioned wire contracts, schemas, and generated bindings](protocols/README.md) |
| `compat/legacy/` | [Host-side original scene adapters and replay](compat/legacy/README.md) |
| `runtime/` | Freestanding PE32 DLLs injected into the original process for differential oracle verification |
| `reconstruction/` | Build-specific recovered algorithms: [pathfinding](reconstruction/pathfinding/README.md), [motion](reconstruction/motion/README.md), [animation](reconstruction/animation/README.md), [creature AI](reconstruction/creature-ai/README.md), [audio](reconstruction/audio/README.md), and [rendering](reconstruction/rendering/README.md) |
| `tools/` | [Curated active tool index](tools/README.md) (preparation, launch, differential oracle, validation) |
| `tests/` | [Automated checks, fuzzers, soak suites, and differential verifiers](tests/README.md) |
| `research/` | [On-disk format](research/formats/README.md) and [runtime](research/runtime/README.md) reference notes |
| `docs/` | [Project architecture](docs/architecture.md), [intentional retail bug fixes](docs/retail-bug-fixes.md), [player launcher](docs/native-player-launch.md), and [evidence retention](docs/evidence-retention.md) |
| `patches/` | [Patch specifications and release metadata](patches/README.md) |
| `original/` | Immutable user-supplied game media and binaries; ignored by Git, read-only input |
| `working/` | Generated installations, builds, captures, worktrees, and retained experiment outputs; ignored by Git |

---

## Contributing

Contributions are welcome across playtesting, bug reports, native C++/Qt development, documentation, and reverse engineering:

* **Players & testers:** Run `./run-native.sh --doctor` and `./run-native.sh` on your Linux setup and report visual, audio, or gameplay bugs (saved `.mnr` replays or **Ctrl+Shift+M** help reproduce issues).
* **C++ / Qt developers:** Work on `apps/`, `game/`, `renderer/`, `assets/`, or `audio/`—the entire native stack builds and tests without Wine.
* **Reverse engineers:** Use the executable differential oracle (`tools/verify-pe32-micro-diff.py`, `tools/verify-pe32-visual-diff.py`) and native test suites to verify behavior against the original 1998 binary.

Before submitting changes, read **[CONTRIBUTING.md](CONTRIBUTING.md)** and **[AGENTS.md](AGENTS.md)** for the repository's isolated worktree workflow (`tools/land-branch.py`) and original-media immutability rules.
