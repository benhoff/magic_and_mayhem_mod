# Hosting, PE32 & Launcher Coverage Ledger

Record new PE32 observation/hook, Wine/X11 adapter, menu/resident hosting,
input, and launcher milestones here (newest first).

## 2026-12-23: Close 11 UI, Campaign, Preferences, Multiplayer & Screen PE32 Dispatch Tables (`0x004b23f0`, `0x004b24f0`, `0x004747a0`, `0x004a9840`, `0x004af910`, `0x004b1840`, `0x004b0a00`, 4 `.rdata`-Bounded Screen Vtables)

- **Static PE32 audit & verifier (`research/runtime/pe32-ui-campaign-mp-tables-audit.md`, `tools/verify-pe32-ui-campaign-mp-tables.py`, `tests/test-pe32-ui-campaign-mp-tables.py`):**
  - **Campaign & Preferences button callbacks:** closed `campaign.gameplay-mini-callback` (`0x004b23f0`, jump table `0x004b24dc[0..4]` — Load `0x6de4e8`, Save `0x6de7c8`, Preferences `0x6a4948`, Quit modal, Cancel, plus `[0x68991c]!=0` `+2` offset and `>4` return-0 guard `0x4b2444`), `campaign.gameplay-mini-confirmation` (`0x004b24f0`, Yes `0` vs nonzero `jne 0x4b25c1`), `campaign.quit-defeat-ok` (`0x004747a0`, 21-byte argument-agnostic close callback), and `campaign.preferences-buttons` (`0x004a9840`, `0` OK / `1` Cancel / `0x4a9af3` default return-0 no-op).
  - **Multiplayer form & session callbacks:** closed `multiplayer-join-form-actions` (`0x004af910`, default no-op `0x4af992`), `multiplayer-create-form-actions` (`0x004b1840`, default no-op `0x4b1913`), and `multiplayer-session-actions` (`0x004b0a00`, 43 bytes, default no-op `0x4b0a25`).
  - **4 `.rdata`-bounded screen/menu vtables (`43` total slots):** closed `preferences.vtable` (`0x005c648c`, 12 slots `+0..+44`, bounded by `0x5c64bc`), `minimal-screen-transition-vtable-5c6564` (`0x005c6564`, 12 slots `+0..+44`, bounded by `0x5c6594`), `campaign.region-entry-prefix` (`0x005c667c`, 12 slots `+0..+44`, bounded by `0x5c66ac`), and `campaign.realm-vtable-prefix` (`0x005c6a60`, 7 slots `+0..+24`, bounded by `0x5c6a7c`).
- **Scope boundary:** Static PE32 branch/table/vtable-bound audit and register closeout only (`live_equivalence` and `live_replacement` remain unpromoted).

## Pure-Native Realm Map: Idle Cornelius Static Pose & Transparent Flag Focus, 2026-12-23

Fixed two visual regressions in `RealmViewerWidget` (`apps/qt-shell/realm_viewer_visuals.{hpp,cpp}`,
`apps/qt-shell/realm_viewer_widget.cpp`) and added pixel-level regression checks
(`tests/pure-native-campaign-test.cpp`, `tests/realm-viewer-visuals-test.cpp`):

- **Eliminated Idle Cornelius Jitter on Unowned Regions:**
  - `RealmFlagFrame` now retains each compiled `flags.ani` record's `flags.spr`
    frame index (`spriteIndex`).
  - When a wizard is stationary (`!walking`) at an unowned location (such as
    Young Cornelius at Celtic Region 1 on a fresh New Game, or after cancelling
    `Region Entry` on a frontier province), `RealmViewerWidget::paintEvent` now
    selects the static standing sprite matching `seq 40 + icon` inside
    `seq 50 + icon` (keeping `seq 50`'s centered `wizardSlots[slot]`
    displacement) instead of cycling the 12-frame walking sequence at 25 FPS in
    place. Active `.FP` road travel continues animating `seq 50 + icon`.
- **Removed Yellow Focus Box Around Authentic Flag Hit Targets:**
  - Updated `kAuthenticHitButtonStyle` so transparent `regions_[i]` hit/focus
    buttons suppress border, fill, and focus outline across normal/focus/hover/
    pressed states (`background:transparent;border:none;color:transparent;outline:none;`),
    preserving keyboard focus navigation (`focusFirstControl()`, Tab/Enter/Escape)
    without painting a yellow rectangle around the selected region's flag.
- **Verification (Clang 22.1.8 RelWithDebInfo, Ninja + `lld`, zero Wine):**
  - `realm-viewer-test`, `realm-viewer-visuals-test working/game-nocd` (verifying
    `seq 40..42` standing sprite indices match frames in `seq 50..52`), and
    `pure-native-grimoire-fmv-test working/game-nocd`: all **PASS** (offscreen).
  - `pure-native-campaign-test working/game-nocd` (extended Step 1b asserting
    pixel-identical frames across 12 `advanceAnimation()` ticks on fresh Celtic
    Region 1 and zero pixel delta between focused vs unfocused `realmViewerRegion0`)
    and `mnm-native --native-campaign --silent-audio --smoke-test` under private
    `dbus-run-session` + `xvfb-run` + `llvmpipe`: **PASS**; visually verified
    `01-celtic-start.png`, `02-celtic-r1-clear-walking.png`,
    `04-greek-arrival.png`, and `08-celtic-clean-no-hover.png`.
  - `tools/audit-s8-readiness.py --media working/game-nocd --binary mnm-native --strict`:
    **PASS** (`0` violations); `./tools/original-manifest.sh verify`:
    **2,927/2,927**.
  - Scope boundary: pure-native Qt Realm Viewer presentation only; PE32
    `live_equivalence` and `live_replacement` remain unpromoted.

## Pure-Native Realm Map Hybrid UX: Hover-Only PCX Borders & Single-Click Walk-to-Entry, 2026-12-23

Implemented the hybrid Realm Map UX enhancements in `apps/qt-shell/realm_viewer_widget.{hpp,cpp}`
and `tests/pure-native-campaign-test.cpp`:

- **Hover-Only PCX Borders with Locked Tooltips Preserved:**
  - In `authenticChrome` mode, matched `Chaos.exe` (`0x005512c0`) by drawing the
    keyed `*_Border_NN.pcx` overlay only on the currently hovered reachable
    (`available`) region (removing persistent selected-region borders and 45%
    locked-region borders), while preserving in-canvas hover tooltips and
    ingredient checklists on locked provinces (legacy preview mode with
    `!authenticChrome` remains unchanged).
- **Single-Click Walk-into-Region-Entry (No Forced New Game Auto-Battle):**
  - Left-clicking an available enemy frontier region (or exit ship) in
    `authenticChrome` mode now walks Cornelius smoothly along the `.FP` road
    and automatically emits `regionRequested` (or `shipTravelRequested`) on
    arrival; a second click mid-walk snaps to arrival immediately, while
    clicking auxiliary chrome or `Cancel`/`Escape` cancels any in-flight walk.
  - Left-clicking an owned/completed region walks Cornelius there without
    auto-opening `Region Entry` (double-click or `Replay` revisits it);
    left-clicking a locked region stays on the map and emits `regionBlocked`
    for blocked SFX feedback. Fresh New Game starts remain on the Celtic Realm
    Map without forcing an immediate encounter.
  - Updated in-canvas tooltip action hints (`"Click to travel & enter battle"`,
    `"Click to travel • Double-click or Replay to revisit"`, `"Click to sail to
    the <Realm> Realm"`).
- **Verification (Clang 22.1.8 RelWithDebInfo, Ninja + `lld`, zero Wine):**
  - `realm-viewer-test`, `realm-viewer-visuals-test working/game-nocd`,
    `menu-realm-bridge-test`, `pure-native-grimoire-fmv-test working/game-nocd`:
    all **PASS** (offscreen).
  - `pure-native-campaign-test working/game-nocd` (extended Step 7 verifying
    hover-only PCX borders, locked tooltip preservation, single-click enemy
    walk-to-Region-Entry, owned walk-only + double-click replay, and locked
    click blocked SFX) and `mnm-native --native-campaign --silent-audio
    --smoke-test` under private `dbus-run-session` + `xvfb-run` + `llvmpipe`:
    **PASS**; visually verified clean no-hover (`08-celtic-clean-no-hover.png`),
    reachable frontier hover (`06-celtic-hover-tooltip.png`), and locked
    borderless tooltip (`09-celtic-locked-hover-tooltip.png`) captures.
  - `tools/audit-s8-readiness.py --media working/game-nocd --binary mnm-native --strict`:
    **PASS** (`0` violations); `./tools/original-manifest.sh verify`:
    **2,927/2,927**.
  - Scope boundary: pure-native Qt Realm Viewer presentation/interaction only;
    PE32 `live_equivalence` and `live_replacement` remain unpromoted.

## Pure-Native Realm Map Polish: Custom Cursors, In-Canvas Tooltips, UI SFX, Scaling & First-Time Tutorial Cards, 2026-12-23

Implemented the pure-native Realm Map polish bundle across `apps/qt-shell/` and
`tests/pure-native-campaign-test.cpp`:

- **Custom Animated Cursors, In-Canvas Hover Tooltips & Scaling Fidelity
  (`realm_viewer_widget.{hpp,cpp}`):**
  - Loaded installed `Bitmaps/cursors.bmp` + `CFG/cursors.cfg` animated cursor
    sequences via `LiveHudAssets` (`CURSOR_0` attack enemy frontier, `CURSOR_1`
    move owned/ship, `CURSOR_4` button select, `CURSOR_15` locked/blocked,
    `CURSOR_16` default pointer) and stepped cursor frames inside
    `advanceAnimation()`.
  - Added an in-canvas medieval gold-and-parchment hover tooltip card rendered
    directly onto the 800×600 Realm Map canvas for regions (with amber missing
    ingredient highlights) and chrome buttons, suppressing OS `QEvent::ToolTip`
    popups in `authenticChrome` mode while preserving accessible `toolTip()` text.
  - Added `setSmoothScaling(bool)` / `smoothScaling()` and `regionBlocked(...)`
    signal emission on locked-region activation.
- **Pure-Native Realm Map UI SFX & Live Preferences Sync
  (`pure_native_battle_audio.{hpp,cpp}`, `pure_native_battle_entry.{hpp,cpp}`,
  `pure_native_campaign.{hpp,cpp}`, `pure_native_campaign_battles.cpp`):**
  - Added an optional `AudioChannel` parameter to `PureNativeBattleAudio::playPe32SoundId`
    and exposed an opaque PIMPL `PureNativeUiAudio` adapter in
    `pure_native_battle_entry.{hpp,cpp}` so `mnm-pure-native-campaign` stays
    decoupled from battle/scene-session private headers.
  - Wired installed WAV cues (`822` default click, `821` region select, `808`
    page turn, `castFail` blocked) attenuated by `soundLevel` + `uiLevel`
    (including live `PreferencesWidget` slider previews) and propagated
    `PreferencesWidget::Scaling` (`Sharp`/`Integer` vs `Smooth`) live to
    `RealmViewerWidget`.
