# Top-Down PE32 Matrix: `combat.cpp` Provider Callbacks & 104-Spell Dispatch Table

- **Binary under inspection:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
- **Encrypted CFG sources:** `CFG/Encrypted/spells.cfg`, `CFG/Encrypted/creature.cfg`, `CFG/Encrypted/mitems.cfg`
- **Audited code:** `apps/native-encounter/combat.cpp`, `apps/command-session/native_providers.cpp`, `apps/native-encounter/spell_catalog.hpp`, `apps/native-encounter/spell_catalog.cpp`
- **Machine-checked verifier:** [`tools/verify-pe32-provider-spell-matrix.py`](../../tools/verify-pe32-provider-spell-matrix.py) and [`tests/test-pe32-provider-spell-matrix.py`](../../tests/test-pe32-provider-spell-matrix.py)
- **Scope & evidence status:** **Static PE32 disassembly, CFG cross-check, and native headless unit/integration tests.** This document does **not** claim live Wine/Win32 runtime observation (`live_equivalence`) or `live_replacement`.

---

## 1. `apps/native-encounter/combat.cpp` Provider Callback Audit (All 29 Previously `noop`/`no` Entries)

Every previously `noop`, `no`, or placeholder lambda in `Combat::services()` (`apps/native-encounter/combat.cpp`) is mapped below to its exact `Chaos.exe` caller and callee VA and classified as **Implemented**, **Implemented (alt phase)**, **Intentionally omitted (with proof)**, or **Gap**.

