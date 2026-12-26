# Native player launcher

> **Pure-native default:** `./run-native.sh` (and `./run-x86.sh`) launches the
> **Wine-free pure-native `mnm-native` engine** by default — including the full
> 37-region single-player campaign (Celtic, Classical/Greek, and Medieval realms),
> the Celtic Region 9 Hermes Tutorial, 2–8 wizard Quick Battles, real-TCP lockstep
> Multiplayer, In-Battle Grimoire, Replay Observer Mode, Save Library, and `.sav`/`.vas`
> campaign import + mid-battle resume using prepared game assets under
> `working/game-clean` (falling back to `working/game-nocd`).
> Wine, a No-CD `Chaos.exe`, and `Dx6eng.exe` are **not required** for default
> play. Check readiness with `./run-native.sh --doctor`.
>
> To opt in to the legacy **Wine-hosted PE32 + native renderer** mode documented
> further down (for differential oracle checks or historical comparisons), pass
> `./run-native.sh --wine-hosted` (alias `--legacy-wine`).

---

## Pure-native engine (`./run-native.sh` / `mnm-native`, default)

### Readiness and first launch

1. Extract the 1998 game assets once (no Wine or No-CD executable needed):
   ```sh
   ./tools/prepare-working.sh --player
   ```
2. Verify assets, toolchain, CD music catalog, and saves without launching:
   ```sh
   ./run-native.sh --doctor
   ./run-native.sh --doctor --json
   ```
3. Launch the pure-native Main Menu (automatically builds `working/build/qt-shell/mnm-native` on first run):
   ```sh
   ./run-native.sh
   ```

By default, pure-native campaign saves, quick-saves, and user preferences are
stored under `working/pure-native-saves/` (override with `--campaign-saves DIR`).
If a prepared CD audio catalog exists at
`working/assets/native-cd-audio-20261012/manifest.json` (or via `--music-dir DIR`),
CD music plays natively; otherwise `mnm-native` falls back gracefully to silent
music while keeping native WAV sound effects active.

### Pure-native launch modes and flags

| Command | Mode / Behavior |
| --- | --- |
| `./run-native.sh` (or `--campaign`) | Main Menu shell (Campaign, Quick Battle, Multiplayer, Grimoire, Replay Browser, Load Game / Save Library, Preferences) |
| `./run-native.sh --tutorial` | Launch the Celtic Region 9 interactive Tutorial with Hermes directly |
| `./run-native.sh --replay path/to/match.mnr` | Open a saved `MNMREP01` battle replay directly in Replay Observer Mode |
| `./run-native.sh path/to/match.mnr` | Positional `.mnr` shortcut (equivalent to `--replay`; also used by `.desktop` file association) |
| `./run-native.sh --spellbook` | Direct 23-species Spellbook battle without entering the Main Menu |
| `./run-native.sh --battle-realm Celtic/Forest/CFsec01` | Direct full-realm battle (`--battle-species all`, `--battle-seed N`, `--battle-commander`, `--battle-save file.mnw`) |
| `./run-native.sh --import-sav /path/to/save.sav` | Import an original 1998 `.sav`/`.vas` save into `working/pure-native-saves/` (add `--campaign` to launch immediately; Load Game also supports resuming active mid-battle `.sav` states) |
| `./run-native.sh --no-battle-audio` | Mute native WAV battle sound effects for the session |
| `./run-native.sh -- --fullscreen --scaling sharp` | Forward presentation flags (`--fullscreen`, `--scaling sharp\|smooth\|integer`, `--software-rendering`) to `mnm-native` |

You can also invoke the built binary directly once compiled:
`./working/build/qt-shell/mnm-native --help` (accepts `--replay FILE`,
positional `FILE.mnr`, `--native-tutorial`, `--assets DIR`, `--save-dir DIR`, etc.).

### In-game hotkeys, HUD, and Replay Observer controls

Press **F1** inside any live battle or replay to toggle the built-in **Controls & Hotkeys**
overlay (responsive two-column layout at 1280×920+ and vertically scrollable at 800×600).

