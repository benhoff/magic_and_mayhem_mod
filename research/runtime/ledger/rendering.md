# Rendering & SceneSession Coverage Ledger

Record new rendering, `SceneSession`, World/canvas drawing, picking, and
OpenGL/Qt presentation milestones here (newest first).

## 2026-12-23: Pure-Native Levitate Floating Platform Sprite (`SP.080.platform-artwork`, `0x00522880`) & Native HUD/Minimap/Input Register Linkage

- **Implemented `SP.080.platform-artwork` (`0x00522880` / `0x00520540` / `0x004fb4ef..0x004fb602`) in pure-native rendering:**
  - `apps/scene-session/encounter_scene_fx_catalog.cpp`: decodes `effectani.cfg` `[ANI_90]` (`EFFECTS11`, `NORMAL` printer 31) for both 1×1 (`sequence 2`: 12 windup frames `82..95`, 26 sustain loop frames, 11 winddown frames) and 2×2 (`sequence 3`: 11 windup frames `108..121`, 26 sustain frames with `dy=9`, 11 winddown frames), along with exact `Sprites/Effects11.spr` `frame.height >> 1` offsets, into `NativeSceneSourceBindings::levitatePlatformVisuals`.
  - `apps/scene-session/native_source.{hpp,cpp}`: emits a `channel = 5`, `priority = 5` (under creature body priority `6`) platform layer with exact Chaos.exe `0x005e586c` 28-species `{x, y}` offsets + `halfHeight` and projected ground shadow for living, non-naturally-flying creatures (`!a.ai.flying && !b.naturalFlyers[type]`) during Levitate's 14-tick warmup (`spell == 80u`) and active `status819 > 0`.
  - Verified in `tests/scene-source-test.cpp` (1×1 vs 2×2 sequence selection, species offset + halfHeight, priority 5, natural-flyer and dead-creature exclusions, warmup progression) and `tests/pure-native-effectani-sprites-test.cpp` (installed `[ANI_90]` decode & live `EncounterScene` queue draw/depth/shadow/clear checks).
- **Linked existing native HUD/minimap/input implementations (`implementation: none -> partial`):**
  - `INPUT.camera-minimap-orientation-update` & `RE.pe32-minimap-leaf-raster` → `apps/gameplay-hud/minimap_widget.{hpp,cpp}`, `apps/scene-session/encounter_hud_minimap_hover.cpp`, `tests/gameplay-hud-test.cpp`.
  - `INPUT.rts-original-interface-map` → `apps/gameplay-hud/control_groups.{hpp,cpp}`, `apps/gameplay-hud/wizard_spell_bar.{hpp,cpp}`, `apps/qt-shell/pure_native_battle_input.cpp`, `tests/gameplay-hud-test.cpp`.
  - `DRAW.hud-selection-input-state` → `apps/qt-shell/host_pick_coordinator.{hpp,cpp}`, `apps/scene-session/encounter_hud_adapter.{hpp,cpp}`, `apps/scene-session/encounter_hud_minimap_hover.cpp`, `tests/gameplay-hud-test.cpp`.
- **Scope boundary:** `comparison`, `integration`, and `replacement` remain unpromoted (`none`); live paired `Chaos.exe` equivalence and winddown post-expiry animation remain separate milestones.

## 2026-12-23: Final `100-249 B` Closeout (`R4`–`R7`, 21 Functions / 3,035 B) — 100.00% (`6,871 / 6,871`) Whole-Binary Accounting Reached

- **Register backfill (`RS.json`, `RE.json`, `FX.json`, `GP.json`, `AU.json`) & final `legacy_only` classifications (`register.json`):** Closed all **21** final unaccounted `100-249 B` functions (**3,035 B**) in `nocd-40209ca7` (reaching **6,871 / 6,871 = 100.00%** whole-binary function accounting across behaviors and explicit classifications; all 5 new behaviors provisional `recovered`, `understanding: scoped`, `implementation: partial`, `comparison: none`, `integration: none`, `replacement: none`):
  - `RS.pe32-worldcell-anim-and-sprite-helpers-100b` (**6 functions, 770 B**): `0x00465370` (`AnimPlayer::SeekToFrame`, 204 B), `0x00505aa0` (`CreatureType::GetRotatedAttachmentOffset`, 128 B), `0x0051faa0` (`Creature::GetAfterimageVisual`, 100 B), `0x00520540` (`Creature::GetSpecialAttachmentVisual`, 109 B), `0x0052b0c0` (`CreaturePool::NextAtTile`, 108 B), `0x0052b2e0` (`CreatureOverlay::BindDualAnimSlots`, 121 B).
  - `RE.pe32-mapgen-pixel-and-sprite-convert-100b` (**6 functions, 936 B**): `0x005318e0` (`TerrainGenerator::StepWrappedGridCoord`, 106 B + compass jump/index tables `0x53194c`/`0x531960`), `0x00531980` (`TerrainGenerator::CommitCandidateToGridCell`, 198 B), `0x00534640` (`TerrainOverlayGrid::GetTileVisual`, 173 B), `0x00546030` (`LightColor::SetRgbAndQuantize`, 225 B), `0x00555e20` (`ColorPack::Rgb888To16Bit`, 114 B), `0x0057d560` (`SpriteBank::ConvertRgb565ToRgb555`, 120 B).
  - `FX.pe32-stale-effect-unlink-and-trail-flush-100b` (**2 functions, 278 B**): `0x0049bd20` (`Effect::UnlinkIfStaleAtCellPtr`, 158 B), `0x004e0f50` (`TrailQueue::FlushAllToDrawList`, 120 B).
  - `GP.pe32-demo-filter-and-wizard-inventory-append-100b` (**2 functions, 281 B**): `0x00590310` (`WizardSpellList::AppendWithDemoFilter`, 150 B, 19 demo-allowed IDs under `[0x6e2030]`), `0x00593b10` (`WizardRecord::AppendInventoryEntry`, 131 B, 42-slot stride-24 append).
  - `AU.pe32-melee-and-move-order-cues-100b` (**3 functions, 434 B**, recorded in `ledger/audio.md`): `0x00570480`, `0x00570510`, `0x00570da0`.
  - Final `legacy_only` classifications (**2 functions, 336 B**, recorded in `pe32-register-backfill-and-classification.md`): `0x00557370` (Win32 message pump, 225 B), `0x00574730` (`SpeechBox::InitAndRender` -> `0x00572f30`, 111 B).
- **Verification & scope boundary (`live_equivalence` and `live_replacement` remain unpromoted; static PE32 full-body byte-anchor & reference-model verification only):**
  - Added `tools/verify-pe32-final-100b-helpers.py` (`19/19` full-body byte anchors verified across all `2,699 B` of `nocd-40209ca7`, plus `.data`/`.text` tables `0x5ed960`, `0x5ed970`, `0x531960`) and `tests/test-pe32-final-100b-helpers.py` (reference-model + binary-anchor unit suite).

## 2026-12-23: Close Final 5 Zero-Unmapped Dispatch Tables — `RI.queue-draw-*` (`0x501184`/`0x501210`/`0x50129c`) & Shared Screen Tick (`0x005595d0`, 22 Vtables / 132 Concrete Targets)

- **Static PE32 audit & verifier (`research/runtime/pe32-queue-draw-screen-tick-tables-audit.md`, `tools/verify-pe32-queue-draw-screen-tick-tables.py`, `tests/test-pe32-queue-draw-screen-tick-tables.py`):**
  - **3 `RI.queue-draw-*` switches in `0x005002a0`:** verified all `3 × 35 = 105` jump-table targets (`0x00501184..0x00501327`, bounded by `0x90909090` at `0x00501328`) and exact `cmp eax, 0x22; ja` default guards (`0x5003f3 -> 0x50084c`, `0x500934 -> 0x500d05`, `0x500d60 -> 0x501126`), closing all three tables to `complete: true`.
  - **`screen-tick-external-service-frontier` (`0x005595d0..0x0055981d`):** verified all 8 direct `E8` call targets (`0x4a4370`, `0x4a4380`, `0x4a45b0`, `0x5571e0`, `0x4a5070`, `0x4a39a0`, `0x58ed80`, `0x58bf40`) and all 6 virtual call offsets (`+00/+04/+08/+0c/+28/+2c`), closing the table to `complete: true`.
  - **`screen-shared-tick-concrete-targets`:** whole-binary scan for `0x005595d0` confirmed **exactly 22** `.rdata` screen vtables at slot `+0x10` (`0` unlisted) and verified all `132` (`22 × 6`) concrete callback pointers against `register.json`, closing the table to `complete: true`.
- **Scope boundary:** Static PE32 switch/guard/call-surface/vtable-census verification and register closeout only (`live_equivalence` and `live_replacement` remain unpromoted; only the 16 explicit open-frontier records remain `complete: false`).

## 2026-12-23: Backfill & Full-Body Anchor Verification for Batch 5 `< 100 B` Overlay Anim Binders, Lazy `.SPR` Loaders, Map-Gen Tiles & Realm-Map Nodes (31 Functions, 1,332 B)

- **Register backfill (`research/runtime/coverage/subsystems/RE.json`, `RS.json`):** Accounted for all **31** Batch 5 Priority-2 `< 100 B` functions (**1,332 B**) across four provisional `recovered` behaviors (`understanding: scoped`, `implementation: partial`, `comparison: none`, `integration: none`, `replacement: none`):
  - `RS.pe32-overlay-spr-worldcell-lt100b` (**13 functions, 537 B**): 6 identical 68 B creature overlay-animation table binders (`0x0052b360..0x0052b4f0`, stride `0x114` -> `0x00464ca0`/`0x00464cb0`), 3 lazy `.SPR` loaders (`0x00549210` `SPRITES\FLYS.SPR`, `0x00549690` `SPRITES\CURE.SPR`, `0x00549b00` `SPRITES\Subvert.SPR`), `0x0049a5f0` (`Effect::IsLightAffected`), `0x004a5850` (cursor/widget `+0xc` setter), `0x00546cd0` (`ParticleEmitterBase` dtor restoring vtable `0x005c73a8`), and `0x0058f7d0` (`HealthBar::SetScreenPosition` `+8/+0xc`).
  - `RS.pe32-screen-score-list-and-voxel-table-lt100b` (**6 functions, 193 B**): `0x004a0d10` (`BlastVoxelTable::GetTerrainEntry`, unsigned bounds check + stride 12 + fallback entry 0) and the 5 campaign-report `ScoreList` helpers (`0x004a0d40` ctor allocating `0xa50` = `10 * 0x108`, `0x004a0e10` indexed get, `0x004a0e30` clear, `0x004a0e50` dtor, `0x004a0e80` score sum).
  - `RE.pe32-terrain-gen-tile-helpers-lt100b` (**8 functions, 403 B**): `0x004f3210` (`Map::SetRegionParams`), `0x0052d320` (50-descriptor stride-`0x3f` reset), `0x0052d400` (carry reset), `0x0052d480` (5×5 column-major stride-`0x25` grid cell reset), `0x0052f3a0` (descriptor-to-carry load), `0x00531880` (4-edge clockwise rotation `+0x39a4..+0x39b0`, phase `+0x39a0 mod 4`), `0x00532d70` (1 B `ret` trivial `TerrainGenerator::~TerrainGenerator` — confirmed backfill rather than `runtime_support` because it is called 7× directly by game code `0x004eda90` alongside EH unwind thunk `0x005c2270`), and `0x00532d80` (`GetGridBase` `this+0x39b4`).
  - `RE.pe32-realm-map-fp-nodes-lt100b` (**4 functions, 199 B**): `0x004a2c30` (`FpFlagPath::GetPointCount` `+0x14`), `0x004a2cb0` (`ReleaseFlagSlotByCoords` `+0x54/+0x74`), `0x004a2cf0` (`GetLastPoint` `+0x84/+0x10/+0x34/+0x14`), and `0x0054e6d0` (`RealmViewer::HasOtherEligibleWizardAtRegion` `+0x104/+0xd4c/+0xfcc`).
- **Parity cross-checks:**
  - Verified `0x00531880` 4-edge clockwise rotation (`(N,E,S,W) <- (W,N,E,S)`, phase mod 4) is bit-identical to `rotateRegionEdges` in `reconstruction/rendering/terrain_selection.cpp:69` (consumed downstream by `terrain_constraints.cpp`, `terrain_generation.cpp`, and `apps/native-encounter/realm_battle_mps_terrain.cpp`).
  - Cross-checked `0x004a2c30`/`0x004a2cb0`/`0x004a2cf0` against `assets/fp.cpp` (exact header offsets `+0x10/+0x14/+0x34/+0x54`) and `game/simulation/campaign_progression.cpp`, noting that `apps/native-encounter/realm_map.cpp` handles `MNMMAP01` battle-skirmish loading while Realm Viewer runtime flag-slot reservation and `0x0054e6d0` campaign-map admission remain separate.
- **Verification & scope boundary (`live_equivalence` and `live_replacement` remain unpromoted; static PE32 full-body byte-anchor & reference-model verification only):**
  - Added `tools/verify-pe32-rendering-mapgen-lt100b-helpers.py` (`31/31` full-body byte anchors verified across all `1,332 B` of `nocd-40209ca7`, plus `.SPR` string anchors) and `tests/test-pe32-rendering-mapgen-lt100b-helpers.py` (`5/5` tests including `0x00531880` clockwise rotation parity).

## Fix Same-Tick Publish Sync, Auditor Parity Probes & Wine Filmstrip Visual Mismatches (`apps/command-session/runtime.*`, `apps/scene-session/{encounter_scene*,encounter_vfx_fow}.cpp`, `apps/qt-shell/campaign_parity_auditor.cpp`, `tests/realm-battle-scene-test.cpp`), 2026-12-23

Fixed the 3 live `pure-native-campaign-auditor` failures and eliminated the
remaining artificial ground-ring and explosion-sprite discrepancies uncovered
in an 18-scenario side-by-side Wine (`Chaos.exe`) vs. Pure-Native visual diff:

- **Same-tick mutation publish sync (`apps/command-session/runtime.{hpp,cpp}`, `apps/scene-session/encounter_scene.{hpp,cpp}`):**
  - Added a zero-copy `LiveSession::mutationRevision()` counter bumped on `step`,
    `command`, `mutate`, `mutateWithCommands`, and `batchMutate`, and tracked
    `lastSyncedPublishRevision_` inside `EncounterScene::publishState()`.
  - Preserves zero extra 60 Hz inter-tick sync overhead while ensuring same-tick
    mission/simulation mutations (such as `defeatActor()` or `addPortal()`)
    immediately run `updatePrintFxTracker()` on the next `renderInterpolated()`
    frame, fixing `LIFECYCLE_WIZARD_DEATH_FINALE`, `TRANSITION_PLAYER_WIZARD_DEATH`,
    `TRANSITION_ENEMY_WIZARD_DEATH`, and `--test-wizard-death`.
- **PE32-aligned auditor probes (`apps/qt-shell/campaign_parity_auditor.cpp`):**
  - Updated `LIFECYCLE_GORGON_STATUS8CD` to step through `SPELL_46` cast-delivery
    flight and assert exact `Chaos.exe` `0x0048c49a` -> `0x0050d060` stun
    (`behavior == 8`, `mode == 1`, `status114 == 2` preserved, `status8cd == 0`).
  - Updated `LIFECYCLE_SALAMANDER_SYNC` to assert exact `Chaos.exe` Switch 1
    (`0x0046873d`) pickup into wizard inventory (`kind == 24`) followed by
    `activateInventoryArtifact` (`0x00468e38 -> 0x00522a90`) setting `protection8c9 > 0`.
- **Wine vs. Native filmstrip visual parity fixes (`apps/scene-session/encounter_scene_effects.cpp`, `encounter_vfx_fow.cpp`, `tests/realm-battle-scene-test.cpp`):**
  - Fixed `EffectType 13 (EXPLODE)` (`Chaos.exe 0x004950b9`: `add $0x10, %esi`)
    to use `[ANI_1]` (`EFFECTS3 seq 7`, compact fireball burst + smoke puff)
    instead of `[ANI_6]` (`EFFECTS3 seq 0`, tall campfire flame pillar).
  - Removed synthetic procedural ground rings and cyan point lights on
    `observationPoints` (eliminating the artificial green circle around open
    mission portals in `celtic1_door_portal`), and suppressed synthetic ground
    ellipses for `persistentZone` (`33, 35, 58, 75, 77`), `totem`
    (`69, 70, 91, 92`), and `targetedBuff`/`targetedDebuff`
    (`43, 44, 50, 54, 68, 74, 79, 82`) spells that already render authentic
    `effectani.cfg` sprites and `PrintFX`.
- **Verification & boundary (`live_equivalence` / `live_replacement` remain unpromoted):**
  - Built `pure-native-campaign-auditor`, `mnm-native`,
    `pure-native-effectani-sprites-test`, and `realm-battle-scene-test` with
    `-Wall -Wextra -Werror -pedantic`.
  - Passed all 5 `pure-native-campaign-auditor` suites with `0` failures and `0`
    warnings: `--test-wizard-death` (`killed=1 activeAt0=1 ticksRun=44 finished=1`),
    `--test-portal-exit` (`exited=1 victory=1 sawRings=1 sawFalseDeath=0 finaleExtra=10`),
    `--lifecycle-only` (`fails=0`), `--combat-matrix-only` (`28/28` creatures,
    `104/104` spells, `6/6` transitions, `fails=0`), and `--rotation-sweep-only`
    (`portal=4/4`, `fails=0`).
  - Passed `pure-native-effectani-sprites-test` (`222` recipes, `108` objects,
    `26` spells, `2` explosion bursts) and `./tools/original-manifest.sh verify`
    (`2,927/2,927`).
  - Ran 18-scenario `tools/run-differential-oracle.py diff --suite scripted`
    against cached `working/oracle-goldens` (`0` Wine-only missing effects across
    all 18 scenarios) and visually verified before/after filmstrips for
    `celtic1_door_portal` (motion `6.46%/6.04%`, `palDelta=0.6`),
    `celtic1_gooey_blob` (`palDelta=0.5`), `celtic1_totem_subversion`
    (`palDelta=1.8`), and `celtic1_fireball_impact` (`palDelta=2.0`).
  - Pre-existing unrelated failure noted: `realm-battle-scene-test` fails at
    line 511 (`Storm Lightning (88)` PE32 bolt spawn from `32453cff8`), before
    reaching our updated Fire/Totem block.

## Authentic `Chaos.exe` Portal Visuals & Step-In Exit Animation (`apps/native-encounter/campaign_mission*`, `apps/scene-session/encounter_scene*`, `apps/scene-session/native_source.cpp`, `apps/qt-shell/pure_native_battle*`), 2026-12-23

Replaced the synthetic portal overlays (fake `ANI_32`/`ANI_58` loop, procedural
hazard/windup rings, cyan point light, QPainter ellipses, and `"PORTAL"` world
label) and instant 1-tile-away victory pop with the exact `Chaos.exe` (`40209ca7`)
portal pedestal, crackling vortex, 4-quadrant golden rings, and `PRINTFX_8`
vanish sequence:

- **Authentic open portal appearance (`0x00496424`, `0x004966a9`, `0x00496799`):**
  - Stamped terrain tile `0x16e` (`366`, half-height `cls94=8` stone portal
    pedestal present in all 17 installed realm `Terrain.ttd` catalogs) into
    `EncounterScene::prepareSharedTerrain` with `flags8 &= ~0x80` /
    `flags10 &= ~0x4000` so terrain traversal renders it natively.
  - Bound `EffectType 0x4e` (`PORTAL_VISUAL`, `ANI_95` = `Sprites/Effects10.ani`
    seq 2, `SpritePrinter = TRANSPARENT`, 6f wind-up / 10f infinite sustain loop
    / 5f wind-down) at `(x*32+16, y*32+16, (z+1)*16)`.
  - Removed the legacy guessed `ANI_32`/`ANI_58` portal loop, procedural rings,
    fake dynamic point light (`[FXA_62]/[FXA_65]/[FXA_78]` have
    `LightSourceDiameter = 0`), and QPainter ellipses/`"PORTAL"` text.
- **Authentic step-in & exit animation (`0x004933d0..0x00493529`, `0x00493270`, `0x0051e820`):**
  - Player portal entry triggers on reaching the portal pedestal (`dxy == 0`, or
    stopped adjacent when another creature occupies center), centers/freezes the
    wizard upright (`Stun(-1, mode=3)`), runs 4 camera-oriented `EffectType 0x3f`
    (`PORTAL_RING`, `ANI_68` = `Sprites/Effects8.ani` seq `1..4`, 61 frames each,
    `LightSourceAffected = FALSE`) quadrants at diagonal offsets
    `(-1,-1), (-1,+1), (+1,+1), (+1,-1)` mapped via `0x5dfd78[cameraView & 3]`,
    triggers `Creature::Unsummon` (`status8cd = -1` -> 9-tick `PRINTFX_8`
    water-ripple fade) at `+25` ticks, hides the wizard at `+34` ticks, and
    completes `EXITED_FROM_BATTLE` -> `MissionOutcome::victory` at `+50` ticks
    while holding the Victory overlay in `PureNativeBattleWindow` until the
    remaining 61-tick ring shrink finishes.
  - Fixed two companion bugs: `native_source.cpp` now applies `ColorLutEffect::stone`
    only for `status8cd > 0` (not `status8cd == -1`), and
    `encounter_scene_effects.cpp` only spawns `WIZARD_DIE` when `a.health == 0`
    (preventing false death explosions/fireworks when a wizard exits via portal).
  - Wired original `Sounds.ini` portal cues: `1044` (`0x414` open), `1040`
    (`0x410` enter), `1041` (`0x411` `+15t` vanish chime), and `1042` (`0x412`
    countdown close).
- **Verification & scope boundary (`live_equivalence` / `live_replacement` remain unpromoted):**
  - Built `mnm-native`, `pure-native-campaign-auditor`, `native-campaign-mission-test`,
    `pure-native-spell-artifact-parity-test`, and `native-pe32-parity-dump` with
    `-Wall -Wextra -Werror -pedantic`.
  - Passed `native-campaign-mission-test` (all checks),
    `pure-native-spell-artifact-parity-test` (12/12 suites),
    `pure-native-campaign-auditor --test-portal-exit` (6-panel visual contact
    sheet verified across open, step-in, camera-rotated View+1, peak rings,
    `PRINTFX_8` dissolve, and post-vanish shrink; `exited=1 victory=1 sawRings=1
    sawFalseDeath=0 finaleExtra=10`), `--rotation-sweep-only` (`portal=4/4`,
    `0` fails), `--combat-matrix-only` (`Bucket2_ScriptVM` `0` fails including
    updated T5 Portal Victory), `verify-pe32-micro-diff.py` on
    `celtic1_full_unmod_d1_boss --compare-fine` (`ticks=900 LEVEL1_PARITY_PASS`),
    and `./tools/original-manifest.sh verify` (`2,927/2,927`).
  - Boundary: visual verification performed under isolated Xvfb/Mesa software GL
    contact sheets and headless PE32 micro-diff; `live_equivalence` and
    `live_replacement` remain unpromoted.

## Restore 19/19 Apple M1 Stage S8 Acceptance & PE32 3D FoW Benchmark Accounting (`renderer/scenes/engine_loop_benchmark.{hpp,cpp}`, `apps/scene-session/native_engine_loop_benchmark.cpp`, `renderer/CMakeLists.txt`, `tests/renderer-engine-loop-benchmark-test.cpp`), 2026-12-22

Fixed two rendering/benchmark regressions surfaced by the 2026-12-22 execution
baseline and recorded a fresh **19/19 PASS** Apple M1 (`Apple M1 (G13G B1)`,
Mesa `26.2.7`, `direct rendering: Yes`, `Accelerated: yes`, `0` CPU
`rgba_readbacks`) Stage S8 hardware OpenGL acceptance run on base `30f7f9c6b`:

- **PE32 3D FoW shaded-tile accounting in engine-loop benchmarks (`renderer/scenes/engine_loop_benchmark.{hpp,cpp}`, `apps/scene-session/native_engine_loop_benchmark.cpp`, `tests/renderer-engine-loop-benchmark-test.cpp`):**
  - Added `fowShadedTiles` / `maxFowShadedTiles` (`max_fow_shaded_tiles` in JSON
    and `fow_shaded_max=` in summary tables) while keeping `max_fow_draws`
    strictly for 2D overlay draws (`0` when native PE32 3D per-tile palette
    shading handles FoW via `source.publishedLight`).
  - Updated `native-engine-loop-benchmark` `celtic_forest_vfx_off` vs.
    `celtic_forest_full_vfx` gate to assert `maxFowDraws > 0 || maxFowShadedTiles > 0`
    (measured `fow_shaded_tiles = 0` on `vfx_off`, `1,498` on `celtic_forest_full_vfx`,
    `1,470` on `greek_plains_2v2_full`, `1,543` on `medieval_camelot_4ffa_full`).
  - Added `maxFowShadedTiles` / `max_fow_shaded_tiles` assertions to
    `renderer-engine-loop-benchmark-test` (**PASS**).
- **`renderer/` `command-replay-test-shell` link fix (`renderer/CMakeLists.txt`):**
  - Added `../apps/qt-shell/native_cursor_presenter.cpp` to
    `command-replay-test-shell` so the full `renderer/` CMake tree compiles and
    links cleanly (`138/138` targets, zero warnings).
- **Refreshed 19/19 Apple M1 Stage S8 Hardware OpenGL Baseline (`tools/run-m1-s8-acceptance.py`, isolated `kwin_wayland --virtual` `1440×1000` + Xwayland, `0` CPU readbacks):**
  - All **19/19** acceptance gates **PASS**: `s8_readiness_audit` (`7` ELFs, `0`
    Wine violations), `mnm_native_cli_help`, `all_regions_scene_sweep_37`
    (**37/37**, `failed=0`, `113.6 s`), `realm_battle_scene_test` (`48.7 s`),
    `pure_native_battle_test` (`61.4 s`), `pure_native_campaign_test` (`59.9 s`),
    all 9 benchmark gates, `mnm_native_live_battle_report`,
    `package_mnm_native_bundle`, `packaged_mnm_native_campaign_smoke`, and
    `original_manifest_verify` (`2,927/2,927`).
  - **4-arm uncapped hardware benchmarks (`n=36`/arm, `0` readbacks):**
    - `celtic_forest_vfx_off`: time-to-pacer p50/p95 **4.02 / 6.19 ms**, pacer wait **0.00 / 0.00 ms**, sim **0.35 ms**, prep **0.75 ms**, render **2.50 / 4.93 ms**, GPU present **0.14 ms** (`24.6` draws/f).
    - `celtic_forest_full_vfx`: time-to-pacer **7.23 / 9.03 ms**, pacer wait **0.00 / 0.00 ms**, sim **0.39 ms**, prep **0.78 ms**, render **5.72 / 7.63 ms**, GPU present **0.19 ms** (`101.1` draws/f, `1,498` FoW-shaded tiles).
    - `greek_plains_2v2_full`: time-to-pacer **5.86 / 13.44 ms**, pacer wait **0.00 / 0.00 ms**, sim **0.78 ms**, prep **0.50 ms**, render **4.16 / 10.65 ms**, GPU present **0.17 ms** (`33.9` draws/f, `1,470` FoW-shaded tiles).
    - `medieval_camelot_4ffa_full`: time-to-pacer **10.97 / 20.92 ms**, pacer wait **0.00 / 0.00 ms**, sim **0.71 ms**, prep **1.25 ms**, render **8.53 / 18.47 ms**, GPU present **0.26 ms** (`155.6` draws/f, `1,543` FoW-shaded tiles).
  - **Paced, decoupled & visible swapchain arms (`celtic_forest_full_vfx`, `0` readbacks):**
    - `paced_20hz` (`n=20`): TTP **18.58 / 34.18 ms**, pacer wait **31.44 / 38.42 ms**.
    - `paced_60hz` (`n=30`): TTP **9.70 / 25.29 ms**, pacer wait **7.07 / 9.23 ms**.
    - `decoupled_20sim_60render_uncapped` (`n=72`): TTP **5.95 / 8.70 ms**, pacer wait **0.00 / 0.00 ms**.
    - `decoupled_20sim_60render_paced` (`n=60`): TTP **10.48 / 18.92 ms**, pacer wait **6.20 / 11.80 ms**.
    - `decoupled_20sim_120render_uncapped` (`n=90`): TTP **4.02 / 7.67 ms**, pacer wait **0.00 / 0.00 ms**.
    - `visible_swapchain_20sim_60render_vsync1` (`n=60`): TTP **9.52 / 19.14 ms**, `swap_buffers_ms` **5.20 / 10.55 ms**, pacer wait **0.00 / 0.00 ms**.
    - `visible_swapchain_20sim_60render_vsync0` (`n=60`): TTP **5.56 / 9.00 ms**, `swap_buffers_ms` **0.01 / 0.01 ms**, pacer wait **0.00 / 0.00 ms**.
    - `visible_swapchain_20sim_120render_vsync0` (`n=90`): TTP **4.26 / 7.65 ms**, `swap_buffers_ms` **0.01 / 0.62 ms**, pacer wait **0.00 / 0.00 ms**.
  - **Live `mnm-native` visible window + QWidget HUD battle report (`n=40`, `42` swaps, `0` readbacks, `0` Wine processes):**
    `total_tick` p50/p95 **8.89 / 12.43 ms**, `simulation` **0.47 / 0.93 ms**,
    `prepare` **1.11 / 2.31 ms**, `render` **5.74 / 9.97 ms**, `present`
    **0.28 / 0.55 ms**, `hud` **0.19 / 0.41 ms**.
- **Scope limitations (`live_equivalence` / `live_replacement` remain unpromoted):**
  Isolated `kwin_wayland --virtual` / Xwayland compositor VSync cadence reflects
  virtual-output presentation rather than physical display panel scanout.

## Backfill: Guard Unified Copy+Displace Batch Against Palette Cache Eviction (`renderer/blit.cpp`, `tests/displacement-batch-test.cpp`), 2026-12-22

*Backfilled from accepted commit `8eb7f5d1c` (review receipt `change-46d547400c18dce6`; no new execution or status promotion).*

- **Change:** Guarded unified copy+displace batch absorption in `GlBlitter::Impl::copyTexture` against `paletteRow` cache eviction flushing displaces mid-call, reset stale displacement batch state in `flushDisplacements`, and added a 1,024-entry palette eviction regression test in `tests/displacement-batch-test.cpp`.
- **Recorded verification & boundary (`live_equivalence` / `live_replacement` remain unpromoted):**
  - Built `displacement-batch-test` and `render-blit-test` with zero warnings (`-Wall -Wextra -Werror -pedantic`).
  - Passed `displacement-batch-test` (`14/14` bit-exact comparisons vs. scalar, including 1,024-row palette eviction during interleaved copy+displace batching) and `render-blit-test` (`196` OpenGL draws bit-exact) on Apple M1 OpenGL 4.6 (Mesa 26.2.7, isolated KWin virtual `1280×800`).
  - Boundary: verified on Apple M1 Linux OpenGL 4.6; no PE32 contract or coverage promotion changes.

## Backfill: Unify Copy+Displace Tiled Pass & Cache Dynamic Light Glow Tiles (`renderer/blit.cpp`, `renderer/scenes/sprite_printfx.cpp`), 2026-12-22

*Backfilled from accepted commit `6c5e95809` (review receipt `change-0c12a62a44bbc27e`; no new execution or status promotion).*

- **Change:** Unified interleaved copy and displacement draws into a single tiled OpenGL pass in `renderer/blit.cpp` and cached quantized per-light radial glow tiles in `renderer/scenes/sprite_printfx.cpp` to eliminate dynamic point-light atlas upload thrashing during dense water-heavy combat.
- **Recorded verification, Apple M1 benchmarks & boundary (`live_equivalence` / `live_replacement` remain unpromoted):**
  - Built full `720/720` CMake tree with zero warnings; passed `renderer-printfx-lut-test`, `render-blit-test` (`196` GL draws bit-exact), `displacement-batch-test` (`13/13` bit-exact), `masked-displacement-test` (`0` readbacks/leaks), and `pure-native-battle-test` on Apple M1 OpenGL 4.6 (Mesa 26.2.7, isolated KWin virtual `1440×1000`).
  - Matched same-session Apple M1 benchmarks: active river/bridge combat `renderMs` p50/p95 `5.28 / 9.21 ms -> 3.49 / 6.80 ms`, time-to-pacer sim p50/p95 `7.50 / 12.72 ms -> 5.73 / 9.45 ms`, draw calls `136.6 -> 72.9`, copy batches `56.3 -> 18.3`; deterministic heavy river/bridge draw calls `68.9 -> 7.3`.
  - Boundary: benchmarks measured on Apple M1 Linux OpenGL 4.6 in isolated KWin virtual `1440×1000`; does not alter PE32 contracts or register promotion states.

## Backfill: Optimize Qt HUD Backing-Store Repaints, Live Ground Picking & Replay Keyframes (`apps/gameplay-hud/`, `apps/qt-shell/`, `apps/scene-session/encounter_scene_orders_picking.cpp`), 2026-12-22

*Backfilled from accepted commit `df74b2b94` (review receipts `change-4f4d280df68db16f`, `change-e2ad637930f37490`; no new execution or status promotion).*

- **Change:** Eliminated Qt HUD backing-store repaint cascades (`minimap_widget`, `mission_overlay`, `wizard_spell_bar`), live-frame VSync stalls from interactive action/hover refreshes (`gl_viewport`, `pure_native_battle*`), 14–22 ms per-tick ground-picking copies in `EncounterScene::pickedStand` (`encounter_scene_orders_picking.cpp`), and 3-second replay keyframe serialization hitches.
- **Recorded verification, Apple M1 A/B benchmarks & boundary (`live_equivalence` / `live_replacement` remain unpromoted):**
  - Passed `gameplay-hud-test` (offscreen), `viewport-presentation-test`, `pure-native-battle-test`, and `pure-native-battle-replay-test` on Apple M1 OpenGL 4.6 (Mesa 26.2.7, isolated KWin virtual `1440×1000`); re-verified clean combined-tree build and `gameplay-hud-test` on `9cdcd465d`.
  - Matched same-session A/B benchmarks on Celtic Region 1: opening `58.40 -> 60.00 FPS` (max `70.5 -> 24.4 ms`), bridge combat `54.46 -> 59.04 FPS` (p95 `33.9 -> 17.9 ms`), combat+panning `54.98 -> 59.88 FPS` (p95 `33.2 -> 17.7 ms`, max `96.8 -> 26.2 ms`), and `800×600` `59.49 -> 59.99 FPS` (max `55.0 -> 20.5 ms`).
  - Scope boundary: isolated KWin virtual output, not live desktop WM.

## Backfill: Fix `EncounterScene` Prewarm Manifest Filtering & Same-Tick Publish Sync (`apps/scene-session/encounter_scene.{hpp,cpp}`), 2026-12-22

*Backfilled from accepted commit `9cdcd465d` (review receipt `change-e2c228c290dc4969`; no new execution or status promotion).*

- **Change:** Filtered `prewarmEncounterResources` against `manifest_.assets` and `rec.registeredInSession` to prevent `ResourceManager` `map::at` throws on unregistered resources, and added `forceTickSync` to `publishState` (`false` only for 60 Hz `renderInterpolated`) plus cache invalidation in `mutateSandboxState` so same-tick mutations such as `cast()` always update visual effect trackers.
- **Recorded verification & boundary (`live_equivalence` / `live_replacement` remain unpromoted):**
  - Built and passed `pure-native-effectani-sprites-test`, `realm-battle-scene-test`, and `encounter-hud-test` under Xvfb with `-Wall -Wextra -Werror -pedantic`.

## Backfill: Optimize Native Battle 60 Hz HUD, Camera, Displacement & Scene Rebuilds (`apps/gameplay-hud/`, `apps/qt-shell/`, `apps/scene-session/`, `renderer/`), 2026-12-21

*Backfilled from accepted commit `bb0fdb25b` (review receipts `change-958c9f6b7e6a3993`, `change-54340a7bb307250e`; no new execution or status promotion).*

- **Change:** Optimized Celtic Region 1 / native battle 60 Hz frame pacing: guarded HUD style/pixmap/minimap repaints (`minimap_widget`, `mission_overlay`, `selection_panel`, `wizard_spell_bar`), coalesced live camera pan/rotate redraws (`pure_native_battle*`), added a tiled backward-trace GPU displacement shader with disjoint copy/displace batching (`renderer/blit.cpp`, `renderer/scenes/scene_renderer.cpp`), prewarmed combat/effect/gib resources at load, and eliminated 60 Hz bindings/terrain/light-grid copies and VFX atlas upload thrashing (`apps/scene-session/`).
- **Recorded verification, Apple M1 benchmarks & boundary (`live_equivalence` / `live_replacement` remain unpromoted):**
  - Combined-tree build verified on `2461e9782` (`mnm-native`, `pure-native-battle-test`, `render-blit-test`); Apple M1 OpenGL 4.6 (Mesa 26.2.7, KWin virtual `1440×1000`) passed `gameplay-hud-test`, `render-blit-test` (`196` draws), `displacement-batch-test` (`13/13` bit-exact), `masked-displacement-test`, `pure-native-battle-test`, and `pure-native-battle-replay-test`.
  - Before/after Celtic Region 1 benchmarks: HUD repaint p50 `14.6 ms -> 0.004 ms`, tick-35 `58.8 ms` hitch removed, panning `45.9 -> 51.9 FPS`, heavy combat instances `53.2k -> 1.76k` and time-to-pacer `5.09 -> 4.03 ms` (active combat `60.8k -> 1.94k`, time-to-pacer `8.65 -> 7.09 ms`).
  - Remaining boundary: offline synthetic / Apple M1 KWin virtual harness only (no live desktop window manager test).

## Wire PE32 Isometric Projection (`64×32`) & `SelectTolerence` Picking into `apps/scene-session/`, 2026-12-16

Wired the PE32 isometric projection and screen-to-tile picking library
(`renderer/scenes/pe32_iso_projection.{hpp,cpp}`, Row 18 of
`research/runtime/pe32-parity-matrix.md`; Row 15 `mnm-pe32-creature-status-fsm`
live battle wiring already landed in `7d37f63b1`) into `apps/scene-session/`
with zero CPU readbacks and exact 4-rotation pixel parity:

- **Retail `[GLOBAL_OPTIONS] SelectTolerence` loading & `Pe32IsoCamera` adapter (`apps/scene-session/encounter_scene.{hpp,cpp}`):**
  - Loaded `SelectTolerence` (`45` px retail default) from `CFG/Encrypted/chaos.cfg`
    in `EncounterScene::loadVisualFxCatalogs()`.
  - Added `EncounterScene::pe32IsoCamera()` mapping `TerrainCamera` (`f11`,
    `f15 + 16`, `f51`, `f55`, `view`, `column`, `row`, `f41`, `f45`, `f49`,
    `f4d`, `selectTolerance`) with exact pixel-for-pixel agreement against
    `TerrainViewProjection` across all 4 rotations (`0..3`).
  - Routed `projectCellToScreen()`, `pickWorldObject()`, `pickPortal()`, and
    `pickDoor()` through `pe32ProjectTileCenter()`, `pe32ProjectSubTile()`, and
    `pe32IsWithinSelectTolerance()`.
  - Added analytical 4-rotation `EncounterScene::pickGroundPe32(int x, int y, std::optional<int> planeZ)` via `pe32PickTileAtZ()`.
- **Proximity fallback without stealing hover/box-selection precedence (`apps/scene-session/{battle_viewer,encounter_hud_adapter}.cpp`):**
  - Preserved pixel-exact `EncounterScene::pickActor(x, y)` for box-selection
    exposure and door/portal/object hover precedence; added
    `EncounterScene::pickActorPe32(x, y)` (`SelectTolerence` proximity fallback)
    and wired it in `BattleViewer`'s `ViewportPickAdapter` and
    `resolveEncounterHoverHint()` only after exact sprite, portal, door, and
    world-object picks miss.
- **Matrix & verification (`tests/realm-battle-scene-test.cpp`, `research/runtime/pe32-parity-matrix.md`):**
  - Updated Rows 15 and 18 in `research/runtime/pe32-parity-matrix.md` to reflect
    live `apps/native-encounter/` and `apps/scene-session/` module paths.
  - Added `realm-battle-scene-test` assertions for retail `SelectTolerence=45`,
    exact 4-rotation `Pe32IsoCamera == TerrainViewProjection` parity, 4-rotation
    `pickGroundPe32` inverse round-trip, `pickActorPe32` proximity + `0`-tolerance
    refusal, and locked/keyed door hover precedence.
- **Scope boundary (`live_equivalence` and `live_replacement` remain unpromoted):**
  - Establishes pure-native `SceneSession` projection and picking parity against
    the statically recovered PE32 formulas; live Wine/Win32 differential capture
    remains a separate milestone.

## Wire PE32 3D Octant FOW/Dynamic Lighting, Magic Mist, Animated Tiles, Power-Point Timers & Mana Sprite Spawner into `EncounterScene` (Parity Matrix 14/14 Wired), 2026-12-16

Completed static PE32 Row 14 (`research/runtime/pe32-map-fow-lighting.md`) wiring
across `renderer/scenes/pe32_light_fow_mist.*` and `apps/scene-session/` with
zero CPU readbacks, bringing all 14 rows of `research/runtime/pe32-parity-matrix.md`
to **Wired**:

- **Retail `[GLOBAL_OPTIONS]` loader & Section 5 map schedulers (`renderer/scenes/pe32_light_fow_mist.{hpp,cpp}`):**
  - Added `parsePe32LightConfigFromChaosCfg(iniText)` parsing `AmbientLight`
    (`50` → `-50`), `LightRamp` (`7`), `IndicatorLightLevel` (`-68`),
    `ObjectLightLevel` (`-90`), and `NoLightSources` (`TRUE` disables FOW/lights)
    matching `0x004e470d..0x004e491b`.
  - Added `Pe32LightFowGrid::exportMaxColumnVisibilityU8()` (continuous `[0..255]`
    brightness across half-Z layers) and `Pe32MagicMistGrid::stampDisk(...)`.
  - Added exact Section 5 schedulers: `Pe32AnimatedTileScheduler` (`0x004f2e20`,
    clears bit `0x0008` and unlinks on completion), `Pe32PowerPointTimers`
    (`0x004f3900`, `15 × 8 = 120` DWORD matrix), and `Pe32ManaSpriteSpawner`
    (`0x004f7540` / `0x0052db54`, `4000`-tick default `ManaSpriteRegenRate`,
    `prop94 != 0x10` admission, Object ID `19`).
- **Live GPU FOW/Dynamic Lighting & Magic Mist wiring (`apps/scene-session/encounter_{vfx_fow,scene}.{hpp,cpp}`):**
  - Loaded retail `CFG/Encrypted/chaos.cfg` `[GLOBAL_OPTIONS]` in
    `EncounterScene::loadVisualFxCatalogs`; drove `Pe32LightFowGrid` (8-tick
    amortised 3D octant FOW + 2-tick saturating additive dynamic spell/projectile
    lights) in `updateMinimapVisibility` and fed continuous `[0..255]` brightness
    into `emitIsometricFogOfWarDraws(...)` with cached `FowCacheKey` invalidation
    while preserving discrete `0/1/2` `minimapVisibility()` for HUD/audio/particles.
  - Drove `Pe32MagicMistGrid` (`0x00534380`), `Pe32AnimatedTileScheduler`, and
    `Pe32PowerPointTimers` at 20 Hz in `updatePrintFxTracker`, and added bounded
    (`<=128`) FOW-culled `emitEncounterMagicMistDraws(...)` into
    `buildEncounterPostDraws(...)`.
- **Combined-tree verification (Clang 22.1.8 RelWithDebInfo on `6ee46772b`, Ninja + `lld` + `ccache`, `-Wall -Wextra -Werror -pedantic`):**
  - `renderer/scenes/` `renderer-pe32-light-fow-mist-test`: **PASS**.
  - `python3 -B tools/verify-pe32-all.py --media working/game-nocd --with-tests --strict`: **PASS**.
  - `apps/scene-session/` `realm-battle-scene-test working/game-nocd` (Xvfb +
    `llvmpipe`): **PASS** (verified retail `[GLOBAL_OPTIONS]`, live PE32 3D
    octant FOW/light brightness, `15 × 8` power-point timers, and zero CPU
    readbacks on `presentGpu()`).
  - `apps/qt-shell/` `pure-native-battle-test working/game-nocd` (Xvfb +
    `llvmpipe`): **PASS**.
  - `tools/audit-s8-readiness.py --media working/game-nocd --binary mnm-native --strict`:
    **PASS** (`0` Wine/PE32 violations); `./tools/original-manifest.sh verify`:
    **2,927/2,927** verified.
  - Scope boundary: static PE32 lighting/FOW/mist/map-scheduler wiring into
    pure-native `renderer/scenes/` and `apps/scene-session/` only; `live_equivalence`
    and `live_replacement` remain unpromoted.

## Wire Live PE32 1,792-Slot VFX Particle Pool & Blood/Gore Physics into `EncounterScene` (`renderer/scenes/pe32_vfx_particles.*`, `apps/scene-session/encounter_vfx_fow.*`, `encounter_scene.*`), 2026-12-16

Wired the static PE32 1,792-slot `Pe32ParticleManager` (`e14e6becb`,
`research/runtime/pe32-vfx-particles-blood.md`) directly into live pure-native
encounter and campaign battle rendering (`apps/scene-session/`) with zero CPU
readbacks:

- **Installed `chaos.cfg` VFX parameter loader (`renderer/scenes/pe32_vfx_particles.{hpp,cpp}`):**
  - Added `parsePe32VfxConfigFromChaosCfg(iniText)` parsing exact retail
    `[BLOOD_N_GORE]`, `[SPELL_CAST_EFFECT]`, `[PEST_FLY]`, `[EARTH_BIND_EFFECT]`,
    `[LEVITATE_EFFECT]`, and `[SUBVERT_EFFECT]` keys (including `TexturedGoreUpper`
    / `TexturedGoreLower` percent scaling) with exact `Chaos.exe` clamps, plus
    `Pe32ParticleManager::{pruneKindNotInTags, countKind}`.
- **GPU-ready FOW-culled particle emission (`apps/scene-session/encounter_vfx_fow.{hpp,cpp}`):**
  - Added `emitEncounterPe32ParticleDraws(...)` projecting active `spellCast`,
    `bloodDroplet`, `goreChunk` (with `pe32ClampGoreSizeRuntime` and per-pixel
    `pe32TexturedGoreScale` diagonal brightness), and `pestFly` particles via
    `TerrainViewProjection` with sub-tick airborne interpolation, Fog-of-War
    visibility culling/dimming, and bounded `<=256` `ColourRectangle` draws
    integrated into `buildEncounterPostDraws(...)`.
- **Live 20 Hz lifecycle & emitters (`apps/scene-session/encounter_scene.{hpp,cpp}`):**
  - Loaded retail `CFG/Encrypted/chaos.cfg` VFX tuning in `loadVisualFxCatalogs`,
    initialized `Pe32ParticleManager` to exact world sub-tile bounds in
    `seedPrintFxTracker`, and wired combat-hit/death blood-gore bursts
    (`BloodLevel` / `PercentAsGore`), wizard cast-windup/cast/summon/subvert/teleport
    splitting sparks (`ParticlesPerFrame`), and Pestilence (`spell 65`) orbiting
    Pest Flies into `updatePrintFxTracker` + `redraw`.