- **First-Time `realmviewtutorial.cfg` Speech Cards
  (`realm_viewer_assets.{hpp,cpp}`, `pure_native_campaign_state.hpp`,
  `pure_native_campaign_saves.cpp`, `pure_native_campaign_import.cpp`,
  `pure_native_campaign.{hpp,cpp}`, `pure_native_campaign_battles.cpp`):**
  - Added `loadRealmTutorialDialogs(...)` parsing installed
    `Interface/RealmViewer/realmviewtutorial.cfg` (`DIALOG_0..3`: *The Realm
    Map*, *The Portmanteau*, *Character Improvement*, *The Grimoire*) and
    rendered them sequentially through `NativeDialogueCardWidget` centered on
    the 800×600 Realm Map canvas with a `QEvent::Resize` event filter keeping
    alignment crisp across layout changes.
  - Persisted `realmTutorialSeen` (`"realm_tutorial_seen"`) in campaign JSON
    saves (defaulting legacy saves with completed regions and imported `.sav`s
    to seen; suppressed under `--smoke-test`).
- **Verification (Clang 22.1.8 RelWithDebInfo, Ninja + `lld`, zero Wine):**
  - `realm-viewer-test`, `realm-viewer-visuals-test working/game-nocd`,
    `menu-realm-bridge-test`, `pure-native-grimoire-fmv-test working/game-nocd`:
    all **PASS** (offscreen).
  - `pure-native-campaign-test working/game-nocd` (extended Step 6 covering
    custom cursors, `Sharp`/`Smooth` scaling toggle, UI SFX cues, in-canvas
    hover tooltip, and 4-card `realmviewtutorial.cfg` flow + JSON persistence)
    and `mnm-native --native-campaign --silent-audio --smoke-test` under private
    `dbus-run-session` + `xvfb-run` + `llvmpipe`: **PASS**; visually inspected
    `06-celtic-hover-tooltip.png` and centered `07-celtic-tutorial-card.png`.
  - `tools/audit-s8-readiness.py --media working/game-nocd --binary mnm-native --strict`:
    **PASS** (`0` violations across 308 scanned files);
    `./tools/original-manifest.sh verify`: **2,927/2,927**.
  - Scope boundary: pure-native Qt presentation and campaign state wiring only;
    PE32 `live_equivalence` and `live_replacement` remain unpromoted.

## Pure-Native Realm / Campaign Map Overhaul (`RealmViewerWidget` & `PureNativeCampaignWindow`), 2026-12-22

Overhauled the pure-native Realm / Campaign Map presentation, asset decoding,
and campaign progression wiring in `apps/qt-shell/`:

- **Authentic Realm Viewer Asset & Visual Decoding (`realm_viewer_assets.{hpp,cpp}`,
  `realm_viewer_visuals.{hpp,cpp}`):**
  - Preserved legacy preview `flagPosition` while exposing authentic `FP` header
    flagpole anchors (`+0x08/+0x0c`), four wizard standing slots (`+0x54`), and
    `Realms/{Celtic,Greek,Medieval}/RealmView.cfg` wizard/flag metadata.
  - Extended `loadRealmViewerVisuals` to optionally load installed ship regions
    (`Celtic 09`, `Greek 13..14`, `Medieval 17`), resolve bidirectional `FlagPath`
    road targets via silhouette endpoints, add shortest-path `findRealmTravelPath`,
    and compile all `flags.ani` flag (`0..37`) and wizard (`40..47`, `50..57`)
    sequences while preserving unused/malformed sequence skipping (`>= 58`).
- **Authentic Campaign Map Chrome, Flags, Wizards & Road Walking
  (`realm_viewer_widget.{hpp,cpp}`):**
  - Added opt-in `Campaign::authenticChrome` (preserving existing synthetic
    preview widget geometry/contracts by default) with exact `Chaos.exe`
    `0x0054fda7` top-right `Buttons.spr` bar (Options `12..14`, realm-aging
    Cornelius Character portrait `0..2`/`15..17`/`18..20`, Grimoire `3..5`,
    Spellbox `6..8`), collision-free top-center realm tabs (`PageUp`/`PageDown`),
    wide parchment region banner, and medieval gold `Spell Research`/`Main Menu`/
    `Enter`/`Sail` controls.
  - Rendered depth-sorted player green flags (`seq 0`), enemy banners
    (`seq 1..36`), standing/visiting wizard figures (`seq 40..47`/`50..57`) at
    clamped `FP` anchors, and smooth `.FP` road-walking animation for Cornelius
    with `shipTravelRequested` sailing support.
- **Branching Adjacency, Realm Conquest Unlocks, Ship Travel, Script Ingredients
  & Realm Options Mini Menu (`pure_native_campaign_state.{hpp,cpp}`,
  `pure_native_campaign_battles.cpp`, `pure_native_campaign.cpp`,
  `pure_native_campaign_saves.cpp`, `pure_native_campaign_import.cpp`,
  `pure_native_campaign_screens.cpp`):**
  - Fixed backwards flag selection (`completed ? 1 : 0` -> animated green flag
    `seq 0` on conquered regions, authentic `RealmView.cfg` enemy banners +
    defending wizard figures on frontier regions, clean parchment on distant
    unreached provinces without diagonal slash overlays).
  - Replaced linear region unlocking and premature Greek/Medieval unlocks with
    `canonicalInstalledCampaignTopology()` branching adjacency, realm-final
    conquest gating (`celtic-region-8` / `greek-region-12`), and playable exit
    ship sailing (`On to Aegea`, `On to Britannia`).
  - Scanned all 36 installed `*Script*.CFG` files via `assets::loadScenarioScript`
    to populate per-region ingredient hover checklists against owned ingredients,
    wired the Realm Map `Options` button to Campaign `MiniMenuWidget`, reset
    stale `auxiliaryReturnScreen_` on entering Main Menu / Realm Viewer, and
    persisted per-realm `player_locations` in campaign JSON saves.
- **Verification (Clang 22.1.8 RelWithDebInfo, Ninja + `lld`, zero Wine):**
  - `realm-viewer-test`, `realm-viewer-visuals-test working/game-nocd`,
    `menu-realm-bridge-test`, `pure-native-grimoire-fmv-test working/game-nocd`:
    all **PASS** (offscreen).
  - `pure-native-campaign-test working/game-nocd` (including new
    `testAuthenticRealmMapVisualsAdjacencyShipsAndIngredients`) and
    `mnm-native --native-campaign --silent-audio --smoke-test` under private
    `dbus-run-session` + `xvfb-run` + `llvmpipe`: **PASS**; visually inspected
    all 5 captures (Celtic start, Celtic walking, Celtic ship unlock, Greek
    arrival, Medieval arrival).
  - `tools/audit-s8-readiness.py --media working/game-nocd --binary mnm-native --strict`:
    **PASS** (`0` violations); `./tools/original-manifest.sh verify`:
    **2,927/2,927**.
  - Scope boundary: pure-native Qt Realm Viewer / campaign map presentation and
    state wiring only; PE32 `live_equivalence` and `live_replacement` remain
    unpromoted.

## Pure-Native Tutorial Mission Flow (`CelticScript9.CFG` & `mnm-native --native-tutorial`), 2026-12-16

Wired the interactive Celtic Region 9 Tutorial (`CelticScript9.CFG`) end-to-end
into the standalone pure-native Qt player (`mnm-native`):

- **Battle Tutorial & Interface Command Hooks (`apps/qt-shell/pure_native_battle.{hpp,cpp}`,
  `apps/qt-shell/pure_native_battle_entry.hpp`):**
  - Connected `PureNativeBattleWindow` player actions to `CampaignMissionSession`
    (`recordInterfaceCommand`, `recordTutorialCommand`, `setSelectedTutorialSpell`,
    `setSelectedCreatureType`, `setSelectedActor`) across all tutorial/EVT
    commands: `SPELL_SELECTED`, `SPELL_CAST`, `CREATURE_SELECTED`,
    `DRAG_SELECTION`, `MOVEMENT_ORDER`, `FLYING_ORDER`, `ATTACK_ORDER`,
    `ROOF_REMOVAL` (`R` shortcut / `toggleRoofRemoval`), and `MAP_ROTATED`.
  - Added embedded battle tutorial inspection & step helpers for automated
    integration tests.
- **Campaign Tutorial Entry, Persistence, Handoff & CLI (`apps/qt-shell/pure_native_campaign_state.{hpp,cpp}`,
  `apps/qt-shell/pure_native_campaign.{hpp,cpp}`, `apps/qt-shell/pure_native_campaign_entry.hpp`,
  `apps/qt-shell/native_main.cpp`):**
  - Added `PureNativeCampaignWindow::launchTutorial`, status-bar `"Tutorial"`
    button (`campaignTutorialButton`), authentic tutorial spellbox loadout
    (`Mandrake -> Brownie 1`, `Brimstone -> Fireball 71`, `Holly -> Zombie 14`,
    no synthetic opening dialogue override so `CelticScript9.CFG` `[EVENT_1]`
    Hermes dialogue displays natively), `tutorialCompleted` persistence in
    campaign JSON (`"tutorial_completed"`), and completion handoff modal into
    `celtic-region-1` (`RegionEntry`).
  - Added `--native-tutorial` mode flag to `mnm-native`.
- **Verification (Clang 22.1.8 RelWithDebInfo, Xvfb, zero Wine):**
  - `pure-native-campaign-test working/game-nocd` (including
    `testPureNativeTutorialFlowAndHandoff`): **passed** (`[EVENT_1]` Hermes
    greeting, `[EVENT_2]` zombie prompt, `SPELL_SELECTED`/`SPELL_CAST`/
    `ROOF_REMOVAL`/`MAP_ROTATED` hooks, `tutorialCompleted` JSON round-trip,
    Celtic Region 1 handoff modal, and `startTutorial` direct launch).
  - `pure-native-battle-test working/game-nocd`: **passed**.
  - `mnm-native --native-tutorial --battle-assets working/game-nocd --silent-audio --smoke-test`:
    **exit 0**.
  - `tools/audit-s8-readiness.py --binary mnm-native --strict`: **PASS**
    (`0` Wine/PE32 violations); `./tools/original-manifest.sh verify`: **2,927/2,927**.
  - Scope boundary: pure-native `apps/qt-shell/` tutorial UX, player-action
    mission hooks, CLI entry, and tests only; PE32 `live_equivalence` and
    `live_replacement` remain unpromoted.

## Lossless Original 1998 `0x17` Mid-Battle `.SAV` Resume (`MNMMIS01` Checkpoint Conversion & Qt Shell), 2026-12-16

Completed PE32 Parity Matrix Row 9 by extracting semantic mid-battle battle-world
state from original 1998 `0x17` `.SAV` files and converting them directly into
resumable native `MNMMIS01` v2 mission checkpoints:

- **Semantic `SavedWorld` Extraction (`assets/save_world.hpp`, `assets/save_world.cpp`):**
  - Added binary-verified `SavedWorldStateSlot` (`0x00465870`: `slot 0..7`,
    `isHuman`, 32-byte army `name` at `+0x4c`, `wizardIndex` at `+0x14c`) and
    `SavedWorldCreature` (`0x00524df0`: `creatureId`, `speciesId`, wizard
    `animationFile`, tile & fine world `(x, y, z)`, `facing` at `esi+0xe0`,
    current `health` at `esi+0xe4`, `maxHealth` at `s56[0]`, `manaFp8` at
    `esi+0xe8`, `maxMana` at `esi+0xec`, `owner` army slot at `esi+0x174`,
    `aiControlled`, and `summonerId`).
  - Raised `WorldLimits::records` default from `65,536` to `524,288` so full
    stitched campaign maps (e.g., `80×80×24 = 153,600` cells in real `Chaos.exe`
    saves) decode without artificial cell-count truncation.
- **Native `MNMMIS01` v2 Mid-Battle Checkpoint Importer
  (`apps/native-encounter/campaign_mission.{hpp,cpp}`):**
  - Added `CampaignMissionSession::applyOriginalSavedWorld` and
    `importOriginalBattleCheckpoint`, correlating `SavedWorldStateSlot` armies
    and `ScriptState::characters` (`creatureId -> name`), hydrating
    `ScenarioRunner` campaign EVT flags (`0..59`) and `completedRegions`,
    placing living wizards and creatures with exact PE32 HP/mana/facing/position,
    and skipping dead corpses (`health <= 0`).
  - Hardened `applyDeployment` against recycling reserved `ownerPlanner` /
    non-dynamic-summon slots.
- **Pure-Native Qt Campaign Shell Resume (`apps/qt-shell/pure_native_campaign_state.{hpp,cpp}`,
  `apps/qt-shell/pure_native_campaign.{hpp,cpp}`):**
  - Added `PureNativeCampaignWindow::importOriginalSaveAndResumeBattle` and
    updated `importOriginalSave`'s `NativeConfirmModal` to offer **"Resume Battle"**
    when a complete `0x17` `SavedWorld` is present (while preserving fail-closed
    strip-battle confirmation for synthetic/partial `worldTail` fixtures).
  - Fixed `resumeCheckpoint` region matching to recognize both display names and
    `"Region N"` metadata labels scoped to the checkpoint realm.
- **Combined-tree verification on `3de4c206d` (Clang 22.1.8 RelWithDebInfo + Debug ASan+UBSan, Xvfb, zero Wine):**
  - `assets/` CTest (`save-world-loader`, `save-campaign-loader`, `persistence-loaders`):
    **3/3 passed**, plus RelWithDebInfo and Debug ASan+UBSan verification on real
    `Chaos.exe` `.sav` files (`forest-post-load-presentation.sav`: 3 slots, 25
    creatures, Cornelius HP `151/200`, manaFp8 `12800`; `forest-combat-particles.sav`:
    3 slots, 25 creatures, Cornelius HP `200/200`, manaFp8 `12800`).
  - `apps/native-encounter/` `native-campaign-mission`: **passed** (including
    `testOriginalMidBattleSavCheckpointImport` and `testPe32WorldTickOrderInvariants`).
  - `apps/qt-shell/` `pure-native-campaign-test working/game-nocd` under Xvfb:
    **passed**, including end-to-end "Resume Battle" conversion and live battle
    initialization on real `Chaos.exe` `forest-post-load-presentation.sav`.
  - `tools/audit-s8-readiness.py --binary mnm-native --strict`: **PASS**
    (`0` Wine/PE32 violations); `./tools/original-manifest.sh verify`: **2,927/2,927**;
    marked Row 9 **Wired** in `research/runtime/pe32-parity-matrix.md`.
  - Scope boundary: pure-native `0x17` `.SAV` mid-battle world decoding,
    `MNMMIS01` v2 checkpoint conversion, and Qt shell resume only; PE32
    `live_equivalence` and `live_replacement` remain unpromoted.

## PE32 Original 1998 `.SAV` Campaign Semantics & One-Click `SaveLibrary` Import, 2026-12-16

Upgraded the original 1998 `.SAV` decoder, campaign importer, save library
inspector, and pure-native `Screen::SaveLibrary` UI with the static PE32
semantics recovered in `research/runtime/pe32-original-save-format.md`:

- **Campaign `ScriptState`, Rating & Battle Header Decoding
  (`assets/save_world.hpp`, `assets/save_campaign.cpp`,
  `game/persistence/campaign_import.{hpp,cpp}`):**
  - Decoded the `0x3268`-byte `ScriptState` block (`200 * 0x40` character roster
    slots with `valid`/`name`/`campaignStatus`/`creatureId`, `60` EVT flags, and
    `44` region-completion flags), `globals[0..5]` (`gameMode = globals[4]`),
    `ratingMax`/`ratingEarned` (`counters[0..1]` / `0x006e2034..0x006e2038`),
    and active-battle `activeBattleRegionId` / `activeBattlePrngSeed`
    (`worldGlobals[0..1]` / `0x00656620..0x00656624`).
  - Added `pe32RealmRegionFlagOffset` (`Celtic +0`, `Greek +8`, `Medieval +20`)
    and merged `ScriptState::completedRegionFlags` into native `CampaignRegion`
    completion alongside wizard region ownership.
- **Encrypted No-CD `.sav` Inspection in `SaveLibrary`
  (`game/persistence/save_library.cpp`):**
  - Added self-contained `tryUnpackNoCdSavContainer` (`0x004a1c00`, preserving
    the exact No-CD remainder-byte quirk at `0x004a1c90..0x004a1caf`, word-wise
    checksums, and raw/RLE/LZSS decompression) so `sniffSaveFormat` and
    `inspectSaveBytes`/`inspectSaveFile` recognize and validate both unpacked
    `SAV\0` (`.vas`) and real encrypted No-CD 1998 `.sav` files with realm and
    container-mode (`packed-sav` / `unpacked-vas`) metadata.
- **Pure-Native `SaveLibrary` One-Click Import & Rating Restoration
  (`apps/qt-shell/pure_native_campaign_state.{hpp,cpp}`,
  `apps/qt-shell/pure_native_campaign.{hpp,cpp}`):**
  - Auto-detected unpacked `SAV\0` vs packed No-CD `.sav` regardless of file
    extension, restored `Pe32CampaignRating{ratingMax, ratingEarned}` onto
    `CampaignProgression`, and applied cross-realm `ScriptState` `regions44`
    completion across Celtic/Greek/Medieval.
  - Extended `scanUnifiedSaveLibrary` to surface legacy `.sav` candidates from
    both `saveDir` and `assetsRoot/Save` (read-only external legacy saves disable
    Rename/Delete), added `"Import .sav..."` (`saveLibraryImportSavButton`), and
    wired selecting a `LegacySaves` entry to one-click `"Import .sav"` conversion
    into native `MNMCAMP` v6 + JSON.
- **Verification (Clang 22.1.8 RelWithDebInfo + ASan+UBSan, Ninja + `lld`, Xvfb + `llvmpipe`, zero Wine):**
  - `assets/` CTest (`save-world-loader`, `save-campaign-loader`,
    `persistence-loaders`): **3/3 passed**, plus offline verification of
    `save-campaign-loader-test` against real `Chaos.exe` LZSS `.sav` files
    (`forest-post-load-presentation.sav`, `forest-combat-particles.sav`).
  - `game/` CTest: **41/41 passed** (`native-campaign-import` and
    `native-save-library` also passed under Debug ASan+UBSan).
  - `apps/qt-shell/` `pure-native-campaign-test working/game-nocd` under Xvfb:
    **passed** (including packed `.sav` `SaveLibrary` discovery, `"Import .sav"`
    one-click import, rating restoration, and cross-realm `ScriptState` flags).
  - `tools/audit-s8-readiness.py --strict`: **PASS** (`0` Wine/PE32 violations);
    `./tools/original-manifest.sh verify`: **2,927/2,927** verified.
  - Scope boundary: pure-native `assets/`, `game/persistence/`, and
    `apps/qt-shell/` `.SAV` import and `SaveLibrary` UI only; PE32
    `live_equivalence` and `live_replacement` remain unpromoted.

## Pure-Native Gameplay Feel & QoL Polish (`apps/qt-shell/` + `apps/gameplay-hud/` + `apps/scene-session/`), 2026-12-16

Wired remaining pure-native battle and campaign QoL features end-to-end with
zero CPU readbacks and persisted `preferences.json` support:

- **Live Creature Title Nameplates (`apps/scene-session/encounter_hud_adapter.{hpp,cpp}`,
  `apps/qt-shell/pure_native_battle.cpp`):**
  - Added optional `showCreatureTitles` parameter to `paintEncounterOverlays`
    rendering shadowed wizard/creature nameplates above unit health bars and
    wired `PureNativeBattleWindow::creatureTitlesVisible_` live into viewport
    overlay painting.
- **Smooth 60 Hz Edge-Scrolling & Preferences Toggle
  (`apps/gameplay-hud/native_input_router.{hpp,cpp}`,
  `apps/qt-shell/preferences_widget.{hpp,cpp}`,
  `apps/qt-shell/pure_native_battle.cpp`,
  `apps/qt-shell/pure_native_campaign.cpp`):**
  - Upgraded `NativeInputRouter` default edge-scroll cadence from 30 Hz
    (`33 ms`, `16 px`) to 60 Hz (`16 ms` `Qt::PreciseTimer`, `8 px` step).
  - Added `PreferencesWidget::NativeOptions::{edgeScrolling, showPerformanceHud}`
    with checkboxes, live battle application, and `preferences.json` persistence.
- **Zero-Readback `F3` FPS / Frame-Time HUD, `Home` Wizard Snap & Fullscreen Sync
  (`apps/qt-shell/pure_native_battle.{hpp,cpp}`,
  `apps/qt-shell/pure_native_battle_entry.hpp`,
  `apps/qt-shell/pure_native_campaign.cpp`):**
  - Added mouse-transparent top-right `F3` performance overlay displaying
    rolling 60-frame FPS, p50/p95 frame time (ms), 20 Hz simulation tick &
    speed multiplier, active VSync/FPS cap, and GPU-direct (`0 rb`) status.
  - Added `Home` shortcut and `focusPlayerWizard()` to snap the camera back to
    the player's wizard.
  - Fixed `F9` and `applyNativeOptions` fullscreen toggling so both standalone
    and campaign-embedded battles toggle the true top-level window and sync
    `nativeOptions_.fullscreen` / `preferences.json`.
