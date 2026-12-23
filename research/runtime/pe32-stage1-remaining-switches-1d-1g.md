# Stage-1 Remaining Hardware Switch-Table Audit (Slices 1D–1G)

Static disassembly audit of all remaining core gameplay, audio, and regional
navigation hardware switch tables in No-CD `Chaos.exe` (`40209ca7`, `.text < 0x5974d0`),
completing Stage 1 after Slices 1A (`EffectType 0..88`), 1B (`EVT Script VM`),
and 1C (`AI Task vtables / 0x0040b420 / Category 3`).

## 1. Whole-Image Remaining Switch Partition (110 Switches)

Across the 110 hardware switches outside Slices 1A–1C:
- **80 switches** are either already covered by existing PE32 verifiers/native
  ports (`53` switches: `0x004822a0` music/CD, `0x00468470`/`0x00468b10`/`0x00469329`
  artifact object dispatch, `0x0048b0f0` spell dispatch, `0x00492b40`/`0x00493270`
  effect handlers, `0x005097b0`/`0x0050a930`/`0x0050d580`/`0x0050ed80`/`0x005104b0`/
  `0x00510e80`/`0x00519ae0`/`0x0051c510`/`0x005244f0`/`0x0052a9f0` creature/movement,
  `0x005708e0`/`0x00570e80`/`0x00571180` sound dispatch, etc.) or legacy Win32/UI/
  CFG-loader/DirectDraw/camera-rotation boilerplate (`27` switches: `0x0046c0a6..0x0046e558`
  `battle.cpp` `WM_KEYDOWN`/`WM_CHAR` hotkey handler, `0x004ad702`/`0x004b9c40`/
  `0x004cd155`/`0x004ce1a0`/`0x004d0b20`/`0x00557bf9` legacy screen widgets,
  `0x0058b393` Win32 multimon, `0x005822e2` DirectDraw pixel masks,
  `0x004e9fd6`/`0x00502b20`/`0x0057a550` CFG loaders, `0x004f7d00..0x004fd965` &
  `0x005715b0` 4-way camera orientation projection/panning).
- **30 genuine gameplay/audio/navigation switches** across Slices 1D–1G were
  audited arm-by-arm against `game/`, `audio/`, `apps/`, and `reconstruction/`.

## 2. Slice 1D (Creature Action / Order / Combat FSM — 13 Switches)

| VA (Site / Table) | Selector | Role | Verdict |
|---|---|---|---|
| `0x00505b40` (`0x505b46`) | voice `0..3` | Wizard voice → species `{0, 24, 25, 26}` | Matched (`pe32WizardVoiceToSpecies`) |
| `0x00505b80` (`0x505b8e`) | species `0..26` | Wizard species → voice `0..3` | Matched (`pe32WizardSpeciesToVoice`) |
| `0x00506d30` (`0x506f55`) | species `0..26` | `Creature::Release` wizard-slot & sprite-bank teardown | Matched (`actor_visual_lifecycle.hpp`) |
| `0x0050da50` (`0x50da5e`) | action `1..25` | `Creature::GetActionHandler` member fn table | Matched (`execution.cpp`) |
| `0x0050db60` (`0x50dbd5`) | action `1..25` | `Creature::StartAction` state/anim/handler setup | Matched (`action_execution.cpp`) |
| `0x0050e7a0` (`0x50e94d`) | species `3..21` | Action 10 melee event-4 SFX (`3->419, 5->279, 8->1, 14->125, 19->252, 21->198`) | Matched in `action_callbacks.cpp`; live cue routing deferred |
| `0x005170e0` (`0x51727d`) | species `3..21` | Action 20 alternate melee event-4 SFX (same without species `8`) | Matched in `action_callbacks.cpp`; live cue routing deferred |
| `0x0050f090` (`0x50f284`) | action `1..19` (`base=1`) | Shared idle/taunt/eat/death action event-3 (`1,6,16->54,17->192,19`) & event-6 (`515`) | Matched in `action_callbacks.cpp`; live cue routing deferred |
| `0x00516800` (`0x5168c5`) | species `0..26` | `Creature::IdleGesture` taunt (11% gate `<=10`, excludes `{0,15,17,22,24..26}`, `4*taunt + (prng%50) > -1`) | **Fixed** in `pe32_gameplay_rules.{hpp,cpp}` |
| `0x0051d7b0` (`0x51d8a0`) | obj kind `0..19` | `Creature::ChooseInteractionObject` (`{0..4,6}` food, `19` wizard mana, `0x517db0` line reach) | **Fixed** `objectReachable` line check in `apps/native-encounter/combat.cpp` |
| `0x0051e890` (`0x51e8e3`) | event `5..14` (`base=5`) | `Creature::OnPositionOrEffectEvent` (`5/14` illusion, `8` unpetrify, `9` relocate) | Matched (`alias_target_services.hpp`) |
| `0x00523860` (`0x523a94`) | `+0xbdf` `0..3` | `Creature::ChooseRoamRegion` (ground/water/air/submerged) | Matched (`strategy.cpp`, `combat_services_helpers.cpp`) |
| `0x005318e0` (`0x5318fa`) | ASCII `'E'..'W'` (`base=0x45`) | Toroidal region-grid step wrap (`'E','N','S','W'`) | Matched (`terrain_constraints.cpp`, `terrain_solver.cpp`) |

## 3. Slice 1E & 1G (Cast Admission, Totem Warmup/Placement, Spell/AI — 12 Switches)