- **Combined-tree verification (Clang 22.1.8 RelWithDebInfo on `5e6a5b003`, Ninja + `lld` + `ccache`, `-Wall -Wextra -Werror -pedantic`):**
  - `renderer/scenes/` `renderer-pe32-vfx-particles-test`: **PASS** (including
    `testChaosCfgParsing` and `pruneKindNotInTags`).
  - `tests/test-pe32-vfx-particles-blood.py`: **PASS**.
  - `apps/scene-session/` `realm-battle-scene-test working/game-nocd` (Xvfb +
    `llvmpipe`): **PASS** (verified retail `chaos.cfg` parameters, live PE32
    particle spawning, and GPU `pe32ParticleDraws > 0`).
  - `apps/qt-shell/` `pure-native-battle-test working/game-nocd` (Xvfb +
    `llvmpipe`): **PASS**.
  - `tools/audit-s8-readiness.py --media working/game-nocd --binary mnm-native --strict`:
    **PASS** (`0` Wine/PE32 violations); `./tools/original-manifest.sh verify`:
    **2,927/2,927** verified.
  - Scope boundary: static PE32 VFX particle/blood physics wiring into pure-native
    `renderer/scenes/` and `apps/scene-session/` only; `live_equivalence` and
    `live_replacement` remain unpromoted.

## Visible Compositor-Swapchain Benchmark, Standalone `mnm-native` Packager & 19-Gate Apple M1 Stage S8 Acceptance, 2026-12-16

Added a visible compositor-swapchain benchmark mode (`--visible-window`,
`--swap-interval N`, and separate `swap_buffers_ms` telemetry alongside
`time_to_pacer_ms` and `pacer_wait_ms`) across
`renderer/scenes/engine_loop_benchmark.{hpp,cpp}`,
`tests/renderer-engine-loop-benchmark-test.cpp`,
`apps/scene-session/native_engine_loop_benchmark.cpp`, and
`tools/benchmark-native-engine-loop.py`; added a reproducible zero-Wine
standalone release bundle packager (`tools/package-mnm-native.py` +
`tests/test-package-mnm-native.py`); expanded `tools/run-m1-s8-acceptance.py`
to **19 hardware gates**; and ran the full suite on real **Apple M1 (G13G B1)**
hardware OpenGL (`Mesa 26.2.7`, `direct rendering: Yes`, `Accelerated: yes`,
`0` CPU `rgba_readbacks` across every arm):

- **All 19 Stage S8 Apple M1 Hardware Acceptance Gates (`Overall verdict: PASS`):**
  - `s8_readiness_audit` (`7` compiled ELFs including `mnm-native`, `0` Wine/PE32
    violations), `mnm_native_cli_help` (`46.8 ms`), `all_regions_scene_sweep_37`
    (**37/37**, `failed=0`, `35.3 s`), `realm_battle_scene_test` (`18.0 s`),
    `pure_native_battle_test` (`50.1 s`), `pure_native_campaign_test` (`45.3 s`),
    `package_mnm_native_bundle` (passes `--strict` S8 ELF audit on staged
    `bin/mnm-native`), `packaged_mnm_native_campaign_smoke` (`play-mnm-native.sh
    --no-battle-audio --smoke-test`, `1.33 s`), and `original_manifest_verify`
    (`2,927/2,927` verified).
- **Visible Compositor-Swapchain Hardware Benchmarks (`celtic_forest_full_vfx`,
  shared OpenGL 3.3 Core `QWindow` + `usampler2D` zero-readback blit, `0` CPU
  `rgba_readbacks`):**
  - `visible_swapchain_20sim_60render_vsync1` (`n=60`, `swap_interval=1`
    compositor VSync): time-to-pacer p50/p95 **10.60 / 14.31 ms**,
    `swap_buffers_ms` p50/p95 **5.28 / 11.71 ms**, software pacer wait
    **0.00 / 0.00 ms**, prep p50 **2.02 ms**, render p50/p95 **7.51 / 9.54 ms**,
    GPU present + visible blit p50 **0.59 ms**.
  - `visible_swapchain_20sim_60render_vsync0` (`n=60`, `swap_interval=0`
    immediate swap): time-to-pacer p50/p95 **3.83 / 6.41 ms**,
    `swap_buffers_ms` **0.01 / 0.01 ms**, software pacer wait **0.00 / 0.00 ms**,
    prep p50 **0.74 ms**, render p50/p95 **2.78 / 4.44 ms**, GPU present + blit
    p50 **0.19 ms**.
  - `visible_swapchain_20sim_120render_vsync0` (`n=90`, `swap_interval=0`
    immediate swap): time-to-pacer p50/p95 **3.45 / 5.21 ms**,
    `swap_buffers_ms` **0.01 / 0.01 ms**, software pacer wait **0.00 / 0.00 ms**,
    prep p50 **0.69 ms**, render p50/p95 **2.51 / 3.70 ms**, GPU present + blit
    p50 **0.17 ms**.
- **Offscreen GPU-Direct Decoupled & Coupled M1 Arms (same run, `0` readbacks):**
  - `decoupled_20sim_60render_uncapped` (`n=72`): time-to-pacer **4.87 / 7.10 ms**,
    pacer wait **0.00 / 0.00 ms**.
  - `decoupled_20sim_60render_paced` (`n=60`): time-to-pacer **4.44 / 8.22 ms**,
    pacer wait **12.23 / 13.69 ms**.
  - `decoupled_20sim_120render_uncapped` (`n=90`): time-to-pacer **5.26 / 12.23 ms**,
    pacer wait **0.00 / 0.00 ms**.
  - `uncapped_4arm` (`n=36`/arm): `celtic_forest_vfx_off` **4.90 / 8.44 ms**,
    `celtic_forest_full_vfx` **9.81 / 22.73 ms**, `greek_plains_2v2_full`
    **11.32 / 18.53 ms**, `medieval_camelot_4ffa_full` **20.34 / 39.68 ms**;
    `paced_20hz` (`n=20`) **18.34 / 26.94 ms** (pacer wait **31.69 / 42.90 ms**);
    `paced_60hz` (`n=30`) **18.30 / 27.60 ms** (pacer wait **0.00 / 9.59 ms**).
- **Live `mnm-native` Visible Window + QWidget HUD Battle Report (`n=40` ticks,
  `Apple M1 (G13G B1)` `4.6 Core Profile Mesa 26.2.7`):**
  - `ok: true`, `controls_verified: true`, `wine_processes_spawned: 0`,
    `gpu_direct: true`, `rgba_readbacks: 0`, `benchmark_swaps: 42`, wall `828 ms`.
  - Timings p50 / p95: `total_tick` **6.30 / 18.33 ms**, `simulation`
    **0.40 / 0.69 ms**, `prepare` **0.82 / 1.76 ms**, `render`
    **3.73 / 15.17 ms**, `present` **0.19 / 0.92 ms**, `hud` (`QWidget` HUD
    update) **0.66 / 2.01 ms**.
- **Scope limitations:** Visible swapchain benchmarks ran under isolated
  `kwin_wayland --virtual` / Xwayland (reflecting virtual-output compositor
  VSync rather than physical display panel scanout) and exclude QWidget HUD
  paint (covered separately by `mnm_native_live_battle_report`). Original
  `Chaos.exe` `live_equivalence` and `live_replacement` remain unpromoted.

## Decoupled 20 Hz Sim / 60–120 Hz Render Benchmark Mode & Refreshed Apple M1 Stage S8 Acceptance (`mnm-native` + 37/37 Regions), 2026-12-16

Added a decoupled fixed-rate simulation + interpolated render benchmark mode
(`--sim-hz` / `--render-hz`) to `apps/scene-session/native_engine_loop_benchmark.cpp`
and `tools/benchmark-native-engine-loop.py`, added the standalone Wine-free
`mnm-native` binary (`7` compiled ELF binaries total) and decoupled 60/120 Hz
hardware benchmark gates to `tools/run-m1-s8-acceptance.py`, and executed the
full **13-gate** Stage S8 acceptance suite on real **Apple M1 (G13G B1)**
hardware OpenGL (`Mesa 26.2.7`, `direct rendering: Yes`, `Accelerated: yes`,
`0` CPU `rgba_readbacks`):

- **All 13 Stage S8 Apple M1 Hardware Acceptance Gates (`Overall verdict: PASS`):**
  - `s8_readiness_audit`: **PASS** across **7 compiled ELF binaries**
    (`all-regions-scene-sweep-test`, `realm-battle-scene-test`,
    `native-engine-loop-benchmark`, `pure-native-battle-test`,
    `pure-native-campaign-test`, `mnm-native`, `mnm-qt-shell`; `0` Wine/Win32
    linkage violations).
  - `mnm_native_cli_help`: **PASS** (`97.3 ms`).
  - `all_regions_scene_sweep_37`: **PASS** (**37/37**, `failed=0`, `60.2s` —
    down from `106.8s` prior to tile-atlas optimization).
  - `realm_battle_scene_test`: **PASS** (`19.2s`, down from `45.3s`).
  - `pure_native_battle_test`: **PASS** (`26.5s`, down from `34.6s`, including
    60 Hz edge-scroll, creature titles, `F3` FPS HUD, `Home` snap, fullscreen
    sync).
  - `pure_native_campaign_test`: **PASS** (`47.7s`).
  - `original_manifest_verify`: **PASS** (`2,927/2,927` verified).
- **Decoupled 20 Hz Sim + 60/120 Hz Interpolated Render & Coupled Paced M1
  Hardware Benchmarks (`celtic_forest_full_vfx` with Spell VFX + FXA lights +
  FoW + ambient weather, `0` CPU `rgba_readbacks`):**
  - `decoupled_20sim_60render_uncapped` (`n=72` frames = 24 sim ticks × 3
    subframes, boundary `decoupled_sim20hz_render60hz_frame_entry_to_pacer_entry_offscreen_gl`):
    time-to-pacer p50/p95 **5.91 / 8.22 ms**, pacer wait **0.00 / 0.00 ms**,
    sim p50 **0.00 ms** (1 sim tick per 3 frames), prep p50 **0.70 ms**, render
    p50/p95 **4.59 / 6.54 ms**, presentGpu p50 **0.21 ms**.
  - `decoupled_20sim_60render_paced` (`n=60` frames = 20 sim ticks × 3
    subframes at 60 Hz): time-to-pacer p50/p95 **6.20 / 11.25 ms** (both under
    16.67 ms), pacer wait p50/p95 **10.47 / 12.50 ms** (reported separately),
    prep p50 **0.73 ms**, render p50/p95 **5.02 / 8.22 ms**, presentGpu p50
    **0.26 ms**.
  - `decoupled_20sim_120render_uncapped` (`n=90` frames = 15 sim ticks × 6
    subframes, boundary `decoupled_sim20hz_render120hz_frame_entry_to_pacer_entry_offscreen_gl`):
    time-to-pacer p50/p95 **5.00 / 7.87 ms** (both under 8.33 ms / 120 Hz),
    pacer wait **0.00 / 0.00 ms**, prep p50 **0.70 ms**, render p50/p95 **3.80
    / 6.40 ms**, presentGpu p50 **0.19 ms**.
  - `paced_20hz` (`n=20`, coupled): time-to-pacer p50/p95 **10.21 / 19.44 ms**,
    pacer wait **40.59 / 44.12 ms**, sim **0.58 ms**, prep **1.56 ms**, render
    **7.90 / 14.40 ms**, presentGpu **0.39 ms**.
  - `paced_60hz` (`n=30`, coupled): time-to-pacer p50/p95 **6.81 / 9.64 ms**,
    pacer wait **9.86 / 11.43 ms**, sim **0.35 ms**, prep **0.71 ms**, render
    **5.42 / 7.38 ms**, presentGpu **0.23 ms**.
  - `uncapped_4arm` (`n=36` per arm, coupled; transient concurrent host build
    CPU contention affected the 3 full-VFX arms during this sweep while
    `celtic_forest_vfx_off` ran at **4.60 / 9.23 ms**; full-VFX arms ran
    27.79/51.42, 18.42/25.16, 31.50/46.47 ms under that contention).
- **Scope limitations:** Offscreen GPU-direct `EncounterScene` / `SceneSession`
  single-thread timings exclude compositor swap-buffer wait and QWidget HUD
  paint; decoupled arms step `stepSimulationOnly()` once per `3` (60 Hz) or
  `6` (120 Hz) interpolated frames; original `Chaos.exe` `live_equivalence` and
  `live_replacement` remain unpromoted.

## Ambient Weather, Spell VFX, Water & FoW Tile-Atlas Optimization for Sustained 60 Hz on Apple M1 GPU (`renderer/scenes/` + `apps/scene-session/`), 2026-12-16

Eliminated per-frame 64-slot `SceneRenderer::colourTiles_` atlas thrashing and
full-viewport CPU scratch allocations introduced when live ambient weather/water
became default-on (`c420e8fd8`), recovering sustained **< 16.67 ms (60 Hz)**
performance across all 4 benchmark arms on real **Apple M1 (G13G B1)** hardware
OpenGL (`Mesa 26.2.7`, `0` CPU `rgba_readbacks`):

- **Tileable seamless weather prototypes (`renderer/scenes/ambient_weather.cpp`):**
  - Rewrote `emitAmbientWeatherDraws(...)` to rasterize particles onto a compact
    `<=128×128` seamless periodic pattern (producing at most 4 unique `<=64×64`
    `ColourRectangle` prototypes) and tile them across the viewport instead of
    allocating a full `1120×640` (2.87 MB) buffer and uploading ~128 unique
    64×64 tiles every frame (which previously evicted the entire 64-slot atlas
    twice per frame and forced 150+ mid-frame GPU queue flushes).
- **Tight bounding-box rasterization & single-pass additive water
  (`renderer/scenes/ambient_weather.cpp`, `renderer/scenes/spell_vfx.cpp`):**
  - Rewrote `emitWaterSurfaceDraws(...)` to rasterize only the clipped screen
    bounding box of `waterTiles` and merge shimmer + shore foam into a single
    pass when `shimmerMode == foamMode` (preserving separate 2-pass emission
    when composite modes differ).
  - Updated `emitSpellVfxDraws(...)` to rasterize only the tight clipped screen
    bounding box of active ground rings, projectiles, and beams instead of a
    full-viewport scratch surface.
- **64-bit FNV-1a hash prefilter in `SceneRenderer::drawColourRectangle`
  (`renderer/scenes/scene_renderer.{hpp,cpp}`):**
  - Added `ColourTile::hash` (64-bit FNV-1a over dimensions + RGB565 pixels) to
    avoid O(64) full 4,096-word pixel-vector comparisons on misses while
    preserving exact pixel-key matching and the 64-slot (`512×512`) LRU atlas
    contract (`colour-rectangle-cache-test`).
- **Cached Fog-of-War draw list & clean benchmark arm toggle
  (`apps/scene-session/{encounter_scene.{hpp,cpp},encounter_vfx_fow.{hpp,cpp},native_engine_loop_benchmark.cpp}`):**
  - Added `visibilityRevision_` tracking in `EncounterScene::updateMinimapVisibility`
    and cached `cachedFowDraws_` keyed on `(dims, TerrainCamera, viewport,
    visibilityRevision_)` in `EncounterScene::redraw`, handed into
    `buildEncounterPostDraws` via optional `precomputedFowDraws`.
  - Raised `weatherBudget` in `buildEncounterPostDraws` from `128u` to `256u`
    for full viewport coverage with the cached weather tiles.
  - Wired `scene.setInWorldAmbientEnvironment(spec.inWorldSpellVfx)` in
    `native-engine-loop-benchmark` so `celtic_forest_vfx_off` vs
    `celtic_forest_full_vfx` isolates the full VFX + FXA light + FoW + weather
    stack cleanly.
- **Before vs After on real Apple M1 (G13G B1) hardware OpenGL (`Mesa 26.2.7`,
  `observation_boundary = world_update_entry_to_pacer_entry_offscreen_gl`, `0`
  CPU `rgba_readbacks`, vs pre-optimization baseline `34e008c95`):**
  - `uncapped_4arm:celtic_forest_vfx_off` (`n=36`): time-to-pacer p50/p95
    **5.09 / 8.96 ms** (down from 10.84 / 16.81 ms), pacer wait **0.00 / 0.00
    ms**, sim p50 **0.33 ms**, prep p50 **0.82 ms**, render p50/p95 **3.31 /
    5.35 ms**, presentGpu **0.19 ms**, **12.5** draws/f.
  - `uncapped_4arm:celtic_forest_full_vfx` (`n=36`): time-to-pacer p50/p95
    **6.18 / 9.98 ms** (down from 16.85 / 29.27 ms; **2.73× faster p50 / 2.93×
    faster p95**; total full-VFX+FXA+FoW+weather delta over baseline now only
    **+1.10 / +1.02 ms**), pacer wait **0.00 / 0.00 ms**, sim p50 **0.30 ms**,
    prep p50 **0.82 ms**, render p50/p95 **4.74 / 7.04 ms**, presentGpu **0.23
    ms**, **22.1** draws/f.
  - `uncapped_4arm:greek_plains_2v2_full` (`n=36`): time-to-pacer p50/p95
    **6.12 / 8.47 ms** (down from 19.16 / 27.13 ms; **3.13× faster p50**),
    pacer wait **0.00 / 0.00 ms**, sim p50 **0.74 ms**, prep p50 **0.45 ms**,
    render p50/p95 **3.64 / 6.62 ms**, presentGpu **0.22 ms**, **22.3** draws/f.
  - `uncapped_4arm:medieval_camelot_4ffa_full` (`n=36`): time-to-pacer p50/p95
    **8.64 / 12.38 ms** (down from 25.15 / 43.74 ms; **2.91× faster p50 / 3.53×
    faster p95**), pacer wait **0.00 / 0.00 ms**, sim p50 **0.77 ms**, prep p50
    **1.20 ms**, render p50/p95 **5.71 / 8.94 ms**, presentGpu **0.25 ms**,
    **32.1** draws/f.
  - `paced_20hz:celtic_forest_full_vfx` (`n=20`): time-to-pacer p50/p95
    **13.12 / 23.83 ms** (down from 28.27 / 55.19 ms), pacer wait p50/p95
    **36.95 / 45.40 ms** (reported separately), sim p50 **0.75 ms**, prep p50
    **2.20 ms**, render p50/p95 **9.86 / 16.54 ms**, presentGpu **0.40 ms**.
  - `paced_60hz:celtic_forest_full_vfx` (`n=36`): time-to-pacer p50/p95
    **14.47 / 26.04 ms** (down from 23.22 / 32.18 ms; p50 now under 16.67 ms),
    pacer wait p50/p95 **2.20 / 10.71 ms** (reported separately), sim p50 **0.55
    ms**, prep p50 **1.60 ms**, render p50/p95 **9.67 / 18.85 ms**, presentGpu
    **0.82 ms** (paced arms reflect ~2× M1 CPU DVFS downclocking during
    inter-frame sleeps).
- **Automated test verification (`Clang 22.1.8`, `Ninja`, `lld`, `RelWithDebInfo`,
  `-Wall -Wextra -Werror -pedantic`):**
  - `renderer-ambient-weather-test`, `renderer-spell-vfx-test`,
    `renderer-printfx-lut-test`, `colour-rectangle-cache-test` (64-slot atlas,
    `warm_source_uploads=0`), and `realm-battle-scene-test working/game-nocd`
    (591 frames across 3 realms): all **PASS**.
- **Scope limitations:** Pure-native `EncounterScene` / `SceneRenderer`
  offscreen GPU-direct benchmark (`world_update_entry_to_pacer_entry_offscreen_gl`);
  excludes window-system swap-buffer wait and QWidget HUD paint; original
  `Chaos.exe` `live_equivalence` and `live_replacement` remain unpromoted.

## Stage S8 Apple M1 Hardware OpenGL Acceptance Sign-Off & 37/37 Region Sweep (`tools/run-m1-s8-acceptance.py`), 2026-12-16

Executed the full Stage S8 pure-native acceptance suite on real **Apple M1 (G13G
B1)** hardware OpenGL (`Mesa 26.2.7`, `direct rendering: Yes`,
`Accelerated: yes`) inside an isolated private KWin/Xwayland session, and added
a reproducible runner (`tools/run-m1-s8-acceptance.py`):

- **Compiled ELF Wine-free & content-coverage gate
  (`tools/audit-s8-readiness.py --strict`):**
  - **PASS** across **6 compiled ELF binaries** (`all-regions-scene-sweep-test`,
    `realm-battle-scene-test`, `native-engine-loop-benchmark`,
    `pure-native-battle-test`, `pure-native-campaign-test`, `mnm-qt-shell`) and
    installed media (`36/36` campaign scripts, `3/3` realms, `11/11` encrypted
    CFGs, `12/12` plain CFGs, `5/5` FMVs, `343` WAVs; `0` Wine/Win32 linkage
    violations).
- **Live Apple M1 GPU runtime acceptance gates (all `PASS`, `0` CPU readbacks):**
  - `all-regions-scene-sweep-test working/game-nocd`: **37/37 PASS** (`failed=0`,
    `total_ms=106829`, 9 Celtic + 12 Greek + 16 Medieval regions on Apple M1 GPU).
  - `realm-battle-scene-test working/game-nocd`: **PASS** (`45.3s`, multi-realm,
    ambient weather/water, PrintFX/LUT/FXA lights, DoorGateSystem, decoupled
    sub-tick interpolation).
  - `pure-native-battle-test working/game-nocd`: **PASS** (`34.6s`, cursors,
    control groups, terrain ambient audio mix, interactive doors, decoupled
    VSync / `30 / 60 / 120 FPS` cap).
  - `pure-native-campaign-test working/game-nocd`: **PASS** (`40.6s`, campaign
    loop, Grimoire, FMV, Preferences, saves).
  - `./tools/original-manifest.sh verify`: **2,927/2,927** verified.
- **Apple M1 (G13G B1) Hardware Engine-Loop Time-to-Pacer Benchmark
  (`observation_boundary = world_update_entry_to_pacer_entry_offscreen_gl`,
  ambient weather active on all arms, `0` CPU `rgba_readbacks`):**
  - `uncapped_4arm:celtic_forest_vfx_off` (`n=36`): time-to-pacer p50/p95
    **10.84 / 16.81 ms**, pacer wait **0.00 / 0.00 ms**, sim p50 **0.45 ms**,
    prep p50 **0.96 ms**, render p50/p95 **8.34 / 11.79 ms**, presentGpu **0.44 ms**.
  - `uncapped_4arm:celtic_forest_full_vfx` (`n=36`): time-to-pacer p50/p95
    **16.85 / 29.27 ms**, sim p50 **0.39 ms**, prep p50 **1.56 ms**, render
    p50/p95 **13.73 / 23.54 ms**, presentGpu **0.43 ms**.
  - `uncapped_4arm:greek_plains_2v2_full` (`n=36`): time-to-pacer p50/p95
    **19.16 / 27.13 ms**, sim p50 **1.87 ms**, render p50/p95 **12.68 / 22.34 ms**.
  - `uncapped_4arm:medieval_camelot_4ffa_full` (`n=36`): time-to-pacer p50/p95
    **25.15 / 43.74 ms**, sim p50 **1.50 ms**, render p50/p95 **20.71 / 35.43 ms**.
  - `paced_20hz:celtic_forest_full_vfx` (`n=20`): time-to-pacer p50/p95
    **28.27 / 55.19 ms**, pacer wait p50/p95 **21.76 / 40.21 ms** (reported
    separately).
  - `paced_60hz:celtic_forest_full_vfx` (`n=30`): time-to-pacer p50/p95
    **23.22 / 32.18 ms**, pacer wait p50/p95 **0.00 / 3.05 ms** (notably
    higher than the pre-`c420e8fd8` **5.07 / 7.87 ms** hardware baseline
    because default-on CPU ambient weather/water tiles in `EncounterScene` now
    add ~8–11 ms/frame inside `renderMs`).