- **Verification (`Clang 22.1.8`, `Ninja`, `lld`, `RelWithDebInfo`,
  `-Wall -Wextra -Werror -pedantic`):**
  - `gameplay-hud-test` (`QT_QPA_PLATFORM=offscreen`), `pure-native-battle-test
    working/game-nocd` (isolated `xvfb-run`), `pure-native-campaign-test
    working/game-nocd` (isolated `xvfb-run`), `mnm-qt-shell` build, and
    `./tools/original-manifest.sh verify` (2,927/2,927): all **PASS**.
- **Scope boundary:** Pure-native Qt presentation, input routing, and
  preferences persistence only; `live_equivalence` and `live_replacement`
  remain unpromoted.

## Standalone Wine-Free `mnm-native` Executable & Fast-Path Routing, 2026-12-16

Added a dedicated standalone pure-native executable target (`mnm-native`) and
wired pure-native launcher routing so single-player campaign, skirmish battle,
and replay sessions build and run with zero Wine, PE32, `compat/`, `runtime/`,
or `PkgConfig::XCB` host linkage while preserving legacy multiplayer routing on
`mnm-qt-shell`:

- **Standalone Binary (`apps/qt-shell/native_main.cpp`,
  `apps/qt-shell/CMakeLists.txt`):**
  - Added `mnm-native` compiling only `native_main.cpp` and `gl_viewport.cpp`
    and linking strictly pure-native libraries (`mnm-pure-native-campaign`,
    `mnm-pure-native-battle`, `mnm-main-menu`, `mnm-renderer`, and Qt6).
  - Supports `--native-campaign` (default), `--native-battle`,
    `--battle-realm`, `--native-replay`, `--battle-assets`/`--assets`,
    `--campaign-saves`/`--save-dir`, `--no-battle-audio`/`--silent-audio`,
    `--fullscreen`, `--scaling`, `--software-rendering`, `--smoke-test`, and
    benchmark reporting while failing closed (exit `2`) with a redirect to
    `mnm-qt-shell` on legacy/hybrid flags (`--multiplayer`, `--live-menus`,
    `--resident-world`, etc.).
- **Launcher Fast Path & S8 Audit (`tools/run-qt-shell.sh`,
  `tools/run-native-game.py`, `tools/s8_readiness_audit.py`):**
  - Updated `tools/run-qt-shell.sh` to select and build `--target mnm-native`
    for pure-native modes (`--native-campaign`, `--native-battle`,
    `--native-replay`, `--battle-realm`) while keeping legacy/multiplayer modes
    on `mnm-qt-shell`.
  - Added `--native-replay` support and `mnm_native_prebuilt` doctor reporting
    to `tools/run-native-game.py` (`tests/test-native-player-launcher.py`).
  - Extended `tools/s8_readiness_audit.py` (`PURE_NATIVE_QT_TARGETS` and
    `FORBIDDEN_CMAKE_LINK_TOKENS`) to continuously enforce zero
    `mnm-world-rolling`/`PkgConfig::XCB`/`compat/`/`runtime/`/`wine` linkage on
    `mnm-native`.
- **Verification (Clang 22.1.8 RelWithDebInfo, Ninja + lld, Xvfb + `llvmpipe`):**
  - Built both `mnm-native` (`121 MB`) and `mnm-qt-shell` (`169 MB`) cleanly
    under `-Wall -Wextra -Werror -pedantic`.
  - `readelf -d mnm-native`: only 13 standard Qt6/OpenGL/C++ libraries (zero
    `libxcb`, zero `libQt6Sql`, zero Wine/PE32/compat/runtime).
  - `tools/audit-s8-readiness.py --media working/game-nocd --binary mnm-native --strict`:
    `PASS` (`241` pure-native sources, `5` pure-native Qt targets, `1` ELF
    binary, `0` violations).
  - Xvfb GUI smoke tests (`mnm-native --native-campaign ... --smoke-test` and
    `mnm-native --native-battle spellbook ... --smoke-test`): both exited `0`.
  - `tests/test-native-player-launcher.py` (`90/90` OK) and
    `tests/test-s8-readiness-audit.py` (`5/5` OK).
  - Scope boundary: standalone pure-native packaging and launcher routing only;
    no PE32 `live_equivalence` or `live_replacement` stage promotions claimed.

## Pure-native Installed UI Config Catalog (`UiConfigBundle`) Wiring, 2026-12-16

Wired `mnm-ui-config-catalog` (`assets/ui_config_catalog.{hpp,cpp}`) end-to-end
into the pure-native Qt shell (`apps/qt-shell/`) and animated cursor router
(`apps/gameplay-hud/`):

- **Build & Unified Asset Loader (`apps/qt-shell/CMakeLists.txt`,
  `apps/qt-shell/live_hud_assets.{hpp,cpp}`):**
  - Linked `mnm-ui-config-catalog` publicly into `mnm-main-menu`.
  - Replaced `LiveHudAssets`'s ad-hoc regex CFG parser with
    `mnm::assets::loadUiConfigBundle(store)` (with individual-CFG fallback for
    partial synthetic test roots), exposing `battletooltip.cfg`,
    `Spell Summaries.cfg`, `messages.cfg`, `battle defeat messages.cfg`
    (`formatBattleDefeatMessage`), `interface screens text.cfg`,
    `common dialog text.cfg`, `wizardface.cfg`, `mitt.cfg`, and `cursors.cfg`.
  - Added 40×40 tile slicing of installed `Bitmaps/cursors.bmp` (blue
    chroma-keyed) guided by `CFG/cursors.cfg` frames, hotspots, and delays.
- **Animated Cursors, Speechbox Geometry & Common Dialog Defaults
  (`apps/gameplay-hud/native_input_router.{hpp,cpp}`,
  `apps/qt-shell/native_dialogue_card.{hpp,cpp}`,
  `apps/qt-shell/native_confirm_modal.{hpp,cpp}`):**
  - Extended `NativeCursorSet` and `NativeInputRouter` with pure-Qt animated
    cursor frame sequences and 20 Hz tick-interval cycling (`delayTicks * 50 ms`).
  - Routed `NativeDialogueCardWidget::loadAssets` through
    `mnm::assets::loadSpeechBoxCatalog(store)` (all 33 boxes + `boxPos`/`strLen`)
    and `CFG/interface screens text.cfg` `STR_68` (`"Continue"`).
  - Routed `NativeConfirmModal::loadAssets` through
    `CFG/common dialog text.cfg` (`STR_00..03`, `STR_07`).
- **Quick Battle Defaults, Grimoire Ingredient Names & Battle/Campaign Strings
  (`apps/qt-shell/pure_native_quick_battle.{hpp,cpp}`,
  `apps/qt-shell/pure_native_grimoire_adapter.{hpp,cpp}`,
  `apps/qt-shell/pure_native_battle.{hpp,cpp}`,
  `apps/qt-shell/pure_native_campaign.{hpp,cpp}`):**
  - Grounded `createDefaultQuickBattleConfig` in installed
    `CFG/QuickBattleSetup.cfg` (`[DEFAULTS-SINGLE]`: mana 120, health 400,
    magicItems 15, selectionTime 200, talismans 3/3/3, gameTime 45, lives 1,
    placesOfPower 4, manaSprites 5, artefacts 5, controlLimit 20).
  - Wired `CFG/cursors.cfg` animated cursors, `CFG/messages.cfg` door/lock
    feedback, `CFG/battle defeat messages.cfg` defeat strings (`STR_00`/`STR_01`),
    `CFG/interface screens text.cfg` difficulty labels (`STR_79..82`), and
    `CFG/mitt.cfg` / `CFG/Spell Summaries.cfg` in `PureNativeGrimoireAdapter`.
- **Combined-tree verification (Clang RelWithDebInfo on `e389f7402`, Xvfb + `llvmpipe`, zero Wine):**
  - `pure-native-battle-test working/game-nocd`: passed (including
    `testUiConfigCatalogCursorsDialogueAndMessages`).
  - `pure-native-campaign-test working/game-nocd`: passed (including
    `testUiConfigBundleQuickBattleDefaultsAndDefeatText` and
    `testPe32ProgressionCharacterUpgradesRatingAndPortmanteau`).
  - `gameplay-hud-test` & `mnm-qt-shell`: built and passed cleanly.
  - `tools/audit-s8-readiness.py --media working/game-nocd --binary mnm-qt-shell --strict`:
    `PASS` (`0` Wine/PE32 violations); `./tools/original-manifest.sh verify`:
    `2,927` files verified.
  - Scope boundary: pure-native Qt shell UI config wiring only; no
    `live_equivalence` or `live_replacement` stage promotions claimed.

## Wire Exact PE32 Upgrade Curves, Campaign Rating, Wizard Level & Portmanteau Mode into Pure-Native Campaign UI, 2026-12-16

Replaced placeholder upgrade costs and rating tiers in the pure-native campaign
shell with the recovered static `Chaos.exe` (`40209ca7`) progression formulas
from `game/simulation/pe32_progression_rules.{hpp,cpp}` and
`game/simulation/grimoire_research.{hpp,cpp}`
(`apps/qt-shell/{pure_native_campaign_state.{hpp,cpp},pure_native_grimoire_adapter.{hpp,cpp},pure_native_campaign.{hpp,cpp}}`):

- **Exact Character Screen Upgrade Curves (`0x004b5d10`):**
  - Replaced hardcoded `{10, 20, 30, 40, 50}` in
    `PureNativeCampaignWindow::buildCharacterModel()` with
    `PureNativeCampaignState::characterUpgradeCosts(statIndex)` powered by
    `game::canonicalPe32CharacterUpgradeSpec` and
    `game::pe32CharacterUpgradePrice` (Mana `50->200` step 5 starting at `11, 13`,
    Health `100->800` step 20 starting at `5`, Control `10->40` step 1 starting
    at `10`, Talismans `1->7` step 1 starting at `64, 100`).
  - Enabled `UpgradePricingMode::pe32CharacterScreen` on `CampaignProgression`
    and progressed `CharacterScreenWidget::portraitIndex` across realms (`0..2`).
- **Exact PE32 Campaign Rating (`0x00474571` / `0x00474b60`) & Wizard Level (`0x00593a90`):**
  - Wired `settlement.maxRegionExperience` into `recordBattleOutcome()` so
    `Pe32CampaignRating` accumulates exact `ratingMax += 4 * maxRegionXp` and
    `ratingEarned += (difficulty + 1) * earnedXp`, preserved `campaignRating`
    across `syncProgressionFromUiState()` and cold campaign JSON saves
    (`pe32_rating_max`, `pe32_rating_earned`), and surfaced exact
    `Rating: <Tier> (<pct>%)` in `RealmViewerWidget`, `CharacterScreenWidget`,
    and `BattleResultWidget`.
  - Loaded `[MANA_SYSTEM]` / `[WIZARD_LEVEL]` (`SPUpgradeLevel = 4,8,14,20,28`)
    directly from installed `CFG/Encrypted/chaos.cfg` via
    `loadPe32ManaSystemRulesFromAssets()` and exposed
    `PureNativeCampaignState::wizardLevel()` (`Levels 1..6`).