| # | `NativeConsequences` Field | Caller VA (`Chaos.exe`) | Exact Target VA (`Chaos.exe`) | Classification | Proof / Implementation Notes |
| --- | --- | --- | --- | --- | --- |
| 1 | `execution.movementRenewal` | `0x0050fc2e` (`orderMove`), `0x0050aea6` (`orderTarget`) | `0x00516fd0` (`Creature::HasAdjacentHostileForRenewal`) | **Implemented** | Wired to `Combat::hasAdjacentHostileForRenewal`: returns `false` if `block723 != 0` or Levitating (`status819 != 0`), else scans active living visible hostiles within `NativeCreatureGeometry::reach` (`0x0050bd60`) to set `routeRenewal` + 10-tick disengage cooldown. |
| 2 | `execution.adjustDuplicate` | `0x00523eef` (`appendOrder`) | `0x00514630` (`Creature::AdjustDuplicateFlightAltitude`) | **Implemented** | Wired to `Combat::adjustDuplicateFlightAltitude`: probes vertical `z` up then down for a legal non-solid layer on duplicate flying waypoints. |
| 3 | `execution.duplicateMove` | `0x00523f40` (`appendOrder`) | `0x00517e80` (`Creature::ResolveSpiralDuplicateCell`) | **Implemented** | Wired to `Combat::resolveSpiralDuplicateCell`: scatters duplicate flying waypoints over the exact 16-entry `0x005e5408`/`0x005e53cc` spiral checking `legal` (`0x00414940`) and `line` (`0x00517db0` -> `0x004f4ba0`), deriving deterministic progression from persisted `orders.back().destination`. |
| 4 | `callbacks.notifyHit` | `0x0050e860` (`tickMeleeAction`) | `0x0049d310` (`EffectManager::SpawnMeleeOverlayHitVfx`) | **Intentionally omitted** | Pure VFX allocation (`0x0049cdb0` -> `0x00493f20(0x28, spell=0x35)`) at target fine center; zero simulation/HP/status mutation. |
| 5 | `callbacks.updateOrders` | `0x0050fd42`, `0x0050f6c5`, `0x00510c2b` | `0x005120c0` (`Creature::RefreshMoveMarkerVfx`) | **Intentionally omitted** | Pure local-player destination beacon VFX (`+0x6e8`) gated on `owner == g_localPlayer (0x644520)`; zero simulation state change. |
| 6 | `execution.deliverQueue` | `0x00523e2f`, `0x00523f97`, `0x0052409f` | `0x00512220` (`Creature::RefreshQueuedOrderMarkersVfx`) | **Intentionally omitted** | Pure local-player queued kind-2 waypoint marker VFX (`+0x8f9`, gated on `0x644520`); documented in `reconstruction/creature-ai/order_markers.hpp`. |
| 7 | `motion.response` | `0x00510c70` (`tickMotionAction`) | `0x00517580` (`Creature::CheckMotionOpponentResponse`) | **Implemented** | Unconditionally overridden in `apps/command-session/native_providers.cpp` (`NativeContext::bodyProviders`) with `model::motionOpponentResponse`. |
| 8 | `motion.visualFacing` | `0x005109ea..0x00510a43` (`tickMotionAction`, behavior 14) | `0x005109ea` (`0x00464ca0`/`0x00464cb0`/`0x00494a50`/`0x00464e20`) | **Intentionally omitted** | Pure secondary overlay/Scythian Bow/auxiliary ANI facing sync; simulation `direction` and `animationFacing` are already updated before callback. |
| 9 | `segment.precheck` | `0x00510ebf` (`initializeMotionSegment`) | `0x00516ee0` (`Creature::HasCachedMotionOpponent`) | **Implemented** | Unconditionally overridden in `native_providers.cpp` (`NativeContext::begin`) with `model::cachedMotionOpponent`. |
| 10 | `segment.immediate` | `0x00510ed2` (`initializeMotionSegment`) | `0x00516d60` (`Creature::AttackCachedOpponent`) | **Implemented** | Unconditionally overridden in `native_providers.cpp` (`NativeContext::begin`) with `model::attackCachedOpponent`. |
| 11 | `segment.fallback` | `0x0051120e` (`initializeMotionSegment`) | `0x00514360` (`Creature::CheckDisplacementWait`) | **Implemented** | Unconditionally overridden in `native_providers.cpp` (`NativeContext::begin`) with `model::displacementWait`. |
| 12 | `segment.visualFacing` | `0x00510f94..0x00510fe5` (`initializeMotionSegment`) | `0x00510f94` (`0x00464ca0`/`0x00464cb0`/`0x00494a50`/`0x00464e20`) | **Intentionally omitted** | Pure secondary sprite/bow/auxiliary ANI facing sync on segment setup; logical `direction` and `animationFacing` are already set. |
| 13 | `completion.environment` | `0x005125d1` (`completeMotionSegment`) | `0x0051a8f0` -> `0x00468470` (`Creature::TriggerTileWorldObject`) | **Implemented (alt phase)** | World-object pickup/activation (food, mana, artifacts, chests, Power Points) runs every tick in `Combat::advancePostCreatureSystems() -> advanceWorldObjects()`. |
| 14 | `completion.animation` | `0x005125d8` (`completeMotionSegment`) | `0x0050f850` -> `0x004f35d0` (`Creature::CheckAdjacentDoorsAndKeys`) | **Implemented (alt phase)** | Adjacent unlocked/locked door opening and Door Key (`51`) / Hand of Glory (`16`) key unlock runs in `CampaignMissionSession::step() -> DoorGateSystem::step()`. |
| 15 | `completion.terrain` | `0x005125df` (`completeMotionSegment`) | `0x0051aa30` (`Creature::CheckStepTileFireAndCrush`) + `0x004eb820` | **Implemented** | Wired to `Combat::checkStepTileFireAndCrush`: stepping onto active `SPELL_58` Fire tile ignites non-fire-immune creatures (`status744 = burnTime`, `status748 = SPELL_58.Data1`), and stepping onto a crushable terrain tile (`+0xc8` at `unknown_b1[0x17..0x1a] != -1`, probing `z-1` when `classification_94 == 16`) executes `0x004eb820` to morph `cell.kind`/`cell.flags` and sync geometry caches. |
| 16 | `movement.fallback` | `0x005101d8` (`movementBehavior`) | `0x0050ed80` (`Creature::TryAdjacentHazardOrObstacleInteract`) | **Implemented** | Wired to `Combat::tryAdjacentObstacleFallback`: enforces `0x0050ef94` species exclusion `{0, 22, 24, 25, 26}`, checks adjacent destination for `(flags & 0x30) == 0x20`, destructible world object, or active Gooey Blob (`SPELL_33` / `EffectType 0x1a`), orients toward destination, and pauses (`action 15`, `routePhase 1`, `cooldown 10`) if blob `remainingTicks <= 10` or issues interact strike (`action 18`). |
| 17 | `movement.clearOverlay` | `0x00510236` (`movementBehavior`, Ornithopter land) | `0x00464c80` (`AniController::Reset` on `+0x7d5`) | **Implemented** | Bound in `native_providers.cpp` (`NativeContext::body`, matching `complete()`'s `stopOverlay`) to reset `channel(actor, true)`. |
| 18 | `movement.invalidate` | `0x0051042d` (type 27) & `0x005103df` (post-land) | `0x0051f5e0` & `0x0051aa30` (`0x004eb820`) | **Implemented** | Dual VA: clears `animation889`/`animation8bd` for type-27 completion (`0x0051f5e0`), and runs `Combat::checkStepTileFireAndCrush` post-landing (`0x0051aa30` + `0x004eb820`). |
| 19 | `movement.settle` | `0x005103d1` (`movementBehavior`, post-land) | `0x0051a8f0` -> `0x00468470` | **Implemented (alt phase)** | Post-landing world-object trigger handled by `advanceWorldObjects()`. |
| 20 | `movement.refresh` | `0x005103d8` (`movementBehavior`, post-land) | `0x0050f850` -> `0x004f35d0` | **Implemented (alt phase)** | Post-landing adjacent door/key unlock handled by `DoorGateSystem`. |
| 21 | `maintenance.repairAnimation` | `0x00509e59..0x00509eb3` (`maintainCreature`) | `0x00509e59` (`0x00464b30`/`0x00464c10`/`0x00464d70`) | **Intentionally omitted** | Raw ANI frame-pointer bounds guard; `NoCdAnimationController` in `native_providers.cpp` enforces valid sequence bounds on every tick. |
| 22 | `maintenance.refresh` | `0x0050a0dc` (`maintainCreature`) | `0x00508040` (`Creature::UpdateAiPerceivedWizardMana`) | **Intentionally omitted** | Updates Chaos.exe legacy AI perceived-mana estimator array `+0xe2b[other]`; native wizard AI reads economy state directly (see `wizards.cpp`). |
| 23 | `maintenance.repairStatus` | `0x0050a34c` (`maintainCreature`, `status780 > 0`) | `0x00514040` (`Creature::PulseLureAura`) + `0x00515270` | **Implemented** | Wired to `Combat::pulseLureAura`: distinguishes authentic `SPELL_50` Lure (`statusEffect == 50`, persisted in `CMD1` and cleared on expiry/Disenchant/death) from Terror/Fear/Lorelei/Hypnotic Gaze, pulsing `SPELL_50.SpellStrength (8)` vs target intelligence over sight/LOS (`0x00515270`) to call `orderTarget` (`0x0050ad10`) and latch `block784 = 1`. |
| 24 | `maintenance.repairFlight` | `0x0050a607` (`maintainCreature`, `flight809 <= 0`) | `0x0051ef60` (`Creature::ForceOrnithopterLanding`) | **Implemented** | Wired to `Combat::forceOrnithopterLanding`: latches `landingKind = pos.z`, clears `flag104`, sets `block71c`, and descends to legal ground or transitions to behavior `16`. |
| 25 | `maintenance.activate` | `0x0050a1ca` (`maintainCreature`, `lifespan <= 30`) | `0x0049d070` (`EffectManager::SpawnLifespanExpireVfx`) | **Intentionally omitted** | Pure vanish VFX slot allocation (`0x0049cdb0`); `marker750 = 1` latch is already set in `maintenance.cpp`. |
| 26 | `maintenance.diagnostic` | `0x00509ee0` (`maintainCreature`, `0x6e1f30 != 0`) | `0x00485b10` (`DebugLog::WriteRandomSeedTrace`) | **Intentionally omitted** | Developer debug log file writer (`creature.cpp` line `0x1007`), disabled in retail play. |
| 27 | `maintenance.removeFromWorld` | `0x0050a20b` (lifespan 0) & `0x0050a631` (flight expire) | `0x0051f5e0` & `0x0049d400` | **Implemented / Omitted** | Clears `animation889`/`animation8bd` (`0x0051f5e0`); Win32 wizard-defeat HUD/VFX (`0x004da720`/`0x0049d640`) and Ornithopter smoke VFX (`0x0049d400`) are pure presentation. |
| 28 | `death.releaseReference` | `0x0050d7f6` (`deathBehavior`, `corpseB == 4`) | `0x0052af60` (`CreatureManager::UnregisterCorpseListAndFlag`) | **Implemented** | Wired to `Combat::unregisterCorpse`: removes decayed corpse from `EncounterSessionAux::corpses` so stale corpses cannot be re-raised. |
| 29 | `death.releaseUpkeep` | `0x0050d695..0x0050d6f8` (`deathBehavior`, `gateFC != 0`) | `0x0050d695` -> `0x00416d80` | **Implemented** | Wired to `Combat::releaseUpkeepContribution`: credits owner movement/upkeep contribution (`manaPerPulse / manaGenDelay`) when grouped owner-planner event inputs are active. |

**Provider Matrix Summary (29 audited entries — 0 remaining gameplay gaps):**
- **Implemented directly or via `native_providers.cpp`:** 15 (`movementRenewal`, `adjustDuplicate`, `duplicateMove`, `motion.response`, `segment.precheck`, `segment.immediate`, `segment.fallback`, `completion.terrain` fire + crush morph, `movement.fallback`, `movement.clearOverlay`, `movement.invalidate`, `maintenance.repairStatus`, `maintenance.repairFlight`, `death.releaseReference`, `death.releaseUpkeep`)
- **Implemented in alternate simulation phase:** 4 (`completion.environment`, `completion.animation`, `movement.settle`, `movement.refresh`)
- **Intentionally omitted with static PE32 proof:** 10 (`notifyHit`, `updateOrders`, `deliverQueue`, `motion.visualFacing`, `segment.visualFacing`, `maintenance.repairAnimation`, `maintenance.refresh`, `maintenance.activate`, `maintenance.diagnostic`, `maintenance.removeFromWorld` VFX/HUD parts)
- **Remaining tracked gaps:** 0

---

## 2. Complete 104-Spell Dispatch Matrix (`SPELL_0..SPELL_103`)

In `apps/native-encounter/spell_catalog.cpp`, all `if (spell == N)` and `switch (spell)` chains (including the duplicate Gooey Blob warmup block formerly copied into `case totem:`) are replaced by:
- A 104-entry static descriptor table `pe32SpellDescriptorTable()` (`Pe32SpellDescriptor[104]`) mapping every `SPELL_0..SPELL_103` to its exact `Chaos.exe 0x0048b0f0` handler VA (`0x0048ea2c`/`0x0048ead0`, 41 unique handler VAs) and `Pe32SpellHandlerKind`.
- Eight function-pointer dispatch tables keyed by `Pe32SpellHandlerKind`:
  1. `missingTargetRefundTable()`
  2. `targetedApplyTable()`
  3. `persistentZonePulseTable()`
  4. `totemPulseTable()`
  5. `terrainEditTable()`
  6. `bombardmentTriggerTable()`
  7. `lightningTickTable()`
  8. `specialSummonSelectTable()`
- Runtime parameters (`Damage`, `Duration`, `SpellStrength`, `Data1`, `Radius`, `LOFType`, `ManaCost`, `Speed`, `Range`, `DoMRCheck`, `DoITCheck`, `DoBRCheck`, `Alignment`, `BalanceAmount`) pulled directly from `SPELLS.CFG` (`loadProfileSpellCfg` + `loadSpellCatalogMetadata`), creature stats (`BurnTime`, `BurnDamage`, `MagicResist`, `Intelligence`, `Bravery`, `CanFly`) from `CREATURE.CFG`, and ingredient recipes (`Item_0..Item_20`) from `MITEMS.CFG`.

| Spell ID(s) | `SPELLS.CFG` Name(s) | `0x0048b0f0` VA | `Pe32SpellHandlerKind` | Primary CFG Sources | Status |
| --- | --- | --- | --- | --- | --- |
| `0, 24..26` | Noname / Unused summon slots | `0x0048b4ee` | `summon` | `SPELLS.CFG` | **Intentionally omitted** (unused/wizard-sentinel summon slots; rejected by `isOrdinaryCombatType`) |
| `1..23` | Brownie .. Champ of Chaos (23 creatures) | `0x0048b4ee` | `summon` | `SPELLS.CFG`, `CREATURE.CFG`, `MITEMS.CFG` | **Implemented** (via `wizards.cpp` summon THROWCAST + `species.cpp`) |
| `27..32, 36, 37, 39, 40, 45, 47..49, 51, 53, 56, 57, 59, 61, 63, 64, 66, 67` | Unused / `36` Unsummon delay (24 slots) | `0x0048ea10` | `unusedNoop` | `SPELLS.CFG` | **Intentionally omitted** (`0x0048ea10` is the no-op default exit in `Chaos.exe`) |
| `33` | Gooey Blob | `0x0048d92f` | `gooeyBlob` | `SPELLS.CFG` (`Damage=4`, `Dur=440`, `Data1=18`, `LOF=6`) | **Implemented** (`persistentZonePulseTable`; duplicate `case totem:` block removed) |
| `34` | Meteor Shower | `0x0048e014` | `meteorShower` | `SPELLS.CFG` (`Dmg=80`, `Dur=250`, `Str=15`, `Rad=SMALL`) | **Implemented** (`bombardmentTriggerTable` -> `pe32ShouldSpawnMeteor`) |
| `35` | Tangle Vine | `0x0048e49b` | `tangleVine` | `SPELLS.CFG` (`Dmg=5`, `Dur=1200`, `Data1=5`, `LOF=6`) | **Implemented** (`persistentZonePulseTable` + `spawnTangleSeedTrap`) |
| `38` | Bury | `0x0048d198` | `bury` | `SPELLS.CFG` (`Dmg=35`, `Dur=3`, `Str=0`, `DoMR=T`, `LOF=6`), `CREATURE.CFG` (`MR`, `Height`) | **Implemented** (`terrainEditTable` -> `applyBuryTerrainEdit` + `pe32EvaluateBuryTarget`) |
| `41` | Cure | `0x0048b532` | `cure` | `SPELLS.CFG` (`Str=100`, `Mana=10`) | **Implemented** (recovered Cure effect in `wizards.cpp` + `launchScriptedTrapSpell`) |
| `42` | Blood Lust | `0x0048c3f3` | `bloodLust` | `SPELLS.CFG` (`Dur=600`, `Str=10`, `Mana=20`) | **Implemented** (recovered Blood Lust effect in `wizards.cpp` + `launchScriptedTrapSpell`) |
| `43` | Disenchant | `0x0048b8c6` | `disenchant` | `SPELLS.CFG` (`Str=11`, `Dur=25`, `DoMR=T`, `LOF=6`), `CREATURE.CFG` (`MR`) | **Implemented** (`terrainEditTable` -> `applyDisenchant` + `pe32DisenchantStripsTarget`) |
| `44` | Earthbind | `0x0048b722` | `earthbind` | `SPELLS.CFG` (`Dmg=50`, `Dur=12000`, `Str=60`, `DoMR=T`, `LOF=7`), `CREATURE.CFG` (`MR`) | **Implemented** (`targetedApplyTable` -> `pe32EarthbindDurationFrames`) |
| `46` | Gorgon Stare | `0x0048c49a` | `gorgonStare` | `SPELLS.CFG` (`Str=50`, `Data1=30`, `DoMR=T`, `LOF=7`), `CREATURE.CFG` (`MR`) | **Implemented** (`targetedApplyTable`; pulls `Data1=30` straight from `SPELLS.CFG`) |
| `50` | Lure | `0x0048d033` | `lure` | `SPELLS.CFG` (`Mana=25`, `Dur=200`, `Str=8`, `LOF=6`) | **Implemented** (`targetedApplyTable` + `Combat::pulseLureAura` `0x00514040`/`0x00515270`) |
| `52` | Raise Dead | `0x0048c67f` | `raiseDead` | `SPELLS.CFG` (`Mana=25`, `Data1=75`, `LOF=6`), `CREATURE.CFG` (species `11/14/13`) | **Implemented** (`specialSummonSelectTable` -> `pe32RollRaiseDeadSpecies` + corpse registry) |
| `54` | Subversion | `0x0048be83` | `subversion` | `SPELLS.CFG` (`Str=8`, `DoMR=T`, `LOF=7`), `CREATURE.CFG` (`MR`) | **Implemented** (`targetedApplyTable` -> `pe32EvaluateSubversionCast`) |
| `55` | Teleport | `0x0048ea10` (cast `0x0057b710`) | `teleport` | `SPELLS.CFG` (`Mana=50`, `Range`) | **Implemented** (`performTeleport` + `adjustTeleportDestination`) |
| `58` | Fire | `0x0048db4c` | `fireTile` | `SPELLS.CFG` (`Dmg=10`, `Data1=10`, `Rad=MED`, `LOF=6`), `CREATURE.CFG` (`BurnDamage`, `BurnTime`) | **Implemented** (`persistentZonePulseTable` + `Combat::stepOnFireTile`) |
| `60` | Unsummon | `0x0048c4b1` | `unsummon` | `SPELLS.CFG` (species `ManaCost`, `SPELL_86.ManaCost`, `LOF=30`) | **Implemented** (`targetedApplyTable` -> `pe32UnsummonManaRefundFp8`) |
| `62, 89` | Super Fireball (lobbed / straight) | `0x0048b306` | `superFireball` | `SPELLS.CFG` (`Dmg=100/75`, `Dur=10/25`, `Spd=28`), `CREATURE.CFG` (`BurnTime`) | **Implemented** (`areaProjectile` with `isFireDamage`, `ignitesTarget`, `isSplashProjectile`) |
| `65` | Pestilence | `0x0048d85b` | `pestilence` | `SPELLS.CFG` (`Dmg=10`, `Dur=6`, `Str=15`, `LOF=6`), `CREATURE.CFG` (`ImmuneSystem`, `Intelligence`) | **Implemented** (`persistentZonePulseTable` + `StepPe32PestilenceTick`) |
| `68` | Sloth | `0x0048e986` | `sloth` | `SPELLS.CFG` (`Dur=500`, `Str=300`, `LOF=6`) | **Implemented** (`persistentZonePulseTable` + `targetedApplyTable` fallback) |
| `69` | Totem of Life | `0x0048d85b` (`0x004912d0`) | `totemOfLife` | `SPELLS.CFG` (`Dmg=12`, `Dur=7`, `LOF=6`) | **Implemented** (`totemPulseTable`) |
| `70` | Guardian | `0x0048d85b` (`0x00490ed0`) | `guardian` | `SPELLS.CFG` (`Dmg=24`, `Dur=7`, `LOF=6`) | **Implemented** (`totemPulseTable`) |
| `71` | Fireball | `0x0048b191` | `fireball` | `SPELLS.CFG` (`Dmg=20`, `Spd=28`, `Mana=6`) | **Implemented** (`areaProjectile` direct fire damage without infinite DOT) |
| `72` | Lightning | `0x0048dc89` | `lightning` | `SPELLS.CFG` (`Dmg=90`, `Dur=1`), `CREATURE.CFG` (`BurnTime`) | **Implemented** (`lightningTickTable`: 6-tick descent + `SPELL_58` Fire morph on non-water) |
| `73` | Magic Sphere | `0x0048ea10` (cast `0x0057b710`) | `magicSphere` | `SPELLS.CFG` (`Dmg=20`, `Dur=100`, `Spd=20`) | **Implemented** (recovered type-3 bouncing projectile in `wizards.cpp`) |
| `74` | Iron Skin | `0x0048d767` | `ironSkin` | `SPELLS.CFG` (`Dur=800`, `Str=66`) | **Implemented** (`targetedApplyTable` + `combat.cpp` 66% damage absorb) |
| `75` | Tornado | `0x0048e8f3` | `tornado` | `SPELLS.CFG` (`Dur=200`, `Str=5`, `Data1=10`, `LOF=6`) | **Implemented** (`persistentZonePulseTable` -> `pe32TornadoPhaseForElapsed`) |
| `76` | Terror | `0x0048e5ff` | `terror` | `SPELLS.CFG` (`Dur=12`, `Str=25`, `DoBR=T`, `LOF=6`), `CREATURE.CFG` (`Bravery`) | **Implemented** (`persistentZonePulseTable` -> `pe32EvaluateTerrorResist`) |
| `77` | Magic Mist | `0x0048d679` | `magicMist` | `SPELLS.CFG` (`Dmg=40`, `Dur=600`, `Data1=100`, `LOF=6`) | **Implemented** (`persistentZonePulseTable`) |
| `78` | Scythian Bow | `0x0048e3e9` | `scythianBow` | `SPELLS.CFG` (`Mana=35`, `Dmg=9`, `Range`, `LOF=30`) | **Implemented** (`targetedApplyTable` + `missingTargetRefundTable` + `combat.cpp` `SPELL_98` firing) |
| `79` | Lucifers Farewell | `0x0048e2f3` | `lucifersFarewell` | `SPELLS.CFG` (`Mana=10`, `Dmg=50`, `Dur=1`, `Data1=2`) | **Implemented** (`targetedApplyTable` + `missingTargetRefundTable` + death AoE blast) |
| `80` | Levitate | `0x0048bcd6` | `levitate` | `SPELLS.CFG` (`Mana=12`, `Dur=700`, `Str=60`, `Data1=3`) | **Implemented** (`targetedApplyTable` + `missingTargetRefundTable`) |
| `81` | Judgement | `0x0048d49e` | `judgement` | `SPELLS.CFG` (`Dmg=75` as resist num, `Dur=10`, `DoMR=T`, `LOF=6`), `CREATURE.CFG` (`MR`) | **Implemented** (`persistentZonePulseTable` -> `pe32EvaluateJudgementTarget`) |
| `82` | Haste | `0x0048c5ea` | `haste` | `SPELLS.CFG` (`Dur=700`, `Mana=15`) | **Implemented** (`targetedApplyTable`) |
| `83` | Excalibur | `0x0048e25f` | `excalibur` | `SPELLS.CFG` (`Mana=35`, `Dmg=15`, `Dur=200`, `LOF=30`) | **Implemented** (`targetedApplyTable` + `missingTargetRefundTable`) |
| `84` | Ornithopter | `0x0048e37d` | `ornithopter` | `SPELLS.CFG` (`Mana=30`, `Dur=900`, `Data1=400`, `LOF=30`), `CREATURE.CFG` (`CanFly`) | **Implemented** (`targetedApplyTable` + `missingTargetRefundTable` + `repairFlight` landing) |
| `85` | Invisibility | `0x0048b697` | `invisibility` | `SPELLS.CFG` (`Dur=600`, `LOF=30`) | **Implemented** (`targetedApplyTable` -> `pe32CanApplyInvisibility`) |
| `86` | Illusion | `0x0048cba9` | `illusion` | `SPELLS.CFG` (`Mana=12`, `Str=70`, `LOF=7`), `CREATURE.CFG` (cloned species) | **Implemented** (`specialSummonSelectTable` + STRAIGHTCAST `7` delivery) |
| `87` | Chain Lightning | `0x0048dd6f` | `chainLightning` | `SPELLS.CFG` (`Dmg=70`, `Str=10`, `Mana=45`) | **Implemented** (`lightningTickTable` -> `executeChainLightning`) |
| `88` | Storm Lightning | `0x0048dde1` | `stormLightning` | `SPELLS.CFG` (`Dmg=90`, `Dur=560`, `Str=7`, `Rad=MED`) | **Implemented** (`bombardmentTriggerTable` -> `pe32StormLightningStrikesFromPrng`) |
| `90` | Creature Explode | `0x0048ea10` (cast `0x0057b710`) | `creatureExplode` | `SPELLS.CFG` (`Mana=10`, `Dmg`/`Rad`) | **Implemented** (`targetedApplyTable` + `wizards.cpp` direct sacrifice path) |
| `91` | Totem of Fear | `0x0048d85b` (`0x004908a0`) | `totemOfFear` | `SPELLS.CFG` (`Dur=6`, `Str=11`, `DoBR=T`, `Rad=MED`, `LOF=6`), `CREATURE.CFG` (`Bravery`) | **Implemented** (`totemPulseTable` -> `pe32EvaluateTerrorResist`) |
| `92` | Lorelei | `0x0048d85b` (`0x004908a0`) | `lorelei` | `SPELLS.CFG` (`Dur=6`, `Str=11`, `DoIT=T`, `Rad=MED`, `LOF=6`) | **Implemented** (`totemPulseTable`) |
| `93..96` | Arrow / Stone / Spear / Quill | `0x0048b38d` | `creatureMissile` | `SPELLS.CFG` (`Dmg=6/4/8/7`, `Spd`), `CREATURE.CFG` (`RangedSpell`, `LRC`) | **Implemented** (`combat.cpp` creature ranged missile + `areaProjectile`) |
| `97, 101` | Hypnotic Gaze (`97`) / Unused (`101`) | `0x0048e5ca` | `hypnoticGaze` | `SPELLS.CFG` (`Dur=30/2400`, `Str=20/0`, `Data1=0/60`) | **Implemented** (`targetedApplyTable`; `101` excluded from playable spellbook) |
| `98` | Magic Arrow | `0x0048b449` | `magicArrow` | `SPELLS.CFG` (`Dmg=10`, `Spd=28`) | **Implemented** (`areaProjectile` + Scythian Bow firing in `combat.cpp`) |
| `99` | Fire Attack | `0x0048b1f0` | `fireAttack` | `SPELLS.CFG` (`Dmg=20`, `Spd=28`), `CREATURE.CFG` (`BurnTime`) | **Implemented** (`areaProjectile` with `isFireDamage` + `ignitesTarget`) |
| `100` | Bolt Lightning | `0x0048ea10` (cast `0x0057b710`) | `boltLightning` | `SPELLS.CFG` (`Dmg=20`) | **Implemented** (`lightningTickTable` -> `tickBoltLightningEffect`) |
| `102` | Unused (projectile/debuff tail) | `0x0048b3ee` | `unusedSpell102` | `SPELLS.CFG` (`Dmg=20`) | **Implemented (static handler)** (`targetedApplyTable` -> `pe32ResolveSpell102`; excluded from playable spellbook) |
| `103` | Unused (beyond 103-byte `0x0048ead0` table) | `0x00000000` | `unusedNoop` | `SPELLS.CFG` | **Intentionally omitted** (index `103` is outside `0x0048b0f0`'s `0..102` switch range) |