- **Scope boundary:** Pure-native Stage S8 hardware acceptance and Wine-free
  ELF verification only; original `Chaos.exe` `live_equivalence` and
  `live_replacement` remain unpromoted.

## Decoupled Fixed-20Hz Simulation & Interpolated VSync/Capped Display Presentation (`renderer/scenes/` + `apps/scene-session/` + `apps/qt-shell/`), 2026-12-16

Decoupled the pure-native presentation loop from the canonical fixed **20 Hz**
simulation clock ("Fix Your Timestep"), supporting VSync (display refresh) and
explicit user FPS caps (`30 / 60 / 120 FPS`) while keeping gameplay speed,
rules, and deterministic replays locked at 20 Hz:

- **Fixed-timestep simulation accumulator (`renderer/scenes/frame_clock.{hpp,cpp}`):**
  - Added Qt-free `FixedStepRenderClock` (`simHz = 20.0`, `speedMultiplier`
    clamped to `[0.25, 4.0]`, `maxFrameDeltaMs = 250.0` spiral-of-death clamp,
    `maxStepsPerFrame = 4`, configurable `targetRenderHz`).
  - Produces exact 20 Hz simulation steps under 60 Hz / 120 Hz presentation
    with smooth `interpolationAlpha` in `[0.0, 1.0]`.
- **Sub-tick visual interpolation & decoupled `EncounterScene` API
  (`apps/scene-session/{native_source.{hpp,cpp},encounter_vfx_fow.{hpp,cpp},encounter_scene.{hpp,cpp}}`):**
  - Added `EncounterScene::stepSimulationOnly()` (advances fixed 20 Hz
    simulation, captures `previousFinePositions_`, updates visibility & PrintFX
    without rendering) and `EncounterScene::renderInterpolated(alpha)` (blends
    continuous creature fine positions across `alpha`, skips teleports > 3
    cells, and advances flying hover bob, Spell VFX pulse, water shimmer, and
    ambient weather smoothly with `visualTickOffset = alpha - 1.0`).
  - Preserved `EncounterScene::step()` at `alpha = 1.0` for 100% backwards
    compatibility with existing tests and `crocodileViewZero` parity fixtures.
- **VSync / User FPS Cap UI, persistence & battle shell wiring
  (`apps/qt-shell/{preferences_widget.{hpp,cpp},pure_native_campaign.cpp,pure_native_battle.{hpp,cpp}}`):**
  - Added `PreferencesWidget::NativeOptions::frameRateLimit` (`0 = VSync`,
    `30 / 60 / 120 FPS`), FPS dropdown in `PreferencesWidget`, and JSON
    persistence (`frameRateLimit`) in `PureNativeCampaignWindow`.
  - Upgraded `PureNativeBattleWindow`'s live loop to a `Qt::PreciseTimer`
    display-rate timer driven by `FixedStepRenderClock`: advances 0..N fixed
    20 Hz ticks per frame, renders interpolated GPU-direct frames (`0` CPU
    readbacks), skips redundant HUD rebuilds on pure intermediate interpolated
    frames, and idles cleanly when paused.
- **Verification (Clang 22.1.8 + Ninja + lld + shared `ccache`, `RelWithDebInfo`,
  `-Wall -Wextra -Werror -pedantic`, combined tree on `37e482b7c`):**
  - `renderer-frame-clock-test`: **PASS** (60 Hz & 120 Hz cadence -> exact 20
    sim ticks/s, 0.5x/2.0x speed scaling, pause preservation, spiral-of-death
    clamp).
  - `realm-battle-scene-test working/game-nocd` (isolated `xvfb-run` +
    `llvmpipe`): **PASS** (verifying `stepSimulationOnly()`, 3 interpolated
    frames per sim tick, and `rgbaReadbacks == 0`).
  - `pure-native-battle-test working/game-nocd` & `pure-native-campaign-test
    working/game-nocd` (isolated `xvfb-run` + `llvmpipe`, plus `mnm-qt-shell`
    build): **PASS** (verifying `frameRateLimit = 60 / 120 / 30 / 0 (VSync)`,
    decoupled running loop, clean pause, and `0` readbacks).
  - `./tools/original-manifest.sh verify`: **2,927/2,927** verified.
- **Scope boundary:** Pure-native `EncounterScene` and `PureNativeBattleWindow`
  presentation loop and Preferences UI only; `live_equivalence` and
  `live_replacement` remain unpromoted.

## Live Ambient Weather & Animated Isometric Water-Tile VFX in `EncounterScene` (`apps/scene-session/`), 2026-12-15

Wired the standalone biome weather and animated isometric water-tile shaders
(`renderer/scenes/ambient_weather.{hpp,cpp}`) into live `EncounterScene`
rendering while preserving zero CPU readbacks (`rgbaReadbacks == 0`) on
`presentGpu()`:

- **Realm/region weather resolution & open water-tile detection
  (`apps/scene-session/encounter_vfx_fow.{hpp,cpp}`):**
  - Added `EncounterEnvironmentConfig`, `EncounterVfxFowStats::{waterTiles,
    waterDraws, weatherDraws}`, `resolveEncounterWeatherConfig(realmLabel,
    regionId)`, and `buildEncounterWaterTiles(...)`.
  - Maps Celtic/Greek/Medieval realms and region IDs via
    `render::weatherPresetForRealm` (e.g., Celtic rain/fireflies, Greek
    `REGION6` Styx embers, Medieval heavy storm/snow) with world-space camera
    parallax (`-originPx[0], -originPx[1]`) and additive RGB-calibrated
    `ColourRectangle` compositing so `SceneRenderer`'s solid mask never draws
    dark bounding boxes.
  - Detects open water columns at `waterLevel > 0` (`!(flags & 0x4000)` and no
    `classification_94 > 0` terrain block in `[waterLevel, dims.z)`), computes
    4-bit `shoreMask` via `render::computeWaterShoreMask`, marks deep water,
    respects Fog-of-War visibility when enabled (and reveals water across the
    viewport when FOW is toggled off), and caps to the nearest visible water
    tiles (`maxWaterTiles = 192`).
  - Ordered `buildEncounterPostDraws(...)` compositing as: animated water
    shimmer & shoreline foam -> spell VFX & FXA dynamic point lights ->
    feathered isometric Fog-of-War -> atmospheric ambient weather.
- **Scene wiring & semantic toggles
  (`apps/scene-session/encounter_scene.{hpp,cpp}`):**
  - Enabled `inWorldAmbientEnvironment_` by default for realm-battle and
    campaign-mission `EncounterScene` instances (leaving legacy Plains
    `crocodileViewZero` scenes unchanged), with semantic controls
    `setInWorldAmbientEnvironment(bool)`, `inWorldAmbientEnvironment()`,
    `setWeatherOverride(std::optional<render::WeatherConfig>)`, and
    `activeWeather()`.
- **Verification & scope boundary (`tests/realm-battle-scene-test.cpp`):**
  - Headless `xvfb-run` + `llvmpipe` (`Clang 22.1.8`, `RelWithDebInfo`):
    `realm-battle-scene-test` **PASS** (`frames=581`, verifying Celtic weather
    draws, toggle-off pixel diff, snow override, Greek `REGION6` Styx
    `WeatherKind::embers` + animated River Styx water shimmer/shoreline draws,
    and `rgbaReadbacks == 0` on `presentGpu()`), `all-regions-scene-sweep-test`
    **PASS 37/37** (`failed=0`), and `./tools/original-manifest.sh verify`
    **2,927/2,927**.
  - Scope boundary: native pure-scene atmospheric presentation and headless
    integration only; `live_equivalence` and `live_replacement` remain
    unpromoted.

## Pure-Native Engine-Loop Time-to-Pacer & GPU Frame-Time Benchmark Harness (`renderer/scenes/` + `apps/scene-session/` + `tools/`), 2026-12-15

Added a reusable, reproducible engine-loop benchmark harness measuring
**time to pacer** (elapsed wall time from an accepted, advancing World update's
entry to the following pacer entry on the same engine thread) separately from
**time inside the pacer**, alongside per-subsystem timings, GPU counters, and
matched-workload A/B arm comparisons:

- **Qt-free engine-loop pacer, quantile summarizer & A/B comparator
  (`renderer/scenes/engine_loop_benchmark.{hpp,cpp}`):**
  - Added `FixedStepFramePacer`, `EngineLoopFrameSample`,
    `summarizeDistributionMs(...)`, `summarizeEngineLoopArm(...)`,
    `compareEngineLoopArms(...)` (enforcing matching `workloadId` and
    `boundaryId` across compared arms), and JSON/table report formatters.
  - Excludes rejected/non-advancing ticks from advancing distributions while
    reporting them separately (`rejected_or_stalled_ticks`), and enforces
    explicit `observation_boundary` and `scope_limitations` reporting.
- **Multi-realm live `EncounterScene` GPU benchmark binary & isolated runner
  (`apps/scene-session/native_engine_loop_benchmark.cpp`,
  `tools/benchmark-native-engine-loop.py`):**
  - Benchmarks 4 reproducible arms across Celtic (`CFsec01`, 2w matched A/B
    `vfx_off` vs `full_vfx` exercising Summon PrintFX, Invisibility `trans25`,
    Iron Skin `metal` LUT, Fire/Totem/Fireball Spell VFX + FXA dynamic lights +
    feathered FoW), Greek (`GPsec01`, 4w 2v2), and Medieval (`MCsec00`, 4w FFA).
  - Enforces `rgba_readbacks == 0` on `presentGpu()` and runs cleanly under
    isolated `xvfb-run` with disposable `XDG_RUNTIME_DIR`/`XDG_CONFIG_HOME` and
    disabled desktop portals.
- **Verification (Clang 22.1.8 + Ninja + lld + shared `ccache`, `RelWithDebInfo`,
  `-Wall -Wextra -Werror -pedantic`):**
  - `renderer-engine-loop-benchmark-test`: **PASS** (quantiles, pacer-wait vs
    time-to-pacer separation, rejected-tick filtering, matched-workload guard,
    JSON/table formatting).
  - `tools/benchmark-native-engine-loop.py` on `llvmpipe (LLVM 22.1.8, 128 bits)`
    (`observation_boundary = world_update_entry_to_pacer_entry_offscreen_gl`,
    `0` CPU `rgba_readbacks` across all arms):
    - Combined-tree uncapped 4-arm run (`n=36`, `warmup=4`, `pace_hz=0`):
      - `celtic_forest_vfx_off`: time-to-pacer p50/p95 **13.60 / 18.37 ms**,
        pacer wait **0.00 / 0.00 ms**, sim p50 **0.37 ms**, prep p50 **0.82 ms**,
        render p50/p95 **8.46 / 12.53 ms**, presentGpu p50 **3.22 ms**, **12.5** draws/f.
      - `celtic_forest_full_vfx`: time-to-pacer p50/p95 **33.67 / 43.09 ms**,
        pacer wait **0.00 / 0.00 ms**, sim p50 **0.61 ms**, prep p50 **1.96 ms**,
        render p50/p95 **30.14 / 37.90 ms**, presentGpu p50 **0.21 ms**, **20.7** draws/f.
      - Matched A/B delta (`full_vfx` vs `vfx_off`, `CFsec01_2w_seed19_t36_w4`):
        time-to-pacer p50/p95 **+20.07 / +24.72 ms**, render p50/p95 **+21.68 / +25.37 ms**,
        **+296** draw calls (`+8.2`/f), **0** readbacks.
      - `greek_plains_2v2_full`: time-to-pacer p50/p95 **17.47 / 25.29 ms**,
        sim p50 **0.98 ms**, render p50/p95 **14.20 / 22.03 ms**, **19.8** draws/f.
      - `medieval_camelot_4ffa_full`: time-to-pacer p50/p95 **17.97 / 24.90 ms**,
        sim p50 **0.73 ms**, render p50/p95 **14.54 / 20.11 ms**, **27.9** draws/f.
    - Paced 20 Hz run (`celtic_forest_full_vfx`, `n=20`, `warmup=2`, `pace_hz=20`):
      time-to-pacer p50/p95 **35.12 / 44.88 ms**, pacer wait p50/p95 **14.94 / 26.21 ms**
      (reported separately), **0** readbacks.
  - `./tools/original-manifest.sh verify`: **2,927/2,927** verified.
- **Scope boundary & limitations:** Offscreen `EncounterScene::presentGpu()`
  without window-system compositor swap-buffer wait or QWidget HUD paint;
  software `llvmpipe` measurements reflect CPU rasterization rather than
  hardware GPU submission; pure-native scope only (`live_equivalence` and
  `live_replacement` remain unpromoted).

## Native Sprite PrintFX, Colour-LUT Palettes & FXA Dynamic Point Lights (`SceneSession` / `EncounterScene`), 2026-12-15

Wired the offline `sprite_printfx` Colour-LUT processor, 17-program `PrintFX`
state machine (`CFG/Encrypted/printfx.cfg`), and `CFG/Encrypted/effects.cfg`
(`FXA`) dynamic point-light metadata into the live GPU-direct `SceneSession` and
`EncounterScene` rendering pipeline with zero GPU-to-CPU readbacks
(`rgbaReadbacks == 0` on `presentGpu()`):

- **GPU-direct dynamic point-light tile emitter
  (`renderer/scenes/sprite_printfx.{hpp,cpp}`):**
  - Added `DynamicPointLight` and `emitDynamicPointLightDraws(...)` rendering
    radial RGB565 point lights via `applyDynamicPointLight` into bounded
    `<=64x64` cropped additive `ColourRectangle` `SceneDraw` tiles compatible
    with `SceneRenderer::validate()`.
- **Status Colour-LUT & multi-pass PrintFX pipeline
  (`apps/scene-session/{source_snapshot.hpp,native_source.{hpp,cpp},session.{hpp,cpp}}`):**
  - Extended `SceneLayerSource` with `colorLut` and `printFxStep`,
    `SceneSourceSnapshot` with `colorLutConfig`, and `NativeSceneSourceBindings`
    with opt-in `enableStatusPrintFx`, `colorLutConfig`, and
    `activePrintFxSteps` (leaving legacy `crocodileViewZero` parity scenes
    untouched).
  - Mapped live creature status effects in `nativeSceneSnapshot` to Colour-LUTs
    (`stone` for Gorgon Stare `status744`, `metal` for Iron Skin `mitigation90`,
    `redTint` for Blood Lust `bloodLust && timer94`, `pale` for Illusion
    `lifespan`, `blue` for Levitate `status819`) and steady-state/transition
    `PrintFxStep` passes (`trans25` Invisibility, `trans50+shimmer2` Illusion,
    `outlineGold`/`outlinePink`/`outlineBlue` for Excalibur/Poison/Levitate/Haste).
  - Added a bounded 256-entry RGB565 `statusLutCache_` in `SceneSession` to
    transform indexed sprite palettes (`transformColorLut` + `CFX_BLUE` +
    `lightAdjuster`) on the GPU with zero readbacks, and emitted multi-pass
    GPU `SceneDraw` continuations for `trans25/50/75`, `inc`, horizontally
    unclipped `tintOutline` (`outlineGold`/`outlineBlue`/`outlinePink`),
    `SpriteRowEffect` (`shimmer2..8`), and `displace` (`water`).
- **Live catalog loading, transition PrintFX tracker & FXA lighting
  (`apps/scene-session/{CMakeLists.txt,encounter_vfx_fow.{hpp,cpp},encounter_scene.{hpp,cpp}}`):**
  - Linked `mnm-encrypted-cfg-catalog` into `mnm-encounter-scene` and loaded
    installed `CFG/Encrypted/{tables,printfx,effects}.cfg` in `EncounterScene`
    (with canonical fallbacks).
  - Tracked per-actor spawn (`PrintFxId::summon`), subversion
    (`PrintFxId::subvert`), teleport (`PrintFxId::reappearTeleport`), and hit
    damage (`PrintFxId::flash`, 5-tick finite cycle) transitions across ticks
    via `render::advancePrintFx`, exposing telemetry accessors
    (`activePrintFxCount()`, `lastColorLutActorCount()`,
    `lastPrintFxActorCount()`, `printFxCatalog()`, `effectTypeCatalog()`).
  - Implemented `buildEncounterDynamicLights(...)` in `encounter_vfx_fow.cpp`
    using `render::resolveEffectRenderMetadata(..., effectCatalog)` for active
    spell projectiles/hazards/totems, cast windups, observation beacons, and
    open mission portals; submitted additive light tiles before Fog-of-War so
    unexplored shroud masks light bleed cleanly.
- **Verification (Clang 22.1.8 + Ninja + lld + shared `ccache`, `RelWithDebInfo`,
  `-Wall -Wextra -Werror -pedantic`):**
  - `renderer-printfx-lut-test working/game-nocd`: **PASS** (including new
    `emitDynamicPointLightDraws` contract, 17/17 `printfx.cfg` & 89/89
    `effects.cfg` parity).
  - `renderer-spell-vfx-test`: **PASS**.
  - `realm-battle-scene-test working/game-nocd` (isolated `xvfb-run` +
    `llvmpipe`): **PASS** (`frames=576`, verifying installed 17 PrintFX + 89
    FXA catalogs, Summon transition PrintFX, Invisibility `trans25`, Iron Skin
    `metal` Colour-LUT, FXA dynamic light emission & toggling, and
    `rgbaReadbacks == 0` on `presentGpu()`).
  - `pure-native-battle-test working/game-nocd` (isolated `xvfb-run` +
    `llvmpipe`): **PASS** (`mnm-qt-shell` also built cleanly).
  - `./tools/original-manifest.sh verify`: **2,927/2,927** verified.
- **Scope boundary:** Native `SceneSession` / `EncounterScene` rendering and
  offline/unit renderer tests only; `live_equivalence` and `live_replacement`
  remain unpromoted.

## Live 3D Bury Terrain Deformation, Flying Elevation & GPU Projected Ground Shadows (`SceneSession` / `EncounterScene`), 2026-12-15

Implemented live visible 3D terrain raising for Bury (spell 38) and GPU-direct
flying-creature elevation with ground-projected shadows in `EncounterScene` and
`SceneSession`, preserving zero CPU readbacks (`rgbaReadbacks == 0` on
`presentGpu()`):

- **Live 3D Bury terrain deformation (`apps/command-session/native_regional_graph.cpp`,
  `apps/native-encounter/spell_catalog.cpp`):**
  - Updated `editNativeTerrain` to clear `cell.links & 0x80` when placing a
    non-zero terrain block (so `traverseTerrainInto` renders newly raised solid
    blocks immediately) and restore `0x80` when clearing a cell back to empty
    unoccupied air.
  - Updated `applyBuryTerrainEdit` (spell 38) to locate the highest terrain
    surface in each column of the 3x3 impact footprint (`classification_94 > 0`,
    both full blocks `h == 16` and flat surface carpets `0 < h < 16`), place an
    authentic full-height `classification_94 == 16` solid block from the realm's
    own terrain catalog (`flags & ~0x4000`), and lift any shallow surface topper
    (e.g. grass carpet) onto `raiseZ + 1` when unoccupied.
  - Fixed a regression in `advanceExtendedWizardEffects` where
    `maint.flight809 == 0` stripped `a.flag104` from natural flyers (`canFly`)
    on every tick; Ornithopter expiration now applies only to non-native flyers.
- **Flying elevation lift & GPU-direct projected ground shadows
  (`apps/scene-session/{source_snapshot.hpp,native_source.{hpp,cpp},session.cpp,encounter_scene.cpp}`):**
  - Added `SceneLayerSource::{emitGroundShadow, shadowOffsetY}` and
    `NativeSceneSourceBindings::{visualElevationAndShadows, flyingHeights, terrainHeights}`
    (enabled for realm battles and scripted campaign missions in
    `EncounterScene`, leaving legacy `crocodileViewZero` Plains scenes untouched).
  - `nativeSceneSnapshot` scans downward from each living creature's cell (and
    2x2 footprint for wide units) using `classification_94` heights to compute
    exact `surfaceFineZ`, lifts airborne creatures (`ai.flying`, `flag104`,
    Ornithopter `flight809`, Levitate `status819`) above `surfaceFineZ` with a
    deterministic hover bob, and records `shadowOffsetY = max(0, fine.z - surfaceFineZ)`.
  - `SceneSession::compose` emits a `CompositeMode::projectedShadow` draw
    (`kind = 1`, `priority = 3`, ground depth `depth.z - shadowOffsetY`, clipped
    to viewport/canvas bounds) directly on the GPU render queue without CPU
    readbacks.
- **Verification (Clang 22.1.8 + Ninja + lld + shared `ccache`, `RelWithDebInfo`,
  `-Wall -Wextra -Werror -pedantic`):**
  - `realm-battle-scene-test` (headless `xvfb-run` + `llvmpipe`): **PASS**
    (`frames=572`, verifying grounded wizard `projectedShadow` at ground level,
    flying Griffin altitude-offset `projectedShadow >= 16px` below body, Bury 3D
    solid block raise + `> 400px` rendered terrain diff with VFX off, and
    `rgbaReadbacks == 0` on `presentGpu()`).
  - `encounter-hud-test` (headless `xvfb-run` + `llvmpipe`): **PASS** (`3/3`).
  - `native-wizard-spellbook-test`: **PASS** (`spells=catalog_all`,
    `total_ms=8769`).
  - `all-regions-scene-sweep-test` (headless `xvfb-run` + `llvmpipe`):
    **36/37 PASS** (only pre-existing `Greek/REGION6` `native wizard actor/mana
    identity` failure on `master`).
  - `./tools/original-manifest.sh verify`: **2,927/2,927** verified.
- **Scope boundary:** Native `EncounterScene` / `SceneSession` visual
  presentation and Bury 3D terrain editing only; `live_equivalence` and
  `live_replacement` remain unpromoted.

## Native Sprite PrintFX, Palette Colour-LUT (`tables.cfg`) & FXA Dynamic Light Engine (`renderer/scenes/`), 2026-12-15

Implemented a pure-native, Qt-free sprite PrintFX, palette Colour-LUT, and FXA
lighting engine inside `mnm-scene-renderer` (`renderer/scenes/sprite_printfx.{hpp,cpp}`),
consuming the decoded `CFG/Encrypted/{tables,printfx,effects}.cfg` data structs
without adding asset-I/O dependencies to the renderer library:

- **Palette & pixel Colour-LUT processor (`tables.cfg`):**
  - Implemented `ColorLutEffect` (`normal`, `stone`, `metal`, `redTint`, `pale`, `blue`),
    `ColorLutConfig` (`colorLutConfigFromCatalog` + `canonicalInstalledColorLutConfig`),
    deterministic `transformColorLut`, 256-entry `buildPaletteRgb565Lut`, and in-place
    `applyColorLutToRgb565Image` (preserving color-key transparent pixels bit-for-bit).
- **Multi-step PrintFX state machine & 4-pass RGB565 compositor (`printfx.cfg` `PRINTFX_0..16`):**
  - Implemented `canonicalInstalledPrintFxCatalog()` (verified field-for-field against
    all `17/17` shipped `CFG/Encrypted/printfx.cfg` programs: Normal, FadeIn/FadeOut,
    Trans25/50, Blue/Pink/Gold Outlines, Summon/SummonWraith, Flash, Illusion
    Normal/Wraith, Unsummon, Teleport Disappear/Reappear, Subvert).
  - Implemented `startPrintFx`, `currentPrintFxStep`, and `advancePrintFx` handling
    `FrameSteps == 0` steady-state loops, `LOOP` wraparound, `END` terminal hold, and
    `CALLBACK` completion signaling.
  - Implemented `compositeSpriteWithPrintFx` (offset shadow pass + Passes 1..3 covering
    `PRT_NORMAL`, `PRT_TRANS25/50/75`, `PRT_OUTLINE_BLUE/GOLD/PINK`,
    `PRT_SHIMMER_2/3/6/8`, `PRT_WATER` sinusoidal ripple, `PRT_INC`, `PRT_SHADOW`,
    `CFX_BLUE`, and `LightAdjuster` brightening) plus `emitPrintFxSpriteDraws` producing
    `<= 64x64` `ColourRectangle` `SceneDraw` tiles compatible with `SceneRenderer`.