- **PE32 Free Portmanteau Spell Discovery (`SpellBox.CPP`):**
  - Threaded `game::SpellDiscoveryMode` (`nativeXpResearch` /
    `pe32FreePortmanteau`) through `PureNativeGrimoireAdapter`,
    `PureNativeCampaignWindow::setSpellDiscoveryMode()`, and campaign JSON
    persistence.
- **Combined-tree verification on `5841a89a7` (Clang 22.1.8 RelWithDebInfo, Xvfb + `llvmpipe`):**
  - `pure-native-campaign-test` (extended with
    `testPe32ProgressionCharacterUpgradesRatingAndPortmanteau`) and
    `pure-native-grimoire-fmv-test`: **all PASS**.
  - `mnm-qt-shell` build and `tools/audit-s8-readiness.py --binary mnm-qt-shell --strict`:
    **PASS** (`237` sources, `1` ELF binary, `0` Wine/PE32 violations).
  - `./tools/original-manifest.sh verify`: **2,927/2,927** verified. No PE32
    `live_equivalence` or `live_replacement` stage promotions claimed.

## Pure-native Unified Save, Checkpoint & Replay Library Wiring, 2026-12-16

Wired `mnm-save-library` (`game/persistence/save_library.{hpp,cpp}`) end-to-end
into the pure-native Qt battle and campaign shells (`apps/qt-shell/`), and
updated `MNMMIS01` mission checkpoint inspection to support v2 door snapshots
(`c0e0ea00d`):

- **Save Library & `MNMMIS01` v2 Door Support (`game/persistence/save_library.cpp`,
  `apps/qt-shell/CMakeLists.txt`, `apps/qt-shell/pure_native_battle_replay.cpp`,
  `apps/qt-shell/pure_native_campaign_state.{hpp,cpp}`):**
  - Extended `inspectMissionCheckpointBytes` to validate both `MNMMIS01` v1 and
    v2 (`doorsTriggered` + `MNMDR01\0` door snapshot blob via
    `decodeDoorSystemState`, populating `doorCount`).
  - Routed `scanSavedBattleReplays(...)`, campaign save/delete/rename/export
    (with atomic validated `MNMCAMP` v6 `.mnmc` sidecars), and rolling campaign
    autosaves (`saveDir/autosaves/autosave-1..3`) through `mnm::game::scanSaveDirectory`,
    `atomicWriteSaveBytes`, `renameSaveEntry`, `deleteSaveEntry`, and
    `exportSaveEntry`.
  - Added `scanUnifiedSaveLibrary(...)`, `loadPureNativeCampaignFromMnmc(...)`,
    and `formatSaveLibraryDetail(...)` surfacing valid campaigns, autosaves,
    battle/mission checkpoints, replays, legacy `.sav` candidates, corrupt/invalid
    files, and skipped symlinks.
- **In-Battle Quick-Save (`F5`), Quick-Load (`F8`) & Checkpoint Validation
  (`apps/qt-shell/pure_native_battle_entry.hpp`,
  `apps/qt-shell/pure_native_battle.{hpp,cpp}`):**
  - Added `quickSaveCheckpoint`, `quickLoadCheckpoint`, `availableCheckpoints`,
    `checkpointDir`, `F5`/`F8` shortcuts, `inspectSaveFile` pre-load validation
    in `file(false)` and `loadMissionCheckpointFrom(...)`, and self-contained
    `MNMBAT01` profile recovery in `EncounterScene::openMissionUnique` /
    `openMissionFromBytes` (`apps/scene-session/encounter_scene.cpp`).
- **Unified Save Library Browser & Rolling Mission Autosaves
  (`apps/qt-shell/pure_native_campaign.{hpp,cpp}`):**
  - Added `Screen::SaveLibrary` (`openSaveLibrary`, category filter, FNV-1a64
    metadata detail panel, Open/Load/Resume/Watch, Rename, Export, Delete with
    `NativeConfirmModal` confirmation, and corrupt-file cleanup), Replay Browser
    Delete action, `resumeCheckpoint(...)`, and rolling mission-entry/completion
    autosaves under `saveDir/autosaves`.
- **Combined-tree verification (Clang 22.1.8 RelWithDebInfo on `b2c26b20b` / rebased on disjoint `96b25e8b1`, Xvfb + `llvmpipe`, zero Wine):**
  - `save-library-test`: passed.
  - `pure-native-battle-test working/game-nocd`: passed (including
    `testQuickSaveLoadAndCheckpointValidation`).
  - `pure-native-campaign-test working/game-nocd`: passed (including
    `testUnifiedSaveLibraryAutosavesAndCheckpoints`).
  - `pure-native-battle-replay-test working/game-nocd`: passed.
  - `tools/audit-s8-readiness.py --media working/game-nocd --binary mnm-qt-shell --strict`:
    `PASS` (`237` sources, `1` ELF binary, `0` Wine/PE32 violations).
  - `tests/test-native-player-launcher.py`: `89/89` passed;
    `./tools/original-manifest.sh verify`: `2,927` files verified.
  - Scope boundary: pure-native Qt shell persistence and SaveLibrary wiring
    only; no `live_equivalence` or `live_replacement` stage promotions claimed.

## Pure-native Interactive Door & Gate Cursors, Contextual Feedback & Gate SFX, 2026-12-16

Wired `EncounterScene` interactive doors/gates into `PureNativeBattleWindow`
(`apps/qt-shell/pure_native_battle.{hpp,cpp}`):

- **Door Event Sync, Contextual Feedback & SFX:** Added
  `PureNativeBattleWindow::syncMissionDoorEvents()` to observe newly appended
  `EncounterMissionStatus::doorEventHistory` entries on every tick and adjacent
  right-click, playing existing `BattleAudioCue::{bury, itemPickup, castFail}`
  cues (without modifying `pure_native_battle_audio.{hpp,cpp}`) and surfacing
  clear status text (`"Locked ..."`, `"Unlocked ..."`, `"Opened ..."`,
  `"Closed ..."`, `"Destroyed ..."`).
- **Right-Click Dispatch & Test Helpers:** Extended `handleOrderClick()` to
  recognize `pickDoor()` targets for immediate contextual feedback, and added
  forwarding helpers `spawnDoor()`, `grantMissionItem()`, and
  `centerCameraOnCell()`.
- **Verification on combined `master` (`c420e8fd8`, headless Xvfb + `llvmpipe`):**
  Added `testInteractiveDoorCursorsFeedbackAndAudio` to
  `tests/pure-native-battle-test.cpp`; verified `pure-native-battle-test`,
  `pure-native-campaign-test`, and `mnm-qt-shell` build and pass cleanly. No
  PE32 `live_equivalence` or `live_replacement` status was promoted.

## Pure-native World Object Cursors, Interaction Feedback & Mission Loot Carryover, 2026-12-15

Wired the interactive world objects, item pickups, and mission portal exit backend
(`22b04f9a9`) end-to-end into `NativeInputRouter`, `PureNativeBattleWindow`, and
`PureNativeCampaignWindow` (`apps/gameplay-hud/native_input_router.{hpp,cpp}`,
`apps/qt-shell/pure_native_battle_entry.hpp`, `pure_native_battle.{hpp,cpp}`,
`pure_native_campaign_state.{hpp,cpp}`, `pure_native_campaign.{hpp,cpp}`):

- **Contextual World-Object & Portal Cursors (`NativeInputRouter` + `PureNativeBattleWindow`):**
  Added optional `ViewportPickAdapter::resolveContextCursor` and connected it to
  `resolveEncounterHoverHint(...)` so hovering chests displays installed
  `chest.cur` (`CursorKind::openChest`), pickups display `object.cur`
  (`CursorKind::pickupObject`), destructibles display `attack.cur`, and open
  mission portals display `move.cur`/`select.cur`. Added `toWidgetPoint(...)`
  and contextual right-click feedback (`"Opening ..."`, `"Collecting ..."`,
  `"Attacking ..."`, `"Entering portal ..."`).
- **Mission Reward Audio & Portal-Exit Feedback:** `PureNativeBattleWindow::stepSession()`
  now observes newly appended `EncounterMissionStatus::rewardHistory` entries
  (playing `teleport` on portal open, `victory` on portal exit, and `itemPickup`
  on scripted XP/ingredient awards without double-firing on physical pickups),
  and `display()` preserves portal-exit victory text.
- **Campaign Mission Loot Persistence (`MNMCAMP` v6):** Added
  `PureNativeMissionOutcomeCarryover` / `CampaignMissionLoot` so
  `PureNativeCampaignWindow::finishActiveBattle(...)` harvests collected
  `awardedIngredients`, `gainedItems`, `scriptedExperience`, and `exitedViaPortal`
  from the active battle into `CampaignProgression::settleMission(...)`,
  surfaces `"Mission quest bonus"` and portal-exit summary text in
  `BattleResultWidget`, and carries unlocked ingredients into subsequent battle
  loadouts and cold `MNMCAMP` v6 saves.
- **Verification:** Added `testWorldObjectCursorsAndInteraction` to
  `tests/pure-native-battle-test.cpp` and `testMissionLootAndPortalCarryover` to
  `tests/pure-native-campaign-test.cpp`; verified `pure-native-battle-test`,
  `pure-native-campaign-test`, and `mnm-qt-shell` build and pass on combined
  `master` (`e53e6976a`). No PE32 `live_equivalence` or `live_replacement` status
  was promoted.

## Pure-native `MNMREP01` Battle Replay Recorder, Keyframe Scrubber & Campaign Replay Browser, 2026-12-15

Wired the Qt-free `MNMREP01` replay library (`game/persistence/battle_replay.*`)
end-to-end into `EncounterScene`, `PureNativeBattleWindow`, `PureNativeCampaignWindow`,
and the `mnm-qt-shell` CLI:

- **Camera-independent semantic command codec & controller
  (`apps/qt-shell/pure_native_battle_replay.{hpp,cpp}`,
  `apps/scene-session/encounter_scene.{hpp,cpp}`):**
  - Added versioned little-endian `RCMD` v1 encoding/decoding for resolved
    semantic battle commands (`castSpell`, `castAtCell`, `moveGroup`,
    `targetGroup`, `stopGroup`, `ackDialogue`) with strict bounds validation
    and fail-closed error handling.
  - Added `EncounterScene::requestGroupTarget`, `encodeReplaySnapshot`,
    `openMissionFromBytes`, and `setCamera` so both skirmish/realm (`MNMBAT01`)
    and scripted campaign mission (`MNMMIS01`) snapshots round-trip in memory
    while preserving free camera placement across keyframe seeks.
  - Added `BattleReplayController` supporting live recording (automatic tick-0
    snapshot + periodic 60-tick keyframe checkpoints + non-destructive mid-battle
    export) and deterministic playback (`BattleReplayPlayer` input replay,
    checkpoint + final-tick FNV-1a state-hash verification, and keyframe seek
    planning).
