# Audio Coverage Ledger

Record new PCM decoding, audio playback, sound effects, and music milestones
here (newest first).

## Batch R5 `100-249 B` Creature Melee Attack/Impact & Hero/Faun Move-Order Sound Dispatchers (`0x00570480`, `0x00570510`, `0x00570da0`, 434 B), 2026-12-23

- **Register backfill (`research/runtime/coverage/subsystems/AU.json`):** Accounted for the remaining **3** `100-249 B` audio dispatchers (**434 B**) in provisional `recovered` behavior `AU.pe32-melee-and-move-order-cues-100b` (`understanding: scoped`, `implementation: partial`, `comparison: none`, `integration: none`, `replacement: none`):
  - `0x00570480` (`SoundManager::PlayCreatureMeleeAttackCue`, 130 B): verifies wizard voice melee cues `0x5ed960[0..3] = {450, 465, 480, 1100}` and creature species melee cues `0x5ed970[0..24]` dispatched via `0x00571310`.
  - `0x00570510` (`SoundManager::PlayCreatureMeleeImpactCues`, 199 B): maps attacker & defender to 30-axis indices (`wizard: voice<=2 ? voice : voice+23`, `creature: species+2`) and plays up to 3 nonzero sound IDs from the 30×30×3 matrix at `0x5ed9d4` at defender `(x,y,z)`.
  - `0x00570da0` (`SoundManager::PlayCreatureMoveOrderCue`, 105 B): local-owner-gated acknowledgement cues playing `286` (`0x11e`) for Hero (species `5`) and `265` (`0x109`) for Faun (species `19`), tracking the last played cue in `[0x6f41a0]`.
- **Verification & scope boundary (`live_equivalence` and `live_replacement` remain unpromoted; static PE32 full-body byte-anchor & `.data` table verification only):** Verified in `tools/verify-pe32-final-100b-helpers.py` and `tests/test-pe32-final-100b-helpers.py`.

## Stage-1 Live Action & Wizard-Voice Death Audio Cue Wiring (`0x0050e7a0`, `0x005170e0`, `0x0050f090`, `0x00570a90`, `0x00570bd0`), 2026-12-23

Wired live simulation action/melee/taunt SFX and multi-voice wizard death SFX
into `PureNativeBattleAudio` (`apps/native-encounter/{encounter.hpp,combat.cpp}`,
`apps/qt-shell/pure_native_battle_audio*.{hpp,cpp}`,
`tests/pure-native-battle-test.cpp`):

- Routed `ActionCallbackServices::effect` (`419/279/1/125/252/198/54/192/515`)
  and `ActionCallbackServices::cue(interaction)` (`0x00570a90` species taunts,
  including Wraith `350` and Champion of Chaos dual `391+398`) through
  `SimulationCueKind::actionAudio = 7`.
- Captured wizard species `{0, 24, 25, 26}` and `WizardVoiceStage` (`+0x95e`) in
  `BattleAudioSnapshot` and dispatched exact `pe32SpeciesDeathSoundId`
  (`495/496/497/1102/1202`) on wizard death.