- **FXA lighting & height-clip metadata (`effects.cfg` `FXA_0..88`):**
  - Added `resolveEffectRenderMetadata` and radial quadratic-falloff
    `applyDynamicPointLight` over RGB565 canvases.
- **Verification (Clang 22.1.8 + Ninja + lld + shared `ccache`, `RelWithDebInfo` + `ASan+UBSan`, `-Wall -Wextra -Werror -pedantic`):**
  - `renderer-printfx-lut-test working/game-nocd` (RelWithDebInfo & ASan+UBSan):
    **all passed** (`tables.cfg` parity, **17/17** `printfx.cfg` step-by-step parity,
    **89/89** `effects.cfg` FXA resolution, LUTs, state machine, compositor, `SceneDraw`
    tile emission, and point lights).
  - `renderer-spell-vfx-test` (RelWithDebInfo & ASan+UBSan): **all passed**.
  - `./tools/original-manifest.sh verify`: **2,927/2,927** verified.
- **Scope boundary:** Headless pure-native `renderer/scenes/` PrintFX/Colour-LUT
  pipeline only; live `EncounterScene` actor-status/spell-cast binding and
  `live_equivalence` / `live_replacement` remain unpromoted.

## Wire GPU-direct additive Spell VFX & feathered isometric Fog-of-War into `SceneSession` / `EncounterScene`, 2026-12-15

Wired the pure-native spell VFX rasterizer and a new GPU-direct isometric
feathered Fog-of-War emitter directly into `SceneSession` and `EncounterScene`
with zero CPU readbacks (`rgbaReadbacks == 0` on `presentGpu()`):

- **Additive RGB565 `ColourRectangle` & GPU isometric FOW emitter
  (`renderer/scenes/scene_renderer.cpp`, `renderer/scenes/spell_vfx.{hpp,cpp}`):**
  - Enabled `CompositeMode::additive` for non-RGB555 `ColourRectangle` draws in
    `SceneRenderer::validate` (bypassing `smallColourRects` batching when
    additive) and `emitSpellVfxDraws(...)`, allowing zero-valued scratch pixels
    to leave underlying terrain/sprites untouched while glowing VFX pixels add
    via GPU saturating RGB565 blending (`GlBlitter::composite` mode 7).
  - Added `IsometricFogTransform`, `IsometricFogStyle`, and
    `emitIsometricFogOfWarDraws(...)`: quadtree-subdivides `<= 64x64` viewport
    regions down to `minTileSize` (default `8x8`) along bilinear-feathered sight
    contours, emitting GPU `ColourRectangle` shroud tiles across three
    attenuation bands (`quarterSource` 25% feather edge, `half` 50% explored
    shroud, `quarterDestination` 75% unexplored fog) and emitting zero draws in
    fully visible regions.
- **`SceneSession` post-draws & `EncounterScene` VFX/FOW builder
  (`apps/scene-session/session.{hpp,cpp}`, `apps/scene-session/encounter_vfx_fow.{hpp,cpp}`,
  `apps/scene-session/encounter_scene.{hpp,cpp}`,
  `apps/scene-session/encounter_hud_adapter.cpp`):**
  - Added optional `SceneFramePlan::postDraws` appended during
    `SceneSession::render(...)` without altering `plan.queue` or `pickDraws`.
  - Enabled `cacheColourRectangles = true` and raised `EncounterScene`'s
    draw limit to `24576`, bounding post-draw emission strictly within remaining
    draw budget.
  - Projected Stage S6 persistent AoE hazards, totems, lightning/Chain Lightning
    arcs, area/bombardment projectiles, terrain-edit/buff/debuff rings, wizard
    cast-windup auras, Stage S5 creature projectiles (`SPELL_93..100`), owner-0
    observation-point beacons, and S7b open `MissionPortal` rings into
    `SpellVfxFrame` via `TerrainViewProjection`, followed by GPU feathered
    isometric Fog-of-War anchored exactly to `TerrainCamera` across views `0..3`.
  - Exposed `setInWorldSpellVfx`, `setInWorldFogOfWar`, and `lastVfxStats()` on
    `EncounterScene`, and avoided duplicating raw QPainter ellipses/polylines in
    `paintEncounterOverlays` when GPU in-world VFX is active while retaining
    installed effect sprites, `"PORTAL"` labels, health bars, and status icons.
- **Headless verification (Clang 22.1.8 Release, `-Wall -Wextra -Werror -pedantic`, `xvfb-run` + `llvmpipe`):**
  - `renderer-spell-vfx-test`: passed (including new `CompositeMode::additive`
    tile emission and `emitIsometricFogOfWarDraws` quadtree/band/visible-fast-path
    checks).
  - `colour-rectangle-cache-test` & `small-colour-batch-test`: passed (`14/14`
    full-frame comparisons).
  - `realm-battle-scene-test`: passed (`realms=3`, `s5_s6_spellbook=ok`,
    `s7b_mission=ok`, verified `rgbaReadbacks == 0` on `presentGpu()`, active
    Fire/Totem additive brightening `> 200 px` on `present()` without QPainter
    overlays, and GPU FOW darkening `> 2000 px` in unexplored terrain while
    preserving `> 2000 px` around the visible wizard bit-for-bit untouched).
  - `all-regions-scene-sweep-test`: passed `37/37` Celtic/Greek/Medieval
    stitched campaign regions with GPU VFX + FOW enabled.
  - `encounter-hud-test`: passed (`3/3`).
  - `./tools/original-manifest.sh verify`: `2,927` original files verified.
  - Scope boundary: pure-native `renderer/scenes/` and `apps/scene-session/`
    integration; `live_equivalence` / `live_replacement` remain unpromoted.

## Pure-native RGB565 spell VFX rasterizer, `SceneDraw` tile emitter & feathered FOW (`renderer/scenes/spell_vfx.*`), 2026-12-15

Added a standalone pure-C++ spell VFX and fog-of-war post-processing module in
`renderer/scenes/spell_vfx.{hpp,cpp}` (compiled into `mnm-scene-renderer` with
zero Qt widget, Wine, or DirectDraw dependencies):

- **RGB565 spell VFX rasterizers (`renderer/scenes/spell_vfx.{hpp,cpp}`):**
  - `packRgb565`, `unpackRgb565`, `blendRgb565Alpha`, and saturating
    `blendRgb565Additive` (zero wraparound).
  - `drawGroundRing(...)` plus presets (`makeHazardRing`, `makeTotemRing`,
    `makeCastWindupRing`) for isometric-foreshortened AoE/hazard/totem/cast-windup
    ellipses with solid, dashed, pulsing-aura, and rippled hazard-fill modes.
  - `drawLightningArc(...)` for deterministic seeded midpoint-jittered
    chain-lightning and magic beams with hot core, additive bloom halo, and
    endpoint flashes.
  - `drawProjectileTrail(...)` for tapered fireball/missile motion trails with
    bright spherical heads and deterministic spark flecks.
  - `renderSpellVfx(...)` and `emitSpellVfxDraws(...)`, tiling non-empty VFX
    regions into tightly cropped `<= 64x64` clipped `ColourRectangle`
    `SceneDraw` entries strictly compliant with `SceneRenderer::validate(...)`.
- **Smooth bilinear-feathered Fog-of-War (`applyFeatheredFogOfWar`):**
  - `FogOfWarGrid` (`fromStates` helper for `unexplored`/`explored`/`visible`
    or continuous `0..255` visibility grids) and `FogOfWarStyle` (bilinear
    feathering or discrete stepped mode).
  - Preserves fully visible pixels (`visibility == 255`) bit-for-bit untouched
    via a zero-loss fast path while smoothly interpolating brightness and tint
    across visible → explored shroud → unexplored boundaries.
- **Headless verification (Clang 22.1.8, Release + ASan+UBSan, `-Wall -Wextra -Werror -pedantic`):**
  - `renderer-spell-vfx-test` (Release via `ctest -R native-spell-vfx-and-fow`
    and Debug ASan+UBSan): passed (`RGB565` saturation, isometric ellipse rim &
    clipping isolation, cast-windup growth, seeded lightning determinism &
    offscreen clipping, monotonic projectile trail taper & sparks, `<= 64x64`
    `SceneDraw` tile bounds/non-empty checks, bilinear-feathered FOW monotonic
    multi-step gradient + zero-loss visible preservation, and `NaN`/zero-size
    negative controls).
  - `./tools/original-manifest.sh verify`: `2,927` original files verified.
  - Scope boundary: pure-native `renderer/scenes/` VFX/FOW primitives only;
    `EncounterScene` integration and `live_equivalence` / `live_replacement`
    remain unpromoted.

## Clean resident RGB565 Unlock fast path for post-queue scene cleanup (`0x4fd5a7`), 2026-12-15

Eliminated the redundant per-tick 960 KiB snapshot allocation/copy, 960 KiB
scalar dirty scan (`command_dirty_regions_layout`), and 120 KiB dirty-mask
zeroing at the post-queue DirectDraw `Unlock` (`0x4fd5a7` inside `0x4fd280`)
when a resident World surface remains untouched by CPU writes under SM14 full
bypass (complementary to `64c5db462`'s lockless native-HUD path; covers classic
HUD, fallback, and all non-lockless resident unlocks):

- **Zero-cost clean check & conditional dirty clear
  (`runtime/native-draw/cpu_guard.h`, `runtime/native-draw/history.h`):**
  extended `NativeDrawCpuLeaseMaskV1` with `action == 3`, returning `1` iff the
  locked RGB565 surface remained continuously guarded under mode 3 with zero
  CPU writes (`!cpu_dirty_count && !cpu_dirty_partial`) and failing closed (`0`
  / `NS_BUSY` / `ND_INVALID`) otherwise; skipped the 120 KiB `ns_guard_dirty_clear`
  zero loop when already clean.
- **Clean resident unlock fast path (`runtime/render/lock_lifecycle.h`,
  `runtime/render/owned_session.h`):** added `game_session_unlock_clean` and
  `MNM_RENDER_CLEAN_UNLOCK` (default `1`, opt-out `0`), skipping
  `game_buffer_allocate` + `NativeDrawCpuLeaseSnapshotV1` +
  `session_resident_unlock` when a continuous non-archived full lock bound by
  `RenderResidentWorldV1` reports `action == 3 -> 1` and exact `SessionSurface`
  layout match, while transferring `slot->base` directly back into
  `GameSurface` and falling back fail-closed to `MASKED_UPDATE` on any CPU
  write.
- **Matched-binary PE32 regression test (`tests/render-clean-unlock-probe.c`,
  `tests/test-render-clean-unlock.py`):** verifies `action == 3` contract
  checks, byte-for-byte identical `MNMCMD05` wire streams (`1,920,610` bytes,
  `ops={1:2, 6:1, 19:13, 20:1, 7:2, 8:1}` vs `MNM_RENDER_CLEAN_UNLOCK=0`),
  VEH+DirectStore dirty fallback to `MASKED_UPDATE`, and clean unlock recovery
  (`0.6709 -> 0.0075 ms` combined-tree on `41f9707dc`; `0.4033 -> 0.0227 ms`
  sandbox / `0.8226 -> 0.0033 ms` standalone on `88bf97348`).

The [live observation report](../clean-resident-unlock-20261215.json)
(`NR.clean-resident-unlock-20261215`, SHA-256
`9956370f3c2d1f29b61db21e2f6ac50e393fda8487319c2a4f31b523a6237853`, 9,255 bytes;
bounded inputs archive `clean-resident-unlock-20261215-inputs.bin`, SHA-256
`33f7f4bbc2d1823d8a11a72524f8b64105ffc76f84ef099ba108ce6ef1ef16b7`, 11,231
bytes) records Apple M1 (`Apple M1 (G13G B1)`, private `1440x1000` KWin +
rootful Xwayland, `glxinfo -B` + XTest verified, `original/` 2,927/2,927
verified before/after) verification: 89/89 automated tests passed
(`tests/test-render-clean-unlock.py` and 84/84
`tests/test-native-player-launcher.py` re-verified on combined `41f9707dc`, plus
4/4 `MnmRender.dll` selftests) and 4-arm matched-binary ABBA Quick Battle
`MNM_ENGINE_CADENCE_TRACE=1` runs on `88bf97348` (`Celtic Forest Two (large)`,
`1,767/1,767` SM14 full-bypassed Worlds, `0` fallbacks, `0` native readbacks,
normal Quit on 4/4):
- **Baseline (`MNM_RENDER_CLEAN_UNLOCK=0`):**
  - `arm-a1`: `n=408`, `time_to_pacer_ms` median `17.99 ms` / p95 `29.36 ms`,
    `inside_pacer_ms` median `31.84 ms` / p95 `36.33 ms`,
    `world_queue_to_pacer_ms` (`n=404`) median `11.00 ms` / p95 `16.02 ms`.
  - `arm-a2`: `n=470`, `time_to_pacer_ms` median `22.70 ms` / p95 `30.81 ms`,
    `inside_pacer_ms` median `27.03 ms` / p95 `36.25 ms`,
    `world_queue_to_pacer_ms` (`n=459`) median `13.22 ms` / p95 `17.29 ms`.
- **Candidate (`MNM_RENDER_CLEAN_UNLOCK=1`):**
  - `arm-b1`: `n=470`, `time_to_pacer_ms` median `17.68 ms` / p95 `27.18 ms`,
    `inside_pacer_ms` median `32.15 ms` / p95 `37.66 ms`,
    `world_queue_to_pacer_ms` (`n=462`) median `10.41 ms` / p95 `14.49 ms`.
  - `arm-b2`: `n=449`, `time_to_pacer_ms` median `23.27 ms` / p95 `43.40 ms`,
    `inside_pacer_ms` median `26.57 ms` / p95 `36.47 ms`,
    `world_queue_to_pacer_ms` (`n=442`) median `10.50 ms` / p95 `15.83 ms`.
- **ABBA `world_queue_to_pacer_ms` delta:** mean-of-medians `12.11 -> 10.45 ms`
  (**`-1.66 ms` / `-13.7%`**), mean-of-p95 `16.66 -> 15.16 ms` (**`-1.50 ms` /
  `-9.0%`**); live Quick Battle AI simulation (`update_to_queue_ms`) varies
  independently across runs. `live_equivalence` and `live_replacement` remain
  unpromoted.

## 4K LiveSceneWorldPlayer budgets, pickSnapshot scratch reuse, and live 1080p/4K verification, 2026-12-15

Raised `LiveSceneWorldPlayer` draw and batch budgets for dense 4K maps, removed
per-frame `pickSnapshot` allocations in `SceneSession`, fixed a `BUILD_TESTING=ON`
Qt6::Gui link regression on `menu-session-destruction-test`, added
`GpuFrame::compatibleSnapshot` regression coverage, and verified live combined
`./run-native.sh` Campaign sessions on Apple M1 at `1920×1080` and `3840×2160`:

- **4K draw/batch budgets (`apps/scene-session/live_world_player.cpp`):** raised
  `limits.draws`, `limits.rendering.draws`, and `SceneBatchBudget` from
  `16,384` / `16 MiB` to `65,536` draws / `32 MiB` when `!optBaseline_`.
- **`pickSnapshot` allocation cleanup (`apps/scene-session/session.hpp`,
  `apps/scene-session/session.cpp`):** replaced per-frame `std::map` bank lookup
  and double-buffered `cellPickEntries` copying with reusable scratch buffers
  (`pickBankIndicesScratch_`, `creaturePickEntriesScratch_`) and an exact-order
  in-place reverse merge directly inside `pickSnapshot->entries`.
- **Build & snapshot regression coverage (`apps/qt-shell/CMakeLists.txt`,
  `tests/render-blit-test.cpp`):** linked `menu-session-destruction-test` to
  `Qt6::Gui` (required by `live_minimap_reader.hpp` → `hud_snapshot.hpp`) and
  added cross-owner, pixel-format, and non-unique lease checks for
  `GpuFrame::compatibleSnapshot` / `GpuFrame::snapshot`.
- **Live Apple M1 `1920×1080` & `3840×2160` verification:** `MNM_NATIVE_HUD=1`
  + `MNM_NATIVE_VIEWPORT` ran **4,111 live `1920×1080` worlds** (`prepare 5.02 ms`
  + `render 3.20 ms` + `present 0.13 ms` = `8.35 ms/world`, live paint 60 FPS)
  and **149 live `3840×2160` 4K worlds** (2,944 total worlds, `prepare 3.29 ms`
  + `render 4.02 ms` + `present 0.15 ms` = `7.46 ms/world`) with `0` fallbacks,
  `0` cache evictions, and `0` native readbacks.

The [observation report](../live-4k-budget-pick-cleanup-20261215.json)
(`LSW.live-4k-budget-pick-cleanup-20261215`, SHA-256 `871ecdb0da4132c741583781847d60eba673113cd78501cb19e3d983cba6b4bc`, 11059 bytes; bounded
inputs archive `live-4k-budget-pick-cleanup-20261215-inputs.bin`, SHA-256
`2a11f6156251a4ca2ddca6eb616b3a91df3f4786e208bf33e26a94e28113882c`, 10130 bytes) is stored in SQLite (`working/coverage/evidence-pending.sqlite3`).
No `live_equivalence` or `live_replacement` status is promoted.

## Unified 64M renderer global pixel ceiling for 4K sprite atlasing, 2026-12-14

Fixed a stale `16,777,216` (16M) global surface pixel cap in
`renderer/resources/sprite_atlas.cpp`, `renderer/resources/resource_cache.cpp`,
and `renderer/gpu_canvas_mirror.cpp` that had not been updated when commit
`43d47ab86` raised `GlBlitter`'s global pixel budget to 64M for 4K viewports.
At `3840×2160`, the `background_` + `canvas_` pair (`16.59M` pixels) left only
`188,416` pixels under the stale 16M cap, forcing `SpriteAtlas` to shrink its
pages from `2048×2048` down to `256×256` and thrash 100+ draw/evict cycles per
frame:

- **Shared `maxRendererSurfacePixels` (`renderer/blit.hpp`, `renderer/blit.cpp`,
  `renderer/resources/sprite_atlas.cpp`, `renderer/resources/resource_cache.cpp`,
  `renderer/gpu_canvas_mirror.cpp`):** introduced `maxRendererSurfacePixels =
  64u * 1024u * 1024u` and used it for all global `renderer_.stats().pixels`
  checks while keeping existing per-atlas/per-cache `pixelLimit_` and 64-handle
  limits intact.
- **4K regression test (`tests/sprite-atlas-test.cpp`):** allocates two
  `3840×2160` external surfaces (`16.59M` pixels) and asserts `SpriteAtlas`
  still allocates a full `2048×2048` page with `0` evictions.

The [observation report](../atlas-4k-pixel-budget-20261214.json)
(`LSW.atlas-4k-pixel-budget-20261214`, SHA-256 `9bbea24f238674c1bbd2baf1d02c2f9a3c596f5d6182604699ac02e56e518a54`,
12,868 bytes; bounded inputs archive
`atlas-4k-pixel-budget-20261214-inputs.bin`, SHA-256 `2b3e797aea244d8bdf46a1fee05c0ae74f279a942fd4a1811ace3059b143583a`,
3,318 bytes) records Apple M1 (`Apple M1 (G13G B1)`, Mesa
`26.2.7`) verification: 19/19 unit tests passed and P-core pinned
(`taskset -c 4-7`) `3840×2160` 4K ABBA benchmarks dropped from **49.0–60.1 ms**
to **1.97–3.38 ms** (**17.8×–24.9× faster** over `b0f952dfa`; **57.4×–101.7×**
faster over `6ed68fca8`; **296–507 FPS**; GPU `1.84–2.65 ms`) with exact
bit-for-bit RGB565 SHA-256 matches across Camelot, Swamp, and Forest.
`live_equivalence` and `live_replacement` remain unpromoted.

## Native-width OpenGL textures (`GL_R8UI`/`GL_R16UI`), direct `GL_R16UI` palette bank, and `SceneSession` cleanup, 2026-12-14

Reduced GPU framebuffer/texture bandwidth and VRAM footprint by 2×–4× across
`GlBlitter` and eliminated redundant per-frame `SceneSession` CPU work while
preserving bit-for-bit identical RGB565 pixels and all existing
`textureUploadBytes` contracts:

- **Native-width GPU integer textures (`renderer/blit.cpp`):** allocated 8-bit
  surfaces and atlas masks as `GL_R8UI` (1 B/px) and 16-bit RGB565/RGB555
  canvases, sprites, `scratch` snapshots (`scratchFormat`), `maskedColour`
  (`maskedFormat`), and `frozen` overlap copies as `GL_R16UI` (2 B/px), keeping
  24/32-bit surfaces as `GL_R32UI` (4 B/px).
- **Direct `GL_R16UI` palette bank (`renderer/blit.cpp`):** switched
  `paletteBank` to `GL_R16UI` (`256×1024` cached = 512 KiB; `256×64` baseline =
  32 KiB), changed `instancePalettes` to `std::array<std::uint16_t, 256>`, and
  uploaded directly via `GL_RED_INTEGER` / `GL_UNSIGNED_SHORT` (removing the
  `GLuint` widening copy loop).
- **On-visit terrain cell validation & lazy animation staging
  (`apps/scene-session/session.{hpp,cpp}`):** replaced the per-frame full-map
  100K–260K cell validation sweep with fail-closed bounds checking on visited
  cells in `compose()`, and added lazy `StagedAnimation` staging so frames with
  no active ANI receivers or `visualTicks` skip `animations_.stage()` /
  `publish()` and temporary map/set allocations.

The [live observation report](../gl-native-width-textures-20261214.json)
(`LSW.gl-native-width-textures-20261214`, SHA-256
`bd78301f45d9e4eb832f7a22b2ebd73b979b991dec4832304fb409bf9f8f1894`, 27,619 bytes;
bounded inputs archive `gl-native-width-textures-20261214-inputs.bin`, SHA-256
`1a6c0bc6211466aa94e1e48b070845c3a1fe7655fb7ce600e9ba65544f840d62`, 61,091 bytes)
records Apple M1 (`Apple M1 (G13G B1)`, Mesa `26.2.7`) verification:
76/76 unit tests passed (45 reconstruction CPU + 31 GPU/native incl.
`render-surface-formats/backend/ownership`, cached+baseline `palette-row-cache`,
`native-frame-recipe`, `render-gpu-timing`, `render-context-recovery`,
`scene-session`, `live-scene-world` incl. 4K, plus combined-tree re-verification
on `b1775defb`), 559/559 live pixel-exact parity frames (268.32M pixels, 0
different frames/pixels, 0 fallbacks) across Forest, Swamp, and Camelot,
P-core pinned (`taskset -c 4-7`) AB+BA benchmarks with hardware GPU timestamps
showing **3.18×–4.43× speedup at 3840×2160 4K** (`-68.6%` Camelot `193.8→60.9 ms`,
`-70.1%` Swamp `173.8→52.0 ms`, `-77.4%` Forest `246.1→55.5 ms`; `prepare`
`-10.8%` to `-18.1%`) and **-10.8% to -27.8% at 1920×1080** with exact RGB565
SHA-256 matches across all 9 realm×resolution cases, and 4-arm matched-binary
AB+BA Campaign cadence runs (0 fallbacks/readbacks, normal Quit; arms 2–4
contended by concurrent host load avg 7.2–11.6). `live_equivalence` and
`live_replacement` remain unpromoted.