- **Battle Window Recorder & Read-Only Replay Viewer UI
  (`apps/qt-shell/pure_native_battle.{hpp,cpp}`,
  `apps/qt-shell/pure_native_battle_entry.hpp`, `apps/qt-shell/main.cpp`):**
  - Live battles automatically record semantic player inputs and keyframes,
    expose a `Save Replay` (`.mnr`) button, and auto-save completed embedded
    battles into `<saveDir>/replays/`.
  - Added the Replay Viewer transport bar (`replayBar`: `Play`/`Pause`,
    `Step +1`, `Restart`, timeline `QSlider` scrubber, tick/time readout,
    `0.5x`/`1x`/`2x`/`4x` speed selector, `Verified`/`Desync` hash badge, and
    `Open Replay...`) plus `--native-replay <file.mnr>` CLI launch.
  - Replay Viewer blocks battle-mutation orders/casts while keeping free camera
    pan/rotate, minimap navigation, unit inspection, and audio toggles active.
- **Campaign Replay Browser (`apps/qt-shell/pure_native_campaign.{hpp,cpp}`):**
  - Added a `Replays` button and `Screen::Replays` browser listing valid `.mnr`
    files in `<saveDir>/replays/` via `scanSavedBattleReplays` (skipping
    symlinks/corrupt files), launching embedded Replay Viewer sessions with
    `Return to Replays`.
- **Combined-tree Xvfb verification (Clang 22.1.8 + `lld` + `ccache`, `RelWithDebInfo` on `22b04f9a9`):**
  - `pure-native-battle-replay-test working/game-nocd`: passed (`RCMD` v1
    round-trip & negative controls, live 45-tick recording with summon + move +
    3 keyframes, `.mnr` save/reload, read-only cast block, free camera
    preservation across keyframe seeks, bit-exact final state hash verification,
    and symlink-safe directory scan).
  - `pure-native-battle-test working/game-nocd` and
    `pure-native-campaign-test working/game-nocd` (extended with embedded save ->
    Replay Browser -> Watch Replay -> seek -> Return to Replays): both passed.
  - `mnm-qt-shell --native-campaign --smoke-test`, `89/89`
    `tests/test-native-player-launcher.py`, and `./tools/original-manifest.sh verify`
    (`2,927` files): all passed. No PE32 `live_equivalence` or `live_replacement`
    stage was promoted.

## Pure-native Control Groups & Idle-Creature Cycling in PureNativeBattleWindow, 2026-12-15

Wired `mnm::hud::ControlGroupManager` and idle-creature cycling end-to-end into
`PureNativeBattleWindow` (`apps/qt-shell/pure_native_battle.{hpp,cpp}`):

- **Hotkeys & HUD chips:** Connected `NativeInputRouter`'s
  `controlGroupAssignRequested` (`Ctrl+1..9`, `Ctrl+Shift+1..9` append),
  `controlGroupRecallRequested` (`Alt+1..9`, rapid double-tap camera focus),
  and `cycleIdleCreatureRequested` (`Tab`), along with `GameplayHudWidget`'s
  `controlGroupSelected` (`hudControlGroup_1..9` chips) and
  `cycleIdleCreatureRequested` (`hudIdleCreaturesButton`).
- **Live pruning, snapshot sync & lifecycle:** `refreshHudOnly()` now prunes
  dead units via `ControlGroupManager::prune(snap)`, populates
  `HudSnapshot::controlGroupCounts`, `activeControlGroup`, and
  `idleCreatureCount` (scoped to local player-owned creatures so allied AI
  teammates in multi-wizard battles are excluded), rejects non-friendly units
  from control group assignment, centers the camera on group centroid
  (`ControlGroupManager::centroidOf`) on double-tap recall or on the selected
  idle creature on `Tab` / `Idle (N)`, and resets groups cleanly on `start()`
  (new battle / restart / load). Also fixed an inverted `c.world.relation[0][owner]`
  team fallback check (`!= 0` instead of `== 0`) in `EncounterScene::battle()`
  that classified enemy units in legacy 2-wizard battles as allied.
- **Verification:** Extended `tests/pure-native-battle-test.cpp` with
  `testControlGroupsAndIdleCycling` covering summon -> `Idle (N)` / `Tab`
  cycling, `Ctrl+1` assign, `Ctrl+Shift+1` append, `Alt+1` recall + double-tap
  camera centering, HUD chip recall, enemy assignment rejection, active-order
  idle filtering, and new-battle reset. Verified `pure-native-battle-test`,
  `pure-native-campaign-test`, and `mnm-qt-shell` build cleanly on combined
  `master` (`ab1492f81`). No PE32 `live_equivalence` or `live_replacement`
  status was promoted.

## Wire 2..8-Wizard Multi-Faction Skirmish & Installed Multiplayer Map Catalog into `EncounterScene`, HUD & Quick Battle, 2026-12-15

Wired the 2..8-wizard FFA/team backend (`e4276867b`) and installed
`Realms/Multiplayer/Multiplayer.cfg` catalog (`baaedec01`) end-to-end through
`EncounterScene`, `EncounterHudAdapter`, `PureNativeBattleWindow`, and
`PureNativeCampaignWindow` Quick Battle setup:

- **Stitched Multiplayer Terrain Resolution & 2..8-Wizard `EncounterScene`
  (`apps/native-encounter/encounter.hpp`, `apps/native-encounter/realm_battle.cpp`,
  `apps/scene-session/encounter_scene.{hpp,cpp}`):**
  - Populated `Profile::terrainSpriteDir` from `RegionRecipe::{spritePath,path}`
    during `decodeRealmBattleInputs` and used it in `realmSceneManifest(...)` so
    stitched `Multiplayer/REGION<id>` arenas (and cold-reopened checkpoints)
    resolve their exact `Terrain.{spr,ttd}` / `terrain.ani` directories without
    any wire-format change.
  - Generalized `EncounterScene::battle()` from hardcoded 2-wizard checks to
    2..8 wizards with `BattleWizardSummary` (`slot`, `team`, `human`, `alive`,
    `health`, `maxHealth`, `mana`, `name`), `evaluateBattleOutcome(c, 0)` team
    victory/defeat semantics, `BattlePower::{controllingOwner,contested}`, and
    shared teammate sight in `updateMinimapVisibility(...)`.
- **8-Faction HUD & Battlefield Overlay Coloring
  (`apps/scene-session/encounter_hud_adapter.cpp`):**
  - Added 8-player faction palette coloring (`#4fcaff` player, `#5ee0a0` allied
    teammates, 7 distinct hostile colors) for unit health bars, Place of Power
    diamonds, and multi-wizard ground rings, plus team-aware HUD visibility,
    teammate-friendly classification, and rival/ally objective summaries.
- **Installed Multiplayer Maps & 2..8-Wizard Quick Battle UI
  (`apps/qt-shell/CMakeLists.txt`, `pure_native_scenarios.{hpp,cpp}`,
  `pure_native_quick_battle.{hpp,cpp}`, `pure_native_battle_entry.hpp`,
  `pure_native_battle.{hpp,cpp}`, `pure_native_campaign.{hpp,cpp}`):**
  - Linked `mnm-multiplayer-catalog` into `mnm-pure-native-battle` and surfaced
    all verified installed `Multiplayer.cfg` skirmish arenas in
    `discoverPureNativeScenarios` / `catalogQuickBattleMaps` under a new
    `QuickBattleRealmFilter::Multiplayer` (`"Multiplayer Maps"`) filter.
  - Added `Wizards (2..8)` and `Teams (Free-for-All / 2 Teams / 1 vs All AI)`
    controls to Quick Battle setup, unlocked slots 2–3 in
    `SinglePlayerBattleWidget`, forwarded `multiplayerRegionId` and
    `wizards` (`2..8`) into `RealmBattleRequest`, and scaled initial guards and
    pool capacity cleanly up to 8 wizards.
- **Headless verification (Clang 22.1.8 Release + `lld` + `ccache`, `xvfb-run` + `llvmpipe`):**
  - `realm-battle-scene-test`: passed (`multi_wizard_mp=ok`, verified 4-wizard
    2v2 teams with allied HUD/cold save-reopen and 8-wizard FFA on stitched
    `Multiplayer/REGION1`).
  - `encounter-hud-test`: passed (`3/3`).
  - `pure-native-campaign-test` (re-run on combined tree `23e096f15`) &
    `pure-native-battle-test`: passed (verified installed Multiplayer map
    discovery, Quick Battle `Multiplayer` filter + `Wizards 2..8` + `Teams` UI,
    and live embedded 4-wizard 2v2 Multiplayer battle launch).
  - `./tools/original-manifest.sh verify`: `2,927` original files verified.
  - Scope boundary: pure-native scene/HUD/Quick Battle integration only; PE32
    `live_equivalence` / `live_replacement` remain unpromoted.

## Pure-native Grimoire dynamic stats, Spell Research, CampaignProgression (`MNMCAMP` v6) & FMV cutscenes, 2026-12-15

Wired the headless S7 `CampaignProgression`, `GrimoireCatalog`/`GrimoireStatTable`
(`~D` dynamic stats), `GrimoireKnowledgeBook`, and `SpellRecipeCatalog` + `researchSpell`
engine into `PureNativeCampaignWindow` alongside a pure-native `FMV/*.avi` cutscene
screen (`PureNativeFmvWidget` backed by `NativePlayback`):

- **Grimoire dynamic `~D` stats & knowledge filtering (`apps/qt-shell/grimoire_widget.{hpp,cpp}`, `apps/qt-shell/pure_native_grimoire_adapter.{hpp,cpp}`):**
  - Added pure-presentation `setDynamicStatValues` and `setUnlockedEntries` to
    `GrimoireWidget` (leaving legacy `liveCampaignReader` behavior untouched).
  - `PureNativeGrimoireAdapter` loads `Interface/Grimoire/Grimoire.txt`,
    `CFG/Encrypted/{spells,creature,HTH,mitems}.cfg`, and `CFG/Spell Summaries.cfg`,
    resolving all `321/321` installed `~D` dynamic stat directives (replacing `—`
    placeholders with live Mana Cost, Health, HTH, LRC, speeds, etc.) and mapping
    `MNMCAMP` v6 `CampaignGrimoireEntry` records to `GrimoireWidget` chapter/section
    levels (`~L0`/`~L1`).
- **Live Spell Research & `MNMCAMP` v6 campaign persistence (`apps/qt-shell/pure_native_campaign_state.{hpp,cpp}`, `apps/qt-shell/pure_native_campaign.{hpp,cpp}`):**
  - Enabled `RealmViewerWidget::AuxiliaryAction::SpellResearch` and wired
    `SpellResearchWidget` directly to `listSpellResearchCandidates` and `researchSpell`
    (deducting XP, unlocking spells and Grimoire entries, feeding researched spells into
    `resolveBattleLoadout()`, and persisting the embedded `CampaignProgression` losslessly
    via base64 `MNMCAMP` v6 inside schema-v1 campaign JSON saves).
  - Enhanced `BattleResultWidget` victory/defeat summaries with newly discovered Grimoire
    entry counts, gained ingredients, realm transition triggers, and a Grand Victory
    `"Campaign Complete — Master of Magic & Mayhem"` summary on conquering Dinas Emrys.
