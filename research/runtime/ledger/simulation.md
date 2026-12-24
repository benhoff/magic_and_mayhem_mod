# Native Simulation & Spells Coverage Ledger

Record new native simulation, spell dispatch/effects, campaign persistence, and
world-state milestones here (newest first).

## 2026-12-23: Fix Celtic 1 Rival Walk Sprite Jumping, Endless-Retreat Cast Lockout, Moving/Ground Fireball Casting & Fireball VFX Height/Impact Position

Resolved four live gameplay bugs reproduced in Level 1 (`Celtic 1` / Camulos) with zero `CMD1` wire-format changes:

- **Rival wizard walk sprite continuity & moving-actor picking (`apps/scene-session/{native_source.cpp,session_prepare.cpp,encounter_scene_orders_picking.cpp}`, `apps/native-encounter/realm_battle.cpp`):**
  - Preserved simulation walk `continuation` (`seq < 8u`, `pc < 17u`) when `wizardOwnerResources` overrides a rival wizard's `.ani` (e.g., `celticwizard.ani` over `wizard1.ani`, verified identical 17-record walk sequences across all 8 retail wizard `.ani` files), added sequence-length bounds guards (`continuationFits`) and in-place walk-cycle wrapping in `session_prepare.cpp`, updated `pickActorPe32` to project `interpolatedActorFineCenter(id)`, and prioritized explicit `.wzd` path realm hints (`_startGREEK`/`_startMEDIEVAL`) ahead of fallback realm label in `resolveWizardAnimBaseName`.
- **Chased rival AI wizard endless-retreat cast lockout (`apps/native-encounter/wizards_ai.cpp`, `apps/command-session/native_providers.cpp`):**
  - Scoped `WizardFrame::select` unconditional emergency defense override to Kind 13 AoE hazard escapes (`bestDefense->kind == 13u && bestDefense->emergency`), allowed autonomous fear retreat (`behavior == 11u && substate == 2u`) in `WizardFrame::execute`, paused/settled strategic defense movement in `maintainWizardStrategicDefense` and `execute` when an affordable unissued spell plan is ready, and added `wizardShouldYieldAutonomyToCast` in `native_providers.cpp` (`body(kind == 11)` and `schedule.decision`) so a chased AI wizard with mana cleanly breaks out of fear retreat to cast instead of looping indefinitely.
- **Player Fireball casting while moving, ground fallback & 2× octagonal range (`apps/native-encounter/{wizards.cpp,wizards_casting.cpp,spell_catalog.cpp}`, `apps/qt-shell/{pure_native_battle_input.cpp,pure_native_battle_wiring.cpp}`):**
  - Preserved `master`'s PE32 `playerCastBlocked` / `pe32CheckTileRange3D` checks while adding ground-aimed Fireball-family (`71`/`62`/`89`) casts launching at caster torso height (`aimZ`), clean windup move-order settlement (`commands.clear/reset` when `hasWindup` without falsely interrupting the settling micro-step, keeping explicit new Move interrupts intact and preserving authentic 0-windup cast-on-the-move parity), ground fallback on non-enemy clicks in `handleAimClick`, and `isAimValid` ground-spell range `creatureDistance <= range * 2u`.
- **Fireball VFX flight height & exact impact explosion position (`apps/native-encounter/{encounter.hpp,combat_internal.hpp,combat.cpp,spell_catalog_advance.cpp}`, `apps/scene-session/{encounter_scene.hpp,encounter_scene.cpp,encounter_scene_effects.cpp,encounter_scene_fx_catalog.cpp,encounter_scene_fx_tracker.cpp}`):**
  - Removed the duplicate `+16` Z lift on `areaProjectile` flight bindings (`71`/`62`/`89`) since `placement.units[2]` is already at muzzle/torso height, added transient `EffectImpactEvent` sidecar telemetry in `EncounterSessionAux` (outside `CMD1`), and consumed it in `EncounterScene` to spawn explosions at exact hit coordinates (including 1-tick point-blank hits on the target's torso rather than the caster).
- **Verification & scope boundary:** Added targeted regression coverage in `tests/native-wizard-wzd-ai-test.cpp` (`testChasedRivalWizardCastsInsteadOfEndlessRetreat`), `tests/native-wizard-spellbook-test.cpp` (`[S11]`), and `tests/pure-native-battle-test.cpp` (`testCeltic1CamulosWalkContinuityAndFireballFixes`); verified `native-wizard-spellbook-test`, `native-wizard-wzd-ai-test`, `pure-native-spell-artifact-parity-test`, `native-campaign-mission-test`, `pure-native-battle-test`, `pure-native-campaign-test`, and `./tools/original-manifest.sh verify` (`2,927/2,927`). Pure-native tests only (`live_equivalence` and `live_replacement` remain unpromoted).

## 2026-12-23: Stage-2 `1–2 KB` Guard-Clause Parity Wave C (`GAP-1K-17`, `#64 G02`, `#18 G01`, & `GAP-1K-16`/Batch-6B Checklist Sync)

Completed the final Stage-2 `1–2 KB` PE32 guard-clause parity wave and synchronized upstream `GAP-1K-16` (`80a581cc0`) and Batch 6B (`353ed9a4b`) section arms in
[pe32-cfg-guard-clause-checklist-1k-2k.md](../pe32-cfg-guard-clause-checklist-1k-2k.md)
(raising verified arms from `888 [x] / 178 [~] / 12 [ ]` to **`931 [x] / 138 [~] / 9 [ ]`** across `72/72` functions / `539` binary-verified JCCs):

- **`GAP-1K-17` live wiring (`#30` `0x00491d0f`, `#14` `0x00433cd0`, `#55` `0x00510010`):** Added optional `fineCheckOverride` to `encounter::hasClearProjectileShotFrom` (`apps/native-encounter/encounter.hpp`, `wizards_projectiles.cpp`) and wired exact half-range `fineCheck = (fineDist < rangeFine / 2)` into `combat_ranged.cpp::advanceScythianBow` on the parabolic `0x4e1db0` throw arc; wired exact `m::regionDanger` (`0x52a430`), `pe32AiWizardIsCriticalLowHealthAndDanger` (`0x52a3a0`), and `targetIsRanged && (engaged || motion)` (`0x0043416d`) into `strategic_ai.cpp::executeKind7CautiousAttackOrder`; and synchronized `#55 G08` (`0x00510359`) for `353ed9a4b`'s exact `0x4f5230` landing adjustment in `apps/command-session/native_providers.cpp`.
- **`#64 G02` (`0x00520160`) & `#18 G01` (`0x005447a1`):** Emitted `SimulationCueKind::actionAudio` cue `0x3ff` in `apps/native-encounter/spell_catalog_delivery.cpp::performCreatureExplosion` for every species except Phoenix (`6`); added `game::clampPe32ObjectCount` (`[0, 500]`) in `game/simulation/difficulty_artifacts.{hpp,cpp}`.
- **Checklist sync & verification:** Synchronized Section 3 per-function guard rows for `GAP-1K-16` (`#02, #16, #26, #32, #38, #53, #54, #58, #59` from `80a581cc0`), leaving only `9` intentional unmodeled/policy `[ ]` arms across the entire `1–2 KB` band. Added regression coverage in `tests/difficulty-artifacts-test.cpp` and `tests/pure-native-spell-artifact-parity-test.cpp` (suite #29 `Stage2GuardGaps1k2kWaveCParity`); verified `difficulty-artifacts-test`, `pure-native-spell-artifact-parity-test` (`29/29`), `native-wizard-spellbook-test`, `native-wizard-wzd-ai-test`, `native-campaign-mission-test`, and strict checklist/coverage verifiers (`live_equivalence` and `live_replacement` remain unpromoted).

## 2026-12-23: 37-Region Autonomous Bot + Rolling Mid-Action `MNMMIS01` Save/Reload Invariant (`tests/native-campaign-bot-reload-fuzz-test.cpp`) + 4 Campaign/Serialization Bug Fixes

Built an autonomous playing bot and rolling mid-action `MNMMIS01` cold save/reload invariant harness (`tests/native-campaign-bot-reload-fuzz-test.cpp`, registered in `apps/native-encounter/CMakeLists.txt`) that plays all 37 installed campaign regions (`Celtic 1..9`, `Greek 1..12`, `Medieval 1..16`) using only legitimate player commands (`move`, `attack`, `cast`, `clear`, `interactDoor`, `activateInventoryArtifact`, `acknowledgeDialogueAndChain`, and UI `dispatchInterfaceCommand` — zero cheat hooks), alternating `defaultCastWindup = 0` vs `3` across regions, running paired `control` vs `shadow` sessions, and verifying bit-exact `MNMMIS01` bytes, immediate round-trip idempotence, full per-tick state/terrain/world-view digest parity, and `<= 2000 ms` per-tick livelock bounds across rolling mid-action cold reloads (`mid_windup`, `mid_projectile`, `mid_persistent_effect`, `mid_classic_effect`, `mid_pickup`, `mid_portal`, `post_dialogue`, `mid_motion`, `periodic`). Fixed **4 real campaign simulation & cold-reload bugs** surfaced during the 37-region sweeps:

- **EVT `DEPLOYMENT` rank promotion before summon-slot registration (`apps/native-encounter/campaign_mission_actions.cpp`):**
  - On Celtic R3 (and any campaign mission with `Rank = LORD`/`KING` on a freshly deployed creature), `applyDeployment` called `grantPe32TrapPromotion` (which writes veterancy XP and immediately runs `pe32CreatureRank` -> `checkBackend(c, true)`) *before* marking `usedSummonSlots[chosenSlot] = 1` / syncing `worldSummonGenerations[chosenSlot]`, throwing `"experience on an unused summon"`. Moved summon-slot registration ahead of rank promotion while preserving `InitialHealth = 0` dead-deploy cleanup.
- **Wandering non-ordinary MPS creature summon-slot reservation (`apps/native-encounter/campaign_mission_init.cpp`):**
  - Added the missing `else if (chosenSlot >= firstCreatureSlot)` branch in `populateMpsWanderingCreatures` to clear `worldSummonGenerations[chosenSlot] = 0` and `usedSummonSlots[chosenSlot] = 0` when spawning non-ordinary wandering species (`!cs::isOrdinaryCombatType(mc.type)`).
- **Dynamic summon-pool cold-reload validation for scripted NPC wizards / non-ordinary / dead-deploy pool slots (`apps/command-session/native_wizard_state.cpp`):**
  - On Medieval R4 (which deploys 3rd-party NPC wizards Ariadne/Gwion/Ambrosius/Mordred and `InitialHealth = 0` EVT actors into dynamic pool slots), clearing `worldSummonGenerations[i] = 0` caused `validateNativeWizardConfiguration` to reject every subsequent `MNMMIS01` cold reload (`"worldSummonGenerations reservation"` / `"creature immutable stats"`). Updated `validateNativeWizardConfiguration` under `dynamicSummonPool` to allow initially reserved pool slots to be repurposed (`worldSummonGenerations[i] == 0 && !usedSummonSlots[i]`) with bounded `kind == 0 || kind == 1` stats while keeping non-dynamic legacy scenarios strictly unchanged.
- **`MNMMIS01` v4 mission checkpoint fidelity (`apps/native-encounter/campaign_mission.{hpp,cpp}`, `campaign_mission_checkpoint.cpp`, `campaign_mission_init.cpp`, `campaign_mission_loader.cpp`, `game/persistence/save_library.cpp`, `tests/save-library-test.cpp`):**
  - Extended `MNMMIS01` with backward-compatible v4 fields (keeping v1..v3 decode/inspect intact) so cold reloads preserve `config.suppressDialogues`, `config.pe32ArmyIndices` (caught on Greek R8 where native owners `0..3` map to PE32 armies `1,3,4,2`), `usedArtefacts`, `pickedUpArtefacts`, `defeatReason`, `selectedActorLower`, `observedInterfaceCommands`, `observedTutorialCommands`, `selectedTutorialSpell`, and `selectedCreatureType`, and updated `LoadedCampaignMission::resume` to preserve the loaded realm `doorCatalog`.
- **Verification & scope boundary (`live_equivalence` and `live_replacement` remain unpromoted; pure-native campaign bot + serialization milestone only):**
  - Passed 3 full 37-region sweeps (111 region runs across Normal `--difficulty 1 --ticks 160 --reloads 8`, Hard `--difficulty 2 --seed 4242 --ticks 120 --reloads 6`, and Easy `--difficulty 0 --seed 777 --ticks 90 --reloads 5`; `703` rolling mid-action `MNMMIS01` v4 cold reloads, `0` divergences, `maxTickMs <= 9.1 ms`), plus `save-library-test` (v1/v2/v4 + truncation refusal), `native-campaign-mission-test`, `native-campaign-all-regions-endurance-test --ticks 20` (`37/37`), `native-campaign-script-verifier` (`37/37`), `native-chaos-soak-fuzz-test --ticks 200`, `native-wizard-spellbook-test`, `pure-native-spell-artifact-parity-test` (`27/27`), `native-multi-wizard-test`, `native-determinism-benchmark-test`, and `./tools/original-manifest.sh verify` (`2,927/2,927`).

## 2026-12-23: Stage-2 `1–2 KB` Guard-Clause Parity Wave B (`GAP-1K-13`, `GAP-1K-15`, `GAP-1K-18`)

Resolved three medium/low-priority Stage-2 `1–2 KB` PE32 guard-clause bundles from
[pe32-cfg-guard-clause-checklist-1k-2k.md](../pe32-cfg-guard-clause-checklist-1k-2k.md)
(raising verified arms from `841 [x] / 189 [~] / 48 [ ]` to `888 [x] / 178 [~] / 12 [ ]`):

- **`GAP-1K-13` (`0x005606f0`, `0x005695c0`, `0x005685a0`, `game/simulation/scenario_runner.{hpp,cpp}`, `apps/native-encounter/campaign_mission_actions.cpp`):** Verified live `ChangedLocation` 100-tile snapshot & `KeyCharacter` alliance lock in `campaign_mission_init.cpp`; implemented `PortalPosition=ARTEFACT`, `RangeFromCharacter` PRNG scatter (`0x005697f9`), moving-character active route waypoint snap (`0x005698ce`), immediate portal SFX gated on `soundDelay == 0` (`0x00569c33`), `DeployLocationType=ARTEFACT` anchor scan (`0x00568631`), `findArtifactDropCell` (`0x005687b3`), effect-pool exhaustion guard (`0x00568adc`), and wizard species `{0, 24..26}` (`0x00568b73`).
- **`GAP-1K-15` (`0x00413940`, `0x004e2e70`, `0x004156b0`, `game/simulation/pe32_doors_traps_ai.{hpp,cpp}`, `game/simulation/pe32_los_projectile.{hpp,cpp}`, `reconstruction/creature-ai/owner_brain_teardown.hpp`, `apps/native-encounter/strategic_ai*.cpp`):** Upgraded `pe32AiClusterOwnerUnits` with toroidal `dx^2 + dy^2 + dz^2/4` (`0x40a6b0`) and `Pe32AiRegionMidpointFn` (`0x542810`) vs `region == -1` line fallback (`0x4f4ba0`), wired live via `clusterOwnerUnitsLive`; added `pe32ApplyMovingCasterVelocityLead` (`0x004e327f`) integrated into `pe32SolveBallisticThrowVelocity`; and implemented `OwnerBrainTeardown::reset` (`0x004156b0`, all 8 guards `G01..G08`).
- **`GAP-1K-18` (`0x00592780`, `0x00470500`, `audio/sound_catalog.{hpp,cpp}`, `game/simulation/pe32_doors_traps_ai.{hpp,cpp}`):** Added `audio::pe32ClassifyWizardVoiceStage` (mode-5 player portrait lookup `0x00592bb7` + exact `strcmpi` voice-bank classifier `0x00592c8e`) and `game::pe32PlanBattleWizardDeployment` (`0x00470500` `G04..G08`: mode-4 name override, unassigned army scan, demo duel, PoP cap, 10k-mana stress mode).
- **Verification & scope boundary:** Added regression coverage in `tests/pe32-doors-traps-ai-test.cpp`, `tests/pe32-los-projectile-test.cpp`, `tests/audio-sound-catalog-test.cpp`, and `tests/native-campaign-mission-test.cpp`; verified `scenario-runner-test`, `pure-native-spell-artifact-parity-test` (`27/27`), `native-wizard-spellbook-test`, `native-wizard-wzd-ai-test`, and strict checklist/coverage checks (`live_equivalence` and `live_replacement` remain unpromoted).

## Batch 6B: `SP.075` Tornado Live Headless PE32 Equivalence (`73/73` Active Spells) & Live Regression Fixes (`PE32.micro-diff-batch6b-tornado-20261223`), 2026-12-23

Added deterministic `--compare-fine` live headless Wine `Chaos.exe` (`40209ca7`) vs. pure-native `native-pe32-parity-dump` scenario `celtic1_spell_tornado` (85 ticks, `Wizards/Medieval103.wzd` casting Tornado at `(8, 67, 4)`), aligned `SP.075` Tornado and its underlying `0x0051f270` / `0x004f4900` / `0x004f5230` mechanics to literal `0` divergences (`EXACT_MATCH`, `28/28` SIM PRNG draws, pixel-exact `[fx, fy, fz]`), resolved live PE32 regressions uncovered across the regression sweep on `master` (`75d55aa40`), and ingested immutable SQLite evidence `PE32.micro-diff-batch6b-tornado-20261223`:

- **`SP.075` Tornado exact PE32 parity (`0x0048e8f3`, `0x00492b40`, `0x00492de0`, `0x0051f270`, `0x00521580`, `0x00522a20`, `0x004f4900`, `0x004f5230`):**
  - Fixed `pe32MakeTornadoPushbackInput` (`game/simulation/pe32_los_projectile.cpp`) delta sign to `(vortex - victim)` (`0x00492f09..0x00492f73`) and `maxRangeTiles = 3` (`0x00492f89`), so Tornado pulls outer-cone creatures inward toward the vortex eye rather than pushing outward.
  - Aligned `SPELL_75` delivery & lifecycle (`apps/native-encounter/spell_catalog.cpp`, `spell_catalog_delivery.cpp`, `spell_catalog_advance.cpp`, `spell_catalog_effects.cpp`): exact THROWCAST arrival (`t=11`), single impact SIM PRNG roll (`0x0048e950` on `0x006e1ac8`), 9-tick ceiling-clamped `0x00492b40` spin-up (zero creature effects/PRNG), every-tick `0x00492de0` full vortex covering all living `mode == 0` creatures including wizards (inner eye `octDist < 2` -> `0x00521580` behavior 15 without clobbering `target`; outer cone `octDist <= SPELL[75].Data1` -> `0x0051f270` 16-segment push route at `specialRate73c = 300` + `block722/723` + `0x00522a20(1)` forced-move flag, fallback `MoveTo(vortex)`), and guarded `advanceSecondaryStatusesAndAlignment` against clearing active `block722`/`routeChanged` push moves.
  - Wired exact `0x004f4900` (`nativeRegionalLegal`) into `NativeContext::tickAction`'s post-motion support check (`apps/command-session/native_providers.cpp`) so creatures pushed onto unsupported elevated ledges enter behavior 16 falling, and exact `0x004f5230` (cell-index-seeded local R250 concentric ring search) into `special_flight_actions`'s `adjustedLanding` so landing cells and hard/soft ground fall damage match `Chaos.exe` bit-for-bit.
  - Aligned campaign slot-0 human player sprite resolution (`apps/native-encounter/realm_battle.cpp`) so `Chaos.exe` campaign mode always loads Cornelius's realm sprite (`wizard1.ani` in Celtic) regardless of rival `WizardAnimFile` overrides in `.wzd` test profiles.
- **Live PE32 regressions fixed back to `0` divergences (`EXACT_MATCH`):**
  - `celtic1_spell_pestilence` & `celtic1_spell_guardian` (`apps/native-encounter/wizards_projectiles.cpp`): restored exact `0x00515746..0x005157ec` (`Creature::HasClearShot`) 3D sub-tile range check and `3/5`-range `fineCheck` downgrade to `0x004e289f..0x004e2996` coarse whole-tile terrain LOS for idle/standing ranged actors.
  - `celtic1_spell_guardian` & `celtic1_spell_totem_of_life` (`apps/native-encounter/spell_catalog_effects.cpp`): checked `(cells[topIdx].flags & 0x4000u) != 0u || pe32IsTotemTile(cells[topIdx].kind)` so built totem pillars whose tile ID exceeds `terrain.size()` still elevate `muzzleZ = aim.z + 7` above their own `0x4000` column, and used `max(ex.radius, SPELL[69/70].Duration) << 5` (`0x00491030`/`0x00491432`) instead of `ex.radius << 5` (`3 << 5 = 96`) for `hasQuarterSubLos3D`.
  - `celtic1_spell_storm_lightning` (`apps/native-encounter/spell_catalog_advance.cpp`, `spell_catalog_effects.cpp`): guarded `fireTile` gravity-drop check (`0x00499d75`) with `cells[curIdx].kind == 0u && cells[belowIdx].kind == 0u` so intact surface fire tiles do not drop through `.map` underground voids, and kept synthetic-interval `pulseFireZone` spread rolls on `ctx.s.random` to preserve `c.native.random` lockstep cadence.
- **Verification & scope boundary:** Fresh live headless Wine `Chaos.exe` (`40209ca7`) vs. `native-pe32-parity-dump --compare-fine` verified on rebased `75d55aa40` tree (`10/10 EXACT_MATCH`, `0` divergences across `celtic1_spell_tornado`, `celtic1_spell_pestilence`, `celtic1_spell_guardian`, `celtic1_spell_storm_lightning`, `celtic1_spell_totem_of_life`, `celtic1_spell_totem_of_fear`, `celtic1_spell_lorelei`, `celtic1_spell_terror`, `celtic1_ranged_impact`, `celtic1_ranged_magic_arrow`), `pe32-los-projectile-test`, `pe32-spell-handlers-test`, `pe32-creature-status-fsm-test`, `native-wizard-spellbook-test`, `pure-native-spell-artifact-parity-test` (28/28), `native-wizard-wzd-ai-test`, `native-wizard-encounter-test`, 5/5 focused CTest targets (`native-command-session`, `native-command-behavior-session`, `native-creature-providers`, `native-pe32-spell-handlers`, `native-pe32-los-projectile`), `celtic1_spell_tornado` native determinism (`exact=True`), and `./tools/original-manifest.sh verify` (`2,927/2,927`). Promoted `SP.075` Tornado to `understanding: scoped`, `implementation: scoped`, `comparison: recorded`, `integration: live_equivalence` (reaching **`73/73` active spells**, `73/115` `SP.*`); `replacement: none` remains unpromoted.

## 2026-12-23: Fix Batch B `512 B–1 KB` Spell Effects, Totems & Chain Lightning Parity Bugs (`GAP-512B-01`, `GAP-512B-02`, `GAP-512B-03`, `GAP-512B-06`, plus `GAP-07` Checklist Sync)

Resolved all four `512 B–1 KB` spell/totem/lightning guard-clause divergences in Batch B (reconciled cleanly atop Wave A `406f6089b` which landed `GAP-1K-09` & `GAP-1K-11`), synced `GAP-07` (`88bc07cdf`) in the `>= 2 KB` checklist, and verified all three binary CFG checklists:

- **`GAP-512B-01` (`0x0048a540`, `game/simulation/pe32_spell_handlers.{hpp,cpp}`, `apps/native-encounter/spell_catalog_effects.cpp`):** Fixed `pe32EvaluateFireSpread` to probe `probeCell(origin.x, origin.y, origin.z + 1)` (`zLayer[z+1]`), added `pe32EvaluateFireSpreadLazy` for exact conditional SIM PRNG (`0x006e1ac8`) draws, and wired it live into `pulseFireZone` enabling upward Fire spread.
- **`GAP-512B-02` (`0x004915d0`, `game/simulation/pe32_spell_handlers.{hpp,cpp}`, `apps/native-encounter/spell_catalog_{delivery,advance,cpp}`):** Implemented `pe32CanPlaceTotem` (1×1 `Map::CanPlace` `0x004f4330`, base-cell air -> `z-1` support inspection permitting only the 5 totem base tiles `{0x14d, 0x153, 0x159, 0x160, 0x167}` while rejecting upper slices, and 8-neighbor `dz in [-8..+7]` adjacent totem tile `[0x14d..0x16e]` exclusion), wired it live into `validateTotemPlacementAndClearHazards`, and wrote/cleared real totem tile IDs (`spec.baseTileId + dz`) in `setTotemColumnBlocked` and totem warmup slices.
- **`GAP-512B-03` (`0x00490ed0` & `0x004912d0`, `apps/native-encounter/spell_catalog_{internal.hpp,effects.cpp,cpp}`):** Added shared `0x004e14a0` 3D quarter-sub voxel LOS + Magic Mist helper (`hasQuarterSubLos3D`); fixed `pulseGuardianTotem` (`z+1` ceiling check, no magic-immune filter during targeting, exact `0x4e14a0` LOS, nearest-enemy wrapped metric `max(|dx|,|dy|) + ||dx|-|dy||/2 < 2000`, target-gated cooldown) and `pulseTotemOfLife` (`z+2` ceiling check, wounded-only `health < maximumHealth` before LOS/poison cure, exact `0x4e14a0` LOS, single-target break with round-robin cursor, target-gated cooldown).
- **`GAP-512B-06` (`0x0048f120`, `apps/native-encounter/spell_catalog_terrain_lightning.cpp`):** Fixed `executeChainLightning` to enforce `Creature::CanSeeCreature` (`0x00515270` -> `0x004e14a0` within victim `sightRange << 5`), skip only the currently struck victim (permitting caster bounces), cap visible candidates at 20 (`0x0048f318`), and pick the nearest unvisited candidate by 3D toroidal Euclidean distance `int(hypot(hypot(dx, dy), abs(dz))) < 100`.
- **Checklists & scope boundary:** Updated `pe32-cfg-guard-clause-checklist.md` (`552/139/47`, syncing `GAP-07`) and `pe32-cfg-guard-clause-checklist-512-1k.md` (`1436/398/270`), plus unit & encounter tests (`pe32-spell-handlers-test`, `pure-native-spell-artifact-parity-test` suite #28 `BatchBSpellsTotemsTerrainParity`). Static PE32 recovery and pure-native regression tests only (`live_equivalence` and `live_replacement` remain unpromoted).

## 2026-12-23: Differential Command-Stream Fuzzer & Delta-Minimizer (`tools/fuzz-pe32-micro-diff.py`) + 10 Live PE32 Parity Fixes

Built a PRNG-seeded differential command-stream fuzzer, compound interaction motif suite, and automatic delta-minimizer (`tools/fuzz-pe32-micro-diff.py`, unit-tested by `tests/test-fuzz-pe32-micro-diff.py`) comparing live headless Wine `Chaos.exe` (`40209ca7`, `MnmOracle.dll` v4) against pure-native `native-pe32-parity-dump --micro-diff --compare-fine` across 3 deterministic Celtic Region 1 arenas (`skirmish_mixed`, `spell_combo_lab`, `crowd_ranged_flyer`), independently confirming `GAP-1K-01` (kill-mana bounty) and fixing **10 additional live PE32 simulation parity bugs** surfaced by the fuzzer:

- **Wizard cast admission, range, orientation, and Cure (`apps/native-encounter/wizards.cpp`, `apps/native-encounter/wizards_casting.cpp`):**
  - Replaced `prepare(...)` in `WizardFrame::playerCast` with the exact PE32 hard-incapacitation guard (`0x0057baea` / `0x0057c730`), allowing human wizards to cast while walking (`a.ai.motion != 0`) or wearing self-forms (`a.form != 0`: Scythian Bow, Excalibur, Ornithopter).
  - Guarded `orientAndAnimateWizardCast` with `if (caster.ai.motion) return;` so casting while moving does not overwrite `c.actions.motion[actor].direction` mid-step.
  - Switched `WizardFrame::inRange`, `playerCast` ground range, and `lower.path` ground range under `originalRules` from octagonal `creatureDistance` to exact PE32 3D Euclidean `game::pe32CheckTileRange3D(...).withinRange` (plus unlimited range for Unsummon `SPELL_60`).
  - Allowed `SPELL_41` (Cure) on full-HP living non-undead allies under `originalRules` (`0x0057c730`).
- **Pre-tick-1 idle variant & flying EVT deployment (`apps/native-encounter/campaign_mission_init.cpp`, `apps/native-encounter/campaign_mission.hpp`, `apps/native-encounter/campaign_mission_actions.cpp`):**
  - Passed the exact `0x0050dbe4` pre-tick-1 R250 draw `(draw & 0x7fffffffu) % 6u` into `initializePlayerPreTickIdleAnimation` instead of hardcoding `variant = 0`, aligning Cornelius's initial idle completion tick across arbitrary seeds.
  - Updated `applyDeployment` to pass `canFly` (`types[type].canFly || flag104 != 0`) to `findLegalStandNear` and set `actor.ai.flying = 1` when deployed mid-air (`0x004f5230`).
- **Lightning ignition, Teleport, Fire zone & Straightcast timing (`apps/native-encounter/spell_catalog_terrain_lightning.cpp`, `apps/native-encounter/spell_catalog_delivery.cpp`, `apps/native-encounter/spell_catalog_effects.cpp`):**
  - Allowed `SPELL_72` Lightning (`0x0048dc89`) to ignite dying targets (`victim.ai.active` rather than `living(victim)`).
  - Removed bogus post-teleport `action = 15, cooldown = 10` clobber in `performTeleport` when teleporting mid-move.
  - Restricted `pulseFireZone` (`SPELL_58`) under `originalRules` to exact burning cells (`trailCells`/`aim`, `|dz| <= 1`) instead of `radius = 2`.
  - Used `std::ceil(distFine / speed)` for `STRAIGHTCAST` (`deliveryType == 7`, excluding `86`/`89`) travel ticks in `initCastDeliveryFlight`.
- **Verification & remaining fuzzer findings (`live_equivalence` and `live_replacement` remain unpromoted; pure-native + differential bug-fix milestone only):**
  - Verified bit-exact `--compare-fine` Wine-vs-Native parity on `motif_buff_stack_mid_melee` (75/75 ticks), `motif_subversion_and_illusion_clash` (75/75), `motif_self_form_switch_combat` (75/75), and random seed `fuzz_s205_spell_combo_lab` (45/45), plus `tests/test-fuzz-pe32-micro-diff.py`, `fuzz-pe32-micro-diff.py native-only`, `native-wizard-spellbook-test`, `pure-native-spell-artifact-parity-test`, `native-campaign-mission-test`, `native-chaos-soak-fuzz-test --ticks 200`, `native-wizard-wzd-ai-test`, and `./tools/original-manifest.sh verify` (`2,927/2,927`).
  - Documented remaining open divergences surfaced by the fuzzer for follow-up: `0x004f5230` octant shuffle on `crowd_ranged_flyer` tick-1 Black Dog placement (`[13,61,4]` vs `[15,63,4]`), `SPELL_58` Fire `EffectType 0x2c` blast-wave delay before `EffectType 0x0e` fire tiles (`motif_fire_and_totem_overlap` tick 11), `SPELL_38` Bury throw-arc refund (`fuzz_s201` tick 16), `motif_teleport_while_moving_and_cast` tick-21 visibility/ranged draw count, and `motif_move_cancel_cast_recast` tick-25 Brownie ranged-kite transition.

## 2026-12-23: Stage-2 `1–2 KB` Guard-Clause Parity Wave A (`GAP-1K-08`–`GAP-1K-12`, `GAP-1K-14`)

Resolved six medium/low-priority Stage-2 `1–2 KB` PE32 guard-clause bundles from
[pe32-cfg-guard-clause-checklist-1k-2k.md](../pe32-cfg-guard-clause-checklist-1k-2k.md)
(raising verified arms from `790 [x] / 214 [~] / 74 [ ]` to `841 [x] / 189 [~] / 48 [ ]`):

- **`GAP-1K-08` (`0x004f09e0`, `game/simulation/pe32_doors_traps_ai.{hpp,cpp}`, `apps/native-encounter/realm_battle_mps_terrain.cpp`):** Added exact `pe32SelectWizardStartPos` (occupied skip, per-`argOwner` enemy filter, pass-1 wizard proximity exclusion, pass-2 relaxed retry, guaranteed-100 vs weighted `SIM_RNG % totalWeight` pick) and wired it after `DeployPoP` using the live `mapRng`.
- **`GAP-1K-09` (`0x004eb040`, `game/simulation/pe32_los_projectile.{hpp,cpp}`, `apps/native-encounter/spell_catalog.cpp`):** Added `Pe32BlastEffectCallbacks` (`collapseTotemColumn` on `[0x14d..0x16e]` + `onTileDestroyed` attached totem/Fire teardown) and wired both live in `applyNativeBlastTerrainDamage`.
- **`GAP-1K-10` (`0x00488bd0`, `0x004883f0`, `game/simulation/pe32_los_projectile.{hpp,cpp}`, `apps/native-encounter/spell_catalog_advance.cpp`):** Added `pe32StepVerticalDrop` (27-neighbor `0x5e1780` sweep with slot-0 `(0,0,0)` per `0x488e6d`, caster exclusion, `0x40` relink skip, quarter-Z `0x4e10e0` solidity, `mode == 3` pass-through) and `effectType == 0x23` terrain-destruction continuation on `pe32SweepLinearProjectileSegment`; wired quarter-Z `pe32IsTerrainVoxelSolid` + `0x4000` + caster exclusion into live `stepFallingTerrainCollapse` / `stepFallingWorldObject`.
- **`GAP-1K-11` (`0x0048fdd0`, `0x00492450`, `apps/native-encounter/spell_catalog.cpp`, `apps/native-encounter/spell_catalog_advance.cpp`):** Wired `pe32StepTotemWarmupSlice` live during totem warmup ticks (per-slice creature/item abort, Fire/Blob cancel, slice-1 `kPe32SoundTotemRise` cue); fixed `stepTangleVinePillar` top-of-map Z guard (`0x0049248e`) and `0x31` occupant-below entangle (`0x00492768`).
- **`GAP-1K-12` (`0x004f13f0`, `0x004f5230`, `game/simulation/pe32_los_projectile.{hpp,cpp}`, `apps/native-encounter/spell_catalog{,_delivery}.cpp`):** Added exact `pe32IsFootprintBlocked` (`flags & 0x80` door bypass, OOB Z reject, upper `classification_94 > 0` vs `== 0`) and `pe32FindNearestValidPlacement` (`dz = 0..3` incl `z = 0`, flying/aquatic waterline bypass, downward gravity drop, species-22 fallback exclusion + latch + reachability), wired into Spell `86` and upgraded `findLegalStandNear`.
- **`GAP-1K-14` (`0x00468b10`, `0x004eff00`, `apps/native-encounter/combat_world_artifacts.cpp`, `apps/native-encounter/realm_battle_arena_setup.cpp`):** Implemented `keyUnlock` (`16`/`51`/`52`) adjacent locked-chest unlock + `0x3f3` failure buzzer, Food/Holy Water effect-pool exhaustion buzzers, and QuickBattle `classification_94 == 0x10` solid-tile filtering.
- **Verification & scope boundary:** Added regression coverage in `tests/pe32-doors-traps-ai-test.cpp`, `tests/pe32-los-projectile-test.cpp`, and `tests/pure-native-spell-artifact-parity-test.cpp` (suite #26 `Stage2GuardGaps1k2kWaveAParity`); static PE32 recovery and pure-native regression tests only (`live_equivalence` and `live_replacement` remain unpromoted).

## 2026-12-23: Wire Slice 1A Pure-Native `Effect` Helpers Live (`GAP-07`: `ET 45`, Falling Waterline, `ET 64`, `ET 71`)

Wired all four previously helper-only Slice 1A pure-native `Effect` evaluators from `game/simulation/pe32_spell_handlers.cpp` into live `apps/native-encounter/` and `apps/scene-session/`:

- **`pe32EvaluateExplosion45Tick` (`0x00498897..0x00498a97`, `apps/native-encounter/spell_catalog_advance.cpp`):** Super Fireball (`SPELL_62`/`89`) blast-wave ticks now route creature midpoint height matching + retaliation and active Gooey Blob (`ET 0x1a` / `SPELL_33`) lifetime drain (including the `<= 10` extra `-10` penalty and action-object unlink on destruction) through `pe32EvaluateExplosion45Tick`.
- **`pe32EvaluateFallingEffectWaterlineAndLanding` (`0x00499d75..0x00499e23`, `apps/native-encounter/spell_catalog_advance.cpp`):** Active Fire tiles (`ET 14` / `SPELL_58`) whose supporting terrain disappears step down and extinguish on crossing `< waterLevel`; `stepFallingTerrainCollapse` (`ET 0x17`) and `stepFallingWorldObject` (`ET 0x3d`) route landing dispatch through `pe32EvaluateFallingEffectWaterlineAndLanding`.
- **`pe32EvaluateEffect64CastFailure` (`0x00495aac..0x00495b58`, `apps/native-encounter/spell_catalog_advance.cpp`, `spell_catalog_delivery.cpp`):** Special-summon arrival failures and failed totem-placement refunds now route through `pe32EvaluateEffect64CastFailure`, enforcing valid wizard species `{0, 24, 25, 26}` and `flag5c != 4` free/artifact-cast suppression.
- **`pe32RollEffect71VisualVariant` (`0x004969ee..0x00496a83`, `apps/scene-session/encounter_scene_effects.cpp`):** `EncounterScene::spawnWizardDeathFirework` now selects its Law/Neutral/Chaos firework variant (`0..2` -> `{0x14, 0x15, 0x0d} << 4`) via `pe32RollEffect71VisualVariant`.
- **Verification & scope boundary:** Added live `[S10]` checks to `tests/native-wizard-spellbook-test.cpp`; verified `native-wizard-spellbook-test`, `pure-native-spell-artifact-parity-test`, and `mnm-encounter-scene` compilation. No `comparison`, `live_equivalence`, or `live_replacement` status promotions are claimed here.

## 2026-12-23: Fix Top 7 Stage-2 `1–2 KB` PE32 Guard-Clause Parity Bugs (`GAP-1K-01`–`GAP-1K-07`)

Resolved the top seven concrete live/portable PE32 guard-clause divergences identified in
[pe32-cfg-guard-clause-checklist-1k-2k.md](../pe32-cfg-guard-clause-checklist-1k-2k.md)
(raising verified arms from `758 [x] / 230 [~] / 90 [ ]` to `783 [x] / 219 [~] / 76 [ ]`):

- **`GAP-1K-01` (`0x005076f0`, `apps/native-encounter/combat_damage.cpp`):** Fixed `Combat::health` death mana bounty (`0x00507971`) to pay `ManaGeneration%` of summon cost to the **killer's** living wizard (`source >= 0`) instead of the victim's wizard (keeping `healthReductionPercent` on the victim's wizard), and wired non-illusion wizard-death minion cascade (`0x00507941`, `-100000` HP kills to all remaining living creatures of that army under `originalRules`).
- **`GAP-1K-02` (`0x005159c0`, `game/simulation/pe32_gameplay_rules.{hpp,cpp}`, `apps/native-encounter/combat_ranged.cpp`):** Fixed `pe32ComputeRangedDamage` `/3` LRC penalty (`0x00515cff..0x00515d36`) to test `IsUndead (+0xf8)` (`defenderUndead && !attackerUndead`) instead of `flying`; passed `pe32CreatureRank` for Black Dog (`97`) / Champion of Law (`101`) instant gaze beams (`0x00515d8e`); and added `pe32EvaluateRangedIllusionDisbelief` (`0x00515a0b`/`0x00515b64`) wired into `advanceCreatureProjectiles` (preserving `0x0048b3ee -> 0x00515f70` `SPELL_102` live equivalence).
- **`GAP-1K-03` (`0x00520100`, `apps/native-encounter/spell_catalog_delivery.cpp`):** Fixed `performCreatureExplosion` under `originalRules` to enforce exact species `27` (`0x1b`) exclusion (`0x0052012a`), remove the exploded victim without leaving a corpse (`0x0052018c`), and damage nearby allies (`affectAllies = true`, `0x005202b7`).
- **`GAP-1K-04` (`0x0051f5e0`, `reconstruction/rendering/actor_ownership.hpp`):** Fixed `actor_lifecycle::cleanup` (`0x0051f715`) to resolve the engaged **target** creature (`[actor+0x64c]` for action `10`, `[actor+0x6a8]` for action `20`) and invoke `0x50eb60(0)` on the target rather than `actor`.
- **`GAP-1K-05` (`0x004908a0`, `apps/native-encounter/spell_catalog_effects.cpp`):** Fixed `pulseTotemOfFear` to skip Levitating (`status819 != 0`, `0x00490aa2`) instead of moving (`ai.motion`) units, admitted wizards in `pulseTotemOfFear`/`pulseLoreleiTotem` (`0x004909bb`), and aligned `pulseLoreleiTotem` radius to `SPELL[92].Data1` (`0x004909a4`) under `originalRules`.
- **`GAP-1K-06` (`0x0044b260`, `0x0045cb40`, `0x0044fbb0`, `game/simulation/pe32_spell_ai_scoring.cpp`, `apps/native-encounter/strategic_ai_wizard_tactics.cpp`):** Fixed Subversion solo-caster empty-allies factor sign (`-59` instead of `+59`, `0x0044b75f`), fixed Blood Lust `secondaryRemainingRatio` to read Haste (`status778`) instead of Excalibur (`status821`) with duration scaling (`0x0045cd19`), and removed the `combatAlly` restriction on Excalibur (`83`) so wizards are eligible targets live (`0x0044fd8c`).
- **`GAP-1K-07` (`0x0057c730`, `apps/native-encounter/wizards_casting.cpp`):** Fixed the 9-spell `+0x7c` refusal (`0x0057cc73`) to reject any allied creature (not just wizards) and added same-owner Subversion (`54`) refusal (`0x0057cbf6 -> 0x0057cc34`).
- **Verification & scope boundary:** Added regression coverage in `tests/pe32-gameplay-rules-test.cpp`, `tests/pe32-doors-traps-ai-test.cpp`, and `tests/pure-native-spell-artifact-parity-test.cpp` (suite #24 `Stage2GuardGaps1k2kParity`); static PE32 recovery and pure-native regression tests only (`live_equivalence` and `live_replacement` remain unpromoted).

## 2026-12-23: ASan + UBSan Sweep (`apps/native-encounter`, `apps/scene-session`, `apps/qt-shell`) & Cold-Reload / Motion / Shared-Search Bug Fixes

Executed a full Clang 22 AddressSanitizer + UndefinedBehaviorSanitizer (`-fsanitize=address,undefined -fno-sanitize-recover=all`) sweep across the native simulation, encounter, scene-session, campaign auditor, and Qt campaign harnesses (zero ASan memory errors observed), verified `realm-battle-scene-test` (including Storm Lightning line 511 already passing on `master`), and resolved real UBSan, cold-reload determinism, motion-completion, Teleport/Disenchant, and shared route-search bugs plus 4 stale test assertions uncovered during the sweep:

- **UBSan fixes (`game/simulation/pe32_los_projectile.cpp`, `game/simulation/pe32_spell_ai_scoring.cpp`):**
  - Replaced signed left shifts of negative deltas (`<< 5`, `<< 4`) in `pe32CheckTileRange3D`, `pe32IsWithinSubTileRange3D`, and `pe32AiWithinTileDistance3D` with exact `* 32` / `* 16` arithmetic.
  - Guarded `double vSqF = num / curv` in `pe32SolveBallisticThrowVelocity` (`std::isfinite`, `vSqF > -1.0`, `vSqF < speedSq`) before `static_cast<std::int32_t>(vSqF)`, fixing cross-arch float-to-`int32_t` UB overflows (`4.97e+09`, `1.33e+10`).
- **Cold-reload determinism & checkpoint fixes (`apps/command-session/codec.cpp`, `apps/command-session/native_state.hpp`, `apps/command-session/native_wizard_state.cpp`, `apps/native-encounter/combat.{cpp,hpp}`, `apps/native-encounter/combat_world_artifacts.cpp`):**
  - Added backward-compatible CMD1 v34 serialization for `NativeProviderState::mapObservationIntel` (emitted only when non-default so v1..v33 wire bytes stay unchanged).
  - Persisted in-flight `ActiveArtifactPickup` state via an optional backward-compatible `"PKUP"` trailer in `Continuation::backend` (`MNMECB01`/`MNMECB02`) so mid-pickup cold reloads still deliver artifacts/food/teleports deterministically.
  - Permitted scripted `maximumMana` growth up to `0x7fffffu` during `validateNativeWizardConfiguration` cold-resume validation (and added per-field mismatch diagnostics) so campaign `manaBoost` checkpoints reload cleanly.
- **Motion-action, Teleport, Disenchant & shared route-search crash fixes (`apps/command-session/native_providers.cpp`, `apps/command-session/native_owner_source_lifecycle.cpp`, `apps/native-encounter/spell_catalog_delivery.cpp`, `apps/native-encounter/spell_catalog_terrain_lightning.cpp`):**
  - Fixed `owned segment route cursor/count` crash in `NativeContext::tickAction` when `tickMotionAction` finishes a final segment (`!a.ai.motion && seg.cursor >= seg.count`) and a post-segment callback (such as `idleBehavior` popping a queued `kind == 3` attack order for an already-dead target) returns without leaving action `2`.
  - Guarded `recycleNativeWorldSummonSlot` (`native_owner_source_lifecycle.cpp`) with `if (slot != 0u)` so it cannot wipe the CMD1 v5+ world-wide shared A* route search at `c.native.search[0]` (complementing the `combat_damage.cpp` fix on `master`).
  - Cleared stale motion segment/action state in `performTeleport` (`spell_catalog_delivery.cpp`) and synced `exec.actionCallback` / `c.bindings[slot]` when Disenchant clears Freeze (`spell_catalog_terrain_lightning.cpp`).
- **Stale test/probe updates (`apps/qt-shell/campaign_parity_auditor.cpp`, `tests/encounter-hud-test.cpp`, `tests/pure-native-effectani-sprites-test.cpp`, `tests/pure-native-campaign-test.cpp`):**
  - Updated `LIFECYCLE_LUCIFER_ARM` probe for `SPELL_79`'s 19-tick `EffectType 0x49` warmup; updated `encounter-hud-test` for FOW tick-0 enemy filtering, `RealmBattleRequest::realm` (`"Celtic/Forest"`), and 64 ticks for all 4 PE32 Meat bites; retired lingering `[4/6]` showcase effects before `[5/6]` Fireball in `pure-native-effectani-sprites-test`; removed stale `observedInterfaceCommands` assertion in `pure-native-campaign-test` (transient `dispatchInterfaceCommand` contract).
- **Verification & scope boundary (`live_equivalence` and `live_replacement` remain unpromoted; pure-native ASan/UBSan + determinism sweep only):**
  - Passed under full ASan+UBSan: `native-chaos-soak-fuzz-test --ticks 600` (all 4 arms, 1,400 ticks, 56 rolling cold reloads byte-exact), `native-campaign-all-regions-endurance-test --ticks 40` (`37/37` missions), `realm-battle-scene-test`, `all-regions-scene-sweep-test` (`37/37`), `encounter-hud-test`, `pure-native-effectani-sprites-test`, `pure-native-campaign-test`, `pure-native-campaign-auditor` (all 6 modes, `fails=0 warns=0`), `mnm-native --native-campaign --silent-audio --smoke-test`, 16 PE32/command-session unit suites, and the full encounter regression matrix, plus post-merge RelWithDebInfo verification against `master`.

## Batch 6A: Creature & Weapon Ranged/Special Spells (`SP.095`–`SP.099`, `SP.101`, `SP.102`) Live Headless PE32 Equivalence (`PE32.micro-diff-batch6a-creature-spells-20261223`), 2026-12-23

Added 7 deterministic `--compare-fine` live headless Wine `Chaos.exe` (`40209ca7`) vs. pure-native `native-pe32-parity-dump` micro-diff scenarios in `tools/verify-pe32-micro-diff.py` covering all remaining active creature & weapon ranged/special spells (`SP.095` Spear / Centaur, `SP.096` Quill / Manticore, `SP.097` Hypnotic Gaze / Black Dog, `SP.098` Magic Arrow / Scythian Bow turret, `SP.099` Fire Attack / Dragon, `SP.101` Champion of Law Paralysis Ray, and `SP.102` Champion of Chaos Pestilence Bolt), fixed all live PE32 divergences to literal `0` divergences across 7/7 Batch 6A + 3/3 regression scenarios (`10/10 EXACT_MATCH`, pixel-exact `[fx, fy, fz]` and PRNG parity), and ingested immutable SQLite evidence `PE32.micro-diff-batch6a-creature-spells-20261223`:

- **Binary-verified active creature spells (`0x00503456` / `0x0048ead0`):** Confirmed `SP.101` (`0x65`, labeled `"Unused"` in `spells.cfg`) is Champion of Law's active `EffectType 0x22` instant paralysis beam (`0x0048e5ca -> 0x00515e49`, `BeginStun(rolledLrc / target.MagicResist, mode=2)`), `SP.102` (`0x66`, labeled `"Unused"` in `spells.cfg`) is Champion of Chaos's active `INDIRECTTHROW` (`EffectType 5`) pestilence bolt (`0x0048b3ee -> 0x00515f70`, sets `status114` / `nextTick = now + 50` with zero HP damage or PRNG roll), and **`SP.100` Bolt Lightning (`0x64`)** is an unimplemented stub (`0x0048ead0[100] = 40 -> 0x0048ea10` `default: ret`, unassigned to any creature in `0x00503456`). `SP.100` remains honestly unpromoted (`integration: none`, `replacement: none`).
- **Native PE32 parity fixes:**
  - Fixed `rangedStyle(a.ai.type)` bug in `apps/command-session/native_providers.cpp` and `reconstruction/creature-ai/command_behaviors_owned.cpp` (previously passed `a.ai.kind`, always `1`, forcing every ranged creature into kite style `2`).
  - Wired `speciesRangedSpell` (`apps/native-encounter/species.cpp`), `pe32CreatureProjectileEffectType` / `pe32DefaultCreatureProjectileRangeTiles` (`game/simulation/pe32_los_projectile.hpp`), and `apps/command-session/codec.cpp` (`<= 102`) for `SP.101` and `SP.102`.
  - Deferred `SP.097` / `SP.101` instant `EffectType 0x22` beams to `advanceCreatureProjectiles()` (`EffectManager::Update` order), added exact `SP.102` Pestilence Bolt hit and `SP.099` Dragon Fire Attack `igniteOnFire = false` (`combat_damage.cpp`, `combat_ranged.cpp`), and matched `SP.098` Scythian Bow turret launch (`EffectType 0x1e` 29-tick equip warmup, `EffectType 0x33` 31-tick draw animation, turret origin `z+64` ballistic LOS check, flat `SPELL[98].Damage = 10` hit with zero LRC PRNG roll).
- **Verification & scope boundary:** Fresh live headless Wine `Chaos.exe` (`40209ca7`) vs. `native-pe32-parity-dump --compare-fine` (`10/10 EXACT_MATCH`, `0` divergences), `native-wizard-spellbook-test`, `pure-native-spell-artifact-parity-test` (22/22), `native-wizard-wzd-ai-test`, `native-wizard-encounter-test`, 5/5 focused CTest suites (`native-command-session`, `native-command-behavior-session`, `native-creature-providers`, `native-pe32-spell-handlers`, `native-pe32-los-projectile`), `tests/test-pe32-micro-diff.py`, and `./tools/original-manifest.sh verify` (`2,927/2,927`). Promoted `SP.095`, `SP.096`, `SP.097`, `SP.098`, `SP.099`, `SP.101`, `SP.102` to `comparison: recorded`, `integration: live_equivalence`; `replacement: none` remains unpromoted.

## Stage-1 Deferred Live-Encounter Wiring (`0x0057b710`, `0x0057c730`, `0x004e1db0`, `0x004906f0`, `0x0048fdd0`, `0x0050e7a0`/`0x0050f090`/`0x00570a90`/`0x00570bd0`, `0x00443a06`, `0x00440b01`), 2026-12-23

Wired the remaining deferred live-encounter items identified in
[pe32-stage1-remaining-switches-1d-1g.md](../pe32-stage1-remaining-switches-1d-1g.md):

- **Cast admission & throw-arc validation (`apps/command-session/native_wizard_state.hpp`, `apps/native-encounter/wizards_projectiles.cpp`, `apps/native-encounter/wizards_casting.cpp`):**
  - Cataloged Spells `101` (`enemyDebuff`) and `102` (`projectile`, `INDIRECTTHROW` delivery `6u`) in `classifyWizardSpell` / `pe32SpellCastDeliveryType`; aligned `LOF_PARTICLE` (`{60, 78, 83, 84, 85}`) self-cast delivery to Effect `30` (`0x0057c0da`).
  - Exposed `hasClearBallisticThrowArc` (reusing `makeProjectileVoxelProbe` + `game::pe32SolveBallisticThrowVelocity`) and wired it into `lower.path` under `originalRules` for all `0x0057b710` throw-arc spells, plus `0x0057c730` guards (Unsummon `60` unlimited range + same-owner, Lucifer's Farewell `79` same-owner, blocked-allied-wizard rejection for `{41, 42, 74, 78, 79, 82..85}`).
- **Live totem placement validation & Fire/Blob cancellation (`apps/native-encounter/spell_catalog_delivery.cpp`, `apps/native-encounter/spell_catalog_advance.cpp`):**
  - Wired `validateTotemPlacementAndClearHazards` (`0x004906f0` headroom `6`/`7`/`8`, `[0x14d..0x16e]` stacking, creature/z=0 guards with `ManaCost << 8` refund on failure; `0x0048fdd0` cancels overlapping Fire `58` / Gooey Blob `33` on valid placement) into both `castDelivery` landing and direct placement paths.
- **Live action & wizard-voice audio cue routing (`apps/native-encounter/encounter.hpp`, `apps/native-encounter/combat.cpp`, `apps/qt-shell/pure_native_battle_audio*.{hpp,cpp}`):**
  - Added `SimulationCueKind::actionAudio = 7`, routed `f.callbacks.effect` (`0x0050e7a0`/`0x005170e0`/`0x0050f090`: `419/279/1/125/252/198/54/192/515`) and `f.callbacks.cue(interaction)` (`0x00570a90` species taunts incl. Wraith `350` & Champion of Chaos dual `391+398`) into `PureNativeBattleAudio`, and wired `0x00570bd0` wizard voice-stage death SFX (`495/496/497/1102/1202` across wizard species `{0, 24, 25, 26}`).
- **Live Gooey Blob & Goal-5 interaction tactics (`apps/native-encounter/strategic_ai_wizard_offense.cpp`, `apps/native-encounter/campaign_mission_actions.cpp`):**
  - Wired `task.radius` corridor comparison, `pe32AiCasterWillEnterEffect` (`0x00414cc0`), split `ET 0x19` (`<= r`) vs `ET 0x1a` (`<= 1`) overlap checks, and `blobOccupant` actor-targeted stand search in `evaluateSpatialEntanglingSpells` (`0x00443a06`), plus `MESSAGE`/`EFFECT_3E` (`EffectType 0x3e`) interaction destination resolution in `campaign_mission_actions.cpp` (`0x00440b01`).
- **Scope boundary:** Static PE32 recovery and pure-native encounter/audio regression tests only; live original-vs-native equivalence and live replacement remain separate unpromoted milestones.

## 2026-12-23: Backfill & Full-Body Anchor Verification for Batch R2 `100-249 B` Combat & Spell Helpers (14 Functions, 2,235 B)

- **Register backfill (`research/runtime/coverage/subsystems/CB.json`, `SP.json`):** Accounted for all **14** Batch R2 `100-249 B` creature order, mana-pool, inventory, melee-engagement, species-init, EffectType 58, observer mana-ETA, named-entity tracker, and projectile-launch helpers (**2,235 B** exact body bytes) across two provisional `recovered` behaviors (`understanding: scoped`, `implementation: partial`, `comparison: none`, `integration: none`, `replacement: none`):
  - `CB.pe32-creature-orders-mana-inventory-100b` (**9 functions, 1,437 B**): `0x00507c20` (`Creature::SetMaxManaAndFillPerOwnerPools`, 100 B), `0x00509ad0` (`Creature::UseInventorySlot`, 133 B), `0x0050af10` (`Creature::IssueAttackCreatureOrder`, 143 B), `0x0050cc10` (`Creature::IssueAttackCoordOrder`, 179 B), `0x00517820` (`Creature::ReleaseMeleeEngagementSlot`, 155 B), `0x0051d570` (`Creature::UseFirstHealingPotionSlot19`, 239 B), `0x00522250` (`Creature::InitStatsFromSpeciesTable`, 226 B), `0x005240b0` (`OrderSnapshot::ConstructWrapped`, 113 B), `0x0052d110` (`CombatEventRecord::CopyWithWrappedCoords`, 149 B).
  - `SP.pe32-spell-mana-special-and-projectile-helpers-100b` (**5 functions, 798 B**): `0x005141e0` (`Creature::TriggerDeathOrSpecialEffect58`, 205 B), `0x0051e6c0` (`Creature::EstimateTicksToSpellManaForObserver`, 200 B), `0x0056c650` (`NamedEntityTracker::OnCreatureDeathOrDespawn`, 163 B), `0x0056cfe0` (`NamedEntityTracker::FindByName`, 108 B), `0x00574390` (`Projectile::BeginLaunchTrajectory`, 122 B).
- **Verification & scope boundary (`live_equivalence` and `live_replacement` remain unpromoted; static PE32 full-body byte-anchor & reference-model verification only):**
  - Added `tools/verify-pe32-combat-spell-100b-helpers.py` (`14/14` full-body byte anchors verified across all `2,235 B` of `nocd-40209ca7`) and `tests/test-pe32-combat-spell-100b-helpers.py` (reference-model + binary-anchor unit suite).

## Stage-1 Remaining Hardware Switch Audit (Slices 1D–1G) & Gameplay/Audio Parity Fixes (`0x00516800`, `0x0051d7b0`, `0x0048fdd0`, `0x004906f0`, `0x0040eed0`, `0x00570a90`), 2026-12-23

Audited all **30** remaining genuine gameplay, audio, and regional-navigation
hardware switches across Slices 1D–1G in
[pe32-stage1-remaining-switches-1d-1g.md](../pe32-stage1-remaining-switches-1d-1g.md),
verified all core gameplay switch dispatch tables closed on `master` (including
`creature-autonomous-substates` `0x0051c5d4`), and implemented
6 concrete parity fixes:

- **Slice 1D Taunt FSM (`0x00516800`, `game/simulation/pe32_gameplay_rules.{hpp,cpp}`, `tests/pe32-gameplay-rules-test.cpp`):**
  Added exact 27-species filter `pe32AiCanSpeciesTaunt` (`0x005168c5`, excluding
  wizards `{0,24..26}`, Bat `15`, Crocodile `17`, Spying Eye `22`), 11% upfront
  gate `pe32AiRollTauntGate` (`<= 10`), and exact candidate maximization score
  `pe32AiTauntCandidateScore` (`4 * tauntVal + (prng % 50) > -1`), fixing the
  inverted `roll < 4 * tauntVal` bug in `pe32AiShouldTaunt`.
- **Slice 1D Autonomous pickup reachability (`0x0051d7b0`, `apps/native-encounter/combat.cpp`):**
  Wired `NativeCreatureGeometry::line(a, from, to)` (`0x004f4ba0`) into
  `f.autonomy.geometry.objectReachable` so creatures no longer target food or
  mana pickups across impassable walls.
- **Slice 1E Totem placement validator & warmup pillar growth (`0x004906f0` / `0x0048fdd0`, `game/simulation/pe32_spell_handlers.{hpp,cpp}`, `apps/native-encounter/spell_catalog*.cpp`, `tests/pe32-spell-handlers-test.cpp`):**
  Added `pe32TotemPillarSpec`, `pe32ValidateTotemPlacement` (headroom `6`/`7`/`8`,
  existing `[0x14d..0x16e]` stacking decrement, creature/z=0 guards), and
  `pe32StepTotemWarmupSlice` (base tiles `0x14d..0x167`, heights `6`/`7`, sound
  `0x2d7` at slice 1, Fire/Blob cancel, creature/item disruption abort), and
  wired exact per-spell pillar heights (`6` for `69/91`, `7` for `65/70/92`)
  into `setTotemColumnBlocked`.
- **Slice 1F Species taunt SFX (`0x00570a90`, `audio/sound_catalog.{hpp,cpp}`, `tests/audio-sound-catalog-test.cpp`):**
  Added `pe32SpeciesTauntSoundIds` covering all 23 cases (`0x00570b74`),
  including Wraith (`13 -> 350`), dual Champion of Chaos (`23 -> {391, 398}`),
  and explicit silent species `{3, 5, 11, 12, 15, 16, 17, 22}`.
- **Slice 1G Kind 13 weight gate (`0x0040eed0`, `apps/native-encounter/strategic_ai_candidates.cpp`):**
  Gated Kind 13 `evaluateTotemOfLife` on `ctx.pFood > 0` (`[wizard+0x952] != 0`).
- **Scope boundary:** Static PE32 disassembly recovery and pure-native unit/encounter
  tests only; live original-vs-native equivalence and live replacement remain
  separate unpromoted milestones.



## Stage-1 Switch-Arm Audit Slice 1A (`EffectType 0..88`) & Parity Fixes (`ET 42`, `ET 45`, `ET 57`, `0x00499d75`, `ET 64`, `ET 10`/`ET 71`) (`game/simulation/pe32_spell_handlers.{hpp,cpp}`, `apps/native-encounter/spell_catalog_effects.cpp`, `tests/{pe32-spell-handlers-test.cpp,pure-native-spell-artifact-parity-test.cpp}`, `research/runtime/pe32-slice1a-effect-types-0-88.md`), 2026-12-23

Audited all **89** `EffectType` (`0..88`) switch arms across `0x00494ab0`
(Setup, `0x00496f04`), `0x004970e0` (Tick, `0x00499e24`), `0x00493f20` (Init,
`0x004943bc`), and all 5 sub-switches (`0x00497068`, `0x00499f88`,
`0x00499fc8`, `0x0049a008`, `0x0049a028`) in
[pe32-slice1a-effect-types-0-88.md](../pe32-slice1a-effect-types-0-88.md),
expanded `CAST.secondary-type3` in `register.json` to map all 89 tick entries
(`0..88`) statically, and implemented 6 pure-native parity contracts (Section 10
of `pe32_spell_handlers.{hpp,cpp}`):

- **`ET 42 (0x2a)` Totem of Life poison-cure roll (`0x00498b73..0x00498be7`):**
  Added `pe32EvaluateTotemOfLifePoisonCure` and wired it into `pulseTotemOfLife`
  (`apps/native-encounter/spell_catalog_effects.cpp`) under `originalRules` so
  Totem of Life only draws SIM PRNG (`0x006e1ac8`) when `status114 > 0`, cures
  strictly when `roll > floor(100 * SPELL[65].Strength / (Strength + MR))`, and
  never clears non-poison `status8d5`.
- **`ET 45 (0x2d)` 3-mode explosion (`0x0049871a..0x00498a97`):** Added
  `kPe32Blast3DNeighborOffsets` (`0x005e178c..0x005e18c4`),
  `pe32Blast3DNeighborhoodCells`, `pe32Explosion45Mode0CreatureHeightMatches`,
  `pe32EvaluateExplosion45GooeyBlobDrain` (extra `-10` penalty when `<= 10`),
  and `pe32EvaluateExplosion45Tick`.
- **`ET 57 (0x39)` thrown artifact (`0x00499082..0x00499320`), shared waterline/landing (`0x00499d75..0x00499e23`), `ET 64 (0x40)` failure refund (`0x00495aac..0x00495b58`), and `ET 10`/`ET 71` SIM PRNG setup rolls (`0x00494fd9`, `0x004969ee`):** Added pure-native PE32 evaluators and unit tests in `tests/pe32-spell-handlers-test.cpp` plus live encounter Totem of Life regression suite #19 in `tests/pure-native-spell-artifact-parity-test.cpp`.
- **Verification & scope boundary:** Static PE32 disassembly + pure-native unit
  and encounter parity tests only (`pe32-spell-handlers-test`,
  `native-wizard-spellbook-test`, `pure-native-spell-artifact-parity-test`
  19/19); `live_equivalence` and `live_replacement` remain unpromoted.

## Batch 6 `< 100 B` PE32 Multiplayer Lockstep, NetClient Opcodes `0x1a`/`0x1b` & AI Cast-or-MP Dispatcher (9 functions, 339 B), 2026-12-23

Backfilled, full-body `.text` byte-anchor verified (`9/9` functions, `339/339 B`
in `tools/verify-pe32-mp-lockstep-lt100b-helpers.py` +
`tests/test-pe32-mp-lockstep-lt100b-helpers.py`), added pure-native C++17
helpers in `game/simulation/pe32_lockstep.{hpp,cpp}` (tested in
`tests/pe32-lockstep-test.cpp`), updated `research/runtime/pe32-multiplayer-lockstep.md`
(Section 5), and registered across 2 provisional `recovered` behaviors in
`MP.json`:

- **`MP.pe32-ai-cast-dispatch-and-packet-packer-lt100b` (2 functions, 159 B):**
  `0x0057c6e0` (75 B, 45 AI callers: signed `ds:0x6e1f0c <= 1` direct local
  `0x0057b710` vs `> 1` opcode `0x04` len `0x21` enqueue on `g_netClient`) and
  `0x00533fa0` (84 B, exact inverse of `0x00534000`: packs 12-dword
  `CastDescriptor` into `+0x0c..+0x20`, 21 B payload with `+0x1b` pad untouched
  and word 9 unread).
- **`MP.pe32-lockstep-headers-pause-resume-and-flags-lt100b` (7 functions, 180 B):**
  `0x0046ee20` (writes `ds:0x5d9e3c` and enqueues opcode `0x1a` len `0x0c`),
  `0x0046ee60` (enqueues opcode `0x1b` len `0x0c`), `0x00472960` (sets
  `byte [world+0x1031c] = 1` on host migration), `0x00473850` / `0x00473870`
  (opcode `0x1b` len `0x0c` void initializer and `this`-returning ctor),
  `0x005396d0` (opcode `0x00` len `0x10` header initializer), and `0x0053a160`
  (decrements `dword [0x006903b8+0x1c]` pending lobby wizard sync counter).
- **Scope boundary:** Static PE32 byte-anchor recovery and pure-native unit
  tests only (`live_equivalence` and `live_replacement` remain unpromoted).

## Batch 5 PE32 Live Spell Parity — 9 Remaining Playable Wizard Spells (`PE32.micro-diff-batch5-spells-20261223`, 16/16 `--compare-fine` `EXACT_MATCH`), 2026-12-23

Added 9 deterministic `--compare-fine` live Wine `Chaos.exe` (`40209ca7`) vs.
pure-native `native-pe32-parity-dump` scenarios in `tools/verify-pe32-micro-diff.py`
covering the remaining playable wizard spells, fixed all live PE32 divergences
across `apps/native-encounter/` and `apps/command-session/`, and verified
literal **`0` divergences (`16/16 EXACT_MATCH`, including 7 regression scenarios)**
on the combined `4a2694b65` / `38c1ed9f0` tree. Promoted 9 `SP.*` behaviors to
`comparison: recorded`, `integration: live_equivalence` (keeping
`replacement: none`):

- **`SP.034` Meteor Shower (`celtic1_spell_meteor_shower`, 50 ticks, 69/66 PRNG, `0` divs):**
  Switched Meteor Shower targeting/strike draws to world PRNG `c.native.random`
  (`0x006e1ac8`) and matched vertical sky-column strike targeting (`radius = 0`).
- **`SP.035` Tangle Vine (`celtic1_spell_tangle_vine`, 50 ticks, 62/62 PRNG, `0` divs):**
  Implemented exact `0x0048e49b -> EffectType 0x38 -> 0x00492450` vertical vine
  pillar growth (`z + 0..5`) on 2-tick cadence with `distFine/20 + 1` arrival,
  world PRNG `0x00492511`/`0x0049254e`/`0x0049257a` draws, terrain cell morphing
  (`0x75..0x89`), and perpendicular wing spawning (`0x00492360`/`0x00492890`,
  `chainLen - 2`).
- **`SP.062` Super Fireball (`celtic1_spell_super_fireball`, 40 ticks, 9/9 PRNG, `0` divs) & `SP.089` Super Fireball straightcast (`celtic1_spell_super_fireball_straight`, 45 ticks, 10/8 PRNG, `0` divs):**
  Added `LOF_THROWCAST` (`case 62 -> 6`) and `LOF_STRAIGHTCAST` (`case 89 -> 7`)
  in `pe32SpellCastDeliveryType`, matched straightcast arrival (`travelTicks - 1`),
  and implemented exact `0x0049f6e0 -> 0x004a02e0 -> 0x0049893a` 19×19×19
  `propagateNativeBlastWave` (`hitElapsed = (pe32CreatureDistance3D(0, {|rx|,|ry|,|rz|/2})/2 + 1) + 9`,
  targeting `(x, y, z + (height >> 1))` from the pre-target impact voxel).
- **`SP.070` Guardian (`celtic1_spell_guardian`, 50 ticks, 11/11 PRNG, `0` divs):**
  Matched exact `0x00519619..0x0051966e` 3D fine distance `<= SPELL[70].Data1 * 32`
  in `threatReachesActor` (without ray-casting into the totem's own solid voxel)
  and set `a.ai.flag815 = 1` on hit (`0x004970e0`).
- **`SP.076` Terror (`celtic1_spell_terror`, 45 ticks, 11/9 PRNG, `0` divs):**
  Matched `warmupTicks = 15`, world PRNG `c.native.random`, `0x00522970`
  `pe32ApplyTimedForcedMove` gating (Spying Eye immunity + `blockDE3` +
  `block963` + `readiness6ac`), and exact `0x0048e800` flee goal preserving
  `a.ai.target`.
- **`SP.080` Levitate (`celtic1_spell_levitate`, 45 ticks, 10/8 PRNG, `0` divs, pixel-exact `[224,2144,65->75->80->91->96]`):**
  Wired `SPELL[84].Data1` (`400`, exact `0x006c007d`) as `defaultScalar`, zeroed
  `type_3c` for non-flyers, added pre-creature Levitate warmup in
  `WizardFrame::runPreCreature()` (`warmupTicks = 14`, tick-6 `commands.reset`,
  pre-creature `ActivateLevitate` at tick 19), preserved `flag104` while
  `status819 > 0`, and suppressed idle gestures while levitating (`status819 > 0`).
- **`SP.088` Storm Lightning (`celtic1_spell_storm_lightning`, 50 ticks, 125/121 PRNG, `0` divs):**
  Matched `0x0048dde1` slot-0/slot-1 pool allocation order (cloud moves to next
  free slot so Bolt #1 allocates slot 0), 6-tick descent, ground-bolt column
  strikes + `1 + ((rand & 0x7fffffff) % 100)` ignition roll, and
  `validateAndDropFireAnchor` terrain fire morphing.
- **`SP.092` Lorelei (`celtic1_spell_lorelei`, 50 ticks, 10/10 PRNG, `0` divs):**
  Matched `pulseInterval = 24`, `0x005229d0` `pe32ApplyFlaggedForcedMove` gating
  (`block962`/`blockDE3`/`readiness6ac`), and direct `commands.move(a, ex.aim)`
  pull.
- **Honestly unpromoted boundaries:**
  - `SP.075` Tornado remains unpromoted (`integration: none`): live Wine
    observation confirms it invokes specialized creature behaviors 15/16 and
    actions 23/24 (vortex capture lift + `0x0052199e`/`0x005219de` ballistic
    fling + airborne suction on wizards), deferred to dedicated behavior 15/16
    reconstruction.
  - `SP.090` Creature Explode remains unpromoted (`implementation: none`,
    `integration: none`): confirmed unimplemented in `Chaos.exe` (`40209ca7`,
    `0x0048b0f0` hits `default: ret` at `0x0048ea10`, `NoRequired = 0` in
    `spells.cfg`).
- **Verification:** Live headless Wine `--compare-fine` (`16/16 EXACT_MATCH`,
  `PE32.micro-diff-batch5-spells-20261223`), `native-wizard-spellbook-test`,
  `pure-native-spell-artifact-parity-test` (19/19), `native-wizard-wzd-ai-test`,
  `native-wizard-encounter-test` (`379,171` checks), `pe32-spell-handlers-test`,
  `test-pe32-micro-diff.py`, and `./tools/original-manifest.sh verify`
  (`2,927/2,927`).

## Batch 7 `< 100 B` PE32 WizardPool 80-Slot Scans, Voice↔Species Switches, WorldObjQueue & MItems/BattleSetup Helpers (22 functions, 912 B), 2026-12-23

Backfilled, full-body `.text` byte-anchor verified (`22/22` functions, `912/912 B`
plus jump tables `@0x00505b6c`/`@0x00505bc8` and `"cfg\\MItems.cfg"` `@0x005da3ac`
in `tools/verify-pe32-wizardpool-campaign-lt100b-helpers.py` +
`tests/test-pe32-wizardpool-campaign-lt100b-helpers.py`), added pure-native C++17
helpers in `game/simulation/pe32_progression_rules.{hpp,cpp}` (tested in
`tests/pe32-progression-rules-test.cpp`), and registered across 4 provisional
`recovered` behaviors in `GP.json` and `CP.json`:

- **`GP.pe32-wizard-voice-species-and-items-lt100b` (5 functions, 221 B):**
  `0x00505b40` / `0x00505b80` (voice `{0,1,2,3}` ↔ species `{0,24,25,26}` 4-way
  switches), `0x00509bc0` (base-spell count reset), `0x00590bd0` (25-slot
  deduplicated `AddKnownItem`), and `0x005925c0` (`+0x926` byte-sequence forwarder).
- **`CP.pe32-wizard-pool-80slot-scans-lt100b` (7 functions, 369 B):**
  `0x00593ba0` (first free slot in `0..79`), `0x00593be0` (80-slot reset),
  `0x00593ff0` (`flag08 == 0` name lookup), `0x00594050` (unconditional name
  lookup), `0x00594200` / `0x00594230` (`+0x38` active/flag08 counters), and
  `0x00594260` (active `+0x88` ID lookup), all at stride `0x93a` (`2,362 B`).
- **`GP.pe32-world-obj-queue-32x16-lt100b` (4 functions, 155 B):**
  `0x004c1d40` (`0x200` B ctor), `0x004c1d70` (clear), `0x004c1d80` (peek first
  16-byte entry + cursor=1), and `0x004c1e10` (bounded 32-entry push).
- **`CP.pe32-battle-setup-mitems-and-campaign-lt100b` (6 functions, 167 B):**
  `0x004a9ca0` (`BattleSetup` `+0x65` setter), `0x004bc7a0` (int32 array cursor
  iterator), `0x004c3600` (`0x136`-dword + `+0x578` campaign progress zero-init),
  `0x00553a30` (`ret 0xc` no-op), `0x005755d0` (63 talisman + 25 known-item `-1`
  reset + 3 alignment count zero), and `0x00578c90` (`cfg\MItems.cfg` dirty flush).
- **Scope boundary:** Static PE32 byte-anchor recovery and pure-native unit tests
  only (`live_equivalence` and `live_replacement` remain unpromoted).

## Slice 1B EVT Script VM 13-Switch Audit & Parity Fixes (`game/simulation/{pe32_evt_vm,pe32_doors_traps_ai,scenario_runner}.{hpp,cpp}`, `apps/native-encounter/{region_stitch.cpp,campaign_mission.{hpp,cpp},campaign_mission_traps.cpp,campaign_mission_actions.cpp}`, `tools/verify-pe32-evt-vm.py`, `tests/{pe32-evt-vm-test,pe32-doors-traps-ai-test,scenario-runner-test,native-campaign-mission-test}.cpp`, `research/runtime/{pe32-evt-script-vm.md,pe32-doors-traps-ai-formulas.md}`), 2026-12-23

Enumerated all 13 core EVT Script VM jump-table switches (plus 4 adjacent helper
switches) across `0x0055a650` (`Script::Load`), `0x00560eb0` (`ValidateEvent`),
`0x00564e90` (`DispatchTrigger`), `0x00565180` (`CheckTriggerPrecond`),
`0x005654e0` (`CheckEventConditions`), `0x00566d80` (`ExecuteEvent`), and
`0x00569c80` (`ExecuteTrap`) in No-CD `Chaos.exe` (`40209ca7`), added +11 `.text`
switch anchors to `tools/verify-pe32-evt-vm.py`, and fixed every concrete native
parity gap:

- **`game/simulation/pe32_evt_vm.{hpp,cpp}`:** Added pure-native parsers for
  `DestinationType`, `SpellTarget`, `DeploymentType`, `PortalPosition`,
  `TriggerTarget`, `ExperienceType`, and `strstr`-compatible `Equipment`
  (`SWORD`/`MAGIC_SWORD`, `BOW`, `WINGS`/`MAGIC_WINGS`), plus exact switch
  evaluators for `DependentCharacterStatus` (`0x0056576b` / `0x00566d08`: strict
  `ALIVE_IN_CAMPAIGN`/`DEAD_IN_CAMPAIGN`, `DEPLOYED_IN_BATTLE` `{1,2,4}`, and
  documented `0x005657ea` inverted `NOT_ALIVE_IN_BATTLE` PE32 bug),
  `DIALOGUE` `SpeakerStatus` (`0x00566c30` / `0x00566d58`: non-roster pass-through
  `0x00566bfc` and case-1-only literal `"Hermes"` bypass `0x00566c37`),
  `ArtefactStatus` (`0x00565f4f` / `0x00566d24` all 6 cases), and
  `CheckTriggerPrecond` (`0x00565180` / `0x005654b8` all 10 trigger classes).
- **`game/simulation/pe32_doors_traps_ai.{hpp,cpp}` & `apps/native-encounter/campaign_mission_traps.cpp`:**
  Corrected `TrapTarget` slot `6` to `CREATURE_TYPE` (`0x0055fc73`, retaining
  `Triggering` as a value-6 alias); preserved stitched section rotation (`0..3`)
  on `ScenarioAreaBox` (`region_stitch.cpp` / `ScenarioAreaIndex`) and wired
  `pe32TrapCreationTileVariant` (`0x0056a429` / `0x0056a8b4` `+0x84/+0x90/+0x8c/+0x88`)
  into `applyTerrainTrap` without erroneously setting `0x4000`; added dead/exited
  `CHARACTER` coordinate fallback (`0x00569db6`), sequential `TerrainEvent` +
  `Spell`/`Poison`/`Promotion` execution (`0x00569c80`), and `DirectUnsummon`
  `status8cd = -1` + `syncMixedSummonSource`.
- **`game/simulation/scenario_runner.{hpp,cpp}` & `apps/native-encounter/{campaign_mission,campaign_mission_actions}.cpp`:**
  Wired `applyExperience` `ItemGained` into live `awardIngredient`/`grantItem`
  (fixing `CelticScript2 EVENT_40` and `CelticScript4 EVENT_43`); wired
  `applyDeployment` `Equipment` (`SWORD`/`BOW`/`WINGS`), `ArtefactN` into live
  `actor.inventory`, `WanderMode` into `roamKind`, and `UnsummonDuration`/`Illusion`
  into `lifespan`; wired `DestinationType = PORTAL` and `SafeRoute` on
  `ScenarioCommandAction`; projected unspawned script roster entries as
  `ALIVE_IN_CAMPAIGN`, dead unbound creatures for `DeathActivate`, actor `weight`,
  and edge-triggered `ArtefactPickedUp` (class `6`) / `ArtefactUsed` (class `7`)
  with per-event `event+0x24` counters.
- **Scope boundary:** Static PE32 disassembly recovery, byte anchors, and
  pure-native unit/mission tests only; `live_equivalence` and `live_replacement`
  remain unpromoted.

## Batch 3 `< 100 B` PE32 EffectManager Pool Iterators, Spell/Cast Accessors & Blast Helpers (26 functions, 668 B), 2026-12-23

Backfilled, full-body `.text` byte-anchor verified (`26/26` functions, `668/668 B`
in `tools/verify-pe32-spell-effect-lt100b-helpers.py` + `tests/test-pe32-spell-effect-lt100b-helpers.py`),
added pure-native C++17 helpers in `game/simulation/pe32_spell_handlers.{hpp,cpp}`
(tested in `tests/pe32-spell-handlers-test.cpp`), and registered across 4
provisional `recovered` behaviors in `SP.json` and `CAST.json`:

- **`SP.pe32-effect-manager-iterators-lt100b` (7 functions, 303 B):** `0x0049cec0`
  (low-125 free slot scan requiring `+0x04 == 0 && +0x20e == 0`), `0x0049cef0`
  (0x114-stride sub-record index lookup), `0x0049cf90` + `0x0049cfb0` (active
  effect type iterator), `0x0049d010` + `0x0049d020` (high `>= 125` free slot
  scan), and `0x0049e420` (unsigned bounds-checked 0x22e-stride lookup).
- **`CAST.pe32-cast-packet-and-actor-accessors-lt100b` (9 functions, 167 B):**
  `0x00466a80` (0x154-stride army lookup), `0x0048eb70`/`0x0048eb80`/`0x0048eb90`
  (cast context field getters), `0x00491270` (`Actor::IsActive`, mirrored in
  `scene_visual_state.h`), `0x00491280` (22-byte packed cast descriptor builder),
  `0x00493780` (`+0x798`), `0x004938b0` (`+0xde3`), and `0x0049a590` (army
  hostility byte `== 0`).
- **`SP.pe32-effect-accessors-and-gravity-lt100b` (7 functions, 70 B):**
  `0x004906e0` (map-cell `+0x0a` flag mask), `0x004970d0` (effect pool iterator
  reset), `0x0049a8b0` (`+0x222` gravityArmed toggle clearing `+0x226` fallSpeed),
  and `0x0049e250`/`0x0049e3f0`/`0x0049e400`/`0x0049e410` (effect slot accessors).
- **`SP.pe32-blast-init-trap-flag-and-spelldef-reset-lt100b` (3 functions, 128 B):**
  `0x0049f610` (7-dword `BlastTrigger::Init` pairing with `0x0049f650`),
  `0x004f3010` (circular map-trap list node `+0x2c = 1` marker), and `0x0057b640`
  (clears all `104 x 64` `SpellDef.ownerKnown` dwords from `0x006b1268` to
  `0x006c3750`).
- **Scope boundary:** Static PE32 byte-anchor recovery and pure-native unit tests
  only (`live_equivalence` and `live_replacement` remain unpromoted).

## Priority-1 `< 100 B` PE32 Micro-Rules (`0x00522970`, `0x005229d0`, `0x00522a20`, `0x0049f650`, `0x0043f180`, `0x004f3930`, `0x0052a0f0`, `0x0052a410`, `0x00509b60`, `0x004f3230`, `0x00466980`, `0x00472e30`), 2026-12-23

Recovered, full-body `.text` byte-anchor verified (`12/12` functions, `850/850 B`
in `tools/verify-pe32-priority1-lt100b-rules.py`), implemented in pure-native
C++17 under `game/simulation/`, wired into `apps/native-encounter/`, and
registered across 4 provisional `recovered` behaviors completing all 12
Priority-1 `< 100 B` rules from `research/runtime/pe32-triage-lt100b.md`:

- **Forced-move & delayed blast micro-rules (`game/simulation/pe32_spell_handlers.{hpp,cpp}`,
  `apps/native-encounter/spell_catalog_effects.cpp`, `SP.pe32-forced-move-and-blast-lt100b`):**
  - `0x00522970` (87 B, `pe32ApplyTimedForcedMove`): rejects Spying Eye
    (`species == 22 / 0x16`) or already forced-moving (`+0xde3 != 0`), writes
    `durationTicks` to `+0x963`, issues move order, then sets `+0xde3 = 1` and
    `+0x6ac = 1`; wired into `pulseTerrorZone` and `pulseTotemOfFear`.
  - `0x005229d0` (74 B, `pe32ApplyFlaggedForcedMove`): rejects `+0xde3 != 0`,
    sets `byte [+0x962] = 1`, issues move order, then sets `+0xde3 = 1` and
    `+0x6ac = 1`; wired into `pulseLoreleiTotem`.
  - `0x00522a20` (44 B, `pe32SetForcedMoveFlag`): writes `+0xde3`; non-zero sets
    `+0x6ac = 1`, zero clears both `+0x962` and `+0x963`; wired into
    `enterStunOrTangleState` and `enterTornadoAirborneState`.
  - `0x0049f650` (71 B, `pe32TickBlastCountdown`): decrements `+0x14` when `> 0`,
    detonates on reaching `0` (invoking radial DDA blast `0x0049f6e0` +
    effect/terrain damage `0x004a02e0`, emitting sound `1013` / `0x3f5` at XYZ,
    clearing active `+0x0`).
- **AI, army hostility & PoP occupancy micro-rules (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}`,
  `apps/native-encounter/strategic_ai_candidates.cpp`, `AI.pe32-priority1-ai-army-pop-lt100b`):**
  - `0x0043f180` (82 B, vtable `0x005c5944`, `pe32AiExecuteSimpleMoveTask`):
    issues move order when creature present and always draws AI PRNG `0x006a29d8`
    returning `50 + ((raw & 0x7fffffff) % 100)`.
  - `0x004f3930` (95 B, `pe32MapCountHostileOccupiedPoPs`): counts PoPs occupied
    (`slot != -1`) by at least one active non-self army.
  - `0x0052a0f0` (92 B, `pe32AiComputeSupportDeltaRatioVsWizard`): returns
    `0.0f` (`[0x005c5bb0]`) if owner wizard null or `== this`, else
    `(supportScore - [+0x92a]) / ([+0x922] + 1)`.
  - `0x0052a410` (28 B, `pe32AiCreatureHasMeleePowerAndNotDragon`): returns
    `[+0x90e] > 0 && species != 18 (Dragon)`.
  - `0x00466980` (62 B, `pe32ArmyManagerHasActiveHostileArmy`): scans `Army[0..7]`
    for `[+0] != 0 && [+4] != 0 && byte[+0x18 + ownerIdx] == 0` (hostile); wired
    into `evaluateCautiousAttack`.
- **Wizard base-spell registration (`game/simulation/pe32_gameplay_rules.{hpp,cpp}`,
  `GP.pe32-wizard-add-base-spell-lt100b`):**
  - `0x00509b60` (88 B, `pe32WizardAddBaseSpell`): excludes `{0, 24, 25, 26}`,
    caps at `30` (`0x1e`) entries, and computes the `SpellDef[spellId].ownerKnown[owner][owner]`
    diagonal offset `spellId * 0x2d1 + owner * 36`.
- **Waterline clamp & terrain morph-chain guard (`game/simulation/pe32_world_tick.{hpp,cpp}`,
  `apps/native-encounter/realm_battle_decode.cpp`, `WORLD.pe32-waterline-and-terrain-morph-lt100b`):**
  - `0x004f3230` (35 B, `pe32ClampMapWaterline`): clamps waterline `z` into
    `[0, mapZ - 1]`; wired into `realm_battle_decode.cpp`.
  - `0x00472e30` (92 B, `pe32TerrainMorphChainHasIndestructibleOrCycle`): walks
    TTD `destroyedMorphKind (+0xa4)` on `0x656608` (stride `0x164`) returning
    `true` on `blastResistance (+0x9c) == 0xff` or self-loop/cycle and `false` on
    morph `0` (air).
- **Scope boundary:** Static PE32 disassembly, full-body `.text` byte-anchor
  verification, and pure-native unit/encounter tests only (`live_equivalence` and
  `live_replacement` remain separate unpromoted milestones).

## Group 1 PE32 Spells & World Effects Parity (`100–249 B` Band: `0x00521580`, `0x00493e20`, `0x00543f30`, `0x00493010`, `0x004937c0`, `0x004882b0`) (`game/simulation/pe32_spell_handlers.{hpp,cpp}`, `apps/native-encounter/{spell_catalog_internal.hpp,spell_catalog.cpp,spell_catalog_effects.cpp,spell_catalog_terrain_lightning.cpp,spell_catalog_delivery.cpp,spell_catalog_advance.cpp,campaign_mission_traps.cpp}`, `tools/verify-pe32-spell-handlers.py`, `tests/{pe32-spell-handlers-test.cpp,pure-native-spell-artifact-parity-test.cpp,test-pe32-spell-handlers.py}`), 2026-12-23

Recovered, binary-anchored (+10 `.text` anchors in `tools/verify-pe32-spell-handlers.py`),
implemented as pure-native C++17 contracts in `game/simulation/pe32_spell_handlers.{hpp,cpp}`,
and wired into `apps/native-encounter/` all 6 Group 1 Spells & World Effects
functions (`1,246 B`) from the `100–249 B` PE32 triage (`research/runtime/pe32-triage-100-249b.md`):

- **`0x00521580` (`Creature::EnterTornadoAirborneState`, 238 B) & `0x00493010` (Vertical multi-tile sway, 170 B):**
  Added `pe32TornadoVortexOctagonalDistance`, `pe32EvaluateEnterTornadoAirborneState`,
  `pe32AdvanceVerticalSwayPhase`, `pe32ComputeVerticalSwayDelta`, and
  `pe32StepVerticalMultiTileSway` (exact `0x005dfed4` `{-1,3,4,5,6,7,8,9,10,12}`
  and `0x005dfefc` `{-1,-1,1,1,1,1,-1,-1}` tables), wired into `pulseTornadoZone`
  (`spell_catalog_effects.cpp`) for full-vortex inner-eye pickup (`octDist < 2`:
  Hermes reset, skip `prevBehavior == 8`, clear `marker`/`blockDE3`/`block962`/`block963`/`block723`/`block722`/`readiness`,
  decrement melee/ranged target `incoming`, enter behavior `15`) and sway phase progression.
- **`0x00493e20` (`Effect::CounterEffectType1A`, 249 B):**
  Added `pe32EvaluateSpellCounterEffect1A` (`z+1` lift above full solid block
  `classification_94 == 0x10`, `head == 0` guard, `[0x006bde8d] = SPELL[72].Damage = 90`
  lifetime subtraction + animation reset) and wired it into ground-targeted
  `executeDirectLightning` (`spell_catalog_terrain_lightning.cpp`) to counter
  active Gooey Blob (`EffectType 0x1a`) zones.
- **`0x00543f30` (`WorldObject::ConvertToFallingEffect3D`, 231 B):**
  Added `pe32ConvertWorldObjectToFallingEffect3D` (`EffectType 0x3d` at
  `(x*32+16, y*32+16, z*16)`, copying `+0x2a/+0x6a/+0x6e/+0x72/+0x76`,
  pool-failure safety) and wired it into `applyTerrainTrap` (`campaign_mission_traps.cpp`)
  + `stepFallingWorldObject` (`spell_catalog_advance.cpp`, `spell_catalog.cpp`)
  with `0x0049a195 -> 0x00493530` landing re-anchoring.
- **`0x004937c0` (`Effect::StepUpOneZCell`, 240 B) & `0x004882b0` (`Effect::LinkToMapCell`, 118 B):**
  Added `pe32LinkEffectToMapCell`, `pe32UnlinkEffectFromMapCell`, and
  `pe32StepEffectUpOneZCell`, wired into Terror ground-cast `snapGroundSpellAnchor25`
  (`spell_catalog_delivery.cpp`) and `linkGooeyActionObject` (`spell_catalog_advance.cpp`,
  enforcing `flags & 0x4000` rejection and clearing `links & 0x80`).
- **Verification & scope boundary:** Static PE32 disassembly + pure-native unit,
  encounter, and Python anchor tests only (`live_equivalence` / `live_replacement`
  remain unpromoted for these 6 functions; no existing `SP.*` statuses inflated).


## Group 2 (100–249 B Band) EVT Script VM & Traps Parity — 5 PE32 Functions (`game/simulation/{pe32_evt_vm,pe32_doors_traps_ai,scenario_runner}.{hpp,cpp}`, `apps/native-encounter/{campaign_mission.{hpp,cpp},campaign_mission_traps.cpp}`, `apps/scene-session/encounter_scene.cpp`, `tools/verify-pe32-evt-vm.py`, `tests/{pe32-evt-vm-test,pe32-doors-traps-ai-test,scenario-runner-test,native-campaign-mission-test}.cpp`, `tests/test-pe32-evt-vm.py`, `research/runtime/pe32-evt-script-vm.md`), 2026-12-23

Implemented, wired, and binary-anchored all 5 Priority-1 Group 2 EVT Script VM &
Traps routines (`997 B`, `100–249 B` band of No-CD `Chaos.exe` `40209ca7`) under
`GP.pe32-evt-traps-group2-100b`, keeping `live_equivalence` and `live_replacement`
unpromoted:

- **`0x0056b690` (`EventManager::IsPointInNamedRegion`, 242 B):** Added
  `pe32EvtPointInRegionBox` / `pe32EvtIsPointInNamedRegion` in
  `game/simulation/pe32_evt_vm.{hpp,cpp}` matching `0x48`-byte `[0x6cbb52]`
  region boxes with toroidal X/Y wrap (`min > max`) and non-wrapping inclusive Z
  bounds; wired into `ScenarioAreaBox::contains`.
- **`0x0056bea0` (`EventManager::ArmyHasSpellCount`, 233 B):** Added
  `pe32EvtArmyHasSpellCount` scanning alive (`+0x04 != 0 && +0xe4 != 0`) army
  members with `+0x178 != 0` across 42 (`0x2a`) inventory/spellbook slots
  (`+0x17c`, stride `0x18`, `slot+0x14 != 0 && slot+0x00 == targetId`) with the
  exact `0x0056bf6b` `count != 0 && count >= minCount` gate; wired into
  `ScenarioRunner::evaluateConditions` for `PossessingArmy` + `ArtefactNumber`.
- **`0x0056c1b0` (`ScriptManager::IsInterfaceCommandRestricted`, 181 B + jump
  table `0x0056c268`):** Added `pe32EvtIsInterfaceCommandRestricted` enforcing
  active tutorial `DIALOGUE` (`type==2, state==1, +0x470 != 0`) command and
  `+0x474`/`+0x478` argument checks (including compiled slot-4 `FlyingOrder` and
  `> 7` restriction returns); wired into `ScenarioRunner`, `CampaignMissionSession`,
  and `EncounterScene::cast` / `castAtCell` (matching caller `0x004fdc97`).
- **`0x00568100` (`EventManager::ProcessTriggerType10`, 240 B):** Added
  `pe32EvtTriggerType10Eligible` / `pe32EvtProcessTriggerType10` implementing
  both skip-chain mode (`[+0x24] != 0`: completing `prePause == 0` dialogues,
  restarting from index `0` while `postPause == 0`, dispatching Hermes departure)
  and normal chain mode (`[+0x24] == 0`: executing the first satisfied idle
  dialogue and returning `prePause == 0`); wired into
  `ScenarioRunner::processDialogueChain` and
  `CampaignMissionSession::acknowledgeDialogueAndChain`.
- **`0x004f2eb0` (`Map::RemoveAnimatedTile`, 101 B):** Added
  `kPe32MapCellFlagAnimated` (`0x0008`) and `pe32MapRemoveAnimatedTile` in
  `game/simulation/pe32_doors_traps_ai.{hpp,cpp}` unlinking `MapCell*` from
  `[map+0x7e8]`, clearing bit `0x0008` (`and 0xfff7`), and applying `0x004eb710`;
  wired into `CampaignMissionSession::applyTerrainTrap` (`CREATION`/`DESTRUCTION`/
  collapse edits matching `0x0056a385` and `0x0056a542`).
- **Scope boundary:** Static PE32 disassembly recovery, binary byte anchors
  (`tools/verify-pe32-evt-vm.py`), and pure-native simulation/mission tests only;
  `live_equivalence` and `live_replacement` remain unpromoted.

## PE32 Section 2.3 AI, Wizard & World Micro-Rules (`100–249 B` Band: `0x0040a600`, `0x0043ef20`, `0x0043fed0`, `0x0040a860`, `0x00509dd0`, `0x0056bf90`), 2026-12-23

Recovered, implemented in pure-native C++17, byte-anchor verified, and registered
6 simulation/AI/wizard/world micro-rules (alongside audio `0x00570e10` in
`research/runtime/ledger/audio.md`, completing all 7 Priority-1 Section 2.3
functions / 837 B from `research/runtime/pe32-triage-100-249b.md`):

- **AI task queue & execution micro-rules (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}`,
  `apps/native-encounter/strategic_ai_candidates.cpp`, `AI.pe32-ai-task-micro-rules-100b`):**
  - `0x0040a600` (164 B, caller `0x00423590` @ `0x00424a66`): `pe32AiTaskAbandonProbability` /
    `pe32AiTaskShouldAbandon` evaluating `pow((((+0x2f+1)/(+0x33+1)) * (+0x2b + 0.001)) /
    ((wiz[+0x922]/(wiz[+0x926]+1)) + 0.001), (now - +0xc)/(+0x10 - +0xc)) < 0.001f`
    with exact constants `[0x5c5378]=0.001`, `[0x5c5380]=0.0`, `[0x5d8658]=0.001f`.
  - `0x0043ef20` (123 B, vtable `0x005c5928`): `pe32AiExecuteAttackTask` checking
    hostility (`0x0051e4a0`), owner in `[0, 7]`, target visibility `[target+owner*4+0x24]`,
    and alive `[target+0xe4]`, returning `50 + (R250(0x6a29d8) & 0x7fffffff) % 100`
    from AI PRNG `0x6a29d8` (not sim PRNG `0x6e1ac8`).
  - `0x0043fed0` (120 B, vtable `0x005c5960`) + `0x0040b3f0`: `pe32AiExponentialDelay`
    and `pe32AiExecuteMoveTask` checking idle (`0x0051e470 == 0`) before issuing move
    (`0x0050fae0`) and returning `trunc(+0x16b + -WanderDelay * ln((R250(0x6a29d8) & 0x7fffffff) * 2^-31))`
    (skipping AI PRNG when busy or null).
  - `0x0040a860` (110 B, caller `0x0043c66c` Protect Wizard `0x0043c610`):
    `pe32AiGroupIsSoleWizard` returning true iff group count == 1 and species in
    `{0, 24, 25, 26}`, wired into `evaluateGuardWizard`.
- **Wizard spellbook unique active spell counter (`game/simulation/pe32_gameplay_rules.{hpp,cpp}`,
  `GP.pe32-wizard-unique-active-spells-100b`):**
  - `0x00509dd0` (114 B, caller `0x005097b0` @ `0x005097bd`):
    `pe32WizardCountUniqueActiveSpellsPlusBase` deduplicating active spell IDs
    across all 42 (`0x2a`) spellbook slots (`+0x17c`, stride `0x18`), adding
    `[+0x56c]`, and capping unsigned at 26 (`0x1a`).
- **World object pool scan (`game/simulation/pe32_world_tick.{hpp,cpp}`,
  `WORLD.pe32-find-first-object-of-type-100b`):**
  - `0x0056bf90` (101 B, callers `0x00440c3d`, `0x004469cc`):
    `pe32FindFirstWorldObjectOfType` scanning active world objects in pool order
    for `obj+0x2a == type` and returning `(x, y, z)`.
- **Verification (Clang 22.1.8 RelWithDebInfo, Ninja + `lld`, zero Wine):**
  - `tools/verify-pe32-ai-wizard-audio-micro-rules.py --media working/game-nocd --strict`:
    `13/13` byte anchors, 4 float/double constants, 2 vtable slots, and `Sounds.ini`
    `284`/`263` checks passed (`ok: true`).
  - `tests/test-pe32-ai-wizard-audio-micro-rules.py`: `8/8` tests passed.
  - `pe32-doors-traps-ai-test`, `pe32-gameplay-rules-test`, `pe32-world-tick-test`,
    and `native-wizard-wzd-ai-test`: all passed.
  - Scope boundary: static PE32 formula recovery and native unit/integration wiring;
    `live_equivalence` and `live_replacement` remain separate unpromoted milestones.

## Batch 4 PE32 Live Spell Parity — 22 Newly Verified `SP.*` Behaviors (`apps/native-encounter/{spell_catalog*,wizards*,realm_battle}.cpp`, `tools/verify-pe32-micro-diff.py`, `tests/{native-wizard-spellbook,pure-native-spell-artifact-parity}-test.cpp`), 2026-12-23

Expanded `tools/verify-pe32-micro-diff.py` with 22 new deterministic `--compare-fine`
live Wine `Chaos.exe` (`40209ca7`) vs. pure-native `native-pe32-parity-dump` spell
and summon scenarios (all `22/22` `EXACT_MATCH`, `0` divergences, pixel-exact `[fx, fy, fz]`),
fixed every PE32 spell/delivery divergence surfaced against live `Chaos.exe` atop
Group 2 (`581843174`, preserving `0x0052a150` 60° 3D Sloth cone and `+0x778`/`+0x77c`
Haste/Sloth alignment), ingested `PE32.micro-diff-batch4-spells-20261223` into SQLite
(`research/runtime/pe32-live-parity-20261223/micro-diff-batch4-spells.json`), and
promoted all 22 `SP.*` behaviors to `integration: live_equivalence` (keeping
`replacement: none` unpromoted):

- **All 23/23 playable creature summons now live-verified (+9 summons in Batch 4):**
  `SP.005` Hero, `SP.009` Manticore, `SP.012` Vampire, `SP.017` Crocodile,
  `SP.018` Dragon, `SP.020` Champion of Law, `SP.021` Troll, `SP.022` Spying Eye,
  `SP.023` Champion of Chaos (high-mana summons verified with authentic
  `Wizards/_startMEDIEVAL.wzd` `MaxMana=325`; fixed `realm_battle.cpp` to preserve
  Celtic `Wizard1` ANI on Celtic realms regardless of `.wzd` filename, and fixed
  `wizards_summons.cpp` `SP.022` `Speed=20` throwcast timing).
- **13 newly live-verified non-summon spells & PE32 parity fixes:**
  - **Haste (`SP.082`) & Sloth (`SP.068`):** added exact PE32 animation warmups
    (`SP.082` `warmupTicks = 35u` -> tick 40 `haste=700`; `SP.068` `warmupTicks = 23u`
    -> tick 33 `slow=500` via Group 2's `0x0052a150` 60° 3D cone).
  - **Disenchant (`SP.043`):** aligned `spell_catalog_terrain_lightning.cpp` with
    `0x0048b8c6`/`0x004a07e0` expanding wave (`0x0048ba9c` MR roll on all living
    creatures including allies/caster across concentric shells: Redcap at tick 30,
    Cornelius at tick 33).
  - **Teleport (`SP.055`):** added authentic 9-tick vanish/materialize animation delay
    (`warmupTicks = 9u` -> tick 15 relocation) in `wizards_casting.cpp` and
    `spell_catalog_effects.cpp`.
  - **Illusion (`SP.086`):** allowed `AllowedTargets = 6` (any living creature, also
    `SP.080` Levitate) in `wizards.cpp`, implemented exact `0x004f5230` local-R250
    concentric ring spawn placement (`(8,67,4)`) and tick-10 arrival in
    `spell_catalog_delivery.cpp`.
  - **Judgement (`SP.081`):** added `warmupTicks = 21u` (`remainingTicks >= warmupTicks + 2`),
    switched `0x0048d52e` MR roll to world PRNG `c.native.random` (`0x006e1ac8`), and
    matched `0x00520100(0, 0x14)` corpse-free banishment at tick 31.
  - **Lucifer's Farewell (`SP.079`):** added authentic `EffectType 0x49` warmup
    (`warmupTicks = 19u` -> arms tick 24, drains `-1 HP` every 2 ticks 26..44).
  - **Magic Mist (`SP.077`):** suppressed synthetic creature HP damage under
    `originalRules` to match `0x0048d679`/`0x005340b0` mist-tile-only behavior.
  - **Totem of Life (`SP.069`) & Totem of Fear (`SP.091`):** wired shared `0x0048d85b`
    totem rise warmups (`11u`/`10u`), solid 8-tile column blocking (`setTotemColumnBlocked`),
    `SpellStrength` cooldown (`50u` for Totem of Life), and `0x004908a0` (`case 0x5b`)
    world-PRNG bravery roll skipping already-moving/fleeing creatures (`Totem of Fear`).
  - **Wizard equipment (`SP.078` Scythian Bow, `SP.083` Excalibur, `SP.084` Ornithopter):**
    verified `EXACT_MATCH` (`0` divergences) across 45 ticks each.
- **Verification on combined `581843174` tree (`replacement: none` unchanged):**
  - `22/22` Batch-4 `--compare-fine` scenarios: `EXACT_MATCH` (`0` divergences).
  - `native-wizard-spellbook-test`: `PASS`, `pure-native-spell-artifact-parity-test`
    (`PASS`), `native-wizard-wzd-ai-test` (`PASS`), `native-wizard-encounter-test`
    (`379,171` checks, exact digest `4107452805430781545`), and `./tools/original-manifest.sh verify`
    (`2,927/2,927`).
  - **Remaining unpromoted castable spells (future batches):** `SP.034` Meteor Shower,
    `SP.035` Tangle Vine, `SP.062`/`SP.089` Super Fireball (`LOF_THROWCAST` + expanding
    `0x0049f5c0` blast wave), `SP.070` Guardian (post-hit retreat behavior), `SP.075`
    Tornado, `SP.076` Terror, `SP.080` Levitate (platform climb animation), `SP.088`
    Storm Lightning, `SP.090` Creature Explode, `SP.092` Lorelei, and creature attacks
    `SP.095..100`.

## Group 2 Spell & Hazard Mechanics Parity — 6 PE32 Functions (`game/simulation/pe32_spell_handlers.{hpp,cpp}`, `apps/native-encounter/{spell_catalog_internal.hpp,spell_catalog_effects.cpp,spell_catalog_delivery.cpp,spell_catalog_advance.cpp,combat_ranged.cpp,strategic_ai_wizard_{tactics,offense}.cpp,wizards_ai.cpp,combat_{world_artifacts,movement_status}.cpp}`, `apps/qt-shell/campaign_parity_auditor.cpp`, `tools/verify-pe32-spell-handlers.py`, `tests/{pe32-spell-handlers-test.cpp,pure-native-spell-artifact-parity-test.cpp,test-pe32-spell-handlers.py}`, `research/runtime/pe32-spell-handlers-complete.md`), 2026-12-23

Implemented, wired, and verified all 6 Group 2 Spell & Hazard Mechanics PE32
functions (`250–499 B` band of No-CD `Chaos.exe` `40209ca7`) with zero `CMD1`
wire-format changes and `live_equivalence`/`live_replacement` kept unpromoted:

- **Sloth 60° 3D forward cone (`0x0052a150` via `0x004930c0..0x00493233` → `0x0052b230`):**
  - Added `pe32Direction8FromDelta` (`0x004eacc0`), `pe32ComputeSlothConeSetup`
    (1-tile backward origin shift via `0x005dff1c`), and
    `pe32EvaluateSlothConeTarget` (`0x004e1400` fine range `< SPELL[68].SpellStrength = 300`,
    `dot >= 0`, `(dot*dot)*4 >= |v|^2*|d|^2`, hits all living creatures
    regardless of team or MR, writes `status77c = SPELL[68].Duration = 500`,
    clears `status778 = 0`).
  - Wired into `pulseSlothZone` and corrected the pre-existing
    `status778` (Haste) / `status77c` (Sloth) swap across
    `spell_catalog_effects.cpp`, `strategic_ai_wizard_{tactics,offense}.cpp`,
    `wizards_ai.cpp`, `combat_{world_artifacts,movement_status}.cpp`, and
    `campaign_parity_auditor.cpp`.
- **Fire placement air-drop & burn validation (`0x0048a770`, `InitEffect` case `0x0e`):**
  - Added `pe32ValidateAndDropFirePlacement` + `terrainBurnTimeC4` (`TTD+0xc4`
    at `unknown_b1[0x13..0x16]`) and wired `validateAndDropFireAnchor` into
    Fire activation (`z + 1 < mapZ`, air-drop to solid tile, `(flags & 0x30) == 0`,
    `burnTime > 0`, `z >= waterLevel`, top-face `flags_b0 & 0x20` occlusion check).
- **Tangle Vine perpendicular wall split & spread (`0x00492360` & `0x00492890`, `SPELL_35`):**
  - Added `pe32TangleVinePerpendicularDirs` (`(facing ± 2) & 7`) and
    `pe32SpreadTangleVineDir` (8-way `0x005dfdf8` offsets, toroidal XY wrap,
    3-level `z+1/z/z-1` walkable ground/slope probe) and replaced the flat
    4-way random walk in `pulseStickyHazardZone`.
- **Scythian Bow autonomous hovering turret (`0x004919d0` & `0x00491b30`, `SPELL_78`):**
  - Added `pe32ScythianBowRangeFine` (`SPELL[78].Damage << 5 = 288`),
    `pe32ScythianBowUsesBallisticArc` (`< 144`), `pe32ScoreScythianBowCandidate`,
    and `pe32SelectScythianBowTarget`; updated `Combat::advanceScythianBow` to
    fire `SPELL_98` Magic Arrows (`speed = 28`) on 30-tick cadence while the
    owner moves/casts, and removed Scythian Bow from `Combat::effectiveRangedSpell`.
- **Entangled behavior-6 transition (`0x0050cf30`, `Creature::EnterEntangledBehavior6`):**
  - Added `pe32EvaluateEnterEntangledBehavior6` and wired `enterEntangledBehavior6`
    into sticky-hazard immobilization & Gooey Blob impact (species 27 Hermes reset,
    rejects `prevBeh==8`/`mode!=0`/`species==22`/unwinged levitating non-Ornithopter,
    includes wizards, clears `marker`/`blockDE3`/`block962`/`block963`/`readiness`,
    decrements melee opponent `incoming` clamped `>= 0`).
- **Effect vertical ground-surface drop (`0x0048a0c0`, `Effect::DropToGroundSurface`):**
  - Added `pe32DropEffectToGroundSurface` (air-drop, `class94 == 0x10` lift,
    `z >= mapZ` cancel, `fineZ = z*16 + class94`) and wired it before
    `pe32SnapToNearestValidGroundCell25` in `snapGroundSpellAnchor25`.
- **Verification & scope boundary (`live_equivalence` and `live_replacement` remain unpromoted):**
  - Built with Clang 22.1.8 (`-Wall -Wextra -Werror`, `RelWithDebInfo`, Ninja/lld/ccache).
  - Passed `pe32-spell-handlers-test`, `pure-native-spell-artifact-parity-test`
    (all 16 suites), `native-wizard-wzd-ai-test`, `verify-pe32-spell-handlers.py --strict`
    (`+10` Group 2 anchors), `tests/test-pe32-spell-handlers.py`,
    `verify-pe32-all.py --media working/game-nocd --with-tests --with-manifest --strict`,
    and `./tools/original-manifest.sh verify` (`2,927/2,927`).

## Group 4 Strategic & Tactical Spell AI — 17 Active PE32 Functions (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}`, `apps/native-encounter/strategic_ai*.{hpp,cpp}`, `apps/command-session/native_owner_sources.cpp`, `tools/verify-pe32-doors-traps-ai-formulas.py`, `tests/{pe32-doors-traps-ai-test.cpp,native-wizard-wzd-ai-test.cpp,test-pe32-doors-traps-ai-formulas.py}`, `research/runtime/pe32-doors-traps-ai-formulas.md`), 2026-12-23

Implemented and verified all 17 active Group 4 Strategic & Tactical Spell AI
PE32 functions (plus helper predicates `0x00522610`, `0x00448F70`, `0x0052A3A0`)
disassembled directly from No-CD `Chaos.exe` (`40209ca7`), keeping
`live_equivalence`/`live_replacement` unpromoted and `CMD1` wire format
unchanged:

- **Pure-native PE32 predicates (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}`):**
  - `0x00448E60` / `0x00448F70`: Raise Dead graveyard tile cache (`flags_b0 & 0x04`,
    first z per `(x,y)` column, capacity `100`, octile `<= 2*range` lookup with
    live re-check).
  - `0x0040F9E0..0x00412500` + `0x00522610`: all 10 specialized AI observation
    collectors (Hermes `+0xA8 != 27` exclusion, 3D squared distance `0x00419920`,
    open-sky `[z + height .. mapZ - 1]` empty column check, non-levitating
    `+0x798 == 0`, non-undead `+0xF8 == 0` Pestilence, undead-only `+0xF8 != 0`
    Bury, and strict-owned `+0x174 == owner` counterparts).
  - `0x00414BC0`: active Totem of Life (`69`) / Guardian (`70`) hostile/allied
    counter in `0x00419920` 3D range for Bombardment / Super Fireball / Lightning
    fallback targeting.
  - `0x00414CC0`: route-aware caster-in-effect predicate (current cell, idle /
    `dest == pos` early-out, up to `50` regional waypoints, destination).
  - `0x004378D0` + `0x0052A3A0` (`f64` `0x005C5A88 = 0.5`) & `0x0040EFF0`
    (jump table `0x0040F184`): Kind 10 `EvadeDetection` 8-gate prepare predicate
    and exact Kinds 6–14 evaluation deadlines.
  - `0x00415300` (jump table `0x004154EC`): roam support predicate (outer 3D
    ring, inner exclusion ring, 4-mode stand/water switch).
  - `0x00523360`: Teleport regional danger returning sentinel `50` (`0x32`) when
    no mapped region covers the destination.
- **Runtime wiring & cold-resume determinism (`apps/native-encounter/strategic_ai*.{hpp,cpp}`, `apps/command-session/native_owner_sources.cpp`):**
  - Wired Hermes exclusion (`0x0040F9E0`), open-sky Lightning (`72`) & Storm
    Lightning (`88`), non-levitating Levitate (`80`), non-undead Pestilence (`65`),
    undead-only Bury (`38`), strict-owned 3D Fire/Tornado/Judgement, Raise Dead
    graveyard tile cache fallback (`52`), route-aware caster-in-effect hazard
    guard (`0x00414CC0`), hostile totem fallback targeting (`0x00414BC0`), Kind 10
    `0x0052A3A0` critical-wizard gate, and Teleport sentinel-50 danger (`0x00523360`).
  - Fixed two `CMD1` mid-search cold-resume nondeterminism hazards uncovered by
    `native-wizard-spellbook-test` Stage S6: ran deterministic `winningStrategic`
    recovery ahead of `emergencyOverride` in `native_owner_sources.cpp`, derived
    standalone order floors from persisted `ord.kind` instead of unserialized
    `ord.score`, and made `evaluateStrategicCandidatesForMembers` side-effect-free
    with respect to `ws.random`.
- **Verification (static PE32 anchors + pure-native unit/simulation/micro-diff regression tests on combined tree atop `3c48ff4dd`; `live_equivalence`/`live_replacement` unpromoted):**
  - Verified all `65/65` PE32 byte anchors (`+19` Group 4 anchors) via
    `tools/verify-pe32-doors-traps-ai-formulas.py --media working/game-nocd --strict`
    and `7/7` tests in `tests/test-pe32-doors-traps-ai-formulas.py`.
  - Passed `pe32-doors-traps-ai-test`, `native-wizard-wzd-ai-test`,
    `native-wizard-spellbook-test` (Stage S6 cold resume across 3 realms),
    `native-owner-sources-test`, `native-wizard-encounter-test`,
    `native-multi-wizard-test`, `native-campaign-mission-test`,
    `native-realm-battle-test`, `tests/test-pe32-micro-diff.py` (all 34
    mechanics + Celtic/Greek/Medieval AI & unmodified Level 1 parity), and
    `./tools/original-manifest.sh verify` (`2,927/2,927`).

## PE32 Group 3 — Creature Combat, Status & Terrain Mechanics (`0x00513af0`, `0x00514c60`, `0x004e3990`+`0x00501810`, `0x0050ec80`, `0x00509630`, `0x004f61f0`, `0x004f0e70`), 2026-12-23

Implemented and wired all 8 PE32 Group 3 creature combat, status, and terrain routines from `Chaos.exe` (`40209ca7`):

- **Petrified / frozen fall-shatter (`0x00513af0`, `0x00513e40`):**
  - Added `pe32EvaluateFallShatter` in `game/simulation/pe32_los_projectile.hpp/.cpp` implementing exact wizard exclusions `{0, 24, 25, 26}`, `mode == 1|2` gate, `landZ > waterline` drop chance `(startZ - landZ) * 10` halved on soft ground (`TerrainDef+0xf0 == 1`), unconditional eligible PRNG draw `1..99`, and `0x00513e40` species-27 guard + shatter thresholds (`SpellDef[46].Damage = 80`, `SpellDef[101].Damage = 20`).
  - Fixed miswired `p.flight` `s.response` in `apps/command-session/native_providers.cpp` (previously calling `model::motionOpponentResponse`) to invoke `checkFallShatter`, destroying shattered creatures cleanly without leaving a corpse and releasing cell occupancy.
- **Lord-rank (`bonusMode124 == 2`) owner conversion aura (`0x00514c60`):**
  - Linked `reconstruction/creature-ai/owner_conversion.cpp` into `apps/native-encounter/CMakeLists.txt` and wired `f.maintenance.bonusWork` in `apps/native-encounter/combat.cpp` -> `Combat::runOwnerConversionAura` (`apps/native-encounter/combat_movement_status.cpp`), maintaining persistent per-slot cursors and wizard control limits (`spellbook.controlLimit`) while allowing `bonusMode124 <= 2` in multi-species domain validation.
- **6-face voxel contact & floating-terrain collapse (`0x004e3990` + `0x00501810`, `0x0046f2f0`/`0x0046f800`):**
  - Added `pe32CountVoxelFaceContact`, `pe32CountMapVoxelFaceContact`, and `pe32FindFloatingTerrainCollapse` (6-face voxel contact + 512-node bounded anchor BFS) in `game/simulation/pe32_los_projectile.hpp/.cpp`, wired into terrain-collapse edits in `apps/native-encounter/campaign_mission_traps.cpp` so disconnected floating terrain islands collapse into EffectType `0x17` falling blocks and unseat creatures above them.
- **Gooey Blob action-18 `HTH[22]` strike (`0x0050ec80`):**
  - Added `pe32EvaluateGooeyBlobStrike` in `game/simulation/pe32_los_projectile.hpp/.cpp` (`(flags & 0x30) == 0x20`, `damage = ((rng & 0x7fffffff) % hth22) + hth22`, `< 11` extra `-10` + `actor+0x688 = 1` latch).
  - Replaced placeholder chipping in `apps/native-encounter/combat_services_helpers.cpp` (`Combat::handleInteractionHit`) with `pe32EvaluateGooeyBlobStrike` using `a.ai.hth[22]` and synchronized cell flag `0x20` on Gooey Blob link/unlink in `apps/native-encounter/spell_catalog_advance.cpp`.
- **Falling corpse cell flags (`0x00509630`):**
  - Added `pe32RelocateDeadOldCellFlags` / `pe32RelocateDeadNewCellFlags` in `game/simulation/pe32_los_projectile.hpp/.cpp` and `NativeCreatureGeometry::relocateDead` in `apps/command-session/native_geometry.hpp/.cpp`, wired into `p.flight` `s.relocateDead` in `apps/command-session/native_providers.cpp` (sole-actor `0x2000` clear + empty-cell `0x0080` restore on vacated cell; `0x2000` set + `0x0080` clear on destination).
- **3D toroidal Bresenham path check (`0x004f61f0`):**
  - Added `pe32CheckBresenhamPath3D` (`0x004df6e0` scale-1 + `0x004df500` stepper) and `NativeCreatureGeometry::bresenhamPath`, wired to guard `f.ranged.closeResponse` -> `tryRangedKiteStep` (`0x0050b3bb` -> `0x0050efc0` -> `0x004f61f0`) in `apps/native-encounter/combat.cpp`.
- **RNG unused-PoP allocation (`0x004f0e70`):**
  - Added `pe32AllocateRandomUnusedPoP` in `game/simulation/pe32_los_projectile.hpp/.cpp` and wired Quick Battle / non-campaign PoP wizard spawning in `apps/native-encounter/realm_battle_arena_setup.cpp`.
- **Verification & scope boundary:**
  - Built with Clang/Ninja/lld (`-Wall -Wextra -Werror -pedantic`) and passed `pe32-los-projectile-test`, `native-creature-providers-test`, `pure-native-spell-artifact-parity-test` (15/15 suites), `native-encounter-test`, `native-realm-battle-test`, `native-multi-wizard-test`, and `native-campaign-mission-test` (`working/game-nocd`), plus `./tools/original-manifest.sh verify` (2,927 files).
  - Static disassembly port + native unit/encounter checks only; live Wine/Win32 `live_equivalence` and `live_replacement` remain unpromoted.

## Batch 3 Spell Micro-Diff Expansion, PE32 Buff/Debuff Delivery Timing Fixes & 14 `SP.*` `live_equivalence` Promotions (`apps/native-encounter/{spell_catalog.cpp,spell_catalog_delivery.cpp,spell_catalog_effects.cpp,spell_catalog_terrain_lightning.cpp,wizards_casting.cpp}`, `tools/verify-pe32-micro-diff.py`, `tests/native-wizard-spellbook-test.cpp`, `research/runtime/coverage/`), 2026-12-23

Expanded `tools/verify-pe32-micro-diff.py` with **14** new deterministic
`--compare-fine` spell & summon scenarios, fixed real PE32 spell delivery-timing
and PRNG divergences surfaced against headless Wine `Chaos.exe` (`40209ca7`),
and formally promoted all **14** verified `SP.*` behaviors to
`comparison: recorded` and `integration: live_equivalence` (keeping
`replacement: none` throughout):

- **PE32 spell delivery timing & PRNG fixes surfaced by live Wine `--compare-fine` testing:**
  - **`SP.042` Blood Lust (`apps/native-encounter/wizards_casting.cpp`):**
    Deferred `timer94` + `target.ai.bloodLust = true` in `WizardFrame::bloodLust`
    from `e.cure.type == 11` to `animate(e) == 1` (matching `Cure` and
    `Chaos.exe` `0x0048c3f3`, delivering on tick 36 after the 30-tick animation).
  - **`SP.074` Iron Skin, `SP.085` Invisibility, `SP.043` Disenchant (`apps/native-encounter/{spell_catalog.cpp,spell_catalog_delivery.cpp,spell_catalog_terrain_lightning.cpp}`):**
    Added exact PE32 animation warmups (`Iron Skin`: `warmupTicks = 18` -> tick
    23; `Invisibility`: `warmupTicks = 23` after `LOF_PARTICLE` arrival -> tick
    34, matching `Unsummon`; `Disenchant`: `warmupTicks = 15` wired into
    `terrainEdit` -> tick 30) and switched `applyDisenchant`'s `0x0048ba92` MR
    roll from `s.random` to world simulation PRNG `c.native.random` (`0x006e1ac8`).
  - **`SP.050` Lure (`apps/native-encounter/spell_catalog_effects.cpp`):**
    Gated the synthetic immediate `commands.move` in `handleLure` behind
    `!ctx.s.economy.originalRules` so authentic `Chaos.exe` (`0x0048d033`) only
    sets `status780 = 200` on tick 13 and lets creature AI react naturally on
    tick 21.
  - **Spellbook test timing alignment (`tests/native-wizard-spellbook-test.cpp`):**
    Updated `[S2]`, `[S3]`, and `[S7]` (`6d`) to wait via
    `stepUntilCastDeliveriesLand` (including `terrainEdit` warmups) and keep
    Illusion lifespan/targets isolated during the authentic 23-tick Invisibility
    warmup.
- **Fresh live Wine verification (`PE32.micro-diff-batch3-spells-20261223`, `14/14` `EXACT_MATCH` on `2b265fc4e`):**
  - **5 non-summon spells:** `celtic1_spell_bloodlust` (`SP.042`),
    `celtic1_spell_lure` (`SP.050`), `celtic1_spell_magic_sphere` (`SP.073`),
    `celtic1_spell_ironskin` (`SP.074`), `celtic1_spell_invisibility` (`SP.085`).
  - **9 summon spells:** `celtic1_summon_centaur` (`SP.002`), `phoenix`
    (`SP.006`), `unicorn` (`SP.007`), `hell_hound` (`SP.008`), `wraith`
    (`SP.013`), `zombie` (`SP.014`), `bat` (`SP.015`), `basilisk` (`SP.016`),
    `faun` (`SP.019`).
  - Native C++ regression checks: `native-wizard-spellbook-test` (`PASS`),
    `pure-native-spell-artifact-parity-test` (all 14 suites),
    `native-wizard-wzd-ai-test` (`PASS`), `native-wizard-encounter-test`
    (`379,171` checks, golden digest `4107452805430781545`), and
    `./tools/original-manifest.sh verify` (`2,927/2,927`).
- **Formal register impact & remaining boundaries:**
  - `integration: live_equivalence` `126 -> 140` (`+14`; `SP.*` live-verified
    count `20 -> 34`), `comparison: recorded` `+14`, `replacement: none`
    unchanged (`scoped_live: 9` unchanged).
  - Remaining boundaries explicitly preserved: `SP.043` Disenchant expanding
    blast ring second MR roll (tick 33 on caster), `SP.082` Haste / `SP.068`
    Sloth `+0x778`/`+0x77c` field swap, `SP.022` Spying Eye 1-tick flight speed,
    high-mana (`> 50`) spells/summons, and live replacement remain separate.

## Implement Group 1 (250–499 B Band) PE32 Campaign Mission Outcome, EVT Area Center & Tutorial Dispatch Contracts (`0x0056ba90`, `0x0056c060`, `0x0056c290`, `0x0056c7a0`) (`game/simulation/{pe32_evt_vm.{hpp,cpp},scenario_runner.{hpp,cpp}}`, `apps/native-encounter/{region_stitch.cpp,campaign_mission.{hpp,cpp}}`, `apps/qt-shell/pure_native_battle_overlays.cpp`, `tools/verify-pe32-evt-vm.py`, `tests/{pe32-evt-vm-test.cpp,scenario-runner-test.cpp,native-campaign-mission-test.cpp,native-campaign-script-verifier.cpp,test-pe32-evt-vm.py}`, `research/runtime/pe32-evt-script-vm.md`), 2026-12-23

Closed all four Group 1 (`250–499 B` band) campaign-mission outcome and EVT
Script VM parity gaps against No-CD `Chaos.exe` (`40209ca7`) with zero `CMD1`
or `MNMMIS01` wire-format changes:

- **Toroidal EVT area center & floor `z0` (`0x0056ba90`, `0x004ef2c0`):**
  - Added Qt-free `pe32EvtFindLocationCenter` (`game/simulation/pe32_evt_vm.{hpp,cpp}`),
    wired `ScenarioAreaBox::center(mapW, mapH)` / `ScenarioAreaBox::contains()` /
    `ScenarioAreaIndex::{setMapDimensions,addWrappedArea}` (`scenario_runner.{hpp,cpp}`),
    and updated `buildStitchedEvtAreas` (`apps/native-encounter/region_stitch.cpp`) to
    reorder unwrapped endpoints before toroidal X/Y wrap and return floor `z0`
    (`minPoint.z`, fixing `361/2,020` shipped `.evt` areas with `z0 != z1`).
- **Headless tutorial auto-dismissal & transient `InterfaceCommand` dispatch (`0x0056c060`, jump table `0x0056c188`, `0x00566928`):**
  - Added `pe32EvtInterfaceCommandArgMatches` (`1,2 -> spell`, `3,4,6,7 -> creature`,
    `5,8,9 -> unconditional`) and wired `ScenarioRunner::handleInterfaceCommand`
    + `recomputeTutorialWatch` (`0x0056c125`) and `CampaignMissionSession::dispatchInterfaceCommand`
    so active tutorial `DIALOGUE` prompts auto-dismiss headlessly (also invoking
    `dispatchHermesDeparture`) and idle `InterfaceCommand` events fire transiently
    without sticking across future ticks; delegated
    `PureNativeBattleWindow::recordMissionTutorialAction` (`pure_native_battle_overlays.cpp`)
    to `dispatchInterfaceCommand`.
- **Non-player `KeyCharacter=True` death defeat (`0x0056c290`):**
  - Added `pe32EvtEvaluateActorDeath` (species `27` Hermes early-out,
    `EXITED_FROM_BATTLE` preservation, `DEAD_IN_BATTLE && keyCharacter -> defeat`)
    and wired `CampaignMissionSession::updateMissionOutcome` to trigger
    `MissionOutcome::defeat` with authentic `CFG/battle defeat messages.cfg`
    `STR_00` (`"You were killed."`) / `STR_01` (`"You let %s die."`) when any
    active non-exited `KeyCharacter=True` ally dies (covering 20+ campaign missions).
- **Cornelius portal-exit defeat gate (`0x004934f1 -> 0x0056c7a0`):**
  - Added `pe32EvtIsCorneliusExitGateEvent` and `ScenarioRunner::evaluatePlayerExitGate`
    and wired `CampaignMissionSession::exitActorThroughPortal` to evaluate idle
    Cornelius `EXITED_FROM_BATTLE` `DIALOGUE` gates before granting victory,
    blocking victory with `MissionOutcome::defeat` and concatenated `Speech`
    whenever required rescue/item objectives remain incomplete (7+ campaign missions:
    `CelticScript8`, `GreekScript7/8/11`, `MedievalScript2/8/9`) and marking matched
    gate events `COMPLETED` (`0x0056c8f9`).
- **Verification & scope boundary (`live_equivalence` and `live_replacement` remain unpromoted; static PE32 rules + pure-native headless tests only):**
  - Built with Clang 22.1.8 (`-Wall -Wextra -Werror`, `RelWithDebInfo`, Ninja/lld/ccache) on combined `master` (`77d8111db`).
  - Passed `pe32-evt-vm-test`, `scenario-runner-test`,
    `native-region-stitch-test`, `native-campaign-mission-test`,
    targeted `native-campaign-script-verifier` runs (`Greek R1`, `Celtic R3`,
    `Celtic R8`), `mnm-pure-native-battle` build,
    `verify-pe32-all.py --media working/game-nocd --with-tests --with-manifest --strict`
    (`23/23` verifiers, `+8` Group 1 anchors in `verify-pe32-evt-vm.py`, `26`
    Python test files, `2,927/2,927` `original/` manifest).

## PE32 Gooey Blob Neighbor Spread (`0x0048aa50`) & Post-Dialogue Hermes Departure (`0x00568290`), 2026-12-23

Ported the remaining two untouched `> 512 B` runtime gameplay routines identified in the `Chaos.exe` (`40209ca7`) binary cluster audit:

- **Gooey Blob (`SPELL_33`) neighbor-tile spread (`0x0048aa50`, called at `0x0048d99d`):**
  - Added `pe32EvaluateGooeyBlobSpread` in `game/simulation/pe32_spell_handlers.hpp/.cpp` implementing the exact `remainingTicks (+0x1d2) >= SPELL[33].SpellStrength` gate, 8-way clockwise neighbor table (`0x005dda28`) with toroidal X/Y wrap and `z+1/z/z-1` (`1 <= z < mapZ`) walkability/height probe (`flags_b0 & 0x08`, `classification_94 == 0x10` vs non-full slope), `R250 % count` selection, and `childDuration = parentInitialDuration - SpellStrength`.
  - Replaced the placeholder 4-way cardinal spread in `apps/native-encounter/spell_catalog_effects.cpp` (`pulseStickyHazardZone`) for `Pe32SpellHandlerKind::gooeyBlob` with `pe32EvaluateGooeyBlobSpread` + `0x20` non-overlap guard.
  - Documented in `research/runtime/pe32-spell-handlers-complete.md` (§6.2b).
- **Post-dialogue Hermes departure (`0x00568290`, called at `0x00568171`):**
  - Added `pe32EvtEvaluateHermesDeparture` in `game/simulation/pe32_evt_vm.hpp/.cpp` implementing the exact `"Hermes"` + `HermesWait == 0` guard, `(hermesX, hermesY, mapZ - 1)` sky fallback, and 18-link (`0x12`) regional connection capability/clearance + `targetNode+0x20c != 0` selection.
  - Wired `CampaignMissionSession::dispatchHermesDeparture` on dialogue completion in `apps/native-encounter/campaign_mission.cpp` (`acknowledgeDialogue`) and `apps/native-encounter/campaign_mission_actions.cpp` (`applyDialogue` auto-ack), ordering `commands.move` (`0x0050fae0`) using live `c.native.regions` lookup (`lookupNavigationRegion`) when available.
  - Documented in `research/runtime/pe32-evt-script-vm.md` (§7).
- **Verification & scope boundary:**
  - Built with Clang/Ninja/lld (`-Wall -Wextra -Werror -pedantic`) and passed `pe32-spell-handlers-test`, `pe32-evt-vm-test`, `scenario-runner-test`, `pure-native-spell-artifact-parity-test` (14/14 suites), `native-campaign-mission-test`, and `native-encounter-test` (`working/game-nocd`), plus `./tools/original-manifest.sh verify`.
  - Static disassembly port + native unit/encounter checks only; live Wine/Win32 `live_equivalence` and `live_replacement` remain unpromoted.

## Unify AI Wizard Defensive/Evasion Movement (Kinds 10 / 12 / 13) with `brain1` Spellcasting & Harden `0x0042ED60` Stand-Walk Execution (`apps/native-encounter/{strategic_ai.{hpp,cpp},wizards_internal.hpp,wizards_ai.cpp,wizards.cpp}`, `tests/native-wizard-wzd-ai-test.cpp`), 2026-12-23

Moved AI wizard strategic defensive/evasion order coordination (`source = 0x8000 + actor`,
Kinds 10 `EvadeDetection`, 12 `Retreat`, 13 `Hazard Escape`) out of the separate
pre-`runMixed()` pass in `advanceStrategicWorldAndWizards` and directly into
`WizardFrame`'s unified `brain1` lifecycle with zero `CMD1` wire changes:

- **Unified wizard brain coordination (`apps/native-encounter/{strategic_ai.{hpp,cpp},wizards_internal.hpp,wizards_ai.cpp,wizards.cpp}`):**
  - Added `wizardNeedsEmergencyHazardEscape`, `evaluateBestWizardStrategicDefense`,
    `hasActiveWizardStrategicDefense`, `installWizardStrategicDefense`,
    `cancelWizardStrategicDefense`, and `cleanupAndExecuteWizardStrategicDefense`
    in `strategic_ai.{hpp,cpp}`, delegating wizard defense ownership from
    `advanceStrategicWorldAndWizards` to `WizardFrame`.
  - In `WizardFrame::select`, competed `selectFullWizardTacticalPlan` (`brain1`)
    head-to-head against wizard Kind 10 / 12 / 13 defense: emergency Kind 13 AoE
    hazard escapes take precedence unless beaten by an immediate in-place survival
    cast (`Teleport`/`Cure`/`Iron Skin`/`Invisibility`); walk-to-stand spells
    (`p.stand != pos`) compete by score against Kind 10 / 12 / 13 defense and
    cancel lower-priority defense orders on win to eliminate destination fighting.
  - Added `WizardFrame::maintainWizardStrategicDefense` (invoked in both
    `cleanupMixedWizards` and non-mixed `runPreCreature`) to abort unissued
    walk-to-stand spells on emergency Kind 13 hazards, pause non-emergency
    defensive movement during cast windup (`v.pendingCast`) or active `brain1`
    stand walks, and keep cadence defense active between casts.
  - Hardened `WizardFrame::execute` for `0x0042ed60` move-to-stand casts so
    summon spells (`owner_campaign_summon.cpp`) and in-place casts that remain
    in range/clear-shot after a 1-tile autonomous drift are not blocked by
    `action == 2`, while genuine stand-walks cleanly abort if the target moves
    out of range of `p.stand` or autonomy/combat interrupts the walk (fixing
    `greek1_ai_odysseus_and_lucan` and `medieval1_ai_multi_wizard` AI parity).
- **Verification (pure-native combined-tree unit/simulation/micro-diff regression tests; `live_equivalence`/`live_replacement` remain unpromoted):**
  - Added `testUnifiedWizardBrain1AndDefensiveMovement` in
    `tests/native-wizard-wzd-ai-test.cpp` verifying stand-walk pause protection,
    emergency Kind 13 AoE hazard override + `CMD1` roundtrip, and injured-boss
    in-place `Cure` + post-cast Kind 12 `Retreat` harmony.
  - Passed `pe32-doors-traps-ai-test`, `native-wizard-wzd-ai-test`,
    `native-owner-sources-test` (631 checks, golden digest `5080387155167994587`),
    `native-wizard-encounter-test` (379,171 checks, 5,120 frames, 116 CMD1
    restores, golden digest `4107452805430781545`), `native-multi-wizard-test`,
    `native-campaign-mission-test`, `native-realm-battle-test` (6 realms, 1,536
    ticks), `native-wizard-spellbook-test`, `tests/test-pe32-micro-diff.py`
    (all 34 mechanics + all 6 Celtic/Greek/Medieval AI & unmodified Level 1
    parity), and `./tools/original-manifest.sh verify` (`2,927/2,927`).

## Batch 2 Live Wine PE32 Parity Sweep & 42 `live_equivalence` Promotions — Spells, Brain1-Rebased AI/Combat, Movement & Pathfinding (`research/runtime/coverage/`, `research/runtime/pe32-live-parity-20261223/micro-diff-batch2.json`), 2026-12-23

Executed a combined-tree live headless Wine `Chaos.exe` (`40209ca7`) vs.
pure-native `native-pe32-parity-dump` `--compare-fine` sweep and re-verified all
33 deterministic scenarios on `57a960d5f` (incorporating `94b4eba9a` blast
terrain morphing, `2ee4bc16f` `brain1` bounded Dijkstra stand-search,
`cee3a303d` Group A spell effect sub-handler parity fixes, and `57a960d5f` live
spell observation / Kind 58–59 AI casts) against the retained immutable
`Chaos.exe` (`40209ca7`) traces, formally promoting **42** `kind: "recovered"`
behaviors to `comparison: recorded` and `integration: live_equivalence`
(keeping `replacement: none` throughout):

- **Fresh live Wine verification (`PE32.micro-diff-batch2-20261223`, `33/33` `EXACT_MATCH` on `57a960d5f`):**
  - Part A (17 spell/summon/ranged/hazard/status scenarios): `17/17` `EXACT_MATCH`
    (`0` divergences, pixel-exact `[fx, fy, fz]`).
  - Part B (16 movement/combat/flight/corpse/object/door/trap/water/Carbonek/Colchis
    scenarios): `16/16` `EXACT_MATCH` (`0` divergences, pixel-exact `[fx, fy, fz]`).
  - Stored compact SQLite report via `coverage_evidence.write_report` at
    `research/runtime/pe32-live-parity-20261223/micro-diff-batch2.json`
    (`361` hashed sources, `42` behavior claims).
- **Formal register promotion (Batch 2 — 42 behaviors):**
  - `integration: live_equivalence` `84 -> 126` (`+42`), `comparison: recorded`
    `433 -> 454` (`+21`), `replacement: none` unchanged (`scoped_live: 9`
    unchanged):
    - `spells` (20): `SP.001` (Brownie), `SP.003` (Elf), `SP.004` (Griffin),
      `SP.010` (Redcap), `SP.011` (Skeleton), `SP.033` (Gooey Blob), `SP.038`
      (Bury), `SP.041` (Cure), `SP.044` (Earthbind), `SP.046` (Gorgon Stare),
      `SP.052` (Raise Dead), `SP.054` (Subversion), `SP.058` (Fire), `SP.060`
      (Unsummon), `SP.065` (Pestilence), `SP.071` (Fireball), `SP.072`
      (Lightning), `SP.087` (Chain Lightning), `SP.093` (Arrow), `SP.094` (Stone).
    - `casting` (1): `CAST.cure-delivery`.
    - `combat` (1): `CB.encounter-combat-trace`.
    - `creature-ai` (11): `AI.idle-gesture-516800`, `AI.coarse-route-513370`,
      `AI.corpse-lifecycle`, `AI.special-flight-actions`, `AI.upkeep-admission`,
      `AI.ranged-aiming`, `AI.position-snap`, `AI.segment-completion`,
      `AI.segment-initialization`, `AI.creature-maintenance`, `AI.object-action`.
    - `movement` (4): `MV.planar-setup`, `MV.vertical-setup`,
      `MV.ordinary-terrain-height`, `MV.event-0`.
    - `pathfinding` (5): `PF.movement`, `PF.cell`, `PF.occupancy`,
      `PF.cell_validity`, `PF.cell_support`.
- **Remaining boundaries (explicitly preserved):**
  - `celtic1_camulos_rival_ai` tick-5 `OwnerBrain` cadence divergence and Wine's
    unseeded `0x006a29d8` fuzzy AI PRNG remain unchanged.
  - Remaining unverified spell handlers outside the 20 micro-diff spell
    scenarios and live replacement (`replacement: scoped_live` / `full_live`)
    remain unpromoted.

## Wire Live Spell Observation, Mana-Wait Lookahead, Kind 59 Mana Reserve & Kind 58 Scripted AI Casts (`game/simulation/{pe32_spell_ai_scoring.{hpp,cpp},scenario_runner.{hpp,cpp}}`, `apps/native-encounter/{campaign_mission_actions.cpp,strategic_ai.cpp,wizards_ai.cpp,wizards_casting.cpp}`, `tests/{pe32-doors-traps-ai-test.cpp,native-wizard-wzd-ai-test.cpp,native-campaign-mission-test.cpp}`, `research/runtime/pe32-doors-traps-ai-formulas.md`), 2026-12-23

Closed the final three pure-native brain1 AI/spellbook parity gaps with zero
`CMD1` wire-format changes:

- **Live spell observation for fog-of-war / target-seen casts (`apps/native-encounter/wizards_casting.cpp`):**
  - Extended `WizardFrame::castSpellImmediate` (complementing `admitCast`'s
    caster-visible observation) to mark `admission.spells[sp].observed[o][casterOwner] = 1`
    when the cast hits a target owned by or visible to `o` or lands within 8 tiles
    of any living unit of `o`, activating all 13 `0x0040f1b0` enemy-spell counters
    and `Brain.dat` enemy-spell features across fog-of-war casts.
- **Mana-wait lookahead & Kind 59 Mana Reserve (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}`, `apps/native-encounter/{strategic_ai.cpp,wizards_ai.cpp}`):**
  - Implemented Qt-free/Wine-free `pe32AiScoreManaReserve` (`Pe32AiManaReserveInput`)
    matching `owner_campaign_mana.cpp` (`0x0044b6d0`) exact deficit, producer,
    mana-sprite, pressure (`-0.7`), summon-ratio (`-0.2`), and regional danger
    ratio thresholds (`0.5/1.0/2.0/4.0`).
  - Wired `0 <= wait <= 45` mana-wait lookahead across `selectFullWizardTacticalPlan`
    (feeding `max(manaWait, stand.travelTicks)` into `0x0040ec70` `-SC_MANA_DELAY`
    and extending Cure/Blood Lust/spell task lifetimes in `WizardFrame::select`)
    and added Kind 59 Mana Reserve baseline competition against non-emergency casts.
- **Kind 58 Enemy/AI Scripted `SpellToCast` (`game/simulation/scenario_runner.{hpp,cpp}`, `apps/native-encounter/campaign_mission_actions.cpp`):**
  - Forwarded `ManaBoost` onto `ScenarioCommandAction::manaBoost`, fixed
    `TargetCharacter` / `SpellTarget` resolution for both player and AI wizards,
    and wired AI wizard scripted casts (`owner != 0`, matching `MedievalScript8.CFG`
    `[EVENT_42]` Lucan `SpellToCast = 41, ManaBoost = True`) with `fundCast` mana
    funding, `0x0042ed60` stand-move + order snapshot/restore, and exact serial
    conservation.
- **Verification & scope boundary (`live_equivalence` and `live_replacement` remain unpromoted; static PE32 rules + pure-native headless tests only):**
  - Added `testPe32ManaReserve` (`tests/pe32-doors-traps-ai-test.cpp`),
    `testPe32SpellObservationManaReserveAndLookahead`
    (`tests/native-wizard-wzd-ai-test.cpp`), and `testEnemyScriptedSpellToCast`
    (`tests/native-campaign-mission-test.cpp`).
  - Passed `pe32-doors-traps-ai-test`, `ai-decision-profile-test`,
    `scenario-runner-test`, `native-wizard-wzd-ai-test`,
    `native-campaign-mission-test`, `native-realm-battle-test`,
    `native-wizard-spellbook-test`, `native-multi-wizard-test`,
    `pure-native-spell-artifact-parity-test`, `native-owner-sources-test`,
    `native-wizard-encounter-test`,
    `verify-pe32-all.py --media working/game-nocd --with-tests --with-manifest --strict`,
    `audit-s8-readiness.py --media working/game-nocd --strict`, and
    `./tools/original-manifest.sh verify`.

## Combined-Tree Live Wine PE32 Parity Sweep, Refreshed `nocd-40209ca7` Ghidra Inventory & 26 `live_equivalence` Promotions (`research/runtime/coverage/`, `tools/coverage_scoped.py`, `tools/verify-pe32-micro-diff.py`), 2026-12-23

Executed a full combined-tree live headless Wine `Chaos.exe` (`40209ca7`) vs.
pure-native `native-pe32-parity-dump` equivalence sweep on `8934d884b`, refreshed
the `nocd-40209ca7` binary inventory with a seeded Ghidra 12.1.4 ARM64 export,
and formally promoted the 26 unchanged `kind: "recovered"` behaviors (Batch 1)
to `comparison: recorded` and `integration: live_equivalence` (keeping
`replacement: none` throughout):

- **Refreshed `nocd-40209ca7` Ghidra inventory & scoped-gate fix (`research/runtime/coverage/register.json`, `tools/coverage_scoped.py`):**
  - Generated a fresh seeded Ghidra 12.1.4 ARM64 binary inventory for No-CD
    `Chaos.exe` (`40209ca7`) covering all 200 virtual/indirect function entries
    referenced across the register (`6,871` functions, `190` imports,
    `4,980,453` bytes, `sha256=9df3bb87...`), stored via
    `coverage_evidence.write_report` at
    `research/runtime/pe32-live-parity-20261223/binary-nocd-20261223.json`. This
    clears the `original_inventory_unavailable` blocker on `nocd-40209ca7`
    without changing `source_sha256` or invalidating existing contracts.
  - Updated `tools/coverage_scoped.py` so the `before` snapshot passes
    `set(old_builds)` instead of `after`'s `historical_builds`, allowing a
    commit to replace an unavailable historical build inventory while still
    strictly requiring the replacement inventory on `after`.
- **Live Wine parity harness & combined-tree sweep (`tools/verify-pe32-micro-diff.py`, SQLite evidence `PE32.init-parity-all37-20261223`, `PE32.micro-diff-fine33-20261223`, `PE32.level1-unmod-parity-20261223`):**
  - Raised `timeoutS` from 45s to 90s on the three 120-tick Greek/Medieval AI
    parity scenarios (`greek1_ai_odysseus_and_lucan`,
    `medieval1_ai_multi_wizard`, `medieval9_ai_mordred_defensive`) so Wine
    completes all 120 ticks without timing out at tick 0–2.
  - **37/37 campaign region tick-1 init-parity (seed 18):** `37/37` regions at
    `0/0/0/0` (`totalRegionDivergences = 0`) plus all 4 static engine tables at
    `0` (`28` species, `7` HTH matrices, `103` spells, `123` object specs).
  - **33/34 deterministic `--compare-fine` micro-diff:** `33/33` deterministic
    scenarios `EXACT_MATCH` (`0` divergences, pixel-exact `[fx, fy, fz]`).
  - **3/3 unmodified Level 1 (`CelticScript1.CFG`) & AI parity:** `3/3`
    `LEVEL1_PARITY_PASS` (`celtic1_full_unmod_d2` 650t, `d3` 860t, `d1_boss`
    900t) and `3/3` `AI_PARITY_PASS` (`celtic1_ai_camulos_sight_pop`,
    `celtic1_ai_guard_and_wandering`, `medieval9_ai_mordred_defensive`; Native
    passed `N=[]` on all 6 AI parity scenarios).
  - Static & manifest gate: `verify-pe32-all.py --with-tests --with-manifest --strict`
    (`23/23` verifiers, `376` `.text` anchors, `26` Python test files,
    `2,927/2,927` `original/` manifest).
- **Formal register promotion (Batch 1 — 26 behaviors with zero source diffs in `8934d884b..2ee4bc16f`):**
  - `integration: live_equivalence` `58 -> 84` (`+26`), `comparison: recorded`
    `429 -> 433` (`+4`), `replacement: none` unchanged (`scoped_live: 9`
    unchanged):
    - `assets` (4): `AS.mps`, `AS.evt`, `AS.wizard`, `AS.nod`.
    - `casting` (6): `CAST.descriptor-expansion`, `CAST.admission`,
      `CAST.cure-effect`, `CAST.cure-status-cleanup`, `CAST.resource-change`,
      `CAST.projectile-update`.
    - `combat` & `creature-control` (7): `CB.ordinary-health`,
      `CB.defended-damage`, `CB.ordinary-melee`, `CB.melee-animation-event`,
      `CB.melee-charge-50c4ea`, `CB.melee-reach`, `CB.creature-stun`.
    - `movement` & `pathfinding` (6): `MV.fine-motion`, `MV.route-consumption`,
      `MV.ani-forward`, `MV.event-2`, `PF.creature-line-admission`,
      `PF.large-footprint-height-4f3260`.
    - `creature-ai` & `creature-autonomy` (3): `AI.world-object-selection`,
      `AI.immediate-defense`, `AI.creature-control`.
- **Remaining boundaries (explicitly preserved):**
  - 24 additional sweep-verified behaviors are deferred to a fast follow-up
    re-verification sweep because later `master` commits modified their source
    files after `8934d884b`: 21 spell behaviors (`20` `SP.*` +
    `CAST.cure-delivery`, touched by `94b4eba9a` in `spell_catalog*.cpp` /
    `pe32_los_projectile.cpp`) and 3 AI/combat behaviors
    (`CB.encounter-combat-trace`, `AI.idle-gesture-516800`,
    `AI.coarse-route-513370`, touched by `2ee4bc16f` in `native_providers.cpp` /
    `transfer_commands_owned.cpp`).
  - `celtic1_camulos_rival_ai` still diverges at tick 5 (`actor.behavior W=1 N=2`,
    ticks 1–4 exact) due to `strategic_ai.cpp`'s off-cadence PoP-claim fast path
    vs. `Chaos.exe`'s ~10-tick `OwnerBrain` cadence.
  - Wine's unseeded `0x006a29d8` fuzzy AI PRNG varies run-to-run on the other 3
    AI parity scenarios (`greek1_ai_odysseus_and_lucan`,
    `medieval1_ai_multi_wizard`, `celtic1_ai_player_and_rival`).
  - Live replacement (`replacement: scoped_live` / `full_live`) remains
    unpromoted.

## Wire PE32 Brain1 Bounded Dijkstra Stand-Search (`0x0042ED60`) & Order Snapshot/Restore into Pure-Native AI (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}`, `reconstruction/creature-ai/transfer_commands_owned.cpp`, `apps/command-session/native_providers.cpp`, `apps/native-encounter/{strategic_ai.cpp,wizards.cpp,wizards_ai.cpp}`, `tests/{pe32-doors-traps-ai-test.cpp,native-wizard-wzd-ai-test.cpp}`, `research/runtime/pe32-doors-traps-ai-formulas.md`), 2026-12-23

Wired PE32 `Chaos.exe` (`40209ca7`) brain1 bounded Dijkstra stand-search
(`0x0042ED60` `findStand`) and move-to-stand + `snapshotOrder`/`restoreOrder`
into the pure-native wizard tactical AI with zero `CMD1` wire-format changes:

- **Qt-free, Wine-free PE32 stand-search helper (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}`):**
  - Added `pe32AiFindSpellCastStand` (`Pe32AiStandSearchInput`,
    `Pe32AiStandSearchResult`, `Pe32AiStandNeighbor`) with zero-allocation
    fast path (`expanded = 1`, `travelCost = 0`, `travelTicks = 0` when castable
    in place), deterministic min-heap `(cost, seq)` Dijkstra bounded by
    `maxExpansions` (`25`/`50`/`100`) and `maxRadiusTiles` (`5`), and travel
    delay conversion `travelTicks = max(1, (travelCost * 461) / max(1, motionSpeed))`
    (matching `Chaos.exe` `4608 / motionSpeed` per ortho tile).
- **Tactical stand selection (`apps/native-encounter/strategic_ai.cpp`):**
  - Wired `resolveSpellStand` (budgeted at `160` expansions per `select` call,
    8-way + `dz in {0, 1, -1}` walkable expansion via `NativeCreatureGeometry::move`,
    exact 2× octagonal `creatureDistance` range admission, and exact compass-8
    muzzle `hasClearProjectileShotFrom` LOS probing for Fireball `71`, Magic
    Sphere `73`, and Super Fireball `89`) across Cure (`41`), Disenchant (`43`),
    Ally Buffs (`42`/`74`/`78`/`82`/`83`/`84`), Control/Debuffs
    (`44`/`46`/`50`/`54`/`80`), Chain Lightning (`87`), Direct Projectiles
    (`62`/`71`/`73`/`89`), Area/Hazard/Terrain spells (`38`/`58`/`65`/`75`/`76`/`77`/`81`),
    Entangling (`33`/`35`), Sloth (`68`), Totems (`69`/`70`/`91`/`92`),
    Lucifer's Farewell (`79`), Creature Explode (`90`), Raise Dead (`52`), and
    Illusion (`86`), feeding `travelTicks` into `0x0040EC70` `-SC_MANA_DELAY` (`-126`).
- **Move-to-stand + `snapshotOrder`/`restoreOrder` (`apps/native-encounter/{wizards.cpp,wizards_ai.cpp}`, `apps/command-session/native_providers.cpp`, `reconstruction/creature-ai/transfer_commands_owned.cpp`):**
  - `WizardFrame::select` moves the wizard to `p.stand` when
    `p.stand != wizard.ai.position`, extends the PE32 task lifetime
    (`max(life, max(1, p.summonWait) + 40)`), and queues any interrupted move
    (`behavior == 2`) or attack (`behavior == 3`) order onto the existing
    `CMD1`-persisted `c.execution[v.actor].orders` as a non-cycling two-leg
    queue `[standLeg, resume]` (`queuedFlag = 0`).
  - `OwnedCreatureCommands::idle` (`transfer_commands_owned.cpp`) honors an
    optional `s.queue` hold guard (`native_providers.cpp`) so an AI wizard
    reaching `p.stand` stops cleanly in place instead of touch-and-go resuming
    `prevDest` before casting or interrupting `castWindup > 0`.
  - `WizardFrame::runPostCreatureSpells` fires `execute(v)` on arrival at
    `p.stand`, and `execute` / `advancePendingWizardCasts` / `retire` restore
    the prior order cleanly after cast commit or early abort (dead target, lost
    LOS, or task expiry).
- **Verification & scope boundary (`live_equivalence` and `live_replacement` remain unpromoted; static PE32 rules + pure-native headless tests only):**
  - Extended `tests/pe32-doors-traps-ai-test.cpp` (`testPe32Brain1StandSearch`)
    and `tests/native-wizard-wzd-ai-test.cpp`
    (`testPe32Brain1StandSearchAndOrderRestore`: peek around cover, step into
    range, live move-to-stand + cast + `restoreOrder`, dead-target early abort
    restore, and mid-walk cold checkpoint bit-exact determinism).
  - Passed `pe32-doors-traps-ai-test`, `ai-decision-profile-test`,
    `native-wizard-wzd-ai-test`, `native-campaign-mission-test`,
    `native-realm-battle-test`, `native-wizard-spellbook-test`,
    `native-multi-wizard-test`, `pure-native-spell-artifact-parity-test`,
    `native-owner-sources-test`, `native-wizard-encounter-test`,
    `verify-pe32-all.py --media working/game-nocd --with-tests --with-manifest --strict`,
    `audit-s8-readiness.py --media working/game-nocd --strict`, and
    `./tools/original-manifest.sh verify`.

## Retire Legacy `advanceStrategicTaskFamilies` Duplicate Path (`apps/native-encounter/{strategic_ai.hpp,strategic_ai.cpp,wizards.cpp}`, `tests/native-wizard-wzd-ai-test.cpp`), 2026-12-23

Removed the ~819-line legacy `advanceStrategicTaskFamilies` duplicate Kind 7–14
scoring/probing/installation loop so all strategic AI evaluation runs through a
single source of truth (`evaluateStrategicCandidatesForMembers` +
`installStrategicOrderRecord`):

- **Single shared strategic entrypoint (`apps/native-encounter/{strategic_ai.hpp,strategic_ai.cpp,wizards.cpp}`):**
  - Removed `advanceStrategicTaskFamilies` from `strategic_ai.hpp` and
    `strategic_ai.cpp` (net `-776` lines), simplifying `WizardFrame::runPreCreature`
    in `wizards.cpp` to invoke `advanceStrategicWorldAndWizards` whenever
    `s.strategic.enabled || !s.strategic.items.empty()` before `if (s.mixed) runMixed()`.
  - Unified `advanceStrategicWorldAndWizards` so map item pickups always run
    (even when `strategic.enabled == false`), PoP telemetry and standalone AI
    wizard defensive/evasion orders (Kinds 10/12/13) run in all strategic modes,
    and legacy non-`ownerSources` / non-`mixed` fallback runs reuse the exact
    same `evaluateStrategicCandidatesForMembers` + `installStrategicOrderRecord`
    + `m::replaceOwnerTask` pipeline rather than maintaining a second copy of
    Kind 7–14 logic.
- **Verification (pure-native regression & unit tests; zero `CMD1` wire changes; `live_equivalence`/`live_replacement` remain unpromoted):**
  - Added `testUnifiedStrategicFallbackAndItemCollection` in
    `tests/native-wizard-wzd-ai-test.cpp` verifying both non-`ownerSources`
    fallback Kind 8 PoP installation (`CMD1` roundtrip intact) and
    `strategic.enabled == false` map item collection without order installation.
  - Passed `pe32-doors-traps-ai-test`, `native-wizard-wzd-ai-test`,
    `native-owner-sources-test` (631 checks, golden digest `5080387155167994587`),
    `native-wizard-encounter-test` (379,171 checks, 5,120 frames, 116 CMD1
    restores, golden digest `4107452805430781545`), `native-multi-wizard-test`,
    `native-campaign-mission-test`, `native-realm-battle-test` (6 realms, 1,536
    ticks), `native-wizard-spellbook-test`, `tests/test-pe32-micro-diff.py` (all
    34 mechanics + Celtic/Greek/Medieval AI & unmodified Level 1 parity), and
    `./tools/original-manifest.sh verify` (`2,927/2,927`).

## Standalone PE32 Task Kind 10 `EvadeDetection` (`0x00437ce0` / `0x00438828` / `0x00438a00` / `0x0040ee06`) LOS-Breaking Stealth Task (`apps/command-session/{native_wizard_state.hpp,native_owner_group_planner.cpp}`, `apps/native-encounter/strategic_ai.cpp`, `tests/native-wizard-wzd-ai-test.cpp`), 2026-12-23

Closed the final remaining `brain0` strategic task family (`Kind 10 EvadeDetection`)
verified against No-CD `Chaos.exe` (`40209ca7`) `.text` (`0x0040ee06` `+0x946`
weight dispatch, `0x00438828` duration `exponential(100) + travel + 100`,
`0x00438a00` execution/abort, `0x00438b90` preparation), decoupling `EvadeDetection`
from Kind 12 Retreat:

- **Kind 10 `Brain.dat` scoring, lifetime, and telemetry (`apps/command-session/{native_wizard_state.hpp,native_owner_group_planner.cpp}`):**
  - Added transient `kind10Installs` telemetry counter on `NativeStrategicState`
    (zero `CMD1` wire changes; `ord.kind == 10` was already admitted by `ord.kind <= 14`).
  - Wired Kind 10 into `campaignTaskLifetime` (`travel + 100`, exact `0x00438828`),
    `scoreNativeCampaignTask` (falling back to 71-dim model key `12` when shipped
    `Brain.dat` omits key `10`), `hasProtectedStrategicOrderForMembers`, and
    `competingStrategicFloor`.
- **LOS-breaking concealment search & Kind 12 decoupling (`apps/native-encounter/strategic_ai.cpp`):**
  - Added `cellObservedByAnyHostile`, `isActorDetectedByHostile`, and
    `findConcealedEvadeDestination` using the engine's exact PE32 3D voxel raycast
    and observation-point checker (`cs::nativeCellObservedByOwner`) plus
    danger-weighted multi-hop regional A\* (`probeNativeCampaignTailMetrics`) to
    locate reachable, low-danger, LOS-broken concealment cells across both
    connected/nearby `.nod` regions and local cover offsets.
  - Wired standalone Kind 10 into `campaignStrategicTaskDuration` (`exp(100) + travel + 100`),
    unified `ownerSources` Evaluator `2` (`evaluateStrategicCandidatesForMembers`),
    standalone AI wizards (`advanceStrategicWorldAndWizards`), `executeStrategicOrderTick`
    (completes once concealed at destination; aborts on melee engagement or newly
    exposed destination), `blocksMergePartner`, `services.cleanup` urgent replan,
    and legacy `advanceStrategicTaskFamilies`.
  - Decoupled Kind 12 Retreat back to `Retreat` weight alone so full-health
    evasive wizards/squads (`EvadeDetection > 0, Retreat == 0`) proactively break
    enemy sightlines via Kind 10 without needing injury.
- **Verification:**
  - Added `testStandaloneKind10EvadeDetection` in `tests/native-wizard-wzd-ai-test.cpp`
    verifying Kind 10 `Brain.dat` scoring & `0x438828` duration, full-health
    evasive wizard Kind 10 installation to a `!nativeCellObservedByOwner`
    LOS-broken cell (`kind12Installs == 0`, `CMD1` roundtrip), unified
    `ownerSources` Kind 10 binding, and `EvadeDetection == 0` refusal.
  - Passed `pe32-doors-traps-ai-test`, `native-wizard-wzd-ai-test`,
    `native-owner-sources-test` (631 checks, golden digest `5080387155167994587`),
    `native-wizard-encounter-test` (379,171 checks, 5,120 frames, 116 CMD1
    restores, golden digest `4107452805430781545`), `native-multi-wizard-test`,
    `native-campaign-mission-test`, `native-realm-battle-test`,
    `tests/test-pe32-micro-diff.py` (all 34 mechanics + 6 Celtic/Greek/Medieval
    AI & unmodified Level 1 parity), and `./tools/original-manifest.sh verify`
    (`2,927/2,927`).

## Unified PE32 `brain0` Scheduler & Dynamic Group Split/Merge Across Kinds 6–14 (`apps/command-session/{native_state.hpp,native_owner_planner.{hpp,cpp},native_owner_group_planner.cpp,native_owner_sources.{hpp,cpp}}`, `apps/native-encounter/{strategic_ai.{hpp,cpp},wizards.cpp,wizards_ai.cpp}`, `tests/native-wizard-wzd-ai-test.cpp`), 2026-12-23

Unified all `Brain.dat` strategic task families (Kinds 6, 7, 8, 9, 11, 12, 13, 14)
under the single PE32 `advanceOwnerBrainDriver` (`0x415c40`) count-mode budget
loop and `advanceOwnerSourceDecision` (`0x423590` stages `0..4`) dynamic squad
split/merge competition with zero `CMD1` wire-format changes:

- **Unified `ownerSources` `brain0` evaluation, binding, and execution (`apps/command-session/{native_state.hpp,native_owner_planner.{hpp,cpp},native_owner_group_planner.cpp,native_owner_sources.{hpp,cpp}}`):**
  - Added transient `NativeStrategicCandidate`, `NativeStrategicEvaluatorServices`,
    and `NativeStrategicSourceServices` hooks onto `NativeOwnerProposalEvaluation`
    and `NativeWizardSourceServices` (keeping non-strategic mixed/ordinary labs
    100% unchanged and preserving exact `CMD1` roundtrip compatibility).
  - Wired Evaluator `MixedCure` (`2`) inside `updateNativeOwnerGroupPlanner` to
    emit scored Kind 7–14 candidates head-to-head against Kind 6 (`MixedHostile`)
    and Fallback (`MixedFallback`) inside `advanceOwnerTaskSelection` /
    `advanceOwnerTaskReplanning` across every `0x423590` proposal stage
    (unchanged `stage 0`, merged `stage 2`, split `stage 4`).
  - Bound winning Kind 7–14 orders directly onto `ownerSources`' unified serial
    sequence (`s.nextSerial++`, `fallbackActive`, `replanning->previous`,
    `bindOwnerSourceTask`, `s.driver->execution`), enforcing full task lifecycle
    conservation (`retirements + active + wizardInstalls == nextSerial - 1`) and
    executing Kinds 6–14 inside `advanceOwnerBrainDriver`'s `lower.execute` loop.
  - Enabled dynamic mid-battle merges (`winner == 2`, `mergeOwnerSources`) and
    Pareto-improving strategic splits (`winner == 4`, `splitOwnerSource` +
    `splitReplanRoot` independent replanning) while protecting PoP-stationed
    holders and retreating units from merge absorption (`blocksMergePartner`)
    and keeping wizard `brain1` roots at the highest priority end of
    `pendingRoots` so urgent ordinary squads never starve boss spellcasting.
- **Strategic AI refactor (`apps/native-encounter/{strategic_ai.{hpp,cpp},wizards.cpp,wizards_ai.cpp}`):**
  - Split world item pickup, PoP telemetry, and standalone AI wizard defense
    (`advanceStrategicWorldAndWizards`) from the unified `ownerSources` squad
    callbacks (`buildNativeStrategicSourceServices`), removing the parallel
    sidecar `brain0` scheduler pass for `ownerSources` battles.
- **Verification:**
  - Added `testUnifiedBrain0SchedulerAndDynamicSplitMerge` in
    `tests/native-wizard-wzd-ai-test.cpp` verifying unified serial binding &
    `CMD1` roundtrip, dynamic mid-battle merge (`merges >= 1`), dynamic
    mid-battle split across PoP objectives (`splits >= 1` + independent
    detached root), and PoP-holder merge protection.
  - Passed `pe32-doors-traps-ai-test`, `native-wizard-wzd-ai-test`,
    `native-owner-sources-test` (631 checks, golden digest `5080387155167994587`),
    `native-wizard-encounter-test` (379,171 checks, 5,120 frames, 116 CMD1
    restores, golden digest `4107452805430781545`), `native-multi-wizard-test`,
    `native-campaign-mission-test`, `native-realm-battle-test`,
    `tests/test-pe32-micro-diff.py` (all 34 mechanics + 6 Celtic/Greek/Medieval
    AI & unmodified Level 1 parity), and `./tools/original-manifest.sh verify`
    (`2,927/2,927`).

## Wire Full PE32 `0x0040B420` / `0x0040EBA0` / `0x0040EC70` Spellbook AI Evaluators into Pure-Native `strategic_ai.cpp` (`game/simulation/{pe32_doors_traps_ai.hpp,pe32_spell_ai_scoring.{hpp,cpp}}`, `game/CMakeLists.txt`, `apps/native-encounter/strategic_ai.cpp`, `apps/command-session/native_owner_sources.cpp`, `tests/{pe32-doors-traps-ai-test.cpp,native-wizard-wzd-ai-test.cpp}`, `research/runtime/pe32-doors-traps-ai-formulas.md`), 2026-12-23

Replaced all remaining flat tactical spell priority constants in
`apps/native-encounter/strategic_ai.cpp` (`selectFullWizardTacticalPlan`) with
exact static PE32 `Chaos.exe` (`40209ca7`) `0x0040B420` / `0x0040EBA0` /
`0x0040EC70` / `0x0040EE3C` evaluators across the full spellbook:

- **Qt-free, Wine-free PE32 spellbook AI scoring engine (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}`, compiled into `mnm-pe32-doors-traps-ai`):**
  - Implemented `pe32AiEvalGroupMetric` (`0x0040B420`, all 31 `OG_*`/`EG_*`/`WA_*`
    slots used by `reconstruction/creature-ai/owner_campaign_*.cpp`, including
    exact PoP mana gain `33` per unit at `0x0040B7B6`, illusion `%` at
    `0x0040C6C6`, non-illusion wizards at `0x0040B8B2`, and `WA_WIZARD_HEALTH` at
    `0x0040DC90`) and `pe32AiCombineGroupFactors` (`0x0040EBA0`).
  - Added `onPowerPoint` and `isIllusion` to `Pe32AiCreatureMetrics` and
    implemented dedicated PE32 evaluators for every spell family: Cure (`41`),
    Iron Skin (`74`), Invisibility (`85`), Blood Lust (`42`), Scythian Bow (`78`),
    Ornithopter (`84`), Excalibur (`83`), Haste (`82`), Teleport (`55`), Gorgon
    Stare (`46`), Subversion (`54`), Earthbind (`44`), Levitate (`80`), Lure
    (`50`), Fireball (`71`), Chain Lightning (`87`), Lightning (`72`), Magic Sphere
    (`73`), Fire (`58`), Super Fireball (`62`/`89`), Meteor Shower (`34`), Storm
    Lightning (`88`), Pestilence (`65`), Judgement (`81`), Bury (`38`),
    Disenchant (`43`), Terror (`76`), Magic Mist (`77`), Sloth (`68`), Tornado
    (`75`), Gooey Blob (`33`), Tangle Vine (`35`), Totem of Life (`69`), Guardian
    (`70`), Totem of Fear (`91`), Lorelei (`92`), Lucifer's Farewell (`79`),
    Unsummon (`60`), and Illusion (`86`).
- **Unified PE32 `[-1.0, +1.0]` tactical scoring in `apps/native-encounter/strategic_ai.cpp`:**
  - Wired all 39 non-summon + summon spell evaluators onto the single PE32
    `[-1.0, +1.0]` scale via `pe32AiScoreSpellCast` (`0x0040EC70`, mana delay = 0
    for ready casts, `spells.cfg` `AI_Adjustment` prior) and
    `pe32AiApplyPersonalityBias` (`0x0040EE3C`), preserving exact `0x0040F1B0`
    species scoring, `0x00414180`/`0x00413940`/`0x00412630` spatial aimers, and
    boss survival/personality invariants.
  - Hardened `splitReplanRoot` cleanup in
    `apps/command-session/native_owner_sources.cpp` so a detached split source
    whose member dies/subverts before replanning clears `splitReplanRoot` cleanly.
- **Verification & scope boundary (`live_equivalence` and `live_replacement` remain unpromoted; static PE32 rules + pure-native headless tests only):**
  - Extended `tests/pe32-doors-traps-ai-test.cpp` (`testPe32SpellbookAiScoring`)
    and `tests/native-wizard-wzd-ai-test.cpp` (`testPe32FullSpellbookAiEvaluators`).
  - Passed `pe32-doors-traps-ai-test`, `ai-decision-profile-test`,
    `native-wizard-wzd-ai-test`, `native-campaign-mission-test`,
    `native-realm-battle-test`, `native-wizard-spellbook-test`,
    `native-multi-wizard-test`, `pure-native-spell-artifact-parity-test`,
    `verify-pe32-all.py --media working/game-nocd --with-tests --with-manifest --strict`,
    `audit-s8-readiness.py --media working/game-nocd --strict`, and
    `./tools/original-manifest.sh verify` (`2,927/2,927`).

## Remaining Spell Families, Greek/8 Realm, Water Fall, EVT Door Traversal (`34/34` `--compare-fine` PE32 Micro-Diff Parity) & Curated `--suite visual-smoke` (`7/7`) (`apps/command-session/{CMakeLists.txt,native_providers.cpp,native_wizard_state.hpp,runtime.cpp}`, `apps/native-encounter/{campaign_mission.cpp,campaign_mission_doors.cpp,combat.cpp,combat_damage.cpp,encounter.hpp,pe32_parity_dump_main.cpp,realm_battle.cpp,realm_battle_mps_terrain.cpp,realm_map.cpp,region_stitch.cpp,spell_catalog.cpp,spell_catalog_delivery.cpp,spell_catalog_effects.cpp,spell_catalog_terrain_lightning.cpp}`, `tools/verify-pe32-micro-diff.py`, `tests/{test-pe32-micro-diff.py,native-wizard-spellbook-test.cpp,pure-native-spell-artifact-parity-test.cpp}`), 2026-12-22

Expanded the headless live Wine `Chaos.exe` (`40209ca7`) vs. Native `--compare-fine`
micro-diff suite from 22 to **34 scenarios** (+12 covering remaining unverified
`Pe32SpellHandlerKind` families `Cure`, `Bury`, `Earthbind`, `Gorgon Stare`,
`Subversion`, `Unsummon`, `Raise Dead` corpse revival, `Chain Lightning`, and
`Pestilence`, plus the third campaign realm `Greek/8` Colchis Palace, water
fall/drowning, and `GP02 Lucan cell door` EVT door opening/traversal), fixed
twelve VA-verified `Chaos.exe` parity bugs surfaced by live Wine comparisons
(**12/12 new + 5/5 touched prior regression checks `EXACT_MATCH` with `0`
divergences**), and verified the curated **`--suite visual-smoke` (`7/7`)**
visual/audio/HUD oracle contact sheet cleanly:

- **Twelve live-exposed `Chaos.exe` (`40209ca7`) engine parity fixes:**
  1. **Exact `Creature::ComputeFallDamage` (`0x00513c20..0x00513cbc`, `native_providers.cpp`, `combat.cpp`):**
     Replaced placeholder fall-damage lambdas with exact waterline immunity
     (`landZ <= waterline` -> 0 dmg), `min(10, startZ - landZ) * weight`, and
     `*2` multiplier when landing tile `TTD[tile]+0xf0 != 1`.
  2. **Autonomous target acquisition & `chooseRoamRegion` (`0x005210e0 -> 0x00523870`, `combat.cpp`, `realm_battle_mps_terrain.cpp`, `realm_map.cpp`, `campaign_mission.cpp`, `encounter.hpp`, `apps/command-session/CMakeLists.txt`):**
     Removed spurious `behavior == 1` guard in `ownerWork` target acquisition
     and wired VA-reconstructed `chooseRoamRegion` (`strategy.cpp`) with exact
     `0x004e1380` `insideInnerRadius` and MPS `parameters[3..5]` (`roamRange`,
     `roamKind`, `flag704`, `0x004f05da..0x004f060d`).
  3. **Targeted spell timing & effects (`spell_catalog.cpp`, `spell_catalog_delivery.cpp`, `spell_catalog_effects.cpp`, `spell_catalog_terrain_lightning.cpp`, `combat_damage.cpp`, `native_providers.cpp`, `combat.cpp`):**
     - `Earthbind` (`44`, `0x0048b722 -> 0x00520fe0`): 4-tick `EffectType 0x4a`
       warmup, 0 PRNG, 0 direct damage, no `block71c=1`.
     - `Gorgon Stare` (`46`, `0x0048c49a -> 0x00499680 -> 0x0050d060`): 17-tick
       `EffectType 0x43` warmup, 0 PRNG, `Creature::Stun(5000/MR, mode=1)`
       without touching `status8cd`; unlocked `mode <= 3` in `Combat::stun`,
       wired `ExecutionServices::restoreColor` and `ActionCallbackServices::drainForm`
       (fixing `std::bad_function_call` when stone stun ends), and updated
       `Disenchant` to clear `mode == 1`.
     - `Subversion` (`54`, `0x0048be83 -> 0x0048bfa1`): 15-tick `EffectType 0x50`
       warmup and resist roll on `c.native.random` (`0x006e1ac8`).
     - `Unsummon` (`60`, `0x0048c4b1 -> 0x0051e820`): 23-tick `LOF_PARTICLE`
       warmup, rejects `status8cd == -1`, sets `status8cd = -1` (ColorEffect 8
       20-tick fade-out) + exact mana refund.
     - `Chain Lightning` (`87`, `0x0048dd6f -> 0x0048f120 -> 0x0048f3cd`):
       per-hop arrival (`cast+5` primary, `+6` per bounce), `DamageDecay = 10`,
       stops when `damage <= 2`.
     - `Pestilence` (`65`, `0x0048d85b -> 0x00490795 -> 0x004908a0 -> 0x00490d16`):
       11-tick rise warmup, 13-tick pulse cadence, solid 8-tile totem column
       blocking ballistic LOS/movement, tests all living creatures against
       `Intelligence` via `c.native.random`, sets `status114 = 2` with 0 direct
       damage/poison.
  4. **`SPELL_52` Raise Dead in-place corpse revival (`0x0048c67f -> 0x0048ca26 -> 0x00518140..0x005183cf`, `runtime.cpp`, `native_providers.cpp`, `native_wizard_state.hpp`, `spell_catalog_delivery.cpp`, `combat.cpp`):**
     Allowed `SPELL_52` cast commands targeting active corpses (`hp == 0 &&
     (corpseA || corpseB)`), used unconditional `LOF_THROWCAST` (`6u`), and
     implemented exact two-phase `Creature::Resurrect`: Phase 1 transfers
     ownership and runs 12-tick `MaintenanceAnimation::owner` (`animation8bd`),
     and Phase 2 (`ev == 2`) revives in-place with `(maxHp * (75 - corpseB * 18)) / 100`
     HP, sets `m.random98 = 1` (`0x00509ec9` per-tick PRNG draw) and `physical = 1`
     (no second corpse), enters `behavior = 1`, and plays reverse death stand-up
     (`action = 22`) for non-Skeleton/Zombie/Wraith species.
  5. **Campaign EVT Door geometry & opening (`campaign_mission_doors.cpp`):**
     Fixed `inst.maxCorner.z = std::max(arenaMin.z, arenaMax.z)` (preventing
     4-tall doors from collapsing to 1 tile tall) and cleared `targetKind = 0u`
     + door flags (`0x4180u`) when opening map-authored doors (`closedTileKind == 0`).
  6. **Multi-block `.MPS` stitching, amphibious spawns & wizard ANI preservation (`region_stitch.cpp`, `campaign_mission.cpp`, `realm_battle.cpp`, `pe32_parity_dump_main.cpp`):**
     Stitched multi-block `.MPS` files once per section in column-major order,
     placed MPS wandering creatures directly at `mc.position` when legal,
     preserved `"Wizard1"` ANI for explicit `_start.wzd`/`_tutwiz.wzd` overrides,
     and fixed dormant wizard prefix shifting in `resolveActiveSlotIn`.
- **Verification & Remaining Scope Boundaries (`live_equivalence` / `live_replacement` remain unpromoted):**
  - Live Wine `Chaos.exe` (`40209ca7`) vs Native `--compare-fine`:
    - **12/12 new scenarios `EXACT_MATCH` (`0` divergences):** `celtic1_spell_cure`
      (`35/35`, `8/8` PRNG), `celtic1_spell_bury` (`45/45`), `celtic1_spell_earthbind`
      (`45/45`), `celtic1_spell_gorgon_stare` (`45/45`), `celtic1_spell_subversion`
      (`45/45`, `10/10` PRNG), `celtic1_spell_unsummon` (`35/35`, `8/8` PRNG),
      `celtic1_spell_raise_dead` (`75/75`, `46/44` PRNG),
      `celtic1_spell_chain_lightning` (`40/40`, `11/11` PRNG),
      `celtic1_spell_pestilence` (`50/50`), `celtic1_water_drowning` (`50/50`),
      `greek8_colchis_sim` (`35/35`, `0/0` PRNG), and `greek8_evt_door_open`
      (`95/95`, sub-tile pixel-exact doorway walk-through).
    - **5/5 touched prior regression scenarios `EXACT_MATCH` (`0` divergences):**
      `medieval1_carbonek_sim`, `celtic1_hazard_gooey_blob`,
      `celtic1_hazard_lightning`, `celtic1_evt_trap_collapse`, and
      `celtic1_fireball_impact`.
  - Curated visual/audio/HUD oracle `--suite visual-smoke`: **`7/7` captured,
    `0` errors** (`celtic1_opening`, `celtic1_roof_cut`, `celtic1_hermes_dialogue`,
    `greek1_palette`, `medieval1_palette`, `celtic1_pause_menu_save_load`,
    `celtic1_camera_rotation`), contact sheet visually verified clean.
  - All 11 `apps/native-encounter` C++ test suites, `qt-shell` (`pure-native-campaign-auditor`)
    build, all 6 Python PE32/oracle suites (`test-pe32-micro-diff.py` covering all
    34 scenarios, `test-pe32-init-parity.py`, `test-pe32-los-projectile-physics.py`,
    `test-pe32-spell-handlers.py`, `test-differential-oracle.py`,
    `test-differential-oracle-filmstrip.py`), and `./tools/original-manifest.sh verify`
    (`2,927/2,927`) passed.
  - Remaining boundaries: `live_equivalence` and `live_replacement` remain
    unpromoted pending multi-tick rival strategic AI (`0x006a29d8`) and broader
    end-to-end campaign mission parity.
## Multi-Hop PE32 Regional A* Path Probes for `Brain.dat` Kinds 7–14 (`apps/command-session/{native_owner_planner.hpp,native_owner_group_planner.cpp}`, `apps/native-encounter/strategic_ai.cpp`, `tests/native-wizard-wzd-ai-test.cpp`), 2026-12-23

Replaced the straight-line Chebyshev distance and single-region danger estimates
used to score `Brain.dat` campaign tasks (Kinds 7, 8, 9, 11, 12, 13, 14) with
multi-hop PE32 regional A* path probes matching `owner_campaign_candidates.cpp`:

- **Shared `const`-safe PE32 regional A* probe (`apps/command-session/{native_owner_planner.hpp,native_owner_group_planner.cpp}`):**
  - Added `probeNativeCampaignTailMetrics(c, p, owner, members, destination, dangerPenalty, expansionCap)`
    running indexed `O(E log V)` A* over `c.native.regions` using exact
    `regionConnectionAdmitted` (footprint width/height/flying/water clearances),
    `regionHeuristic`, `regionDanger`, `dangerPenalty` edge cost
    (`cost * (danger * 10 + 1)`), and per-member max `ownerTaskTravelTime`
    (`0x431ce0`), mean accumulated path danger (`unknown_18 / count`), max path
    risk, local `<= 5`-tile movement-admitted region snapping (matching
    `lookupNavigationRegion` so air-only forest canopy `.nod` nodes never
    hijack ground destinations), and explicit `reachable == false` detection
    when the connected component is exhausted.
  - Wired into `competingStrategicFloor` (including Kind 7 Cautious Attack,
    skipping unreachable PoPs/targets across walls/water barriers) and unified
    out the duplicate Chebyshev helper.
- **Kinds 7–14 wiring & walled-map retreat fallback (`apps/native-encounter/strategic_ai.cpp`):**
  - Wired `probeNativeCampaignTailMetrics` across Kind 7 (Cautious Attack),
    Kind 8 (Occupy PoP), Kind 9 (Collect Item/Food), Kind 11 (Scout), Kind 12
    (danger-weighted Retreat), Kind 13 (Effect/Totem/Hazard Escape), and Kind 14
    (Guard Wizard), filtering unreachable targets across maze walls and water
    barriers.
  - Added connected-region Kind 12 retreat fallback (`regionConnectionAdmitted` +
    lowest `regionDanger`, tie-break farthest from threat, matching
    `owner_campaign_candidates.cpp` `collectRetreatRegions`/`safestRetreat`)
    when a unit is backed against a wall or river.
- **Verification:**
  - Added `testRegionalAStarTaskProbes` in `tests/native-wizard-wzd-ai-test.cpp`
    verifying U-shaped multi-hop maze detour travel (>2x Chebyshev), air-only
    water-barrier unreachability for ground units vs reachability for fliers,
    danger-weighted A* routing around high-danger bridge regions, and air-only
    forest canopy node skipping for ground destinations.
  - Passed `pe32-doors-traps-ai-test`, `native-wizard-wzd-ai-test`,
    `native-owner-sources-test` (golden digest `5080387155167994587`),
    `native-multi-wizard-test`, `native-campaign-mission-test`,
    `native-realm-battle-test`, `tests/test-pe32-micro-diff.py` (all 22
    mechanics + all 6 Celtic/Greek/Medieval AI parity scenarios + Level 1 parity),
    and `./tools/original-manifest.sh verify` (`2,927/2,927`).

## Full Unmodified Level 1 (`CelticScript1.CFG`) Live `Chaos.exe` vs Native Parity Across Difficulties 1–3 (`apps/native-encounter/{combat.cpp,strategic_ai.cpp,campaign_mission.{hpp,cpp},campaign_mission_actions.cpp,pe32_parity_dump_main.cpp}`, `runtime/differential-oracle/oracle_observer.c`, `tools/{pe32_oracle_v4.py,verify-pe32-micro-diff.py}`, `tests/{native-campaign-mission-test.cpp,test-pe32-micro-diff.py}`), 2026-12-23

Ran the actual unmodified shipped `CelticScript1.CFG` (*The Forest of Pain*)
side-by-side in live NoCD `Chaos.exe` (`40209ca7`) vs Native across all three
campaign difficulties (Apprentice D1, Adept D2, Wizard D3)—covering Cornelius's
opening fight, `EVENT_2` trap cadence, Hermes dialogues (`EVENT_3/4/8`),
attacking `Redcap3_1` on `CF52 PoP`, `EVENT_18`/`EVENT_19` bridge collapse,
and pushing to Camulos (`EVENT_7`, `EVENT_15`, `EVENT_9..14`, `EVENT_20`,
`EVENT_16`/`EVENT_17`/`EVENT_21`)—closed the remaining Level 1 aggro, kiting,
displacement, trigger, and boss-portal parity bugs, and added permanent
`--scenarios level1` live parity checks:

- **PE32 Differential Oracle v4 extensions (`runtime/differential-oracle/oracle_observer.c`, `tools/{pe32_oracle_v4.py,verify-pe32-micro-diff.py}`, `apps/native-encounter/pe32_parity_dump_main.cpp`):**
  - Added `ORACLE_REC_EVT_TRANSITION = 25u` logging every EVT `state`/`remainingActions`
    transition on `0x006f3a70`, raised simulation/camera record caps for 900-tick
    runs, added `difficulty` selection (`RADIOBUTTON_2..4`), O(1) incremental
    `MNMORCL1` tail polling, and `auto_dismiss_dialogue` (with 1s tick-stall
    fallback for closing cutscene/dialogue cards) in `pe32_oracle_v4.py`.
  - Added `LEVEL1_PARITY_SCENARIOS` (`--scenarios level1`:
    `celtic1_full_unmod_d2`, `celtic1_full_unmod_d3`, `celtic1_full_unmod_d1_boss`)
    and `evaluate_level1_parity_invariants()` to `tools/verify-pe32-micro-diff.py`.
- **Five live-exposed Level 1 parity fixes (reconciled atop `49a7f8309`'s `PostPause` & EVT area-box fixes):**
  1. **`ownerWork` pursuit transitions (`Chaos.exe` `0x005210e0`, `apps/native-encounter/combat.cpp`):**
     Removed spurious `a.ai.behavior == 1u` / `a.ai.motion` gates on target
     acquisition (keeping them on idle roaming only, and guarding active `b=3`/`b=9`
     on the same target), so `Redcap2_1`, `Redcap3_1`, and `Redcap5_1` transition
     from ranged (`b=10`) / recoil (`b=11`) into `b=3` pursuit matching `Chaos.exe`.
  2. **Kiting ranged attack-order preservation (`apps/native-encounter/combat.cpp`):**
     Re-queued `CreatureOrder{kind=3, target=savedTarget}` in `f.ranged.prepareResponse`
     when a kiting unit (`rangedStyle == 2`, e.g. Brownie) steps back while
     attacking so it resumes fighting instead of dropping to idle/flee across the map.
  3. **Kind-8 PoP alliance & friendly-displacement isolation (`apps/native-encounter/strategic_ai.cpp`):**
     Restricted `cellCanTriggerFriendlyDisplacement` to same-owner wizards and
     checked `isAllied(...)` in `powerPointHeldByOtherFriendly` / `enemyHeld`,
     preventing Camulos's `Redcap on hard 1/2` from misclassifying or displacing
     allied Wandering `Redcap3_1` (`b=13`) off `CF52 PoP`; bounded Kind-11 Scout
     targets to local regions (`3 <= d <= 16`) and canceled Kind-11 immediately
     when a hostile is sighted.
  4. **Automatic 25-tick non-player portal exit (`Chaos.exe` `0x004933d0..0x004934b0`, `apps/native-encounter/campaign_mission.{hpp,cpp}`, `campaign_mission_actions.cpp`):**
     Opening a `PORTAL` on a non-player `PortalCharacter` (e.g. `EVENT_16` on
     defeated `Camulos`) schedules `exitActorThroughPortal` (`EXITED_FROM_BATTLE`)
     after 25 ticks, automatically firing `EVENT_17` (final threat) and `EVENT_21`
     (`+40 XP`).
  5. **Unbound creature EVT projection & clockwise deploy ring (`apps/native-encounter/campaign_mission.cpp`):**
     Projected living unbound creatures (summons/MPS wandering) into
     `ScenarioWorldView` so spatial `TriggerTarget = CREATURE_TYPE` triggers
     (`EVENT_18` Bridge Collapse) match player summons; ordered `findLegalStandNear`
     cardinals clockwise `(+x, +y, -x, -y)` matching `Redcap on hard 1 = [24,57,5]`
     and `Redcap on hard 2 = [23,58,5]`.
- **Verification & Remaining Scope Boundaries (`live_equivalence` / `live_replacement` remain unpromoted):**
  - Live NoCD `Chaos.exe` (`40209ca7`) vs Native: **3/3 `LEVEL1_PARITY_PASS`**
    (`celtic1_full_unmod_d2` 650t, `celtic1_full_unmod_d3` 860t, `celtic1_full_unmod_d1_boss`
    900t), plus live `--scenarios all-with-ai --compare-fine` regression check.
  - Automated suites on the combined `master`-reconciled tree: `scenario-runner-test`,
    `pe32-evt-vm-test`, `native-campaign-mission-test` (including new
    `testLevel1UnmodifiedParityRegressions`), `native-wizard-wzd-ai-test`,
    `native-realm-battle-test`, `native-multi-wizard-test`,
    `native-region-stitch-test`, `native-wizard-spellbook-test`,
    `test-pe32-micro-diff.py`, and `./tools/original-manifest.sh verify` (`2,927/2,927`).
  - Scope boundaries: `celtic1_full_unmod_*` validates unmodified Level 1
    behavior/EVT/combat invariants across 650–900 ticks (exact sub-tile PRNG
    lockstep remains scoped to the `--scenarios all` micro-diff suite because
    live dialogue dismissal adds small wall-clock variance); `live_equivalence`
    and `live_replacement` stay unpromoted.

## Exhaustive 37/37 Campaign Region Tick-1 PE32 Init-Parity Zero-Divergence Closure (`assets/scenario_script.cpp`, `game/simulation/scenario_runner.{hpp,cpp}`, `reconstruction/creature-ai/owner_campaign_mana.cpp`, `apps/command-session/native_wizard_state.cpp`, `apps/native-encounter/{encounter.hpp,campaign_mission.{hpp,cpp},campaign_mission_actions.cpp,combat_world_artifacts.cpp,pe32_parity_dump_main.cpp,realm_battle_mps_terrain.cpp,region_stitch.cpp,spell_catalog.cpp}`, `runtime/differential-oracle/oracle_observer.c`, `tools/{pe32_oracle_v4,verify-pe32-init-parity,verify-pe32-micro-diff}.py`, `tests/{scenario-runner-test,native-campaign-mission-test}.cpp`), 2026-12-23

Drove the exhaustive **37/37 campaign region tick-1 PE32 init-parity verifier**
(`tools/verify-pe32-init-parity.py`, `Chaos.exe` `40209ca7` under Wine vs
pure-native `native-pe32-parity-dump`) from `1,665` baseline divergences down to
**literal `0` divergences across all 37/37 campaign regions** (9 Celtic + 12
Greek + 16 Medieval) and all 4 static engine tables — verifying **`789`
creatures** (including all **`94` wizards**: `37` Cornelius + `57` rival
wizards), **`646` world objects** (including all **`153` Places of Power** and
`493` artifacts/chests/food/mana sprites), **`3,880` EVT script events**, **`28`
species**, **`7` HTH/LRC matrices**, **`103` spells**, and **`123` object
specs** with zero tolerance:

- **Wine oracle & verifier fidelity fixes (`oracle_observer.c`, `pe32_oracle_v4.py`, `verify-pe32-init-parity.py`, `verify-pe32-micro-diff.py`):**
  - Staged per-region `.wzd` files (`_startGREEK.wzd`/`_startMEDIEVAL.wzd` ->
    `_start.wzd` when no explicit `player_wzd` override is passed, and
    `<Realm><rid><0..9>.wzd` -> `Celtic1<0..9>.wzd`) during region swaps so
    `Chaos.exe` `Effect 0x40` (`0x0048f9ed..0x0048fab0`) spawns all `57` rival
    wizards authentically under Wine while honoring `player_wzd` overrides in
    `verify-pe32-micro-diff.py` (`medieval1_carbonek_sim`); normalized wizard
    species `{0, 24, 25, 26} -> 0` in the init verifier so all 7 wizard stats
    (`hp`, `maxHealth`, `manaFp8`, `maxMana`, `magicResist`, `bravery`,
    `onPoP`) are strictly compared on every rival wizard.
  - Synchronized `Chaos.exe` `g_battleRandomSeed` (`0x00656624`) to the
    overridden PRNG seed at `0x004709be` so `Map::GenerateRegion`
    (`0x00470b53 -> 0x004eda90 -> 0x0052ff93`) stitches identical random map
    sections to native `stitchCampaignRegion`.
- **Real `Chaos.exe` (`40209ca7`) engine parity bugs fixed:**
  1. **EVT VM fidelity (`assets/scenario_script.cpp`, `game/simulation/scenario_runner.{hpp,cpp}`, `pe32_parity_dump_main.cpp`):**
     Case-sensitive `"True"` check for `Valid = ...` (`0x0055aa49..0x0055aa73`,
     fixing `Celtic_R9 EVENT_65`); roster-driven `SpeakerStatus` default
     `ALIVE_IN_BATTLE` (`0x00566b53..0x00566c83`); inline deployment visibility
     during `CheckEvents` (`0x00564e90`); same-tick `PostPause`/`SoundDelay`
     decrement (`0x0046b90b -> 0x0046b915`); `EventType = COMMAND (1)` gated on
     `elapsedTicks % 20 == 0` (`0x005651fd..0x0056520d`); `Minimum/MaximumHealth`
     and `Minimum/MaximumMana` evaluated as `0..100` percentages; `SafeArmy`
     exclusion in `TriggerLocation` (`Medieval_R15 EVENT_26..33`); open
     `DIALOGUE` events preserved at `state = 1` on tick 1 in init dumps.
  2. **Wizard constructor defaults & mana scaling (`realm_battle_mps_terrain.cpp`, `spell_catalog.cpp`, `native_wizard_state.cpp`, `owner_campaign_mana.cpp`, `campaign_mission.hpp`, `campaign_mission_actions.cpp`):**
     Exact `Wizard::Wizard` defaults (`0x005909eb..0x00590a2b`: `MaxMana=50`,
     `ControlLimit=25`, `MagicResistance=50`, `Intelligence=50`); clean
     `MaxMana = 0` support (`Medieval43` Ambrosius, `Medieval82` Lucan);
     `InstalledMissionLoadOptions::startingMana = 0` (use full `.wzd` `MaxMana`
     unless explicitly overridden); EVT `DEPLOYMENT InitialMana` scaled as
     `0..100` percentage of `maxMana` (`Medieval_R16 ChaosOverlord`).
  3. **Multi-block MPS/EVT stitching & exact `mainRng` deployment sequence (`region_stitch.cpp`, `encounter.hpp`, `realm_battle_mps_terrain.cpp`, `campaign_mission.cpp`):**
     Matched `Map::GenerateRegion` (`0x004ede51..0x004ee5ce`) column-first
     `(for col, for row)` emission at `sourceX == 0 && sourceY == 0` anchors,
     `0x004eefc0..0x004ef244` whole-section rotation/wrapping, class-`0x10`
     blocked-tile skip, and `2x2` creature corner shifts; matched `0x004ee3f8..0x004ee572`
     torus-wrapped multi-block `.evt` area origins (`Celtic_R3`); replaced
     synthetic PoP selection with exact `DeployArtefacts` (`0x004efc80`) ->
     `DeployPoP` (`0x004f06b0..0x004f09a0`) -> `GetWizardStartPos`
     (`0x004f09e0..0x004f0d5a`) -> Cornelius & per-wandering-creature spawn
     `+2` idle `mainRng` draws (`0x00506290 -> 0x00520790: 0x00516870 + 0x0050dbe4`) ->
     `DeployCreatures` (`0x004f0320`).
  4. **Deployment stand search & exact-cell passive pickup (`campaign_mission.cpp`, `campaign_mission_actions.cpp`, `combat_world_artifacts.cpp`, `pe32_parity_dump_main.cpp`):**
     Skipped spawning phantom `(5, 5, 2)` actors when a named `DeploymentLocation`
     is absent on the stitched map (`Greek_R5` Magic Eyes, `Greek_R12` `GL10`);
     matched `0x0051a8f0..0x0051a962` exact-cell/footprint passive pickup for
     non-chest world objects (keeping adjacent `maxDist == 1` for impassable
     chests) and prevented wizardless wandering creatures from hoarding food
     into their own inventory (`Greek_R4`, `Greek_R7`, `Greek_R12`); allowed
     `x == 0`/`y == 0` border stands (`Medieval_R5`) and same-floor (`|dz| <= 3`)
     search before far-Z roof fallback (`Greek_R4`), plus `2x2` PoP footprint
     overlap in `pe32_parity_dump_main.cpp`.
- **Verification & Remaining Scope Boundaries (`live_equivalence` / `live_replacement` remain unpromoted):**
  - **37/37 campaign regions** tick-1 init-parity diff: **`37/37` `0/0/0/0`**
    (`totalDivergences = 0`, `creatureDefs=0 hthMatrices=0 spellDefs=0 objectSpecs=0`);
    re-verified `Celtic_R3`, `Greek_R4`, `Medieval_R16` live under Wine after
    reconciling onto `master` (`0/0/0/0`).
  - **Live Wine `--compare-fine` micro-diff** (`verify-pe32-micro-diff.py`):
    re-verified `13/13` `EXACT_MATCH` (`0` divergences) prior to rebase and
    re-verified `medieval1_carbonek_sim` (`35/35`), `celtic1_food_eat`
    (`115/115`), and `celtic1_artifact_teleport_use` (`175/175`) `EXACT_MATCH`
    on the reconciled tree.
  - **All C++ & Python suites passed:** `game/` CTest `49/49`, `assets/`
    `scenario-script-loader` `1/1`, `apps/native-encounter/` CTest `13/13`
    (including `native-campaign-all-regions-endurance`), Python suites `4/4`
    (`test-pe32-init-parity.py`, `test-pe32-micro-diff.py`,
    `test-differential-oracle.py`, `test-differential-oracle-filmstrip.py`), and
    `./tools/original-manifest.sh verify` (`2,927/2,927`).
  - Remaining boundaries: tick-1 init-parity proves identical battle setup across
    all 37 regions at seed `18`; multi-tick dynamic parity beyond the existing
    micro-diff scenarios (broader Greek/Medieval dynamic combat, longer-horizon
    rival strategic AI, water/door/portal dynamics) remains future verification
    work.

## PE32 Task Kind 7 Cautious Attack (`0x00433cd0`) and Brain1 Tactical Spell-Aiming Helpers (`0x00414180`, `0x00413940`, `0x00412630`) Wired into Pure-Native Strategic AI (`game/simulation/pe32_doors_traps_ai.{hpp,cpp}`, `apps/command-session/{native_wizard_state.hpp,native_owner_group_planner.cpp}`, `apps/native-encounter/strategic_ai.cpp`, `tools/verify-pe32-doors-traps-ai-formulas.py`, `research/runtime/pe32-doors-traps-ai-formulas.md`, `tests/{pe32-doors-traps-ai-test.cpp,native-wizard-wzd-ai-test.cpp}`), 2026-12-22

Closed the remaining `brain0` strategic task family in the 6–14 range (Task Kind 7
Cautious Attack) and wired all three `brain1` spatial spell-aiming helpers from
No-CD `Chaos.exe` (`40209ca7`) into pure-native strategic AI:

- **Task Kind 7 Cautious Attack (`0x004330c0` / `0x00433cd0`, vtable `0x005c599c`):**
  - Implemented `pe32AiExecuteKind7CautiousAttack` in `game/simulation/pe32_doors_traps_ai.{hpp,cpp}`
    (Qt-free/Wine-free): danger and wizard-danger aborts (`0x52a430`, `0x52a3a0`),
    formation cohesion envelopes (`cohesionMidSq`, `wizardStandOffSq` +3 tiles behind
    screen, `meleeHoldSq`), arrival completion (`minAllSq <= 9` with empty enemy group),
    and coordinated threat-spread target allocation (`assignedThreat`, undead `/2`,
    enemy wizard `*4`/`*8`, defend-our-wizard `*4`, peel-ranged `*2`).
  - Wired Kind 7 into `apps/command-session/native_owner_group_planner.cpp`
    (lifetime `travel + 100`, `competingStrategicFloor` competition when
    `CautiousAttack > 0`, and 72-dim `Brain.dat` scoring falling back to model `6`
    when shipped `Brain.dat` omits key `7`) and `apps/native-encounter/strategic_ai.cpp`
    (exponential Kind 7 duration `exp(100) + travel + 100`, active Kind 7 execution,
    cluster-based Kind 7 scheduling, and transient `kind7Installs` telemetry with
    zero `CMD1` wire changes).
- **Brain1 tactical spell-aiming helpers (`0x00414180`, `0x00413940`, `0x00412630`):**
  - Implemented `pe32AiFindChokepointAlongPath` (`0x00414180` perpendicular corridor
    cross-section scanner), `pe32AiClusterOwnerUnits` (`0x00413940` same-`canFly`
    greedy agglomerative clustering while `distSq + (spreadA + spreadB)/2 <= 100`),
    and `pe32AiCompassDirection8` (`0x004eacc0`) + `pe32AiCollectSlothConeTargets`
    (`0x00412630` exact ±60° 3D forward cone with `0x5d85d0`/`0x5d8610` tables and
    already-slowed filtering).
  - Wired all three into `selectFullWizardTacticalPlan` (`apps/native-encounter/strategic_ai.cpp`):
    Gooey Blob (`33`) & Tangle Vine (`35`) chokepoint aiming along enemy approach paths,
    Totem of Life (`69`) wounded-ally cluster-centroid placement, Guardian (`70`) /
    Totem of Fear (`91`) / Lorelei (`92`) enemy-cluster centroid placement, and
    Sloth (`68`) ±60° cone direction & friendly-fire filtering.
- **Verification & remaining boundaries:**
  - Added 7 static `.text` byte anchors (`37/37` in `verify-pe32-doors-traps-ai-formulas.py`,
    `verify-pe32-all.py --with-tests --with-manifest --strict`: `23/23` verifiers,
    `376` `.text` anchors, `26` Python test files, `2,927/2,927` manifest).
  - Passed `pe32-doors-traps-ai-test`, `ai-decision-profile-test`,
    `native-wizard-wzd-ai-test` (`Medieval152.wzd` `CautiousAttack=100` Kind 7 install/exec,
    Sloth cone targeting & already-slowed pivot, Totem of Life & Guardian cluster centroids),
    `native-campaign-mission-test`, `pure-native-spell-artifact-parity-test` (11/11),
    `native-realm-battle-test`, `native-wizard-spellbook-test`, `native-multi-wizard-test`,
    `native-owner-sources-test` (631 checks), and `audit-s8-readiness.py --strict`
    (`0` violations across `308` files).
  - Scope boundary: static disassembly + pure-native unit/simulation verification;
    `live_equivalence` / `live_replacement` register statuses remain unpromoted.

## Late-Campaign & Multi-Wizard Boss AI Parity — PE32 `brain1` Spell Pacing, Defensive Cure/Iron Skin/Teleport/Retreat, Exponential Kind 8–14 Durations & `replaceOwnerTask` Unification, and 6/6 Live Wine AI Parity (`apps/command-session/{native_wizard_state.hpp,native_owner_group_planner.cpp}`, `apps/native-encounter/{strategic_ai.hpp,strategic_ai.cpp,wizards_ai.cpp}`, `tools/{pe32_oracle_v4.py,verify-pe32-micro-diff.py}`, `tests/{native-wizard-wzd-ai-test.cpp,test-pe32-micro-diff.py}`), 2026-12-22

Validated Greek and Medieval boss and multi-wizard AI directly against live NoCD
`Chaos.exe` (`40209ca7`) across Greek R1 (*The Base of Olympus*: Odysseus +
Lucan), Medieval R1 (*Carbonek*: 4-wizard Cornelius + Lucan + Ariadne vs
Gurgurant), and Medieval R9 (*Camelot*: Mordred), closing four live-exposed
behavioral divergences and expanding `--scenarios ai` from 3 to **6/6
`AI_PARITY_PASS`**:

- **PE32 `brain1` spell task lifetimes & holding (`apps/native-encounter/wizards_ai.cpp`):**
  - Replaced hardcoded 15-tick lifetimes and immediate post-cast retirement (as
    well as the `closestEnemyDist <= 8` summon cooldown abort hack that caused
    2–3 tick mana dumps on rushed bosses) with authentic PE32 task durations
    (`campaignSummonLifetime` ~21t, Cure/Blood Lust animation + 5 ~36–37t,
    Iron Skin/Haste/buffs ~20t, Invisibility ~32t, Teleport `wait + 25`,
    Totems ~36t, bolts `dur/2 + 12`), holding issued `brain1` tasks until
    `expires` and preserving post-cast duration when `prepare()` delays firing.
- **Boss defensive tactical decisions when rushed (`apps/native-encounter/strategic_ai.cpp`):**
  - Boosted rushed self-Iron Skin (`74`) priority (`0.92 * defenseBias` at
    distance `<= 6`, matching Wine Odysseus casting Iron Skin `-16` before
    summoning) and self-Cure (`41`) at `< 75%` HP when rushed (matching Wine
    Gurgurant & Mordred multi-Cure survival without mana dumps).
  - Enforced exact PE32 Teleport (`55`) gating (`owner_campaign_teleport.cpp:36`):
    prioritizes Teleport to accelerate active move/retreat orders (`behavior == 2`,
    distance `> 4`) while preventing stationary wounded bosses (e.g. Mordred at
    40% HP) from blindly teleporting before Cure/Invisibility.
  - Admitted living non-melee-locked AI wizards to Kind 12 Retreat / Kind 13
    hazard evacuation.
- **Unified PE32 Kind 8–14 exponential + travel durations & `replaceOwnerTask` lifecycle (`apps/command-session/{native_wizard_state.hpp,native_owner_group_planner.cpp}`, `apps/native-encounter/{strategic_ai.hpp,strategic_ai.cpp}`):**
  - Replaced fixed tick timers (`180/80/70/50/60/40`) with
    `campaignStrategicTaskDuration` using `ownerTaskDuration` (`0x40b3f0`
    exponential draws + travel: Kind 8 `max(travel, exp(100)+400)`, Kinds
    9/11/13 `exp(100)+travel+50`, Kind 12 `exp(20)+travel`, Kind 14
    `exp(100)+travel+600`).
  - Unified mid-task replacement between `strategic.orders` and `ownerSources`
    Kind 6 via `model::replaceOwnerTask` (preserving `unbindOwnerSourceTask`,
    `retirements`, and `driver->execution` conservation invariants; zero `CMD1`
    wire-format changes).
- **Live Wine multi-wizard oracle swap & verification (`tools/{pe32_oracle_v4.py,verify-pe32-micro-diff.py}`, `tests/{native-wizard-wzd-ai-test.cpp,test-pe32-micro-diff.py}`):**
  - Extended `pe32_oracle_v4.py` region swap to also swap
    `Wizards/<Realm><rid><k>.wzd -> Wizards/Celtic1<k>.wzd` so live Wine
    `Chaos.exe` spawns target Greek/Medieval bosses and allied wizards.
  - Added 3 Greek/Medieval AI parity scenarios (`greek1_ai_odysseus_and_lucan`,
    `medieval1_ai_multi_wizard`, `medieval9_ai_mordred_defensive`) achieving
    **6/6 `AI_PARITY_PASS`** against live Wine `Chaos.exe`, plus new C++ unit
    tests for exponential durations, mid-flight `replaceOwnerTask`, and Mordred
    Cure/Teleport gating; passed all 5 C++ suites (`native-owner-sources-test`
    digest `5080387155167994587`), `test-pe32-micro-diff.py`, and
    `original-manifest.sh verify` (`2,927/2,927`).

## Exact PE32 Creature/Species Profile Scorer (`0x0040f1b0`) Wired into Pure-Native Strategic AI (`game/simulation/pe32_doors_traps_ai.{hpp,cpp}`, `apps/native-encounter/{encounter.hpp,spell_catalog.cpp,strategic_ai.cpp}`, `tools/verify-pe32-doors-traps-ai-formulas.py`, `research/runtime/pe32-doors-traps-ai-formulas.md`, `tests/{pe32-doors-traps-ai-test.cpp,native-wizard-wzd-ai-test.cpp}`), 2026-12-22

Replaced the flat species/target base heuristics in pure-native strategic AI with the
exact `Chaos.exe` (`40209ca7`) creature/species profile scorer (`0x0040f1b0`,
`AiScoreCreatureProfile`) and its leaf strength/speed helpers:

- **Pure-native formula implementation (`game/simulation/pe32_doors_traps_ai.{hpp,cpp}`, Qt-free/Wine-free):**
  - Implemented `pe32AiEffectiveSpeed` (`0x00520620`: haste `*2`, slow `/2`),
    `pe32AiSpecificHthVs` (`0x00524ce0`/`0x0040e2d0`: living-vs-undead `/3`, giant %,
    bloodlust `*2`, Lord/King %, Excalibur bonus, Iron Skin mitigation),
    `pe32AiSpecificLrcVs` (`0x00524d80`/`0x0040e460`: special rating `10` for species
    `8` Hell Hound and `20` Champion of Law), `pe32AiGeneralHthStrength` /
    `pe32AiGeneralLrcStrength` (`0x005244f0`, with `block7c` OG halving),
    `pe32AiComputeSummonBaseScore` (`0x0044220f`), and `pe32AiScoreCreatureProfile`
    (`0x0040f1b0`: Role 1 utility/scout, Role 2 fast striker vs `threatGroup`, Role 3
    high-danger tank with species-8 `-1.0` exclusion, `max` combine at `w=50.0`, and
    all 13 observed hostile-wizard spell counters `33/35/38/44/46/54/81/50/76/77/91/92/65`).
- **Strategic AI wiring (`apps/native-encounter/{encounter.hpp,spell_catalog.cpp,strategic_ai.cpp}`):**
  - Decoded `spells.cfg` `AI_Adjustment` onto transient `Profile::spellCfg[i].aiAdjustment`
    (zero `CMD1`/`MNMBAT01` wire changes).
  - Wired `pe32AiScoreCreatureProfile` + `pe32AiScoreSpellCast` (`0x0040ec70`) across
    all four PE32 callers: Summon (Kind 15, `0x004422a0`, replacing the flat `0.62`
    base while preserving `owner_campaign_summon_score` capacity/diversity/hostile-mirror
    adjustments), Raise Dead (Kind 26, spell `52`), Subversion (Kind 27, spell `54`,
    preferring high-value enemies over weak ones), and Illusion (Kind 57, spell `86`,
    cloning the strongest combat ally rather than the first ally in slot order).
- **Verification & remaining boundaries:**
  - Added 9 static `.text` byte anchors to `tools/verify-pe32-doors-traps-ai-formulas.py`
    (`30/30` anchors, `verify-pe32-all.py --with-tests --with-manifest --strict`:
    `23/23` verifiers, `369` anchors, `26` Python test files, `2,927/2,927` manifest).
  - Passed `pe32-doors-traps-ai-test`, `ai-decision-profile-test`,
    `native-wizard-wzd-ai-test` (including Unicorn-vs-Brownie summon preference,
    Gooey Blob/Tangle Vine vs Earthbind flier counter shift, Subversion Troll-over-Brownie,
    and Illusion Troll-over-Brownie), `native-campaign-mission-test`,
    `pure-native-spell-artifact-parity-test` (11/11), `native-realm-battle-test`,
    `native-wizard-spellbook-test`, `native-multi-wizard-test`, and
    `audit-s8-readiness.py --strict` (`0` violations across `308` files).
  - Verified Celtic R1 native parity dumps (`celtic1_ai_camulos_proactive`,
    `celtic1_ai_camulos_sight_pop`, `celtic1_ai_guard_and_wandering`): Camulos
    naturally summons Skeleton (`11`) first at tick 6 and Redcap (`10`) second at
    tick 29 under exact `0x0040f1b0` + `0x0040ec70` scoring.
  - Scope boundary: static disassembly + pure-native unit/simulation verification;
    `live_equivalence` / `live_replacement` register statuses remain unpromoted.

## Multi-Region, Rival AI, Artifact `UseItem`/Food, 3D Flyer, Hazards, Collapse Crush, and 22/22 `--compare-fine` PE32 Micro-Diff Parity (`runtime/differential-oracle/oracle_observer.c`, `apps/command-session/native_providers.cpp`, `apps/native-encounter/{campaign_mission.hpp,campaign_mission_loader.cpp,campaign_mission_actions.cpp,combat_world_artifacts.cpp,pe32_parity_dump_main.cpp,realm_battle_decode.cpp,spell_catalog.cpp,spell_catalog_delivery.cpp,spell_catalog_effects.cpp,spell_catalog_terrain_lightning.cpp,wizards.cpp,wizards_casting.cpp,wizards_summons.cpp}`, `tools/{pe32_oracle_v4.py,verify-pe32-micro-diff.py}`, `tests/{test-pe32-micro-diff.py,native-wizard-spellbook-test.cpp,native-wizard-wzd-ai-test.cpp,pure-native-spell-artifact-parity-test.cpp}`), 2026-12-22

Expanded the headless live Wine `Chaos.exe` (`40209ca7`) vs. Native `--compare-fine`
micro-diff suite from 13 to **22 scenarios** (adding active rival AI wizard
`Camulos`, non-Celtic `Medieval/1` Carbonek castle terrain, food pickup &
`Effect 38` healing, full-HP courier teleport + NetClient opcode-8 `use_item`,
airborne 3D `Griffin` flight, `Gooey Blob` and `Lightning` hazards, full corpse
blood-sip healing, and EVT `TRAP COLLAPSE` falling-block crush), and fixed nine
real `Chaos.exe` parity bugs surfaced by live Wine comparisons to achieve
**22/22 `EXACT_MATCH` (`0` divergences, exact sub-tile `[fx, fy, fz]` and
`airborne` flag)**:

- **Oracle & harness extensions (`runtime/differential-oracle/oracle_observer.c`, `tools/{pe32_oracle_v4.py,verify-pe32-micro-diff.py}`, `apps/native-encounter/{campaign_mission.hpp,campaign_mission_loader.cpp,pe32_parity_dump_main.cpp}`):**
  - Added NetClient opcode-8 `use_item` (`0x00539315 -> 0x00509ad0 -> 0x00468b10`)
    command injection in `MnmOracle.dll` (`CMD_KIND_NAMES[6]`) and
    `native-pe32-parity-dump` (`mission.activateInventoryArtifact`), `airborne`
    state diffing, `pe32Species`/`pe32Owner` multi-wizard actor indexing,
    private `OwnerBrain` fuzzy-AI PRNG (`0x006a29d8`) filtering when comparing
    deterministic World PRNG (`0x006e1ac8`), and `--player-wzd` override for
    non-Celtic regions.
- **Nine live-exposed engine parity bugs fixed:**
  1. **Spell range 2x octagonal distance bug (`apps/native-encounter/{wizards.cpp,wizards_casting.cpp}`):**
     `m::creatureDistance` returns 2x octagonal units (`1 tile = 2`); comparing
     against raw `Range` halved every spell's effective reach (blocking
     `Lightning` `Range=10` at 5 tiles). Fixed to `r <= 0 || dist <= unsigned(r) * 2u`.
  2. **EVT `TRAP COLLAPSE` & `EffectType 0x17` falling-block crush (`campaign_mission_actions.cpp`, `spell_catalog.cpp`, `realm_battle_decode.cpp`):**
     Implemented exact `TrapTargetLocation` area boxes, clean tile clear,
     `0x004ec8b0 -> 0x00521670` `StartFall` (`beh=16, act=24`), exact
     `0x004e1190` voxel-mask popcount `collapseWeight`, `0x00496827 -> 0x00488bd0
     -> 0x0049a240` accelerating falling-block physics + crush damage
     `(collapseWeight / 2) * ((fallSpeed >> 5) + 1)`, and `environment.waterline`
     propagation.
  3. **`EAT_FOOD` (`Effect 38`) exact `NoCdAnimationPlayer` cadence & exact-cell pickup (`combat_world_artifacts.cpp`):**
     Restricted non-chest world pickups to exact cell occupancy (`dxy == 0 && dz == 0`,
     `0x0051a8f0 -> 0x00468470`), ran `advanceWorldObjects()` before
     `advanceActivePickups()` so world pickups and inventory `use_item` both
     tick `phaseTick=1` on spawn, and matched `Effects6.ani` (`delay=5` =>
     12-tick spacing: food 0 `{20,32,44,56}`, 1/4/6 `{18,30,42,54}`, 2 `{17,29,41,53}`,
     3 `{27,39,51,63}`).
  4. **Diagonal flight bank `0x168` `+0x198` (`aimXY`) parity (`apps/command-session/native_providers.cpp`):**
     In `Chaos.exe` (`0x0050344a..0x00503450`), `CreatureType + 0x198` (`aimXY`:
     `16` for `1x1`, `32` for `2x2`) immediately follows diagonal flight bank
     `0x168` and is read on the 13th substep before `event 2` rewinds
     `sampleCursor` to `0`; populating `motion.samples[12] = int(a.aimXY)`
     eliminates the tick-50 1-pixel `Griffin` divergence (`50/50` exact).
  5. **`SPELL_33` Gooey Blob cadence & `c.actions.objects` link (`spell_catalog.cpp`, `spell_catalog_delivery.cpp`):**
     Aligned `pulseInterval = 18u` (`SPELL[33].Data1`), 14-tick `GOOEY_BLOBSTART`
     warmup (`warmupTicks = 14u`, initial `pulseCounter = 13u`), 1-tick arrival
     impact stun, un-stunned warmup, `0x004956b1` `% 3` PRNG draw, and linking
     kind-26 (`EffectType 0x1a`) into `c.actions.objects` so `tickObjectAction`
     holds `beh=6, act=13` cleanly.
  6. **`SPELL_72` Lightning & `SPELL_58` morphed fire tile (`spell_catalog_terrain_lightning.cpp`, `spell_catalog.cpp`, `spell_catalog_effects.cpp`):**
     Switched `executeDirectLightning` (`0x0048eb5a`) ignition roll to world
     `c.native.random` (`0x006e1ac8`), initialized `status748 = spell58FireData1`
     (`10`), added `SPELL_58` per-tick `1 + rand() % 99` PRNG draw (`0x00497e93`),
     and prevented morphed ground flames (`damage = 0`) from double-damaging
     burning targets.
  7. **1-tile summon throw timing (`wizards_summons.cpp`):**
     Set 1-tile summon throw (`distFine <= 48.0`) to `travelTicks = 3u`
     (matching `Camulos` tick-2 cast -> tick-4 spawn while preserving 2-tile
     `celtic1_cast_summon`).
- **Verification & Remaining Scope Boundaries (`live_equivalence` / `live_replacement` remain unpromoted):**
  - Full live Wine `Chaos.exe` (`40209ca7`) vs Native `--compare-fine` sweep:
    **`22/22` `EXACT_MATCH` (`0` divergences)**: all 13 prior scenarios plus
    `celtic1_camulos_rival_ai` (`8/8` ticks, `0` divs), `medieval1_carbonek_sim`
    (`35/35` ticks, `0/0` PRNG, `0` divs), `celtic1_food_eat` (`115/115` ticks,
    `18/18` PRNG, `0` divs), `celtic1_artifact_teleport_use` (`175/175` ticks,
    `0` divs), `celtic1_flyer_griffin` (`50/50` ticks, `6/6` PRNG, `0` divs),
    `celtic1_hazard_gooey_blob` (`45/45` ticks, `0` divs),
    `celtic1_hazard_lightning` (`35/35` ticks, `0` divs),
    `celtic1_corpse_bloodsip_kill` (`85/85` ticks, `20/20` PRNG, `0` divs), and
    `celtic1_evt_trap_collapse` (`45/45` ticks, `4/4` PRNG, `0` divs).
  - All 11 `apps/native-encounter` C++ test suites, all 6 Python suites
    (`test-pe32-micro-diff.py`, `test-pe32-init-parity.py`,
    `test-pe32-los-projectile-physics.py`, `test-pe32-spell-handlers.py`,
    `test-differential-oracle.py`, `test-differential-oracle-filmstrip.py`),
    and `./tools/original-manifest.sh verify` (`2,927/2,927`) passed.
  - Remaining boundaries: `celtic1_camulos_rival_ai` verifies Camulos's
    initial WZD deployment, cast admission, and summon spawn (`8` ticks);
    longer-horizon rival strategic/fuzzy AI diverges from `Chaos.exe`'s private
    `0x006a29d8` `OwnerBrain` cadence starting at tick 9. `live_equivalence`
    and `live_replacement` remain unpromoted.

## `spells.cfg` 18 `AI_*` Spell-Weight Features Wired into `Brain.dat` Kind 6 and Kinds 8–14 (`reconstruction/creature-ai/owner_task6_feature_inputs.{hpp,cpp}`, `apps/command-session/{CMakeLists.txt,native_providers.hpp,native_owner_planner.hpp,native_owner_group_planner.cpp}`, `apps/native-encounter/realm_battle_arena_setup.cpp`, `tests/native-wizard-wzd-ai-test.cpp`), 2026-12-22

Populated the 18 `spells.cfg` `AI_*` spell-weight features (`hostileTaskFeatureIds[12..31]`
-> PE32 feature IDs `35..54` friendly and `93..112` enemy, plus `id=57` blocked
and `id=58` wizard health) for `Brain.dat` across both Kind 6
(`updateNativeOwnerGroupPlanner`) and campaign `brain0` Kinds 8, 9, 11, 12, 13, 14
(`scoreNativeCampaignTask`), eliminating the Kind 9 / Kind 13 layer-prior smoothing
workaround whenever `spells.cfg` weights are loaded:

- **Exact PE32 `SpellDef::Load` (`0x0057b09c..0x0057b5d9`, `+0x289..+0x2cd`) decoding (`apps/command-session/native_providers.hpp`, `apps/native-encounter/realm_battle_arena_setup.cpp`):**
  - Decoded all 18 contiguous `AI_*` spell-weight columns in exact PE32 order
    (`AI_FlyingCreature`, `AI_UndeadCreature`, `AI_OtherCreature`,
    `AI_OffensivePowerUp`, `AI_DefensivePowerUp`, `AI_Missile`, `AI_Area`,
    `AI_AntiMR`, `AI_AntiIntelligence`, `AI_AntiUndead`, `AI_AntiBravery`,
    `AI_AntiFlying`, `AI_Pestilence`, `AI_Guardian`, `AI_Totemoflife`,
    `AI_Disenchant`, `AI_Restrictors`, `AI_Evaders`) onto immutable
    `NativeCreatureProfile::spellAiWeights` (`hasSpellAiWeights = true`, zero
    `CMD1` wire-format changes).
- **Multi-member & non-hostile feature prefix (`reconstruction/creature-ai/owner_task6_feature_inputs.{hpp,cpp}`, `apps/command-session/{CMakeLists.txt,native_owner_planner.hpp,native_owner_group_planner.cpp}`):**
  - Added `hostileTaskGroupFeaturePrefix` supporting multi-member friendly groups
    and optional empty enemy targets (zeroing enemy features `id >= 59`), while
    preserving `hostileTask6FeaturePrefix` single-source/non-empty-target
    validation.
  - Wired `hostileTaskGroupFeaturePrefix` (mana/PoP forecast, `wizardSpellWait`,
    fog-of-war enemy spell observation via `admission.spells[i].observed`, and
    PE32 per-kind task lifetimes) into Kind 6 and `scoreNativeCampaignTask`,
    gating Kind 9/13 prior smoothing strictly to `!p.hasSpellAiWeights` and
    preserving bare `hostileTaskGroupFeatures` for legacy non-wizard fixtures
    (`native-owner-sources-test` digest `5080387155167994587` unchanged).
- **Verification:**
  - Added unit coverage in `tests/native-wizard-wzd-ai-test.cpp` verifying exact
    `spells.cfg` weights, Camulos `id=35..58` prefix population, mana/lifetime
    gating, unsmoothed `Brain.dat` Kind 9 responsiveness, enemy spell fog-of-war,
    and `hostileTask6FeaturePrefix` empty-target refusal.
  - Passed `native-wizard-wzd-ai-test`, `native-owner-sources-test` (digest
    `5080387155167994587`), `native-multi-wizard-test`,
    `native-campaign-mission-test`, `native-realm-battle-test`,
    `owner-campaign-tasks` & `owner-campaign-candidates` (`-Wall -Wextra -Werror -pedantic`),
    `tests/test-pe32-micro-diff.py`, **3/3 live Wine `Chaos.exe` vs Native
    `AI_PARITY_PASS`** (`--scenarios ai`), and `./tools/original-manifest.sh verify`
    (`2,927/2,927`).

## Celtic R1 Strategic AI Parity — Friendly PoP `b13` Displacement, `Guard = True` `fearBias = 5`, Real `Brain.dat` Kinds 8–14 Scoring, and 3/3 Live Wine AI Parity (`apps/command-session/{native_providers.hpp,native_owner_planner.hpp,native_owner_group_planner.cpp}`, `apps/native-encounter/{campaign_mission_actions.cpp,realm_battle_internal.hpp,realm_battle_decode.cpp,strategic_ai.cpp}`, `tools/verify-pe32-micro-diff.py`, `tests/{native-campaign-mission-test.cpp,native-wizard-wzd-ai-test.cpp,test-pe32-micro-diff.py}`), 2026-12-22

Closed the remaining Celtic Region 1 strategic AI behavioral differences against
live NoCD `Chaos.exe` (`40209ca7`) and added 3 automated Celtic R1 AI parity
scenarios (`--scenarios ai`) to `tools/verify-pe32-micro-diff.py`:

- **Friendly PoP-relief displacement (`b13`) & exact PoP holding (`apps/native-encounter/strategic_ai.cpp`, `apps/command-session/native_owner_group_planner.cpp`):**
  - Tightened Kind-8 PoP occupancy checks to exact PoP tile equality (`x, y, z±1`,
    matching `Chaos.exe` `0x434500` `atCell`) and added `issuePowerPointMove` so
    the lead non-wizard claimant moves directly onto a wizard-occupied PoP cell,
    triggering native `friendly_displacement` (`b13`) to shift Camulos off
    `CF54 PoP` `[43, 27, 5]` while the Skeleton occupies and holds `[43, 27, 5]`
    (`offSpecialCells` prevents passive Kind-9/11 wandering off a held PoP).
- **Exact `Guard = True` local aggro leash (`0x00569169..0x00569186` & `0x005691c9..0x005691d3`) (`apps/native-encounter/campaign_mission_actions.cpp`):**
  - Defaulted `exec.fearBias (+0xbef) = 5` for non-wizard `Guard = True`
    deployments before applying explicit non-zero `evt.Aggression`, matching
    `Chaos.exe`'s extended local aggro radius (`GuardRedcap` at `CF52 Bridge`
    engaging `AllyBrownie` at `CF52 PoP`).
- **Real `Brain.dat` scoring for `brain0` Kinds 8, 9, 11, 12, 13, 14 (`apps/command-session/{native_providers.hpp,native_owner_planner.hpp,native_owner_group_planner.cpp}`, `apps/native-encounter/{realm_battle_decode.cpp,strategic_ai.cpp}`):**
  - Decoded all 7 `Brain.dat` models (`6, 8, 9, 11, 12, 13, 14`) once onto
    immutable `NativeCreatureProfile::brainModels` (no `CMD1` wire-format
    change) and wired shared `scoreNativeCampaignTask` (`hostileTaskGroupFeatures`
    + per-kind PE32 tail features + `inferOwnerTask` + `ownerTaskValue`) across
    `strategic_ai.cpp` and `competingStrategicFloor`, with exact `Chaos.exe`
    healthy-unit food gating (`health >= maximumHealth` skips food).
- **`SPELL_11` mana parity & live Wine verification (`tools/verify-pe32-micro-diff.py`, `tests/{test-pe32-micro-diff.py,native-campaign-mission-test.cpp,native-wizard-wzd-ai-test.cpp}`):**
  - Confirmed `SPELL_11` (Skeleton) deducts `-11` mana (`45 -> 34`), `SPELL_10`
    (Redcap) deducts `-14` (`34 -> 20`), and PoP pulses `+1` at tick 32 (`20 -> 21`)
    matching live `Chaos.exe` (earlier `m=45` trace predated commit `28f78c195`
    fixing ground Mana Sprite pickup teleport lifecycle).
  - Verified **3/3 live Wine `Chaos.exe` vs Native `AI_PARITY_PASS`** on
    `celtic1_ai_camulos_proactive`, `celtic1_ai_camulos_sight_pop`, and
    `celtic1_ai_guard_and_wandering`, plus all 5 native C++ suites and
    `test-pe32-micro-diff.py` + `original-manifest.sh verify` (`2,927/2,927`).

## Dense `phase20`/Visibility Slot Remapping, Post-EVT Visibility Order, and 13/13 `--compare-fine` PE32 Micro-Diff Parity (`reconstruction/creature-ai/{execution,owner_visibility}.{hpp,cpp}`, `apps/command-session/{native_providers,native_owner_visibility}.{hpp,cpp}`, `apps/native-encounter/{encounter.hpp,combat.cpp,campaign_mission.cpp,campaign_mission_actions.cpp,realm_battle_arena_setup.cpp,wizards_projectiles.cpp,wizards_ai.cpp,strategic_ai.cpp}`, `tools/verify-pe32-micro-diff.py`, `tests/{native-campaign-mission-test.cpp,test-pe32-micro-diff.py}`), 2026-12-22

Eliminated Native's 3-slot `phase20` / visibility scheduling offset in campaign
missions with dormant reserved wizard/guard prefix slots, expanded the headless
`--compare-fine` PE32 micro-diff suite from 9 to **13 scenarios** (adding
status timers + Haste movement, poison DoT cadence, wounded Redcap melee
exchange, and `2x2` Dragon melee), and fixed six real `Chaos.exe` (`40209ca7`)
engine parity bugs surfaced by live Wine comparisons to achieve **13/13
`EXACT_MATCH` (`0` divergences, exact sub-tile `[fx, fy, fz]`)**:

- **Dense phase-slot remapping (`0x0052a780` `phase20`/`phase90` & `0x0052b540` 12-phase visibility):**
  - Added optional runtime-only `phaseSlotIndex` callbacks to
    `SchedulerServices` (`reconstruction/creature-ai/execution.{hpp,cpp}`) and
    `updateOwnerVisibility` (`reconstruction/creature-ai/owner_visibility.{hpp,cpp}`),
    wired via shared `nativePhaseSlotIndex(const Continuation &)` in
    `apps/command-session/native_owner_visibility.cpp` so untouched dormant
    prefix slots (`1..3` under `startEnemyWizardDormant`) do not shift dynamic
    EVT/summon creature slot-modulo cadences by `+3`.
- **Six live-exposed engine parity bugs fixed:**
  1. **Post-EVT 12-phase owner visibility order (`Chaos.exe` `0x0046bb89` -> `0x0052b540`):**
     Added `deferOwnerVisibility` to `NativeConsequences` and `encounter::runtime`
     so `CampaignMissionSession::step()` runs `updateNativeOwnerVisibility()`
     once per tick right after Phase 24 EVT Script VM (`0x0046b90b`), replacing
     the non-PE32 unconditional pre-EVT all-actor sight refresh while keeping
     standalone `RealmBattleSession` behavior unchanged.
  2. **EVT `DEPLOYMENT` status-timer setters (`0x00568e09..0x00568e62`, `apps/native-encounter/campaign_mission_actions.cpp`):**
     Mapped `Invisibility` (`+0x374`) -> `specialVision`, `Bloodlust` (`+0x378`)
     -> `bloodLust` + `timer94`, `IronSkin` (`+0x37c`) -> `mitigation90`,
     `Haste` (`+0x380`) -> `status778`, and `InitialPoison` (`+0x384`) ->
     `status8d5`, fixing immediate bloodlust wipeout, wrong invisibility/iron-skin
     fields, and ignored haste/poison deployments.
  3. **Authentic `Creature::Spawn` initial facing (`0x00506ac0..0x00506bcc`, `campaign_mission_actions.cpp`):**
     Initialized EVT-deployed wizards and controller-less creatures to facing
     direction `3` (SE) and creatures with a living owner wizard facing toward
     their owner wizard (`0x00508250`), fixing `celtic1_cast_summon` sight rays
     past the `(10, 61, 5)` pillar (`TTD[859]`).
  4. **Ballistic clear-shot start-subvoxel skip (`0x004e1db0`, `apps/native-encounter/wizards_projectiles.cpp`):**
     Initialized `lastLocal` in `hasClearProjectileShot()` to the launch
     sub-voxel so the post-solver arc check matches `pe32SolveBallisticThrowVelocity`'s
     exact start-subvoxel skip, fixing `celtic1_cast_fireball` and
     `celtic1_fireball_impact` tick-21 standing-ranged parity.
  5. **Authentic `phase90 = 0` start (`0x0052a050`, `apps/native-encounter/realm_battle_arena_setup.cpp`):**
     Initialized `c.scheduler.phase90 = 0` instead of synthetic `80`, eliminating
     premature tick-13 `ownerWork` target acquisition on `FoeDragon` in
     `celtic1_dragon_melee`.
  6. **Dormant controller gating (`campaign_mission.cpp`, `campaign_mission_actions.cpp`, `native_owner_sources.cpp`, `wizards_ai.cpp`, `strategic_ai.cpp`):**
     Cleared `ownerController[w] = -1` for dormant rival wizards until deployed
     by EVT and skipped controller-less armies (`ownerController < 0`) in
     `ownerSources`, mixed wizard planner, and strategic AI.
- **Verification & Remaining Scope Boundaries (`live_equivalence` / `live_replacement` remain unpromoted):**
  - Headless **13/13** live Wine `Chaos.exe` (`40209ca7`) vs Native micro-diff
    with `--command-delay-ticks 2 --compare-fine` achieved **`13/13` `EXACT_MATCH`**
    (`0` divergences, sub-tile voxel exact):
    - `celtic1_idle_reseed` (`20/20` ticks, `0` divs)
    - `celtic1_move_stop` (`25/25` ticks, `4/4` PRNG, `0` divs)
    - `celtic1_attack_engage` (`30/30` ticks, `10/10` PRNG, `0` divs)
    - `celtic1_ranged_impact` (`55/55` ticks, `16/16` PRNG, `0` divs)
    - `celtic1_pop_mana_regen` (`45/45` ticks, `16/16` PRNG, `0` divs)
    - `celtic1_cast_summon` (`35/35` ticks, `16/16` PRNG, `0` divs)
    - `celtic1_cast_fireball` (`25/25` ticks, `6/6` PRNG, `0` divs)
    - `celtic1_fireball_impact` (`40/40` ticks, `8/8` PRNG, `0` divs)
    - `celtic1_melee_kill` (`45/45` ticks, `14/14` PRNG, `0` divs)
    - `celtic1_status_timers` (`25/25` ticks, `4/4` PRNG, `0` divs — Invisibility/IronSkin/Bloodlust/Haste timers + Hasted sub-tile movement)
    - `celtic1_poison_dot` (`45/45` ticks, `0` divs — `PoisonDelay=4` `110->102` HP drain & bit-4096 expiry)
    - `celtic1_corpse_bloodsip` (`60/60` ticks, `19/19` PRNG, `0` divs — wounded Redcap melee exchange & counter-engagement)
    - `celtic1_dragon_melee` (`40/40` ticks, `15/15` PRNG, `0` divs — `2x2` Dragon mutual HTH exchange `500->498`, `110->108`).
  - All 11 `apps/native-encounter` C++ test suites passed (`native-realm-battle-test`,
    `native-campaign-mission-test`, `native-wizard-spellbook-test`,
    `native-wizard-wzd-ai-test`, `native-multi-wizard-test`, `native-region-stitch-test`,
    `native-all-species-test`, `pure-native-spell-artifact-parity-test`,
    `native-encounter-test`, `native-species-skirmish-test`, `native-full-map-test`).
  - All 4 Python test suites (`test-pe32-init-parity.py`, `test-pe32-micro-diff.py`,
    `test-differential-oracle.py`, `test-differential-oracle-filmstrip.py`) and
    `./tools/original-manifest.sh verify` (`2,927/2,927`) passed.
  - Remaining boundaries: `celtic1_corpse_bloodsip` verifies 60 ticks of
    wounded Redcap melee exchange (full kill -> corpse decay -> Redcap blood-sip
    healing occurs past tick 60); broader multi-region dynamic micro-diff
    scenarios (non-Celtic maps, multi-wizard AI, flying/water/door/portal
    dynamics) remain future verification work.

## Authentic `Chaos.exe` Artifact Pickup, Float, Eat & Teleport-to-Wizard Lifecycle + Native Battle HUD Artifact Activation (`game/simulation/creature_rules_session.{hpp,cpp}`, `apps/command-session/runtime.{hpp,cpp}`, `apps/native-encounter/{encounter.hpp,combat_internal.hpp,combat.cpp,combat_world_artifacts.cpp,campaign_mission.{hpp,cpp}}`, `apps/scene-session/{encounter_scene.{hpp,cpp},encounter_scene_fx_catalog.cpp,encounter_scene_effects.cpp,encounter_art_atlas.cpp,encounter_hud_adapter.cpp,battle_viewer.cpp}`, `apps/gameplay-hud/{hud_snapshot.hpp,wizard_spell_bar.cpp}`, `apps/qt-shell/{pure_native_battle_input.cpp,pure_native_battle_audio_transitions.cpp,campaign_parity_auditor.cpp}`, `tests/{pure-native-spell-artifact-parity-test,native-wizard-spellbook-test,native-all-species-test,encounter-hud-test,pure-native-battle-test}.cpp`), 2026-12-22

Replaced the placeholder auto-trigger-on-pickup shortcut in pure-native
encounters with `Chaos.exe` (`40209ca7`) world pickup, overhead floating, food
consumption, creature-to-wizard teleport delivery, and clickable HUD artifact
inventory activation:

- **Static PE32 recovery (`working/game-nocd/Chaos.exe`, `CFG/Encrypted/{objects,effectani}.cfg`, `Sprites/Effects{5,6}.ani`):**
  - Wizard direct pickup (`0x00468571..0x00468743 -> 0x005097b0 -> 0x004680f0`)
    inserts food/artifacts into wizard inventory with full `Data4` charges
    (never auto-triggering active artifacts) and spawns Effect `88` (`0x58`,
    init `0x00495bf0`, update `0x004986ca`) playing `effectani.cfg`
    `ANI[spec.AnimNum].Data1` above the wizard until event `2`.
  - Creature pickup (`0x00468744..0x004689ed`) gates on `UsedBy == CREATURE`:
    wounded creatures with `ArtifactUseEat` spawn Effect `38` (`0x26`,
    `EAT_FOOD`, init `0x0049592d`, update `0x00498264`) playing `Effects6.ani`
    `ANI_61 (171) + foodId` with 4 bite events healing `Data1` each (`Data1 * 4`
    total) and sound `0x403`/`0x404` (`1027`/`1028`); full-HP food and all
    other artifacts with `ArtifactUsePickup` spawn Effect `39` (`0x27`,
    `OBJECT_TELEPORT`, `0x00467fe0`, init `0x00495b7b`, update `0x00498514`)
    floating `ANI[spec.AnimNum].Data1` above the creature, spawning Effect `55`
    (`0x37`, `ARTIFACT_TELEPORT`, `ANI_10` = `Effects5.ani` seq `3` + sound
    `0x3fe` `1022`) on event `2`, snapping to the owner wizard (`0x004898a0`)
    and setting `breakFlag` (`+0x180 = 1`) to descend over the wizard's head
    before delivering into wizard inventory (`0x00468470`, dropping at wizard's
    feet if full).
  - `UseItem` (`0x00468b3c`) for inventory food spawns Effect `38` (`EAT_FOOD`)
    over the wizard.
- **Native simulation, visuals, audio, and HUD wiring:**
  - Added `ActiveArtifactPickup` lifecycle tracking (`eatFood`,
    `objectTeleport`, `wizardPickup`), `CreatureOrderKind::useItem` /
    `Hooks::useItem`, `SimulationCueKind::artifactAudio`, and
    `EncounterScene::activateInventoryArtifact` /
    `CampaignMissionSession::activateInventoryArtifact`.
  - Loaded `objectPickupRecipes_` (`Data1` sequences), `foodEatRecipes_`
    (`171 + foodId`), and `artifactTeleportRecipe_` (`ANI_10`) in
    `EncounterScene::loadVisualFxCatalogs` and rendered them via
    `NoCdAnimationController` (`breakFlag = 1` resume) with smooth actor
    tracking in `encounter_scene_effects.cpp`.
  - Exposed wizard inventory items in `encounter_hud_adapter.cpp` (`isItem`,
    `kHudInventorySlotBase + invIdx`, authentic `SplIcons.spr` `objectId + 0x86`
    icons, charge counts, tooltips), styled them with a dedicated `| Artifacts:`
    divider and clean parent detachment on rebuild in `wizard_spell_bar.cpp`,
    and wired click-to-activate in `pure_native_battle_input.cpp` and
    `battle_viewer.cpp`.
- **Verification & remaining boundaries:**
  - Built with Clang 22.1.8 (`-Wall -Wextra -Werror -pedantic`, `RelWithDebInfo`):
    `game/` CTest `49/49`, `pure-native-spell-artifact-parity-test` `11/11`
    (including new `ArtifactPickupFloatEatTeleport`), `native-realm-battle-test`,
    `native-campaign-mission-test`, `native-wizard-spellbook-test`,
    `native-all-species-test`, `native-encounter-test`, `gameplay-hud-test`,
    and full 18-suite `pure-native-battle-test` (including
    `testArtifactPickupVisualsAndHudActivation` on isolated Xvfb);
    `original-manifest.sh verify` `2927/2927`.
  - Scope boundary: static PE32 recovery + native simulation/HUD/rendering
    tests only; live Wine side-by-side frame capture remains separate.

## Retail 125-Creature Pool Cap & Expanded 9-Scenario `--compare-fine` PE32 Micro-Diff Parity Fixes (`apps/command-session/{native_owner_planner,native_owner_sources,native_wizard_state,native_providers}.cpp`, `apps/native-encounter/{combat,combat_ranged,realm_battle,realm_battle_decode,realm_battle_arena_setup,campaign_mission.{hpp,cpp},campaign_mission_loader,wizards,wizards_summons,pe32_parity_dump_main}.cpp`, `runtime/differential-oracle/oracle_observer.c`, `tools/verify-pe32-micro-diff.py`, `tests/{native-realm-battle-test,native-campaign-mission-test}.cpp`, `tests/test-pe32-micro-diff.py`), 2026-12-22

Raised Native's creature-pool ceiling to retail `Chaos.exe`'s 125-actor bound
(`0x006def5c`, campaign default `96`), expanded the headless PE32 micro-diff
verifier from 4 to **9 scenarios** with `--compare-fine` sub-tile voxel
verification, and fixed five real engine and oracle parity bugs exposed by live
`Chaos.exe` (`40209ca7`) comparisons:

- **Retail 125-creature pool capacity (campaign default `96`):**
  - Raised the 32-creature cap to `125` (matching `codec.cpp:441`,
    `native_regional_danger.cpp:87`, and `reconstruction/creature-ai/`
    `MAX_CREATURES = 125`) across `native_owner_planner.cpp`,
    `native_owner_sources.cpp` (`expandedPool` bounds), `native_wizard_state.cpp`,
    `combat.cpp`, `realm_battle.cpp`, `realm_battle_decode.cpp`, and
    `campaign_mission_loader.cpp`, clamping `minArenaCells` to `maxArenaCells`
    in `realm_battle_arena_setup.cpp` and setting default campaign
    `poolCapacity = 96` in `campaign_mission.hpp` and `pe32_parity_dump_main.cpp`.
  - Added positive (`poolCapacity = 96`) and negative-control (`poolCapacity = 126`
    refused) coverage in `tests/native-realm-battle-test.cpp`.
  - Live Wine `verify-pe32-init-parity.py run --regions Medieval:5` confirmed all
    59 creatures fit without truncation (`hdr=0, evt=0, cr=8`, matching 48/49
    wandering Redcaps vs 26/49 under the old 32 cap); `native-all37` passed
    `37/37` (`0` issues) with all 10 >30-creature regions un-truncated
    (`Medieval_R5`: 60, `Medieval_R4`: 48, `Medieval_R15`: 43, `Greek_R12`: 40,
    `Greek_R11`/`Medieval_R7`: 37, `Greek_R4`: 36, `Medieval_R9`/`R14`: 35,
    `Celtic_R8`: 33).
- **Five parity bugs exposed and fixed by the expanded 9-scenario `--compare-fine` micro-diff:**
  1. **Ranged LRC damage PRNG draw timing (`0x00515d4f`, `apps/native-encounter/combat_ranged.cpp`):**
     Moved `pe32ComputeRangedDamageFromPrng(rIn, m::nextRandom(c.native.random), ...)`
     from projectile launch (`fireCreatureProjectile`) to projectile impact
     (`advanceCreatureProjectiles`, `code == 0`), aligning `celtic1_ranged_impact`
     PRNG draws at ticks 48 & 49 bit-for-bit.
  2. **Authentic `FireRate = 0` ranged recovery (`apps/command-session/native_providers.cpp`):**
     Used `t.rangedRecovery` directly when `t.rangedSpell != 0` instead of falling
     back to `p_->recovery = 9` on `FireRate = 0` species (e.g., Brownie), fixing
     the tick-53 `action=15` vs `8` re-fire stall in `celtic1_ranged_impact`.
  3. **Exact Place of Power mana pulse cadence (`0x00509fb0..0x00509fcb`, `apps/native-encounter/wizards.cpp`, `tests/native-campaign-mission-test.cpp`):**
     Aligned original-rules PoP mana regeneration with `Chaos.exe`'s strict
     `g_gameTick > powerDeadline` (`powerDeadline = tick + ManaRecoveryDelay`)
     check so pulses fire on ticks `32, 63, 94...` (`period = ManaRecoveryDelay + 1 = 31`)
     instead of `tick % 30 == 0`.
  4. **Summon-throw travel timing (`apps/native-encounter/wizards_summons.cpp`):**
     Replaced the heuristic `distTiles * 2.2 + 4` travel duration with
     `SpellDef[spell].Speed`-based `ceil(distFine / spellSpeed) + 2` (clamped
     `[5, 24]`), aligning Brownie summon materialization on exact tick `11`.
  5. **EVT `+x` cardinal free-cell placement & micro-diff harness (`campaign_mission.cpp`, `pe32_parity_dump_main.cpp`, `oracle_observer.c`):**
     Tried cardinal `(+r, 0), (-r, 0), (0, +r), (0, -r)` before diagonals in
     `findLegalStandNear` (matching `0x00568a8c` `[8,67,4]` on `celtic1_melee_kill`),
     aligned `stop` in `pe32_parity_dump_main.cpp` with `ORACLE_CMD_STOP`'s
     opcode-5 move to submission-tick cell, and encoded `ORACLE_CMD_CAST`
     coordinates in fine voxel units (`tile*32+16`, `tile*16+8`) per `0x0057baea`/`0x0057bcb1`.
- **Verification & Remaining Documented Boundaries (`live_equivalence` / `live_replacement` remain unpromoted):**
  - All 11 `apps/native-encounter` C++ test suites passed (`native-realm-battle-test`,
    `native-campaign-mission-test`, `native-wizard-spellbook-test`,
    `native-wizard-wzd-ai-test`, `native-multi-wizard-test`, `native-region-stitch-test`,
    `native-all-species-test`, `pure-native-spell-artifact-parity-test`,
    `native-encounter-test`, `native-species-skirmish-test`, `native-full-map-test`).
  - All 4 Python suites (`test-pe32-init-parity.py`, `test-pe32-micro-diff.py`
    with new `--compare-fine` 1-voxel negative control, `test-differential-oracle.py`,
    `test-differential-oracle-filmstrip.py`) and `./tools/original-manifest.sh verify`
    (`2,927/2,927`) passed.
  - Headless 9-scenario live Wine `Chaos.exe` (`40209ca7`) vs Native micro-diff
    with `--command-delay-ticks 2 --compare-fine` (exact sub-tile `[fx, fy, fz]`):
    - **5/9 `EXACT_MATCH` (`0` divergences, sub-tile voxel exact):**
      - `celtic1_idle_reseed` (`20/20` ticks, `0` divs)
      - `celtic1_move_stop` (`25/25` ticks, `4/4` PRNG, `0` divs)
      - `celtic1_attack_engage` (`30/30` ticks, `10/10` PRNG, `0` divs)
      - `celtic1_ranged_impact` (`55/55` ticks, `16/16` PRNG, `0` divs — stone impacts at ticks 48/49 & re-fire at tick 53)
      - `celtic1_pop_mana_regen` (`45/45` ticks, `16/16` PRNG, `0` divs — summon spawn tick 11, mana deduct tick 6, PoP regen tick 32)
    - **4/9 remaining scenarios share one documented structural offset** (Native's 3 dormant wizard/guard slots `1..3` shifting EVT/summon creature slots by `+3` in `phase20` `(slot % 20)` scheduling):
      - `celtic1_cast_summon` (`35` ticks, **`0` state/actor divergences**, 6 PRNG draw-tick shifts from `slot 5` vs `slot 2`)
      - `celtic1_cast_fireball` (`25` ticks, `6/6` exact sim PRNG, 9 divs from 3-tick `slot 4` vs `1` offset at ticks 22..24)
      - `celtic1_fireball_impact` (`40` ticks, `8/8` exact sim PRNG, exact `110->90` HP & `12800->11264` mana, 24 divs from 3-tick `slot 4` vs `1` retreat offset)
      - `celtic1_melee_kill` (`45` ticks, exact tick-1 `[8,67,4]` placement, first div tick 2 from 3-tick `slot 4` vs `1` melee engagement wakeup offset).

## All-37 Campaign Region Tick-1 PE32 Init-Parity Sweep & Fixes (`apps/native-encounter/{campaign_mission.cpp,campaign_mission_actions.cpp,pe32_parity_dump_main.cpp}`, `runtime/differential-oracle/oracle_observer.c`, `tools/{pe32_oracle_v4,verify-pe32-init-parity}.py`, `tests/native-wizard-wzd-ai-test.cpp`), 2026-12-22

Captured live tick-1 Wine `Chaos.exe` (`40209ca7`) init dumps across **all 37/37
campaign regions** (`Celtic:1..9`, `Greek:1..12`, `Medieval:1..16`, `hooks=0xff`
on all 37, `0/0/0/0` static table divergences across all 28 species, 7 HTH
matrices, 103 spells, and 123 objects) and fixed six systemic cross-region init
and oracle bugs surfaced by the sweep:

- **EVT `DEPLOYMENT` `Rank = LORD` / `Rank = KING` promotion (`apps/native-encounter/campaign_mission_actions.cpp`):**
  Wired `dep.rank` to `grantPe32TrapPromotion` (`LORD` +50% / `KING` +100%
  `maxHealth`/`health`/`magicResist`/combat rating) after slot registration and
  strictly **before** `InitialHealth` percentage scaling (matching e.g.
  `Celtic_R3` Twigkindle King `100/100/44`, `Greek_R2` 1 King + 10 Lords,
  `Greek_R8` Dragon Lord `750/750/67`, `Medieval_R11` Galahad Lord+75% `337/450/60`,
  `Medieval_R13` Kay Lord+90% `405/450/60`).
- **Exact EVT `DEPLOYMENT` `Aggression` (`0x005691c9..0x005691d3`) (`apps/native-encounter/campaign_mission_actions.cpp`, `tests/native-wizard-wzd-ai-test.cpp`):**
  Replaced the fabricated `bravery`/`enemyRadius` percentage multiplier (which
  nerfed `Aggression = 5` units' bravery by 90% across `Celtic_R3`, `Celtic_R4`,
  `Greek_R2`) with exact PE32 `exec.fearBias = *dep.aggression` (`+0xbef`).
  All `16/16` cross-region `bravery` divergences dropped to `0`.
- **MPS Wandering creature `owner` (`0x004f055c..0x004f058a`) (`apps/native-encounter/campaign_mission.cpp`):**
  Mapped MPS creature record `+0x18` (`mc.owner`, PE32 `Army_N` index `0..7`)
  through `config_.pe32ArmyIndices` instead of hardcoding `"Wandering"`, fixing
  cross-army owner swaps on `Celtic_R4`, `Celtic_R5`, `Celtic_R7`, `Greek_R10`,
  `Medieval_R11`, and other multi-army regions.
- **EVT `Valid == False` skipping (`0x00543313`), duplicate `[EVENT_N]` deduplication, & exact `onPoP` cell check (`apps/native-encounter/pe32_parity_dump_main.cpp`):**
  Deduplicated `[EVENT_N]` by first occurrence (fixing `Medieval_R5` `evtCount`
  `63 -> 58` -> **`37/37` regions with `0` header divergences**), zeroed
  `prePause`/`postPause`/`minDifficulty`/`maxDifficulty` when `Valid == False`
  (cutting EVT divergences across all 37 regions from `22 -> 6`), and tightened
  `onPoP` to exact PoP tile equality (`12 -> 1`).
- **Oracle & harness fixes (`runtime/differential-oracle/oracle_observer.c`, `tools/{pe32_oracle_v4,verify-pe32-init-parity}.py`):**
  - Updated `read_creature_max_health` to apply `Creature::GetMaxHealth`
    (`0x00507661..0x005076a5`) `g_lordBooster` (`0x005e1910`) / `g_kingBooster`
    (`0x005e1914`) for `rank` (`+0x124`) 1 and 2 (verified live on `Celtic_R3`
    `6 -> 2` and `Greek_R2` `45 -> 11`).
  - Cached the shared staged source copy in `pe32_oracle_v4.py` with `atexit`
    cleanup (eliminating a ~680 MB/region temp leak) and added `--resume` +
    per-region error resilience to `verify-pe32-init-parity.py`.
- **Verification & Remaining Documented 37-Region Boundaries (`live_equivalence` / `live_replacement` remain unpromoted):**
  - All 7 `apps/native-encounter` C++ suites passed (`19s`), all 4 Python suites
    passed (`native-all37`: `37/37`, `0` issues), and `./tools/original-manifest.sh verify`
    (`2,927/2,927`) passed.
  - 37-region tick-1 diff highlights: `Celtic_R2` **`0` total divergences**;
    `Celtic_R4` & `Celtic_R5` `0` creature/header/EVT divergences; `37/37` `0`
    header divergences; `0/16` `bravery` divergences; `6` remaining EVT diffs
    across all 37 regions (`Celtic_R9 EVENT_65` shipped `Valid = TRUE ` trailing-space
    case-sensitivity quirk + 4 tick-1 `prePause`/`postPause` countdowns).
  - Remaining tracked architectural boundaries surfaced by the 37-region sweep:
    1. `poolCapacity = 32` cap truncating 8 large regions (`Medieval_R4` 45,
       `Medieval_R5` 59, `Medieval_R15` 40, `Greek_R12` 34, `Medieval_R7/R9/R14` 34–35).
    2. `Wizard = True` EVT deployments using portal arrival (`state = 1`) on tick 1
       in `Chaos.exe` vs instant spawn (`state = 2`) in Native.
    3. Probabilistic MPS artifact/creature `mapRng` ordering (`wobj` & wandering
       counts).
    4. Wine Region-1 swap harness loading Celtic Cornelius (`200/50/46`) on
       Greek/Medieval regions (`112` slot-0 harness-only diffs).

## Tick-by-Tick PE32 Micro-Diff Parity Milestone #2 — Combat AI, Fine Range LOS & Roam Init (`apps/native-encounter/{combat_internal.hpp,combat_ranged.cpp,wizards_projectiles.cpp,species.cpp,campaign_mission.cpp,campaign_mission_actions.cpp,pe32_parity_dump_main.cpp}`, `runtime/differential-oracle/oracle_observer.c`, `tools/verify-pe32-micro-diff.py`), 2026-12-22

Disassembled the two exposed `Celtic:1` combat-AI micro-diff divergences against
live NoCD `Chaos.exe` (`40209ca7`) and closed all underlying simulation & oracle
parity bugs:

- **Exact `Creature::FindRangedOpponent` (`0x00516540..0x005167f6`) & fine-coordinate 3D Euclidean range (`0x00515620 -> 0x004e1400`) (`apps/native-encounter/{combat_internal.hpp,combat_ranged.cpp,wizards_projectiles.cpp}`):**
  - Replaced nearest-only ranged target picking in `Combat::bestRangedOpponentSlot`
    with the exact PE32 scoring loop (`max(0, 700 - hp - dist*20) + lrc*5 + (wizard?100:0) + ((R250::Next() & 0x7fffffff) % 50)`
    at `0x0051674a`), matching Wine's exact tick-21 PRNG draws.
  - Replaced coarse cell `creatureDistance` checks in `bestRangedOpponentSlot`
    and `rangedInRange` with wrapped 3D fine-coordinate Euclidean distance
    `< FireRange << 5` (`pe32WithinFineRange`, matching `0x004e1400`).
  - Fixed `hasClearProjectileShot` (`wizards_projectiles.cpp`) and
    `fireCreatureProjectile` (`combat_ranged.cpp`) so ballistic creature spells
    (e.g. Brownie `SPELL_94` with `SpellDef.Range=6` vs `CreatureDef.FireRange=8`)
    honor `std::max(spellRange, a.rangedDistance)` rather than truncating at
    `SpellDef.Range`, closing the tick-21 `FoeBrownie` ranged-retaliation miss.
  - Updated `pe32_parity_dump_main.cpp` to emit true sub-tile `a.finePosition`
    (matching `Chaos.exe` `+0x14/+0x18/+0x1c`).
- **Exact `roamRange` / `roamAnnulus` / `roamInterval` / `roamCooldown` init (`0x0050659e`, `0x00569133..0x005691d9`, `0x004f05dd`) (`apps/native-encounter/{species.cpp,campaign_mission_actions.cpp,campaign_mission.cpp}`):**
  - Verified from disassembly that `Creature::Init` (`0x0050659e`) and EVT
    `DEPLOYMENT` (`0x00569139`) initialize `roamRange (+0xbdb) = 0` and
    `roamCooldown (+0xbeb) = 0`, while `CreatureDef.WanderDist` populates
    `roamAnnulus (+0xbe3)` and `CreatureDef.WanderDelay` populates
    `roamInterval (+0xbe7)`. Roaming is enabled only by explicit EVT
    `WanderRange (+0x3b0)` or MPS Wandering spawn (`0x004f05dd`). Eliminated
    spurious tick-16 roaming on EVT-deployed `FoeBrownie`.
- **Tick-0 `reseed 1` sync & simulation-vs-cosmetic PRNG separation (`runtime/differential-oracle/oracle_observer.c`, `tools/verify-pe32-micro-diff.py`):**
  - Executed `reseed 1 <seed>` on `tick == 0` entry of `World::Update` before
    tick 1 advances so both engines draw bit-identical tick-1 idle animation
    variants.
  - Verified from disassembly (`0x00546b15`, `0x0049717d`, `0x0054671a`) that
    `R250` instance `0x006574c8` is Chaos.exe's cosmetic/visual particle PRNG,
    separate from deterministic simulation `R250` (`0x006e1ac8`). Filtered
    `0x006574c8` from simulation PRNG diffing in `verify-pe32-micro-diff.py`.
- **Test update (`tests/native-realm-battle-test.cpp`):**
  - In the slot-4 corpse-decay recycling check, fall back to attacking enemy
    wizard (slot 1) if idle Brownie (slot 2) finishes enemy Troll (slot 3) at
    exact PE32 `FireRange` during the ~500-tick decay wait.
- **Verification (`live_equivalence` and `live_replacement` remain unpromoted):**
  - All 7 `apps/native-encounter` C++ test suites passed (`19s`).
  - All 4 Python test suites (`test-pe32-init-parity.py`,
    `test-pe32-micro-diff.py`, `test-differential-oracle.py`,
    `test-differential-oracle-filmstrip.py`) and
    `./tools/original-manifest.sh verify` (`2,927/2,927`) passed.
  - Headless PE32 micro-diff against live Wine `Chaos.exe` (`40209ca7`, `--command-delay-ticks 2`):
    - `celtic1_idle_reseed`: **`EXACT_MATCH` (`0` divergences across `20/20` ticks, `4/4` bit-exact sim PRNG draws in ticks `1..20`)**.
    - `celtic1_move_stop`: **`EXACT_MATCH` (`0` divergences across `25/25` ticks, `4/4` bit-exact sim PRNG draws)**.
    - `celtic1_attack_engage`: **`EXACT_MATCH` (`0` divergences across `30/30` ticks, `10/10` bit-exact sim PRNG draws, including tick-21 `FoeBrownie` ranged retaliation `behavior=10, action=8, target=AllyRedcap`)**.
    - `celtic1_cast_fireball`: **`6/6` bit-exact simulation PRNG draws** (`2,588`
      cosmetic `0x006574c8` particle draws filtered); `0` state divergences on
      ticks `1..21` and tick `25` (exact tick-6 cast/mana, tick-10 `-20 HP`
      impact, tick-21 `FindRangedOpponent`, and identical `selectRetaliation`
      flee `behavior=11, action=2`). Remaining documented boundary: 3-tick
      `phase20` stagger offset (`ticks 22..24`, `6` field diffs) solely because
      Native `CampaignMissionSession` reserves slots `1..3` for dormant rival
      wizard (tested by `native-campaign-mission-test`) and starter guards,
      placing `TargetRedcap` at `slot 4` (`4 % 20 == 4`, firing at tick 25) vs
      `Chaos.exe`'s dense `slot 1` (`1 % 20 == 1`, firing at tick 22).

## Tick-by-Tick PE32 Micro-Diff Parity Milestone #1 (`apps/native-encounter/{campaign_mission,combat,pe32_parity_dump_main}.cpp`, `runtime/differential-oracle/oracle_observer.c`, `tools/{pe32_oracle_v4,verify-pe32-micro-diff}.py`), 2026-12-22

Closed all four pinpointed `Celtic:1` micro-diff & map-gen PRNG items against
live `Chaos.exe` (`40209ca7`) captures:

- **Pre-tick-1 wizard idle binding (`apps/native-encounter/campaign_mission.cpp`):**
  Bound pre-placed player wizard slot `0` into a multi-frame idle animation
  (`action = 1`, `actionCallback = 1`, `animationOffset = 64 + variant*8`) in
  `CampaignMissionSession::initializeBindings()`, matching `Chaos.exe`'s
  pre-tick-1 wizard spawn state and eliminating the `+2` spurious tick-1
  `idleGesture`/`changeAction(1)` PRNG draws on slot `0` across all 4
  micro-diff scenarios (`prng(W/N)` on `celtic1_move_stop` now `4/4` exact).
- **Autonomous `strategicCreatureWork` aggro range (`apps/native-encounter/combat.cpp`):**
  Removed the fabricated `std::max(..., a.rangedDistance * 2)` override in
  `f.ownerWork` so Wandering/controller-less target acquisition strictly obeys
  `Chaos.exe 0x005210e0` (`strategy.cpp:84-88`: `(FearHate_Matrix[sp][tgt] + fearBias) * 2`),
  closing the tick-15 `Redcap1_1` ranged-aggro divergence (`celtic1_idle_reseed`
  now has `0` state divergences across all 20 ticks).
- **2-tick `NetClient` command-buffer alignment & logical target-identity diffing
  (`pe32_parity_dump_main.cpp`, `pe32_oracle_v4.py`, `verify-pe32-micro-diff.py`):**
  Added `--command-delay-ticks` (default `2` for Wine comparison on non-`reseed`
  commands, `0` for `native-only`), normalized `targetSlot` comparison by
  target actor identity `(owner, species, ordinal)`, and guarded `ticksCompared == 0`
  against printing `EXACT_MATCH` (now returns exit code `1` with `NO_TICKS_COMPARED`).
- **Deterministic map-gen section-stitcher seeding (`runtime/differential-oracle/oracle_observer.c`):**
  Extended `oracle_on_prng_seed` (`R250::Seed` `0x0054e170`) to deterministically
  override `GetTickCount()` seeds at the NoCD `Chaos.exe` map-gen stitcher
  return VAs (`0x004e870a`, `0x004e8a6f`) using a monotonic retry offset
  (`g_prng_seed_override_val + g_mapgen_seed_attempt++`, avoiding `.CFG`
  decryption sites `0x004a1c25`/`0x004a1c57`).
- **Verification (`live_equivalence` and `live_replacement` remain unpromoted):**
  - All 7 `apps/native-encounter` C++ suites passed (`19s`).
  - All 4 Python suites (`test-pe32-init-parity.py`, `test-pe32-micro-diff.py`,
    `test-differential-oracle.py`, `test-differential-oracle-filmstrip.py`),
    `native-all37` (`37/37`, `0` issues), and `./tools/original-manifest.sh verify`
    (`2,927/2,927`) passed.
  - Live Wine `verify-pe32-micro-diff.py run --scenarios all --command-delay-ticks 2`:
    - `celtic1_idle_reseed`: **`0` state divergences across all `20/20` ticks**
      (`2` PRNG-only diffs: tick-1 pre-reseed word + tick-12 draw count).
    - `celtic1_move_stop`: **`0` state divergences across all `25/25` ticks**,
      `prng(W/N)=4/4` (only `1` pre-reseed tick-1 word diff; post-reseed tick-21
      PRNG draws bit-exact).
    - `celtic1_cast_fireball`: **`0` state divergences across ticks `1..21`**
      (exact tick-6 cast & `-6` mana `12800->11264`, exact tick-10 Fireball
      impact `-20 HP` `110->90`; first state divergence tick 22 `TargetRedcap`
      `behavior=11` vs `10`).
    - `celtic1_attack_engage`: **`0` state divergences across ticks `1..11`**
      (first state divergence tick 12 `FoeBrownie` standing-ranged retaliation
      `behavior=10, action=8` vs `behavior=1`).
  - Live Wine `verify-pe32-init-parity.py run --regions Celtic:1`: `hooks=0xff`,
    `0` static divergences (`28` species / `5,488` HTH entries / `103` spells /
    `123` objects), `hdr=0, cr=0, evt=0, wobj=1` (1 random-section Fruit;
    stitcher PRNG algorithm/attempt parity between native `region_stitch.cpp`
    and `Chaos.exe` remains an open boundary).

## PE32 Tick-1 Init & Micro-Diff Parity Fixes (`apps/native-encounter/{species,realm_battle,spell_catalog,wizard_profile,combat_world_artifacts,encounter.hpp,realm_map,campaign_mission.{hpp,cpp},campaign_mission_loader,pe32_parity_dump_main}.cpp`, `runtime/differential-oracle/oracle_observer.c`, `tools/verify-pe32-{init-parity,micro-diff}.py`), 2026-12-21

Resolved all static load-time clamp divergences, tick-1 wizard magic-resistance
recovery, MPS world-object & wandering-creature initialization, PE32 army-index
mapping, EVT parity reporting, and micro-diff harness issues surfaced by
`tools/verify-pe32-init-parity.py` and `tools/verify-pe32-micro-diff.py`
against live `Chaos.exe` (`40209ca7`) captures:

- **Static `CreatureDef` & `SpellDef` load clamps (0 remaining static divergences):**
  - `apps/native-encounter/species.cpp` & `pe32_parity_dump_main.cpp`: clamped
    `CreatureDef.Health` to `[1, 500]` (`Chaos.exe` `0x00502fcb..0x00503019`,
    resolving species 18 `540->500`, 20 `536->500`, 27 `1000->500`) and
    `CreatureDef.ImmuneSystem` to `[1, 100]` (`0x005031c4..0x00503203`,
    resolving species 22 `0->1`).
  - `apps/native-encounter/{realm_battle,spell_catalog,wizard_profile}.cpp`:
    clamped `SpellDef.Speed` to `[1, 32]` (`0x0057aaff..0x0057ab3e`, resolving
    spells 44 `45->32` and 55 `0->1`) and `SpellDef.BalanceAmount` to `[0, 100]`
    (`0x0057adbd..0x0057adfc`, resolving spells 55/91/92 `200->100`).
- **Wizard `magicResist` tick-1 recovery (`apps/native-encounter/combat_world_artifacts.cpp`):**
  Aligned `Combat::advanceCreatureMrRecovery()` with `Chaos.exe`
  `0x004f9e90..0x004f9ecb` by comparing `creature+0x84` against
  `CreatureDef[species].MagicResist` (`+0x28`, `50` for wizards) rather than
  capping at the WZD starting value (`45`), closing the `Celtic:1` tick-1 `46` vs
  `45` divergence.
- **MPS `WorldObject` & wandering-creature spawning + PE32 army-index mapping
  (`encounter.hpp`, `realm_battle.cpp`, `realm_map.cpp`, `campaign_mission.{hpp,cpp}`,
  `campaign_mission_loader.cpp`):**
  - Preserved full `MpsArtifactSpawn` `(position, objectId, chance, dataA, dataB)`
    from stitched MPS files and populated `c.native.worldObjects` on campaign
    mission initialization for selected Places of Power (`objectId=61`) and MPS
    artifacts using the exact `Chaos.exe` `0x004e08e4..0x004e092a` roll
    `(((R250 & 0x7fffffff) % 99) + 1) - clamp(ArtefactDeployOffset[oid], -100, 100) <= chance`.
    On `Celtic:1`, all 6 guaranteed objects (`1x` Fruit, `3x` Fish, `2x` PoP) now
    match `Chaos.exe` cell-for-cell.
  - Populated MPS wandering creatures using `0x004e0f17..0x004e0f5d`
    (`CreatureDeployOffset`, `MaxWanderingCreatures`) on the `Wandering` army
    while preserving 6 reserved upper pool slots and world-summon generation
    invariants.
  - Added `CampaignMissionSession::pe32OwnerForNativeOwner` backed by `<Realm>.cfg`
    `Army_N` indices so parity dumps map `Medieval:1` (`Army_0=Wandering`,
    `Army_1=Cornelius`, `Army_2=Gurgurant`) cleanly without breaking Native's
    `owner 0 = player` architecture.
- **EVT parity & micro-diff harness/scripts (`pe32_parity_dump_main.cpp`,
  `oracle_observer.c`, `verify-pe32-{init-parity,micro-diff}.py`):**
  - Emitted `eventType=0` for `Valid = False` events (`Chaos.exe` `0x00543313`
    early jump) and live `prePauseRemaining` when armed (`0` EVT divergences
    across `Celtic:1`, `Greek:1`, `Medieval:1`).
  - Emitted `ORACLE_REC_SIM_STATUS` for all creatures when `g_log_prng_enabled`
    is set so non-wizard `magicResist` is recorded in micro-diff snapshots.
  - Wrapped `mission.command` in `try/catch`, mapped dense active-actor ordinals
    to native slots, and corrected micro-diff EVT deployment scripts to use
    authentic `DeployedArmy`/`DeployedCharacter`/`DeploymentLocation` keys.
- **Verification & remaining documented boundaries (`live_equivalence` and
  `live_replacement` remain unpromoted):**
  - All 7 `apps/native-encounter` C++ suites passed (`native-campaign-mission-test`,
    `native-multi-wizard-test`, `native-wizard-spellbook-test`,
    `pure-native-spell-artifact-parity-test`, `native-all-species-test`,
    `native-realm-battle-test`, `native-wizard-wzd-ai-test`).
  - Offline PE32 init diff across `Celtic:1`, `Greek:1`, `Medieval:1`:
    `creatureDefs=0`, `hthMatrices=0` (5,488/5,488), `spellDefs=0`,
    `objectSpecs=0` (738/738), `evt=0` across all 3 realms, `Celtic:1`
    `hdr=0, cr=0, evt=0, wobj=1` (1 random-section Fruit at `[41,9,4]` from
    unseeded `0x6be770` map-gen PRNG; all 6 specific-section objects match
    cell-for-cell). `native-all37` passed `37/37` regions (`0` issues).
  - Live Wine `verify-pe32-micro-diff.py run --scenarios all` completed 4/4
    scenarios with exit code 0 (`cmds=1/1, 3/3, 2/2, 2/2`): `celtic1_idle_reseed`
    0 state divergences ticks `1..14` (first state div tick 15 Redcap ranged
    aggro); `celtic1_move_stop` 8 total divs across 25 ticks; `celtic1_attack_engage`
    and `celtic1_cast_fireball` both deploy & execute cleanly (both engines spend
    exact `-6` Fireball mana `12800->11264` and `-20` damage `110->90`, separated
    by `Chaos.exe`'s 2-tick `NetClient` turn buffer). Remaining open simulation
    boundaries: `0x6be770` map-gen PRNG seeding for random sections, tick-1 `+2`
    player-wizard PRNG draws, 2-tick `NetClient` command-queue latency, and
    tick-15 Redcap ranged-aggro trigger timing.

## Backfill: Align Native Corpse Lifecycle, Decay Stages & `IsUndead` Flag with PE32 (`apps/command-session/native_providers.*`, `apps/native-encounter/`, `apps/scene-session/`, `apps/qt-shell/campaign_parity_auditor.cpp`, `tests/pure-native-spell-artifact-parity-test.cpp`), 2026-12-21

*Backfilled from accepted commit `da7db8509` (review receipt `change-67415b60873b2f51`; no new execution or status promotion).*

- **Change:** Wired PE32 `DeathEnvironment` (`CreatureDieTime` and `IsPhysical`) into `nativeProviders`, fixed `actor+0xf8` (`ai.physical`) to store `IsUndead` per `Chaos.exe` `0x00502f41..0x00502fa6`, unified live corpse actors with Raise Dead consumption and cold `CMD1` persistence, and aligned physical missile immunity and scene corpse/VFX checks with `NativeCreatureType::isPhysical`.
- **Recorded verification & boundary (`live_equivalence` / `live_replacement` remain unpromoted):**
  - Built with Clang 22.1.8 (`-Wall -Wextra -Werror -pedantic`, `RelWithDebInfo`) and passed 9 `apps/native-encounter` test suites: `pure-native-spell-artifact-parity-test` (`10/10`, including new `CorpseLifecycleParity` covering 4-stage `CreatureDieTime` decay, `0x0050d64b` species/illusion eligibility, Troll/Redcap corpse selection, Raise Dead live actor consumption, and cold `CMD1` resume), `native-all-species-test` (`23/23`), `native-encounter-test`, `native-species-skirmish-test`, `native-realm-battle-test`, `native-campaign-mission-test`, `native-wizard-spellbook-test`, `native-multi-wizard-test`, and `native-wizard-wzd-ai-test`.
  - Built `mnm-encounter-scene` and `pure-native-campaign-auditor`, and passed `./tools/original-manifest.sh verify` (`2,927/2,927`).
  - Live PE32 observation and visual replay equivalence remain unpromoted.

## Closure of Final Five `combat.cpp` PE32 Provider Callback Gaps (`apps/native-encounter/{combat.cpp,spell_catalog.cpp}`, `tools/verify-pe32-provider-spell-matrix.py`, `research/runtime/native-encounter-provider-spell-matrix.md`), 2026-12-21

Closed all five remaining gameplay gaps identified by the top-down `Chaos.exe`
(`40209ca7`) provider VA audit in `apps/native-encounter/combat.cpp` (0 `[GAP]`
entries remaining in `Combat::services()`):

- **Lure periodic pull aura (`maintenance.repairStatus`, `0x00514040` + `0x00515270`):**
  Separated authentic `SPELL_50` Lure (`maint.statusEffect == 50`, persisted in
  `CMD1` and cleared on expiry/Disenchant/death) from Terror/Fear/Lorelei/Hypnotic
  Gaze on `status780`, and wired `Combat::pulseLureAura` using `SPELL_50.SpellStrength`
  vs target intelligence over sight/LOS (`0x00515270`) to call `commands->target`
  (`0x0050ad10`) and latch `other.block784 = 1`.
- **Adjacent-enemy disengage delay (`execution.movementRenewal`, `0x00516fd0`):**
  Wired `Combat::hasAdjacentHostileForRenewal` checking `!block723`, `!status819`
  (Levitate), visibility (`other.ai.visible[owner] != 0`), and
  `NativeCreatureGeometry::reach` (`0x0050bd60`).
- **Flying duplicate-waypoint spiral scatter (`execution.duplicateMove`, `0x00517e80` + `0x00517db0`):**
  Wired `Combat::resolveSpiralDuplicateCell` over the exact 16-entry
  `0x005e5408`/`0x005e53cc` spiral table (`1x` diag, `2x` card, `2x` diag, `4x` card)
  checking `legal` (`0x00414940`) and `line` (`0x00517db0` -> `0x004f4ba0`), deriving
  deterministic spiral progression from persisted `orders.back().destination`.
- **Adjacent Gooey Blob / obstacle step-short fallback (`movement.fallback`, `0x0050ed80` + `0x0050ef94`):**
  Wired `Combat::tryAdjacentObstacleFallback` with the `0x0050ef94` species
  exclusion `{0, 22, 24, 25, 26}`, destination adjacency check for `(flags & 0x30) == 0x20`,
  destructible world objects, or active Gooey Blob (`SPELL_33` / `EffectType 0x1a`),
  pausing (`action 15`, `routePhase 1`, `cooldown 10`) when blob `remainingTicks <= 10`
  and issuing `action 18` interact strike otherwise (plus Gooey Blob chipping in
  `callbacks.interactionHit`).
- **Crushable / morphing terrain tiles (`completion.terrain` & `movement.invalidate`, `0x0051aa30` `+0xc8` -> `0x004eb820`):**
  Extended `Combat::stepOnFireTile` -> `Combat::checkStepTileFireAndCrush` to read
  `TerrainValidityRecord` offset `+0xc8` (`unknown_b1[0x17..0x1a]`, probing `z - 1`
  when `classification_94 == 16`), morph `cell.kind` and `cell.flags` bits `0..1`
  identically to `0x004eb820`, increment `cellEpoch`, and call `syncEditedCell`.
- **Verification & scope boundary (`live_equivalence` and `live_replacement` remain unpromoted; static PE32 anchors + pure-native headless tests only):**
  - `tests/test-pe32-provider-spell-matrix.py`: **PASS** (`30/30` binary VA anchors,
    `103/103` spell VAs, `41/41` unique handlers, `0` remaining `// [GAP]` entries).
  - Full `apps/native-encounter` CTest suite + `native-wizard-encounter-test` +
    `pure-native-spell-artifact-parity-test` (all 5 new callbacks covered) +
    `./tools/original-manifest.sh verify` (`2,927/2,927`).

## Top-Down PE32 `combat.cpp` Provider & 104-Spell Dispatch Matrix (`apps/native-encounter/{combat.cpp,spell_catalog.{hpp,cpp},encounter.hpp,realm_battle.cpp}`, `apps/command-session/native_providers.cpp`, `research/runtime/native-encounter-provider-spell-matrix.md`), 2026-12-21

Closed the `noop`/`no` provider matrix in `apps/native-encounter/combat.cpp`
and refactored `apps/native-encounter/spell_catalog.cpp` from ad-hoc
`if (spell == N)` / `switch (spell)` chains into data-driven dispatch tables
keyed by PE32 `Chaos.exe` `0x0048b0f0` handler kind:

- **`combat.cpp` provider callback VA audit & closures (`apps/native-encounter/combat.cpp`, `apps/command-session/native_providers.cpp`, `research/runtime/native-encounter-provider-spell-matrix.md`):**
  - Mapped all `29` previously `noop`/`no` callbacks in `Combat::services()` to
    their exact `Chaos.exe` (`40209ca7`) caller & callee VAs (`27` verified
    binary anchors in `tools/verify-pe32-provider-spell-matrix.py`).
  - Closed real gameplay callbacks directly: `execution.adjustDuplicate`
    (`0x00514630`), `completion.terrain` & `movement.invalidate` (`0x0051aa30`
    active `SPELL_58` Fire step ignition + `0x0051f5e0` type-27 auxiliary anim
    clear), `movement.clearOverlay` (`0x00464c80` bound in `NativeContext::body`
    in `native_providers.cpp`), `maintenance.repairFlight` (`0x0051ef60`
    Ornithopter forced landing), `death.releaseReference` (`0x0052af60`
    decayed corpse removal), and `death.releaseUpkeep` (`0x0050d695..0x0050d6f8`
    owner-planner contribution credit).
  - Classified remaining entries explicitly with static PE32 proof: `4`
    unconditionally implemented in `native_providers.cpp` (`0x00517580`,
    `0x00516ee0`, `0x00516d60`, `0x00514360`), `4` owned by alternate phases
    (`0x0051a8f0` -> `advanceWorldObjects`, `0x0050f850` -> `DoorGateSystem`),
    `10` intentionally omitted presentation/UI/debug/legacy-AI hooks, and `4`
    tracked gaps (`0x00516fd0`, `0x00517e80`, `0x0050ed80`, `0x00514040`).
- **104-spell data-driven dispatch tables & CFG parameter pulls (`apps/native-encounter/{encounter.hpp,realm_battle.cpp,spell_catalog.{hpp,cpp}}`):**
  - Removed the duplicate Gooey Blob warmup block formerly copied into `case totem:`.
  - Added `Pe32SpellHandlerKind`, `Pe32SpellDescriptor`, and the complete
    104-entry `pe32SpellDescriptorTable()` (`SPELL_0..SPELL_103`) matching all
    `103/103` `Chaos.exe` `0x0048b0f0` jump-table VAs (`41/41` unique handlers).
  - Replaced all `if (spell == N)` and `switch (spell)` chains with eight
    function-pointer dispatch tables keyed by `Pe32SpellHandlerKind`, pulling
    `Data1`, `LOFType`, `Damage`, `Duration`, `SpellStrength`, `Radius`,
    `ManaCost`, `Speed`, `Range`, and resist flags straight from `SPELLS.CFG`
    (`loadProfileSpellCfg` + `loadSpellCatalogMetadata`), creature traits from
    `CREATURE.CFG`, and ingredient recipes from `MITEMS.CFG`.
- **Verification & scope boundary (`live_equivalence` and `live_replacement` remain unpromoted; static PE32 anchors + pure-native headless tests only):**
  - `tests/test-pe32-provider-spell-matrix.py`: **PASS** (`27/27` provider VAs,
    `103/103` spell VAs, `41/41` unique handlers), plus `test-pe32-spell-handlers.py`
    (`9/9`) and `test-pe32-spell-effects.py` (`4/4`).
  - Clang 22.1.8 (`-Wall -Wextra -Werror -pedantic`) headless suites:
    `pure-native-spell-artifact-parity-test` (`9/9`, including `ProviderAndSpellMatrix`),
    `native-wizard-spellbook-test`, `native-encounter-test`, `native-realm-battle-test`,
    `native-campaign-mission-test`, `native-wizard-encounter-test` (`402,723` checks),
    `native-all-species-test` (`23/23`), `native-wizard-wzd-ai-test`,
    `native-multi-wizard-test`, and `./tools/original-manifest.sh verify` (`2,927/2,927`)
    all passed cleanly.

## Cross-Platform Qt6::Network UDP/TCP Lockstep Transport & Multi-Process Loopback Verification (`apps/lockstep-net/`, `tests/qt-lockstep-transport-test.cpp`, `tests/test-qt-lockstep-multiprocess.py`), 2026-12-16

Added a cross-platform `Qt6::Core` + `Qt6::Network` LAN transport adapter over
the pure-native Qt-free 20 Hz PE32 lockstep protocol (`game/simulation/pe32_lockstep.{hpp,cpp}`)
with zero POSIX/Win32 socket headers, zero `Qt6::Widgets`, and zero Wine/PE32
dependencies:

- **Transport library `mnm-qt-lockstep-transport`** (`apps/lockstep-net/{lockstep_transport.hpp,lockstep_transport.cpp,CMakeLists.txt}`):
  - Compiled with `QT_NO_KEYWORDS` and `-Wall -Wextra -Werror -pedantic`.
  - Supports `LockstepNetMode::Udp` (1 datagram = 1 versioned `MNL1` packet `<= 1024 B`)
    and `LockstepNetMode::Tcp` (2-byte big-endian length prefix + `MNL1` payload,
    fail-closed on `0` or `> 1024 B` frames via `appendTcpFramedLockstepPacket` /
    `tryPopTcpFramedLockstepPacket`).
  - `QtLockstepHostServer` wraps `Pe32LockstepHost` with expected peer-slot
    pre-registration, UDP/TCP endpoint binding, unicast `HostResendRequest`
    (`opcode 19`) reply routing, and optional deterministic single-frame drop
    fault injection (`LockstepHostFaultConfig`) for resend verification.
  - `QtLockstepPeerClient` wraps `Pe32LockstepClient` with `QUdpSocket` /
    `QTcpSocket` I/O, lobby/chat/frame/disconnect helpers, and a cross-platform
    `QTimer` + `QElapsedTimer` automatic `opcode 19` stall-resend watcher.
- **Standalone peer runner `mnm-lockstep-peer`** (`apps/lockstep-net/lockstep_peer_main.cpp`):
  - Cross-platform CLI (`--role host|peer`, `--mode udp|tcp`, `--port 0`,
    `--frames`, `--drop-frame`, `--corrupt-prng-frame`) driving deterministic
    `mnm::game::World` simulation and reporting SHA-256 `encodeSnapshot` digests.
- **Validation & scope boundary (`live_equivalence` and `live_replacement` remain unpromoted; this proves pure-native Qt6::Network transport & multi-process lockstep determinism, not live DirectPlay wire capture against `Chaos.exe`):**
  - `apps/lockstep-net/` CTest **2/2 PASS** (`0.61s`):
    - `qt-lockstep-transport` (`tests/qt-lockstep-transport-test.cpp`): byte-by-byte
      TCP framing + oversized `> 1024 B` rejection, UDP 2-peer 32-frame match,
      UDP dropped frame 15 + `opcode 19` resend recovery, TCP 2-peer match with
      pause/resume (`opcode 26`/`27`), 1-bit PRNG desync negative control, and
      malformed UDP datagram rejection.
    - `qt-lockstep-multiprocess` (`tests/test-qt-lockstep-multiprocess.py`):
      3-process OS loopback matches (1 host + 2 peer `mnm-lockstep-peer`
      processes) confirming byte-identical `World` SHA-256 (`4443bd87a9bb...`)
      across UDP, UDP drop-frame-15 + automatic `opcode 19` resend recovery
      (`1/1`), and TCP, plus 1-bit PRNG corruption desync negative control
      (`"message validation: random numbers out of synch"`).
  - `tools/audit-s8-readiness.py --binary .../mnm-lockstep-peer --strict` **PASS**
    (`NEEDED` strictly `libQt6Network`, `libQt6Core`, `libstdc++`, `libm`,
    `libgcc_s`, `libc`; `0` violations) and `./tools/original-manifest.sh verify`
    (`2,927/2,927`) **PASS**.

## Binary `MNMCAMP` v7 `Pe32CampaignRating` Persistence & PE32 Parity Matrix Sync (`game/persistence/campaign.*`, `game/persistence/campaign_import.*`, `game/simulation/campaign_progression.cpp`, `research/runtime/pe32-parity-matrix.md`), 2026-12-16

Extended the native `MNMCAMP` binary campaign format with backward-compatible
version 7 support for `CampaignPe32Rating` (`ratingMax` / `ratingEarned`,
`Chaos.exe` globals `0x006e2034` / `0x006e2038`), wired `.SAV` import and
`CampaignProgression` round-tripping, re-enabled exact rating assertions in the
36-region endurance test, and synchronized `research/runtime/pe32-parity-matrix.md`
plus `tools/verify-pe32-all.py`:

- **Backward-compatible `MNMCAMP` v7 codec (`game/persistence/campaign.{hpp,cpp}`, `game/persistence/save_library.hpp`):**
  - Added `CampaignPe32Rating { ratingMax, ratingEarned }` and optional
    `CampaignState::pe32Rating` validated non-negative (`>= 0`).
  - Emits `MNMCAMP` v7 (with optional `graph`, optional `mission`, optional
    `spellbook`, and `ratingMax`/`ratingEarned`) when `pe32Rating` is populated;
    keeps `MNMCAMP` v1..v6 emission and decoding byte-identical when absent.
  - Removed dead duplicate spellbook validation block in `encodeCampaign()`.
- **`.SAV` import & `CampaignProgression` wiring (`game/persistence/campaign_import.{hpp,cpp}`, `game/simulation/campaign_progression.cpp`):**
  - `importOriginalCampaign()` populates `state.pe32Rating` when imported
    `ratingMax > 0 || ratingEarned > 0`, flowing directly into `.mnmc` v7
    sidecars and `loadPureNativeCampaignFromMnmc()`.
  - `CampaignProgression::toCampaignState()` / `fromCampaignState()` now
    losslessly preserve `campaignRating_` across binary `exportBytes()` /
    `importBytes()`.
- **PE32 parity matrix & unified verifier baseline (`research/runtime/pe32-parity-matrix.md`, `tools/verify-pe32-all.py`, `tests/test-pe32-all.py`):**
  - Synced all **20/20** PE32 rows as **Wired** (`20` verifiers / `320` `.text`
    anchors total) and pinned all 20 verifiers in `BASELINE_VERIFIERS`.
- **Verification (Clang 22.1.8 RelWithDebInfo, Ninja + `lld`, zero Wine):**
  - `game/` CTest: **46/46 passed** (v7 round-trip, standalone without
    spellbook, v6 backward-compatibility defaulting rating to `0/0`, negative
    and byte-truncation refusals, `SaveLibrary` v7 inspection).
  - `apps/native-encounter/`: `native-campaign-all-regions-endurance-test
    working/game-nocd --ticks 20` (**37/37** missions, `740` ticks, **3/3**
    `MNMCAMP` v7 realm-conquest round-trips with exact `ratingMax`/`ratingEarned`)
    and `native-campaign-mission-test` passed.
  - `apps/qt-shell/` `pure-native-campaign-test working/game-nocd` (Xvfb):
    **passed** (including `.mnmc` v7 decode and `loadPureNativeCampaignFromMnmc`
    rating restoration).
  - `tools/verify-pe32-all.py --media working/game-nocd --with-tests --strict`:
    **20/20 verifiers, 320 `.text` anchors, 21 unit test files passed**;
    `tests/test-pe32-all.py`: **3/3 passed**;
    `tools/audit-s8-readiness.py --strict`: **PASS** (`0` violations).
  - Scope boundary: static PE32 formula/format persistence and pure-native
    verification only; `live_equivalence` and `live_replacement` remain unpromoted.

## Pure-Native PE32 Isometric Projection, Water/Drowning, Poison/MR Recovery Timers & Speech Box Physics Wiring (`game/simulation/pe32_iso_drowning_speech.*`, `apps/native-encounter/`), 2026-12-16

Wired the static PE32 formulas from `research/runtime/pe32-iso-projection-drowning.md`
and `research/runtime/pe32-combat-modifiers-speech.md` (`Chaos.exe` `40209ca7`)
into pure-native C++17 simulation and encounter execution:

- **Pure-native library `mnm-pe32-iso-drowning-speech`**
  (`game/simulation/pe32_iso_drowning_speech.{hpp,cpp}`):
  - 4-rotation isometric sub-tile projection (`0x004f80f0`, jump table
    `0x004f8214`) with exact signed truncation-toward-zero `/ 2`
    (`pe32TruncDiv2`), toroidal map-seam wrapping (`pe32WrapSignedSubTile`),
    and `SelectTolerence` (`45` px).
  - Water/drowning config parser (`WaterLevel = 6`, `RateOfDrowning = 5`
    clamped `>= 0`) and exact 4-way `swimmingAbility ∈ {0, 1, 2, 3}` drowning
    switch (`0x0052aa96..0x0052ab28`), returning `-rateOfDrowning` HP/tick when
    submerged (never drowning amphibious `swimmingAbility == 3`).
  - `[POISON_POINTS] PoisonDelay` (`0x004e7c42`, missing default `5`, clamped
    `[0, 25]`, retail `4`), `[MR_RECOVERY] MRDelay` (`0x004e7ccd`, missing
    default `30`, retail `60` clamped to `25`), `[GLOBAL_OPTIONS] AlignDrift`
    (`.data` default `256`, clamped `[0, 10000]`, retail `128`), and runtime
    schedule/step helpers (`pe32ScheduleNextPoisonTick`,
    `pe32StepMrRecoveryTick`).
  - Melee positional modifier helper (`pe32EvaluateMeleePositionalModifier`,
    atomically clearing `hasImpetus = false` on strike) and 3-tier
    `[SPEECH_BOX]` scroll physics (`0x005745b0..0x00574617`).
- **Encounter wiring (`apps/native-encounter/{encounter.hpp,realm_battle.cpp,combat.cpp,CMakeLists.txt}`):**
  - `Profile` now parses `pe32WaterDrowning`, `pe32RecoveryTimers`, and
    `pe32SpeechBox` directly from retail encrypted `CFG/Encrypted/chaos.cfg`
    and drives `p.native.maintenance.poisonInterval` from `pe32RecoveryTimers.poisonDelay`.
  - `Combat::advanceCreatureDrowning()` executes per-tick drowning in
    `advancePostCreatureSystems()` using `pe32ComputeDrowningHealthDelta` and
    `Combat::health(..., Entry::signedHealth, delta, -1, -1, true)`.
- **Validation (`live_equivalence` and `live_replacement` remain unpromoted):**
  - `game/` CTest **47/47 PASS** (including `native-pe32-iso-drowning-speech`);
    Debug ASan+UBSan `pe32-iso-drowning-speech-test` **PASS**.
  - Installed-media `apps/native-encounter/` CTest **6/6 PASS** (including
    retail `chaos.cfg` parse + live submerged land vs. amphibious Crocodile
    drowning verification in `tests/native-realm-battle-test.cpp`).
  - `tools/verify-pe32-iso-projection-drowning.py --strict` (`12/12` anchors),
    `tools/verify-pe32-combat-modifiers-speech.py --strict` (`13/13` anchors),
    Python unit tests (`11/11`), `tools/audit-s8-readiness.py --strict`
    (`0` violations), and `./tools/original-manifest.sh verify` (`2,927/2,927`)
    all **PASS**.

## Paired Original-x86 (`Chaos.exe` `40209ca7`) vs. Native-ARM64 Differential Equivalence Harness & Evidence Recording (`tools/pe32-differential-harness.py`, `tests/pe32-differential-probe.c`, `tests/pe32-differential-native.cpp`), 2026-12-16

Added a reusable headless paired binary-vs-native differential equivalence
harness executing unmodified `Chaos.exe` (`40209ca7`) x86 functions under
`muvm`/`FEXInterpreter` alongside compiled pure-native ARM64 C++ libraries on a
shared 162-vector deterministic suite (`tests/pe32_differential_vectors.h`),
with immutable SQLite evidence recording via `coverage_evidence.write_report`:

- **Paired harness & runners:**
  - `tests/pe32_differential_vectors.h`: ILP32/LP64 layout-identical wire
    contract (`PE32_DIFF_MAGIC = 0x50454431`, 162 deterministic vectors across
    9 sub-suites / 6 PE32 subsystems / 11 `Chaos.exe` entry points) plus
    reference R250 matching `0x0054E170`/`0x0054E200`.
  - `tests/pe32-differential-probe.c`: freestanding static i386 probe mapping
    `Chaos.exe` verbatim at `0x00400000` with explicit minimal shims
    (`0x597850`/`0x597870` bump heap, `0x4f7d00` listener tile, `0x466870`
    wizard personality buffer).
  - `tests/pe32-differential-native.cpp` + `audio/pe32_spatial_math.{hpp,cpp}`:
    pure-native Qt-free, Wine-free ARM64 C++ runner linking
    `mnm-pe32-progression-rules`, `mnm-pe32-gameplay-rules`,
    `mnm-pe32-spell-handlers`, `mnm-pe32-evt-vm`, `mnm-pe32-doors-traps-ai`,
    and extracted pure-math PE32 3D spatial helpers (`audio/pe32_spatial_math.cpp`),
    with `--inject-fault` for automated negative-control verification.
  - `tools/pe32-differential-harness.py` & `tests/test-pe32-differential-harness.py`:
    end-to-end runner, exact-int + bounded-float comparator, negative-control
    check, and SQLite evidence writer.
- **Real PE32 parity bugs caught & fixed via paired execution:**
  - `CompleteEvent` (`0x00564D60` at `0x00564E82`) writes `ev->state = 1`
    (not `3`) on `PostPause`/`SoundDelay`; fixed `Pe32EvtState::PostPause = 1`
    in `game/simulation/pe32_evt_vm.hpp`, `tools/verify-pe32-evt-vm.py`,
    `tests/pe32-evt-vm-test.cpp`, `tests/test-pe32-evt-vm.py`, and
    `research/runtime/pe32-evt-script-vm.md`.
  - `AiApplyWizardPersonalityBias` (`0x0040EDB0` at `0x0040EE61..0x0040EE88`)
    clamps adjusted scores to `[-1.0, 0.999]` (strict `> 1.0` matching float32
    `0.01f`); fixed `pe32AiApplyPersonalityBias` in
    `game/simulation/pe32_doors_traps_ai.{hpp,cpp}` and
    `tests/pe32-doors-traps-ai-test.cpp`.
- **Recorded evidence & verification:**
  - Immutable SQLite evidence pointer:
    `research/runtime/pe32-differential-equivalence-20261216.json`
    (`eb0a836f5c301af2432ef2b8e1aaeafc1e17ec9e68c4306eb9d7ae7a56c9e3a8`,
    **162/162 passed**, `0` mismatches, `130/130` exact integer, `32/32` float
    `max_abs_diff = 5.96e-08`, negative control PASS detecting `mana_add[3]`).
  - `game/` CTest (**46/46** after `master` `70e5b51cb` reconcile), `audio/`
    `audio-sound-catalog-test` (installed), `tools/verify-pe32-all.py --with-tests --strict`,
    `tools/audit-s8-readiness.py --strict --binary working/build/game/pe32-differential-native`
    (`0` Wine/Win32 linkage), and `./tools/original-manifest.sh verify` (`2,927/2,927`).
- **Scope boundary:** Headless paired original-x86 vs. native-ARM64 formula
  equivalence only; full live Wine/Win32 gameplay `live_equivalence` and
  `live_replacement` remain unpromoted milestones.

## Wire Pure-Native 20 Hz PE32 Lockstep Multiplayer Protocol & Deterministic 2-Peer Session (`game/simulation/pe32_lockstep.*`, `tests/pe32-lockstep-test.cpp`), 2026-12-16

Added the Qt-free, Wine-free static PE32 20 Hz lockstep multiplayer library
`mnm-pe32-lockstep` (`game/simulation/pe32_lockstep.{hpp,cpp}`) from
`research/runtime/pe32-multiplayer-lockstep.md`, added the comprehensive CTest
suite `native-pe32-lockstep` (`tests/pe32-lockstep-test.cpp`) including a
deterministic 2-peer `World` lockstep simulation with packet loss, `500 ms`
resend recovery, pause/resume, and PRNG desync negative control, and marked
Row 11 **Wired** in `research/runtime/pe32-parity-matrix.md`:

- **Pure-native PE32 lockstep library (`game/simulation/pe32_lockstep.{hpp,cpp}`):**
  - Exact `[NETWORK]` and `[BATTLE_LOG]` config contract (`0x004e70da..0x004e7360`):
    `messageDelayFrames_LAN = 3` (`150 ms`), `messageDelayFrames_NET = 6`
    (`300 ms`), `messageDelayFrames_SERIAL = 6` (`300 ms`), clamped `[0, 10]`,
    `messageResendDelay = 500 ms`, `validationMessages = TRUE`,
    `NumRandomSpells = 10`, `logBufferSize = 0`, `logFileName = "save/event.log"`,
    and `parsePe32NetworkConfig`.
  - Transport enum (`TcpIp=1`, `IpxLan=2`, `Serial=3`, `Modem=4`, `0x00535a4f`),
    unified 28-opcode (`0..27`) partitioning across host receive (`0x005371e0`),
    client receive (`0x00538848`), and battle-event execution (`0x005390e8`),
    plus `pe32FormatChatLine` (`"[%s]: %s"`).
  - Versioned binary wire framing (`encodeLockstepPacket` / `decodeLockstepPacket`,
    magic `MNL1`, strictly bounded to `kPe32LockstepFrameBufferBytes = 1024`
    (`0x400`) bytes, rejecting truncated, oversized, bad-magic, or out-of-range
    buffers).
  - Authoritative frame aggregator `Pe32LockstepHost` (deterministic ascending
    peer-slot merge, lobby/ready/chat/disconnect opcodes `0, 20..22`, and
    authoritative frame cache serving `opcode 19` resend requests).
  - Peer client `Pe32LockstepClient` (lookahead priming, target-frame turn
    buffer, Phase 1 `canAdvanceFrame` stall gate, `500 ms` resend timer,
    embedded battle-event execution `3..14, 25..27`, and per-frame PRNG sync
    validation raising `"message validation: random numbers out of synch"` on
    mismatch).
  - Battle-log 20-byte (`0x14`) header record codec and `Pe32BattleLogPlayer`
    (`0x005383c0..0x00538488`) with `WaitFuture` / `ExecuteNow` / `OutOfSynch`
    (`"Battle event playback out of synch"`) enforcement.
- **Verification (combined tree on `3de4c206d`):**
  - `game/` CTest suite (`Clang 22.1.8`, `Ninja`, `lld`, `RelWithDebInfo`,
    `-Wall -Wextra -Werror -pedantic`): **46/46 passed** including
    `native-pe32-lockstep` (60-frame 2-peer lockstep simulation producing
    byte-identical `World` snapshots, simulated frame-15 packet drop + `500 ms`
    resend recovery, pause/resume window, 1-bit PRNG divergence negative
    control, and battle-log desync check) and `native-pe32-world-tick`.
  - `./tools/original-manifest.sh verify`: `2,927/2,927` original files verified.
  - `python3 -B tools/verify-pe32-all.py --media working/game-nocd --strict`:
    `15/15` verifiers passed (`244` `.text` anchors).
- **Scope boundary:** Static PE32 protocol implementation and pure-native
  multi-peer headless verification only; does **not** promote `live_equivalence`
  or `live_replacement` without live Wine/Win32 DirectPlay/LAN wire captures.

## Wire Exact Static PE32 20 Hz `World::Update` (`0x0046afc0`) Tick Order (`game/simulation/pe32_world_tick.*`, `apps/command-session/`, `apps/native-encounter/`, `apps/scene-session/`), 2026-12-16

Added the Qt-free, Wine-free static PE32 20 Hz master tick scheduler library
`mnm-pe32-world-tick` (`game/simulation/pe32_world_tick.{hpp,cpp}`) matching
`research/runtime/pe32-world-tick-order.md` (`048f56707`) and aligned the live
pure-native encounter and campaign mission tick pipelines to its causal phase
order:

- **Standalone PE32 20 Hz Tick Contract (`game/simulation/pe32_world_tick.{hpp,cpp}`, `game/CMakeLists.txt`, `tests/pe32-world-tick-test.cpp`):**
  - Exact constants & clamps: `kPe32SimHz = 20`, `kPe32TickIntervalMs = 50`,
    `pe32ShouldRunPeriodic512Hook` (`(tick & 0x1ff) == 0`, `0x0046b5e8`),
    `pe32CorridorStepsForTick` (`1` single / `10` burst / `0`, `0x0046b7ae..0x0046b7dc`),
    `pe32ClampSkipXFrames` (`[minFrameSkip, 11]`, `0x004e4d97..0x004e4df4`),
    `pe32ClampMaxSkipXFrames` (`[0, 16]`, `0x004e4e28..0x004e4e70`), and
    `pe32SpellPoolSlotCount` (`125` paused vs. active count live,
    `0x0046b805`/`0x0046b828`).
  - Canonical `Pe32WorldTickPhase` enumeration, `pe32OrderedWorldTickPhases(paused, fowEnabled)`
    (1:1 match with `tools/verify-pe32-world-tick-order.py`), and
    `executePe32WorldTick(state, callbacks, recordPhases)` enforcing all 25
    phases, lockstep `NetClient` / `NetHost` stall early exits, ascending
    `0..7` team controllers, pause/freeze gating of Phases 16–24, periodic map
    update deadlines, and Phase 23 FOW → Phase 24 EVT Script VM causality.
- **Live Pure-Native Tick-Order Wiring (`apps/command-session/{native_providers,native_owner_visibility}.{hpp,cpp}`, `apps/native-encounter/{wizards.hpp,wizards.cpp,combat.cpp,campaign_mission.cpp}`, `apps/scene-session/encounter_scene.cpp`):**
  - Added optional `periodic512Work`, `postCreatureWorldWork`, and
    `refreshVisibilityAfterPostWork` hooks to `NativeConsequences` while leaving
    legacy non-wizard owner-campaign replays unchanged and composing cleanly
    with `maintainNativeRegionalGraphSteps` (`d17d9f806`).
  - Split wizard/world stepping in `wizards.cpp` + `combat.cpp` so Phases 9–10
    (wizard mana regen, pending cast windups, team/wizard controllers, artifact
    timers) run before creature maintenance/pathfinding/AI/combat (Phases 9,
    11–13), while Phases 15–19 (wizard spells/missiles, creature projectiles,
    world objects) run strictly **after** creatures, followed by a non-decaying
    Phase 23 post-creature/spell FOW sight refresh
    (`refreshNativeOwnerVisibilitySight`).
  - Reordered `CampaignMissionSession::step` so Phase 19 doors (`doors_.step`)
    and pre-script battle victory/defeat evaluation run **before** Phase 24 EVT
    Script VM (`runner_.step`), and added `advancePendingDoorTargets()` to
    `EncounterScene::stepSimulationOnly()` for parity with single-stepping.
- **Combined-tree verification (Clang 22.1.8 RelWithDebInfo on `d17d9f806`, Ninja + `lld` + `ccache`, `-Wall -Wextra -Werror -pedantic`):**
  - `game/` CTest: **45/45 passed** (including new `native-pe32-world-tick` and
    `native-pe32-pathfinding-scheduler`).
  - `apps/command-session/` CTest: **5/5 passed**.
  - `apps/native-encounter/` installed-media CTest: **11/11 passed** (including
    new `testPe32WorldTickOrderInvariants` in `native-campaign-mission-test`).
  - `tests/test-pe32-world-tick-order.py`: **passed**.
  - `pure-native-battle-test working/game-nocd` (Xvfb + `llvmpipe`) and
    `tools/audit-s8-readiness.py --media working/game-nocd --strict`: **PASS**
    (`0` Wine/PE32 violations); `./tools/original-manifest.sh verify`:
    **2,927/2,927** verified.
  - Scope boundary: static PE32 `World::Update` scheduling contract and
    pure-native encounter/mission phase alignment only; `live_equivalence` and
    `live_replacement` remain unpromoted.

## Wire Exact Static PE32 Pathfinding Scheduler (`0x0052a780`), Continuation State (`0x006df184`) & 1/10-Step Corridor Obstacles (`0x005404a0`) (`game/simulation/pe32_pathfinding_scheduler.*`, `game/simulation/world.cpp`, `apps/command-session/`), 2026-12-16

Added the Qt-free, Wine-free static PE32 pathfinding scheduler library
`mnm-pe32-pathfinding-scheduler` (`game/simulation/pe32_pathfinding_scheduler.{hpp,cpp}`)
from `research/runtime/pe32-pathfinding-scheduler.md` (`e354e530e`), wired its
recovered `Chaos.exe` (`40209ca7`) scheduling and corridor-repair rules into
`game/simulation/world.cpp` and `apps/command-session/`, and marked Row 13
**Wired** in `research/runtime/pe32-parity-matrix.md`:

- **Pure-native PE32 pathfinding scheduler library (`game/simulation/pe32_pathfinding_scheduler.{hpp,cpp}`, `tests/pe32-pathfinding-scheduler-test.cpp`):**
  - Exact constants (`kPe32TickRouteBudget = 53`, `kPe32ReqBudgetLong = 210`,
    `kPe32ReqBudgetShort = 70`, `kPe32PeriodicModFast = 20`,
    `kPe32PeriodicModSlow = 90`, `kPe32CorridorRingCapacity = 1345`,
    `kPe32CorridorPerCallBudget = 10`, `kPe32CorridorActiveCalls = 1`,
    `kPe32CorridorPausedCalls = 10`, `kPe32CorridorMaxOctDist = 8`,
    `kPe32CorridorMixedPassMaxDist = 5`, `kPe32CorridorMaxNeighbors = 18`).
  - Route budget & round-robin scheduler (`0x0052a780`): `pe32SchedTickRouteBudget`,
    `pe32SchedPeriodicHits`, `pe32SchedAdvancePhase20`/`90`, and
    `pe32SchedRunRoundRobinPass` (cursor hold on continuation suspend, single-pass
    wrap, clear stale active flag on `rc == 0`).
  - Continuation state machine (`0x006df184..0x006df1ac`, `0x005128a0`,
    `0x0051a600`): 7-field key match `pe32ContPrepareSearch`, dual budget
    deduction & `RETURN_CONTINUE = 2` suspension `pe32ContStepTransition` /
    `pe32ContApplyStepResult`, and `pe32ContGuardBlocks` (`active && !deferred`).
  - Corridor obstacle scheduler (`0x0046b7ae..0x0046b7da`, `0x005404a0`):
    `pe32WorldCorridorStepCount` (1-step unpaused vs 10-step paused catch-up),
    `Pe32CorridorRingQueue` (1,345-slot ring buffer), `pe32CorridorOctagonalDistance`
    (torus-wrapped octagonal metric), and `pe32CorridorPairAllowed` (`<= 8` and
    mixed-passability `<= 5`).
- **Native world & command-session wiring:**
  - Wired `game/simulation/world.cpp` and `apps/command-session/runtime.cpp` to
    `pe32SchedTickRouteBudget`, `pe32SchedAdvancePhase20`, and
    `pe32SchedAdvancePhase90` (linked via `mnm-world PUBLIC mnm-pe32-pathfinding-scheduler`).
  - Wired `apps/command-session/native_regional_graph.{hpp,cpp}`,
    `native_state.hpp`, and `native_providers.cpp` to
    `maintainNativeRegionalGraphSteps` using `pe32WorldCorridorStepCount` for
    exact 1-step unpaused vs 10-step paused (`alternate` + `pausedCatchup`)
    corridor maintenance.
- **Verification (Clang 22.1.8 RelWithDebInfo, Ninja + `lld`, `-Wall -Wextra -Werror -pedantic`):**
  - `game/` CTest: **43/43 passed** (including `native-pe32-pathfinding-scheduler`,
    `native-world-wire`, `native-movement-process`, `native-multi-movement-process`).
  - `apps/native-encounter/` + `apps/command-session/` against `working/game-nocd`:
    `native-realm-battle-test`, `native-all-species-test`,
    `native-campaign-mission-test`, and `native-determinism-benchmark-test --ticks 40`
    **4/4 passed**.
  - `./tools/original-manifest.sh verify`: **2,927/2,927**.
  - Scope boundary: static PE32 formula implementation and pure-native headless
    verification only; `live_equivalence` and `live_replacement` remain unpromoted.

## Wire Exact Static PE32 Doors, Scenario Traps & Empirical `ai.cfg` Utility Fusion (`game/simulation/pe32_doors_traps_ai.*`, `doors_gates.*`, `ai_decision_profile.*`, `scenario_runner.*`, `apps/native-encounter/`), 2026-12-16

Added the Qt-free, Wine-free static PE32 rules library `mnm-pe32-doors-traps-ai`
(`game/simulation/pe32_doors_traps_ai.{hpp,cpp}`) from
`research/runtime/pe32-doors-traps-ai-formulas.md` (`3a70bd5b2`), wired its
recovered `Chaos.exe` (`40209ca7`) formulas across `assets/`, `game/simulation/`,
and `apps/native-encounter/`, and marked Row 12 **Wired** in
`research/runtime/pe32-parity-matrix.md`:

- **Pure-native PE32 rules library (`game/simulation/pe32_doors_traps_ai.{hpp,cpp}`, `tests/pe32-doors-traps-ai-test.cpp`):**
  - Doors (`0x00487570`, `0x004F35D0`, `0x0050F850`): exact `[0, 500]` count,
    `[0, 10]` height, and `[0, 9999]` caps; `1/2/4 × Height` vertical span
    multiplier; `0x0080`/`0x0100` post-load and `0xFE7F` clear flags; hardcoded
    open sound `813` (`0x032D`); 1x1/2x2 proximity offsets; and wizard-only
    (`{0, 24, 25, 26}`) locked-door key `51`/`16` unlock check.
  - Scenario Traps (`0x0055AC15`, `0x00569C80..0x0056A897`): typed target,
    terrain-event (`DESTRUCTION`/`COLLAPSE`/`CREATION`), promotion
    (`COMMON`/`LORD`/`KING`), and spell-dispatch (`55` Teleport swap, `60`
    Direct Unsummon + sound `728`, generic cast) classifiers; exact
    `(x*32+16, y*32+16, z*16)` tile-to-pixel center; 4-orientation `CREATION`
    tile variant lookup (`0x0056A8B4`); and exact non-wizard `LORD`/`KING` XP
    grant sequences (`{lordXp+1}`, `{lordXp+1, kingXp+1}`).
  - Empirical `ai.cfg` Utility Fusion (`0x00407F60..0x0040EE61`): full 130-slot
    key table (including shipped CFG typo/colon aliases), exact rational
    hyperbolic normalization `(value - c) / (s + |value - c|)`, weighted
    relativistic velocity addition `tanh(p1*atanh(A) + p2*atanh(x))`, `>200`
    range guard, Möbius/Bayes prior transform (`0x0040ED0E`), `AiScoreSpellCast`
    (`0x0040EC70`), and wizard personality bias (`0x0040EE3C`).
- **Simulation, parser & live encounter wiring (`assets/scenario_script.*`, `game/simulation/{doors_gates,ai_decision_profile,scenario_runner}.*`, `apps/native-encounter/{encounter.hpp,combat.cpp,campaign_mission.cpp,strategic_ai.cpp}`):**
  - Parsed `PoisonCharacter` in `assets/scenario_script.*`, forwarded it through
    `ScenarioTrapAction` with `ACTIVE`/`TRIGGERING` target resolution, and added
    typed PE32 trap helpers.
  - Enforced PE32 clamps, `spanMultiplier`, `COLLAPSE` door registration/opening
    (covering Greek Arena cell doors), and opt-in `pe32RulesEnabled` /
    `tryOpenPe32` (recursive 4-neighbor orthogonal door chains, hardcoded sound
    `813`, 1x1/2x2 proximity offsets, wizard-only key `51`/`16` unlock) in
    `DoorGateSystem` (preserving `MNMDR01` v1 checkpoint compatibility).
  - Replaced placeholder linear normalization and additive weighting in
    `AiDecisionProfile` with exact PE32 hyperbolic normalization, relativistic
    velocity addition, `>200` range refusal, Möbius prior scaling, and
    personality bias, wired into `strategic_ai.cpp`.
  - Wired `CampaignMissionSession::applyTrap` for `DESTRUCTION`/`COLLAPSE`/
    `CREATION` terrain edits, Teleport (`55`), Direct Unsummon (`60`),
    `PoisonCharacter` (`status8d5`), and `grantPe32TrapPromotion` (`LORD`/`KING`
    skipping wizards).
- **Combined-tree verification on `608c4a2d5` (Clang 22.1.8, Ninja + `lld` + `ccache`, `-Wall -Wextra -Werror -pedantic`):**
  - `game/` CTest: **43/43 passed** (`RelWithDebInfo`), plus **3/3 passed**
    under Debug ASan+UBSan (`native-pe32-doors-traps-ai`, `native-doors-gates`,
    `native-ai-decision-profile`).
  - `assets/` `scenario-script-loader-test`: **PASS** across all 36 installed scripts.
  - `apps/native-encounter/` combined-tree installed-media tests: **PASS**
    (`native-campaign-mission-test` including Test 7, `native-wizard-spellbook-test`,
    `native-wizard-wzd-ai-test`, `native-realm-battle-test`, plus full `11/11` run).
  - `tools/verify-pe32-all.py --with-tests --strict`: **13/13 verifiers PASS**;
    `tools/audit-s8-readiness.py --strict`: **PASS** (`0` Wine/PE32 violations);
    `./tools/original-manifest.sh verify`: **2,927/2,927** verified.
  - Scope boundary: static PE32 formula implementation and pure-native headless
    verification only; `live_equivalence` and `live_replacement` remain unpromoted.

## Wire Full Static PE32 Artifact/Object Execution into `apps/native-encounter/`, 2026-12-16

Wired the static PE32 artifact/object dispatch mechanics from
`research/runtime/pe32-artifact-object-dispatch.md` and
`game/simulation/difficulty_artifacts.{hpp,cpp}` into live native encounter
execution (`apps/native-encounter/{combat.cpp,spell_catalog.hpp,spell_catalog.cpp}`):

- **Damage & magic mitigation consumers (`apps/native-encounter/combat.cpp`):**
  - **Amulet of Protection (`21`, `+0x8c5`, `0x00514884`):** immediate 100%
    incoming damage & gaze immunity in `health()` and `typedDamage()`.
  - **Gauntlet of Might (`7`, `+0x81d`, `0x0050c67e` / `0x005148c7`):** `4x`
    outgoing melee damage and `/4` incoming damage composed after Iron Skin via
    `game::pe32ApplyDamageMitigation`.
  - **Hex Pendant (`17`, `+0x821`, `0x004937b0`):** full `DamageKind::magic`
    and gaze immunity.
  - **Salamander Skin (`24`, `+0x8c9`, `0x004938c0`):** fire immunity.
- **World-object activation dispatch (`apps/native-encounter/combat.cpp`, `spell_catalog.{hpp,cpp}`):**
  - Dispatched all `Pe32ObjectDispatchKind` handlers: Food (`0..4,6`, `Data1*4`
    HP), timed buffs (`7, 8, 15, 17, 21, 24, 26` with clamped `1000`-tick /
    `20`-tick timers), Thor's Hammer (`10`, nearest hostile within `20` tiles),
    Campaniform Bell (`11`, `200`-tick AoE stun within `20` tiles), Holy Water
    (`18`, undead AoE), Talisman of Spite (`22`, up to `8` `SPELL_71` Fireballs
    within `8` tiles), Syrinx Pipes (`27`, permanent hyperbolic charm within
    `5` tiles), Dragon's Teeth (`12`, Skeleton `species 11`) and Summoning
    Statues (`28..49, 58`, `species 1..23`) via `performArtifactSummon`,
    Creature Effigies (`62..84`, global species hit `atoi(Data1)`), Drum of
    Convocation (`13`, friendly creature recall via `performTeleport`),
    Shifting Sands (`9`, bounded random teleport), Tangle Seed (`60`, behind-
    caster `Tangle Vine` hazard via `spawnTangleSeedTrap`), Keys (`16, 51, 52`),
    Scrolls/Relics (`53..56, 97..122`), and error-buzzer / no-op refusal
    (`14, 20, 5, 23, 25, 57, 59, 61`).
- **Parity matrix & verification (Clang 22.1.8, Ninja + `lld` + `ccache`, `-Wall -Wextra -Werror -pedantic`):**
  - Updated Row #6 in `research/runtime/pe32-parity-matrix.md` to **Wired**.
  - `apps/native-encounter/` `RelWithDebInfo`: `native-wizard-spellbook-test`
    (with new section `6e` exercising Amulet, Hex Pendant, Gauntlet, Meat x4,
    Dragon's Teeth, Troll Effigy, Tangle Seed, Bell, Drum, Spite, Syrinx Pipes,
    and Skull of Baaal buzzer), `native-realm-battle-test`, and
    `native-species-skirmish-test` all passed.
  - `apps/native-encounter/` Debug ASan + UBSan (`native-wizard-spellbook-test`):
    passed cleanly.
  - `tools/verify-pe32-all.py --with-tests --strict` (`12/12` verifiers, `180`
    anchors, `12` unit-test suites) and `./tools/original-manifest.sh verify`
    (`2,927/2,927` originals) all passed.
- **Scope boundary:** Static PE32 disassembly and headless native encounter
  execution only; live Wine/Win32 pickup/activation traces and
  `live_equivalence` / `live_replacement` remain unpromoted.

## Wire Exact Static PE32 `EVT` / `Script*.CFG` VM Semantics into `ScenarioRunner` (`game/simulation/pe32_evt_vm.{hpp,cpp}`, `game/simulation/scenario_runner.{hpp,cpp}`, `assets/scenario_script.{hpp,cpp}`), 2026-12-16

Added the pure-native static PE32 EVT VM rules library `mnm-pe32-evt-vm`
(`game/simulation/pe32_evt_vm.{hpp,cpp}`) from `research/runtime/pe32-evt-script-vm.md`
(`2710632ef`) and wired its recovered `Chaos.exe` (`40209ca7`) semantics directly
into `assets/scenario_script.{hpp,cpp}` and `game/simulation/scenario_runner.{hpp,cpp}`:

- **Pure-native PE32 EVT VM library (`game/simulation/pe32_evt_vm.{hpp,cpp}`, `tests/pe32-evt-vm-test.cpp`):**
  - Exact constants (`kPe32EvtStructStride = 0x47c`, `kPe32EvtFlagArraySize = 60`,
    `kPe32EvtMaxDependencySlots = 5`) and PE32 enum/keyword parsers (`EventType`
    `0..9` with slot `7` gap, `Pe32EvtState` `0..3`, `DependentCharacterStatus`
    `0..7`, `DependentArtefactStatus` `0..6`, `InterfaceCommand` `0..9`).
  - Exact evaluators for `0x005654eb..0x00565687` (`TimeElapsed`/`TimeLimit`
    window, `Complete1..5`/`InComplete1..5` AND/OR gates, signed inclusive
    difficulty `-1` gate, 60-slot `FlagSet`/`FlagClear` bounds), `0x00566d80`
    `COMMAND` `PrePause` bypass, `0x00566def` `FLAG` `ClearFlag`-before-`SetFlag`
    ordering on `[0, 60)`, and `0x00564d60` `CompleteEvent` `PostPause`/
    `SoundDelay`/infinite-repeat (`-1`) transitions.
- **Script parser & `ScenarioRunner` wiring (`assets/scenario_script.{hpp,cpp}`, `game/simulation/scenario_runner.{hpp,cpp}`):**
  - Added `TimeLimit`, `SoundDelay`, and `FlagClear` parsing to `decodeScenarioScript`.
  - Replaced `ScenarioRunner`'s unbounded `std::set` flag storage with the exact
    60-slot `flagTable_` (`0..59`), preserving `MNMSCR01` v2 snapshot compatibility.
  - Wired `COMMAND` `PrePause` bypass, `ClearFlag`-before-`SetFlag` dual flag
    mutation, `PostPause`/`SoundDelay` completion deferral (including 1-shot
    events), `TimeLimit` + `FlagClear` condition gates, and extended PE32
    character (`DEPLOYED_IN_BATTLE`, `NOT_ALIVE_IN_BATTLE`), artefact
    (`EXISTS`, `USED`, `PICKED_UP`), and `InterfaceCommand` (`0..9`) predicates.
- **Verification:**
  - `game/` CTest: **41/41 passed** (plus combined-tree re-run after `master`
    reconcile: `native-pe32-evt-vm`, `native-scenario-runner`,
    `native-pe32-gameplay-rules`, `native-pe32-spell-handlers` 4/4 passed; Clang
    22.1.8 RelWithDebInfo, Ninja + `lld`, `-Wall -Wextra -Werror -pedantic`).
  - `assets/` against installed `working/game-nocd`: `scenario-script-loader-test`,
    `scenario-script-replay-test`, and `campaign-36-region-playthrough-test`
    (all 36 regions, 36 portals, 833 script events) all passed.
  - `apps/native-encounter/` against installed `working/game-nocd`:
    `native-campaign-mission-test` and `native-wizard-wzd-ai-test` passed.
  - `./tools/original-manifest.sh verify`: `2,927/2,927`.
  - Scope boundary: static PE32 formula implementation and pure-native headless
    verification only; `live_equivalence` and `live_replacement` remain unpromoted.

## Wire Exact Static PE32 Artifact/Object Rules (`0..122`) into `game/simulation/difficulty_artifacts.*`, 2026-12-16

Updated the Qt-free, Wine-free artifact/object catalog and rule helpers in
`game/simulation/difficulty_artifacts.{hpp,cpp}` (`mnm-difficulty-artifacts`) to
match the static `Chaos.exe` (`40209ca7`) `objects.cfg` loader (`0x005446a0`) and
all four runtime dispatch tables documented in
`research/runtime/pe32-artifact-object-dispatch.md`:

- **Exact `objects.cfg` loader truncation & clamps (`0x005448b5..0x00544cbc`):**
  added `clampPe32ObjectData1..4`, `clampPe32ObjectOccurrence`,
  `clampPe32ObjectAnimNum`, and `clampPe32ObjectWeighting` (`Data1/Data2 [0,1000]`
  clamping all six `1200`-tick buff artifacts to `1000` ticks and Chest `-1` to
  `0`; `Data3 [0,100]`; `Data4 [1,6]`; `atoi`-style truncation toward zero on
  fractional effigy damages such as `15.6666666666667 -> 15`).
- **Exact category boundaries & dispatch kinds (`Pe32ObjectDispatchKind`):**
  aligned canonical names with `CFG/battletooltip.cfg` (`STR_98..STR_181`),
  restricted Food to `{0,1,2,3,4,6}` healing `Data1 * 4` HP (`5` Unused no-op),
  fixed Summoning Statues to `28..49` + `58` (`23` species `1..23`), Scrolls to
  `53..56` (`4` scrolls), Creature Effigies to `62..84` (`23` species `1..23`),
  Tangle Seed (`60`), Keys (`16/51/52`, with `16` and `52` unlocking locked
  Chests), error-buzzer items (`14`, `20`), and Switch 1 campaign relic pickups
  (`97..122`, `26` items including `120..122`).
- **Exact combat/magic/utility artifact mechanics:** Gauntlet of Might (`7`,
  `+0x81d`: `4x` outgoing melee & `/4` incoming damage), Hex Pendant (`17`,
  `+0x821`: full spell immunity), Amulet of Protection (`21`, `+0x8c5`: `100%`
  damage invulnerability), Salamander Skin (`24`, `+0x8c9`: fire immunity),
  Glasses of Vision (`15`, `+0x819 = 20` ticks), Dragon's Teeth (`12`: Skeleton
  `species 11` summon), Talisman of Spite (`22`: up to `8` `SPELL_71` Fireballs
  within `8` tiles), Syrinx Pipes (`27`: permanent hyperbolic charm
  `floor((Data2 * 100) / (Data2 + actor_0x84))`), Campaniform Bell (`11`: `200`-tick
  AoE stun), and full `123`-object canonical parity in
  `canonicalInstalledArtifactCatalog()`.
- **Verification (Clang 22.1.8, Ninja + `lld` + `ccache`, `-Wall -Wextra -Werror -pedantic`):**
  - `game/` `RelWithDebInfo` CTest: **41/41 passed** (including expanded
    `native-difficulty-artifacts` and `native-campaign-playthrough`).
  - `game/` Debug ASan + UBSan (`difficulty-artifacts-test`,
    `campaign-playthrough-test`, `pe32-progression-rules-test`): **all passed**.
  - `assets/` `encrypted-cfg-catalog-test working/game-nocd` (all `123/123`
    objects cross-checked against live `CFG/Encrypted/objects.cfg`) and
    `campaign-36-region-playthrough-test working/game-nocd` (36 regions):
    **both passed**.
  - `apps/native-encounter/` compatibility check (`native-wizard-spellbook-test`,
    `native-realm-battle-test` against `working/game-nocd`): **both passed**.
  - `./tools/original-manifest.sh verify`: **2,927/2,927** original files verified.
- **Scope boundary:** Static PE32 disassembly and headless C++ simulation rules
  only; live encounter dispatch for newly surfaced artifact kinds (e.g.
  Talisman of Spite multi-Fireball, Syrinx Pipes charm, effigy global hit) and
  `live_equivalence` / `live_replacement` remain unpromoted.

## Wire Exact Static PE32 Combat, Mana Economy, AI Matrix & Spell Family Formulas (`game/simulation/pe32_gameplay_rules.*` + `apps/native-encounter/`), 2026-12-16

Added the Qt-free, Wine-free static PE32 gameplay rules library
(`mnm-pe32-gameplay-rules` in `game/simulation/pe32_gameplay_rules.{hpp,cpp}`)
implementing all three static `Chaos.exe` (`40209ca7`) formula packs
(`pe32-combat-spell-rank-formulas.md`, `pe32-ai-mana-formulas.md`,
`pe32-spell-effect-families.md`) and wired them into `apps/native-encounter/`:

- **Standalone PE32 gameplay formula library (`game/simulation/pe32_gameplay_rules.{hpp,cpp}`, `game/CMakeLists.txt`, `tests/pe32-gameplay-rules-test.cpp`):**
  - `[COMBAT_MODIFIERS]` `(val * 5) / 2` fixed-point loader (`RelativeHeight=62`,
    `Impetus=125`, `RelativeFacing={0,0,25,62,125,62,25,0}`), 4-tier piecewise
    charge impetus (`0x0050c50a`), exact melee/ranged LRC damage rolls
    (`0x0050c439`, `0x00515d05`), melee stun rolls (`0x0050c77e`), `ApplyDamage`
    Iron Skin + Giant Growth mitigation (`0x00514860`), hyperbolic spell
    resistance `floor((S * 100) / (S + R))` (`0x0048ba74`), and `atoi`-truncated
    `creature.cfg` Lord/King promotion with unique-King-per-species guard
    (`0x00514e40`).
  - `AddMana` 24.8 fixed-point clamping (`0x00507f00`), AI perceived-enemy-mana
    per-frame estimator (`8` fp8/frame on `this->0xe2b[other]`, `0x005080e9`—not
    real passive mana regen on `+0xe8`), Place of Power `+256` fp8 pulse (`0x00509fb0`),
    Mana Sprite (`0x13`) effective mana (`0x0050812f`), AI ceiling-period
    time-to-afford estimator (`0x0051e5c0`), `[PERSONALITY]` defaults, write-only
    `g_worldBalance`, and all active `HTH.cfg` AI behavioral matrices (`Taunt`,
    `Assist`/`FearHate`, `ResponsetoLRC`, `Evasion`).
  - Core spell family formulas: `Unsummon` proportional HP & `SPELL_86` Illusion
    (`12`-mana) refund (`0x0048c589`), `Storm Lightning` `7%`/tick roll
    (`0x0048dde1`), `Cure` `+100` heal/cleanse (`0x0048b5c2`), `Invisibility`
    illusion refusal (`0x0048b6d6`), and `Disenchant` hyperbolic MR check.
- **Encounter wiring (`apps/native-encounter/{encounter.hpp,species.cpp,realm_battle.cpp,combat.cpp,wizards.cpp,spell_catalog.cpp,strategic_ai.cpp}`):**
  - Parsed `Pe32CombatModifiers`, `Pe32PersonalityDefaults`,
    `Pe32SpeciesRankThresholds`, `Taunt_Matrix`, and `ResponsetoLRC_Matrix` from
    installed encrypted CFGs into `Profile` / `LoadedSpecies`.
  - Wired exact `[COMBAT_MODIFIERS]` fixed-point values, ground-vs-flying `/3`,
    Iron Skin `ApplyDamage` truncation (returning on `0` remaining), Vampire `+2`
    non-flying drain, Basilisk hit-accumulated venom, LRC rolls + ranged XP
    credit + `ResponsetoLRC_Matrix` reactions, and `pe32CreatureRank()` with
    unique-King guard into `combat.cpp` (and excluded self-Unsummon from
    double-paying the 20% combat-death refund).
  - Wired `pe32AddManaFp8`, Places-of-Power-only campaign mana economy (removing
    earlier erroneous unconditional `+8` fp8/frame passive regen from `wizards.cpp`
    and setting `powerPointsOnly = true` for campaign/tutorial missions), Mana Sprite
    effective mana, AI time-to-afford estimator, `Cure` cleanse (`status8d5`/`78c`),
    `Unsummon` proportional HP & Illusion cap, `Invisibility` illusion refusal
    (`600` ticks), hyperbolic MR checks (`Disenchant`, `Earthbind`,
    `Gorgon Stare`), `Storm Lightning` `7%`/tick rolls (`560` ticks), and flat
    `Chain Lightning` hop damage into `wizards.cpp`, `spell_catalog.cpp`, and
    `strategic_ai.cpp`.
- **Combined-tree verification on `4855b23ec` (Clang 22.1.8, Ninja + `lld` + `ccache`, `-Wall -Wextra -Werror -pedantic`):**
  - `game/` CTest: **41/41 passed** (`native-pe32-gameplay-rules` + `native-pe32-spell-handlers`
    passed in `RelWithDebInfo`, `native-pe32-gameplay-rules` passed under ASan+UBSan).
  - `apps/native-encounter/` installed-media CTest: **11/11 passed** (including
    both `[S6]` 24-spell-handler checks and `[S7]` live PE32 combat/mana/rank/illusion/Unsummon
    assertions in `native-wizard-spellbook-test`).
  - `tools/audit-s8-readiness.py --strict`: **PASS** (`0` Wine/PE32 violations);
    `./tools/original-manifest.sh verify`: **2,927/2,927** verified.
  - Scope boundary: pure-native `game/simulation/` and `apps/native-encounter/`
    static formula wiring only; PE32 `live_equivalence` and `live_replacement`
    remain unpromoted.

## Wire Exact Static PE32 Formulas for Remaining 24 Spell Handlers (`game/simulation/pe32_spell_handlers.{hpp,cpp}`, `apps/native-encounter/spell_catalog.cpp`), 2026-12-16

Added the pure-native static PE32 rules library `mnm-pe32-spell-handlers`
(`game/simulation/pe32_spell_handlers.{hpp,cpp}`) from the recovered
`Chaos.exe` handlers in `research/runtime/pe32-spell-handlers-complete.md`
(`5841a89a7`) and wired all 24 special, hazard, totem, equipment, and debuff
spell formulas directly into `apps/native-encounter/spell_catalog.cpp`:

- **Pure-native PE32 rules library (`game/simulation/pe32_spell_handlers.{hpp,cpp}`):**
  - Exact constants (fail/spell sound IDs `0x3f3`, `0x2de`, `0x2cc`, `0x2da`,
    `0x2db`, `0x2c0`, `0x2ec`, `0x2ef`, `0x2cf`; states `0x43`, `0x45`, `0x49`,
    `0x4a`, `0x4b`, `0x38`, `0x34`, `0x09`, `0x20`, `0x21`; undead species
    `{11, 13, 14}`; Tornado phase threshold `36`; Gooey Blob blocked terrain
    `0x10`; Magic Mist flag `0x40` & burst `5`), shared wizard-species
    (`{0, 24, 25, 26}`), `ManaCost << 8` fp8 refund, and `0x0048ec30`
    `CheckSpellResist` (`floor(100 * S / (S + R))` with all-flags-false PRNG
    bypass) evaluators.
  - All 24 spell handler evaluators: `Earthbind (44)` (`12000 / MR`),
    `Levitate (80)` (guards + `3072` fp8 refund), `Subversion (88)` (wizard
    exclusion + hyperbolic MR `S=8`), `Lure (89)` (`Duration=200` + `6400` fp8
    refund), `Terror (76)` & `Totem of Fear (91)` (Bravery `S=25`), `Raise Dead
    (52)` (uniform 1-in-3 `{11, 14, 13}`), `Illusion (75)` (`isIllusion=true` +
    `3072` fp8 refund), `Bury (82)`, `Judgement (81)` (`Damage=75` hyperbolic
    MR banish quirk + wizard exclusion), `Meteor Shower (57)` (`15%` spawn
    chance), `Tornado (66)` (`<36` / `>=36` two-phase + uniform 8-direction
    jitter), `Firewall (63)` / `Fireball (56)` / `Pyre (55)`
    (`CreatureDef.FireDamage` quirk), `Gooey Blob (54)`, `Magic Mist (49)`,
    `Totems (65/69/70/91/92)` (handler classification + tile-center snap),
    `Scythian Bow (78)` / `Excalibur (83)` / `Ornithopter (84)` (`0x0051ff00`
    flying-species and duplicate-mode guards + `ManaCost << 8` refund),
    `Lucifer's Farewell (86)` (`0x00520690`), and `Spell 102` (stubbed no-op).
- **Live native encounter wiring (`apps/native-encounter/spell_catalog.cpp`):**
  - Replaced hand-tuned fallbacks in `applyTargetedStatus`,
    `performSpecialSummon`, `applyBuryTerrainEdit`, and
    `advanceExtendedWizardEffects` (bombardment, persistentZone, totem) with
    `mnm::game::simulation::pe32*` evaluators, including exact fp8 mana refunds
    on rejected casts and species/equip/wizard guards.
- **Verification:**
  - `game/` CTest (`native-pe32-progression-rules`, `native-pe32-spell-handlers`)
    passed `2/2` (Clang 22.1.8 RelWithDebInfo, Ninja + `lld`, `-Wall -Wextra
    -Werror -pedantic`).
  - `apps/native-encounter/` suite passed `6/6`: `native-wizard-spellbook-test`
    (including new `[S6]` checks for `Earthbind` `12000/MR`, duplicate
    `Levitate`/`Excalibur` refunds, flying Griffin `Ornithopter` rejection,
    `Raise Dead` `{11,13,14}` spawns, and `Judgement` wizard immunity),
    `native-campaign-mission-test`, `native-realm-battle-test`,
    `native-all-species-test`, `native-multi-wizard-test`, and
    `native-determinism-benchmark-test --ticks 40`.
  - `./tools/original-manifest.sh verify`: `2,927/2,927`.
  - Scope boundary: static PE32 formula implementation and pure-native headless
    verification only; `live_equivalence` and `live_replacement` remain
    unpromoted.

## `save_library` `MNMBAT01` Realm/Region Header Metadata Extraction (`game/persistence/save_library.cpp`, `tests/save-library-test.cpp`), 2026-12-16

Extended `mnm::game::save_library` metadata inspection for pure-native battle
snapshots and `MNMMIS01` mission checkpoints:

- Added bounded `populateRealmBattleHeaderMetadata(...)` extracting `MNMBAT01`
  `label` into `scenarioId`, `realm`, and `region` (`<Realm>/REGION<N>` ->
  `Region <N>`) for both `realmBattleSnapshot` and `missionCheckpoint`,
  surfacing realm/region labels directly in `Screen::SaveLibrary`.
- Added unit tests in `tests/save-library-test.cpp` verifying `Greek/REGION6`
  header extraction on both `realmBattleSnapshot` and `MNMMIS01` v2 checkpoints.
- Verified with `save-library-test` (Clang 22.1.8 RelWithDebInfo, Ninja + `lld`)
  and `./tools/original-manifest.sh verify` (`2,927/2,927`). Scope boundary:
  `game/persistence/` inspection and unit coverage only; no `live_equivalence`
  or `live_replacement` stage promotion claimed.

## Wire Exact Static PE32 Battle & Mission Rules into `apps/native-encounter/`, 2026-12-16

Wired `game/simulation/pe32_progression_rules.{hpp,cpp}` directly into
`RealmBattle`, `Combat`, `StrategicAI`, `SpellCatalog`, and
`CampaignMissionSession` across `apps/native-encounter/`:

- **`chaos.cfg` `[DIFFICULTY]` & `[MANA_SYSTEM]` parsing + 6-stat PE32 wizard scaling
  (`apps/native-encounter/{encounter.hpp,realm_battle.cpp,spell_catalog.cpp}`):**
  - Parsed `Pe32DifficultyTable` (`HealthModify`, `ManaModify`, `ControlModify`,
    `MagicResistModify`, `IntelligenceModify`, `CombatModify`, `AIRandomness`)
    and `Pe32ManaSystemRules` (`ManaGeneration`, `ManaRecoveryDelay`,
    `ManaRecovery`, `LordBooster`, `KingBooster`, `SPUpgradeLevel`) from
    installed `CFG/Encrypted/chaos.cfg` into `Profile`.
  - Applied exact `0x005929ae..0x00592b33` signed truncation-toward-zero scaling
    using each wizard's `.wzd` `DifficultyModifier` (`0` player/fixed unchanged,
    `+100` enemy AI scaled directly, `-50` allied AI inverted: stronger on
    Initiate, weaker on Adept/Wizard), propagating scaled health, mana, control
    limit, magic resistance, and intelligence to live wizard actors and
    spellbook controllers.
  - Clamped `[MANA_SYSTEM]` scalars to `[1, 100]` and zeroed write-only
    `HealthReduction` in `loadSpellCatalogMetadata`.
- **Death mana refund & Lord/King creature rank boosters (`apps/native-encounter/combat.cpp`):**
  - Routed creature-death mana refunds through `pe32DeathManaRefundFp8`
    (`((cost * ManaGeneration) / 100) << 8`) and applied `pe32ApplyCreatureRankBooster`
    (`+50%` Lord / `+100%` King) to combat damage dealt by promoted creatures
    under original economy rules.
- **Deterministic `AIRandomness` decision rolls (`apps/native-encounter/strategic_ai.cpp`):**
  - Added deterministic `deterministicAiRollSeed(seed, tick, actorSlot)` feeding
    `pe32ShouldUseRandomAiDecision` (`[60, 15, 0, 0]`) in both
    `advanceStrategicTaskFamilies` (multi-candidate order selection) and
    `selectFullWizardTacticalPlan` (non-emergency runner-up spell selection;
    Adept/Wizard stay 100% optimal).
- **Mission `maxRegionExperience`, unscaled spendable XP & `Pe32CampaignRating`
  (`apps/native-encounter/campaign_mission.{hpp,cpp}`, `game/simulation/scenario_runner.hpp`):**
  - Exposed `ScenarioRunner::script()` and added
    `CampaignMissionSession::maxRegionExperience()` (filtered via
    `pe32ScenarioDifficultyAllows`), `pe32SpendableExperience()`, and
    `pe32MissionRating()` while preserving `scaledTotalExperience()`.
- **Tests & verification (Clang 22.1.8, Ninja + `lld` + shared `ccache`, `-Wall -Wextra -Werror -pedantic`):**
  - Added Test 6 (`testPe32BattleRulesWiring`) to `tests/native-campaign-mission-test.cpp`
    verifying exact `Celtic11.wzd` (`+100`) and `Celtic52.wzd` (`-50`) scaling,
    1,000-tick `AIRandomness` rates, and difficulty-gated `Pe32CampaignRating`;
    updated `tests/native-region-stitch-test.cpp` unknown `MNMBAT01` flag check
    from bit 512 (now valid `hasRulesCfg`) to bit 1024.
  - `apps/native-encounter/` `RelWithDebInfo` CTest: **11/11** installed
    encounter tests + `native-scenario-runner` + `native-pe32-progression-rules`
    passed (`native-determinism-benchmark` bit-exact).
  - `Debug` ASan+UBSan (`native-campaign-mission`, `native-region-stitch`):
    **2/2 passed** with zero sanitizer errors.
  - `./tools/original-manifest.sh verify`: `2,927` original files verified.
  - Scope boundary: static PE32 formula wiring in pure-native
    `apps/native-encounter/` only; `live_equivalence` and `live_replacement`
    remain unpromoted.

## Wire `DoorGateSystem` (`MNMDR01`) End-to-End into `CampaignMissionSession` & `EncounterScene`, 2026-12-16

Wired the standalone `DoorGateSystem` (`game/simulation/doors_gates.{hpp,cpp}`)
into `CampaignMissionSession`, `EncounterScene`, `EncounterHudAdapter`, and
`PureNativeBattleWindow` across live terrain blocking, `CFG/doors.cfg` loading,
key-pickup mirroring, script traps, and `MNMMIS01` v2 checkpoints:

- **Mission Runtime & `MNMMIS01` v2 Checkpoints
  (`apps/native-encounter/{CMakeLists.txt,campaign_mission.{hpp,cpp}}`):**
  - Linked `mnm-native-encounter` against `PUBLIC mnm-doors-gates` and added
    `assets/ui_config_catalog.cpp` to `mnm-encounter-input-decoders` so
    `loadInstalledCampaignMission` decodes installed `CFG/doors.cfg` (4 specs,
    `DOOR_0..DOOR_3`, `soundNum = 1012`) into `CampaignMissionConfig::doorCatalog`
    (with canonical fallback).
  - Embedded `game::DoorGateSystem`, `doorEventHistory_`, `stats.doorsTriggered`,
    and `MissionStepReport::doorEvents` inside `CampaignMissionSession`.
  - Applied `DoorTerrainDelta`s directly to live `NativeCell` terrain via
    `cs::editNativeTerrain` (`0x4000u` blocking flag plus optional
    `closedTileKind`/`openTileKind`), registered script-referenced doors via
    `registerScriptDoors(script, areas)` on `LoadedCampaignMission::start()`,
    routed `applyTrap()` through `doors_.applyScenarioTrap(...)` first, and
    mirrored collected `NativeWorldObject` `objectType` IDs into `gainedItems_` /
    player `artefacts` for key-locked doors.
  - Upgraded `MNMMIS01` mission checkpoints to v2 (storing `encodeDoorSystemState`
    `MNMDR01` bytes while retaining backward-compatible v1 decode).
- **Scene Picking, Walk-to-Door Interaction & HUD Overlays
  (`apps/scene-session/{encounter_scene.{hpp,cpp},encounter_hud_adapter.cpp}`):**
  - Exposed `doors` and `doorEventHistory` in `EncounterMissionStatus`; added
    `pickDoor(x, y)`, `spawnDoor(spec)`, `interactDoor(doorId, actor)`, and
    `advancePendingDoorTargets()`.
  - Right-clicking a door immediately toggles it if an active selected friendly
    unit is adjacent, otherwise moves to `resolveDoorInteractionStand()` and
    auto-interacts on arrival.
  - Added door hover hints (`CursorKind::invalidTarget` for missing-key /
    `scriptSealed`, `CursorKind::openChest` for unlockable/openable/closable)
    and closed/locked/open archway overlays in `paintEncounterOverlays()`.
- **Combined-tree verification on `c420e8fd8` (Clang + Ninja + lld + `ccache`):**
  - `doors-gates-test` and `native-campaign-mission-test` (extended with
    `testInteractiveDoorsGatesAndCheckpoints`): **PASS** in both
    `RelWithDebInfo` and `Debug` ASan+UBSan (`ASAN_OPTIONS=detect_leaks=0`).
  - `native-determinism-benchmark-test --ticks 40`: **PASS** (bit-exact hashes).
  - `realm-battle-scene-test` (extended with Section 7 interactive `Dungeon Gate`):
    **PASS** under Xvfb.
  - `./tools/original-manifest.sh verify`: **2,927/2,927** verified.
- **Scope boundary:** Pure-native simulation, scene adapter, and Qt shell wiring
  only; PE32 `live_equivalence` and `live_replacement` remain unpromoted.

## Unified Native Save, Checkpoint & Replay Library (`game/persistence/save_library.*`), 2026-12-15

Added a Qt-free, Wine-free POSIX persistence catalog and atomic file-management
library (`mnm-save-library` in `game/persistence/save_library.{hpp,cpp}`,
linking `PUBLIC mnm-campaign mnm-battle-replay mnm-doors-gates`):

- **Unified format sniffing & deep inspection (`sniffSaveFormat`,
  `inspectSaveBytes`, `inspectSaveFile`):**
  - Validates and summarizes all native and legacy save containers into
    `SaveEntryMetadata` (with 64-bit FNV-1a content digests and bounded
    metadata strings):
    - `MNMCAMP\0` v1..v6 (`campaignState`) via `decodeCampaign`.
    - `MNMNWLD\0` (`worldSnapshot`), refining embedded `State::campaign`
      payloads into `campaignCheckpoint` (`MNMCAMP\0`, with decoded campaign
      summary), `realmBattleSnapshot` (`MNMBAT01`), `skirmishSnapshot`
      (`MNMMAP01`), or `wizardEncounterSnapshot` (`MNMWIZ01`).
    - `MNMMIS01` v1 (`missionCheckpoint`): validates full wire structure,
      embedded `MNMNWLD\0` simulation snapshot, and embedded
      `ScenarioRunnerSnapshot` via `decodeScenarioRunnerSnapshot`, extracting
      player/rival names, actor/completed-region counts, tick, XP, and outcome.
    - `MNMREP01` (`battleReplay`): full CRC32-verified validation via
      `decodeBattleReplay`, extracting scenario, mode, player count, UTC
      timestamp, final tick, outcome, input count, and checkpoint count.
    - `MNMDR01\0` (`doorCheckpoint`): full validation via
      `decodeDoorSystemState`, extracting tick and door count.
    - Unpacked legacy 1998 `SAV\0` v20 (`legacyOriginalSave`), flagged as
      `isLegacyImportCandidate = true`.
- **Directory scanning, filtering & deterministic sorting (`scanSaveDirectory`):**
  - Refuses symlinked roots, skips symlinked/non-regular/hidden entries via
    `O_NOFOLLOW`/`AT_SYMLINK_NOFOLLOW`, enforces `SaveLibraryLimits`
    (`maxFileBytes`, `maxFilesPerScan`), filters by `SaveFormatKind` and
    `validOnly`, and sorts deterministically with filename tie-breaking.
- **Safe atomic POSIX operations (`isValidSaveFilename`,
  `atomicWriteSaveBytes`, `renameSaveEntry`, `deleteSaveEntry`,
  `exportSaveEntry`):**
  - Rejects path traversal (`..`, `/`, `\`, NUL, hidden/control characters),
    symlinks (`O_NOFOLLOW` / `AT_SYMLINK_NOFOLLOW`), and accidental overwrites
    (`linkat`+`unlinkat` when `overwrite=false`, `renameat` when
    `overwrite=true`), with `fsync` on temporary files and parent directories.
- **Verification (Clang 22.1.8, Ninja + `lld` + shared `ccache`, `-Wall -Wextra -Werror -pedantic`):**
  - `game/` `RelWithDebInfo` CTest: **38/38 passed** (`native-save-library`
    in `0.00s`).
  - `Debug` ASan+UBSan (`save-library-test`): passed with zero sanitizer
    errors.
  - `./tools/original-manifest.sh verify`: `2,927` original files verified.
  - Scope boundary: standalone headless `game/persistence/` library only; Qt
    UI wiring and `live_equivalence` / `live_replacement` remain unpromoted.

## Fix `Greek/REGION6` (37/37 Regions) & Wire `difficulty.cfg`, `objects.cfg`, and `ai.cfg` Rules into Live Battles (`apps/native-encounter/`), 2026-12-15

Resolved the final stitched-region sweep failure (`Greek/REGION6` Styx -> **37/37**
installed regions passing) and wired the `CampaignDifficulty`, `ArtifactCatalog`
(`CFG/Encrypted/objects.cfg`), and `AiDecisionProfile` (`CFG/Encrypted/ai.cfg`)
rules engines directly into live `RealmBattle`, `CampaignMissionSession`, `Combat`,
`WizardFrame`, and `StrategicAI`:

- **Fix `Greek/REGION6` `native wizard actor/mana identity`
  (`apps/native-encounter/campaign_mission.cpp`):**
  - `GreekScript6.CFG` re-deploys Charon (`Wizards/Greek61.wzd`, `MaxMana = 50`)
    with `InitialMana = 100`. `CampaignMissionSession::applyDeployment` now clamps
    scripted `dep.initialMana` against the wizard controller's `maximumMana` before
    writing `admission.resource[chosenSlot]`, satisfying `resource <= maximumMana * 256`
    across all 37 installed campaign regions.
- **Backwards-compatible `MNMBAT01` rules payload & `CampaignDifficulty` scaling
  (`apps/native-encounter/{CMakeLists.txt,encounter.hpp,realm_battle.cpp,campaign_mission.{hpp,cpp},wizards.cpp,combat.cpp}`):**
  - Added optional `MNMBAT01` flag bit `512` (`hasRulesCfg`) carrying
    `difficulty` (`0..3`), `CFG/Encrypted/objects.cfg`, and `CFG/Encrypted/ai.cfg`
    without breaking older `MNMBAT01` blobs; updated `Profile` with decoded
    `difficulty`, `artifactCatalog` (123 objects), and `aiDecisionProfile` (58 curves).
  - Applied `game::difficultyModifiers` live to enemy AI starting mana
    (`enemyStartingManaPct`), enemy mana regeneration (`enemyManaRegenPct`), enemy
    combat/spell damage (`enemyDamagePct`), enemy AI think/strategic cadence
    (`enemyAiCadencePct`), enemy tactical aggression (`aiAggressionOffset`), and
    `CampaignMissionSession::scaledTotalExperience()` (`playerXpMultiplierPct`).
- **Live `objects.cfg` artifact activation & unit modifiers (`apps/native-encounter/combat.cpp`):**
  - Wired `game::activateArtifact`, `game::tickActiveArtifactEffects`, and
    `game::evaluateUnitModifiers` into `Combat::advanceWorldObjects`,
    `advanceWorldSystems`, `hit`, `typedDamage`, and `health`: activating combat,
    utility, and AoE artifacts (`Cloak of Invisibility` 8, `Gauntlet of Might` 7,
    `Seven League Boots` 26, `Thor's Hammer` 10, `Holy Water` 18 undead-only AoE,
    `Amulet of Protection` 21 magic resist, `Talisman of Spite` 22 damage reflection,
    `Salamander's Skin` 24 fire immunity, and food/mana catalog restores).
- **Live `ai.cfg` empirical scoring (`apps/native-encounter/strategic_ai.cpp`):**
  - Wired `profile.aiDecisionProfile.effectiveCadenceTicks(4)`,
    `evaluateStrategicPriorities` (`WA_*` curves), and `evaluateSpellCast`
    (`SC_*` curves) into `advanceStrategicTaskFamilies` and
    `selectFullWizardTacticalPlan`, preserving WZD personality fidelity.
- **Verification (Clang 22.1.8 + Ninja + lld + shared `ccache`, `RelWithDebInfo`,
  `-Wall -Wextra -Werror -pedantic`):**
  - `all-regions-scene-sweep-test` (headless `xvfb-run` + `llvmpipe`):
    **37/37 PASS** (`Greek/REGION6` Styx passed cleanly).
  - `realm-battle-scene-test` (headless `xvfb-run` + `llvmpipe`): **PASS** (`frames=572`).
  - `encounter-hud-test` (headless `xvfb-run` + `llvmpipe`): **PASS** (`3/3`).
  - `native-wizard-wzd-ai-test`: **PASS** (including `MNMBAT01` `objects.cfg`/`ai.cfg`
    decode, Initiate vs Wizard mana/regen scaling, and live artifact activation).
  - `native-campaign-mission-test`: **PASS** (including `Greek/REGION6` 10-tick
    mana-clamp check and difficulty XP scaling).
  - `native-wizard-spellbook-test`, `native-multi-wizard-test`,
    `native-realm-battle-test`, `native-all-species-test`: **all PASS**.
  - `./tools/original-manifest.sh verify`: **2,927/2,927** verified.
- **Scope boundary:** Pure-native `apps/native-encounter/` simulation and
  `MNMBAT01` decoding only; `live_equivalence` and `live_replacement` remain
  unpromoted.

## Empirical `ai.cfg` + `Training.cfg` AI Decision Evaluator (`game/simulation/ai_decision_profile.*`), 2026-12-15

Added a Qt-free, Wine-free empirical AI decision profile and tactical/strategic
scoring library (`mnm-ai-decision-profile` in
`game/simulation/ai_decision_profile.{hpp,cpp}`, linking
`PUBLIC mnm-difficulty-artifacts`):

- **`CFG/Encrypted/ai.cfg` normalization curves (`AiDecisionProfile`,
  `buildAiDecisionProfile`, `canonicalInstalledAiDecisionProfile`):**
  - Embeds all `58` populated `(threshold, scale)` normalization curves from
    installed `CFG/Encrypted/ai.cfg` (`21` `OG_*`, `19` `EG_*`, `12` `WA_*`,
    `6` `SC_*`), computes `clamp((value - threshold) / scale, -1.0, 1.0)` with
    blank/zero-scale fallback, ingests decoded `assets::AiDecisionCatalog`,
    combines `CampaignDifficulty` modifiers (`aiAggressionOffset`,
    `enemyAiCadencePct` via `effectiveCadenceTicks()`), and applies optional
    `Realms/Multiplayer/Training.cfg` `assets::SkirmishTuningOverrides`.
- **Deterministic tactical & strategic evaluators:**
  - `evaluateGroupEngagement()`: evaluates `OG_*` vs `EG_*` group strength
    (including anti-undead bonus against undead foes, `OG_PERCENT_ILLUSIONS`
    discount, `OG_AVERAGE_DANGER` penalty, and difficulty bias) into
    `AiEngagementStance::{retreat, defensiveHold, cautiousSkirmish,
    favorableEngage, overwhelmingAttack}`.
  - `evaluateStrategicPriorities()`: scores `WA_*` wizard/army directives
    (`attack`, `defendWizard`, `retreatWizard`, `summon`, `scout`,
    `capturePowerPoint`, `collectManaItems`) with `Training.cfg` PoP, mana
    sprite/regen, and wandering-creature weighting.
  - `evaluateSpellCast()` & `selectBestSpellCast()`: scores `SC_*` spell-cast
    candidates (`SC_MANA_REMAINING`, `SC_MANA_DELAY`, `SC_SPELL_COST`,
    `SC_RANGE_USED`, `SC_DHEALTH`, `SC_CHANCE`) with survival/summon urgency,
    refuses negative-mana or zero-chance casts, and deterministically breaks
    ties by `spellId`.
  - `extractNormalizedFeatureVector()`: emits the sorted 58-feature normalized
    vector in `[-1.0, 1.0]` for diagnostics or `AI/Brain.dat` feature input.
- **Verification (Clang 22.1.8, Ninja + `lld` + shared `ccache`, `-Wall -Wextra -Werror -pedantic`):**
  - `game/` `RelWithDebInfo` CTest: **37/37 passed** (`native-ai-decision-profile`
    in `0.03s`).
  - `Debug` ASan+UBSan (`ai-decision-profile-test`): passed with zero sanitizer
    errors.
  - `./tools/original-manifest.sh verify`: `2,927` original files verified.
  - Scope boundary: standalone headless `game/simulation/` AI evaluator only;
    live `strategic_ai.cpp` wiring and `live_equivalence` / `live_replacement`
    remain unpromoted.

## Pure-Native Tick-Latency Optimization (Sparse Projectile Pool, Zero-Copy Route Neighbors & Incremental Terrain Edit Sync), 2026-12-15

Eliminated the `125–1,356 ms` P95 (up to `2,843 ms` max) pure-native simulation
tick spikes across `apps/native-encounter/` and `apps/command-session/` while
preserving **100% bit-exact determinism** across all 4 scenarios in
`tests/native-determinism-benchmark-test.cpp`:

- **Root Cause #1 — O(map cells) per-call projectile LOS & pool allocations
  (`apps/native-encounter/encounter.hpp`, `wizards.cpp`, `combat.cpp`,
  `spell_catalog.cpp`, `campaign_mission.cpp`, `strategic_ai.cpp`):**
  - Previously every `hasClearProjectileShot()`, projectile spawn, and active
    projectile tick allocated full `dims.x × dims.y × dims.z` (`121k–190k`-cell)
    `EffectPlacementPool`, `EffectTerrainCatalog`, and `EffectCreatureWorld`
    buffers, and `transitionEffectCreatureCatalog` / `transitionEffectCatalog`
    deep-copied the `1.52 MB` pool on every substep (`up to 48 frames × 29
    calls`).
  - Added zero-allocation `initializeType3Projectile()`, stack-only
    `hasClearProjectileShot()` reading `c.native.cells` and
    `profile.native.terrain` occupancy bitmaps directly, and
    `SparseType3ProjectilePool` tracking only active projectile slots (`<= 64`)
    with identical cell-chain (`next`) and strong-exception-safety semantics,
    plus early return in `WizardFrame::projectiles()` when no spell-73
    projectile is active and deduplicated `clearShotFn` caching per enemy in
    `strategic_ai.cpp`.
- **Root Cause #2 — `2.7 MB` `RouteWorldSnapshot` copies + 190k-cell validation
  per route search (`apps/command-session/native_geometry.{hpp,cpp}`,
  `native_state.hpp`, `native_providers.cpp`, `native_regional.cpp`,
  `native_route.cpp`):**
  - Added zero-copy `NativeCreatureGeometry::routeObject()` and `neighbors()`
    backed directly by `NativeOccupancyCache` (with cached `terrainValid`
    coherence) and `profile_.terrain`, eliminating `2.7 MB` copies and
    `190k`-cell validation loops on every `request()`, `boundedRoute()`, and
    `immediateNativeRoute()` call.
- **Root Cause #3 — Full `Continuation` copies and per-edit cache invalidation
  (`apps/command-session/native_regional_graph.cpp`, `native_geometry.{hpp,cpp}`,
  `runtime.cpp`):**
  - Updated `editNativeTerrain()` to validate edits upfront, snapshot only
    touched cells and `regionalMaintenance` for atomic rollback, and sync each
    edited cell incrementally via `NativeCreatureGeometry::syncEditedCell()`
    instead of copying the full `Continuation` and rebuilding `190k` cells twice
    per edited tile.
  - Preserved `geometryCache` ownership across transactional backups in
    `LiveSession::{command,mutate,mutateWithCommands}` so `use_count()` stays 1.
- **Combined-tree `5bf1f2c38` flight-bank reconciliation
  (`apps/command-session/native_providers.cpp`):**
  - Reconciled with `2128be975` (which preserves `flag104=1` on native flyers):
    tiled forward diagonal-flight bank `0x168` (`base == 36`) from index `0`
    (symmetric to the existing reverse bank-0 tiling) so consecutive flight
    segments stay periodic and never step to `samples.at(48)`.
- **Unloaded Release Benchmark Comparison (`tests/native-determinism-benchmark-test`, Clang 22.1.8, Apple M1 aarch64, pure-native `LiveSession::step()` / `CampaignMissionSession::step()`, no pacer/renderer):**

  | Scenario | Baseline `93a0b34ce` (`med / p95 / max`) | Optimized on `22b04f9a9` (`med / p95 / max`, **bit-exact hash**) | Combined `5bf1f2c38` (`med / p95 / max`, `headroom@20Hz`) |
  | --- | --- | --- | --- |
  | `ffa4-multiplayer-region1-80x80` (`n=160`) | `2.77 / 891.7 / 1975.7 ms` | `0.76 / 1.30 / 1.62 ms` (`0x24f76dfb5cff0abb`) | `0.29 / 1.02 / 1.62 ms` (`48.9x`, `0x19fee3d46bff7f9c`) |
  | `ffa8-celtic-cfsec50-20x20` (`n=120`) | `5.49 / 124.7 / 199.0 ms` | `1.44 / 2.10 / 2.44 ms` (`0x08b67f900c4d1914`) | `1.43 / 2.01 / 2.38 ms` (`24.8x`, `0x5b7a99d33062b48d`) |
  | `campaign7-dinas-emrys-100x100` (`n=100`) | `1.91 / 230.8 / 430.1 ms` | `0.54 / 1.49 / 9.63 ms` (`0x7f4de8cf4ba1b6c0`) | `0.30 / 1.20 / 9.58 ms` (`41.5x`, `0xb867e56a6d1ef94d`) |
  | `team2v2-multiplayer-region2-100x100` (`n=100`) | `39.5 / 1355.9 / 2843.2 ms` | `0.44 / 0.79 / 0.96 ms` (`0x4fe875118ac4c312`) | `0.31 / 0.82 / 1.09 ms` (`61.0x`, `0x0c8e5a464d273c87`) |

  - Bit-exact verification on `22b04f9a9` (same simulation rules as baseline
    `93a0b34ce`): all 4 final `CMD1 v33` hashes matched `93a0b34ce` bit-for-bit
    (`59×–1,707×` P95 reduction, `45×–2,947×` max reduction). Combined
    `5bf1f2c38` reflects the intentional Bury 3D mound & native-flyer `flag104`
    behavior from `2128be975` with full deterministic replay parity.
  - Measurement boundary: pure-native `LiveSession::step()` /
    `CampaignMissionSession::step()` wall time without presentation pacer, Qt
    shell, or OpenGL rendering; no engine-loop pacer claim or `live_equivalence`
    / `live_replacement` promotion.
- **Validation (Clang 22.1.8, Ninja + lld + shared `ccache`, `-Wall -Wextra -Werror -pedantic`):**
  - Release CTest on combined `5bf1f2c38`: `55/55` passed (`native-installed-encounter`,
    `native-determinism-benchmark`, `native-multi-wizard`, `native-wizard-spellbook`,
    `native-campaign-mission`, `native-creature-providers`, `effect-creature-collision`, etc.).
  - Debug ASan+UBSan (`ASAN_OPTIONS=detect_leaks=0`): `native-determinism-benchmark-test --ticks 40`,
    `native-multi-wizard-test`, `native-wizard-spellbook-test`, and
    `native-campaign-mission-test` passed with zero errors.
  - `./tools/original-manifest.sh verify`: `2,927` original files verified.

## Interactive Doors, Gates & Key Objects Simulation (`game/simulation/doors_gates.*`), 2026-12-15

Added a Qt-free, Wine-free native door, gate, and key-lock simulation library
(`mnm-doors-gates` in `game/simulation/doors_gates.{hpp,cpp}`, linking
`PUBLIC mnm-scenario-runner`):

- **`CFG/doors.cfg` catalog bridge (`DoorCatalog`, `buildDoorCatalog`,
  `canonicalInstalledDoorCatalog`):**
  - Converts decoded `assets::DoorConfigCatalog` entries (`DOOR_0..DOOR_3`,
    tile height `4`, `OpenAnims` `32`/`98`, `CloseAnims` `38`/`102`,
    `SoundNum` `1012`, optional key `ObjectNum`) and provides a zero-IO
    canonical installed catalog for headless simulation tests.
- **Deterministic door/gate state machine (`DoorGateSystem`):**
  - Models `closed`, `opening`, `open`, `closing`, and `destroyed` states over
    3D vertical tile columns `[minCorner.z, minCorner.z + tileHeight)` with
    `doorBlockingCell()`, `isCellBlocked()`, `allBlockedCells()`, and
    `DoorTerrainDelta` passability/tile emissions on every open/close/destroy/seal
    transition.
  - Supports `DoorLockMode::{unlocked, keyObject, scriptSealed}`: key-object
    validation with optional single-use key consumption (`consumedKeys`) vs
    permanent quest relic retention, optional owner restriction (`allowedOwner`),
    magic/script seals (`unlockByScript`, `sealByScript`, `destroyDoor`),
    proximity auto-open, and occupant-safe closing (refuses manual close and
    smoothly re-opens mid-closing if a living actor enters the doorway).
  - Bridges `ScenarioScript` and `ScenarioRunner`: `registerDoorsFromScript()`
    discovers door/gate `TerrainEvent = DESTRUCTION / CREATION` locations via
    `ScenarioAreaIndex`, and `applyScenarioTrap()` executes `DESTRUCTION`
    (open/destroy) and `CREATION` (`CreatedTerrain` seal/close) traps cleanly.
- **Binary checkpoint codec (`MNMDR01` v1):**
  - `encodeDoorSystemState` / `decodeDoorSystemState` round-trip full door
    state, transition timers, and tick counters deterministically while refusing
    truncation, bad magic/version, trailing bytes, invalid enums, duplicate IDs,
    and oversized footprints/heights.
- **Verification (Clang 22.1.8, Ninja + `lld` + shared `ccache`, `-Wall -Wextra -Werror -pedantic`):**
  - `game/` `RelWithDebInfo` CTest: **35/35 passed** (`native-doors-gates` in
    `0.01s`).
  - `Debug` ASan+UBSan (`doors-gates-test`): passed with zero sanitizer errors.
  - `./tools/original-manifest.sh verify`: `2,927` original files verified.
  - Scope boundary: standalone headless `game/simulation/` door/gate/key rules
    and `MNMDR01` persistence only; live encounter/scene wiring and
    `live_equivalence` / `live_replacement` remain unpromoted.

## Interactive World Objects, Campaign Item Collection & Auto-Walk Mission Portal Exit, 2026-12-15

Implemented automatic player portal exit, scripted reward surfacing, campaign
ground-item pickup, and right-click interactive world-object/portal handling
across `apps/native-encounter/` and `apps/scene-session/`:

- **Auto-walk mission portal exit & scripted reward surfacing
  (`apps/native-encounter/campaign_mission.{hpp,cpp}`):**
  - `CampaignMissionSession::applyPortal()` snaps portal elevations to walkable
    ground within radius 1 when available and records a `MissionRewardNotice`
    (`portalOpened`).
  - `CampaignMissionSession::syncItemsAndPortals()` checks whether the living
    player wizard walks onto or immediately adjacent (`dxy <= 1 && dz <= 2`) to
    any open `MissionPortal` and automatically invokes `exitActorThroughPortal()`
    to complete the mission (`MissionOutcome::victory`).
  - `CampaignMissionSession::step()` ticks active portal countdowns once per
    non-paused tick (closing portals when countdown hits `0`) and populates
    `MissionStepReport::{experienceGained, newlyAwardedIngredients,
    newlyOpenedPortals, playerExitedPortal, rewards}` alongside
    `rewardHistory()`, `latestReward()`, `playerExitedViaPortal()`,
    `findOpenPortalNear()`, `resolvePortalEntryStand()`, `addWorldObject()`, and
    `damageWorldObject()`.
- **Campaign map-item pickup & world-object telemetry
  (`apps/native-encounter/wizards.cpp`, `strategic_ai.cpp`, `combat.cpp`,
  `encounter.hpp`, `navigation.cpp`):**
  - Enabled `collectMapItems()` whenever `strategic.items` is non-empty even
    when `strategic.enabled` is false (so script-deployed campaign ingredients
    and mana shards are collectible in campaign missions), while preventing
    wizardless wandering units from consuming quest ingredients/shards/talismans.
  - Incremented `strategic.itemsCollected` when `advanceWorldObjects()` consumes
    food, mana artifacts, talismans, or chests, and added `CreatureRuleSession`
    `addWorldObject()` / `damageWorldObject()` helpers alongside `editTerrain()`.
- **Interactive world objects, portal picking & HUD surfacing
  (`apps/scene-session/encounter_scene.{hpp,cpp}`,
  `apps/scene-session/encounter_hud_adapter.{hpp,cpp}`):**
  - Added `EncounterScene::{projectCellToScreen, pickWorldObject, pickPortal,
    spawnWorldObject}` and extended `requestGroup()` / `requestOrder()` so
    right-clicking an open `MissionPortal` moves selected units onto the portal
    entry stand, right-clicking a pickup/chest/map item walks onto it to
    collect/open, and right-clicking a `destructible` world object walks
    adjacent and melee-damages it cleanly until destroyed (spawning its drop).
  - Exposed `awardedIngredients`, `gainedItems`, `rewardHistory`,
    `latestReward`, and `exitedViaPortal` in `EncounterMissionStatus`; added
    `resolveEncounterHoverHint()` (`CursorKind::{pickupObject, openChest,
    attack, move, select}`), rendered `strategic.items` whenever non-empty, and
    surfaced acquired ingredients, latest reward alerts, and portal-exit victory
    details in `buildEncounterHudSnapshot()`.
- **Combined-tree verification (Clang 22.1.8, Ninja + lld + shared `ccache`, Release/RelWithDebInfo + ASan+UBSan, Xvfb, `-Wall -Wextra -Werror -pedantic`):**
  - `native-campaign-mission-test` (Release + ASan+UBSan): passed (all 8 action
    types + `MNMMIS01` checkpoints, Celtic Forest of Pain playthrough,
    auto-walk portal exit, scripted XP/ingredient reward surfacing, campaign
    ground-ingredient pickup, non-player portal negative control, and expired
    portal countdown negative control).
  - `native-all-species-test`, `native-wizard-spellbook-test`, and
    `native-multi-wizard-test` (Release): passed.
  - `realm-battle-scene-test` (RelWithDebInfo, Xvfb software GL): passed on the
    combined `ab1492f81` tree (including 2..8-wizard skirmishes, GPU Spell
    VFX/FOW, `pickWorldObject`, `pickPortal`, `resolveEncounterHoverHint`,
    right-click mana artifact pickup, chest opening, destructible crate
    destruction + loot drop, right-click open portal walk-exit victory, and HUD
    reward/ingredient alert surfacing).
  - `./tools/original-manifest.sh verify`: `2,927` original files verified.
  - Scope boundary: pure-native simulation and `apps/scene-session/` adapter
    scope only; `live_equivalence` / `live_replacement` remain unpromoted.

## Remaining Encrypted CFG Decoders (`objects`, `ai`, `tables`, `effects`, `printfx`) & Native Difficulty/Artifact Rules (`assets/` + `game/simulation/`), 2026-12-15

Decoded all 5 remaining previously unused `CFG/Encrypted/*.cfg` files and added
a Qt-free, Wine-free native `CampaignDifficulty` modifier and artifact/equipment
rules layer:

- **Encrypted CFG decoders (`assets/encrypted_cfg_catalog.{hpp,cpp}`, `mnm-encrypted-cfg-catalog`):**
  - `CFG/Encrypted/objects.cfg` (`decodeObjectCatalog` / `loadObjectCatalog`):
    parses `[HEADER]` (`ValidConfig=TRUE`, `NumberOfObjects=123`) and all `123`
    `[OBJECT_0..122]` entries (`Data1..Data4` supporting negative ints and floats
    such as `OBJECT_62`, `Occurance`, `UsedBy` `CREATURE`/`WIZARD`/`NONE`,
    `AnimNum`, `Weighting`).
  - `CFG/Encrypted/ai.cfg` (`decodeAiDecisionCatalog` / `loadAiDecisionCatalog`):
    parses all `130` `[EMPIRICAL_DECISION_DATA]` `threshold, scale` pairs
    (preserving intentionally blank `OG_MANA_INCOME`) plus clamped
    `normalizedScore`.
  - `CFG/Encrypted/tables.cfg` (`decodeColorTableCatalog` / `loadColorTableCatalog`):
    parses `[STONE_EFFECT]`, `[METAL_EFFECT]`, `[REDTINT_EFFECT]`, and
    `[PALE_EFFECT]` colour-table adjustment parameters.
  - `CFG/Encrypted/effects.cfg` (`decodeEffectTypeCatalog` / `loadEffectTypeCatalog`):
    parses all `89` `[FXA_0..88]` lighting/height specs (`LightSourceDiameter`,
    `LightSourceAffected`, `ClippedToHeight`).
  - `CFG/Encrypted/printfx.cfg` (`decodePrintFxCatalog` / `loadPrintFxCatalog`):
    parses all `17` `[PRINTFX_0..16]` multi-step sprite FX programs (`PrintType1..3`,
    `ShadowPrintType`, `FrameSteps`, `LightAdjuster`, `EndCondition`, `ColourFX`)
    applying the shipped step-count/last-value repetition rule.
  - Combined `loadEncryptedGameDataBundle(const AssetStore &)` loads all 5 in one call.
- **Native difficulty & artifact rules (`game/simulation/difficulty_artifacts.{hpp,cpp}`, `mnm-difficulty-artifacts`):**
  - `CampaignDifficulty` (`Initiate`..`Wizard`) explicit native scaling modifiers
    (`enemyManaRegenPct`, `enemyDamagePct`, `enemyAiCadencePct`,
    `enemyStartingManaPct`, `playerXpMultiplierPct`, `aiAggressionOffset`) and
    deterministic `scaleByPercent` / `scaleExperienceReward`.
  - `ArtifactCatalog` (`buildArtifactCatalog(const assets::ObjectCatalog &)` and
    zero-IO `canonicalInstalledArtifactCatalog()`), covering all `123` objects
    (Food & Drink `0..6`, Gauntlet of Might `7`, Cloak of Invisibility `8`,
    Shifting Sands `9`, Thor's Hammer `10`, Campaniform Bell `11`, Dragon's Teeth `12`,
    Drum of Convocation `13`, Glasses of Vision `15`, Holy Water `18`, Mana Sprite `19`,
    Amulet of Protection `21`, Talisman of Spite `22`, Salamander's Skin `24`,
    Seven League Boots `26`, Syrinx Pipes `27`, Summoning Statues `28..49`,
    Chests `50`, Scrolls `53..61`, Effigies `62..119`, and Quest Relics `120..122`).
  - `activateArtifact`, `tickActiveArtifactEffects`, `evaluateUnitModifiers`, and
    `summarizeCampaignArtifacts` (recording Chapter 7 Grimoire unlocks and reading
    carried relics from `MNMCAMP` v6 `otherInventory`).
- **Verification (Clang 22.1.8 + Ninja + lld + shared `ccache`, `-Wall -Wextra -Werror -pedantic`):**
  - `game/` Release CTest: **34/34 passed** (including `native-difficulty-artifacts`).
  - `game/` ASan + UBSan (`difficulty-artifacts-test`, `grimoire-research-test`,
    `campaign-progression-test`): **all passed**.
  - `assets/` Release + ASan/UBSan (`encrypted-cfg-catalog-test working/game-nocd`
    and `grimoire-catalog-test working/game-nocd`): **all passed** (`123` objects,
    `130` AI params, `4` colour-table sections, `89` FXA entries, `17` PRINTFX
    programs, canonical artifact cross-check verified).
  - `./tools/original-manifest.sh verify`: **2,927/2,927** verified.
- **Scope boundary:** Headless pure-native encrypted CFG decoding and explicit native
  difficulty/artifact rules only; original PE32 per-difficulty formulas, world-pickup
  UI/encounter dispatch wiring, and `live_equivalence` / `live_replacement` remain
  unpromoted.

## Long-Horizon Determinism, `MNMREP01` Replay Verification & Tick-Latency Benchmark Harness, 2026-12-15

Added a Qt-free, Wine-free long-horizon determinism, cold-resume verification,
and per-tick wall-clock latency benchmark harness
(`tests/native-determinism-benchmark-test.cpp`, registered as
`native-determinism-benchmark` in `apps/native-encounter/CMakeLists.txt` linking
`mnm-native-encounter` + `mnm-battle-replay`):

- **Bit-exact determinism, `MNMREP01` keyframe seek & cold-resume matrix:**
  - **Scenario A (`ffa4-multiplayer-region1-80x80`, 4-way FFA on stitched `80×80`
    `Multiplayer REGION1`):** steps `LiveSession`, records periodic `MNMREP01`
    keyframe checkpoints (`BattleReplayRecorder`), round-trips the CRC32-sealed
    binary replay (`encodeBattleReplay` / `decodeBattleReplay` /
    `BattleReplayPlayer`), verifies bit-exact 64-bit FNV-1a checkpoint + final
    hashes and byte-for-byte `CMD1 v33` snapshot identity against an independent
    fresh run, verifies cold keyframe seek & mid-battle resume (`planSeek`), and
    confirms negative-control `ReplayDesync` detection on `seed + 1`.
  - **Scenario B (`ffa8-celtic-cfsec50-20x20`, 8-wizard FFA):** engine-maximum 8
    simultaneous wizards + 8 auto-guards + strategic AI; verifies byte-for-byte
    `CMD1 v33` identity across continuous, fresh rerun, and mid-battle cold resume.
  - **Scenario C (`campaign7-dinas-emrys-100x100`, 7-wizard *Dinas Emrys*):**
    stitched `100×100` `Medieval REGION16` (`8` armies, 4v3 alliances); verifies
    byte-for-byte `CMD1 v33` and `MNMMIS01` identity across continuous, fresh
    rerun, and cold mid-mission `MNMMIS01` checkpoint resume.
  - **Scenario D (`team2v2-multiplayer-region2-100x100`, 2v2 teams on stitched
    `100×100` `Multiplayer REGION2`):** verifies allied relations/vision sharing
    and byte-for-byte cold mid-battle resume.
- **Measured Release baseline (Clang 22.1.8 `-Wall -Wextra -Werror -pedantic`,
  Apple M1 Linux aarch64, unloaded; boundary = pure-native `LiveSession::step()` /
  `CampaignMissionSession::step()` without pacer or renderer):**
  - `ffa4-multiplayer-region1-80x80` (`n=160`): `median=2.77 ms`, `p95=891.7 ms`,
    `max=1975.7 ms`, `24` casts, `20` summons, `5` deaths, `hash=0x24f76dfb5cff0abb`.
  - `ffa8-celtic-cfsec50-20x20` (`n=120`): `median=5.49 ms`, `p95=124.7 ms`,
    `max=199.0 ms`, `34` casts, `13` summons, `13` deaths, `hash=0x08b67f900c4d1914`.
  - `campaign7-dinas-emrys-100x100` (`n=100`): `median=1.91 ms`, `p95=230.8 ms`,
    `max=430.1 ms`, `35` casts, `11` summons, `2` deaths, `hash=0x7f4de8cf4ba1b6c0`.
  - `team2v2-multiplayer-region2-100x100` (`n=100`): `median=39.5 ms`,
    `p95=1355.9 ms`, `max=2843.2 ms`, `19` casts, `16` summons, `3` deaths,
    `hash=0x4fe875118ac4c312`.
  - **Key performance finding:** median simulation ticks sit well within the
    20 Hz (`50 ms`) budget (`1.9–5.5 ms` on 3 of 4 workloads), while periodic
    `125–1356 ms` p95 spikes highlight a concrete target for pure-native
    simulation profiling and optimization.
- **Verification (`original/` 2,927/2,927 verified):**
  - Release full run (`480` total profiled ticks), `--ticks 40 --json` schema
    check, Release `ctest -R native-determinism-benchmark`, and Debug ASan+UBSan
    (`ASAN_OPTIONS=detect_leaks=0`, `--ticks 40`) all passed with zero errors.
  - Scope boundary: pure-native headless determinism & latency measurement only
    (no pacer/renderer boundary); `live_equivalence` and `live_replacement`
    remain unpromoted.

## Installed UI, Gameplay-Defaults, Cursor, Door & SpeechBox CFG Catalog (`assets/ui_config_catalog.*`), 2026-12-15

Added a Qt-free, read-only catalog library (`mnm-ui-config-catalog` in
`assets/ui_config_catalog.{hpp,cpp}`, linking `PUBLIC mnm-assets`) parsing the
remaining 12 installed `CFG/*.cfg` files:

- **Typed decoders & bundle loader (`loadUiConfigBundle`):**
  - `CFG/QuickBattleSetup.cfg` (`decodeQuickBattleSetupConfig`): `[DEFAULTS-SINGLE]`
    and `[DEFAULTS-MULTIPLAYER]` skirmish defaults (mana, health, magic items,
    selection time, talisman counts, game time, lives, PoPs, mana sprites,
    artefacts, control limit, region index).
  - `CFG/cursors.cfg` (`decodeCursorConfigCatalog`): sprite-sheet dimensions
    (`400x280`) and all `22` cursor animation definitions (`CURSOR_0..CURSOR_21`,
    hotspots, frame lists, delays, trailing `;` comments).
  - `CFG/doors.cfg` (`decodeDoorConfigCatalog`): `4` door types (`DOOR_0..DOOR_3`,
    tile height, open/close animation IDs, sound ID, optional key object ID).
  - `CFG/speechbox.cfg` (`decodeSpeechBoxCatalog`): all `33` dialogue box layouts
    (`SPEECHBOX_1..SPEECHBOX_33`, heading/body rects, portrait/box positions,
    640/800 sizes, optional `HotSpot` and `TitleStrLen`), preserving the shipped
    1998 `[SPEECHBOX_33]` line 362 `Size640 = 448,184m` trailing-`'m'` quirk
    without weakening general validation.
  - Shared `STR_<N>` string-table parser (`decodeCfgStringTable`,
    `loadCfgStringTable`) plus printf-free `formatBattleDefeatMessage` covering
    all 8 installed string tables (`battletooltip.cfg`, `messages.cfg`,
    `battle defeat messages.cfg`, `interface screens text.cfg`,
    `common dialog text.cfg`, `wizardface.cfg`, `Spell Summaries.cfg`,
    `mitt.cfg`).
- **Headless verification (Clang 22.1.8, Ninja + shared `ccache`, Release +
  Debug ASan+UBSan, `-Wall -Wextra -Werror -pedantic`):**
  - `ctest -R "ui-config-catalog-loader|multiplayer-catalog-loader"` (Release):
    2/2 passed (`0.05s`).
  - `ui-config-catalog-test working/game-clean` (Release and Debug ASan+UBSan):
    passed — verified `QuickBattleSetup` (2 profiles), `22` cursors, `4` doors,
    `33` speech boxes (`24` with `HotSpot`, `8` with `TitleStrLen`), and `546`
    strings across 8 CFG tables (`255 + 36 + 4 + 95 + 27 + 4 + 104 + 21`).
  - `./tools/original-manifest.sh verify`: `2,927` original files verified.
  - Scope boundary: read-only `assets/` CFG parser and tests only (no UI wiring
    or `live_equivalence` / `live_replacement` promotion).

## Installed Multiplayer Map & Script Catalog (`assets/multiplayer_catalog.*`), 2026-12-15

Added a Qt-free, read-only skirmish map and script catalog library
(`mnm-multiplayer-catalog` in `assets/multiplayer_catalog.{hpp,cpp}`, linking
`PUBLIC mnm-region-recipe-loader mnm-scenario-script-loader`) parsing the
installed `Realms/Multiplayer/` offline skirmish/Quick Battle corpus:

- **Catalog loader (`loadMultiplayerCatalog`, `decodeRegionNamesList`, lookup &
  filter helpers):**
  - Parses `Realms/Multiplayer/Multiplayer.cfg` (`decodeRegionRecipes` +
    `decodeRealmScenarioCatalog`, preserving the shipped 1998 `REGION38`
    `SpritPath = Realms\Greek\Labyrinth` typo alias and `Path` vs `SpritePath`
    fallback across regions `18`, `22`, `40`, `41`).
  - Parses `Realms/Multiplayer/MultiplayerregionNames.txt` (UTF-8 BOM/CRLF
    trimming, fail-closed on NUL/empty/oversized input, optional fallback to
    CFG `Name` if absent) and `Realms/Multiplayer/Training.cfg` (per-region AI
    training tuning).
  - Parses all matching `Realms/Multiplayer/MultiplayerScript<id>.CFG` files via
    `decodeScenarioScript`, summarizes `TRAP` / `DESTRUCTION` / `CREATION`
    events and target locations, validates event dependencies, verifies terrain
    (`Terrain.{spr,ttd}` + `terrain.ani`) and stitched `.map`/`.mps` section
    presence, and optionally cross-checks script location references against
    binary section `.evt` assets.
  - Exposes `findSkirmishMapById`, `findSkirmishMapByName`,
    `filterSkirmishMaps`, `classifySkirmishRealmTheme`, and
    `skirmishSectionAssetPath` for pure-native Quick Battle map selection.
- **Headless verification (Clang 22.1.8, Release + Debug ASan+UBSan,
  `-Wall -Wextra -Werror -pedantic`):**
  - `ctest -R "multiplayer-catalog-loader|region-recipe-owned|scenario-script-loader"`
    (Release): 3/3 passed (`0.18s`).
  - `multiplayer-catalog-test working/game-clean` (Release and Debug
    ASan+UBSan): passed — verified all `45` installed `Multiplayer.cfg` regions
    (`12` Celtic, `14` Greek, `19` Medieval), all `45` `MultiplayerregionNames.txt`
    display names, all `45` `Training.cfg` rows, all `23` `MultiplayerScript*.CFG`
    files (`170` total event sections: `168` `TRAP` events + `2` trailing empty
    designer stubs in `MultiplayerScript10.CFG [EVENT_2]` and
    `MultiplayerScript32.CFG [EVENT_4]`), zero malformed/unrecognized
    diagnostics, and `199/243` binary `.evt` location cross-check hits.
  - `./tools/original-manifest.sh verify`: `2,927` original files verified.
  - Scope boundary: read-only `assets/` parser and tests for offline skirmish
    data only (no networked multiplayer, UI wiring, or `live_equivalence` /
    `live_replacement` status promotion).

## 2..8 Multi-Wizard Campaigns, 8-Owner Places of Power & FFA/Team Outcome Rules, 2026-12-15

Lifted native multi-wizard support from `2..4` to the engine's full `2..8`
controller capacity, generalized Places of Power and victory evaluation across
all `0..7` owners and allied teams, and wired full `<Realm><RegionId>1..7.wzd`
multi-wizard campaign rosters:

- **2..8 wizards & full campaign `.wzd` discovery (`apps/native-encounter/encounter.hpp`,
  `apps/native-encounter/realm_battle.cpp`):**
  - Raised `MNMBAT01` flag `256u` (`hasMultiWizard`) capacity from `2..4` to `2..8`
    simultaneous wizards with an 8-point arena placement ring and `owner < 8`
    guard validation.
  - Added `CampaignWizardRoster` and `resolveCampaignWizardRoster(installRoot,
    realm, regionId)` discovering all installed `Wizards/<Realm><regionId>1..7.wzd`
    profiles (e.g., `Medieval161..166.wzd` for 7-wizard *Dinas Emrys*,
    `Celtic81..84.wzd` for 5-wizard `Celtic REGION8`, `Greek101..105.wzd` for
    6-wizard `Greek REGION10`, plus `_tutwiz.wzd` fallback for region 0).
- **8-owner Places of Power, battle outcome rules & mid-brain summon sync
  (`apps/native-encounter/wizards.cpp`, `apps/native-encounter/encounter.hpp`):**
  - Generalized `realmPowerSites` and `ownerManaProducers` across all `0..7`
    owners using `c.world.relation` and `RealmPowerSite::{controllingOwner,
    controllingActor, contested, ownerMask}`: any owner `0..7` captures uncontested
    Places of Power and earns PoP mana, allied teammates co-occupy without
    contesting, and hostile entry contests the site.
  - Added `evaluateBattleOutcome(c, localOwner)` returning `BattleResult::{ongoing,
    victory, defeat, draw}`, `winningOwner`, `livingWizards`, and
    `survivingFactions` for 2–8 wizard FFA and allied-team battles.
  - Fixed two multi-wizard brain-driver invariant bugs: synchronized
    `cs::updateNativeWorldPlannerSources(c)` after mid-driver AI wizard casts in
    `WizardFrame::execute` (`c.native.ownerSources && !s.spellMeta.empty()`), and
    clamped personality-biased tactical spell scores to `[-1.0f, 1.0f]` in
    `selectFullWizardTacticalPlan` (`apps/native-encounter/strategic_ai.cpp`) and
    `WizardFrame::select` before `installOwnerTask` so high-aggression bosses
    never trip `validateOwnerPreviousTask`.
- **Multi-wizard campaign mission loading (`apps/native-encounter/campaign_mission.cpp`):**
  - Updated `loadInstalledCampaignMission` to pack multi-wizard campaign rosters
    (`>= 2` NPC `.wzd` files) under `MNMBAT01` flag `256u`, pick the authentic
    player army (`Cornelius` / `controlCode == 0`) even when `Army_0` is
    `WANDERING` (e.g., `Celtic REGION8`), bind every controller slot `1..N-1` to
    its `.wzd` army name in `initializeBindings`, honor `startEnemyWizardDormant`
    across all NPC wizard slots `1..N-1`, and mirror `F`/`E` diplomacy into
    `regionalDanger->inputs.shared`.
- **Headless verification (Clang 22.1.8 `-Wall -Wextra -Werror -pedantic`, zero
  Wine, `original/` 2,927/2,927 verified):**
  - Extended `tests/native-multi-wizard-test.cpp` with 8-wizard FFA (15 ticks +
    `CMD1 v33` snapshot round-trip), 8-owner PoP capture/mana/co-occupation/contest
    and `evaluateBattleOutcome` checks, full 7-wizard stitched `100×100`
    `Medieval REGION16` (*Dinas Emrys*, 8 armies + 4v3 alliances + `MNMMIS01`
    checkpoint round-trip), 5-wizard `Celtic REGION8` (`Army_0=WANDERING`, dormant
    NPCs 1..4), and 9-wizard refusal.
  - Release CTests (`native-multi-wizard`, `native-campaign-mission`,
    `native-wizard-wzd-ai`, `native-region-stitch`, `native-wizard-spellbook`,
    `native-realm-battle`), ASan+UBSan (`ASAN_OPTIONS=detect_leaks=0`)
    `native-multi-wizard-test`, and combined-tree checks on `c8ce8009f` all passed.
  - Scope boundary: pure-native headless multi-wizard & campaign simulation only;
    `live_equivalence` and `live_replacement` remain unpromoted.

## Deterministic battle replay format (`MNMREP01`), recorder, keyframe seek planner & CRC32 verifier (`game/persistence/battle_replay.*`), 2026-12-15

Added a standalone, Qt-free binary battle replay persistence and playback
library (`mnm-battle-replay` in `game/persistence/battle_replay.{hpp,cpp}`,
linking `PUBLIC mnm-world`):

- **Versioned `MNMREP01` v1 binary container & POSIX file store:**
  - Encodes `ReplayHeader` (scenario ID, mode, seed, `1..4` player count,
    tick rate, UTC timestamp, optional initial `MNMBAT01`/`MNMMIS01` snapshot,
    bounded metadata map), monotonic `ReplayInputFrame` entries (`tick`,
    `playerSlot`, opaque `CMD1`/semantic command bytes), strictly increasing
    `ReplayCheckpoint` entries (`tick`, 64-bit `stateHash`, optional keyframe
    `worldSnapshot`), and `ReplayFooter` (`finalTick`, `finalStateHash`,
    `ReplayOutcome`), sealed with an IEEE 802.3 CRC32 trailer.
  - Provides `computeReplayDigest` (64-bit FNV-1a), `computeReplayCrc32`,
    `validateBattleReplay`, `encodeBattleReplay`, `decodeBattleReplay`, and
    atomic POSIX `saveBattleReplay` / `loadBattleReplay` refusing symlinks,
    accidental overwrites (`overwrite=false`), and oversized inputs.
- **Incremental `BattleReplayRecorder` & O(log N) `BattleReplayPlayer`:**
  - `BattleReplayRecorder` enforces monotonic input ticks, strictly increasing
    checkpoint ticks, valid `playerSlot < playerCount`, and `ReplayLimits`.
  - `BattleReplayPlayer` provides binary-search `inputsForTick(tick)`,
    `checkpointAt(tick)`, `verifyStateHash(tick, actualHash)` reporting exact
    `ReplayDesync` on checkpoint or final-hash divergence, and `planSeek(targetTick)`
    selecting the latest keyframe snapshot at `tick <= targetTick` for fast
    scrubbing.
- **Headless verification (Clang 22.1.8, Release + Debug ASan+UBSan, `-Wall -Wextra -Werror -pedantic`):**
  - `ctest -R native-battle-replay` (Release, `0.02s`) and Debug ASan+UBSan
    `battle-replay-test`: passed (IEEE CRC32 check vector, 4-player recording +
    real `mnm::game::World` snapshot/scrubbing round-trip, atomic file
    save/load, checkpoint & final desync detection, and bit-flip/truncation/
    trailing-byte/symlink/limit negative controls).
  - `./tools/original-manifest.sh verify`: `2,927` original files verified.
  - Scope boundary: pure-native `game/persistence/` replay format and player
    only; UI replay controls and `live_equivalence` / `live_replacement` remain
    unpromoted.

## All-37-Region Stitched Scene Render Sweep & Multi-Wizard Deployment Fixes, 2026-12-15

Ran an exhaustive headless `EncounterScene::createMission` sweep across all 37
installed stitched campaign regions (Celtic 1–9 including Tutorial Island, Greek
1–12, Medieval 1–16) with per-wizard `.wzd` profiles enabled, and fixed 3 real
campaign mission deployment invariants uncovered by the sweep:

- **Multi-wizard & third-army scripted deployment fixes
  (`apps/native-encounter/campaign_mission.cpp`):**
  - Reused slot `0` when a script explicitly re-deploys the player wizard (e.g.,
    `GreekScript4` *Delphi* `[EVENT_1] Deploy Cornelius with no Mana`) instead of
    allocating a duplicate creature slot.
  - Matched rival wizard deployments strictly to dormant controller slots
    (`1..firstCreatureSlot-1`) already owned by that army and routed
    third-party/allied wizards (`owner >= 2` or extra wizards, e.g., Celtic 6–8,
    Greek 1–2/5–12, Medieval 1–11/14–16) into free slots `>= firstCreatureSlot`
    without clobbering `regionalDanger->inputs.commander[1]`.
  - Initialized full canonical wizard shape/footprint/combat fields (`width`,
    `height`, `movementKind`, `aimXY`, `aimZ`, `flag104`, `formCapability`,
    `block723`, `ai.*`) from `profile_.native.types[0]` + `creatures[0]`, and kept
    `worldSummonGenerations[slot] = 0`, `usedSummonSlots[slot] = 0`, and
    `c.generations[slot]` unchanged for non-summon wizard slots
    `>= firstCreatureSlot` so `NativeCreatureGeometry`,
    `validateNativeWizardState`, and `Runtime::project` remain invariant-clean.
  - Guarded `applyDiplomacy` against reassigning `ai.owner` on active
    owner-planner commander slots (slot 0 / `ownerPlanner->actor`).
- **Automated 37-region headless scene sweep (`tests/all-regions-scene-sweep-test.cpp`,
  `apps/scene-session/CMakeLists.txt`):**
  - Added `all-regions-scene-sweep-test` verifying stitched multi-section
    `EncounterScene::createMission` construction, regional navigation bounds
    (`<= 4096`), initial & post-step `1120×640` software-GL frame rendering
    (`lit > 15%`, observed `97.06%–99.91%`), early dialogue acknowledgement,
    `HudSnapshot` + FoW minimap + wizard portraits/spells, and overlay painting.
- **Headless verification (Clang 22.1.8 `-Wall -Wextra -Werror -pedantic`,
  `xvfb-run` software GL, zero Wine, `original/` 2,927/2,927 verified):**
  - `all-regions-scene-sweep-test`: **37/37 passed** (Celtic `9/9`, Greek `12/12`,
    Medieval `16/16`), plus `realm-battle-scene-test`, `native-campaign-mission-test`,
    and `native-multi-wizard-test` passed on the combined tree atop `38d810ee9`.
  - Scope boundary: stitched campaign scene launch, 4-tick advance, HUD, and
    render smoke verification; full end-to-end playthroughs of all 37 regions and
    `live_equivalence` / `live_replacement` remain unpromoted.

## Multi-Wizard (2..4 Wizards), FFA/Team Diplomacy & Multiplayer.cfg Regions (`MNMBAT01` Flag 256), 2026-12-15

Generalized the native encounter battle loader (`MNMBAT01`) and mission bridge
from 2 wizards (`owner 0` vs `owner 1`) to `2..4` simultaneous wizards with
per-wizard `.wzd` profiles, team/FFA relations + shared vision, and stitched
`Realms/Multiplayer/Multiplayer.cfg` regions:

- **Multi-wizard battle serialization & region catalog (`apps/native-encounter/encounter.hpp`,
  `apps/native-encounter/realm_battle.cpp`):**
  - Added `WizardSlotSpec`, `RealmBattleRequest::wizards`, `MultiplayerRegionInfo`,
    `listMultiplayerRegions(installRoot)`, and `Profile::{allWizardNames,
    allWizardAnimFiles, wizardTeams}` while preserving `wizardNames[0..1]` and
    `wizardAnimFiles[0..1]` for legacy callers.
  - Extended `MNMBAT01` with opt-in flag bit `256u` (`hasMultiWizard`, valid mask
    `0..511`) carrying `wizardCount` (`2..4`) and per-wizard `(team, flags, wzdBlob)`,
    leaving legacy 2-wizard headers and `encounterConfig` offsets unchanged.
  - Generalized wizard initialization, authentic per-wizard `.wzd` spellbook
    filtering, arena placement (`(-6,0)/(+6,0)/(0,-6)/(0,+6)` for 3–4 wizards),
    auto-spawned guards (slots `wizardCount..`), dormant summon pool (slots
    `wizardCount+guardCount..`), `c.world.relation` team/FFA matrix, allied
    `ownerVisibility->sharing` + `regionalDanger->inputs.shared` + tick-0 allied
    visibility, and AI owner planner guard binding.
- **Mission bridge slot safety (`apps/native-encounter/campaign_mission.cpp`):**
  - Updated `CampaignMissionSession::applyDeployment` to derive `firstCreatureSlot`
    from `c.native.wizards->controllers.size()` and match rival wizard deployments
    to their owner's controller slot (`1..firstCreatureSlot-1`) instead of hardcoding `2`.
- **Headless verification (Clang 22.1.8 `-Wall -Wextra -Werror -pedantic`, zero
  Wine, `original/` 2,927/2,927 verified):**
  - Added `tests/native-multi-wizard-test.cpp` (registered as `native-multi-wizard`
    in `apps/native-encounter/CMakeLists.txt`): `Multiplayer.cfg` enumeration (`>= 10`
    regions), 4-way FFA on stitched `80×80` `Multiplayer` `REGION1` (empty `Specific`
    + `Random`, 4 distinct `.wzd` bosses: Cornelius/Camulos/Odysseus/Gurgurant) with
    30-tick stepping and `CMD1 v33` cold snapshot round-trip, 2v2 team battle
    (`{0,0,1,1}`) verifying allied relations and shared vision, 3-way all-AI FFA on
    stitched `100×100` `Multiplayer` `REGION2` (`5×5 = 25` blocks, regional graph
    `<= 4096`), and 9 strict refusal controls.
  - Updated unknown-flag refusal bit in `tests/native-region-stitch-test.cpp` from
    `256u` to `512u`.
  - Release CTests (`native-multi-wizard`, `native-wizard-wzd-ai`,
    `native-campaign-mission`, `native-region-stitch`, `native-wizard-spellbook`,
    `native-realm-battle`, `native-all-species`) and ASan+UBSan
    (`ASAN_OPTIONS=detect_leaks=0`) `native-multi-wizard-test` all passed cleanly.
  - Scope boundary: pure-native headless multi-wizard simulation & region loading
    only; `live_equivalence` and `live_replacement` remain unpromoted.

## S7b Scripted Campaign Missions Wired into Playable Native UI, 2026-12-15

Connected `encounter::CampaignMissionSession` (`ScenarioRunner` -> `LiveSession`)
into the playable native scene, HUD, battle window, and campaign loop (including
stitched full-region arenas and per-wizard `.wzd` profiles) with live dialogue
pause/resume, installed speaker portraits, scripted objectives, portal overlays,
and `MNMMIS01` mid-mission checkpoint save/load:

- **Mission commander orders, Spellbox overrides & `MNMMIS01` file I/O
  (`apps/native-encounter/commander.{hpp,cpp}`, `apps/native-encounter/campaign_mission.{hpp,cpp}`):**
  - Added `command_session::LiveSession` overloads of `moveGroup` / `targetGroup`
    with `allowDormantRival` support so player units receive orders normally while
    scripted rival wizards remain dormant prior to activation.
  - Added `movePlayerGroup`, `targetPlayerGroup`, `stopPlayerGroup`, atomic
    `MNMMIS01` checkpoint file helpers (`isMissionCheckpointFile`,
    `writeMissionCheckpointFile`, `readMissionCheckpointFile`), and Spellbox loadout
    overrides (`talismans`, `grantIngredients`, `extraSpells`,
    `playerTalismanAssignments`, `playerControlLimit`, `defaultCastWindup`) on
    `InstalledMissionLoadOptions`.
- **Scene & HUD mission integration (`apps/scene-session/encounter_scene.{hpp,cpp}`,
  `apps/scene-session/encounter_hud_adapter.cpp`):**
  - Added `EncounterScene::createMission` / `openMission` (+ in-place `*Unique`
    factories), `missionStatus()`, `acknowledgeMissionDialogue()`, and
    `saveMissionCheckpoint()`, routing `step()`, `cast()`, commander orders, and
    `BattleStatus::result` through `CampaignMissionSession` when active.
  - Decoded installed `Portraits/800x600/<Portrait> 800x600.JPG` with blue
    chroma-key stripping in `EncounterArtAtlas::dialoguePortrait()`, populated
    `HudSnapshot::dialogue` and scripted `HudObjective` entries, and rendered
    pulsing arcane portal overlays at open `MissionPortal` cells.
- **Playable battle & campaign shell wiring (`apps/qt-shell/pure_native_battle_entry.hpp`,
  `apps/qt-shell/pure_native_battle.{hpp,cpp}`, `apps/qt-shell/pure_native_campaign.cpp`):**
  - Wired `PureNativeMissionSpec` from `PureNativeCampaignWindow::launchRegionBattle()`
    (with graceful skirmish fallback) and CLI `--native-battle mission` into
    `PureNativeBattleWindow`, auto-pausing playback on mission dialogue, advancing
    via `DialogueCardWidget` Skip / Spacebar, and persisting mid-mission `MNMMIS01`
    saves via Save/Load.
- **Headless verification (Clang 22.1.8 & GCC 16.2.1 `-Wall -Wextra -Werror -pedantic`,
  `xvfb-run` software GL, zero Wine, `original/` 2,927/2,927 verified):**
  - `realm-battle-scene-test` (`s7b_mission=ok` on full 80×80×19 stitched *Forest
    of Pain*), `pure-native-battle-test` (`testCampaignMissionWindow`),
    `pure-native-campaign-test`, `mnm-qt-shell --native-battle mission --battle-realm
    mission:Celtic:1 --smoke-test`, `mnm-qt-shell --native-campaign --smoke-test`,
    `native-campaign-mission-test`, `native-wizard-wzd-ai-test`,
    `native-region-stitch-test`, `native-all-species-test`, and
    `tests/test-native-player-launcher.py` (86/86) all passed.
  - Scope boundary: scripted mission presentation/UI integration only;
    `live_equivalence` and `live_replacement` remain unpromoted.

## Native Grimoire Knowledge, Dynamic Stat Resolution & Spell Research Engine (`MNMCAMP` v6), 2026-12-15

Added a Qt-free, Wine-free Grimoire & spell-recipe asset loader (`assets/grimoire_catalog.{hpp,cpp}`)
and native Grimoire knowledge + Spell Research progression engine (`game/simulation/grimoire_research.{hpp,cpp}`)
integrated directly into `CampaignProgression` and persisted via `MNMCAMP` v6:

- **Qt-free Grimoire & Spell Recipe Catalog (`assets/grimoire_catalog.{hpp,cpp}`,
  `assets/CMakeLists.txt` target `mnm-grimoire-catalog`):**
  - Decodes `Interface/Grimoire/Grimoire.txt` + `Grimoire.cfg` into an owned
    8-chapter, 148-section `GrimoireCatalog` preserving flat indices
    `chapter * 124 + section` (`0..1239`), levels `0..4`, pages, and all `321`
    structured `~D` dynamic stat directives across all `13` tokens (`MANA_COST`,
    `SPELL_RANGE`, `HEALTH`, `HTH`, `LRC`, `FIRE_RANGE`, `MAGIC_RESIST`,
    `INTELLIGENCE`, `BRAVERY`, `VIEW_RANGE`, `WEIGHT`, `GROUND_SPEED`,
    `FLYING_SPEED`), with strict NUL, comment-nesting, directive, and size
    refusals.
  - Resolves all `321/321` installed `~D` directives against real
    `CFG/Encrypted/{spells,creature,HTH}.cfg` via `loadGrimoireStatTable` /
    `resolveGrimoireDynamicValue`.
  - Decodes `CFG/Encrypted/mitems.cfg` + `spells.cfg` + `CFG/Spell Summaries.cfg`
    into `SpellRecipeCatalog` (all `21` ingredients × `3` Law/Neutral/Chaos
    talismans = `63` campaign spell recipes with mana cost, range, alignment,
    balance amount, and summary text).
- **Grimoire Knowledge & Spell Research Progression (`game/simulation/grimoire_research.{hpp,cpp}`,
  `game/simulation/campaign_progression.{hpp,cpp}`, `game/CMakeLists.txt` target
  `mnm-grimoire-research`):**
  - Implemented `GrimoireKnowledgeBook` backed directly by strictly-ascending
    `MNMCAMP` v6 `CampaignGrimoireEntry` records (`index < 1240`, monotonic
    levels `1..4`), with exact chapter mapping (Ch 1–3 realms/regions, Ch 4
    species `1..21, 23`, Ch 5 `S022` Spying Eye + `S001` Creature Summon +
    non-summon spells, Ch 6 `ingredientId + 1`, Ch 7 artifacts `1..122`) and
    per-chapter catalog progress summaries.
  - Wired automatic monotonic Grimoire unlocking into `CampaignProgression`:
    starter seeding (`Celtic 1`, starter ingredients/spells), conquered +
    adjacent region discovery on `settleMission` victory (mirroring `0x00550e10`),
    realm-entry discovery on `advanceToNextRealm`, and live battle sightings via
    `recordBattleObservations`.
  - Implemented `resolveEquippedRecipeSpells`, `syncEquippedTalismanRecipes`,
    `listSpellResearchCandidates`, `canResearchSpell`, and `researchSpell`
    (explicit native XP research policy gated on ingredient ownership, alignment
    talisman availability, unlearned status, and XP; atomic deduction and
    Grimoire unlock, persisted losslessly through `MNMCAMP` v6).
- **Headless verification (Clang 22.1.8, `-Wall -Wextra -Werror -pedantic`,
  `original/` 2,927/2,927 verified, zero Wine/Qt UI):**
  - `game/` CTest: `32/32` Release + ASan+UBSan (`grimoire-research-test`,
    `campaign-progression-test`).
  - `assets/`: `grimoire-catalog-test working/game-nocd` (Release + ASan+UBSan,
    re-verified on combined `6c59c34f1`): all `8` chapters, `148` sections,
    `321/321` dynamic `~D` stats resolved, `63/63` `mitems.cfg` recipes verified
    against `canonicalInstalledSpellRecipes()`, plus `scenario-script-replay-test
    working/game-nocd` regression passed.
  - Scope boundary: Qt-free Grimoire/recipe parsing and native Grimoire/Spell
    Research progression policy only; `GrimoireWidget` / `SpellResearchWidget`
    UI wiring, original PE32 research cost recovery, and `live_equivalence` /
    `live_replacement` remain unpromoted.

## Per-Wizard `.wzd` Profiles, Rival Boss Personalities & Scripted AI Directives (`MNMBAT01` flag `128u`), 2026-12-15

Replaced hardcoded `Wizards/Greek41.wzd` dual-wizard initialization with real
installed per-wizard `.wzd` profiles, wired all 9 `.wzd` AI personality weights
quantitatively into tactical/strategic AI, fixed 23-species AI summoning, and
applied scripted deployment AI directives (`apps/native-encounter/{encounter.hpp,realm_battle.cpp,spell_catalog.{hpp,cpp},strategic_ai.cpp,campaign_mission.{hpp,cpp},CMakeLists.txt}`,
`tests/{native-wizard-wzd-ai-test.cpp,native-campaign-mission-test.cpp,native-region-stitch-test.cpp}`):

- **Per-wizard `.wzd` profile loading & `MNMBAT01` flag `128u` (`encounter.hpp`,
  `realm_battle.cpp`, `spell_catalog.{hpp,cpp}`):**
  - Added `resolveCampaignWizardPaths(installRoot, realm, regionId)` resolving
    player starter `.wzd` (`_start.wzd`, `_startGREEK.wzd`, `_startMEDIEVAL.wzd`)
    and campaign boss `.wzd` (`Wizards/<Realm><regionId>1.wzd`, e.g. `Celtic11.wzd`
    Camulos, `Greek11.wzd` Odysseus, `Medieval11.wzd` Gurgurant).
  - Added `RealmBattleRequest::{playerWizardPath, enemyWizardPath, useAuthenticEnemySpellbook}`
    serialized under `MNMBAT01` flag bit `128u` (`hasWizardProfiles`),
    initializing per-wizard `maximumHealth`, `maximumMana`, starting mana,
    `controlLimit`, `magicResistance`, `intelligence`, `Profile::{wizardNames, wizardAnimFiles}`,
    and authentic `.wzd` `[START_SPELLS]` (filtered against loaded `summonRoster`).
- **Quantitative 9-weight `.wzd` personality AI & 23-species summoning (`strategic_ai.cpp`):**
  - Upgraded `advanceStrategicTaskFamilies` from fixed PoP > Item > Scout
    precedence to weight-scored selection across `occupyPowerPoint` (Kind 8),
    `collectMana` (Kind 9 mana/ingredient/talisman), `collectFood` (Kind 9 food
    items boosted when injured), and `scout` (Kind 11), with `retreat`/`evadeDetection`-scaled
    Kind 12 retreat thresholds and `protectWizard`-scaled Kind 14 guard radius.
  - Added bounded `offenseBias` (`aggressiveAttack`/`cautiousAttack`),
    `defenseBias` (`protectWizard`/`cautiousAttack`), and `evadeBias`
    (`evadeDetection`/`retreat`) multipliers in `selectFullWizardTacticalPlan`
    and widened AI summoning from `ordinaryGroundSpecies()` (9) to
    `allCreatureSpecies()` (all 23) up to `v.spellbook.controlLimit`.
- **Scripted deployment AI directives & campaign mission wiring (`campaign_mission.{hpp,cpp}`):**
  - Applied `ScenarioDeploymentAction::{guard, wanderRange, wanderDistance, wanderDelay, aggression}`
    to deployed actors (`roamRange`, `roamInterval`, `enemyRadius`, `bravery`),
    and enabled automatic campaign `.wzd` profile resolution in
    `loadInstalledCampaignMission` (`loadCampaignWizardProfiles = true` default).
- **Headless verification (Clang 22.1.8, `-Wall -Wextra -Werror -pedantic`,
  `original/` 2,927/2,927 verified):**
  - `apps/native-encounter/` Release CTests (`6/6` passed + combined-tree `3/3`
    on `4594bf71e`): `native-wizard-wzd-ai`, `native-campaign-mission` (Celtic
    `REGION1` on stitched `80×80` with real Cornelius `_start.wzd` + Camulos
    `Celtic11.wzd`), `native-region-stitch`, `native-wizard-spellbook`,
    `native-realm-battle`, `native-all-species`.
  - ASan+UBSan: `native-wizard-wzd-ai-test` passed cleanly (96 installed `.wzd`
    decode sweep, Camulos/Odysseus/Gurgurant authentic profiles + 23-species
    summoning + refusals, Aggressive vs Cautious vs Evasive casting, PoP vs
    Mana vs Food vs Retreat strategic arms, and scripted deployment directives).
  - Scope boundary: headless per-wizard `.wzd` profiles, AI personality weights,
    and deployment directives only; per-wizard distinct `.ani` asset loading in
    rendering and `live_equivalence` / `live_replacement` remain unpromoted.

## S7 All-37-Script Semantic Sweep & 36-Region Native Campaign Progression, 2026-12-15

Swept all 37 installed single-player scenario scripts (`CelticScript1..9`,
`GreekScript1..12`, `MedievalScript1..16` — `3,885` events) through
`game::ScenarioRunner`, fixed 13 corpus-wide predicate/action semantic gaps with
`MNMSCR01` v2 cold checkpointing, and implemented the Qt-free, Wine-free
36-region campaign progression state machine (`mnm-campaign-progression`):

- **Corpus-wide `ScenarioRunner` semantic fixes & `MNMSCR01` v2
  (`game/simulation/scenario_runner.{hpp,cpp}`, `tests/scenario-runner-test.cpp`):**
  - Evaluated `FirstArmy`/`SecondArmy`/`Hostile` as a diplomacy trigger condition
    across all event types (including `DIPLOMACY` events carrying explicit
    `DiplomacyArmy`/`FriendlyArmy`/`HostileArmy`/`ViewArmy` mutations such as
    `GreekScript8 EVENT_19/29/99/100` and `MedievalScript16 EVENT_136`), while
    preserving standalone legacy-pair mutation compatibility.
  - Added directional army-to-army shared vision (`ScenarioDiplomacyState::setCanView`
    / `canView` / `visionMatrix`) for all `53` `DIPLOMACY` `ViewArmy`+`CanView`
    actions (e.g. `CelticScript3 EVENT_93`).
  - Fixed `CharacterDiscovered` (`True`/`False` boolean gate on
    `DependentCharacter` plus actor-name fallback for shipped `CelticScript6
    EVENT_15`), `DependentArmy`+`IsInArmy` boolean membership (`MedievalScript1
    EVENT_79..85`), independent `CharactersArtefact`+`DependentArtefactStatus`
    and `DependentArtefact`+`ArtefactLocation`+`ArtefactNumber` evaluation
    (including simultaneous checks such as `GreekScript4 EVENT_55`), `ItemGained`
    campaign ingredient rewards on `EXPERIENCE` (`CelticScript2 EVENT_40` Tincal
    `2`, `CelticScript4 EVENT_43` Clover `9`, exposed via `gainedItems()`),
    `Change`+`ChangedLocation` destruction triggers (`GreekScript1 EVENT_36`,
    `MedievalScript7 EVENT_18`, `MedievalScript14 EVENT_119`), `DeathActivate`
    on `TriggerLocation` (`CelticScript3 EVENT_4/83`), `MinWeight` pressure-plate
    gating (`CelticScript8 EVENT_116..119`), `TrapTarget=ACTIVE` active-actor
    resolution and `Promotion=LORD` on `TRAP` (`GreekScript12 EVENT_148..155`),
    non-deadlocking `TutorialCommand`/`TutorialSpell`/`TutorialSelected` prompt
    metadata on `DIALOGUE` (`CelticScript1 EVENT_29..32`), and integer
    `RangeFromCharacter` on `PORTAL` (`CelticScript3 EVENT_38`).
  - Bumped `MNMSCR01` snapshots to v2 (retaining v1 decode support) persisting
    `visionMatrix`, `gainedItems`, per-XP `itemGained`, and portal
    `rangeFromCharacter`.
- **Native 36-region campaign progression engine
  (`game/simulation/campaign_progression.{hpp,cpp}`, `game/CMakeLists.txt`,
  `tests/campaign-progression-test.cpp`):**
  - Added `globalCampaignRegionId` / `localCampaignRegionId` mapping `Celtic
    1..8 -> 1..8`, `Greek 1..12 -> 9..20`, and `Medieval 1..16 -> 21..36`
    (matching script `RegionComplete=6` Misty Marshes and `RegionIncomplete=29/34`
    Camelot/Carleon), `buildRealmTopology` + `canonicalInstalledCampaignTopology`
    matching installed `RealmView.cfg` and Silhouette/FlagPath adjacency across
    all 3 realms (including island links Colchis `8`, Knossos `12`, Anglesey `15`,
    and entry/exit ships), and `wizardProfileFromDefinition` matching
    `Wizards/_start.wzd`.
  - Implemented `CampaignProgression`: ownership + owned-adjacency region
    admission, Celtic -> Greek -> Medieval -> Dinas Emrys completion, idempotent
    `attemptToken` mission settlement (defeat/retry without reward loss or
    duplication), XP attribute upgrades, `MNMCAMP` v6 Spellbox equip/unequip
    invariants, Law/Chaos alignment projection to `ScenarioWorldView`, and
    lossless `MNMCAMP` v6 binary round-trip (`exportBytes`/`importBytes`).
- **Headless verification (Clang 22.1.8, `-Wall -Wextra -Werror -pedantic`,
  `original/` 2,927/2,927 verified, zero Wine/Qt UI):**
  - `game/` CTests: `31/31` Release + ASan+UBSan (`scenario-runner-test`,
    `campaign-progression-test`).
  - `assets/` CTests: `6/6` focused Release + `scenario-script-replay-test
    working/game-nocd` (Release + ASan+UBSan): full sweep across all `37`
    single-player scripts (`3,885` events, `0` unknown types, `37/37`
    byte-identical cold `MNMSCR01` v2 resume), 13 targeted cross-realm mechanic
    checks (`Celtic 1/2/3/4/6/7/8/9`, `Greek 1/4/12`, `Medieval 1/12/16`),
    installed `RealmView.cfg` (3/3) and `Wizards/_start.wzd` verification.
  - Combined-tree downstream regression on `16ae0682c`: `apps/native-encounter/`
    `native-campaign-mission-test` and `native-region-stitch-test` passed cleanly.
  - Scope boundary: headless pure-native script evaluation and 36-region
    campaign progression only; Qt UI wiring, PE32 script VM equivalence, and
    `live_equivalence` / `live_replacement` remain unpromoted.

## Multi-Section Campaign Region Stitching (`MNMBAT01` flag `64u` & 1:1 `CampaignMissionSession`), 2026-12-15

Stitched full multi-section campaign regions (`RegionRecipe` `Specific` +
`Random` sections, rotations `0..3`, `WaterLevel`, shared-catalog `SpritePath`,
combined `.mps` placements, and 1:1 `.evt` trigger boxes) into `MNMBAT01` and
`CampaignMissionSession` using the recovered `reconstruction::generateTerrainRegion`
pipeline (`apps/native-encounter/region_stitch.{hpp,cpp}`,
`apps/native-encounter/{encounter.hpp,realm_battle.cpp,campaign_mission.{hpp,cpp},CMakeLists.txt}`,
`tests/{native-region-stitch-test.cpp,native-campaign-mission-test.cpp}`):

- **Multi-section region stitcher (`apps/native-encounter/region_stitch.{hpp,cpp}`):**
  - Reuses `reconstruction::generateTerrainRegion` (`004ef6b0` section rotation
    and `Specific`/`Random` edge-matched constraint solver) to assemble complete
    `MapAsset` grids up to `100×100` (`5×5` sections, well inside `CMD1` v33's
    `524,288`-cell budget).
  - Transforms and merges section `.mps` placements (wizards, creatures,
    artifacts, Places of Power) across single-block and multi-block sections
    using the exact `004ef6b0` rotation transform (`rotateSectionXY`), and
    builds exact 1:1 `ScenarioAreaIndex` trigger boxes (`buildStitchedEvtAreas`)
    from solved `FixedRegionPlan` placements (including wildcard `-1` Specific
    sections and non-zero rotations).
  - Resolves shared-catalog `Terrain.ttd` paths (`Path` with `SpritePath`
    fallback, e.g. `Medieval/Carbonek` -> `Medieval/Plains1`, `Greek/Delphi` ->
    `Greek/Village`).
- **Stitched `MNMBAT01` & 1:1 campaign missions (`encounter.hpp`, `realm_battle.cpp`,
  `campaign_mission.{hpp,cpp}`):**
  - Added opt-in `RealmBattleRequest::{regionId, regionSeed}` packed under
    `MNMBAT01` flag bit `64u` (`stitchedRegion`) at the tail of `MNMBAT01`
    (coexisting cleanly with `hasPlayerLoadout` bit `32u`, single-section
    `MNMBAT01` layouts, and `navigation.cpp` offsets).
  - Scaled `enableRegionalNavigation` node capacity (`1024` for `<=40×40`,
    `2048` for `<=80×80`, `4096` for `>80×80`, matching `CMD1` v33's `4096`
    bound) and exposed `Profile::{waterLevel, regionPlan}`.
  - Updated `loadInstalledCampaignMission` (`stitchFullRegion = true` default)
    to run campaign missions on full stitched regions with true 1:1 identity
    coordinates (retaining `stitchFullRegion = false` single-section fallback).
- **Headless verification (Clang 22.1.8, `-Wall -Wextra -Werror -pedantic`,
  `original/` 2,927/2,927 verified):**
  - `native-region-stitch-test` (Release + ASan+UBSan): rotation algebra,
    stitched `80×80×19` **Celtic `REGION1`** (*The Forest of Pain*, `16` blocks,
    `WaterLevel=3`, multi-section MPS, 1:1 EVT boxes, `CMD1` v33 snapshot
    round-trip, 5 strict refusal controls), stitched `80×80` **Greek `REGION1`**
    (*The Base of Olympus*, wildcard Specific + non-zero rotations), and
    stitched `100×100` **Medieval `REGION1`** (*Carbonek*, `5×5 = 25` blocks,
    shared-catalog `SpritePath`, regional graph `<= 4096`).
  - `native-campaign-mission-test` (Release + ASan+UBSan): full `80×80×19`
    stitched 1:1 Celtic `REGION1` playthroughs (Normal interactive dialogue
    pause/ack + mid-mission `MNMMIS01` cold checkpoint save/resume + `50 XP` +
    victory; Very Hard tick-1 Camulos + real `CF52` bridge collapse terrain
    edit), plus `native-realm-battle`, `native-all-species`, and
    `native-wizard-spellbook` Release CTests (`5/5` passed on combined tree).
  - Scope boundary: headless multi-section stitching, navigation graph scaling,
    and mission execution only; interactive Qt/scene stitching hookup and
    `live_equivalence` / `live_replacement` remain unpromoted.

## Interactive Spellbox Loadout, Fog-of-War Minimap & Installed Sprite HUD Art, 2026-12-15

Connected the pure-native campaign `SpellboxWidget` directly into live S5/S6
battles, enabled fog-of-war minimap exploration and enemy visibility gating, and
replaced placeholder HUD/battlefield art with real decoded installed sprites:

- **Spellbox -> Live Battle Talisman Slotting (`apps/native-encounter/encounter.hpp`,
  `apps/native-encounter/realm_battle.cpp`, `apps/qt-shell/pure_native_campaign_state.{hpp,cpp}`,
  `apps/qt-shell/pure_native_campaign.cpp`, `apps/qt-shell/pure_native_battle*.{hpp,cpp}`):**
  - Added backward-compatible `MNMBAT01` flag bit `32u` (`hasPlayerLoadout`) carrying
    optional `playerControlLimit` and `playerTalismanAssignments[63]` into
    `ws.controllers[0].spellbook` and surviving cold `EncounterScene::save`/`open`.
  - Added `campaignSpellboxCatalog()` and `PureNativeCampaignState::resolveBattleLoadout()`
    mapping campaign `SpellboxWidget` ingredients (including Mandrake, Ginseng, Unicorn
    Horn, Phoenix Feather, Troll Hide, Brimstone, Dragon Scale, Bat Wing) and wizard
    `Mana`/`ControlLimit`/`Law/Neutral/Chaos` talisman counts directly into
    `PureNativeEmbeddedBattleSpec::spellbox` -> `RealmBattleRequest`.
- **Fog-of-War Minimap & Visibility-Aware HUD (`apps/scene-session/encounter_scene.{hpp,cpp}`,
  `apps/scene-session/encounter_hud_adapter.cpp`):**
  - Populated `HudMinimapSnapshot::visibility` (`0=unexplored`, `1=explored`,
    `2=visible`) from living owner-0 units and active owner-0 `NativeObservationPoint`s
    with persistent explored-cell memory in `EncounterScene`.
  - Gated enemy HUD/minimap entries on `ai.visible[0]` or live-visible non-stealthed
    cells, and painted owner-0 observation-point sight beacons in `paintEncounterOverlays`.
- **Installed Sprite Atlas in HUD & Battlefield Overlays (`apps/scene-session/encounter_scene.{hpp,cpp}`,
  `apps/scene-session/encounter_hud_adapter.cpp`):**
  - Added read-only `EncounterArtAtlas` decoding `Sprites/SplIcons.spr`,
    `Sprites/spotIcons.spr`, `Interface/CharacterScreen/800x600/WizardFace0.JPG`,
    `Sprites/manayellow.spr`, `Sprites/magico64.spr`, `Sprites/Cure.spr`,
    `Sprites/Subvert.spr`, and `Sprites/effects0/4/6/7.spr` with graceful fallback.
  - Populated `HudSpellSlot::icon`, `HudWizardSnapshot::portrait`, and
    `HudUnitSnapshot::portrait`, and painted decoded sprites for S6 map items and
    extended effects.
- **Headless verification (GCC 16.2.1 `-Wall -Wextra -Werror -pedantic`, `xvfb-run`
  software GL, zero Wine, `original/` 2,927/2,927 verified):**
  - `realm-battle-scene-test`, `pure-native-battle-test`, `pure-native-campaign-test`,
    `mnm-qt-shell --native-campaign --smoke-test`, `native-all-species-test`,
    `native-wizard-spellbook-test`, `native-realm-battle-test`, and
    `tests/test-native-player-launcher.py` (86/86) all passed.
  - Scope boundary: presentation/slotting integration only; `live_equivalence` and
    `live_replacement` remain unpromoted.

## S7b Headless Campaign Mission Bridge (`ScenarioRunner` -> `LiveSession`), 2026-12-15

Bound `game::ScenarioRunner` to `command_session::LiveSession` (`CMD1` v33) via
a Qt-free, Wine-free headless mission session with byte-exact cold checkpoint
save/resume and verified full playthroughs of installed Celtic `REGION1` (*The
Forest of Pain*):

- **Deterministic `ScenarioRunner` checkpointing (`MNMSCR01` v1)
  (`game/simulation/scenario_runner.{hpp,cpp}`, `tests/scenario-runner-test.cpp`):**
  - Added read-only `ScenarioDiplomacyState` accessors (`armyNames`, `controlCodes`,
    `relationMatrix`, `armyIndex`), `ScenarioRunnerSnapshot`, and strict
    `encodeScenarioRunnerSnapshot` / `decodeScenarioRunnerSnapshot` (`MNMSCR01` v1)
    preserving elapsed ticks, per-event execution/timer/completion slots, active
    flags, pending dialogue pause, live diplomacy matrix, awarded XP, and opened
    portals with exact slot-count and truncation refusal controls.
- **Transactional live session mutation (`apps/command-session/runtime.{hpp,cpp}`):**
  - Added `LiveSession::mutate` and `LiveSession::mutateWithCommands` applying
    atomic continuation mutations (with `command_session::validate`, backend
    validation, shell projection, `OwnedCreatureCommands` binding, and full
    rollback on failure) without altering `CMD1` v33 wire layout or player-only
    `commandContinuation` admission.
- **Headless mission bridge & `MNMMIS01` checkpoint (`apps/native-encounter/campaign_mission.{hpp,cpp}`,
  `apps/native-encounter/CMakeLists.txt`, `tests/native-campaign-mission-test.cpp`):**
  - Implemented `CampaignMissionSession` bridging `LiveSession` actors,
    visibility, ground artefacts/ingredients, and wizard alignment into
    `game::ScenarioWorldView`, and executing all 8 emitted `ScenarioAction`
    types (`DEPLOYMENT`, `TRAP` projectile & `cs::editNativeTerrain` hazard edit,
    `COMMAND` move/attack/cast/artefact drop, `DIPLOMACY` alliance matrix &
    owner transfer with `mixedSummonSources` sync, `EXPERIENCE`, `PORTAL` with
    observation point & victory exit, interactive `DIALOGUE` pause/ack, and
    `FLAG`).
  - Implemented `loadInstalledCampaignMission` loading `Realms/<Realm>/<Realm>.cfg`
    (`decodeRealmScenarioCatalog` + `decodeRegionRecipes`), `<Realm>Script<id>.CFG`
    (`decodeScenarioScript`), all `Specific` `.evt` trigger boxes, and a full
    23-species `MNMBAT01` profile, plus `MNMMIS01` v1 cold checkpoint encode/decode.
- **Headless verification (Clang 22.1.8, `-Wall -Wextra -Werror -pedantic`,
  `original/` 2,927/2,927 verified):**
  - `game/` CTests: `30/30` Release + `native-scenario-runner` ASan+UBSan
    (`MNMSCR01` mid-dialogue cold resume parity and every-byte truncation/tamper
    refusal).
  - `apps/native-encounter/` CTests: `45/45` Release + `native-campaign-mission-test`
    ASan+UBSan covering all 8 action types, `MNMMIS01` mid-mission cold checkpoint
    save/resume + refusal controls, and full installed Celtic `REGION1` (*The
    Forest of Pain*) playthroughs on Normal (`difficulty=1`: interactive Hermes
    and Camulos dialogues, Redcap spawns, Fireball trap projectiles, Camulos
    activation + `EVENT_15` hold-PoP command, mid-mission cold resume,
    `EVENT_16` portal, `50 XP`, victory) and Very Hard (`difficulty=3`: tick-1
    `EVENT_25` Camulos + `CF52 Bridge Trigger` `EVENT_18`/`19` terrain edit).
  - Scope boundary: pure-native headless mission execution and cold resume only;
    UI/scene dialogue and portal wiring, multi-section stitched region arenas,
    and `live_equivalence` / `live_replacement` remain unpromoted.

## Playable S5 + S6 native UI wiring (`apps/scene-session`, `apps/gameplay-hud` & `apps/qt-shell`), 2026-12-15

Wired the full Stage S5 23-species roster and Stage S6 spellbook, talisman/ingredient
slots, alignment balance, interruptible cast windup, ground-targeted casting,
extended effect visuals, and native WAV audio cues into `EncounterScene`,
`BattleViewer`, `WizardSpellBar`, `PureNativeBattleWindow`, and `./run-native.sh`:

- **Pure semantic HUD & `WizardSpellBar` (`apps/gameplay-hud/{hud_snapshot.hpp,wizard_spell_bar.{hpp,cpp}}`):**
  - Added `HudPendingCast`, `HudWizardSnapshot::{spellbookEnabled, alignmentBalance,
    pendingCast, castInterruptions}`, and `HudSpellSlot::targetsGround`.
  - Added `hudAlignmentBalance` badge (`Law +N` / `Neutral 0` / `Chaos -N`),
    `hudCastWindup` progress bar (`Channeling <Spell> (<rem>/<total>t)`), and
    compact horizontal scrolling (`hudSpellScroll`) so 45+ learned spells remain
    cleanly playable at 1280×760.
- **Full S5 + S6 `EncounterScene` & `BattleViewer` (`apps/scene-session/{encounter_scene.{hpp,cpp},native_source.cpp,battle_viewer.cpp}`,
  `apps/command-session/native_owner_sources.cpp`, `apps/native-encounter/wizards.cpp`):**
  - Extended `BattleStatus` with all 23 species summons, full S6 `learnedSpells`,
    `talismanCounts`, `ingredients`, `talismanAssignments`, `alignmentBalance`,
    `controlLimit`, `pendingCast`, and telemetry counters (`interruptions`,
    `terrainEdits`, `subversions`, `teleports`, `dispels`, `itemsCollected`);
    added `EncounterScene::castAtCell` and `castAtGround` for ground-targeted
    S6 spells (`Bury`, `Fire`, `Meteor Shower`, `Totems`, `Teleport`, `Disenchant`,
    `Raise Dead`).
  - Normalized multi-word species names (`Black Dog`, `Champ of Law`, `Champ of
    Chaos`) to canonical lowercase ASCII resource slugs in `realmSceneManifest`,
    guarded S6 `effect.extended` and S5 `worldObjects` in `nativeSceneSnapshot`,
    and fixed human-player wizard gating in `native_owner_sources.cpp` and
    `wizards.cpp` so Stage S6 strategic-AI `ownerSources` never hijacks the
    human wizard (`c.world.human[0]`).
- **Extended S5 + S6 battlefield overlays & status readouts (`apps/scene-session/encounter_hud_adapter.cpp`):**
  - Exposed all S5 + S6 unit statuses (`Blood Lust`, `Iron Skin`, `Haste`,
    `Excalibur`, `Scythian Bow`, `Ornithopter`, `Invisibility`, `Gorgon Stare`,
    `Levitate`, `Poison`, `Bound`, `Flying`, `Illusion`) in `HudUnitSnapshot`.
  - Projected and rendered S6 extended effects (`areaProjectile`, `lightning` /
    `Chain Lightning` trails, `bombardment`, `persistentZone` AoE hazards,
    `totem` pillars & auras, `Bury`/`Disenchant` rings, `targetedBuff`/`Debuff`
    pulses), S5 creature projectiles (`SPELL_93..100`), S6 map items (`manaShard`,
    `ingredient`, `talisman`, `food`), S5 world objects, cast windup arc around
    the wizard, and visual unit auras for `Invisibility`, `Gorgon Stare`, and
    `Levitate` via `TerrainViewProjection` (with live `Bury` terrain edits
    propagating automatically into both 3D scene frames and minimap).
- **Playable shell scenarios & S5 + S6 WAV audio cues (`apps/qt-shell/{pure_native_scenarios.{hpp,cpp},pure_native_battle_audio.{hpp,cpp},pure_native_battle.cpp}`, `tools/run-native-game.py`):**
  - Added featured `spellbook:CFsec01` (all 23 species + full S6 spellbook +
    4-tick windup), `spellbook:GPsec01`, and `spellbook:MCsec00` presets,
    widened `parseBattleSpeciesCsv` to `1..23` + `all23`, and added
    `--native-battle spellbook` to `mnm-qt-shell` and `./run-native.sh`.
  - Added 16 S5 + S6 `BattleAudioCue` mappings to real installed `Sounds/*.wav`
    files (`Fireball`, `Ball lightning`, `Meteor strike`, `Fire`, `Totem of life`,
    `Bury`, `Disbelieve`, `Teleport`, `Invisibility`, `Gorgon stare`, `Levitate`,
    `Subversion`, `Iron skin`, `Ranged combat`, `Pick up`, `Spell fail 2`),
    wired `audioCueForSpell(spell)` and `observeTransition` telemetry, and
    handled ground-target casting and windup/interruption feedback in
    `PureNativeBattleWindow`.
- **Headless verification (Clang 22.1.8, `xvfb-run` software GL, zero Wine):**
  - `realm-battle-scene-test` (`4,269 ms`): verified 3 realms + `MNMMAP01` +
    `BattleViewer` + full S5/S6 23-species spellbook (`45+` spells, 3 talismans,
    `Summon Griffin` 3-tick windup in `BattleStatus`/`HudSnapshot`, `Invisibility`
    status, ground-targeted `Fire`/`Totem of Life`/`Bury` incrementing
    `terrainEdits`, overlay painting, and cold save/reopen).
  - `pure-native-battle-test`: passed all checks including `1..23`/`all23`
    parsing, `>= 24` loaded WAV cues + S6 transition triggers, `spellbook:CFsec01`
    window with `hudAlignmentBalance`, real talisman badges, `hudCastWindup`
    appearance and completion across 5 ticks.
  - `mnm-qt-shell --native-battle spellbook --smoke-test`: exited `0` cleanly.
  - Regressions: `native-all-species-test` (`1,135 ms`),
    `native-wizard-spellbook-test` (`4,442 ms`), `native-realm-battle-test`
    (`5,876 ms`), `tests/test-native-player-launcher.py` (`86/86`, `0.691 s`),
    and `./tools/original-manifest.sh verify` (`2,927` files) all passed.
  - Scope boundary: pure-native playable UI presentation and native WAV preview
    audio; campaign progression/scripted scenario UI (Stage S7) and
    `live_equivalence` / `live_replacement` remain unpromoted.

## Pure-native campaign shell loop (`--native-campaign` / `--pure-native-campaign`), 2026-12-15

Wired the full Wine-free native campaign flow directly in `mnm-qt-shell` and
`./run-native.sh` across the installed-artwork native screens (`MainMenuWidget`,
`RealmViewerWidget`, `RegionEntryWidget`, `GrimoireWidget`, `SpellboxWidget`,
`CharacterScreenWidget`, `BattleResultWidget`, `SaveGameWidget`,
`LoadGameWidget`) and `PureNativeBattleWindow` without Wine or intro videos:

- **Widget-independent campaign state & JSON save store
  (`apps/qt-shell/pure_native_campaign_state.{hpp,cpp}`):**
  - Maps all 36 installed Realm Viewer regions (`8` Celtic, `12` Greek, `16`
    Medieval) onto playable `PureNativeScenario` entries using installed realm
    CFGs via `mnm-scenario-script-loader`.
  - Tracks region unlocks, completion history, XP awards (base, difficulty, and
    first-clear bonuses), wizard stats, progressive summon roster unlocks, and
    talisman assignments with atomic `QSaveFile` JSON save/load/list/delete.
- **Campaign shell orchestrator & launcher integration
  (`apps/qt-shell/pure_native_campaign.{hpp,cpp}`,
  `apps/qt-shell/pure_native_campaign_entry.hpp`,
  `apps/qt-shell/pure_native_battle.{hpp,cpp}`,
  `apps/qt-shell/pure_native_battle_entry.hpp`, `apps/qt-shell/main.cpp`,
  `apps/qt-shell/CMakeLists.txt`, `tools/run-native-game.py`):**
  - Decouples `PureNativeCampaignWindow` from `command_session` headers via a
    thin `createEmbeddedPureNativeBattle` factory in
    `pure_native_battle_entry.hpp`, preserving `QT_NO_KEYWORDS` hygiene while
    reusing `mnm-main-menu` unchanged.
  - Exposes `mnm-qt-shell --native-campaign [--campaign-saves DIR]` and
    `./run-native.sh --pure-native-campaign [--campaign-saves DIR] [--no-battle-audio]`.
- **Verification (`Clang 22.1.8`, `-Wall -Wextra -Werror -pedantic`, Xvfb software OpenGL, zero Wine):**
  - `pure-native-campaign-test working/game-nocd`: passed end-to-end (36 region
    discovery, progression/unlocks, atomic save/load/delete, Main Menu → Realm
    Viewer → Grimoire/Spellbox → Region Entry → live `PureNativeBattleWindow`
    `EncounterScene` → Victory `BattleResultWidget` `+90 XP` + Region 2/Greek
    unlock → Character XP spend → Save/Reset/Load round-trip).
  - `pure-native-battle-test working/game-nocd`: passed all checks.
  - `mnm-qt-shell --native-campaign --battle-assets working/game-nocd --smoke-test`:
    exited `0` cleanly under Xvfb.
  - `tests/test-native-player-launcher.py`: `86/86` tests passed (`0.58 s`).
  - `./tools/original-manifest.sh verify`: verified `2,927` original files.
  - Scope boundary: native campaign shell progression and JSON campaign saves;
    original PE32 campaign state machine equivalence, S7b live in-battle script
    trigger execution, and `live_equivalence` / `live_replacement` remain
    unpromoted.

## S7 Original Campaign Save (`.sav`) Semantic Reader & Native Importer (`MNMCAMP` v6), 2026-12-15

Added a strict, read-only semantic decoder over version-20 No-CD original
campaign saves (`assets/save_world.hpp`, `assets/save_campaign.cpp`) and a
Qt-free native S7 campaign importer + `MNMCAMP` version-6 persistence layer
(`game/persistence/campaign.{hpp,cpp}`, `game/persistence/campaign_import.{hpp,cpp}`):

- **Original `.sav` semantic campaign reader (`assets/save_world.hpp`,
  `assets/save_campaign.cpp`, `assets/persistence_inspect_main.cpp`):**
  - Decodes statically verified `SavedWizard` prefix (`0x00..0x149`: `active`,
    `kind`, `secondary`, `name`, `maxMana` `+0x3c`, `maxHealth` `+0x40`,
    `controlLimit` `+0x44`, `magicResistance` `+0x48`, `intelligence` `+0x4c`,
    `combatModifier`/`difficultyModifier`, `experience` `+0x58`, 9 AI weights
    `+0x60..+0x80`, 25 inventory slots `+0x8c..+0xef`, 3 talisman counts
    `+0xf0..+0xf8`, `realmRank`/`realmStep`, `animationFile` `+0x104`),
    `startObjects` (`entries`), `unlockedSpells` (`list[0..listHeader[1]-1]`),
    and optional `grimoireKnowledge` (`extension[0..1239]`).
  - Decodes the `0x16c`-byte Spellbox controller (`3 + 63 + 25` DWORDs:
    Law/Neutral/Chaos talisman counts, equipped ingredient slots, and shelf
    ingredients), saved `difficulty` (`globals+0x14` / `0x689924`), and
    `RealmState` progression (`realmName`, `nextRealm`, `lastRegion`,
    `realmWizards`, `regionOwners`, and `activeBattleMapPath` when
    `worldMarker == 0x17`).
  - Enforces strict bounds and cross-block consistency (unique ingredients and
    spells, spellbox counts `<=` wizard talisman counts, every equipped/shelf
    ingredient owned by the player wizard, no dangling assignments beyond owned
    talisman counts, optional `mitems.cfg` recipe cross-check, grimoire level
    `<= 4`). Adds `sav-campaign` / `vas-campaign` modes to
    `mnm-persistence-inspect`.
- **Native S7 campaign importer & `MNMCAMP` v6 (`game/persistence/campaign.{hpp,cpp}`,
  `game/persistence/campaign_import.{hpp,cpp}`):**
  - Extends `CampaignState` with optional `CampaignSpellbookState` encoded in
    `MNMCAMP` version 6 (preserving versions 1–5 byte-for-byte when absent),
    storing per-alignment talisman counts and equipped slots, shelf and owned
    ingredients, special inventory items, unlocked spell IDs, resistance/intelligence,
    realm rank/step, `nextRealm`/`lastRegion`/player locations, and sparse
    Grimoire knowledge entries with strict validation on both encode and decode.
  - Adds `importOriginalCampaign` and `importOriginalCampaignCheckpoint` with
    explicit `ActiveBattleImportPolicy` (`refuse` default fail-closed,
    `stripActiveBattle`, or `recordMetadata` without restoring PE32 entities).
- **Headless verification (Clang 22.1.8, `-Wall -Wextra -Werror -pedantic`,
  `original/` 2,927/2,927 verified):**
  - `assets/` CTests (`6/6` Release + `3/3` ASan+UBSan): `save-campaign-loader`,
    `save-campaign-comparison` (independent Python packed `.sav` / unpacked
    `.vas` generator), `save-world-loader`, `save-world-comparison`,
    `persistence-loaders`, `persistence-codec-comparison`.
  - Real original `.sav` verification (Release + ASan+UBSan, with `mitems.cfg`
    recipe cross-check): `navigation.sav` (`Greek`, `Cornelius`, XP `208`,
    talismans `3/3/2`, `8` equipped + `2` shelf ingredients, `8` spells, `117`
    grimoire entries, active battle `Realms\Greek\Plains`),
    `forest-post-load-presentation.sav`, and `forest-combat-particles.sav`
    (`Celtic`, `Cornelius`, XP `0`, talismans `1/1/1`, `3` ingredients, `3`
    spells) all passed cleanly.
  - `game/` CTests (`5/5` Release + `5/5` ASan+UBSan): `native-campaign-import`
    (full S7 import, `MNMCAMP` v6 byte-by-byte truncation refusal, POSIX
    checkpoint roundtrip, active-battle policies, 40+ strict refusal controls),
    `native-campaign-persistence`, `native-campaign-persistence-process`,
    `native-campaign-session`, `native-campaign-graph`.
  - Scope boundary: read-only campaign import and native `MNMCAMP` v6
    persistence only; active PE32 battle entity restoration, original `.sav`
    writing, and `live_equivalence` / `live_replacement` remain unpromoted.

## Full 23-species creature roster, ranged/flight/undead combat, world objects & observation-point fog (Stage S5, `CMD1 v33`), 2026-12-15

Expanded the pure-native simulation roster from 9 ordinary ground species to all
23 installed combat creature species (`1..23`) and wired ranged execution,
flight/landing/fall damage, undead/non-physical immunities & species abilities,
interactive/destructible world objects & artifacts, and observation-point
fog-of-war in `CMD1` v33 (layered cleanly on top of Stage S6 `CMD1` v32):

- **All 23 species loader & flight ANI motion banks
  (`reconstruction/motion/creature_profile.{hpp,cpp}`,
  `apps/command-session/{native_wizard_state.{hpp,cpp},native_owner_planner.cpp,native_owner_group_planner.cpp,native_providers.{hpp,cpp}}`,
  `apps/native-encounter/{encounter.hpp,species.{hpp,cpp},realm_map.cpp,realm_battle.cpp,wizards.cpp,spell_catalog.cpp,main.cpp}`):**
  - Extended `creature_profile` to accept wingflap event `6` alongside footstep
    event `5` and extract flight movement sample banks (`0xb0`/`0xb1` ->
    `type_d8[24..47]`) for all 5 true flyers (`4` Griffin, `6` Phoenix, `12`
    Vampire, `15` Bat, `18` Dragon).
  - Widened `isOrdinaryCombatType`, `isSummonSpell`, `isSupportedSpecies`,
    `MNMSPC01`, `MNMMAP01`, and `MNMBAT01` (with `native-encounter run-battle ... all23`)
    to all 23 species (`1..23`) via shared `loadSpeciesProfile` and
    `applyLoadedSpeciesToActor`, parsing case-insensitive `CanFly`, `IsPhysical`,
    `IsUndead`, `FireRate`, `FireRange`, `MagicResist`, `BurnTime`, `BurnDamage`,
    `Weight`, `FlyingHeight`, `ArtifactUse`, and `LRC_Matrix` from installed
    `creature.cfg` / `HTH.cfg`.
  - Guarded missing high ANI sequence indices (e.g., `Eye` 296 seqs, `Wraith`
    299 seqs, `Black Dog` 301 seqs), raised `native_owner_planner` actor cap
    to `32` so all 23 species can be dynamically summoned in one battle, and
    preserved natural CFG `FireRange` across Stage S6 `Scythian Bow` expiration
    / `Disenchant`.
- **Ranged combat, general projectile pool & 3D LOS (`apps/native-encounter/{combat.cpp,wizards.cpp}`,
  `apps/command-session/{native_state.hpp,codec.cpp,native_providers.cpp}`):**
  - Wired `ranged_execution.cpp` (`rangedTactic`) into both ordered attacks and
    autonomous combat (`f.autonomy.rangedAttack`, `f.ranged.*`, `f.behavior.rangedOpponent`,
    `f.callbacks.rangedOpponent`, per-species `rangedRecovery`, and
    `f.callbacks.interactionHit`), covering all 9 ranged species across
    `SPELL_93..100` (Arrow, Stone, Spear, Quill, Hypnotic Gaze, Magic Arrow,
    Fire Attack, Bolt Lightning).
  - Added bounded `CMD1` v33 `NativeCreatureProjectile` pool (`projectiles`,
    max 64) stepping through recovered `EffectPlacementPool` +
    `transitionEffectCreatureCatalog` with 3D `hasClearProjectileShot` LOS and
    `0x4000` solid-cell muzzle/chain guards.
- **Flyers, 3D air occupancy, landing & fall damage (`apps/command-session/native_providers.cpp`,
  `apps/native-encounter/combat.cpp`):**
  - Wired remaining `SpecialFlightServices` (`facing`, `stun`, `regionAt`,
    `regionRoute`, `adjustedLanding`, `response`, `fallDamage`, `defended`) and
    `MovementBehaviorServices` (`landingHealth`, `setHealth`) for
    `tickAscendingAction` / `tickDescendingAction` and forced landings, preserving
    Bat (`15`) instant lethal fall and Dragon (`18`) airborne fire-breath gating.
- **Undead, non-physical magic-only immunity, resistances & species abilities (`apps/native-encounter/{combat.cpp,wizards.cpp}`):**
  - Added typed damage resolution (`physical`, `magic`, `fire`, `gaze`, `poison`,
    `fall`): non-physical (`8` Black Dog, `11` Skeleton, `22` Eye) mundane missile
    immunity, `MagicResist` mitigation, fire immunity (`6` Phoenix, `13` Wraith),
    undead poison/gaze/Cure immunity, Champion of Law (`20`) undead smite bonus,
    Vampire (`12`) melee life drain, Basilisk (`16`) living-only venom, Black Dog
    (`8`) death explosion (`f.death.explode`), Phoenix (`6`) fiery death burst
    (`f.death.specialRemoval`), and Wraith (`13`) permanent stealth vs Eye (`22`)
    true sight.
- **World objects, artifacts & observation-point fog-of-war (`apps/command-session/{native_state.hpp,codec.cpp,native_owner_visibility.{hpp,cpp},native_providers.cpp}`,
  `apps/native-encounter/combat.cpp`):**
  - Added `CMD1` v33 `NativeWorldObject` (`food`, `manaArtifact`, `talisman`,
    `chest`, `destructible`) linked into `ObjectActionWorld` (`c.actions.objects`)
    and `AutonomyServices` (`objects`, `objectReachable`, `useInventory`), honoring
    species `ArtifactUse` masks (`EAT`, `PICKUP`, `COLLECT`, `OPENCHEST`),
    monotonic wizard spell learning on talisman/chest use, and destructible crate
    damage -> loot drop.
  - Added `CMD1` v33 `NativeObservationPoint` fog-of-war sources in
    `updateNativeOwnerVisibility` and `nativeCellObservedByOwner` /
    `cellObservedByOwner` supporting permanent and timed observation points plus
    `trueSight` reveal beyond creature sight range.
- **Headless verification (Clang 22.1.8, zero Qt/OpenGL/Wine):**
  - `native-all-species-test` (Release + ASan/UBSan): `23/23` species decoded &
    dynamically summoned in one `MNMBAT01` battle; all `9/9` ranged species
    (`SPELL_93..100`) with mid-flight `CMD1` v33 cold checkpoint resume (`9`
    active projectiles observed); Griffin 3D ascent/air occupancy/mid-descent
    cold resume/landing/fall damage, Bat lethal fall, and Dragon airborne gate;
    magic-only immunity, fire immunity, undead Cure refusal, Vampire drain,
    Basilisk venom, Black Dog explosion, Phoenix burst, Wraith stealth vs Eye
    true sight; food/mana/talisman/chest/destructible-crate loot drop & Bat
    non-collector refusal; observation-point fog reveal, timed expiry, and
    `trueSight` vs stealth; determinism & `CMD1` v32/v33 negative controls
    (`1,285` ticks).
  - Combined-tree regression & ASan+UBSan checks (including Stage S6
    `native-wizard-spellbook-test`): `native-species-skirmish-test` (`9/9`,
    `4,017` ticks, `134` hits), `native-full-map-test` (`6/6` realms, `2,304`
    ticks), `native-realm-battle-test` (`6/6` battles, `1,536` ticks, `82` AI
    casts, `38` summons), `native-wizard-spellbook-test`, `native-encounter-test`
    (`3,072` ticks, unchanged digest `13775549735521413483`),
    `native-owner-skirmish-test` (`28,149` checks, unchanged digest
    `16472071058111086154`), `native-wizard-encounter-test` (`426,277` checks,
    unchanged digest `8970651110462864530`), all 5 `command-session` unit suites,
    `native-encounter run-battle ... all23` -> `resume`, downstream
    `mnm-qt-shell` / `mnm-battle-viewer` / `mnm-encounter-scene`, and
    `./tools/original-manifest.sh verify` (`2,927` files) all passed cleanly.
  - Scope boundary: pure-native headless simulation breadth across all 23
    species, world objects/artifacts, and observation-point fog; campaign
    progression/trigger runtime (Stage S7) and `live_equivalence` /
    `live_replacement` remain unpromoted.

## S7a: Headless scenario/trigger runner (`mnm-scenario-runner`) & real campaign script replay, 2026-12-15

Built a pure-C++17, Qt-free deterministic scenario/trigger runner on top of
`assets/scenario_script.hpp` and verified it against synthetic suites and a
real installed playthrough of Celtic `REGION1` (*The Forest of Pain*):

- **Scenario runner & diplomacy/area services (`game/simulation/scenario_runner.{hpp,cpp}`,
  `game/CMakeLists.txt` `mnm-scenario-runner`):**
  - `ScenarioAreaIndex`: normalizes 3D `.evt` trigger boxes, applies quarter-turn
    section rotations + region origins (`addEvtAsset`), and supports case-insensitive
    multi-box containment and centroid lookup.
  - `ScenarioDiplomacyState`: initializes army alliance matrices (`X`/`F`/`E`)
    from `RealmScenarioRegion::armies` and applies symmetric `DIPLOMACY` event
    mutations (`FirstArmy`/`SecondArmy`/`Hostile`, `FriendlyArmy`/`HostileArmy`).
  - `ScenarioRunner`: steps deterministic tick execution across all 9
    `ScenarioEventType`s, evaluating `Complete*`/`Incomplete*` (`AllComplete` /
    `AllIncomplete` AND/OR gates), `TimeElapsed`, `PrePause`/`PostPause`,
    `NumberOfActions` (`1`, finite `N`, `-1` repeating), difficulty bounds,
    spatial `TriggerLocation`, `Range`/`OutOfRange`, character status/health/mana/
    discovery/selection, artefact possession/location (including `PossessingArmy`),
    alignment, flags, tutorial predicates, and optional interactive dialogue
    acknowledgment (`acknowledgeDialogue`), emitting typed `ScenarioAction`s and
    accumulating flags, portals, and experience awards.
- **Verification (`Clang 22.1.8`, `-Wall -Wextra -Werror -pedantic`, zero Wine):**
  - `game/` CTests (`native-scenario-runner`, `native-campaign-session`,
    `native-campaign-graph`): `3/3` passed (`0.05 s`).
  - `assets/` CTests (`scenario-script-loader`, `scenario-script-replay`): `2/2`
    passed (`0.01 s`).
  - `scenario-script-replay-test working/game-nocd`: replayed real
    `Realms/Celtic/CelticScript1.CFG` + `Celtic.cfg` (`REGION1`) +
    `CFsec50..58.evt` across Normal (`difficulty=1`: opening Redcaps, double
    Fireball trap, Hermes intro chain `3→4→8`, Camulos deployment + repeating
    hold-PoP command, confrontation dialogue `9..14` + `10 XP`, death portal
    `EVENT_16`, exit dialogue `EVENT_17` + `40 XP` = `50 XP`) and Very Hard
    (`difficulty=3`: immediate `EVENT_25` Camulos + `PrePause=600` bridge
    collapse `18→19`).
  - `./tools/original-manifest.sh verify`: verified `2,927` original files.
  - Scope boundary: pure headless scenario evaluation emitting typed semantic
    actions; live `MNMBAT01` battle/scene wiring (S7b), PE32 script VM
    equivalence, and `live_equivalence` / `live_replacement` remain unpromoted.

## S7 prep: scenario script (`*Script*.CFG`), realm diplomacy & MPS/EVT trigger inventory, 2026-12-15

Added a pure-`assets/` native parser, cross-reference inspector, and verified
installed-corpus inventory preparing S7 mission/trigger execution without
touching combat, scene, or existing binary MPS/EVT loaders:

- **Scenario script & realm metadata library (`assets/scenario_script.{hpp,cpp}`,
  `mnm-scenario-script-loader`):**
  - Parses all 60 installed `Realms/*/*Script*.CFG` files (`4,055` `[EVENT_N]`
    sections across all 9 `EventType`s: `DIALOGUE`, `DEPLOYMENT`, `TRAP`,
    `NULL`, `COMMAND`, `DIPLOMACY`, `EXPERIENCE`, `PORTAL`, `FLAG`), preserving
    lossless `rawFields`, joining 527 multi-line `Speech`/`COMMENT`/`Comments`
    continuations, normalizing shipped key/enum typos with structured
    `ScenarioDiagnostic` records, and validating `Complete*`/`Incomplete*` event
    DAG references and `.evt` trigger-area cross-references.
  - Parses realm scenario/diplomacy metadata from `Celtic.cfg`, `Greek.cfg`,
    `Medieval.cfg`, and `Multiplayer.cfg` (`85` `[REGIONN]` entries, `203`
    `Army_N` alliance rows, water/wind/mana/deploy-offset fields, including
    leading `+` integers and `SptitePath`/`SpritPath` typos).
  - Adds read-only semantic classification (`classifyMpsPlacement`,
    `summarizeMpsAsset`) over decoded `MpsPlacement` records naming kind 6
    (`place_of_power`) and projecting species/artifact/chance/wander parameters.
- **CLI inspector, format spec & tests (`assets/scenario_script_inspect_main.cpp`,
  `research/formats/scenario-scripts-and-triggers.md`,
  `tests/scenario-script-loader-test.cpp`, `tests/test-scenario-inventory.py`):**
  - `ctest` (`scenario-script-loader`, `scenario-inventory-comparison`,
    `mps-loader`, `evt-loader`, `region-recipe-owned`): all passed (`Clang 22.1.8`,
    `-Wall -Wextra -Werror -pedantic`).
  - Full-corpus C++ and independent Python audits matched across all `683` `.mps`
    files (`9,464` placements, `3,301` Places of Power, `19` creature species
    IDs, `88` artifact IDs), `685` `.evt` files (`2,020` areas, `1,606` unique
    names), `60` `*Script*.CFG` files (`4,055` events, `0` unrecognized keys,
    `0` dependency issues, `2,612/2,624` `.evt` location refs resolved with all
    `12` shipped missing-area references cataloged), and `4` realm `.cfg` files
    (`85` regions, `203` armies, `0` malformed values).
  - `./tools/original-manifest.sh verify`: verified `2,927` original files.
  - Scope boundary: offline read-only parsing and installed corpus inventory;
    original PE32 script VM execution, runtime trigger evaluation, and
    `live_equivalence` / `live_replacement` remain unpromoted.

## Stage S6: Full wizard spellbook, talisman/mana economy & strategic AI task families (`CMD1 v32`), 2026-12-15

Expanded the headless native wizard engine beyond the initial 5-spell subset
(Cure, Blood Lust, Magic Sphere, Crocodile/Faun summons) and Task 0/6 planner
to cover the full `spells.cfg` / `mitems.cfg` / `chaos.cfg` spellbook,
interruptible cast windup, original mana economy, dual-brain strategic task
families (Kinds 8, 9, 11, 12, 13, 14), multi-unit source split/merge, and
full-spellbook wizard tactical AI:

- **Spellbook state, economy, expanded source pools & `CMD1 v32`
  (`apps/command-session/{native_wizard_state.{hpp,cpp},native_state.hpp,codec.cpp,native_owner_sources.{hpp,cpp},native_owner_planner.cpp,native_owner_group_planner.cpp}`):**
  - Added `NativeSpellMetadata`, `NativeIngredientRecipe` (21 ingredients ×
    3 alignments from `mitems.cfg`), `NativeWizardSpellbook` (talisman slots,
    ingredient counts, innate spells, alignment balance, control limit, MR/IT,
    personality weights), `NativePendingCast` (interruptible windup with
    save-during-cast persistence), `NativeManaEconomy` (`chaos.cfg [MANA_SYSTEM]`),
    `NativeMapItem`, `NativeStrategicOrder` / `NativeStrategicState`, and
    `NativeExtendedEffect`.
  - Bumped `CMD1` continuation wire format to `v32` with strict fail-closed
    validation and full backward compatibility for `v1..v31`.
  - Added `expandedPool` to `prepareNativeMixedAutomaticSources` (raising
    multi-unit army caps to `32` actors while preserving the pinned `<= 3`
    per-squad merge cap in `source_decision.cpp`) and handled Subversion-driven
    actor ownership transfers across source pools and planners.
- **Full spell catalog & combat lifecycle
  (`apps/native-encounter/{spell_catalog.{hpp,cpp},combat.cpp,wizards.cpp}`):**
  - Loaded `spells.cfg`, `chaos.cfg`, and `mitems.cfg` into `MNMBAT01` (opt-in
    flags bits 3–4, backward compatible with legacy `MNMBAT01` and
    `navigation.cpp`) and implemented targeted buffs (`74, 78, 82–85`, including
    Iron Skin mitigation, Scythian Bow ranged wiring, Invisibility with attack
    break, Ornithopter flight/protection), targeted debuffs (`44, 46, 50, 54,
    68, 80, 97`, including Subversion ownership transfer, Gorgon Stare freeze,
    Levitate drop damage), Teleport (`55`), Raise Dead (`52`) & Illusion (`86`
    finite lifespan), sacrifice/explosion (`60, 79, 90`), projectiles & AoE
    (`62, 71, 89, 93–99` on type3 `EffectPlacementPool`), lightning & multi-hop
    Chain Lightning trails (`72, 87, 100`), bombardment (`34, 88`), persistent
    hazards (`33, 35, 58, 65, 68, 75, 76, 77, 81`), totems (`69, 70, 91, 92`),
    terrain-modifying `Bury` (`38` via `editNativeTerrain` with safe
    post-move-assign reference re-acquisition), and `Disenchant` (`43`).
  - Wired original mana economy regeneration (`ManaRecoveryDelay` /
    `ManaRecovery`) and creature-death summon cost refund (`ManaGeneration%`),
    plus interruptible cast windup (interrupted by damage/stun/movement/target
    loss) and byte-exact save-during-cast resumption.
- **Strategic task families & wizard tactical AI
  (`apps/native-encounter/{strategic_ai.{hpp,cpp},encounter.hpp,realm_battle.cpp,main.cpp,CMakeLists.txt}`):**
  - Implemented remaining strategic task families (`Kind 8` occupy power point,
    `Kind 9` collect map items — mana shards, ingredients, talismans, food —
    `Kind 11` scout unseen regions, `Kind 12` retreat, `Kind 13` effect response
    for hazard evacuation and Totem of Life healing, `Kind 14` guard wizard),
    full-spellbook wizard tactical AI (`selectFullWizardTacticalPlan`), and
    `native-encounter run-spellbook-battle`.
- **Headless verification (Clang 22.1.8, zero Qt/OpenGL/Wine):**
  - `native-wizard-spellbook-test` (Release, `9.72 s`): full spell catalog
    (`spells=catalog_all`), talismans/ingredients (`talismans=ok`), cast windup
    interruption (`windup_interrupt=ok`), save-during-cast byte-exact resume
    (`save_during_cast=ok`), original mana death refund (`mana_refund=ok`),
    AI wizard multi-spell battle (`ai_casts=25`), multi-unit source split/merge
    (`merges=12, splits=7`), all strategic task families (`k8=25, k9=2, k11=2,
    k12=4, k13=5, k14=27`), and item collection (`items=9`).
  - ASan + UBSan: caught and fixed a `heap-use-after-free` across
    `editNativeTerrain` move-assignment in `advanceExtendedWizardEffects`;
    re-verified `native-wizard-spellbook-test` (`25.95 s`),
    `native-realm-battle-test` (`36.19 s`), `native-command-session-test`, and
    `native-creature-providers-test` with zero sanitizer errors.
  - Regression & downstream checks on combined tree with `master` `c1faa52bd`:
    Release CTest `10/10` (`native-installed-encounter`, `native-species-skirmish`,
    `native-full-map`, `native-realm-battle`, `native-wizard-spellbook`, and all
    5 `command-session` suites), `native-owner-skirmish-test` (`28,149` checks,
    `2,306` frames), `native-wizard-encounter-test` (`426,277` checks, `5,120`
    frames), CLI `native-encounter run-spellbook-battle` -> `resume`, and
    `apps/scene-session` (`mnm-encounter-scene`, `mnm-battle-viewer`,
    `native-encounter-viewer`, `encounter-scene-test`, `realm-battle-scene-test`)
    all passed cleanly.
  - Scope boundary: native headless simulation and opt-in Stage S6 policies;
    original-binary execution comparison for `GP.cast` / `AI.wizard-controller`,
    live Wine/X11 parity, visual/audio effect rendering, and `live_equivalence`
    / `live_replacement` remain unpromoted.
## Pure-native launcher realm/scenario picker & native battle audio cues, 2026-12-15

Wired full-realm `MNMBAT01` scenarios, an in-window realm/scenario picker, and
pure-native WAV battle audio directly into `mnm-qt-shell` (`PureNativeBattleWindow`)
and the `./run-native.sh` launcher (`tools/run-native-game.py`) without Wine or
intro videos:

- **Realm & scenario catalog (`apps/qt-shell/pure_native_scenarios.{hpp,cpp}`):**
  pure C++ discovery enumerating curated featured battles across Celtic, Greek,
  and Medieval realms (`CFsec01`, `CPsec01`, `CSsec00`, `GPsec01`, `MCsec00`,
  `MFsec01`), auto-discovered installed realm sections (`.map` + `.mps` +
  `Terrain.{spr,ttd}` + `terrain.ani`), and legacy 32×32 `CPsec01` modes, plus
  `parseBattleSpeciesCsv` validation.
- **Native battle audio adapter (`apps/qt-shell/pure_native_battle_audio.{hpp,cpp}`):**
  uses `mnm::audio::Device` + `mnm::audio::QtOutput` + `mnm::audio::loadWave` to
  load and mix real installed `Sounds/*.wav` cues (summon, Cure, Blood Lust,
  Magic Sphere, cast failure, order click, melee hit, creature/wizard death,
  mana recharge pulse, victory/defeat), with automatic `startSilent()` fallback
  on headless hosts and a mute toggle.
- **Shell & launcher integration (`apps/qt-shell/{pure_native_battle.{hpp,cpp},pure_native_battle_entry.hpp,main.cpp,CMakeLists.txt}`, `tools/run-native-game.py`):**
  - Added `scenarioSelector` (`Realm` picker) and `audioToggle` (`SFX On/Off`)
    to `PureNativeBattleWindow`, widened `PureNativeBattleWindow::choose(spell)`
    to all 9 ordinary ground summons via `isSummonSpell(spell)`, and added
    `--native-battle realm`, `--battle-realm <REALM/SECTION>`,
    `--battle-species <csv|all>`, and `--no-battle-audio` across `mnm-qt-shell`
    and `./run-native.sh`.
- **Verification (Clang 22.1.8, `xvfb-run` software OpenGL, zero Wine):**
  - `pure-native-battle-test` (`tests/pure-native-battle-test.cpp`): passed all
    checks (scenario discovery & lookup, `parseBattleSpeciesCsv` refusals,
    `PureNativeBattleAudio` WAV loading/mixing/transitions/mute, legacy
    `modeSelector` + `Summon Crocodile`, full-realm `CFsec01` launch, `Summon Hero`
    firing native summon WAV cue, live picker switch to `Greek/Plains/GPsec01`,
    and `SFX On/Off` mute toggle).
  - `mnm-qt-shell --native-battle realm --battle-realm Celtic/Forest/CFsec01 --smoke-test`:
    exited `0` cleanly under `xvfb-run`.
  - `tests/test-native-player-launcher.py`: `86/86` tests passed (`1.23 s`),
    including `--native-battle realm`, `--battle-realm`, `--battle-species`,
    `--no-battle-audio`, and Wine-option conflict refusals.
  - `./tools/original-manifest.sh verify`: verified `2,927` original files.
  - Scope boundary: native preview sound mappings and ordinary living physical
    ground melee species; original DirectSound sound-table parity, CD music
    integration inside `PureNativeBattleWindow`, flying/ranged/undead species,
    and `live_equivalence` / `live_replacement` remain unpromoted.

## Interactive full-realm `EncounterScene`, HUD & `BattleViewer` wiring (`--realm-battle`), 2026-12-15

Wired Slice 1–3 pure-native formats (`MNMBAT01`, `MNMMAP01`, `MNMSPC01`) into
`apps/scene-session` (`EncounterScene`, `EncounterHudAdapter`, `BattleViewer`,
and `native-encounter-viewer`) so any installed realm map and all 9 ordinary
ground species can be rendered, commanded, and played natively:

- **Dynamic multi-realm `EncounterScene` & `BattleStatus`
  (`apps/native-encounter/{encounter.hpp,realm_battle.cpp}`,
  `apps/scene-session/{encounter_scene.{hpp,cpp},encounter_hud_adapter.cpp}`):**
  - Added `encounter::newRealmBattle(install, request, seed)` and dynamic
    `realmSceneManifest(profile)` resolving installed `Realms/<realm>/Terrain.{spr,ttd}`,
    `terrain.ani`, wizard, effect, and loaded species `.spr`/`.ani` resources by
    profile animation index.
  - Extended `BattleStatus` with `enemyWizardSlot`, `realmLabel`,
    `summonSpells` (all learned ground species summon spells with CFG costs),
    and `realmPowerSites` (all `.mps` `kind == 6` power points); wired all
    three into `buildEncounterHudSnapshot` and `paintEncounterOverlays`.
  - Preserved legacy `MNMWIZ01` / `MNMROS01` / `MNMVAL01` / `MNMENC01` scene
    handling unchanged.
- **Interactive `--realm-battle` viewer
  (`apps/scene-session/{battle_viewer.{hpp,cpp},encounter_viewer.cpp,CMakeLists.txt}`):**
  - Added optional `RealmBattleRequest` support to `BattleViewer`, generalized
    `BattleViewer::choose(spell)` via `command_session::isSummonSpell(spell)`
    for all 9 ground summons, and added
    `native-encounter-viewer --realm-battle ASSET_ROOT REALM SECTION [SPECIES_CSV|all] [--seed N]`.
- **Verification (Clang 22.1.8, `xvfb-run` software OpenGL, zero Wine):**
  - `realm-battle-scene-test` (`3.83 s`): rendered non-blank `1120×640` frames,
    rotated camera, cast `9` dynamic multi-species summons (`Brownie`, `Centaur`,
    `Hero`, `Unicorn`, `Troll`, `Basilisk`, `Faun`), verified dynamic HUD spell
    slots & `48` `.mps` Places of Power, painted overlays, and verified
    save/reopen via `EncounterScene::open` across Celtic (`CFsec01`), Greek
    (`GPsec01`), and Medieval (`MCsec00`); opened & stepped `MNMMAP01`
    (`CSsec00`); verified `BattleViewer` initialization on both `MNMBAT01` and
    legacy `BattleMode::roster`.
  - Regression checks: `native-realm-battle-test` (`7.97 s`),
    `native-full-map-test` (`441 ms`, `100×100×23` at `51,200 ticks/sec`), and
    `./tools/original-manifest.sh verify` (`2,927` files) all passed.
  - Scope boundary: ordinary living physical ground melee species and native
    scene presentation; flying/ranged/undead species, wider spellbook, and
    `live_equivalence` / `live_replacement` remain unpromoted.

## Dynamic multi-species summon pool & full-realm wizard battles (`MNMBAT01`), 2026-12-15

Added dynamic multi-species summon pool allocation/recycling across all 9
installed ordinary living physical ground melee species, real `.mps`
power-point mana economy, and self-contained full-realm wizard battles
(`MNMBAT01`) running on resident `LiveSession`:

- **Dynamic summon pool & generation-safe slot recycling
  (`apps/command-session/native_wizard_state.{hpp,cpp}`,
  `apps/native-encounter/{encounter.hpp,species.{hpp,cpp},combat.cpp,wizards.cpp}`):**
  - Widened `isSummonSpell` to all 9 ordinary ground combatant species
    (`1, 2, 3, 5, 7, 16, 17, 19, 21`) and wizard pool validation cap from `16`
    to `32` actors, adding a transient profile-only `dynamicSummonPool` flag
    (preserving `CMD1` wire compatibility and strict legacy validation for
    `MNMWIZ01` / `MNMROS01` / `MNMVAL01`).
  - Added `resetCombatSlot` and dynamic species re-binding in `wizards.cpp`:
    any unreferenced dead pool slot can be recycled into any learned roster
    species (switching footprint/height/sight/stats/owner cleanly with
    generation increment, footprint-aware `summonPoint` placement before
    mutation, fail-closed `runtime()` profile cross-checks on checkpoint
    restore, and zero mana/state mutation on pool exhaustion).
- **Full-realm wizard battles & real `.mps` power-point mana sites
  (`apps/native-encounter/{realm_battle.{hpp,cpp},profile.cpp,navigation.cpp,main.cpp,CMakeLists.txt}`):**
  - Added self-contained `MNMBAT01` input pack bundling realm `.map`/`.ttd`/`.mps`,
    `creature.cfg`, `HTH.cfg`, `spells.cfg`, `effectani.cfg`, `Wizards/Greek41.wzd`,
    `Creatures/Greek Male.ani`, `AI/Brain.dat`, `Sprites/EFFECTS*.ani`, and
    roster species `.ani`s for installation-free cold resume.
  - Added `realmPowerSites(c, profile)` reading real `.mps` `kind == 6` power
    points for uncontested/contested mana generation (replacing hardcoded
    `CPsec01` coordinates in realm battles), multi-species AI wizard summon
    selection, and `native-encounter run-battle`.
- **Headless verification (Clang 22.1.8, zero Qt/OpenGL/Wine):**
  - `native-realm-battle-test` (Release, `10.1 s`): dynamic pool exhaustion +
    zero mana mutation, `Brownie (1×3)` death -> recycled as `Centaur (2×4)`
    in the same slot (`generation = 2`) with stale-handle rejection, Blood Lust,
    cold resume, and fail-closed tampered-slot rejection; all `9/9` ordinary
    ground species summoned in one battle; real `.mps` power-point mana regen
    on `CFsec01` (`powerPointsOnly = true`); `6/6` full-realm AI-vs-AI wizard
    battles (`CFsec01`, `CPsec01`, `CSsec00`, `GPsec01`, `MCsec00`, `MFsec01`,
    `1,536` ticks, `80` AI casts, `38` AI summons, `54` hits, byte-for-byte
    cold resume); `5` negative controls.
  - ASan + UBSan: `native-realm-battle-test`, `native-full-map-test`,
    `native-command-session-test`, and `native-creature-providers-test` all
    passed cleanly.
  - Regression & downstream checks: `native-full-map-test`,
    `native-species-skirmish-test`, `native-encounter-test`,
    `native-owner-skirmish-test` (`28,149` checks), `native-wizard-encounter-test`
    (`426,277` checks), all 5 `command-session` unit suites,
    `native-encounter run-battle` -> `resume`, and `apps/scene-session`
    (`mnm-encounter-scene`, `mnm-battle-viewer`, `native-encounter-viewer`,
    `348/348`) all passed.
  - Scope boundary: ordinary living physical ground melee species and headless
    native sessions; flying/ranged/undead species, wider spellbook effects,
    `EncounterScene` `LiveSession` / `MNMBAT01` viewer wiring, and
    `live_equivalence` / `live_replacement` remain unpromoted.

## Full installed map + MPS loader & resident `LiveSession` hot-path removal, 2026-12-15

Removed the `32×32` `CPsec01` crop lock, added full installed multi-realm `.map` +
`.mps` loading (`MNMMAP01`), and eliminated per-tick `CMD1` encode/decode and
O(W×H×Z) per-query geometry refresh on the native simulation hot path:

- **O(1) cell-epoch geometry sync & resident `LiveSession`
  (`apps/command-session/{native_state.hpp,native_geometry.{hpp,cpp},native_regional_graph.cpp,runtime.{hpp,cpp},codec.cpp}`):**
  - Added transient `NativeProviderState::cellEpoch` and `NativeCreatureGeometry::sync()`
    / `syncCell(idx)` so `view()` / `snapshot()` avoid rescanning all `W×H×Z`
    cells when occupancy/terrain has not changed, while `reserve()` and
    `editNativeTerrain()` keep geometry synchronized incrementally.
  - Added `command_session::LiveSession` holding resident `Continuation` and
    bound `Hooks` across ticks, with in-place transactional command rollback
    (preserving `continuation()` address stability) and on-demand `CMD1`
    `exportState()` producing byte-identical `game::State` snapshots to
    `CreatureRuleSession`.
  - Raised `CMD1` cell vector limits from `65,536` to `524,288` cells
    (`128×128×32`) and encoded continuation payload limit from `1 MiB` to
    `16 MiB` to serialize full `100×100×23..25` worlds.
- **Full-map navigation projection & cross-realm `.map`/`.mps` loader
  (`apps/world-scene/map_navigation.{hpp,cpp}`,
  `apps/native-encounter/{realm_map.{hpp,cpp},encounter.hpp,profile.cpp,combat.cpp,navigation.cpp,main.cpp,CMakeLists.txt}`):**
  - Added `scene::projectFullMapNavigation` (up to `256×256×32` / `524,288`
    cells, preserving `projectMapNavigation` unchanged for bounded crop callers).
  - Added portable `MNMMAP01` input pack (`loadRealmMapSkirmishInputs` /
    `decodeRealmMapSkirmishInputs`), `.mps` wizard/creature/artifact/power-point
    parsing, connected walkable-component placement around MPS anchors, optional
    world-scale tiling, `encounter::createLive(...)`, and `native-encounter run-map`.
- **Headless verification (Clang 22.1.8, zero Qt/OpenGL/Wine):**
  - `native-full-map-test` (Release): `6/6` installed realms across Celtic, Greek,
    and Medieval (`CFsec01` `40×40×19`, `CPsec01` `40×40×23`, `CSsec00`
    `40×40×23`, `GPsec01` `40×40×24`, `MCsec00` `40×40×15`, `MFsec01` `20×20×25`,
    `128` MPS anchors, `2,304` ticks, `65` hits, byte-for-byte cold resume on
    every realm); `LiveSession` vs `CreatureRuleSession` byte-for-byte identical
    on full `40×40×23` `CPsec01` with `14.8×` speedup (`395 ms` → `26 ms`);
    `100×100×23` (`230,000`-cell) 8-actor world benchmark ran `256` ticks in
    `18 ms` (`14,222 ticks/sec`) with `5,489 KiB` cold checkpoint round-trip.
  - ASan + UBSan: `native-full-map-test`, `native-species-skirmish-test`,
    `native-command-session-test`, and `native-creature-providers-test` all
    passed cleanly.
  - Regression checks: `native-species-skirmish-test` (`9/9` species),
    `native-encounter-test`, `native-owner-skirmish-test` (`28,149` checks),
    `native-wizard-encounter-test` (`426,277` checks), all 5 `command-session`
    unit suites, `native-encounter run-map` → `resume`, and `apps/scene-session`
    (`mnm-encounter-scene`, `mnm-battle-viewer`, `native-encounter-viewer`,
    `347/347`) all passed.
  - Scope boundary: ordinary living physical ground melee species and headless
    native sessions; dynamic actor pools, flying/ranged/undead species, full
    wizard spellbook, and `live_equivalence` / `live_replacement` remain unpromoted.

## Data-driven ordinary ground species roster & headless multi-species test rig, 2026-12-15

Added a data-driven ordinary ground species loader (`apps/native-encounter/species.{hpp,cpp}`,
portable `MNMSPC01` input format) and fast headless multi-species test rig
(`tests/native-species-skirmish-test.cpp`, `native-encounter run-species`) without
rendering or Wine:

- **Species loader & catalog (`apps/native-encounter/species.{hpp,cpp}`,
  `apps/native-encounter/encounter.hpp`, `apps/command-session/native_wizard_state.hpp`):**
  loads all 9 installed ordinary living physical ground melee species (`1` Brownie,
  `2` Centaur, `3` Elf, `5` Hero, `7` Unicorn, `16` Basilisk, `17` Crocodile,
  `19` Faun, `21` Troll) directly from installed `CFG/Encrypted/creature.cfg`,
  `CFG/Encrypted/HTH.cfg`, and `Creatures/*.ani` (covering `1×3`, `1×4`, `2×2`,
  `2×3`, and `2×4` footprints and swimming modes `1` and `3`), failing closed on
  flyers, ranged, undead/non-physical, and malformed inputs.
- **Generalized encounter combat & navigation (`apps/native-encounter/{profile,combat,navigation,main}.cpp`):**
  routed `MNMSPC01` through `decodeInputs`, per-actor `maximumHealth` / `HTH_Matrix` /
  `Stun_Matrix` melee lookup, footprint-aware stand placement, regional navigation /
  owner visibility config loading, and `native-encounter run-species` + `resume`.
- **Headless verification (Clang 22.1.8, zero Qt/OpenGL/Wine):**
  - `native-species-skirmish-test` (Release): `9/9` species across `6` matchups
    (mixed footprints + 3v3 with regional navigation/owner visibility + ordered
    attacks on timid species + cold installation-free checkpoint resume +
    determinism + `21` negative controls), `3,915` ticks, `96` hits, `6` deaths,
    `17` stuns, `5` knockbacks (`491 ticks/sec`).
  - `native-species-skirmish-test` (ASan + UBSan): clean pass (`288 ticks/sec`).
  - Regression checks: `native-installed-encounter`, `native-owner-skirmish-test`
    (`28,149` checks), `native-wizard-encounter-test` (`426,277` checks), all 5
    `command-session` unit suites, `native-encounter run-species` → `resume`, and
    `apps/scene-session` (`mnm-encounter-scene`, `mnm-battle-viewer`,
    `native-encounter-viewer`, `345/345`) all passed.
  - Scope boundary: ordinary physical ground melee species on bounded `CPsec01`
    crops only; flyers, ranged/undead species, full-map `.mps` loading, dynamic
    actor pools, and `live_equivalence` / `live_replacement` remain unpromoted.

Earlier entries (2026-10 through 2026-12-13) live in
[archive-2026-10-to-12.md](archive-2026-10-to-12.md).