## Live-rendering parity & acceptance closure (640×480, display rebuilds, F9 fullscreen, rare spells, Grimoire), 2026-12-14

Closed the remaining live-rendering parity and interactive acceptance gaps on
the default `./run-native.sh` (`SceneSession` + SM14 full PE32 draw+producer
bypass) path across 640×480 resolution, live `640×480 ↔ 800×600` display
rebuilds, F9 fullscreen, cursor corners/HUD tooltips, Grimoire scrolling, and
rarer spell/effect branches, fixing seven production bugs exposed during live
pixel-exact and UI verification:

- **Resolution-switch presentation lease deadlock (`apps/qt-shell/native_render_worker.cpp`):**
  evict idle mismatched-size presentation leases (`f.unique() && f.size() !=
  rendered_.size()`) before checking `leases.size() < 2`, preventing permanent
  presentation starvation when switching between `800×600` and `640×480` after
  both lease slots are populated (regression covered in
  `tests/native-render-worker-test.cpp`).
- **Iron Skin `mode == 5` aarch64 `long double` truncation (`reconstruction/rendering/palette_effects.cpp`):**
  use the template `Real` (`53-bit double` under `PaletteEffectPrecision::binary64`)
  instead of hardcoded `long double` in mode 3/4/5/6/7 helpers, eliminating
  128-bit `long double` `-1` LSB truncation on multiple-of-3 RGB sums (regression
  covered in `tests/palette-effects-test.cpp`).
- **Teleport `CFX_BLUE` creature/effect palette (`apps/scene-session/session.cpp`):**
  stopped applying `Terrain.spr`'s `0x57daa0` terrain-tint refresh to creature
  and effect `paletteIndex == 1` (`Chaos.exe` `0x50573b` and `0x49cb71` build
  creature/effect palette 1 via `0x57d690(mode=1)` `PaletteEffect::blueTint` and
  only invoke `0x57daa0` on `Terrain.spr` `0x6de558`).
- **Lightning/trail `Lines.spr` palette count (`apps/scene-session/session.cpp`):**
  index kind-9 `Lines.spr` trails at shade `0` matching `0x46a611`
  (`paletteCount = 2`, single unshaded table), resolving the `+0x0886` trail
  mismatch.
- **V24 TLV Tag 7 creature status overlays (`protocols/include/mnm/live_scene_world_v1.h`,
  `runtime/terrain-handoff/live_scene_world.h`, `apps/scene-session/*`):**
  added `MNM_LSW_EXT_CREATURE_OVERLAYS = 7` publishing all 13 active creature
  status overlays (`0x4fa9c2..0x4fb590`, including Haste `0x8d1`, ongoing
  poison/burn `0x8d5`, shield `0x744`, and carried item `0x7cc`), fixed
  `live_scene_effect_height_clipped` to skip undrawn effects and unset actor
  slots (`~0u`) preventing `MNM_LSW_ENTITIES_UNAVAILABLE`, and preserved
  `state_.visualHistory` across `source.epoch` increments on live
  `publishedLight` snapshots so skipped ticks do not wipe Haste afterimages.
- **Grimoire scroll preservation (`apps/qt-shell/grimoire_widget.cpp`):**
  guarded `setLiveCampaignReader` / `setLiveCampaignEntries` against redundant
  `populate()` calls so periodic engine refreshes preserve reader scroll position.

The [live observation report](../scene-live-parity-closure-20261214.json)
(`LSW.scene-live-parity-closure-20261214`, SHA-256
`f1817a492165c6f6fe4aa6727a9f877a98ebd6a153e057dbffec90aa5febd3cc`, 20,289 bytes)
records on Apple M1 (`Apple M1 (G13G B1)`, Clang 22.1.8 `-O3 Release`, private
`1440×1000` KWin + rootful Xwayland, XTest `(420, 290)` verified, `original/`
`2,927/2,927` verified):
- **Unit tests (6/6 suites):** `palette-effects-test`,
  `native-render-worker-test`, `live-scene-world-test`,
  `menu-resident-quit-test`, `menu-storage-bridge-test`, and
  `tests/test-native-player-launcher.py` (`84/84`) all passed.
- **Display, resolution rebuild, fullscreen & HUD (Batch 1):** `640×480`
  opt-in pixel-exact parity **32/32 compared frames (`9,830,400` pixels, `0`
  diffs, `0` fallbacks)**; pure-default `./run-native.sh` SM14 `640×480` +
  Preferences Cancel + Save/Load + live `640×480 ↔ 800×600` display rebuilds +
  Campaign Battle Results (`screen 6`) + Normal Quit (**910/910 Worlds SM14
  bypassed, `0` rasters, `0` fallbacks**); pure-default Quick Battle F9
  fullscreen (4 transitions `1440×1000 ↔ 1180×900`) + 14/14 cursor corners +
  HUD tooltip hover + Play Again x2 (**411/411 Worlds SM14 bypassed, `0`
  rasters, `0` fallbacks**).
- **All 8 rare spells (Batch 2 — Levitate `80`, Haste `82`, Iron Skin `74`,
  Invisibility `85`, Teleport `55`, Lightning `72`, Cure `41`, Subversion `54`):**
  - Opt-in pixel-exact (`--scene-session host`): **1,333/1,333 compared frames
    (`639,840,000` pixels, `0` differing pixels, `0` fallbacks)** across all 4
    spell packs (`318` + `270` + `236` + `509`), plus `Celtic/Swamp` underwater
    regression (`210/211` exact; `CFX_BLUE` 100% exact, 1 skipped-tick
    `PRT_WATER` ripple phase delta).
  - Pure-default `./run-native.sh` SM14 full bypass: **2,581/2,581 Worlds across
    all 5 packs (`640` + `456` + `425` + `642` + `418`, `0` rasters, `0`
    fallbacks, `0` readbacks)**.
- **Grimoire (Batch 3):** pure-default `./run-native.sh` Region Entry Grimoire
  passed (`success=true`, `scroll_preserved=true` across 7 refreshes, 15 ack
  states, clean exit `0`). No `live_equivalence` or `live_replacement` status
  is promoted.

## `SceneFramePlan` zero-copy pass (`flatDrawsOnly` + move-render + buffer recycling), 2026-12-14

Permanent native optimization eliminating `SceneFramePlan` double-storage,
per-frame ~1.1 MB `queue`/`ordered` `mmap`/`munmap` churn, and redundant
render-time draw copying/validation
(`apps/scene-session/{session.{hpp,cpp},live_world_player.{hpp,cpp}}`,
`renderer/scenes/scene_renderer.cpp`, `tests/live-scene-world-test.cpp`):

- **`SceneFramePlan` & `SceneSession`:** added opt-in
  `SceneFrameOptions::flatDrawsOnly`, `SceneFramePlan::draws` /
  `hasFlatDraws()`, `SceneFrameEntry::forEachRasterMove`, and
  `SceneSession::render(SceneFramePlan&&, ...)` while preserving 100% backwards
  compatibility for `const SceneFramePlan&` callers (`pickGround`, `pickActor`,
  `compareQueue`, `EncounterScene`, unit tests). Reused persistent
  `unsortedEntriesScratch_`, `reclaimedPlanQueue_`, `reclaimedPlanDraws_`, and
  `reclaimedPlanOwners_` across frames (freed in `retire()`), indexed sorted
  `queue` directly into `unsortedEntriesScratch_` without allocating an
  intermediate `ordered` vector, omitted occluded (`!draw.visible`) and
  non-rasterized draws when `flatDrawsOnly` is enabled, moved `plan.draws`
  straight into `SceneRenderer::beginFrame` (reclaiming the buffer back into
  `reclaimedPlanDraws_`), and fail-closed refused `capturePickDraws == true` on
  `flatDrawsOnly` plans.
- **`LiveSceneWorldPlayer` & `SceneRenderer`:** enabled `flatDrawsOnly` +
  `render(std::move(plan))` in `LiveSceneWorldPlayer::drawScene` (and in
  `LiveSceneWorldPlayer::draw` when neither queue witness nor raster observer is
  requested); merged `smallSpriteBatchActive_` counting into the single
  `SceneRenderer::beginFrame` validation loop and short-circuited
  `!draw.visible` at the top of `SceneRenderer::drawNext` before
  `DiagnosticCall`.

The [live observation report](../scene-session-plan-zerocopy-20261214.json)
(`LSW.scene-session-plan-zerocopy-20261214`, SHA-256
`a73c45c39082ea77fb5f81a606e6b79431c0d0a3c7af7e6a766969f096ad6404`, 26,940 bytes;
bounded inputs archive `fa2e9853871d9a3d93ed062fea96ab6115087df561299c57e6e553605563e279`,
67,826 bytes) records on Apple M1 (`Apple M1 (G13G B1)`, Mesa 26.2.7, private
`1440x1000` KWin + rootful Xwayland, XTest `x:420 y:290` verified, `original/`
2,927/2,927 verified, 0 game/renderer crashes):
- **Unit tests:** **22/22 passed** (4 reconstruction CPU tests + 18 Apple M1
  GPU/native tests including direct `SceneSession` `flatDrawsOnly` +
  move-render parity, buffer recycling, and fail-closed `capturePickDraws`
  refusal checks in `tests/live-scene-world-test.cpp`).
- **3-realm opt-in live pixel-exact parity (`--scene-session host`, 32-frame
  budget, directly exercising `flatDrawsOnly` + move-render):** **96/96
  compared frames exact (`46,080,000` pixels, `0` differing pixels, `0` outside
  diffs, `0` fallbacks)** across `Celtic/Forest` (`32`), `Celtic/Swamp` (`32`),
  and `Medieval/Camelot` (`32`).
- **P-core pinned deterministic 3-realm AB+BA benchmark (`taskset -c 4-7`,
  `3e8b8ea9c` baseline vs candidate, 1,000 frames/arm/realm, bit-for-bit
  identical RGB565 SHA-256 on all 3 installed maps):**
  - `Medieval/Camelot` (`MCsec00.map`, `1,516` hits/f, `632e9c2132717ede`):
    `prepare` `0.449 -> 0.428 ms` (-4.7%), `render` `0.481 -> 0.404 ms`
    (**-15.9%**), `prepare + render` `0.930 -> 0.832 ms` (**-10.5%**),
    `total` `1.078 -> 0.995 ms` (-7.7%).
  - `Celtic/Swamp` (`CSsec00.map`, `963` hits/f, `2d106c348a8aba1e`):
    `prepare` `0.283 -> 0.268 ms` (-5.2%), `render` `0.307 -> 0.236 ms`
    (**-23.3%**), `prepare + render` `0.590 -> 0.504 ms` (**-14.6%**),
    `total` `0.689 -> 0.577 ms` (-16.3%).
  - `Celtic/Forest` (`CFsec01.map`, `1,123` hits/f, 1-layer flat sector,
    `ba6bac6fba7c0243`): `prepare + render` `0.616 -> 0.608 ms` (-1.3%).
- **Live matched-binary default `./run-native.sh` 3-realm runs & AB+BA
  paired >=100-update `MNM_ENGINE_CADENCE_TRACE=1` campaign benchmarks**
  (`Clang 22.1.8 -O3 Release`, identical `MnmScene.dll` SHA-256 across all 4
  cadence runs, 100% full producer-bypass, `0` evictions/readbacks/fallbacks,
  normal Quit retired):
  - **Pair 1 (`A -> B`):** baseline (`n=731`, `2,360` sp/w, views `1/3`)
    `prep=3.009`, `rend=3.024`, `total=6.203 ms`, `time_to_pacer_ms` median
    `17.71` / p95 `48.79 ms`, inside pacer wait median `32.16` / p95 `38.83 ms`;
    candidate (`n=675`, `1,479` sp/w, views `0/2`) `prep=1.994`, `rend=2.933`,
    `total=5.091 ms`, `time_to_pacer_ms` median `22.98` / p95 `70.16 ms`,
    inside pacer wait median `26.94` / p95 `38.59 ms`.
  - **Pair 2 (`B -> A`):** baseline (`n=694`, `2,196` sp/w, views `1/3`)
    `prep=3.082`, `rend=2.092`, `total=5.344 ms`, `time_to_pacer_ms` median
    `18.33` / p95 `56.51 ms`, inside pacer wait median `31.58` / p95 `39.17 ms`;
    candidate (`n=652`, `1,861` sp/w, views `0/2`) `prep=2.431`, `rend=3.597`,
    `total=6.209 ms`, `time_to_pacer_ms` median `30.02` / p95 `75.08 ms`,
    inside pacer wait median `19.81` / p95 `38.62 ms`.
  - Across AB+BA live runs, `prepare_ms` dropped `-27.3%` (`3.045 -> 2.213 ms`)
    while `render_ms` and `time_to_pacer_ms` remained dominated by view/minimap
    trajectory variance (`0/2` vs `1/3`), Apple M1 P/E-core scheduling, and
    upstream Wine/Chaos.exe simulation and IPC synchronization.
  No `live_equivalence` or `live_replacement` status is promoted.

## Light permanent downstream `SceneSession` & `GlBlitter` optimization pass, 2026-12-14

Follow-up light optimization pass targeting the remaining easy permanent native
inefficiencies inside and downstream of `SceneSession`
(`apps/scene-session/{creature_cell_draw.cpp,palette_binding.{hpp,cpp},session.{hpp,cpp}}`,
`reconstruction/rendering/{sprite_queue.cpp,terrain_traversal.{hpp,cpp}}`,
`renderer/{blit.{hpp,cpp},resources/{resource_cache,sprite_atlas}.{hpp,cpp},scenes/scene_renderer.{hpp,cpp}}`):

- **`GlBlitter` & `SharedColourTable`:** attached globally unique immutable
  stamps to `ScenePaletteBindings` `SharedColourTable` entries (cleared on any
  COW write) feeding a 128-slot direct-mapped `GlBlitter::Impl::paletteStampCache`
  (O(1) lookup with identical LRU `age`/counter semantics and eviction
  invalidation), added a 16-slot `GlBlitter::Impl::surfaceCache` for `get()`,
  and restricted `DiagnosticCall::append(c.rowOffsets)` in `GlBlitter::composite`
  to `CompositeMode::displace`.
- **`SceneSession`, `SceneRenderer` & `reconstruction/rendering`:** reused
  persistent scratch containers across frames (`visitsScratch_`, `queueScratch_`,
  `mixedScratch_`, `mixedBucketsScratch_`, `bucketCountsScratch_`,
  `ownersScratch_`, `visibilityScratch_`, `touchedOwnerCellsScratch_`,
  `touchedArtifactCellsScratch_`, `activeTokensScratch_`, `activeSlotsScratch_`,
  `renderDrawsScratch_`) and added `SceneRenderer::reclaimPendingBuffer` to
  eliminate per-frame 64 KiB-page `mmap`/`munmap` churn; inlined
  `traverseTerrainInto` (eliminating per-cell `std::function` dispatch and
  vector allocation); replaced `sortSpriteQueue`'s heap stack with a fixed
  `std::array<..., 32>`; hoisted invariant terrain admission and avoided
  redundant `% map.width`/`% map.height` divisions and empty-map lookups.

The [live observation report](../scene-session-light-perf-20261214.json)
(`LSW.scene-session-light-perf-20261214`, SHA-256
`cfff84581c45c3f1079a1785acd3c76bd01a887f2778d041d9edd02c54d86453`, 23,303 bytes;
bounded inputs archive `a4e1d0ff0e85bbe0546a62802336cffec7fd30d7f1521ce2623ec5967f2d8b4a`,
68,154 bytes) records on Apple M1 (`Apple M1 (G13G B1)`, Mesa 26.2.7, private
`1440x1000` KWin + rootful Xwayland, XTest `(420, 290)` verified, `original/`
2,927/2,927 verified, 0 crashes):
- **Unit tests:** **22/22 passed** (4 reconstruction CPU tests including
  `terrain-traversal-test` + 18 Apple M1 GPU/native tests including
  `resource-cache-test`).
- **3-realm opt-in pixel-exact parity (`--scene-session host`, 32-frame budget):**
  **401/401 compared frames exact (`192,480,000` pixels, `0` differing pixels,
  `0` fallbacks)** across `Celtic/Forest` (`121`), `Celtic/Swamp` (`160`), and
  `Medieval/Camelot` (`120`).
- **Interleaved matched-binary default `./run-native.sh` 3-realm comparison
  (`e1844db49` baseline -> light-pass candidate, `Clang 22.1.8 -O3 Release`,
  0 fallbacks, 0 evictions, 0 readbacks, `cache_surfaces = 2`):**
  - `Medieval/Camelot` (`r38`): `prepare` `4.634 -> 4.260 ms` (-8.1%),
    `render` `4.650 -> 3.819 ms` (-17.9%), `total` `9.501 -> 8.284 ms`
    (**-1.22 ms, -12.8%**), `active_world_poll` `14.814 -> 13.334 ms` (-10.0%).
  - `Celtic/Swamp` (`r5`): `prepare` `3.504 -> 3.864 ms` (+10.3%),
    **`render` `4.641 -> 3.132 ms` (-32.5%, -1.51 ms)**, `total`
    `8.341 -> 7.204 ms` (**-1.14 ms, -13.6%**), `active_world_poll`
    `13.112 -> 12.283 ms` (-6.3%).
  - `Celtic/Forest` (`r0`): `prepare` `4.192 -> 4.051 ms` (-3.4%),
    `render` `2.648 -> 2.285 ms` (-13.7%), `total` `7.044 -> 6.563 ms`
    (**-0.48 ms, -6.8%**), `active_world_poll` `11.843 -> 11.547 ms` (-2.5%).
- **AB+BA matched-binary >=100-update paired Apple M1
  `MNM_ENGINE_CADENCE_TRACE=1` campaign benchmarks** (identical `MnmScene.dll`,
  `MnmTerrainHandoff.dll`, `MnmEngineCadence.dll` SHA-256 across all 4 runs,
  100% full producer-bypass, normal Quit):
  - **Pair 1 (`A -> B`):** baseline (`n=611`, `2,281` sp/w) `total=7.719 ms`,
    `time_to_pacer_ms` median `29.56` / p95 `70.07 ms`, inside pacer wait
    median `20.31` / p95 `38.63 ms`; candidate (`n=671`, `2,364` sp/w)
    `total=9.131 ms`, `time_to_pacer_ms` median `47.64` / p95 `72.43 ms`,
    inside pacer wait median `2.13` / p95 `38.32 ms`.
  - **Pair 2 (`B -> A`):** baseline (`n=677`, `2,213` sp/w) `prep=4.482`,
    `rend=3.195`, `total=7.896 ms`, `time_to_pacer_ms` median `46.96` / p95
    `68.13 ms`, inside pacer wait median `2.85` / p95 `38.36 ms`; candidate
    (`n=662`, `2,266` sp/w) `prep=4.427`, `rend=3.282`, `total=7.927 ms`,
    `time_to_pacer_ms` median `55.56` / p95 `68.14 ms`, inside pacer wait
    median `0.01` / p95 `38.52 ms` (confirming Forest sits within run-to-run
    dynamic sprite-density variance while denser realms gain 1.1–1.2 ms).
  No `live_equivalence` or `live_replacement` status is promoted.

## All 17 installed realms SM14 full bypass, live combat/spells, Save/Load & teardown/backpressure fixes, 2026-12-14

Completed **17/17 installed-realm coverage** under pure default `./run-native.sh`
(`--scene-session auto` = SM14 full PE32 draw+producer bypass on `e1844db49`,
zero manual `MNM_LIVE_SCENE_*` overrides), verified live active combat, spell
casting, mode-3 box selection, 4-view camera rotation, and full Campaign
Save/Load/Resume/Quit, and fixed two production races uncovered during the sweep:

- **`NativeRenderWorker` Main Quit teardown race**
  (`apps/qt-shell/{main.cpp,native_render_worker.hpp,native_render_worker.cpp,resident_world_session.hpp}`):
  passed `liveMenus_ && liveMenus_->normalQuitAccepted()` into
  `NativeRenderWorker::finishProducer(...)` / `join(true, normalQuitAccepted)`,
  and added a bounded `1000 ms` `wake_.wait_for` grace in
  `NativeRenderWorker::run()` when `world_->channelCancelled()` is observed
  before `normalQuit_` arrives (waking immediately on `normalQuit_` or `stop_`).
  This prevents faster `e1844db49` worker turns from tripping `"Owned World
  producer cancelled before normal Quit"` when the GUI thread is momentarily
  busy (e.g., PNG capture) right as `Chaos.exe` exits after acknowledging Main
  Quit, while preserving fail-closed refusal on abnormal producer crashes.
- **Play-Again / map-reload terrain-ring backpressure**
  (`runtime/terrain-handoff/observer.c`): added a bounded `250 ms` `Sleep(1)`
  wait inside `next_slot()` when `sequence - consumed >= MNM_THR_SLOTS` on an
  active consumer so rapid `RELEASED -> DERIVE -> INITIALIZED -> EDIT` bursts
  during Quick Battle "Play Again" or reload no longer falsely trip permanent
  `MNM_THR_OVERRUN` (`Medieval/Forest` Battle #2 dropped from `81`
  `publication_unavailable` fallbacks / `67,551` rasters to **`0` fallbacks /
  `0` rasters** across `264/264` Worlds).