- **Pure-native FMV cutscene player (`apps/qt-shell/pure_native_fmv_widget.{hpp,cpp}`):**
  - Added `PureNativeFmvWidget` wrapping `NativePlayback` to play installed
    `FMV/{Intro0,Intro1,Celtic,Greek,Medieval}.avi` sequences (with Space/Click clip
    advance, Escape skip-all, automatic campaign music muting/restoration, and
    `--smoke-test` bypass).
- **Verification (Clang 22.1.8 Release, `-Wall -Wextra -Werror -pedantic`):**
  - `ctest` offscreen (`qt-grimoire`, `qt-spell-research`, `qt-menu-campaign-grimoire`): `3/3` passed.
  - `pure-native-grimoire-fmv-test working/game-nocd` (offscreen): all checks passed
    (`148` sections, `321/321` dynamic stats resolved, live Spell Research + `MNMCAMP` v6
    save/reload round-trip, `Intro0 -> Intro1 -> MainMenu`, `Celtic.avi -> RealmViewer`,
    and Dinas Emrys campaign completion).
  - `pure-native-campaign-test working/game-nocd` (Xvfb software OpenGL): all checks passed.
  - `mnm-qt-shell --native-campaign --battle-assets working/game-nocd --smoke-test`: exit `0`.
  - `tests/test-native-player-launcher.py`: `89/89` passed.
  - `./tools/original-manifest.sh verify`: `2,927/2,927` verified.
- **Scope boundary:** Pure-native Qt campaign shell wiring and native Spell Research XP
  policy only; original PE32 spell-research cost parity and `live_equivalence` /
  `live_replacement` remain unpromoted.

## Pure-native LoadGame Original .sav Importer (MNMCAMP v6), Native Preferences & Mini-Menu Pause/Suspend, 2026-12-15

Completed pure-native campaign wiring on top of `PureNativeCampaignWindow`
(`apps/qt-shell/load_game_widget.*`, `preferences_widget.*`,
`pure_native_campaign.*`, `pure_native_campaign_state.*`,
`pure_native_battle.*`, `pure_native_battle_entry.hpp`):

- **Original `.sav` / MNMCAMP v6 Importer (`LoadGameWidget`):** Added opt-in
  `"Import Original .sav"` button (`loadGameImportSav`) in `LoadGameWidget`
  and wired `importOriginalCampaignSaveFile` +
  `savePureNativeCampaignWithMnmcamp` in `PureNativeCampaignWindow` (decoding
  packed `.sav` and unpacked `.vas` via `decodePackedContainer(noCdSave)` ->
  `decodeSavedGame` -> `decodeSavedCampaign` -> `game::importOriginalCampaign`
  with MNMCAMP v6 round-trip verification and `.mnmc` sidecar persistence).
  Active-battle `.sav` files fail closed by default and surface a
  `NativeConfirmModal` prompt to strip active battle state and import campaign
  progress only.
- **Native Preferences Controls (`PreferencesWidget`):** Added opt-in
  pure-native controls for Scaling (`Sharp`/`Smooth`/`Integer`), Fullscreen,
  and Campaign Difficulty (`0..3`), persisted atomically in
  `<saveDir>/preferences.json` (excluded from `listPureNativeCampaignSaves`),
  inherited by `RegionEntryWidget` and newly launched battles, and applied
  live to mounted `PureNativeBattleWindow` viewports and window fullscreen
  state.
- **In-battle Pause & Input Suspension (`MiniMenuWidget`):** Opening
  `MiniMenuWidget` from an active pure-native battle now pauses the battle
  clock and suspends `NativeInputRouter` input, restoring both cleanly on
  `resumeActiveBattle()`, and preserves `auxiliaryReturnScreen_` across
  in-battle Save/Delete/Load refreshes.
- **Verification:** Combined-tree `pure-native-campaign-test`,
  `pure-native-battle-test`, `menu-preferences-controller-test`,
  and `menu-storage-bridge-test` passed on `master` (`3118cc7e0`). No PE32
  `live_equivalence` or `live_replacement` status was promoted.

## Pure-native Quick Battle setup screen & skirmish configurator, 2026-12-15

Replaced the immediate hardcoded Quick Battle jump in
`apps/qt-shell/pure_native_campaign.cpp` with a full pure-native Quick Battle
setup flow reusing the installed-artwork `SinglePlayerBattleWidget`,
`MapSelectionWidget`, and `QuickBattleResultWidget` screens alongside a
dedicated pure-native skirmish model (`apps/qt-shell/pure_native_quick_battle.{hpp,cpp}`):

- **Realm & map selection:** `SinglePlayerBattleWidget`'s Map button opens
  `MapSelectionWidget` populated from `catalogQuickBattleMaps` across Celtic,
  Greek, Medieval, and Legacy 32x32 modes with transactional realm filtering
  and draft preservation on Cancel.
- **Skirmish configurator & live spec wiring:** Added controls for Realm
  filter, Species Roster presets (`Map Default`, `All 23 Species`,
  `Classic 9 Ground`, `Celtic Woodland`, `Mythic Flyers & Giants`,
  `Undead Legion`, and validated `Custom CSV`), Difficulty (`Initiate`..`Wizard`),
  Spellbook/Mod-Mode (`Full Spellbook`, `Classic Realm`, `Places of Power`, and
  Legacy 32x32 modes), Starting Mana (bidirectionally synced with the
  `SinglePlayerBattleWidget` Mana slider with extended 200..1000 MP support),
  Seed, Commander Orders toggle, wizard portraits/colours from installed
  `wizardnames.cfg` + SPR sheets, and Law/Neutral/Chaos talisman + magic item +
  control-limit sliders.
- **Battle spec overrides & results loop:** Extended
  `PureNativeEmbeddedBattleSpec` / `PureNativeBattleOptions` with explicit
  overrides (`startingManaOverride`, `poolCapacityOverride`,
  `fullSpellbookOverride`, `strategicAiOverride`, `powerPointsOnlyOverride`,
  `commander`, `exitButtonText`), guarded custom-roster initial spawns against
  non-combat scout species `22` (Eye), wired `NativeConfirmModal` on Return to
  Setup, and routed Quick Battle completion to `QuickBattleResultWidget`
  (`Continue` back to Setup preserving draft, `Quit` back to Main Menu).
- **Verification:** `pure-native-campaign-test`, `pure-native-battle-test`,
  `single-player-battle-test`, `map-selection-test`, `quick-battle-result-test`,
  and `mnm-qt-shell --native-campaign --smoke-test` all passed on combined
  `master` (Apple M1 OpenGL G13G B1 on private 1440x1000 KWin + rootful
  Xwayland, zero crashes).

## Pure-native HUD control groups / idle cycling and launcher `.sav` importer + `--doctor` preflight, 2026-12-15

Closed the remaining pure-native RTS HUD gaps in `apps/gameplay-hud/` and added
an offline original `.sav`/`.vas` campaign importer, readiness doctor, and
clean launch shortcuts to `tools/run-native-game.py` & `run-native.sh`:

- **Control groups & idle-creature cycling (`apps/gameplay-hud/`):**
  - Added pure-C++ `ControlGroupManager` (`apps/gameplay-hud/control_groups.{hpp,cpp}`)
    supporting groups `1..9` (`assign`, `append`, `prune`, `recall`, `groupCounts`,
    `firstGroupFor`, `centroidOf`) and deterministic round-robin
    `idleFriendlyCreatures` / `cycleIdleCreature` over semantic `HudSnapshot` units.
  - Extended `NativeInputRouter` with `Ctrl+1..9` assign, `Ctrl+Shift+1..9`
    append, `Alt+1..9` recall (with 400 ms double-tap camera focus), optional
    `setControlGroupDigitMode(bool)` (preserving default `1..9` spell hotkeys),
    and `Tab` idle-creature cycling.
  - Added auto-showing control-group chips (`hudControlGroup_1..9`) and an
    `Idle (N)` pill button (`hudIdleCreaturesButton`) to `SelectionPanel` and
    relayed `controlGroupSelected` / `cycleIdleCreatureRequested` on
    `GameplayHudWidget`. Fixed stale `HudSpellSlot` aggregate initializers in
    `tests/gameplay-hud-test.cpp`.
- **Original `.sav` importer CLI, `--doctor` preflight & shortcuts
  (`tools/import-original-save.py`, `tools/run-native-game.py`, `run-native.sh`):**
  - Added `tools/import-original-save.py` (invoked directly or via
    `./run-native.sh --import-sav <file.sav> [--import-slot <name>] [--strip-active-battle]`)
    decoding No-CD `.sav`/`.vas` campaign saves with strict checksum, bounds,
    symlink, and fail-closed mid-battle (`worldMarker == 0x17`) checks into
    schema-v1 pure-native campaign JSON slots.
  - Added `./run-native.sh --doctor [--json]` read-only readiness diagnostics
    (fast-pathed in `run-native.sh` without Wine or storage reservation), plus
    `--campaign`, `--spellbook`, and validated `--music-dir <dir>` shortcuts.
- **Verification (Clang 22.1.8 Release + ASan+UBSan, `QT_QPA_PLATFORM=offscreen`):**
  - `ctest` Release `gameplay-hud` (`1/1`, `0.51s`) and ASan+UBSan
    `gameplay-hud-test`: all checks passed.
  - `python3 -B tests/test-native-player-launcher.py`: `89/89` tests passed
    (`2.15s`), including doctor, `--import-sav` + negative controls,
    `--campaign`, `--spellbook`, and `--music-dir`.
  - `./run-native.sh --doctor` verified live against `working/game-nocd`;
    `./tools/original-manifest.sh verify`: `2,927` files verified.
  - Scope boundary: pure-native HUD widgets/input and offline launcher/importer
    tooling only; `live_equivalence` / `live_replacement` remain unpromoted.

## Pure-native PreferencesWidget & in-battle MiniMenuWidget wiring, 2026-12-15

Wired authentic installed-artwork `PreferencesWidget` and `MiniMenuWidget`
directly into `PureNativeCampaignWindow` and `PureNativeBattleWindow` (plus
`Q_SIGNALS` compatibility for `-DQT_NO_KEYWORDS` targets):

- **Real audio volume controls & JSON persistence:** Added master volume
  attenuation controls (`[-5000..0]` hundredths-of-dB matching
  `Interface/BattleOptionsScreen/screen (Battle Options).cfg`) to
  `PureNativeBattleAudio` (`SoundCatalogPlayer::setMasterVolume`) and
  `PureNativeMusicHost` (`RealmMusicController::setMasterVolume`). Replaced the
  Main Menu Preferences stub with `PreferencesWidget`, live slider audio
  preview, battle speed mapping (`Slow=0.75x`, `Medium=1.0x`, `Fast=1.5x`),
  cancel rollback, and atomic `preferences.json` save/reload.