- Verified in `pure-native-battle-test --audio-only` and
  `pure-native-spell-artifact-parity-test` (suite #23). Live original-vs-native
  equivalence remains a separate unpromoted milestone.


## Stage-1 Slice 1F Species Taunt/Gesture Sound Switch (`0x00570a90`, `audio/sound_catalog.{hpp,cpp}`, `tests/audio-sound-catalog-test.cpp`), 2026-12-23

Recovered and implemented the exact 23-case PE32 species taunt/gesture sound
dispatcher `SoundManager::PlayCreatureTauntSound` (`0x00570a90`, table
`0x00570b74`, base=1, called from `0x0050f090` action 6 event 3) as
`mnm::audio::pe32SpeciesTauntSoundIds(std::uint32_t speciesId)`:

- Maps all 14 single-sound species (`1->212`, `2->74`, `4->144`, `6->332`,
  `7->24`, `8->4`, `9->98`, `10->53`, `13->350` Wraith, `14->123`, `18->33`,
  `19->254`, `20->381`, `21->194`), dual Champion of Chaos (`23->{391, 398}`),
  and explicit silent species `{0, 3, 5, 11, 12, 15, 16, 17, 22, 24, 25, 26}`.
- Verified exhaustively across all 27 species + out-of-range in
  `tests/audio-sound-catalog-test.cpp`. Live encounter action-cue playback and
  live equivalence remain separate unpromoted milestones.


## Batch 8 `< 100 B` `TimerHUD` Alarm SFX (`0x004de610`: Sound `1048` `'Timer'`) & WorldObject/EventManager Helpers (8 Functions, 341 B), 2026-12-23

Wired the missing PE32 `TimerHUD::StartAlarmLoop` (`0x004de610`, 38 B, called from `0x00494ab0` at `0x0049670f` and `0x004970e0` at `0x004993b8` while a portal countdown is active) into `PureNativeBattleAudio` and `PureNativeBattleWindow::syncMissionPortalEvents`, and backfilled all **8** Batch 8 `< 100 B` functions (**341 B**) into `AU.json` and `WORLD.json`:

- **Native wiring (`apps/qt-shell/pure_native_battle_audio.{hpp,cpp}`, `apps/qt-shell/pure_native_battle_loop.cpp`, `tests/pure-native-battle-test.cpp`):**
  - Preloaded `SystemSoundCue::countdownTick` (`1048` = `0x418`, `'Timer'`, `Sounds/Timer.wav`) and added `PureNativeBattleAudio::setCountdownAlarmActive(bool)` / `countdownAlarmActive()` with idempotent latch + loop handle teardown on `false`, `clearLoops()`, and `stop()`.
  - Driven from `PureNativeBattleWindow::syncMissionPortalEvents()` whenever any open, unentered mission portal has an active `countdown > 0`.
- **Register backfill (`research/runtime/coverage/subsystems/AU.json`, `WORLD.json`):**
  - `AU.pe32-timer-hud-alarm-lt100b` (**1 function, 38 B**): `0x004de610`.
  - `WORLD.pe32-object-map-event-helpers-lt100b` (**7 functions, 303 B**): `0x00468ad0` (`WorldObject` spawn wrapper), `0x004f38b0` (`Map::GetPoPField94`), `0x004f7670` (`Map::FindFirstFreePoPSlot`), `0x005024c0` (`WorldObject::ResetDefaults`), `0x00544d60` (`WorldObjectManager::NextActive`), `0x00545570` (`WorldLight::SetGlobalRgb`), `0x0055a5b0` (`EventManager::ResetAll`).
- **Verification & scope boundary (`live_equivalence` and `live_replacement` remain unpromoted; static PE32 full-body anchors + native headless/unit tests only):**
  - Added `tools/verify-pe32-world-audio-lt100b-helpers.py` (`8/8` full-body byte anchors = `341 B`, plus `Sounds.ini` `1048='Timer'` and `Sounds/Timer.wav`) and `tests/test-pe32-world-audio-lt100b-helpers.py`.

## PE32 Player-Owned Special Order Sound (`0x00570e10`: Hero `284`, Faun `263`), 2026-12-23

Recovered, implemented, and wired `SoundManager::PlaySpecialOrderAck`
(`0x00570e10`, 105 B, called by `0x004fe2b2` on immediate non-queued player
attack/target orders) into `audio/sound_catalog.{hpp,cpp}` and
`apps/qt-shell/pure_native_battle_{audio.{hpp,cpp},input.cpp}`, registered under
`AU.pe32-special-order-sound-100b`:

- Added `mnm::audio::pe32SpecialOrderSoundId`, `SoundCatalog::specialOrderSoundId`,
  `SoundCatalogPlayer::playSpecialOrder`, and `SoundCatalogPlayer::playSpecialOrderAt`
  mapping player-owned (`creatureOwner == localPlayerOwner`) species `5` (Hero)
  to `284` (`0x11c`, `'Hero ok'`) and species `19` (Faun) to `263` (`0x107`,
  `'Faun OK'`, previously missing from `audio/sound_catalog.cpp`), returning
  `std::nullopt` for all other species and non-player owners.
- Included `284` and `263` in `SoundCatalog::auditCoverage()` reachability tracking
  and wired `PureNativeBattleAudio::playSpecialOrderAt` into
  `PureNativeBattleWindow` immediate player target orders (`pure_native_battle_input.cpp`).
- **Verification (Clang 22.1.8 RelWithDebInfo, Ninja + `lld`, zero Wine):**
  - `audio-sound-catalog-test working/game-nocd`: `PASS (installed): entries=413 playable=412 groups=69 species=23/23 wizards=5/5 player_spells=63/63 total_spells=75/75 objects=123/123 system_cues=36/36 reachable_wavs=309 decoded_wavs=343 played=154`.
  - `tools/verify-pe32-ai-wizard-audio-micro-rules.py --media working/game-nocd --strict`
    and `tests/test-pe32-ai-wizard-audio-micro-rules.py` (`8/8` tests): verified full
    105-byte `0x00570e10` anchor and installed `Sounds.ini` + WAV files for `284` & `263`.
  - `mnm-qt-shell` built cleanly (`861/861` targets, `-Wall -Wextra -Werror`).
  - Scope boundary: static PE32 recovery, catalog resolution, and battle-input
    wiring; `live_equivalence` and `live_replacement` remain unpromoted.

## Simulation-Tick Battle Audio Cadence, Greek/Medieval Opening SFX Parity, `celtic1_ranged_volley` Travel Follow-Through & `pure-native-battle-test` / `MNMMIS01` v3 Fixes, 2026-12-23

Decoupled live battle idle barks and footfall cadence from wall-clock elapsed
time onto simulation ticks, closed the remaining Greek/Medieval opening SFX and
`celtic1_ranged_volley` oracle gaps, fixed `MNMMIS01` v3 checkpoint inspection,
and restored full green `pure-native-battle-test` execution:

- **Simulation-tick idle barks & footfalls (`apps/qt-shell/pure_native_battle_audio.{hpp,cpp}`,
  `apps/qt-shell/pure_native_battle_audio_internal.hpp`,
  `apps/qt-shell/pure_native_battle_audio_snapshot.cpp`,
  `apps/qt-shell/pure_native_battle_audio_transitions.cpp`):**
  - Populated `BattleAudioSnapshot::simulationTick` from `Continuation::native.tick`
    in `captureBattleAudioSnapshot`.
  - When `simulationTick` is present, gated ambient idle barks on
    `kIdleBarkIntervalTicks = 150` (`7.5 s` at 20 Hz, anchored to the first
    observed tick) and footfalls on `kFootfallGlobalCadenceTicks = 6` /
    `kFootfallSpeciesCadenceTicks = 6` (matching retail `Chaos.exe` Greek
    footfall spacing at ticks 10, 16, 22, 26), while suppressing spurious
    position-delta footfalls on teleports (`teleports` delta or displacement
    `> 2.5` cells). Preserved the `nowMs()` wall-clock fallback when
    `simulationTick` is absent (synthetic unit-test snapshots).
- **Greek/Medieval opening SFX & `celtic1_ranged_volley` oracle parity
  (`apps/qt-shell/campaign_parity_auditor.cpp`,
  `tools/run-differential-oracle.py`):**
  - Passed `&prof->native.terrain` and `prof->waterLevel` into every
    `captureBattleAudioSnapshot` call in `campaign_parity_auditor.cpp`, so
    `greek1_palette` resolves TTD `0xf0 == 2` (`502` `'Hard ground bi ff'`)
    instead of falling back to grass (`501`).
  - Updated `diff_sounds` in `tools/run-differential-oracle.py` to compare only
    audible `PlaySound2D` gameplay events when real `PlaySound2D` gameplay
    records are present (in `Chaos.exe`, every unculled `PlaySound3D` forwards
    to `PlaySound2D` at `0x005713bd`, whereas FOW/distance-culled offscreen
    calls such as `1011`/`1029` in `greek1_palette`/`medieval1_palette` never
    reach `PlaySound2D`).
  - Added up to 5 post-frame follow-through ticks in `campaign_parity_auditor.cpp`
    for `celtic1_ranged_volley` when a ranged projectile is still in flight at
    tick 30 (e.g. tick 29 launch after a 20-tick Redcap initial idle roll) so
    the full parabolic `INDIRECTTHROW` travel phase is captured without altering
    filmstrip frames or lowering oracle thresholds.
- **`MNMMIS01` v3 checkpoint validation & `pure-native-battle-test` recovery
  (`game/persistence/save_library.cpp`, `tests/pure-native-battle-test.cpp`):**
  - Updated `inspectMissionCheckpointBytes` in `game/persistence/save_library.cpp`
    to accept `kMissionVersionV3` (`3u`) and validate its `pendingInteractions`
    tail matching `campaign_mission_checkpoint.cpp` (fixing mid-mission
    `loadMissionCheckpointFrom` failures).
  - Updated `tests/pure-native-battle-test.cpp`: added sim-tick idle bark /
    footfall / teleport unit tests, switched the Brownie Stone (`SPELL_94`)
    ballistic arc check to `Celtic/Plains/CPsec01` with a player HUD move +
    ranged attack order, waited for the live summoned Griffin (`type == 4u`) in
    the PrintFX shimmer test, accounted for toroidal wrap-seam priority in the
    Cornelius walking depth-key assertion, extended the Invisibility (`85`)
    `AGENT3` wait for the PE32 10-tick cast-release warmup and Meat (`0`)
    healing steps to 64 ticks (`Effects6.ani` bites at 20/32/44/56), and marked
    the sandbox-repositioned enemy unit visible under owner-LOS rules.
- **Verification (Clang 22.1.8 RelWithDebInfo, Ninja + `lld`, Xvfb + software GL,
  offline cached Wine goldens):**
  - `pure-native-battle-test working/game-clean` (Xvfb): **PASS** (all checks
    passed, including new sim-tick audio gating, Brownie Stone `SPELL_94`
    parabolic arc, `MNMMIS01` v3 reload, and double-click selection).
  - `audio-sound-catalog-test working/game-clean`: **PASS** (`413` entries,
    `412` playable).
  - `save-game-test` (`QT_QPA_PLATFORM=offscreen`): **PASS**.
  - `pure-native-campaign-auditor working/game-clean --lifecycle-only` (Xvfb):
    **PASS** (`fails=0`, `warns=0`).
  - `tests/test-differential-oracle.py` & `tests/test-differential-oracle-filmstrip.py`:
    **PASS**.
  - `tools/run-differential-oracle.py diff --suite scripted --no-gifs` (18
    scenarios against cached Wine goldens): **0 flagged scenarios**
    (`celtic1_ranged_volley` `FLAGS=[]`, `fx(m=4 w=0 n=0)`, `sfx(m=2 w=0 n=0)`),
    **0 spurious `452` (`'Ywiz idle'`) barks**, `greek1_palette` matched `502`
    with `wineOnly=[]`, `medieval1_palette` matched `1021` with `wineOnly=[]`,
    and 15/18 scenarios at `wineOnly=0` SFX (10/18 at exact `w=0, n=0`).
  - `./tools/original-manifest.sh verify`: `2,927/2,927` verified.
- **Scope boundary:** Pure-native battle audio cadence, oracle diff/auditor
  alignment, `MNMMIS01` v3 save-library inspection, and test updates only;
  `live_equivalence` and `live_replacement` remain unpromoted.

## Wine-vs-Native Battle SFX Parity (`701`, `743`, `752`/`702`, `749`, Redcap `51`) & `realm-battle-scene-test` Storm Lightning / Portal Exit Fixes, 2026-12-23

Closed the recurring Wine-vs-Native SFX parity gaps surfaced by the 18-scenario
scripted differential oracle (`tools/run-differential-oracle.py diff --suite scripted`)
and resolved the `realm-battle-scene-test` regressions blocking Stage S8:

- **Authentic `Chaos.exe` battle SFX parity (`audio/sound_catalog.cpp`,
  `apps/qt-shell/pure_native_battle_audio.cpp`,
  `apps/qt-shell/pure_native_battle_audio_transitions.cpp`,
  `apps/native-encounter/spell_catalog_terrain_lightning.cpp`):**
  - `NativeExtendedEffectKind::castDelivery` launches now dispatch through
    `playPe32SpellCast` (`Chaos.exe 0x00571180 PlaySpellCastSound`, e.g. `701`
    `'Generic spell cast'` for Bury `38`, Gooey Blob `33`, Totem of Life `69`,
    Subversion `54`) instead of emitting UI `SpellBoxSound` (`731`/`754`/`737`).
  - Gooey Blob (`33`) `SpellSoundProfile::loop` now maps to `752`
    (`'Generic blob'`, exact `Chaos.exe 0x004ff60d`), `syncLoops` records visible
    ambient loop starts for Gooey Blob (`752`) and Fire (`721`, `0x004ff3cd`),
    and `castDelivery -> persistentZone` landing for Gooey Blob emits `702`
    (`'Gooey blob'`, `0x004ff5f2`).
  - `executeDirectLightning` and `executeChainLightning` now emit
    `SimulationCueKind::artifactAudio` with sound ID `743` (`'Shocker'`, exact
    `Chaos.exe 0x005227f5`) at the shocked victim's cell.
  - `SimulationCueKind::cast` for Cure (`41`) dispatches `playPe32SpellCast`
    (`749` `'Particle'`, exact `0x00571180`).
  - Ranged creature projectile audio (`activeCreatureProjectiles`) skips
    secondary species `rangedAttack` cues when equal to `meleeAttack` (preventing
    spurious `51` `'Redcap slash'` / `211` on Stone `94` throws where `Chaos.exe`
    plays only `418` `'Generic whoosh'`).
- **`realm-battle-scene-test` Storm Lightning (`88`) & Portal Walk-In Fixes
  (`tests/realm-battle-scene-test.cpp`, `apps/native-encounter/campaign_mission.cpp`):**
  - Expanded the Storm Lightning (`88`) strike window in
    `tests/realm-battle-scene-test.cpp` from 16 to 96 ticks (breaking on first
    bolt) to match retail `Chaos.exe 0x0048dde1` 7%/tick PRNG strike probability
    (`kPe32DefaultStormLightningStrength = 7`) after the 3-tick cast windup.
  - Fixed a real campaign portal lock bug in `CampaignMissionSession`: after a
    non-player `PortalCharacter` (e.g. Hermes) finished exiting through an open
    portal, `entryStarted`/`exitCharacter`/`exitingSlot` were left set and
    blocked the player wizard from entering; also extended
    `stoppedBesideBlockedCenter` to handle terrain-blocked portal centers.
- **Verification (Clang 22.1.8 RelWithDebInfo, Ninja + `lld`, Xvfb + software GL,
  offline cached Wine goldens):**
  - `realm-battle-scene-test working/game-clean`: **PASS** (`realms=3`,
    `s5_s6_spellbook=ok`, `s7b_mission=ok`, `multi_wizard_mp=ok`,
    `frames=957`).
  - `audio-sound-catalog-test working/game-clean`: **PASS** (`entries=413`,
    `playable=412`, `75/75` spells including `spellProfile(33)->loop == 752`).
  - `pure-native-campaign-auditor working/game-clean --lifecycle-only`: **PASS**
    (`audioProbes=23`, `fails=0`, `warns=0`).
  - `tools/run-differential-oracle.py diff --suite scripted --no-gifs` (18
    scenarios against cached Wine goldens): matched SFX **42 -> 48 (+6)**,
    `wineOnly` **13 -> 7 (-6)** with all targeted `701`/`743`/`752` gaps
    eliminated (`celtic1_opening`, `celtic1_totem_subversion`,
    `celtic1_wizard_death`, `celtic1_door_portal`, `celtic1_hermes_dialogue` at
    `w=0, n=0`; `celtic1_lightning_cure` and `celtic1_gooey_blob` at `w=0`;
    spurious `51`/`731`/`737`/`754` `nativeOnly` reduced to `0`).
  - `./tools/original-manifest.sh verify`: `2,927/2,927` verified.
- **Scope boundary:** Pure-native SFX parity, Storm Lightning test window, and
  campaign portal lock fix only; `live_equivalence` and `live_replacement`
  statuses remain unpromoted.

## Wire Static PE32 Redbook CD Audio, `CFG/music.cfg` Scheduler & FMV Disc Verification (`audio/pe32_music_cd_fmv.{hpp,cpp}`, `audio/realm_music_controller.{hpp,cpp}`), 2026-12-16

Added the Qt-free, Wine-free static PE32 Redbook CD audio, `CFG/music.cfg`
track scheduler, and FMV `.AVI` disc verification library
`mnm-pe32-music-cd-fmv` (`audio/pe32_music_cd_fmv.{hpp,cpp}`) from
`research/runtime/pe32-music-cd-fmv.md` (`259692478`) and wired its dispatch,
deduplication, and 16-level volume/fade semantics into
`audio/realm_music_controller.{hpp,cpp}`:

- **Pure-native PE32 CD audio / `music.cfg` / FMV rules (`audio/pe32_music_cd_fmv.{hpp,cpp}`, `tests/pe32-music-cd-fmv-test.cpp`):**
  - Exact `MusicTracks` (`0x0058f3c0..0x0058f6e8`) `[GENERAL]` clamp `[0, 13]`
    (`g_maxTracksPlusOne = 14`), `[BATTLE_TRACKS]` trailing `'='` strip
    (`0x0058f659`) and non-positive clamp (`<= 0 -> 0`, preserving the
    `Law = -1` / `Chaos = -1` binary quirk alongside raw wildcard tokens), and
    sequential cursor iterator (`Reset` / `NextTrack` returning `-1` at end).
  - Exact `CDAudio` (`0x00481490..0x00482296`) state machine
    (`Pe32CdPlaylistEngine`): 99-track capacity (`-2` full), empty playlist
    error (`-4`), `WM_MCINOTIFY` failure (`-8`), `100`-swap (`0x64`) shuffle
    (`0x00481afc`), TMSF play flags `0x0d` (`FROM|TO|NOTIFY`) with last-track
    fallback `0x05` (`FROM|NOTIFY`, `0x00481dc0`), loop wrap / `-3` end
    (`0x00481f30`), 16-level volume scale `0..15 <-> 0..65535` (`level * 0x1111`
    at `0x00482190` and `(raw * 0x78007801) >> 43` at `0x004818f4`), and
    `~500 ms` fade step delay (`(1000 / V_init) / 2`, `495 ms` at level `15`).
  - Exact `CDAudio::VerifyDisc` (`0x004822a0..0x004826ff`) `4 x 6` per-language
    FMV `.AVI` expected byte-size table (`Intro0`, `Intro1`, `Medieval`, `Greek`
    across languages `0..5`) with No-CD bypass (`0x004825f8`).
- **`RealmMusicController` live wiring (`audio/realm_music_controller.{hpp,cpp}`, `tests/audio-realm-music-controller-test.cpp`):**
  - Wired single-track deduplication guard (`0x0046b24b`, `0x0055229b`,
    `0x0047482b`) across `mainMenu`, `realmMap`, `victory`, and `defeat`.
  - Added `enterBattleForWorld(regionOverride, mapPath, fadeMs)` using exact
    `0x0046a374` `"Multiplayer"` backslash map-path region slicing.
  - Added `setPe32VolumeLevel(0..15)` (stopping playback at `<= 0` per
    `0x00482190`), `pe32VolumeLevel()`, and `pe32FadeDurationMs()`.
- **Verification (Clang 22.1.8 RelWithDebInfo, Ninja + `lld`, `-Wall -Wextra -Werror -pedantic`):**
  - `pe32-music-cd-fmv-test` against installed `working/game-nocd` (`CFG/music.cfg`
    and all 4 strict retail `FMV/*.avi` byte sizes): passed.
  - `audio-realm-music-controller-test` against installed `working/game-nocd`
    and prepared CD audio catalog (`native-cd-audio-20261012`) plus
    `audio-sound-catalog-test`: passed.
  - `tools/verify-pe32-music-cd-fmv.py --strict` (`21/21` anchors),
    `tests/test-pe32-music-cd-fmv.py` (`6/6`), `tools/audit-s8-readiness.py --strict --binary pe32-music-cd-fmv-test`
    (`0` Wine/Win32 linkage), and `./tools/original-manifest.sh verify` (`2,927/2,927`): passed.
- **Scope boundary:** Static PE32 formula/scheduler implementation and headless
  native audio verification only; live Wine/Win32 MCI/DirectSound
  `live_equivalence` and `live_replacement` remain unpromoted.

## Pure-native PE32 Sound-ID Dispatch & 3D Spatial Attenuation/FOW/Pan Alignment, 2026-12-16

Wired the static PE32 `Chaos.exe` (`40209ca7`) sound dispatch, fallback, and 3D
spatialization formulas (`2710632ef`, `research/runtime/pe32-sound-dispatch-table.md`)
into `audio/sound_catalog.{hpp,cpp}` and `apps/qt-shell/pure_native_battle_audio.{hpp,cpp}`:

- **`PlaySpellCastSound` (`0x00571180`) & `410` Fallback (`0x0056f0f1`)
  (`audio/sound_catalog.{hpp,cpp}`):**
  - Added `pe32SpellCastSoundId(spellId)` mapping all **66** castable spell IDs
    (`1..102`) to their exact **15** `Chaos.exe` cast sound IDs (`6, 35, 71, 95,
    394, 415, 418, 701, 708, 715, 717, 738, 739, 749, 751`), stored in
    `SpellSoundProfile::pe32Cast` and accessible via `SpellSoundPhase::pe32Cast`.
  - Aligned non-`SpellBoxSound` projectile/debuff fallback cast IDs (`62/89 -> 708`,
    `93 -> 415`, `94 -> 418`, `95 -> 71`, `96 -> 95`, `97 -> 6`, `98 -> 751`,
    `99 -> 35`, `102 -> 394`), raising catalog coverage to `75` spells while
    preserving all `CFG/Encrypted/spells.cfg` `SpellBoxSound` entries.
  - Added `SoundCatalog::resolveSoundIdWithPe32Fallback(...)` substituting
    `410` (`'Generic impact'`) for missing IDs (such as `1024`), plus
    `SoundCatalogPlayer::playPe32SoundId`, `playPe32SoundIdAt`, and
    `playPe32SpellCast` (global vs. 3D dispatch).
- **Exact PE32 3D Spatial Attenuation, FOW Muffling & `±3333 mB` Pan
  (`0x005715b0..0x00571918`):**
  - Added `pe32DistanceVolumeMb`, `pe32ApplyFowMufflingMb`,
    `pe32IsometricScreenDx`, `pe32StereoPanMb`, and `computePe32SpatialMix`
    (exact `-5000 mB` silence cutoff, signed `int8` FOW muffling against
    `SoundsInDarkness`, 4-quadrant isometric screen-X projection, and `±3333 mB`
    pan cap).
  - Enabled `SpatialListener2D::pe32SpatialModel = true` in
    `PureNativeBattleWindow::syncAudioListener()` and threaded 3-state FOW
    visibility (`0` visible, `-96` explored shroud, `-127` unexplored darkness)
    through `captureBattleAudioSnapshot` and `PureNativeBattleAudio`.
- **Combined-tree verification (Clang RelWithDebInfo on `f61d82efa`, Xvfb + `llvmpipe`, zero Wine):**
  - `audio-sound-catalog-test working/game-nocd`: passed (`75/75` catalog spells,
    `66/66` PE32 cast spells, `1024 -> 410` fallback, exact distance/FOW/pan mB).
  - `pure-native-battle-test working/game-nocd` (Xvfb): passed.
  - `tools/audit-s8-readiness.py --media working/game-nocd --binary mnm-qt-shell --strict`:
    `PASS` (`0` Wine/PE32 violations); `./tools/original-manifest.sh verify`:
    `2,927` files verified.
  - Scope boundary: static PE32 formula wiring into pure-native `audio/` and
    `apps/qt-shell`; no `live_equivalence` or `live_replacement` stage
    promotions claimed.

## Pure-native terrain ambient audio beds & per-channel mix controls, 2026-12-15

Added dynamic non-positional ambient loop control, camera-centered terrain
ambient sampling, and per-channel audio mix sliders (`UI`, `Spells`,
`Creatures`, `Ambient`) across `audio/` and `apps/qt-shell/`:

- **Dynamic ambient loop volume (`audio/sound_catalog.{hpp,cpp}`,
  `tests/audio-sound-catalog-test.cpp`):**
  - Added `SoundCatalogPlayer::setLoopVolume(LoopHandle, volumeAttenuation, pan)`
    so non-positional looping beds adjust volume/pan live and automatically
    suspend and release their `Device` voice slot when attenuated to `-10000`
    (or when their `AudioChannel` is muted/silenced), resuming cleanly when
    raised.
- **Camera-centered terrain ambient beds
  (`apps/qt-shell/pure_native_battle_audio.{hpp,cpp}`,
  `apps/qt-shell/pure_native_battle.{hpp,cpp}`):**
  - Added `TerrainAmbientState`, `sampleTerrainAmbient(const EncounterScene &)`,
    and `ambientAttenuationFromCoverage(...)`, sampling open-water coverage
    (matching `SceneSession`'s `Terrain.ttd` bit `0x20` rule at
    `camera.specialLayer` / SM10 `nonWaterCount`), land coverage, and
    mission-portal / Place-of-Power proximity around the active camera.
  - Added `PureNativeBattleAudio::updateTerrainAmbient(...)` managing
    `AudioChannel::ambient` beds for `Water.wav` (`1021`), `Crickets.wav`
    (`1015`), and `Portal 1.wav` (`1040`), synced on battle start, tick,
    display/camera movement, replay load, and replay seek.
- **Per-channel audio mix controls & persistence
  (`apps/qt-shell/preferences_widget.{hpp,cpp}`,
  `apps/qt-shell/pure_native_battle_entry.hpp`,
  `apps/qt-shell/pure_native_battle.{hpp,cpp}`,
  `apps/qt-shell/pure_native_campaign.cpp`):**
  - Added `setChannelVolume`, `channelVolume`, `setChannelMuted`, and
    `channelMuted` on `PureNativeBattleAudio` (persisted across `start()`/`stop()`;
    slider floor `-5000` maps to `-10000` to suspend silent voices).
  - Extended `PreferencesWidget::NativeOptions` and the native Preferences
    canvas (`y = 466..529`, non-overlapping with radios and OK/Cancel) with
    `UI`, `Spells`, `Creatures`, and `Ambient` sliders (`-5000..0`), live
    preview (`channelLevelChanged`), Cancel rollback, `preferences.json`
    persistence, and propagation into standalone and campaign-embedded battles
    and replays.
- **Combined-tree verification (Clang 22.1.8 RelWithDebInfo on `36218472d`, zero Wine/hardware audio):**
  - `audio-sound-catalog-test working/game-nocd`: passed (`entries=413`,
    `playable=412`, `played=152`, including Water `1021` dynamic volume,
    `-10000` voice suspension/resume, and negative control).
  - `pure-native-battle-test working/game-nocd` (Xvfb): passed (dry-land vs.
    coast+portal bed transitions, monotonic water attenuation, `-5000` floor
    and channel mute voice suspension/resume, and live `PureNativeBattleWindow`
    startup sampling + `previewChannelAudioLevel` + `applyNativeOptions`).
  - `pure-native-campaign-test working/game-nocd` (Xvfb): passed (Preferences
    per-channel sliders Cancel rollback, OK persistence to `preferences.json`,
    and fresh-window reload).
  - `mnm-qt-shell --native-campaign --smoke-test` and
    `mnm-qt-shell --native-battle spellbook --smoke-test` (Xvfb): exited 0.
  - `python3 -B tests/test-native-player-launcher.py`: `89/89` passed;
    `./tools/original-manifest.sh verify`: `2,927` files verified.
  - Scope boundary: pure-native `audio/` and `apps/qt-shell` ambient/mix
    controls only; live speaker audibility, original DirectSound/MCI parity,
    and `live_equivalence` / `live_replacement` remain unpromoted.

## Pure-native battle 2D spatial audio, managed hazard/totem loops & dialogue music ducking, 2026-12-15

Wired the pure-native `SoundCatalogPlayer` 2D spatialization/loop APIs and
`RealmMusicController` music ducking into the live Qt battle and campaign
shells (`apps/qt-shell/`):

- **Camera-synced 2D spatial battle SFX & fog-of-war awareness
  (`apps/qt-shell/pure_native_battle_audio.{hpp,cpp}`,
  `apps/qt-shell/pure_native_battle.{hpp,cpp}`):**
  - Extended `BattleAudioSnapshot` / `captureBattleAudioSnapshot(..., minimapVisibility)`
    with emitter cell coordinates and fog-of-war `inDarkness` flags for wizards,
    species summons/deaths, projectiles (fireball/lightning/bombardment),
    persistent hazards, and totems.
  - Added `setListener`, `listener`, `playSpellAt`, `playSpeciesAt`,
    `syncLoops`, `clearLoops`, `activeLoopCount`, `audibleLoopCount`, and
    `culledDistanceCount` on `PureNativeBattleAudio`, syncing the 4-quadrant
    isometric listener to `session_->scene().camera()` on start, tick, display,
    and aim casts.
  - Managed persistent spell loops (`persistentZone` + `totem`) are reconciled
    against active scene emitters each tick, automatically suspending out-of-range
    voices, resuming when back in range, and clearing on battle restart/end.
- **Dialogue music ducking (`apps/qt-shell/pure_native_music_host.{hpp,cpp}`,
  `apps/qt-shell/pure_native_battle_entry.hpp`,
  `apps/qt-shell/pure_native_battle.{hpp,cpp}`,
  `apps/qt-shell/pure_native_campaign.cpp`):**
  - Exposed `PureNativeMusicHost::setDucked(bool, uint16_t)` / `ducked()`
    forwarding to `RealmMusicController::setDucked` and preserving state across
    host restarts.
  - Automatically ducks battle/campaign music whenever Hermes
    (`NativeDialogueCardWidget`) or scripted mission dialogue is active, and
    restores full volume cleanly on dismissal or embedded battle teardown.
- **Combined-tree Xvfb verification (Clang 22.1.8 on `7c1c93afc`, zero Wine/hardware audio):**
  - `pure-native-battle-test working/game-nocd`: passed (2D spatial near play,
    out-of-range culling + `culledDistanceCount`, Totem of Life `69` managed
    loop near/far suspend/resume/stop, isometric camera listener sync, and
    standalone dialogue card music duck/unduck).
  - `pure-native-campaign-test working/game-nocd`: passed (embedded campaign
    Hermes dialogue music duck/unduck + existing campaign/preferences/mini-menu
    flows).
  - `mnm-qt-shell --native-battle spellbook --smoke-test` and
    `mnm-qt-shell --native-campaign --smoke-test`: both exited 0 under Xvfb.
  - `python3 -B tests/test-native-player-launcher.py`: `89/89` passed;
    `./tools/original-manifest.sh verify`: `2,927` files verified.
  - Scope boundary: pure-native Qt shell wiring only; live speaker audibility,
    original DirectSound/MCI parity, and `live_equivalence` / `live_replacement`
    remain unpromoted.

## Pure-native 2D spatial audio, managed looping cues, channel mix controls & music ducking, 2026-12-15

Extended `SoundCatalogPlayer` (`audio/sound_catalog.{hpp,cpp}`) and
`RealmMusicController` (`audio/realm_music_controller.{hpp,cpp}`) with
pure-native 2D spatialization, persistent looping cue handles, per-channel
volume/mute groups, and non-destructive music ducking (zero Qt widget, Wine,
DirectSound, or `reconstruction/` dependencies):

- **2D spatial distance rolloff, stereo pan & FOW darkness attenuation
  (`audio/sound_catalog.{hpp,cpp}`):**
  - Added `SpatialListener2D`, `SpatialEmitter2D`, `SpatialMixResult`, and
    `computeSpatialMix(tuning, listener, emitter)` driven directly by installed
    `Sounds/Sounds.ini` `[Tuning]` (`MaxSoundDistance=60`, `MaxPanDistance=20`,
    `SingleSoundDistance=5`, `SoundsInDarkness=-65`). Supports planar and
    4-quadrant isometric lateral pan, culls emitters at `>= MaxSoundDistance` or
    below the `-5000` hundredths-dB silence floor, applies darkness attenuation
    (and full mute at `SoundsInDarkness <= -100`), and fails closed on
    non-finite coordinates or zero `MaxSoundDistance`.
  - Added `setListener(...)`, `playSoundIdAt(...)`, `playSpeciesAt(...)`,
    `playSpellAt(...)`, and `culledDistanceCount()` on `SoundCatalogPlayer`.
- **Managed looping cues & per-channel mixing (`audio/sound_catalog.{hpp,cpp}`):**
  - Added `LoopHandle`, `startLoopSoundId(...)`, `startSpellLoop(...)`,
    `updateLoop(...)`, `stopLoop(...)`, `stopAllLoops()`, `isLoopActive(...)`,
    `loopVoiceInfo(...)`, `activeLoopCount()`, and `audibleLoopCount()`.
  - Positional loops automatically suspend and free their `Device` voice slot
    when the listener moves out of range (or when their channel is muted) and
    resume seamlessly when back in range. FIFO one-shot eviction under
    `MaxSimultaneousSounds` preserves active looping cues.
  - Added `AudioChannel` (`ui`, `spells`, `creatures`, `ambient`) with live
    `setChannelVolume(...)` and `setChannelMuted(...)` updating active voices
    and loops immediately.
- **Music ducking & percent master volume (`audio/realm_music_controller.{hpp,cpp}`):**
  - Added `setDucked(bool, duckPermille)` (preserving `masterVolume`, composing
    cleanly with mute and fade ramps) and `setMasterVolumePercent(0..100)` with
    `ducked` / `duckPermille` telemetry in `RealmMusicState`.
- **Headless verification (Clang 22.1.8, Release + ASan+UBSan, zero Wine/hardware audio):**
  - `audio-sound-catalog-test working/game-nocd` (Release & ASan+UBSan): passed
    (spatial rolloff, hard-right/hard-left stereo PCM energy asymmetry,
    isometric quadrant flip, FOW darkness dampening, `NaN`/`Inf`/`0`-range
    negative controls, Totem of Life `69` looping cue suspension/resumption,
    voice-cap loop preservation, and per-channel mute/volume).
  - `audio-realm-music-controller-test working/game-nocd working/assets/native-cd-audio-20261012`
    (Release & ASan+UBSan): passed (ducking, mute-while-ducked restoration,
    percent volume clamping, and live `MusicService` integration).
  - `ctest -R "audio-sound-catalog|audio-realm-music-controller"`: `2/2` passed
    (`0.06s`); `./tools/original-manifest.sh verify`: `2,927` files verified.
  - Scope boundary: pure-native `audio/` services only; `apps/qt-shell`
    spatial emitter wiring and `live_equivalence` / `live_replacement` remain
    unpromoted.

## Pure-native Qt battle & campaign wiring for SoundCatalogPlayer and RealmMusicController, 2026-12-15

Wired `mnm::audio::SoundCatalogPlayer` and `mnm::audio::RealmMusicController`
into the pure-native Qt battle and campaign shell windows (`apps/qt-shell/`),
replacing the hardcoded preview WAV table with data-driven `Sounds/Sounds.ini`
+ `CFG/Encrypted/spells.cfg` playback and adding live realm/menu/battle/outcome
CD-music transitions:

- **Data-driven pure-native battle SFX
  (`apps/qt-shell/pure_native_battle_audio.{hpp,cpp}`,
  `apps/qt-shell/pure_native_battle.cpp`):**
  - Replaced manual `loadWave` cue tables with `mnm::audio::SoundCatalog::load`
    + `mnm::audio::SoundCatalogPlayer` driving `mnm::audio::QtOutput`
    (`selectOutputFormat` with `startSilent()` fallback).
  - Preloads core system and staple spell cues (`orderClick`, `spellClick`,
    `summonCast`, `castFail`, `castInterrupt`, `itemPickup`, `genericMeleeHit`,
    `creatureExplode`, `friendlyWizardDeath`, `enemyWizardDeath`,
    `manaRecharge`, `victorySting`, `defeatSting`, Cure/Bloodlust/Magic Sphere)
    and routes all Stage S5/S6 `BattleAudioCue` spell/effect/item transitions,
    direct `playSpell(...)`, and species-aware `playSpecies(...)` death/summon
    observations through the catalog player.
- **Qt realm music host & battle/campaign wiring
  (`apps/qt-shell/pure_native_music_host.{hpp,cpp}`,
  `apps/qt-shell/pure_native_battle.{hpp,cpp}`,
  `apps/qt-shell/pure_native_campaign.{hpp,cpp}`,
  `apps/qt-shell/CMakeLists.txt`):**
  - Added `PureNativeMusicHost` loading installed `CFG/music.cfg`, auto-binding
    staged CD audio catalogs (`working/assets/native-cd-audio-20261012`) via
    `mnm::audio::MusicService` + `makeMusicServiceTransport` when present, and
    falling back deterministically to `SilentRealmMusicTransport` (tracks
    `2..13`) when absent. Strips scenario prefixes (e.g. `spellbook:CFsec01`)
    for realm resolution and uses `fadeMs = 0` in non-audible/headless mode for
    deterministic transitions while keeping 40ms `QTimer` crossfades in live
    audible sessions.
  - Added `Music On/Off` toggles in standalone `PureNativeBattleWindow`
    (`musicToggle`) and `PureNativeCampaignWindow` (`campaignMusicToggle`),
    transitioning seamlessly across `MainMenu` (`Track02`), `RealmMap`
    (`Track04`), Celtic/Greek/Medieval `Battle` tracks (`Track10`/`Track06`),
    and `Victory`/`Defeat` stings (`Track13`).
- **Combined-tree Xvfb verification (Clang 22.1.8, zero Wine/hardware audio):**
  - `pure-native-battle-test working/game-nocd`: passed (`Sounds.ini` catalog
    entries + `spells.cfg` profiles, Troll species death & Fireball spell cast
    playback, Stage S5/S6 23-species + spellbook cues and UI checks, Celtic →
    Greek live realm music switch, and `musicToggle` mute).
  - `pure-native-campaign-test working/game-nocd`: passed (full campaign shell
    loop + `campaignMusic()` transitions across `MainMenu` → `RealmMap` →
    `Battle` (`Celtic`) → `Victory` → `RealmMap` and `campaignMusicToggle`
    mute/unmute).
  - `mnm-qt-shell --native-battle realm --battle-realm Celtic/Forest/CFsec01 --smoke-test`
    and `mnm-qt-shell --native-campaign --smoke-test`: both exited 0 under Xvfb.
  - `./tools/original-manifest.sh verify`: `2,927` original files verified.
  - Scope boundary: pure-native Qt shell wiring only; live speaker audibility,
    original DirectSound/MCI caller parity, and `live_equivalence` /
    `live_replacement` remain unpromoted.

## Data-driven native sound catalog & headless realm music controller, 2026-12-15

Added a pure-native data-driven sound catalog (`audio/sound_catalog.{hpp,cpp}`)
and headless realm/state music controller (`audio/realm_music_controller.{hpp,cpp}`)
in `audio/` with zero Qt widget, Wine, DirectSound, or MCI dependencies:

- **Native sound-table catalog & headless PCM player
  (`audio/sound_catalog.{hpp,cpp}`, `audio/CMakeLists.txt` target
  `mnm-audio-sound-catalog`):**
  - Parses installed `Sounds/Sounds.ini` (`[Tuning]`, `[Optimisation]`,
    `[Sounds]`, `[Randomised]` groups, literal-first then dequoted-leaf WAV
    resolution) and `CFG/Encrypted/spells.cfg` (`SpellBoxSound` for every
    `[SPELL_N]`) via `mnm-assets` and `mnm-persistence-loader`, preserving
    genuinely absent assets (ID `1016` `Stream`) as explicitly unplayable.
  - Maps all `23` creature species (`1..23`) plus friendly/enemy wizards across
    `7` semantic actions (`meleeAttack`, `rangedAttack`, `death`, `flinch`,
    `summonAck`, `idle`, `movement`), all `74` Stage S6 spells across all `11`
    spell families (summons, targeted buffs/debuffs, projectiles/AoE, lightning
    & trails, hazards, totems, teleport, sacrifice/Raise Dead, Bury terrain
    edits, Disenchant, cast-interrupt), and `26` UI/economy/world-object cues.
  - Adds pure-C++ `SoundCatalogPlayer` driving `mnm::audio::Device` with lazy
    PCM buffer caching, per-ID cooldowns, `MaxSimultaneousSounds` voice capping,
    mute/master attenuation, and `mixStereo(...)` output.
- **Headless realm/state music controller
  (`audio/realm_music_controller.{hpp,cpp}`, linked in `mnm-audio-music`):**
  - Parses installed `CFG/music.cfg` (`[GENERAL]` `mainTrack=2`, `realmTrack=4`,
    `battleEndTrack=13`; `[BATTLE_TRACKS]` `Celtic=3,4,9,10`,
    `Greek=5,6,9,10,11`, `Medieval=7,8,9,10,11,12`, `Law=-1`, `Chaos=-1`),
    failing closed on invalid/out-of-range track descriptors.
  - Implements deterministic shuffled battle playlists with wrap-around
    no-immediate-repeat, one-shot victory/defeat stings (`Track13.wav`) with
    completion callbacks, tick-stepped fade-out/fade-in volume ramps,
    pause/resume/mute, realm/section label parsing (`Celtic/Plains`, `CPsec01`,
    `GPsec01`, `MCsec00`, etc.), and a `makeMusicServiceTransport(MusicService&)`
    adapter driving real prepared CD audio (`MusicCatalog` / `MusicService`).
- **Headless verification (Clang 22.1.8, zero Wine/hardware audio):**
  - `audio-sound-catalog-test` (Release & ASan+UBSan): synthetic fixture +
    negative controls + real installed `working/game-nocd` (`413` entries,
    `412` playable, `69` randomized groups, `23/23` species × `7` actions,
    `74` Stage S6 spells across `11` families, `26` system cues, `54` cached
    real WAVs mixed to non-zero stereo PCM, mute silence, `MaxSimultaneousSounds`
    capping, ID `1016` `Stream` reported missing).
  - `audio-realm-music-controller-test` (Release & ASan+UBSan): `MusicConfig`
    negative controls + real installed `CFG/music.cfg` + deterministic Celtic/
    Greek/Medieval/Law/Chaos playlist rotation + fade transitions + victory/
    defeat stings + live `MusicService` integration against real prepared CD
    audio `working/assets/native-cd-audio-20261012` (`Track02..Track13`).
  - Release CTest: `72/73` headless `audio/` + `assets/` tests passed (`#28
    audio-sound-catalog`, `#29 audio-realm-music-controller`, `#7
    audio-native-music-service`, `#27 audio-catalog-preflight`, all `44` asset
    tests; only `#2 audio-voice-output-backend-recovery` failed inside the
    sandbox due to read-only PulseAudio/PipeWire socket access).
  - Scope boundary: native headless sound-table/music services only; `apps/qt-shell`
    adoption, live speaker audibility, original DirectSound/MCI caller parity,
    and `live_equivalence` / `live_replacement` remain unpromoted.

Earlier entries (2026-10 through 2026-12-13) live in
[archive-2026-10-to-12.md](archive-2026-10-to-12.md).