| Section | Key / Input | Action |
| --- | --- | --- |
| **Battle & Units** | `L-Click` / Drag | Select unit / box-select army |
| | `Ctrl + L-Click` / Double-Click | Add or remove unit / select visible units of the same species |
| | `R-Click` / `Shift + R-Click` | Move, attack, or cast armed spell / queue waypoint or attack order |
| | `1` – `9` | Cast spell or summon slot |
| | `Ctrl` / `Alt + 1`–`9` | Assign / recall control group (HUD pills show group size, health bar, and species composition) |
| | `S` / `G` / `P` | Stop / Guard / Patrol selected units |
| | `F2` / `Tab` | Select and center on the next idle creature |
| **Camera & View** | `WASD` / Arrow keys | Pan battlefield camera |
| | `Q` / `E` | Rotate camera 90° |
| | `Home` | Center camera on your wizard |
| | `R` | Toggle roof removal |
| **Session & System** | `F1` | Toggle Controls & Hotkeys overlay |
| | `F3` | Toggle Performance HUD (FPS / frame ms) |
| | `F4` | Open In-Battle Grimoire (context-smart jump to selected creature or armed spell; also accessible via the HUD `Grimoire (F4)` pill) |
| | `F5` / `F8` | Quick-Save / Quick-Load battle checkpoint |
| | `F9` | Toggle Fullscreen |
| | `Space` | Toggle tactical pause in live battle (shows non-blocking `PAUSED` banner) |
| | `Ctrl + M` | Instant audio mute / unmute with viewport toast (SFX & Music) |
| | `F12` | Skip active dialogue sequence |
| | `Esc` | Cancel spell aim / close overlay / open Pause Menu |
| **Replay Observer** | `Space` | Play / Pause replay playback |
| | `.` / `,` | Step +1 tick forward / jump back 1 second |
| | `[` / `]` | Decrease / increase playback speed (`0.5x` – `4x`) |
| | `F` | Toggle Reveal-All Fog of War |
| | `V` | Cycle wizard perspective (`All` / `P1`..`PN`) |
| | `C` | Toggle Follow Wizard camera |
| | `Shift + Home` | Restart replay from tick 0 |

Additional pure-native HUD & post-battle highlights:
* **Hover tooltips:** Hovering spells, talismans, or battlefield units displays rich stat cards (mana cost, damage/armor, cooldowns, and talisman ingredient pairings).
* **Animated minimap:** Shows animated order, attack, and Place of Power pings with edge-clamped camera dragging.
* **Post-battle Match Stats & Watch Replay:** Campaign and Quick Battle Victory/Defeat screens display a full Match Stats summary (duration, spells cast, summons, kills/losses, mana & Places of Power) alongside a one-click **Watch Replay** button.
* **Preferences:** Persists SP1 (v1.1) balance rules, creature hover titles, audio volumes, scaling mode, and fullscreen state across relaunches.

### Opt-in Linux desktop integration & `.mnr` file association

Install a FreeDesktop `.desktop` launcher, extracted PNG application icon (from
installed `Bitmaps/Cornelius Middle.bmp`, with a procedural fallback if assets
are absent), and `application/x-mnm-replay` MIME association (`*.mnr` glob +
`MNMREP01` header magic):

```sh
# Preview all target paths without modifying disk:
python3 tools/install-desktop-entry.py --dry-run

# Install into $XDG_DATA_HOME (default ~/.local/share):
python3 tools/install-desktop-entry.py

# Optional custom destination / icon size / uninstall:
python3 tools/install-desktop-entry.py --data-home ~/.local/share --icon-size 128
python3 tools/install-desktop-entry.py --uninstall
```

Once installed, **Magic & Mayhem (1998)** appears in your application launcher
(with right-click actions for **Play Tutorial (Celtic Region 9)** and **Quick Spellbook Battle**),
and double-clicking any `.mnr` file in your file manager opens it directly in
the pure-native Replay Observer Mode.

### Automated end-to-end GUI verification

The live OpenGL GUI walkthrough (`tools/walkthrough-mnm-native-gui.py`, Parts 1–7)
exercises the real `mnm-native` window end-to-end (Main Menu, Save Library &
`.sav` mid-battle resume, Campaign progression & Spell Research, live combat/casting/quick-save,
Replay Viewer, multi-realm Celtic → Classical → Medieval transitions, and `F1`/`F4`/minimap/Match Stats/Watch Replay/`--replay`).

---

## Legacy Wine-hosted PE32 + native renderer (`--wine-hosted`)

The [completion contract](native-rendering-closure.md) defines the supported
player acceptance target, configuration boundaries and remaining scope decisions.
These launch instructions describe supplied behavior when running with
`--wine-hosted`.

Launch the legacy Wine-hosted mode with:

```sh
./run-native.sh --wine-hosted
```

On x86 Linux, `./run-x86.sh` is an equivalent entry point.
Campaign mouse selection defaults to Ctrl-click add/remove and double-click
same-type selection within the playable viewport. The screen test uses current
projected unit positions; a sprite with its anchor outside the viewport is
excluded. Other shortcuts remain original. Set `MNM_RTS_CONTROLS=0` to restore
original selection, or `1` to opt into the wider [RTS shortcut pack](../research/runtime/rts-controls.md).
These selection defaults have bounded policy/original-callback checks; a complete
live playtest and Quick Battle/multiplayer validation remain pending.