- **In-battle Escape / Menu flow:** Added `battleMenuButton` ("Menu") and
  Escape-to-Menu handling (after clearing active dialogue/aiming/directives).
  In campaign/quick battles, opens `Screen::MiniMenu` (`Mode::Campaign` or
  `Mode::Battle`) supporting Resume (`Cancel`), Preferences, Save Game, Load
  Game, Restart Level, Quit Battle, and Quit Game (guarded by
  `NativeConfirmModal`); in standalone `--native-battle`, opens overlay
  `MiniMenuWidget` + `PreferencesWidget` directly over the battle window.
- **Verification:** `pure-native-battle-test`, `pure-native-campaign-test`,
  `tests/test-native-player-launcher.py` (86/86), and both
  `mnm-qt-shell --native-battle spellbook --smoke-test` and
  `--native-campaign --smoke-test` all passed on combined `master`.

## Pure-native shell integration of LiveHudAssets, NativeDialogueCardWidget & NativeConfirmModal, 2026-12-15

Decoupled pure-Qt overlay value types (`HudDialogueCardSnapshot`,
`HudConfirmModalSnapshot`) into `apps/qt-shell/native_overlay_types.hpp`, moved
`LiveHudAssets`, `NativeDialogueCardWidget`, and `NativeConfirmModal` into the
PE32-free `mnm-main-menu` library, and wired all three into the zero-Wine
pure-native battle and campaign shells (`PureNativeBattleWindow`,
`PureNativeCampaignWindow`):

- **Installed HUD artwork in pure-native battles:** `PureNativeBattleWindow`
  now loads `LiveHudAssets` (`Sprites/SplIcons.spr`, `Sprites/spotIcons.spr`,
  `Interface/CharacterScreen/800x600/WizardFace0..2.JPG`,
  `CFG/Spell Summaries.cfg`) and populates real wizard portraits, 23-species
  unit portraits, RGB565 spell icons, and authentic spell summaries in
  `GameplayHudWidget`.
- **Authentic parchment dialogue cards & `dlgback` confirm modals:**
  `PureNativeBattleWindow` hosts `NativeDialogueCardWidget` (with Hermes
  opening briefings on campaign region launches) and `NativeConfirmModal` (on
  in-progress battle restarts). `PureNativeCampaignWindow` hosts
  `NativeConfirmModal` for Main Menu Quit, Save overwrite, Save delete, and
  Return-to-Realm / Quick Battle retreat confirmations.
- **Verification:** `pure-native-battle-test`, `pure-native-campaign-test`,
  `host-picking-decoupling-test`, `tests/test-native-player-launcher.py`
  (86/86), and both `mnm-qt-shell --native-battle spellbook --smoke-test` and
  `--native-campaign --smoke-test` all passed on combined `master`.

## Native Qt dialogue card & universal confirmation modal overlays (hud_actions_v1 V5), 2026-12-15

Upgraded `protocols/include/mnm/hud_actions_v1.h` to V5 (`4096` bytes, reusing
reserved words `656..963`) across `runtime/rts-controls/hud_actions.h`,
`apps/qt-shell/` (`HudActionsChannel`, `NativeDialogueCardWidget`,
`NativeConfirmModal`, `DialogueSkipOverlay`, `LiveMenuSession`, `main.cpp`,
`campaign_smoke_test.cpp`), and `tests/host-picking-decoupling-test.cpp`:

- **V5 overlay wire contract & PE32 hooks:** Added
  `MNM_HUD_HOST_FLAG_NATIVE_OVERLAYS_ACTIVE`, `MNM_HUD_ACTION_ADVANCE_DIALOGUE`,
  and `MNM_HUD_ACTION_ANSWER_MODAL`. Published active `SpeechManager`
  (`0x6c4838`) cards (`eventId`, style `1..33`, panel rect, heading, portrait,
  body) and universal `ConfirmDialog` (`0x4cf3b0`/`0x4cefa0`/`0x4cfa70`,
  vtable `0x5c6d74`) prompts/buttons (published even when `ready=0` in menus).
  Bypassed legacy 800×600 `SpeechManager::Draw` (`0x5746b0`) and
  `ConfirmDialog::Draw` (`0x4cfa70`) blits when native overlays are active
  (counted in `#6` `bypass_cursor_overlay`) and dispatched semantic
  `0x574980` advance and `(*cb->vtable[0])(cb, answer)` modal callbacks on
  the owning engine thread.
- **Pure Qt presentation widgets:** Added `NativeDialogueCardWidget` (parses
  installed `CFG/speechbox.cfg` styles `1..33`, chroma-keys
  `SpeechBox/800x600/Speech800x600-<id>.JPG` and
  `Portraits/800x600/<name> 800x600.JPG`, renders converted game fonts with
  Continue + Skip buttons) and `NativeConfirmModal` (renders
  `Bitmaps/dlgback 800x600.bmp`, converted prompt font, 1–2 buttons with
  Escape/Return handling and double-submit suppression). Eliminated 800×600
  `renderedOverlay_` FBO capture during dialogue and eliminated
  `originalViewportRequested()` 800×600 viewport drops on Quit/Storage
  confirmation modals in normal player sessions while preserving legacy
  `--live-menu-test` harnesses unless `MNM_NATIVE_OVERLAYS=1`.
- **Verification:**
  - Unit tests (`host-picking-decoupling-test` with installed assets,
    `native-render-worker-test`, `tests/test-native-player-launcher.py` 86/86)
    all passed on `master` (`6679aa020`).
  - Live Apple M1 OpenGL Campaign Forest of Pain (`1440×1000` private KWin +
    Xwayland, `Apple M1 (G13G B1)`): `returncode=0`, `journey_success=true`,
    `normal_quit=true`, `normal_quit_retired=true`, `0` refusals, `0` user
    journal errors, `legacy_quit_inputs=[]` (zero 800×600 viewport drops),
    17 Hermes dialogue samples (`host_flags=7`, `bypass_cursor_overlay=1211`),
    F12 skip resumed `world_tick` (`71 -> 73`), and all 13 steps (`native-quit-no`
    -> resume -> `native-quit-yes` -> defeat -> main) passed with visual
    screenshot confirmation of both overlays.
- **Remaining boundaries:** Pixel-level HUD/card chrome equivalence and
  multiplayer chat input remain open; no `live_equivalence` or
  `live_replacement` status is promoted.

## Native HUD V4 completeness, seamless widescreen dialogue & #6 cursor/overlay bypass, 2026-12-15

Upgraded `protocols/include/mnm/hud_actions_v1.h` to V4 (`4096` bytes) across
`runtime/rts-controls/hud_actions.h`, `runtime/rts-controls/bridge.c`,
`runtime/native-draw/cursor_owner.h`, `apps/gameplay-hud/`, and
`apps/qt-shell/` (`LiveGameplayHud`, `LiveHudAssets`, `HudActionsChannel`,
`NativeRenderWorker`, `ViewportPresentation`, `main.cpp`):

- **HUD completeness & assets:** Added multi-wizard rivals (up to 7), control
  group counts (`0..9`) + `SELECT_GROUP`/`SELECT_IDLE` actions, rich floating
  hover tooltips (`HoverTooltipWidget`), real installed creature/wizard
  portraits (`Sprites/spotIcons.spr` frames `0..23`,
  `Interface/CharacterScreen/800x600/WizardFace0..2.JPG`), live in-game
  alert/chat capture (`0x4d86e0`), native `#1` item-charge cooldown tick
  decrement (`0x6a2dd0 + 0x17ec`, calling `0x4d69e0`/`0x4d53d0` only on actual
  expiry ticks), and dark `WA_StyledBackground` styling.
- **Seamless widescreen Campaign dialogue:** Allowed `hud_actions_v1` `ready=1`
  with `MNM_HUD_STATE_FLAG_DIALOGUE_ACTIVE` during in-world Hermes speech
  (`0x6c4859 == 1 && 0x6c485a == 0`) while cleanly yielding and flushing Qt
  layout (`!liveHud_->isHidden()`) for blocking confirmation modals
  (`0x6c485a == 1` or Quit `0x6a5088`).
- **`#6` cursor/overlay & FBO bypass:** Added `MNM_HUD_HOST_FLAG_NATIVE_CURSOR_ACTIVE`
  and `RtsControlsNativeCursorActiveV1()` so `MnmDraw.dll` skips legacy 40×40
  software cursor blits (slots `4..7`, repainting on menu transition), bypassed
  legacy 800×600 tooltip (`0x4db7e0`) and alert (`0x4d84b0`) blits while
  preserving timers, and skipped unused 800×600 `renderedOverlay_` FBO copies
  in `NativeRenderWorker` on normal gameplay frames while preserving
  `overlayLogicalSize_` (`800×600`) for `InputForwarder`.
- **Live Apple M1 OpenGL verification (`1440×1000` private KWin + Xwayland,
  `Apple M1 (G13G B1)`):**
  - Paired Quick Battle A/B (identical 435 completed Worlds, 0 refusals, clean
    `normal_quit_retired=true`): PE32 `time_to_pacer_ms` dropped from median
    `25.33 ms` / p95 `37.86 ms` (`n=445`) to median `16.33 ms` / p95 `28.46 ms`
    (`n=441`, **-35.5% median / -24.8% p95**); time inside pacer
    (`advancing_update_pacer_wait_ms`) shifted from median `24.28 ms` / p95
    `36.05 ms` to median `33.41 ms` / p95 `45.51 ms`; host
    `producer_ms_per_world` `2.16 -> 0.58 ms`, `native_ms_per_world`
    `16.00 -> 12.65 ms`, `commands` wall `5,099 -> 2,295 ms` (-55.0%), wire
    bytes `17.76 MB -> 0.70 MB` (25.4× smaller); bypass counts `#1=431`,
    `#3=431`, `#5=431`, `#6=2,478`.
  - Campaign Forest of Pain smoke (`returncode=0`, `journey_success=true`,
    `normal_quit=true`, 0 refusals, 0 journal errors): 9 Hermes opening
    dialogue samples live in widescreen (`ready=1`, `host_flags=3`,
    `state_flags=1`, zero 800×600 snap-back), F12 skip cleanly cleared
    `state_flags=0` and resumed `world_tick` (`71 -> 73`), and full Escape ->
    Mini Menu -> Resume -> Quit `"No"` resume -> Quit `"Yes"` exit succeeded.
- **Remaining boundaries:** Pixel-level HUD chrome equivalence, multiplayer
  chat input, and remaining PE32 modal/banner fallbacks remain open; no
  `live_equivalence` or `live_replacement` status is promoted.

Earlier entries (2026-10 through 2026-12-13) live in
[archive-2026-10-to-12.md](archive-2026-10-to-12.md).