The [live observation report](../scene-sm14-combat-all-realms-20261214.json)
(`LSW.scene-sm14-combat-all-realms-20261214`, SHA-256
`0aecda2107e08d168ac2685c584bd850973f7f575c456a3586064355ccb49738`, 33,573 bytes;
bounded inputs archive `8ee7077788e33128df5247de51f280c557c541d82059a8b7ee3e4dde76b9f23b`,
26,589 bytes) records **5,098/5,098 Worlds (100%) full PE32 draw+producer
bypassed with `0` rasters, `0` fallbacks, `0` cache evictions, `2`-surface
atlas, and clean Quit** on Apple M1 (`Apple M1 (G13G B1)`, Mesa 26.2.7, private
`1440x1000` KWin + rootful Xwayland, `original/` 2,927/2,927 verified, `84/84`
`test-native-player-launcher.py`, `4/4` Apple M1 GPU unit tests):
- **10/10 remaining installed realms under pure default `./run-native.sh`**
  (combining with `d1bdcaa88`'s 7 other realms for **17/17 realms** at `0`
  fallbacks, `0` rasters, `0` readbacks):
  `Celtic/Plains` (`177/177`, `ren=2.40 ms`), `Celtic/Tutorial` (`237/237`,
  `ren=5.01 ms`), `Greek/Mountains` (`178/178`, `ren=2.65 ms`), `Greek/Plains`
  (`262/262`, `ren=1.49 ms`), `Greek/Village` (`308/308`, `ren=1.77 ms`),
  `Medieval/Forest` (`264/264`, `ren=5.07 ms`, Battle #1 + Play-Again Battle
  #2), `Medieval/Mountains` (`266/266`, `ren=2.09 ms`), `Medieval/Plains2`
  (`304/304`, `ren=6.14 ms`), `Medieval/Village` (`316/316`, `ren=1.50 ms`),
  and `Medieval/Camelot` (`307/307`, `ren=7.96 ms`, `0` fallbacks).
- **Live Forest active combat, spells, box-select & 4 camera views:**
  **1,152/1,152** Worlds full-bypassed (`views=[1092, 20, 20, 20]`, `690`
  selected frames, `25` original spell/combat events including player Summon
  Zombie `spell_id=14` and Fireball lethal Redcap kill, `0` rasters, `0`
  fallbacks, `0` readbacks, `prep=1.91 ms`, `ren=4.52 ms`, normal Quit).
- **Campaign Save/Load/Resume/Quit (`MNM_CAMPAIGN_STORAGE=1`):**
  **1,327/1,327** Worlds full-bypassed (`before-save`, `after-save`,
  `after-load`, byte-identical `.sav` `c33046db...`, `stage=12`, `0` rasters,
  `0` fallbacks, `prep=1.83 ms`, `ren=2.83 ms`, normal Quit).
No `live_equivalence` or `live_replacement` status is promoted.

## Downstream `SceneSession`, `SceneRenderer`, `SpriteAtlas` & `GlBlitter` optimization pass, 2026-12-14

Completed a profiling-driven permanent optimization pass inside and downstream of
`SceneSession` (`apps/scene-session/{palette_binding,session}.{hpp,cpp}`,
`reconstruction/rendering/{sprite_visibility,terrain_submission}.{hpp,cpp}`,
`renderer/{known_pixels,failure_diagnostics}.hpp`,
`renderer/resources/{resource_cache,sprite_atlas}.{hpp,cpp}`,
`renderer/scenes/scene_renderer.{hpp,cpp}`, `renderer/blit.cpp`):

- **`SceneSession::compose` & palettes:** cached decoded
  `SpriteVisibilityShape` banks per `(ResourceId, revision)`, reused persistent
  `SpriteVisibilityGrid` across frames with single-pass `footprint()` caching
  and 4-byte word writes, replaced per-visit `std::vector` heap allocation with
  stack-backed `submitTerrainInto`, pre-decoded `TerrainDefinition` table per
  catalog, flat O(1) `cellArtifactIndex_`, direct kind-6 `PRT_WATER`
  submission, and copy-on-write 16-byte `SharedColourTable` handles backed by
  shared immutable palette tables in `ScenePaletteBindings`.
- **`SceneRenderer`, `SpriteAtlas`, `KnownPixels`, `DiagnosticCall` &
  `GlBlitter`:** replaced linear 512-rect `KnownPixels` proof scanning with a
  2-way O(1) verified-rect cache + `std::memchr`, eliminated per-draw 448-byte
  `DiagnosticCall` struct copies, added an O(1) `SpriteAtlas::indexedBanks_`
  side index and `ResourceCache::drawIndexedFast`, sized atlas pages up to
  `2048x2048` (fitting whole realms on a single 2-surface page without
  inter-page batch flushes), replaced `drawDisplacements` hash-probing + 2-pass
  radix sort + per-pixel integer divisions with a direct row-tracked flat array
  and O(1) isolated-sprite early-out, keyed `GlBlitter::paletteRows` by
  512-byte `uint16_t[256]` with 64-bit chunk hashing and a value-checked fast
  slot, cached `blending`/`smallColour` shader uniforms, reused blend staging
  buffers, and skipped redundant `Current` context queries when `batchDepth > 0`.

The [live observation report](../scene-session-downstream-perf-20261214.json)
(`LSW.scene-session-downstream-perf-20261214`, SHA-256
`00a3097bd6475c60d3f5640cd3d273c0df2f701df06fd52a4239c7f2f36c4462`, 17,733 bytes;
bounded inputs archive `44b9e10e18ceaee6896e303809823de170071c21f9f553d16d3ace833fa56e00`,
52,952 bytes) records on Apple M1 (`Apple M1 (G13G B1)`, Mesa 26.2.7, private
`1440x1000` KWin + rootful Xwayland, XTest `(420, 290)` verified, `original/`
2,927/2,927 verified, 0 crashes):
- **Unit tests:** **20/20 passed** (3 reconstruction CPU tests + 17 Apple M1
  GPU/native tests including `sprite-atlas-test`, `palette-row-cache-test`
  cached + baseline, `displacement-batch-test`, `scene-renderer-test`,
  `scene-upload-test`, `small-sprite-batch-test`, `small-colour-batch-test`,
  `colour-rectangle-cache-test`, `render-blit-test`, `render-surfaces-test`,
  `render-failure-diagnostics-test`, `live-scene-world-test`,
  `menu-storage-bridge-test`, `menu-resident-quit-test`,
  `native-render-worker-test`, `world-continuous-channel-test`).
- **3-realm opt-in pixel-exact parity (`--scene-session host`, 32 frames each):**
  **96/96 frames exact (`46,080,000` pixels, `0` differing pixels inside or
  outside)** across `Medieval/Camelot`, `Celtic/Swamp`, and `Celtic/Forest`
  (`0` fallbacks).
- **Default `./run-native.sh` 3-realm benchmark (`d1bdcaa88` baseline -> optimized,
  0 fallbacks, 0 evictions, 0 readbacks, `cache_surfaces` `4 -> 2`):**
  - `Medieval/Camelot` (`r38`): `prepare` `8.57 -> 4.56 ms` (-46.8%),
    `render` `10.92 -> 5.77 ms` (-47.2%), `total` `19.58 -> 10.54 ms`
    (**-46.2%, 1.86x**), `active_world_poll` `24.17 -> 15.72 ms` (-35.0%).
  - `Celtic/Swamp` (`r5`): `prepare` `5.55 -> 3.50 ms` (-36.9%),
    `render` `9.74 -> 4.14 ms` (-57.5%), `total` `15.43 -> 7.86 ms`
    (**-49.1%, 1.96x**), `active_world_poll` `19.92 -> 12.70 ms` (-36.2%).
  - `Celtic/Forest` (`r0`): `prepare` `6.43 -> 3.97 ms` (-38.3%),
    `render` `6.06 -> 2.09 ms` (-65.5%), `total` `12.70 -> 6.29 ms`
    (**-50.5%, 2.02x**), `active_world_poll` `16.95 -> 11.49 ms` (-32.2%).
- **Matched-binary paired >=100-update Apple M1 `MNM_ENGINE_CADENCE_TRACE=1`
  campaign benchmark** (`Clang 22.1.8 -O3 Release`, identical `MnmScene.dll`,
  `MnmTerrainHandoff.dll`, and `MnmEngineCadence.dll` SHA-256 across both arms,
  100% full producer-bypass, normal Quit):
  - **Arm A (`d1bdcaa88` baseline, 663 advancing updates, 763/763 Worlds, `surfs=6`):**
    `prepare=5.01 ms`, `render=7.70 ms`, `present=0.16 ms`, `total=12.88 ms`,
    `engine_fps=17.20`, `time_to_pacer_ms` median `24.38 ms` / p95 `76.02 ms`,
    inside pacer `advancing_update_pacer_wait_ms` median `25.47 ms` / p95
    `38.15 ms` (`pacer-enter` median `27.17 ms` / mean `20.21 ms`).
  - **Arm B (optimized candidate, 643 advancing updates, 736/736 Worlds, `surfs=2`):**
    `prepare=4.59 ms` (-8.4%), **`render=3.67 ms` (-52.3%, 2.10x)**,
    `present=0.21 ms`, **`total=8.48 ms` (-34.2%, 1.52x)**,
    `engine_fps=17.76` (+3.3%), `time_to_pacer_ms` median `50.81 ms` /
    **p95 `67.85 ms` (-10.8%)**, inside pacer `advancing_update_pacer_wait_ms`
    median `0.02 ms` / p95 `38.66 ms` (`pacer-enter` median `3.17 ms` / mean
    `14.28 ms`).
  No `live_equivalence` or `live_replacement` status is promoted.

## Default `./run-native.sh` `SceneSession` full PE32 bypass, 8-realm SM14 sweep & paired >=100-update cadence, 2026-12-14

Wired `SceneSession` with full PE32 draw-consumer and producer/sort/occlusion
bypass (`SM14`) as the default profile in `tools/run-native-game.py`
(`--scene-session auto`, resolving to `full-bypass` on eligible little-endian
Linux launches using `apps/scene-session/profiles/forest-quick-battle.json`,
overridable via `--scene-session full-bypass|draw-bypass|host|off` or
`MNM_SCENE_SESSION`), preserving explicit `MNM_LIVE_SCENE_*` and legacy terrain
diagnostic/assembly overrides and failing closed on conflicts or missing/symlinked
manifests (`tests/test-native-player-launcher.py`: 84/84 passed on the combined
`d13463f06` tree).

The [live observation report](../scene-launcher-full-bypass-20261214.json)
(`LSW.scene-launcher-full-bypass-20261214`, SHA-256
`df2e9a582a3ff13e809af8b43955a0a42d8eead429f0dc7d7fc9dc1f4c7f1c6e`, 17,700 bytes;
bounded inputs archive `9f15d34b0670553065c61cf9c1c31644772285f8f0809d5bc1c976df9c6e7b36`,
453,832 bytes) records on Apple M1 (`Apple M1 (G13G B1)`, Mesa 26.2.7, private
`1440x1000` KWin + rootful Xwayland, XTest `(420, 290)` verified, `original/`
2,927/2,927 verified, 0 active-session crashes, 5/5 Apple M1 GPU unit tests +
`MnmScene.dll --selftest` + `MnmTerrainHandoff.dll` passed; live runs executed
on `5cda2a928` and reconciled onto `d13463f06`, where `d13463f06` separately
eliminated Camelot's 6 transient opening `publication_unavailable` fallbacks):
- **Default `./run-native.sh` 8-realm SM14 full-bypass sweep** (zero manual
  `MNM_LIVE_SCENE_*` env vars): **1,572/1,578 Worlds** full PE32 draw+producer
  bypassed (`0` native readbacks, `0` cache evictions, clean Quit on 8/8):
  - 7/8 realms **100% full-bypassed** with `0` rasters, `0` fallbacks, and
    `5.00` `VirtualQuery/World`: `Celtic/Forest` (`227/227`, `6.06 ms`,
    `18.95 FPS`), `Celtic/Swamp` (`181/181`, `10.70 ms`, `19.98 FPS`),
    `Celtic/Village` (`219/219`, `6.13 ms`, `19.98 FPS`), `Greek/Forest`
    (`178/178`, `9.88 ms`, `19.99 FPS`), `Greek/Labyrinth` (`227/227`,
    `5.14 ms`, `18.96 FPS`), `Medieval/Plains1` (`175/175`, `6.11 ms`,
    `19.97 FPS`), `Medieval/Swamp` (`185/185`, `9.40 ms`, `19.98 FPS`).
  - `Medieval/Camelot` (`row 38`, on `5cda2a928`): `180/186` full-bypassed
    (`6` transient opening `publication_unavailable` load fallbacks, `0`
    readbacks/evictions, `5.88` `VirtualQuery/World`, `11.01 ms`, `19.98 FPS`).
- **Default `./run-native.sh` live 4-view Forest campaign gameplay stress**
  (`MNM_CAMPAIGN_SMOKE_TEST=1`, `MNM_CAMPAIGN_DIFFICULTY=1`, 15 s XTest input):
  **730/730 Worlds (100%)** full PE32 producer-bypassed (`views=[22, 390, 21, 297]`,
  `638` selected frames, `0` rasters/fallbacks/readbacks/evictions, `5.27`
  `VirtualQuery/World`, `6.63 ms` render, normal Quit).
- **Matched-binary paired >=100-update Apple M1 `MNM_ENGINE_CADENCE_TRACE=1`
  benchmark** (identical `mnm-qt-shell`, `MnmScene.dll`, `MnmTerrainHandoff.dll`,
  and `MnmEngineCadence.dll` SHA-256 across both arms on the same virtual
  display, `engine_cadence.summarize` passing on both arms):
  - **Arm A (`--scene-session draw-bypass`, 616 advancing updates):**
    `690/690` draw-bypassed (`0` producer-bypassed), `VirtualQuery/World=9.43`,
    `time_to_pacer_ms` median `59.32 ms` / p95 `77.06 ms`, inside pacer
    `advancing_update_pacer_wait_ms` median `0.01 ms` / p95 `38.73 ms`
    (`pacer-enter` median `0.01 ms` / mean `13.38 ms`), `engine_fps=15.96 FPS`,
    `native_render_fps=19.90 FPS`.
  - **Arm B (`--scene-session full-bypass`, 552 advancing updates):**
    **803/803 (100%)** full producer-bypassed, **`VirtualQuery/World=5.37`
    (-43.1%)**, `time_to_pacer_ms` median `64.53 ms` / p95 `76.22 ms` (-1.1%),
    inside pacer `advancing_update_pacer_wait_ms` median `0.01 ms` / p95
    `38.08 ms` (`pacer-enter` median `7.03 ms` / mean `16.55 ms`),
    `engine_fps=16.68 FPS` (+4.5%), **`native_render_fps=24.69 FPS` (+24.1%)**.
  No `live_equivalence` or `live_replacement` status is promoted.

## Terrain-commit synchronization eliminating `publication_unavailable` fallbacks, 2026-12-14

Eliminated the transient `MNM_LSW_TERRAIN_UNAVAILABLE` (`status=3`,
`publication_unavailable`) race on map-load and runtime terrain-edit ticks
(such as Camelot opening ticks 1, 3, 8, 10, 12, and 13, and initial World load
ticks in Forest):

- **Producer-side flush & bounded ring-commit wait**
  (`runtime/terrain-handoff/live_scene_world.h`): added
  `live_scene_committed_terrain()`, which flushes any uncoalesced
  `pending_cells` before reading `mnm_thr_committed(ring)` and, only when a
  newly published terrain revision has not yet been acknowledged by the
  consumer (`mnm_thr_committed(ring) != sequence`), waits in a bounded
  `Sleep(1)` loop (up to `100 ms`, breaking immediately if `MNM_THR_CONSUMER`
  or `MNM_THR_PRODUCER` stops being `MNM_THR_ACTIVE`). Steady-state Worlds hit
  the single-load fast path with zero syscalls and zero overhead; consumer
  faults still fail closed with `MNM_LSW_TERRAIN_UNAVAILABLE`.
- **Faster terrain-ring consumer wakeups** (`tools/live-terrain-handoff.cpp`):
  reduced the `follow_ring()` idle poll sleep from `5 ms` to `500 µs`.

The [live observation report](../scene-terrain-commit-sync-20261214.json)
(`LSW.scene-terrain-commit-sync-20261214`, SHA-256
`b47e51d13f6b953fa3f06c02a9eb0bc842de8eaa690038897fcba0f79e6b639e`, 15,544 bytes;
bounded inputs archive `ad7620639a3be6531e4e0250885e1dd39dfd5e7fe8f3806c67e892a52df3e238`,
16,479 bytes) records **740/740 Worlds with `0` fallbacks** on Apple M1
(`Apple M1 (G13G B1)`, Mesa 26.2.7, private `1440x1000` KWin + Xwayland,
`original/` 2,927/2,927 verified, clean Quit on every run):
- `Realms/Medieval/Camelot` opt-in pixel-diff: **121/121** exact (`0` diff px,
  **`0` fallbacks** vs `6` prior).
- `Realms/Medieval/Camelot` PE32 draw-consumer bypass: **222/222** bypassed,
  **`0` rasters** (vs `9,247` prior), **`0` fallbacks**, `0` readbacks,
  `0` evictions, `render_ms=5.92 ms`, `native_ms=16.75 ms`, `19.97 FPS`.
- `Realms/Medieval/Camelot` SM14 full producer+consumer bypass: **221/221**
  bypassed, **`0` rasters**, **`0` fallbacks**, `0` readbacks, `0` evictions,
  `render_ms=8.19 ms`, `native_ms=19.94 ms`, `19.98 FPS`.
- `Realms/Celtic/Forest` SM14 full producer+consumer bypass: **176/176**
  bypassed, **`0` rasters**, **`0` fallbacks**, `0` readbacks, `0` evictions,
  `render_ms=8.56 ms`, `native_ms=20.36 ms`, `19.97 FPS`.
No `live_equivalence` or `live_replacement` status is promoted.

## All 17 installed realms pixel-exact parity & 9-realm PE32 draw-consumer bypass, 2026-12-14

Verified live Apple M1 `SceneSession` presentation across **all 17 installed
Magic & Mayhem (1998) realms** (5 Celtic, 5 Greek, 7 Medieval) and fixed every
realm-specific rendering and publication discrepancy uncovered during the sweep:

- **Water-surface ripples & equal-depth sort parity**
  (`apps/scene-session/session.{hpp,cpp}`): added `kind == 6` (`PRT_WATER`)
  water-surface ripple submission at `visit.layer == camera.specialLayer`
  (`> 0`, `!terrainBelowConcealmentCut`, `shade > -70 || !fogEnabled`,
  `!(catalog.records[cell.definition][0xa8] & 0x20)`) using `Terrain.ttd`
  record 1 `body[0]` (`0x1e8`, priority `visit.priority - 1`), matched the
  `0x5964d6` (`jge`) horizontal clip boundary, and preserved horizontally-clipped
  edge water entries (`rasterize = false`) in `plan.queue` so `sortSpriteQueue`
  maintains exact equal-depth tie-breaking (`0x4f8e94..0x4f8f88`).
- **Underwater 16-bit blue-palette refresh & aarch64 rounding parity**
  (`apps/scene-session/session.{hpp,cpp}`,
  `apps/scene-session/palette_binding.{hpp,cpp}`,
  `reconstruction/rendering/blue_palette_refresh.hpp`): bound
  `PaletteEffect::blueTint` (ordinal 1) on `ResourceKind::effect` sprites
  (`0x49cb71..0x49cb77`), routed underwater (`visit.layer < *shadowClipLayer`)
  artifacts and effects to palette 1 without refusing indexed8 artifacts,
  lazily refreshed 16-bit (`wide = false`, `0x584430`) creature and effect
  underwater palettes from realm `RedFactor/GreenFactor/BlueFactor` on World
  entry, rounded `tintedRed` and `tintedGreen` to IEEE-754 `double` alongside
  `tintedBlue` when `roundBlueToBinary64` is set (fixing aarch64 128-bit
  `long double` `-5.55e-18` drift on `RedFactor = -0.1`), and fixed
  `draw.kind == 31` (`tile.flags10 & 8`) shade quantization and blue-terrain
  selection plus `|| effClipped`.
- **Large-map runtime terrain edits & Quick Battle map selection**
  (`protocols/include/mnm/live_scene_world_v1.h`,
  `runtime/terrain-handoff/observer.c`,
  `apps/qt-shell/live_quick_battle_app_test.cpp`): raised `MNM_LSW_MAX_EDITS`
  from `16384u` to `65536u`, included the full loaded `Terrain.ttd` v4 record
  count from `[0x656608] + 12` in `grid_definition_count` so runtime edits to
  higher-indexed TTD records never trip `MNM_LSW_EDIT_UNAVAILABLE` (`status=7`),
  and lifted `MNM_QUICK_BATTLE_MAP_ROW` from `< 32` to `< 128` (`MNM_MENU_V2_MAX_MAPS`).

The [live observation report](../scene-broader-realms-20261214.json)
(`LSW.scene-broader-realms-20261214`, SHA-256
`4cf1aed258519d474d7063de0ec24f48fecb3fe724841074d45ea3474571d8ed`, 44,681 bytes;
bounded inputs archive `8caa1f0fe6ca1e39483c76797b8c46b18d52671c9efdd29cdda0495e44614564`,
165,272 bytes) records on Apple M1 (`Apple M1 (G13G B1)`, Mesa 26.2.7, private
`1440x1000` KWin + Xwayland virtual display, `original/` 2,927/2,927 verified;
live runs executed on `13da2ac06`, then reconciled onto `1786a7532` with clean
rebuilds of `mnm-qt-shell`, `MnmScene.dll`, `MnmTerrainHandoff.dll`, and 5/5
passing tests: `live-scene-world-test`, `menu-storage-bridge-test`,
`menu-resident-quit-test`, `native-render-worker-test`,
`world-continuous-channel-test`):
- **17/17 installed realms opt-in pixel-diff (`MNM_LIVE_SCENE_FOREST_PRESENT=1`,
  `MNM_LIVE_SCENE_COMPARE_FRAMES=32`)**: **2,325/2,325 compared frames
  pixel-exact (1,116,000,000 pixels, `0` differing pixels)**, clean Quit on
  every run (`16/17` zero fallbacks):
  - Celtic: `Forest` (`139/139`), `Plains` (`134/134`), `Swamp` (`121/121`),
    `Village` (`128/128`), `Tutorial` (`160/160`).
  - Greek: `Forest` (`148/148`), `Mountains` (`130/130`), `Plains` (`120/120`),
    `Village` (`109/109`), `Labyrinth` (`177/177`).
  - Medieval: `Forest` (`152/152`), `Mountains` (`131/131`), `Plains1`
    (`131/131`), `Plains2` (`130/130`), `Swamp` (`153/153`), `Village`
    (`134/134`), `Camelot` (`128/128` exact; `6` transient opening map-edit
    `publication_unavailable` `status=3` compatibility fallbacks).
- **9-realm PE32 draw-consumer bypass sweep (`MNM_LIVE_SCENE_PE32_DRAW_BYPASS=1`)**:
  **1,818/1,824 Worlds bypassed**, `0` GPU readbacks, `0` cache evictions,
  `19.17–20.00 FPS` engine cadence, clean Quit on every run (`8/9` 100%
  bypassed with `0` rasters and `0` fallbacks):
  - `Celtic/Swamp` (`181/181`, `8.66 ms` render, `19.99 FPS`),
    `Celtic/Village` (`231/231`, `3.86 ms`, `19.17 FPS`),
    `Celtic/Tutorial` (`231/231`, `6.57 ms`, `19.21 FPS`),
    `Greek/Forest` (`178/178`, `5.68 ms`, `19.99 FPS`),
    `Greek/Village` (`220/220`, `4.58 ms`, `19.99 FPS`),
    `Greek/Labyrinth` (`229/229`, `3.54 ms`, `19.37 FPS`),
    `Medieval/Plains1` (`178/178`, `7.87 ms`, `19.98 FPS`),
    `Medieval/Swamp` (`176/176`, `9.53 ms`, `19.98 FPS`),
    `Medieval/Camelot` (`194/200` bypassed, `6` transient opening
    `publication_unavailable` fallbacks, `8.26 ms`, `20.00 FPS`).
  No `live_equivalence` or `live_replacement` status is promoted.

## SM14 — Opt-in live PE32 draw producer, sort, and occlusion sweep bypass, 2026-12-14

[NR.scene-pe32-producer-bypass](../scene-pe32-producer-bypass.md) layers opt-in
live PE32 draw-queue producer, sort, and reverse-visibility sweep decoupling
(`MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS=1`, requiring
`MNM_LIVE_SCENE_PE32_DRAW_BYPASS=1`, `MNM_LIVE_SCENE_FOREST_PRESENT=1`, and
host-side bypass with `MNM_LIVE_SCENE_COMPARE_FRAMES` unset or `0`) onto
`NR.scene-pe32-draw-consumer-bypass` in `MnmTerrainHandoff.dll`
(`runtime/terrain-handoff/{world_producer_guarded.h,world_snapshot.h,live_scene_world.h,observer.c}`,
`tools/live_terrain_handoff.py`) and enforces the fail-closed full-bypass wire
contract (`MNM_WORLD_BATCH_FULL_SCENE_BYPASS=3`,
`MNM_WORLD_RETURN_FULL_SCENE_BYPASS=4`) across `MnmScene.dll`,
`protocols/include/mnm/`, `compat/legacy/`, and `apps/qt-shell/`. When a
World's v24 `LiveSceneWorld` snapshot is published and frame-level admission
guards pass (including `local_player < 8 || local_player == ~0u` for cutscene
camera frames), all 8 `0x4f8960` call sites across views 0–3 run a guarded
zero-queue state-only cell visitor preserving water `nonWaterCount`
(`scene+0x1f5`), terrain RLE ground picking, effect unlink/cut
(`0x49bd20`/`0x49a600`), artifact picking, creature occupancy bit-0 repair,
local first-discovery sight (`0x506220`/`0x466870`/`0x508ca0`), fine-position
creature/Raise-Dead/mode-3 box picking (`actor+0x74`), and conditional particle
jitter RNG (`0x54e200`), while skipping `0x545990` (running SM12 3-vtable
Flies/Cure/Subvert particle-RNG parity), `0x4e0f50`, `0x4fff60`, and `0x5015f0`
with `forceVisible=1` (`0x5e41b0`, `MNM_LSW_LIGHTING+8`).

The [live observation report](../forest-pe32-producer-bypass-20261214.json)
(`LSW.forest-pe32-producer-bypass-20261214`, SHA-256
`c7d299ba4237936cf061f51e0bbedde41cca80c927fe7c6050928aa348702de3`, 17,302 bytes;
bounded inputs archive `637fceaf6b523d2a0791c1e495dbfc5311f7a7d5fb70580520213647f0047359`,
136,608 bytes) records on Apple M1 (`Apple M1 (G13G B1)`, Mesa 26.2.7, private
`1440x1000` KWin + Xwayland virtual display, `original/` 2,927/2,927 verified,
zero crashes; live observations executed on `13da2ac06` + SM14, then reconciled
onto `a42d79923` with Cure/Subvert kind-8 RNG parity and clean PE32 DLL rebuilds):
- `MnmScene.dll` (`--selftest` and production), `MnmTerrainHandoff.dll`, and
  all four Apple M1 GPU unit tests (`live-scene-world-test`,
  `menu-storage-bridge-test`, `menu-resident-quit-test`,
  `native-render-worker-test`) passed.
- Live Forest views 0–3 + live picking/SM09 overlays + Hermes cutscene
  (`Realms/Celtic/Forest`, `actor-guard-checkpoint`, Save/Load/Resume/Quit):
  `441/441` published Worlds (**100%**) full PE32 producer-bypassed
  (`completed=443`, 2 pre-traversal `publication_unavailable` fallbacks during
  initial load), `views=[394, 21, 5, 21]`, `selected_frames=346`,
  `target_marker_frames=86`, `total_native_readbacks=0`,
  `VirtualQuery/World=5.63`, `stage=12`, `normal_quit=true`.
- Live Celtic Plains Quick Battle (`Realms/Celtic/Plains`,
  `Celtic Plains One (small)`): `229/229` Worlds (**100%**) full PE32
  producer-bypassed, `0` rasters, `0` fallbacks, `0` readbacks, `0` cache
  evictions (`4` surfaces), `VirtualQuery/World=5.00`, `render_ms=3.04 ms`,
  `native_ms=10.91 ms`, `engine_fps=19.28 FPS`, `native_render_fps=44.12 FPS`,
  normal Quit.
- Matched-binary paired Forest `MNM_ENGINE_CADENCE_TRACE=1` benchmark
  (`mnm-qt-shell` `337b149f...`, `MnmScene.dll` `af4367ec...`,
  `MnmTerrainHandoff.dll` `caa95037...`, `MnmEngineCadence.dll` `6728fbe8...`,
  `worldDwell=15000`, `62` advancing updates per arm):
  Arm A (consumer-only bypass, 429 Worlds) vs Arm B (SM14 full bypass, 433/433
  full producer-bypassed Worlds):
  - `VirtualQuery/World`: `13.83 -> 5.10` (**-63.1%**); `0` rasters, `0`
    fallbacks, `0` readbacks, `0` cache evictions (`681,403` hits).
  - Engine-thread `time_to_pacer_ms`: Arm A median `21.10 ms`, p95 `98.70 ms`
    (inside pacer median `28.82 ms`, p95 `37.98 ms`) vs Arm B median `24.11 ms`,
    p95 **`75.40 ms`** (**-23.6%**; inside pacer median `25.67 ms`, p95
    `37.18 ms`, ~51% idle frame headroom at 20 Hz; `engine_fps=19.92 FPS`).
  No `live_equivalence` or `live_replacement` status is promoted.

## PE32 kind-8 Cure/Subvert RNG parity, `16Mb_Anims` bindings, and PE32 bypass verification, 2026-12-14

Closed the remaining `NR.scene-pe32-draw-consumer-bypass` RNG parity bugs and
`16Mb_Anims` creature binding gap on top of v24 Tags 1–6:

- **PE32 `live_scene_pe32_kind8_rng` fix** (`runtime/scene/live_scene_world.h`):
  matched `Chaos.exe` `0x549730` (Cure, `0x5c74fc`) and `0x549ba0` (Subvert,
  `0x5c7514`) exactly—reading the owner actor pointer at `obj + 0x10` (instead
  of `obj + 0x1c`, which belongs only to Flies `0x5c74e4`) and advancing
  `0x6574c8` a second time when `((r & 0x7fffffff) % 100) > 50`.
- **Complete `16Mb_Anims` coverage** (`apps/scene-session/profiles/forest-quick-battle.json`):
  bound all 38 unique paired `Creatures/16Mb_Anims/*.spr/.ani` creature sheets
  (123 total bound assets, 0 hash collisions; `Hermes.spr` and `eye.spr` are
  byte-identical to normal-memory sheets and `sysprite.spr` is unpaired/unreferenced).
- **Apple M1 verification**
  ([scene-pe32-bypass-16mb-20261214.json](../scene-pe32-bypass-16mb-20261214.json),
  `LSW.scene-pe32-bypass-16mb-20261214`, SHA-256
  `83fd442d37fca0a2e5b0e7dc0850e1e0dbfddce61c17bc23bd93d65e5ab4ca3e`, 13,727 bytes;
  bounded inputs archive `a309bfc7500a52ba995de904eecb08fcfbde65960d4f31c7552edce08fa49dc1`,
  576,820 bytes):
  - `MnmScene.dll` production and `--selftest` PE32 cross-builds passed cleanly.
  - 4/4 Apple M1 GPU unit tests passed (including Cure 1-draw-skip vs
    2-draw-render RNG parity in `tests/live-scene-world-test.cpp`).
  - **Forest views 0–3 + SM09 (`MNM_LIVE_SCENE_PE32_DRAW_BYPASS=1`)**:
    **530/530 PE32-bypassed Worlds**, `0` rasters, `0` fallbacks, `0` GPU
    readbacks, `views: [495, 13, 11, 11]`, `selected_frames: 482`,
    `target_marker_frames: 481`, `3.03 ms` prepare / `4.42 ms` render / `0.14 ms`
    present per World, clean quit (`normal_quit_retired: true`).
  - **Celtic Plains Quick Battle (`MNM_LIVE_SCENE_PE32_DRAW_BYPASS=1`)**:
    **178/178 PE32-bypassed Worlds**, `0` rasters, `0` fallbacks, `0` GPU
    readbacks, `0` cache evictions (`4` surfaces), `afterimage_flag_frames: 124`,
    `4.73 ms` prepare / `2.34 ms` render / `0.14 ms` present per World, clean
    quit (`normal_quit_retired: true`).
  - `original/` manifest verified (`2,927/2,927`) before and after every run;
    zero user-journal errors.

## SceneSession v24 completeness, residual live diff resolution, and trails, 2026-12-14

Closed the remaining `SceneSession` game-state refusals and diagnosed/resolved
the live Apple M1 opt-in pixel diffs under `NR.scene-extensible-v24-sm09` and
`NR.scene-host-bypass-optin-diff`:

- **Wire & producer completeness (`MNM_LSW_EXTENSIBLE_VERSION = 24`)**: added
  backward-compatible TLV Tags 3 (`CREATURE_EXT`: palettes `0..6` via
  `CFG/Encrypted/tables.cfg`, water-sink `+0xcff`, Levitate jitter `+0x798/+0xa0`,
  electrocution history frame override `+0x855`, secondary shade reset `+0x821`,
  box-select eligibility), 4 (`PARTICLE_EXT` / `MNM_LSW_PT_EXTENDED`: Cure,
  Subvert, fading gibs from `Creatures/BodyParts/*.spr`, arbitrary `1..64` colour
  and additive rects), 5 (`TRAILS`: `Lines.spr` + up to 1,024 `kind == 9` 3D
  world-space trail segments), and 6 (`SCENE_CONTROLS`: `runVisibility`
  `0x4fd3d1..0x4fd42e`, mode-3 box selection `0x6903e8 == 3` / `0x690438`,
  padded clip destinations `0x6e1f70/0x6e1f74`, `highRes` `0x6de6d5`), plus
  special effect bags `0x17` (falling terrain block) and `0x21` (totem/guardian
  marker).
- **Renderer & planner completeness**: unified `0x5002a0` sprite printer
  emission (`0..7`, `10..34`) across artifacts, effects, and creatures; full
  two-pass underwater bottom-split clipping (`allowTwoPass` + `waterSinkDelta`
  + `clipPadX`); exact `0x4e0480`/`0x4dfd00`/`0x4df9a0`/`0x4df840` toroidal
  voxel-clipped `kind == 9` trail rendering; zero-readback GPU retained-canvas
  adoption (`SceneRenderer::adoptGpuCanvas` + `SceneStart::retainedCanvas`, with
  dedicated `preWorldSurface` consumer isolation and `residentSurface` sync in
  host-side bypass); and `gl_.batch(...)` grouping in `LiveSceneWorldPlayer::draw`.
- **Combined-tree Apple M1 verification**
  ([scene-session-completeness-20261214.json](../scene-session-completeness-20261214.json),
  `LSW.scene-session-completeness-20261214`, SHA-256
  `92dc49f2450c1888c2cb5d25125853b5b14ad1acf47dbd59999d264af3354e0f`, 13,406 bytes;
  bounded inputs archive `57a42486f9c47f7d6370bf6bf6a1bac801c21f6583d838930c84703335353c33`,
  710,291 bytes):
  - **Celtic Plains opt-in diff**: **151/151 frames pixel-exact** (`0` differing
    pixels out of `72,480,000`, `0` fallbacks, `normal_quit_retired: true`) —
    resolves both the 1-px uncovered terrain crack diffs (via pre-World retained
    GPU canvas adoption) and `Unsupported artifact printer 2`.
  - **Forest views 0–3 + SM09 opt-in diff**: **291/291 frames pixel-exact**
    (`0` differing pixels out of `139,680,000`, `0` fallbacks, `views: [272, 6, 7, 6]`,
    `selected_frames: 264`, `normal_quit_retired: true`). Tick 59 (`3` px in view 2)
    resolved via `runVisibility` (`0x4fd3d1..0x4fd42e`), and tick 67 trails resolved
    via `z -> x -> y` outcode order and endpoint-relative truncate-after-add voxel
    clipping (`0x4dfd00`). Diagnostic investigation on view-0 tick 68 also proved
    that unpatched `Chaos.exe` (`0x4e0758..0x4e075c`) passes `0, 0` instead of
    `-30000` for `kind == 9` `clipOffset`/`waterSink`, causing `0x5002e1` to read
    stale OOB trail-buffer memory (`subseg[k].x2 - subseg[k+1].x1`) as `clip.bottom`;
    `SceneSession` intentionally renders the uncorrupted trail without copying the
    OOB read.
  - **Forest views 0–3 + SM09 host-side bypass**: **510/510 Worlds bypassed**
    with `0` fallbacks, `0` GPU readbacks (`total_native_readbacks: 0`,
    `candidate_readbacks: 0`), `views: [479, 10, 10, 11]`, `selected_frames: 465`,
    `target_marker_frames: 461`, `draw_profile`: `4.36 ms` prepare / `8.03 ms`
    render / `0.20 ms` present per World, and clean quit (`normal_quit_retired: true`).
  - **Apple M1 GPU unit tests**: 4/4 passed (`live-scene-world-test`,
    `menu-storage-bridge-test`, `menu-resident-quit-test`,
    `native-render-worker-test`), `original/` manifest verified (`2,927/2,927`)
    before and after every run, and zero user-journal errors during the run window.
- **Remaining boundaries**: default host-side bypass leaves PE32 executing
  original simulation/traversal/picking (opt-in PE32 draw-consumer bypass is
  tracked under `NR.scene-pe32-draw-consumer-bypass`; full renderer replacement
  remains a separate milestone); rarer spell/UI branches are verified by unit/GPU
  tests rather than live combat captures; no register status is promoted beyond
  `live_observation` / `scoped`.

## Indexed GPU atlas, batching, and zero-copy `SceneSession::drawScene` optimization, 2026-12-14

`NR.scene-session-draw-perf` eliminates the host-side `SceneSession` GPU cache
thrash and per-frame CPU copy overhead in `LiveSceneWorldPlayer`,
`SceneSession`, and `SceneRenderer`
(`apps/scene-session/{live_world_player.{hpp,cpp},session.{hpp,cpp},source_snapshot.hpp}`,
`renderer/scenes/scene_renderer.{hpp,cpp}`, `apps/qt-shell/resident_live_scene.cpp`):
enables indexed GPU sprite atlasing (`indexedAtlas=true`, `atlasFrames=4096`)
and colour-rectangle/additive/small-sprite/displacement batching, raises the
`SceneSession::render` batch budget to a single pass, moves `SceneDraw` vectors
into `SceneRenderer::beginFrame`, uses copy-on-write `EntityLighting` and skips
4,096-slot `game::World` light copies when `useLighting=false`, reuses a
zero-copy/2-slot ping-pong terrain edit buffer, caches entity/artifact sprite
bank bindings in O(1), skips unchanged `setCamera` calls, replaces per-visit
vectors and `std::map` `cellOwners` with a flat counting sort and O(1) index,
and exposes per-phase `draw_profile` metrics alongside the
`MNM_LIVE_SCENE_OPT_BASELINE=1` diagnostic toggle.

The [live observation report](../forest-scene-draw-perf-20261214.json)
(`LSW.forest-scene-draw-perf-20261214`, SHA-256
`69b53992d4ee2aa051576145f047526758906f10f808248834f2046140ee25c9`, 13,482 bytes;
bounded inputs archive `0faf4224186fcae9c172791b22d76af36521c0f2c8d4379786e97322db8a2406`,
139,738 bytes) records on Apple M1 (`Apple M1 (G13G B1)`, Mesa 26.2.7, private
1440x1000 KWin + Xwayland virtual display, `original/` 2,927/2,927 verified):
- All four Apple M1 GPU unit tests passed (`menu-storage-bridge-test`,
  `menu-resident-quit-test`, `live-scene-world-test` including a bit-for-bit
  baseline-vs-optimized multi-frame pixel-exactness test across terrain edits
  and camera view changes, and `native-render-worker-test`).
- Live Forest opt-in pixel-diff (`MNM_LIVE_SCENE_COMPARE_FRAMES=32`): 180/182
  frames matched bit-for-bit (`0` differing pixels; 2 fallbacks are the
  pre-existing ticks 67–68 documented under `NR.scene-host-bypass-optin-diff`),
  `282,344` cache hits, `1,312` uploads, `0` evictions across `6` surfaces.
- Live Celtic Plains Quick Battle (`Realms/Celtic/Plains`, `MNM_LIVE_SCENE_PE32_DRAW_BYPASS=1`):
  178/178 PE32-bypassed Worlds, `0` rasters, `0` readbacks, `0` fallbacks,
  `render_ms_per_world=3.67 ms`, `prepare_ms_per_world=4.40 ms`,
  `native_ms_per_world=12.11 ms` (down from `57.73 ms`), **`engine_fps=20.02 FPS`**,
  `native_render_fps=45.01 FPS`, `0` cache evictions (`4` surfaces).
- Matched-binary paired Forest `MNM_ENGINE_CADENCE_TRACE=1` benchmark
  (`mnm-qt-shell` `576e2a4b...`, `MnmScene.dll` `37650bdf...`,
  `MNM_LIVE_SCENE_PE32_DRAW_BYPASS=1`, `worldDwell=12000`):
  Arm A (`MNM_LIVE_SCENE_OPT_BASELINE=1`, 147 Worlds, 52 advancing updates) vs
  Arm B (default optimized, 380 Worlds, 78 advancing updates):
  - `render_ms_per_world`: `105.21 -> 6.95 ms` (**15.1x faster**, -93.4%);
    `prepare_ms_per_world`: `4.60 -> 3.97 ms`; `native_ms_per_world`:
    `112.20 -> 13.58 ms` (**8.3x faster**, -87.9%).
  - GPU cache thrash eliminated: `219,673` uploads / `219,649` evictions (`48`
    surfaces) -> `949` uploads / `0` evictions (`8` surfaces, `587,752` hits).
  - Engine-thread `time_to_pacer_ms`: Arm A median `129.66 ms`, mean `139.03 ms`,
    p95 `159.93 ms` (inside pacer median `0.0064 ms`, p95 `0.034 ms`) vs Arm B
    median **`20.98 ms`** (-83.8%, 6.2x faster), mean `30.00 ms`, p95 **`50.40 ms`**
    (-68.5%) (inside pacer median **`28.86 ms`**, p95 `38.20 ms`, ~58% idle
    frame headroom), reaching full 20 Hz real-time cadence (`engine_fps`:
    `7.62 -> 19.98 FPS`, `native_render_fps`: `14.19 -> 38.83 FPS`).
  No `live_equivalence` or `live_replacement` status is promoted.

## Opt-in PE32 `0x5002a0` draw-consumer bypass and paired Apple M1 benchmark, 2026-12-14

`NR.scene-pe32-draw-consumer-bypass` adds opt-in PE32 `0x5002a0` draw-queue
consumer decoupling (`MNM_LIVE_SCENE_PE32_DRAW_BYPASS=1`, requiring
`MNM_LIVE_SCENE_FOREST_PRESENT=1` and host-side bypass with
`MNM_LIVE_SCENE_COMPARE_FRAMES` unset or `0`) in `MnmScene.dll`
(`runtime/scene/{entry.S,observer.c,live_scene_world.h,world_raster_batch.c,canvas_producers.c}`)
and enforces a fail-closed zero-raster wire contract
(`MNM_WORLD_BATCH_SCENE_BYPASS=2`, `MNM_WORLD_RETURN_SCENE_BYPASS=3`) across
`protocols/include/mnm/`, `compat/legacy/`, and `apps/qt-shell/`. When the v24
`LiveSceneWorld` snapshot is published for the current World generation and
admission guards pass (`0x54e200` prologue, `0x6e1f24 == 0`, `0x6e1f88 == 0`),
`MnmScene.dll` skips `0x5002a0`'s 16-bit software blitter and 61-hook raster
capture loop via `entry.S` `ret`, preserves SM12's exact 3-vtable kind-8
particle-RNG parity (`0x5c74e4`/`0x5c74fc`/`0x5c7514` -> `0x54e200(0x6574c8)`),
and leaves pre-`0x5002a0` traversal and post-`0x5002a0` side effects (health
bars, deferred CW/CCW camera rotation, active target-marker clear, ambient water
audio) native in `Chaos.exe`, falling back per-World to original `0x5002a0` if
admission fails.

The [live observation report](../forest-pe32-draw-consumer-bypass-20261214.json)
(`LSW.forest-pe32-draw-consumer-bypass-20261214`, SHA-256
`2676df6cad5e60a011a2338035ca01ee52d39da109e86ad75a41d7d2b2e1de95`, 13,699 bytes;
bounded inputs archive `fe09ed50e99499d01403ccce898141851ceb2ede159fd2957c5b134bb61227ad`,
127,881 bytes) records on Apple M1 (`Apple M1 (G13G B1)`, Mesa 26.2.7, private
1440x1000 KWin + Xwayland virtual display, `original/` 2,927/2,927 verified):
- PE32 `MnmScene.dll` (`--selftest` and production `37650bdf...`) and all four
  Apple M1 GPU unit tests (`menu-storage-bridge-test`,
  `menu-resident-quit-test`, `live-scene-world-test`,
  `native-render-worker-test`) passed.
- Non-Forest Quick Battle (`Realms/Celtic/Plains`, `Celtic Plains One (small)`):
  120/120 PE32-bypassed Worlds, `0` rasters, `0` readbacks, `0` fallbacks,
  normal Quit.
- Live Forest views 0–3 + SM09 overlays (`actor-guard-checkpoint`, Save/Load/Resume/Quit):
  388/388 PE32-bypassed Worlds, `0` rasters, `0` readbacks, `0` fallbacks, all
  four camera views rotated on attempt 1 (`views=[371, 5, 6, 6]`),
  `selected_frames=349`, `target_marker_frames=339`, `stage=12`.
- Matched-binary paired Forest `MNM_ENGINE_CADENCE_TRACE=1` benchmark
  (`mnm-qt-shell` `3cd53b16...`, `MnmScene.dll` `37650bdf...`, `worldDwell=12000`):
  Arm A (host-bypass only, 145 Worlds, 55 advancing updates) vs Arm B
  (host + PE32 draw-consumer bypass, 133 Worlds, 50 advancing updates):
  - PE32 rasters `232,005 -> 0` (-100%), World wire bytes `430.3 -> 31.1 KB/World`
    (-92.8%), `VirtualQuery` syscalls `99.04 -> 10.74/World` (-89.2%), source
    decode `0.7277 -> 0.0115 ms/World` (-98.4%), handoff `0.2206 -> 0.0042 ms/World`
    (-98.1%).
  - Engine-thread `time_to_pacer_ms`: Arm A median `154.60 ms`, p95 `284.01 ms`
    (inside pacer median `0.0075 ms`, p95 `0.0226 ms`) vs Arm B median `172.12 ms`,
    p95 `190.82 ms` (-32.8%; inside pacer median `0.0064 ms`, p95 `0.0234 ms`).
  - Remaining ~163 ms queue-to-pacer latency is back-pressure from host
    `LiveSceneWorldPlayer::drawScene` (`144.76 ms/World` Arm A, `159.60 ms/World`
    Arm B, `source_high_water=2`), isolating host `SceneSession::drawScene`
    optimization as the next throughput bottleneck. No `live_equivalence` or
    `live_replacement` status is promoted.

## SM13 — Unified guarded state-only scene pass over advancing gameplay, 2026-12-13

[NR.scene-guarded-pass](../scene-guarded-pass.md) composes all SM03–SM12
native-owned subsystems into one unified guarded scene pass
(`reconstruction/rendering/scene_guarded_pass.h`) and verifies it against
unmodified No-CD `40209ca7` across four multi-tick advancing `World 0x46afc0`
scenarios (10 advancing ticks per arm across `pristine`, `original`, `guarded`
and `omitted`) with zero original draw-queue submission (`scene+0x231 == 0`,
`0x6e8db0 == 0`).

The [isolated advancing comparison](../scene-guarded-pass-20261213.json)
(`SM13.scene-guarded-pass-20261213`, SHA-256
`756ba8eaa995c19cb7aa3bedb050fcfb65f5769960326cd01e859d452970aa34`, 24,479 bytes)
matched 50/50 guarded non-rendering boundaries, 50/50 pristine reference points,
10/10 zero-queue checks, 10/10 real downstream `0x4f13f0` placement checks,
10/10 real `0x4a3c70` cursor checks (`0`, `1`, `14`, `17`), 10/10 action-RNG
(`0x6e1ac8`) invariance checks, 8/8 omitted-arm gameplay divergences, 40
side-effect-free guard refusals and 18/18 corrupted-trace negative controls
covering movement/occupancy repair, stale effect unlink, local first-discovery
sight, active marker clear, mode-3 box selection, native SM10 occlusion with
dirty terrain edit, deferred CW/CCW camera rotation (`0x508a10`, `0x556330`),
real `0x4ff1d0` ambient water volume (`-4367 -> -4400`) and artifact/Raise-Dead
picking. Native `clang++` ASan/UBSan controls, SM03–SM12 replays and
`original/` manifest verification (2,927/2,927) all passed. Live
original-drawing bypass over a supported gameplay scenario remains open for
SM14; no historical or replacement status is promoted.

Earlier entries (2026-10 through 2026-12-13) live in
[archive-2026-10-to-12.md](archive-2026-10-to-12.md).