In campaign play, eligible creatures hold their assigned positions after a
completed group Move. A new actor order releases the hold. Set
`MNM_CROWD_HOLD_MOVE=0 ./run-native.sh` to disable it. The measured 12-creature
replay reached 19.992 World updates/s with holds enabled and added 2.704 ms
of engine CPU per update outside the pacer. [Hold behavior and timing](../research/runtime/crowd-navigation.md#completed-move-hold-cpu-budget)

Set `MNM_RTS_CONTROLS=1 MNM_ENEMY_TASK_SELECTION=1 ./run-native.sh` to
try [PE32 enemy selection](../research/runtime/grouped-enemy-task-selection-pe32.md)
for eligible current, split and merge proposals in the No-CD campaign.
On supported Linux ARM64 launches, add `MNM_OWNER_SELECTOR_NATIVE=shadow`
to compare the C++ worker or `MNM_OWNER_SELECTOR_NATIVE=1` to apply checked
decisions. Use `MNM_OWNER_SELECTOR_NATIVE=transitions` to delegate slice
entry and evaluator transitions while retaining PE32 ranking checks.
Use `MNM_OWNER_SELECTOR_NATIVE=ranking` to delegate both transitions and
finite offer ranking. PE32 still supplies strategic draws and executes the
callbacks. Use `MNM_OWNER_SELECTOR_NATIVE=sweep` to keep count-selector
continuations and winner checkpoints on the host across budget yields.
Use `MNM_OWNER_SELECTOR_NATIVE=sweep6` to also evaluate, filter against an
active previous task, and rank eligible fresh kind 6 targets in one request,
and to run kind 6 regional search continuations on the same V8 worker with a
dedicated 24 ms kind 6 deadline. Leave `MNM_OWNER_KIND6_NATIVE` off with this
mode. All worker modes are opt-in. After a run, inspect the
[selector diagnostics](../research/runtime/owner-selector-native.md#native-owner-sweeps)
in `owner-selector-v8.bin` for `sweep6` or `owner-selector-v6.bin` otherwise.

In campaign gameplay, **Idle: N (F2)** shows the count of eligible waiting
summons. Click it or press **F2** to select and center on the next one; feedback
confirms the selection. Recognized guard/follow, queued/moving/fighting and mana
producer states are excluded. The [finder's boundaries and checks](../research/runtime/idle-creature-finder.md)
are synthetic; live guard/Power occupation remains unverified. It requires the
ordinary selection or full controls adapter and hides outside eligible gameplay.

The game starts automatically when the Qt shell opens. Set
`MNM_AUTO_LAUNCH=0` to wait for **Launch game** instead. Direct shell launches
remain manual, and smoke tests and scripted menu tests retain their own startup.

Hold the cursor over an enemy creature for about one second to show a small
creature-type label beside it. **Preferences → Show creature titles** turns this
on or off; press **OK** to save the choice for later launches. Cancel discards
changes. Moving away or clicking dismisses a visible title. Other
non-player creatures can also show their type. This host presentation feature
has synthetic hover/wire checks; live gameplay validation remains pending.

The player also records bounded [performance incidents](performance-incidents.md).
Open **Performance** or press **Ctrl+Shift+P** to inspect grouped episodes;
**Ctrl+Shift+M** marks an incident. Recording settings apply to the next session.
Set `MNM_PERFORMANCE_RECORDING=0` to disable it. Timing samples are separate from
full frame traces and renderer replay captures; live overhead remains unvalidated.

Both entry points require the existing
`native-only-rendering-v1` profile: our resident World renderer and native pixel
producers supply the viewport, with original presentation/menu fallback disabled.
Wine still runs the original No-CD executable for simulation and preparation.
This selection does not establish full-game pixel equivalence or complete native
engine replacement. Unsupported rendering terminates the session.

On eligible little-endian Linux launches, `./run-native.sh` defaults to
`SceneSession` with full PE32 draw-consumer and producer/sort/occlusion bypass
(`--scene-session auto`, resolving to `full-bypass` using
`apps/scene-session/profiles/forest-quick-battle.json`, which binds all 17
installed realms). Override with `--scene-session` (or `MNM_SCENE_SESSION`):
`full-bypass`, `draw-bypass`, `host`, or `off` (legacy resident World path).
Explicit low-level `MNM_LIVE_SCENE_*` or legacy terrain diagnostic/assembly
environment variables are preserved when `--scene-session` is `auto`.

Linux ARM64 launches select independent World delivery by default. Validated
owned snapshots let the original game proceed while a native worker renders,
and rendering runs separately from the Qt input thread. The existing two-snapshot
limit and ordered validation/return rules remain in force. Game speed and
simulation timing are unchanged. Other hosts retain synchronous delivery.

On supported Linux ARM64 independent-World sessions, the public player
defaults to the native primary AI score evaluator with blocking request
notification (`MNM_PRIMARY_AI_NATIVE=auto`), covering both strategic AI brains
(`0x690600` and `0x644550`) with a `0x477060` training-epoch model cache so
reused layers skip repeated weight scans. The scorer is portable C++17. The
notification transport uses Linux and Wine APIs. Set
`MNM_PRIMARY_AI_NATIVE=0 ./run-native.sh` to use the in-process SSE2 scorer.
[Eligibility and live replay](../research/runtime/primary-ai-native-scoring.md#public-arm64-default)

On supported Linux ARM64 independent-World sessions, the public player also
defaults to the universal native pathfinding worker
(`MNM_NATIVE_PATHFINDING=auto`), offloading `0x54b800` (cached `0x6c4bd0` and
fixed `0x690148` tile A* with midpoint/frontier-bbox windowing and multi-tick
continuations), `0x53e5e0` regional A*, strategic AI evaluator regional A*
(`k6` `0x431ce0`, `k8` `0x434500`, `k9` `0x4369d0`, `k13` `0x43b4c0`), and
`brain1` tactical spell stand-search / voxel & ballistic LOS (`0x42ed60` via
`0x40b130`/`0x40b280` -> `0x40ad00`/`0x40af00` -> `0x57c730` across `LOFType`
0/1/2 with R250 RNG parity) over the versioned `pathfinding_v1` v2 channel
(`mnm-pathfinding-worker`) with fail-closed PE32 fallback. Set
`MNM_NATIVE_PATHFINDING=0` to disable native pathfinding takeover,
`MNM_NATIVE_PATHFINDING=shadow` for live bit-for-bit parity checking,
`MNM_NATIVE_STRATEGIC_AI=0` to disable the strategic AI evaluator hooks, or
`MNM_NATIVE_STAND_SEARCH=0` to disable only the tactical spell stand-search
hooks. When active, the public single-slot ordinary route default defers so
`0x5131b3` retains one owner.

With normal batch stores, the public player selects native minimap composition
on little-endian Linux. One update sends terrain, the outer diamond border,
camera corners, cell and creature markers, and active pings to the host worker.
The existing surface Unlock publishes its reply to the native UI. The host
resolves fog from the game's published light. When the cached World planner
and native minimap composition run together, they can reference one
paired-layer field for the current map generation and World tick. The game
advances the ping phase and handles click-to-world. After a checked commit,
the redraw skips the PE32 cell, creature, and ping drawing loops. The
original marker reset, creature grid refresh, and Unlock still run. Interior
ping rings use one address check per affected row before C++ draws the points.
Unverified layouts and refused requests retain the PE32 overlay writers.
A timeout stops worker submissions for the rest of the session.

Set `MNM_MINIMAP_HOST=native` for the terrain-only worker or
`MNM_MINIMAP_HOST=off` for the PE32 minimap writer.
[Composition channel and scope](../research/formats/minimap-visibility-v4.md)

Reply notifications are on by default for the Linux V5 minimap with shared
published light. A short notification wait and polling fallback share the
existing 75 ms deadline. Set `MNM_MINIMAP_REPLY_WAKE=0` to force polling.
The other native minimap layouts default to polling and accept
`MNM_MINIMAP_REPLY_WAKE=1` to enable notifications explicitly.
[Notification scope and checks](../research/runtime/native-minimap-composition.md#minimap-reply-notifications)
[Shared published light](../research/formats/published-light-v1.md)

In Linux ARM64 independent mode, extra presentations reuse the completed native
World image on the GPU, then compose the UI. Replaying only the prepared draw
list can omit native surface writes between World subqueues, making parts of
the completed frame disappear on the extra presentations. Each new game update
still runs its full native drawing pass. Explicit `MNM_WORLD_IMAGE_REUSE=0`
retains redraw mode for diagnostics; synchronous mode does not enable image reuse.

ARM independent presentation also waits for each World's own completed UI before
showing that World. Reusing the preceding UI can briefly place moving overlays or
occlusion at their previous positions. `MNM_WORLD_FIRST_SEAL_BASELINE=1` selects
this matching-UI policy; an explicit `0` retains inherited UI for diagnostics.

Small combat colour effects use ordered native batches to reduce texture uploads
and draw submissions. `MNM_WORLD_SMALL_COLOUR_BASELINE=1` selects the previous
atlas path for diagnostics. This retains the same source pixels and blend order.

Select a mode explicitly, before any presentation options after `--`:

```sh
./run-native.sh --world-delivery independent
./run-native.sh --world-delivery synchronous
```

The synchronous selection preserves the previous launch behavior for comparison.
The ARM performance target is 19–20 completed game updates per second; a mode
selection alone does not demonstrate that rate on every map or workload.

Linux ARM64 launches with independent World delivery default to guarded
deadline sleep for the original 50 ms wait. To select polling for a run:

```sh
MNM_CAMPAIGN_PACER_DEADLINE=0 ./run-native.sh
```

The original deadline and clock comparison determine when the next update
starts. The runtime admits guarded sleep on the verified wait loop and
returns to polling after repeated late wakes.
[Forest timing with V5 minimap notifications](../research/runtime/pacer-deadline-wait.md#2026-12-01-forest-guarded-sleep-with-default-v5-minimap-notifications).

Terrain lighting uses the persistent native worker by default, with capture
disabled. The existing 100 ms timeout and reply checks retain original lighting
as a fallback for the rest of a failed session. A worker failure is recorded and
the launcher reports a nonzero exit after gameplay ends, even when fallback lets
the game continue. To select original lighting explicitly:

```sh
MNM_TERRAIN_LIGHTING=original ./run-native.sh
```

`MNM_TERRAIN_LIGHTING=observe` selects original-active lighting observation.
Standard little-endian Linux ARM64 launches select stateful V2 when native
lighting runs with capture disabled. Set `MNM_TERRAIN_LIGHT_DELTA=0` to use
the dense wire. Other hosts default to dense native lighting and can opt into
stateful V2 with `MNM_TERRAIN_LIGHT_DELTA=1`. Observation and diagnostic
capture use the dense wire. The player validates this selection before preparing
a prefix. [Lighting session and ARM64 validation](../research/runtime/terrain-light-normal-session.md#stateful-delta-session).

The native player observes the active map in a host terrain cache by default
on both x86 and ARM64.
Set `MNM_LIVE_TERRAIN_HANDOFF=0 ./run-native.sh` to disable observation. The
game can continue if the cache becomes unavailable. A fixed four-slot channel
carries map generations and edit revisions for the duration of a session. The
producer combines edits from the same World effects pass before publishing a
revision. A full channel delays the pending edit until a later pass.
The session's `terrain-handoff/native.log` lists the original map label,
generation, edit revision and cell counts. The explicit diagnostic mode
`MNM_LIVE_TERRAIN_HANDOFF=1` records a journal of up to 32 records and 128 MiB.
When automatic ordinary Move routing is active, the native worker can use the
cache for terrain definitions, structural flags, links and support classes.
It checks the committed projection against the current request and uses the
request's terrain if the cache is behind, unavailable or disagrees. Original
occupancy and movement participants still come from the current request. See
[terrain handoff evidence](../research/runtime/ledger/archive-2026-10-to-12.md#live-terrain-handoff-2026-11-28).

On little-endian Linux the native player also selects `MNM_REDCAP_BODY=auto`.
The body roster covers stationary and route-motion poses in all four camera
views for Brownies, Centaurs, Elves, Heroes, Unicorns, Black Dogs, Manticores,
Redcaps, Skeletons, Zombies, Basilisks, Crocodiles, Fauns, Champions of Law,
Trolls, and Champions of Chaos. The stationary Spying Eye uses the same four
views. Griffin, Phoenix, Vampire, Bat, and
Dragon use the same path for their ordinary body draws in all four camera views,
including takeoff, landing, changes in altitude, and airborne idle poses.
The Wraith also supports eligible stationary and moving bodies in all four
views. Its submission follows the original player's sight, including when an
invisible enemy appears or disappears. At the original World insertion point,
the appender checks the pose and displayed frame against the host's staged
sprite catalog and projection table.
Auto also resolves scoped combat depth, attachment history and effect frames
at their World call sites.
Unsupported draws and cache misses use the original appender. Each creature
family is checked independently.
Set `MNM_REDCAP_BODY=0` to use the original appender for every body or
`MNM_REDCAP_BODY=1` to require a valid body cache when terrain handoff stages.
`MNM_REDCAP_BODY=early` enables pre-pack body insertion for the first two
distinct eligible one-cell Redcaps in each admitted view-zero Celtic Forest
traversal. The bridge accepts stationary poses and ordinary routes on the
same terrain layer. It uses the host-staged frame and projection catalog and
the current game pose and lighting to write the body instruction before the
original argument block. The game records draw history at its original call
and continues with the remaining draws, sorting, visibility, and picking.
[Body scope and ownership](../apps/scene-session/README.md#redcap-bodies).
[Two-Redcap rendered Forest comparison](../research/runtime/ledger/archive-2026-10-to-12.md#two-redcap-bodies-in-one-rendered-forest-world-2026-12-10).

`MNM_NATIVE_ROUTE_CATALOG=1 MNM_ORDINARY_ROUTE=auto ./run-native.sh` opts an eligible Move
into referencing the acknowledged terrain catalog. Each compact request
carries the terrain sequence and catalog count instead of the PE32 catalog
rows. The game checks the live classification and support fields against the
acknowledged record before sending the reference and again before applying
the result. The native worker checks the corresponding catalog and uses the
live cell window whenever its structural fields differ from the projection.
If the game cannot use a reference, it sends the existing full input. A
compact request that the worker declines goes through the original search.

Set `MNM_ORDINARY_CAPTURE_TIMING=1` to record up to 64 automatic Move
captures, including captures that miss the deadline before sending a request.
After the session stops, read its `ordinary-route.bin` with
`python3 tools/read-ordinary-capture-timing.py <channel>`. The report splits
capture time into the fused cell copy and terrain ID scan, catalog handling,
checksum, and other packet work. Times include any game-thread scheduling
delay. The complete handoff still has a 5 ms deadline.

Direct native terrain is automatic for the resident player on little-endian
Linux. The normal launch keeps the read-only terrain cache and starts the
World planner alongside it. New maps and committed revisions warm the host cache
while the original World path continues. Eligible view-0 kind 33 rows use compact placements once
a current plan and matching sources are ready. Planner startup failure,
late replies, cold assets and out-of-scope draws use the regular World path.
Automatic planning waits at most 25 ms and reserves four milliseconds of
the original 50 ms period for the remaining World work. Automatic mode
keeps terrain journal capture off.

Set `MNM_NATIVE_TERRAIN_PLAN_WAIT=insertion` to let original view-zero
traversal begin after submitting a cached plan. PE32 checks the reply at the
first eligible terrain insertion using the deadline set at submission. The
default `traversal` setting waits at view entry. Both settings use the same
plan, mixed sort and regular World fallback.

The planner uses the committed terrain map from the read-only ring. A worker
that supports sparse flags receives both live flag words for cells where either
word differs from that map. The request uses the full flag array when that is
smaller or equal in size. Both forms carry the light reference or inline light,
plus tile definition changes the ring has yet to capture. Automatic planning
keeps the regular World path until it has a usable map reference. Set
`MNM_NATIVE_TERRAIN_PLAN_MAP=compare` to alternate
between full and cached requests in eight-update blocks for a local timing
comparison. [Plan timing tool](../tools/world-terrain-plan-profile.py).

Use `MNM_NATIVE_TERRAIN_BYPASS=0 ./run-native.sh` to keep terrain observation
with regular World drawing. `MNM_NATIVE_TERRAIN_DIRECT=0` also disables the
automatic direct terrain path. Use `MNM_NATIVE_TERRAIN_DIRECT=1 ./run-native.sh`
to require the planner at startup for an explicit test. The broader
`MNM_LIVE_TERRAIN_HANDOFF=0` opt-out also disables terrain observation.
[Direct native terrain rows](../apps/scene-session/README.md#direct-native-terrain-rows).

Run the following command to capture the bounded terrain journal and use
the direct bypass during a diagnostic session.

```sh
MNM_LIVE_TERRAIN_HANDOFF=1 MNM_NATIVE_TERRAIN_BYPASS=1 \
MNM_NATIVE_TERRAIN_SOURCES=1 MNM_NATIVE_TERRAIN_DIRECT=1 ./run-native.sh
```

### Terrain planner wait comparison on Apple M1

Two view-entry wait runs bracketed the insertion-time run in hardware
OpenGL Celtic Forest with the standard scheduler. Each column covers
181 advancing updates at ticks 300–480, before the scripted deployment.
Times are median / p95 in milliseconds.

| Span | View-entry A | View-entry B | First insertion |
| --- | ---: | ---: | ---: |
| Scene view build | 3.863 / 8.208 | 3.562 / 5.185 | 2.671 / 4.448 |
| Animation entry to World queue | 8.355 / 17.906 | 6.283 / 8.911 | 5.239 / 7.322 |
| Advancing update outside pacer | 21.676 / 59.532 | 15.115 / 19.196 | 12.634 / 16.719 |
| World queue | 6.101 / 33.077 | 3.951 / 5.833 | 3.365 / 5.306 |

The native renderer decoded 1,011,761, 1,097,054, 1,072,802 compact terrain placements across
the three complete sessions. Mean World source sizes were 121.98, 105.41, 98.29 kB
per verified World over the complete sessions, in the same column order.
The final cached planner requests were 12.00, 12.39, 11.88 kB. Both wait policies use
the same wire layouts. The verified viewport and light settings are
committed in `0x4fcf50` just before the `0x4fd112` hook, which leaves
only early terrain traversal to overlap the planner.

A separate set of three runs used the World queue probe. The probe
disables compact terrain references, and the mean World requests in
the same warm interval were 3.108, 3.119, 3.066 MB. The insertion-time run
verified 128 World returns across a seven-second native planner
pause. The planner recorded a timeout, appends stopped, and native
body appends resumed after the worker continued. The standard launcher
keeps the view-entry wait. The captures cover one view and one map.
[Hardware measurements and trace inputs](../research/runtime/terrain-plan-insertion-wait-20261130.json).

The first launch initializes a dedicated prefix at
`working/native-player/wineprefix`, using the existing hash-checked supplied
DirectPlay installer. Later launches reuse it. Checkout-local settings can select
an already prepared player and its existing save store automatically. Another launch using the same
player prefix refuses; an active Wine server must finish before reuse. Foreign
prefixes and symlinked prefix paths refuse. An interrupted initialization is
preserved for inspection; it is not silently repaired or overwritten.

Prepare `working/game-nocd` using `tools/prepare-working.sh` before launch.
Dependencies include Wine/wineserver, Xvfb, Qt/CMake and the existing PE32 adapter
build tools; first initialization also needs wineboot and 7z. The installer
requires its documented, hash-pinned Wine builtin DLL version and refuses a
different one. Manifest verification brackets initialization and the existing
owner launch. Original media remain read-only.

Presentation options go after `--`:

```sh
./run-native.sh -- --skip-movies --no-native-music
./run-native.sh -- --software-rendering
```

Movies otherwise use native media. Music retains the Qt shell's prepared-catalog
requirement; use `--no-native-music` if the catalog is unavailable. The strict
profile accepts only its existing supported presentation/media options.

For a different dedicated destination, or a stopped admitted prefix template:

```sh
./run-native.sh --prefix working/native-player/alternate-prefix
./run-native.sh --prefix working/native-player/cloned-prefix \
  --prefix-template working/path/to/stopped-owned-prefix
```

A template is only accepted for a new destination; its verified source remains
unchanged. The persistent player prefix is separate from ordinary `WINEPREFIX`
and from historical test prefixes. Existing save synchronization stays with the
menu/session services; this launcher does not import another prefix's saves.

Optional defaults live in the ignored `working/native-player/launch.json`:

```json
{
  "schema": 1,
  "prefix": "working/my-player/wineprefix",
  "save_store": "working/my-player/saves"
}
```

Both locations use the existing owned-directory checks under this checkout's
`working/`. Prefix ownership, exclusive locking and stopped-server checks still
apply. `--prefix` overrides the configured prefix; `MNM_MENU_SAVE_STORE` overrides
the configured save store. With no settings file, the usual prefix and save-store
defaults apply. These local settings stay on the machine where the player data
lives.

When a machine policy exists at `working/storage-policy-local.json` or
`MNM_WORKING_STORAGE_POLICY` is set to a policy file, the entry point reserves
4 GiB for initialization, build and session output via
`tools/working-retention.py`, and preparation steps inherit the selected policy
for guarded copies. When neither is configured (or
`MNM_WORKING_STORAGE_POLICY=off`), end-user launches run directly without a
free-space floor. If the default native CD music catalog
(`working/assets/native-cd-audio-20261012/manifest.json`) is absent and no
music option (`--native-music`, `--no-native-music`, `--music-assets`) was
explicitly passed, the launcher appends `--no-native-music` automatically.
Installations prepared with `./tools/prepare-working.sh --player` skip the
full `research/original-files.tsv` scan during prefix bootstrap unless
`MNM_VERIFY_ORIGINALS=1` is set, while still checking exact `Dx6eng.exe`,
DirectPlay DLL, and No-CD `Chaos.exe` hashes. Help needs no storage
reservation:

```sh
./run-native.sh --help
```

Select the original renderer explicitly for compatibility/diagnostics:

```sh
./run-x86.sh --original-renderer
./run-x86.sh --original-renderer check
```

`tools/run-game.sh` remains the original backend used internally by adapters;
`tools/run-qt-shell.sh` remains the configurable capture/replay and diagnostic
entry point. Asahi setup/launch is unchanged; strict live native ownership on
ARM is not established by this launcher.

Validation includes 18 launcher controls and actual fresh/reused public-player
journeys. Expanded x86 checks cover both naturally completed intros, native
music/voice retirement, Save/Load and 640/800 display rebuilding, two offered
Quick Battle maps, six two-minute physical-input phases with five Mini returns,
and a separate NVIDIA run. Each accepted journey finishes original normal Quit
with balanced Worlds and zero cursor/graphics owners. The expanded runs check
391 repository inputs from the actual linked Qt compiler closure.

These are bounded, source-specific runs. Earlier source phases, failed attempts
and transport refusals remain recorded; the old crash cause, natural self-copy
and keyed GPU-source branches, arbitrary maps/saves/duration, original-driver
pixels and ARM ownership remain unproved. See
[initial acceptance](../research/runtime/native-player-acceptance-20261026.md) and
[expanded acceptance and remaining boundaries](../research/runtime/native-player-expanded-20261026.md).

The first 15-control attempt had one Bash test-harness failure: sourcing a script
without arguments inherited the harness's script-path argument. The harness now
shifts that argument before sourcing, and all 15 controls pass. That attempt did
not start Wine or exercise original rendering. Its test-source SHA-256 was
`2396a839e447b1932d2c16fa7947043ecccbc4a45ed6f4174ec6b5e74e9b2388`.


Independent presentation now uses versioned source-only draining for menu/loading
commands between Worlds. Long menu dwell keeps bounded buffers and preserves
source order. Explicit asynchronous GPU delivery remains a separate V5 policy.
See [the live buffer fix](../research/runtime/owned-source-drain-20261113.md).

Selected creatures now share one active order line per order type and projected
destination, starting at their average position: cyan for movement, red for attack,
and green dashes for follow. Lines are clipped to the World view and paired with its exact displayed
frame; an already displayed frame retains its owned lines through pauses and ring reuse.
A new frame without matching observation hides them. [Order-line scope and validation](../research/runtime/creature-order-lines.md)
records the remaining live alignment and queued-order limits.

Selected or unselected owned creatures in observed retreat/escape states show an
amber broken-shield badge; returning creatures show a neutral return arrow. A
single gentle entry pulse settles to a steady badge. Select the creature or hover
its badge for the observed-state explanation. Labels do not infer fear causes.
[Retreat feedback scope](../research/runtime/creature-status-feedback.md).

### Control Limit host publication

The normal native player selects host composition for the immediate keyed
Control Limit tile on supported resident Linux configurations. The host builds
the tile and the game uses its existing surface Lock, Unlock and keyed copy to
display it. Successful host composition skips the PE32 bitmap and glyph pixel
writers. If artwork validation, worker admission or the request fails, the game
runs the compatibility redraw. Set `MNM_CONTROL_LIMIT_HOST=0` to disable the
worker or `MNM_CONTROL_LIMIT_HOST=1` to require its startup for diagnostics.
[Control Limit composition](../research/runtime/native-ui-surface-composition.md)

The same worker composes the backdrop, border and glyph pixels for supported
gameplay tooltips. The game supplies text layout and placement, then publishes
the finished tooltip through its drawing facade. Set
`MNM_HUD_TOOLTIP_TEXT_HOST=0` to keep the host panel with compatibility text,
or `MNM_HUD_TOOLTIP_HOST=0` to use compatibility drawing for the whole tooltip.

The worker also draws the four RGB565 selection markers around the gameplay
portrait. The game chooses when to refresh them. The drawing facade reopens
the same surface after the original Unlock and applies only covered pixels.
Set `MNM_HUD_PORTRAIT_HOST=0` to use the PE32 marker pass or set it to
`compare` to compare the host pixels with the compatibility pass.

The worker composes supported RGB565 spell-slot artwork and its count badge
under the original slot Lock. It also paints the portrait face at the current
health under a fresh checked lease and draws the ordered mana bands under the
original portrait Lock. Set `MNM_HUD_SPELL_HOST`, `MNM_HUD_HEALTH_HOST` or
`MNM_HUD_MANA_HOST` to `0` for compatibility drawing or to `compare` to
compare that paint pass with the original.
`MNM_CONTROL_LIMIT_HOST=0` disables the shared worker for all HUD paths.

The worker also draws the Chat Console as one tile. It uses the 436×108
PCX artwork or the 400×100 solid background and paints the recipient labels,
draft text and cursor in order. The game retains its Lock, Unlock and input
handling. Set `MNM_UI_CHAT_CONSOLE_HOST=0` to keep the original redraw or
`compare` to check the host tile.
[Chat Console handoff](../research/runtime/native-ui-surface-composition.md#chat-console)

Selected HUD copies to the resident display use a portable C++ plan for
the visible rows. The drawing facade applies those rows through its current
surface lease, including the leases held by queued jobs. Set
`MNM_HUD_COPY_HOST=0` to use compatibility copying or `compare` to compare
the copied rectangle against the existing copy.
[HUD display copies](../research/runtime/native-ui-surface-composition.md#hud-display-copies)

The shared worker also paints each full-screen fade step for the owned
800×600 RGB565 display. The game supplies the current locked display and
keeps its original transition and publication order. Set
`MNM_DISPLAY_FADE_HOST=0` for compatibility or `compare` to compare the
result with the original loop before Unlock.
[Full-screen fade handoff](../research/runtime/native-ui-surface-composition.md#full-screen-display-transition-fade)