| VA (Site / Table) | Selector | Role | Verdict |
|---|---|---|---|
| `0x00465000` (`0x46501a`) | opcode `0..6` | `AnimationPlayer::ScanInitial` | Matched (`reconstruction/animation/no_cd.cpp`) |
| `0x0057b710` (`0x57bde5`) | spell `0..102` | `CastManager::AdmitCast` (17 arms) | Matched in `reconstruction/casting/admission.cpp`; live encounter LOF/arc/101/102 gaps documented |
| `0x0057c730` (`0x57caca`) | raycast `1..5` | `CastManager::CheckCastAdmissible` (LOF 0/1/2 + target masks) | Matched in `spell_stand_search.hpp`; live encounter wiring deferred |
| `0x00489200` (`0x489277`) | spell `0..102` | `Effect::SelectAnimationOrdinal` (30 arms) | Matched (`effect_animation_selection.cpp`) |
| `0x0048fdd0` (`0x48fe9b`) | spell `0x41..0x5c` | `Effect::TickTotemWarmup` (tile bases `0x14d..0x167`, heights `6`/`7`, sound `0x2d7`, Fire/Blob cancel, disruption abort) | **Fixed** pure-native helper in `pe32_spell_handlers.{hpp,cpp}` + exact pillar heights wired in `setTotemColumnBlocked` |
| `0x004906f0` (`0x490787`) | spell `0x41..0x5c` | `Effect::ValidateTotemPlacement` (headroom `6`/`7`/`8`, `[0x14d..0x16e]` stack `-1`, creature/z=0 guards) | **Fixed** pure-native helper in `pe32_spell_handlers.{hpp,cpp}` |
| `0x0049a600` (`0x49a61a`) | ET `20..80` | `Effect::IsCutByRoofPlane` (2D cutaway visibility) | VFX/UI only (`world_cell_producer.hpp`) |
| `0x0040eed0` (`0x40eefa`) | task kind `6..14` | `AiIsTaskKindEnabled` (`[wizard+0x936..+0x956] != 0`) | **Fixed** Kind 13 `ctx.pFood > 0` gate in `evaluateTotemOfLife` (`strategic_ai_candidates.cpp`) |
| `0x00421f70` (`0x42201a`) | phase `0..5` | `OwnerBrain::PlanGeneralQueue` | Matched (`owner_campaign_general_queue.cpp`) |
| `0x00440b01` (`0x440b01`) | goal `1..5` | `CampaignInteractionTask::Next` | Matched in `owner_campaign_interaction.cpp`; live goal-5 `ET 0x3e` deferred |
| `0x00443a06` (`0x443a06`) | phase `0..6` | `Task17_GooeyBlob::Next` | Matched in `owner_campaign_entangling.cpp`; live A* approach deferred |
| `0x00460a47` (`0x460a47`) | spell `34..88` | `Task56_Lorelei::Prepare` follow-up set `{34, 58, 62, 75, 88}` | Matched (`owner_campaign_summon_effects.cpp`, `pe32_spell_ai_scoring.cpp`) |

## 4. Slice 1F (Species Taunt/Death SFX & Regional-Nav Edges — 5 Switches)

| VA (Site / Table) | Selector | Role | Verdict |
|---|---|---|---|
| `0x00570a90` (`0x570abc`) | species `1..23` (`base=1`) | `SoundManager::PlayCreatureTauntSound` (14 single SFX incl. Wraith `13->350`, Champion of Chaos `23->{391,398}`, silent `{3,5,11,12,15,16,17,22}`) | **Fixed** in `audio/sound_catalog.{hpp,cpp}` (`pe32SpeciesTauntSoundIds`) + tested in `audio-sound-catalog-test.cpp` |
| `0x00570bd0` (`0x570bfa`/`0x570c10`) | species `0..26` + `+0x95e` `0..4` | `SoundManager::PlayCreatureDeathSound` | Matched in `audio/sound_catalog.cpp` (`pe32SpeciesDeathSoundId`); live Qt audio wizard voice-stage wiring deferred |
| `0x0053fa30` (`0x53fa60`) | rot `0..3` | `RegionGraph::IsOnSectionInnerBoundary` | Matched (`regional_startup_graph.cpp`) |
| `0x00542580` (`0x542604`) | rot `0..3` | `RegionGraph::MapRegionLocalToWorldCoords` (0 callers / dead inverse) | Dead code; 4-way rotation matched (`region_stitch.cpp`) |
| `0x005426f0` (`0x54279c`) | rot `0..3` | `RegionGraph::MapWorldToRegionLocalCoords` (1 debug HUD caller `0x46dc89`) | Debug HUD only (`PF.pe32-octile-heuristic-and-region-coords-250b`) |

## 5. Dispatch-Table Closure (Final Remaining Gameplay Table in `register.json`)

- **`creature-autonomous-substates` (`0x0051c5d4`):** All 10 entries (`1..9` +
  `default` -> `0x0051c5d2`) are mapped to `AI.autonomous-behaviors` with paired
  comparison proof (`NS26.autonomy-original/native`); verified `complete: true` on `master` alongside
  `AI.regional-maintenance-{cache,allowance,success}-categories` were closed
  under `AI.pe32-slice1c-ai-audit`).

## 6. Scope Boundary

All findings and implementations in this document reflect static PE32
disassembly recovery and pure-native unit/encounter verification only. Live
original-vs-native equivalence and live replacement remain separate unpromoted
milestones.
