#include "encounter_scene.hpp"
#include "../../game/simulation/pe32_spell_effects.hpp"
#include "../native-encounter/encounter_combat_api.hpp"
#include "../native-encounter/encounter_cues.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace mnm::scene {

std::uint32_t EncounterScene::nextPe32ParticleRand() {
  pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
  return (pe32ParticleRng_ >> 16) & 0x7fffu;
}

int EncounterScene::nextPe32ParticleRandSigned(int span) {
  if (span <= 0)
    return 0;
  return int(nextPe32ParticleRand() % static_cast<std::uint32_t>(span * 2 + 1)) - span;
}

void EncounterScene::spawnPe32BloodBurst(
    const command_session::model::AutonomousCreature &creature, int baseCount) {
  if (!pe32Particles_ || pe32VfxConfig_.bloodLevel <= 0 || baseCount <= 0)
    return;
  const int count = std::clamp((baseCount * pe32VfxConfig_.bloodLevel + 50) / 100, 1, 12);
  const render::Pe32SubTilePos origin{
      creature.finePosition.x,
      creature.finePosition.y,
      std::max(4, creature.finePosition.z + 8)};
  for (int k = 0; k < count; ++k) {
    const int vx = nextPe32ParticleRandSigned(4);
    const int vy = nextPe32ParticleRandSigned(4);
    const int vz = 2 + int(nextPe32ParticleRand() % 5u);
    if (pe32Particles_->spawnBloodOrGore(origin, vx, vy, vz, creature.ai.slot + k))
      ++totalPe32ParticlesSpawned_;
  }
}

void EncounterScene::spawnPe32CastBurst(
    const command_session::model::AutonomousCreature &caster, int count,
    std::uint32_t colorTag) {
  if (!pe32Particles_ || count <= 0)
    return;
  const render::Pe32SubTilePos origin{
      caster.finePosition.x,
      caster.finePosition.y,
      std::max(8, caster.finePosition.z + 12)};
  const int speed = std::max(1, pe32VfxConfig_.castSpeed);
  for (int k = 0; k < count; ++k) {
    const int vx = nextPe32ParticleRandSigned(speed);
    const int vy = nextPe32ParticleRandSigned(speed);
    const int vz = 1 + int(nextPe32ParticleRand() % 4u);
    if (pe32Particles_->spawnSpellCastParticle(origin, vx, vy, vz, 64, colorTag))
      ++totalPe32ParticlesSpawned_;
  }
}

void EncounterScene::advanceActivePrintFx(const command_session::Continuation &state,
                                          std::uint32_t dt) {
  if (!bindings_.enableStatusPrintFx) {
    activePrintFx_.clear();
    return;
  }
  for (auto it = activePrintFx_.begin(); it != activePrintFx_.end();) {
    const unsigned slot = it->first.slot;
    const bool stillAlive =
        slot < state.world.creatures.size() &&
        slot < state.generations.size() &&
        state.generations[slot] == it->first.generation &&
        state.world.creatures[slot].ai.active &&
        state.world.creatures[slot].ai.health > 0;
    if (!stillAlive) {
      it = activePrintFx_.erase(it);
      continue;
    }
    if (dt > 0u)
      render::advancePrintFx(it->second, printFxCatalog_, dt);
    const bool expiredFlash =
        it->second.programId == static_cast<std::uint32_t>(render::PrintFxId::flash) &&
        it->second.totalTicks >= 5u;
    if (it->second.finished || expiredFlash) {
      // Exact Chaos.exe 0x0051e8ef (Creature::OnEffectCallback events 5 / 14):
      // when summon PrintFX completes on a local-owner illusion (block7c != 0),
      // transition into PRINTFX_7 (illusionNormal) or PRINTFX_12 (illusionWraith).
      const auto progId = it->second.programId;
      const auto &cr = state.world.creatures[slot];
      const int localOwner =
          (state.world.localOwner >= 0 && state.world.localOwner < 8) ? state.world.localOwner : 0;
      if ((progId == static_cast<std::uint32_t>(render::PrintFxId::summon) ||
           progId == static_cast<std::uint32_t>(render::PrintFxId::summonWraith)) &&
          cr.block7c != 0u && cr.ai.owner == localOwner) {
        it->second = render::startPrintFx(
            cr.ai.type == 13u ? render::PrintFxId::illusionWraith
                              : render::PrintFxId::illusionNormal);
        ++it;
      } else {
        it = activePrintFx_.erase(it);
      }
    } else {
      ++it;
    }
  }
}

void EncounterScene::syncArtifactPickupVisuals(const command_session::Continuation &state,
                                               std::uint32_t dt) {
  // Exact Chaos.exe 0x004685dc -> 0x00543ee0(obj, 0x25): when a Mana Sprite (object 19)
  // is collected, it plays [ANI_37] (EFFECTS1 seq 11, SpritePrinter = TRANSPARENT) in
  // place at the Mana Sprite's tile rather than floating an inventory-pickup icon.
  {
    const auto &dims0 = state.world.dimensions;
    const int maxFx0 = std::max(0, dims0.x * 32 - 1);
    const int maxFy0 = std::max(0, dims0.y * 32 - 1);
    const int maxFz0 = std::max(0, dims0.z * 16 - 1);
    std::map<unsigned, game::Point> currentManaSprites;
    for (const auto &obj : state.native.worldObjects) {
      if (obj.active && obj.objectType == 19u) {
        currentManaSprites.emplace(
            obj.id, game::Point{obj.position.x, obj.position.y, obj.position.z});
      }
    }
    if (manaSpritesSeeded_ && 37u < effectAniRecipes_.size() &&
        !effectAniRecipes_[37u].records.empty()) {
      for (const auto &[objId, cell] : trackedManaSprites_) {
        if (currentManaSprites.find(objId) != currentManaSprites.end())
          continue;
        ActiveTransientEffect eff;
        eff.slotId = nextTransientEffectSlot_++;
        eff.generation = 1u;
        eff.effectType = 19u; // [FXA_19] Mana Sprite collect dissipate (LightSourceDiameter = 0)
        eff.aniOrdinal = 37u; // [ANI_37] Mana Sprite collect animation
        eff.cell = cell;
        eff.fine = {
            std::clamp(cell.x * 32 + 16, 0, maxFx0),
            std::clamp(cell.y * 32 + 16, 0, maxFy0),
            std::clamp(cell.z * 16 + 8, 0, maxFz0)};
        eff.ageTicks = 0u;
        eff.maxTicks = 28u;
        eff.emitLight = false;
        eff.lightColor = render::Rgb8{140, 220, 255};
        eff.controller.emplace(effectAniRecipes_[37u].records);
        eff.controller->start(false);
        (void)eff.controller->tick();
        transientEffects_.push_back(std::move(eff));
      }
    }
    trackedManaSprites_ = std::move(currentManaSprites);
    manaSpritesSeeded_ = true;
  }

  // Sync authentic Chaos.exe artifact pickup / eat / teleport-to-wizard visual controllers
  // (Effects6 Data1 pickup seq, Effects6 171+foodId eat seq, Effects5 seq 3 teleport sparkle).
  const auto activePickups = encounter::activeArtifactPickups(state);
  const auto &dims = state.world.dimensions;
  const int maxFx = std::max(0, dims.x * 32 - 1);
  const int maxFy = std::max(0, dims.y * 32 - 1);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  std::set<std::uint64_t> liveIds;
  for (const auto &pk : activePickups) {
    liveIds.insert(pk.id);
    const unsigned followSlot =
        (pk.phase == encounter::ArtifactPickupPhase::teleportIn ||
         pk.phase == encounter::ArtifactPickupPhase::descendingOnWizard)
            ? pk.wizardSlot
            : pk.carrierSlot;
    if (followSlot >= state.world.creatures.size())
      continue;
    const auto &actor = state.world.creatures[followSlot];
    if (!actor.ai.active || actor.ai.health == 0u)
      continue;
    const int fx = std::clamp(actor.finePosition.x + int(actor.aimXY), 0, maxFx);
    const int fy = std::clamp(actor.finePosition.y + int(actor.aimXY), 0, maxFy);
    const int fz = std::clamp(actor.finePosition.z + 16, 0, maxFz);
    const game::Point fine{fx, fy, fz};

    auto it = activePickupVisuals_.find(pk.id);
    if (it == activePickupVisuals_.end()) {
      ActiveArtifactPickupVisual pv;
      pv.slotId = nextPickupVisualSlot_++;
      pv.generation = 1u;
      pv.kind = pk.kind;
      pv.phase = pk.phase;
      pv.objectType = pk.objectType;
      pv.followedSlot = followSlot;
      pv.fine = fine;
      pv.prevFine = fine;
      const LoadedEffectAniRecipe *rec = nullptr;
      if (pk.kind == encounter::ArtifactPickupKind::eatFood) {
        if (auto fit = foodEatRecipes_.find(pk.objectType); fit != foodEatRecipes_.end())
          rec = &fit->second;
      }
      if (!rec) {
        if (auto oit = objectPickupRecipes_.find(pk.objectType); oit != objectPickupRecipes_.end())
          rec = &oit->second;
      }
      if (rec && !rec->records.empty()) {
        pv.controller.emplace(rec->records);
        pv.controller->start(false);
        (void)pv.controller->tick();
      }
      activePickupVisuals_.emplace(pk.id, std::move(pv));
    } else {
      auto &pv = it->second;
      const bool switchedActor = (pv.followedSlot != followSlot);
      pv.prevFine = switchedActor ? fine : pv.fine;
      pv.fine = fine;
      pv.followedSlot = followSlot;
      pv.phase = pk.phase;

      const bool inTeleportFlash =
          (pk.phase == encounter::ArtifactPickupPhase::teleportOut ||
           pk.phase == encounter::ArtifactPickupPhase::teleportIn);
      if (inTeleportFlash) {
        if (!pv.teleportController && artifactTeleportRecipe_ &&
            !artifactTeleportRecipe_->records.empty()) {
          pv.teleportController.emplace(artifactTeleportRecipe_->records);
          pv.teleportController->start(false);
          (void)pv.teleportController->tick();
        } else if (pv.teleportController && dt > 0u) {
          for (std::uint32_t s = 0u; s < dt; ++s)
            (void)pv.teleportController->tick();
        }
        if (pe32Particles_ && dt > 0u) {
          const render::Pe32SubTilePos origin{fx, fy, std::min(maxFz, fz + 24)};
          for (int k = 0; k < 2; ++k) {
            if (pe32Particles_->spawnSpellCastParticle(
                    origin, nextPe32ParticleRandSigned(3), nextPe32ParticleRandSigned(3),
                    1 + int(nextPe32ParticleRand() % 3u), 32, 0u)) {
              ++totalPe32ParticlesSpawned_;
            }
          }
        }
      } else {
        pv.teleportController.reset();
        if (pk.phase == encounter::ArtifactPickupPhase::descendingOnWizard &&
            !pv.resumedDescending && pv.controller) {
          // Mirror Chaos.exe 0x00498df2: set breakFlag (0x180) = 1 so Effects6.ani
          // exits its (4, -1) wait loop and descends over the wizard's head!
          auto st = pv.controller->state();
          st.forward.breakFlag = 1u;
          pv.controller->restore(st);
          pv.resumedDescending = true;
        }
        if (pv.controller && dt > 0u) {
          for (std::uint32_t s = 0u; s < dt; ++s) {
            const std::int32_t ev = pv.controller->tick();
            if (ev == 1 || !pv.controller->state().forward.active)
              break;
          }
        }
      }
    }
  }
  for (auto it = activePickupVisuals_.begin(); it != activePickupVisuals_.end();) {
    if (liveIds.find(it->first) == liveIds.end())
      it = activePickupVisuals_.erase(it);
    else
      ++it;
  }
}

void EncounterScene::trackActorPrintFxAndDeaths(
    const command_session::Continuation &state, std::uint32_t dt,
    std::set<std::tuple<int, int, int>> &explodedCellsThisTick) {
  for (unsigned i = 0; i < state.world.creatures.size(); ++i) {
    const auto &creature = state.world.creatures[i];
    const auto &a = creature.ai;
    const bool nowAlive = a.active && a.health > 0;
    auto prevIt = trackedActors_.find(i);
    const TrackedActorVisual prev =
        prevIt != trackedActors_.end() ? prevIt->second : TrackedActorVisual{};
    if (nowAlive && i < state.generations.size() && state.generations[i] != 0u) {
      const SceneIdentity id{game::Family::creature, i, state.generations[i]};
      if (!prev.active) {
        const bool isHermesType = (a.type == 27u);
        if (bindings_.enableStatusPrintFx && !isHermesType) {
          activePrintFx_[id] = render::startPrintFx(
              a.type == 13u ? render::PrintFxId::summonWraith : render::PrintFxId::summon);
        }
        const bool isWizardType =
            (a.type == 0u || a.type == 24u || a.type == 25u || a.type == 26u);
        if (!isWizardType && !isHermesType)
          spawnSummonBurstEffect(creature, state);
        if (dt > 0u && !isHermesType)
          spawnPe32CastBurst(creature, std::max(2, pe32VfxConfig_.particlesPerFrame),
                             static_cast<std::uint32_t>(a.owner & 3));
      } else if (prev.owner >= 0 && prev.owner != a.owner) {
        if (bindings_.enableStatusPrintFx)
          activePrintFx_[id] = render::startPrintFx(render::PrintFxId::subvert);
        if (dt > 0u)
          spawnPe32CastBurst(
              creature, std::min(6, std::max(2, pe32VfxConfig_.subvertFailParticles / 5)), 2u);
      } else if (std::abs(a.position.x - prev.position.x) +
                     std::abs(a.position.y - prev.position.y) >= 4) {
        if (bindings_.enableStatusPrintFx)
          activePrintFx_[id] = render::startPrintFx(render::PrintFxId::reappearTeleport);
        if (dt > 0u)
          spawnPe32CastBurst(creature, std::max(2, pe32VfxConfig_.particlesPerFrame), 0u);
      } else if (i < state.maintenance.size() && state.maintenance[i].status8cd < 0) {
        // Exact Chaos.exe 0x0051e820 Creature::Unsummon: PRINTFX_8 water-ripple fade-out.
        if (bindings_.enableStatusPrintFx) {
          const auto pfxIt = activePrintFx_.find(id);
          if (pfxIt == activePrintFx_.end() ||
              pfxIt->second.programId != static_cast<std::uint32_t>(render::PrintFxId::unsummon)) {
            activePrintFx_[id] = render::startPrintFx(render::PrintFxId::unsummon);
          }
        }
      } else if (a.health < prev.health) {
        if (bindings_.enableStatusPrintFx && activePrintFx_.find(id) == activePrintFx_.end())
          activePrintFx_[id] = render::startPrintFx(render::PrintFxId::flash);
        if (dt > 0u)
          spawnPe32BloodBurst(creature, 3);
      }
    } else if (prev.active && !nowAlive && a.health == 0 && a.type != 27u) {
      const bool isRealWizard =
          (a.type == 0u || a.type == 24u || a.type == 25u || a.type == 26u) &&
          creature.block7c == 0u;
      if (isRealWizard) {
        spawnWizardDeathExplosion(creature, state.world.dimensions);
      } else {
        const bool isExplodingDeath =
            a.type == 8u || a.type == 6u || // Hellhound (8) or Phoenix (6)
            (i < state.maintenance.size() && state.maintenance[i].status78c != 0u); // Lucifer's Farewell
        if (isExplodingDeath) {
          const game::Point fine{
              creature.finePosition.x + 16,
              creature.finePosition.y + 16,
              creature.finePosition.z + 16};
          const game::Point cell{a.position.x, a.position.y, a.position.z};
          spawnExplosionEffect(fine, cell, state.world.dimensions, true);
          explodedCellsThisTick.insert({cell.x, cell.y, cell.z});
        }
        if (dt > 0u)
          spawnPe32BloodBurst(creature, 8);
        const bool isPhysical =
            !profile_ || a.type >= profile_->types.size() ||
            profile_->types[a.type].isPhysical;
        if (isPhysical && pe32VfxConfig_.bloodLevel > 0) {
          const bool heavyBlast = isExplodingDeath || prev.health >= 18u;
          spawnBodyPartGibs(creature, state.world.dimensions, heavyBlast);
        }
        if (isPhysical && a.type != 22u && pe32VfxConfig_.bloodLevel > 0) {
          if (bloodSplatters_.size() >= 64u)
            bloodSplatters_.erase(bloodSplatters_.begin());
          bloodSplatters_.push_back(BloodSplatter{
              game::Point{a.position.x, a.position.y, a.position.z},
              game::Point{creature.finePosition.x + 16, creature.finePosition.y + 16,
                          creature.finePosition.z},
              nextPe32ParticleRand() ^ (i * 2654435761u)});
        }
      }
    }
    trackedActors_[i] = TrackedActorVisual{
        nowAlive, a.health, a.owner,
        game::Point{a.position.x, a.position.y, a.position.z}};
  }
}

void EncounterScene::trackExtendedEffectAndProjectileVisuals(
    const command_session::Continuation &state, std::uint32_t dt,
    std::set<std::tuple<int, int, int>> &explodedCellsThisTick) {
  // Track extended wizard effects & creature projectiles to spawn authentic
  // EXPLODE (E13 ANI_6) / LARGE_EXPLOSION (E45 ANI_56) bursts on impact/resolution.
  std::map<std::pair<unsigned, unsigned>, TrackedExtendedEffectVisual> nextExtended;
  std::set<std::tuple<int, int, int>> burySparkleCellsThisTick;
  if (state.native.wizards) {
    for (unsigned idx = 0; idx < state.native.wizards->effects.size(); ++idx) {
      const auto &ef = state.native.wizards->effects[idx];
      if (!ef.active || !ef.extended)
        continue;
      const auto &ex = *ef.extended;
      const std::pair<unsigned, unsigned> key{idx, ef.generation};
      const bool isMovingProj =
          (ex.kind == command_session::NativeExtendedEffectKind::areaProjectile ||
           ex.kind == command_session::NativeExtendedEffectKind::summonThrow ||
           ex.kind == command_session::NativeExtendedEffectKind::castDelivery) &&
          ef.placement.active;
      const game::Point fine =
          isMovingProj
              ? game::Point{int(ef.placement.units[0]), int(ef.placement.units[1]),
                            int(ef.placement.units[2])}
              : game::Point{ex.aim.x * 32 + 16, ex.aim.y * 32 + 16, ex.aim.z * 16 + 16};
      const game::Point cell{
          isMovingProj ? (int(ef.placement.units[0]) >> 5) : ex.aim.x,
          isMovingProj ? (int(ef.placement.units[1]) >> 5) : ex.aim.y,
          isMovingProj ? (int(ef.placement.units[2]) >> 4) : ex.aim.z};
      const auto prevIt = trackedExtendedEffects_.find(key);
      const bool alreadyExploded =
          prevIt != trackedExtendedEffects_.end() && prevIt->second.explosionSpawned;
      bool explodedNow = alreadyExploded;
      if (!explodedNow && (ef.spell == 79u || ef.spell == 90u) && ex.resolved) {
        if (explodedCellsThisTick.insert({cell.x, cell.y, cell.z}).second)
          spawnExplosionEffect(fine, cell, state.world.dimensions, true);
        explodedNow = true;
      } else if (!explodedNow && ef.spell == 38u &&
                 ex.kind == command_session::NativeExtendedEffectKind::terrainEdit &&
                 ex.resolved &&
                 ex.radius != 0x17u && ex.hopsRemaining != 8u &&
                 ex.hopsRemaining != 0x3bu && ex.hopsRemaining != 0x3du) {
        // Only genuine SPELL_38 Bury terrain edits spawn the ANI_51 sparkle curtain;
        // exclude EffectType 0x17 falling collapsed blocks (ex.radius == 0x17),
        // ET 8 summon puffs (hopsRemaining == 8), ET 0x3b melee sparks (0x3b), and
        // EffectType 0x3d falling world objects (0x3d) that reuse spell=38 terrainEdit.
        if (burySparkleCellsThisTick.insert({ex.aim.x, ex.aim.y, ex.aim.z}).second) {
          spawnBurySparkleCurtain(game::Point{ex.aim.x, ex.aim.y, ex.aim.z}, 38u, state);
        }
        explodedNow = true;
      } else if (!explodedNow && ef.spell == 77u &&
                 ex.kind == command_session::NativeExtendedEffectKind::persistentZone) {
        // Magic Mist (SPELL_77): spawn expanding billowing golden [ANI_28] cloud wave
        // during the 18-tick warmup before 0x005340b0 populates twinkling white stars.
        spawnMagicMistCloudWave(game::Point{ex.aim.x, ex.aim.y, ex.aim.z},
                                state.world.dimensions);
        explodedNow = true;
      } else if (ef.spell == 34u && prevIt != trackedExtendedEffects_.end() &&
                 ex.appliedCount > prevIt->second.appliedCount) {
        spawnExplosionEffect(fine, cell, state.world.dimensions, true);
      }
      // Spawn PE32 3D fractal midpoint-displacement lightning bolts (0x004e08a0 /
      // 0x00491810 sky strike & 0x004918b0 entity arc) for Lightning (72),
      // Chain Lightning (87), Storm Lightning (88), and Bolt Lightning (100).
      if (pe32Lightning_) {
        auto cellToSub = [](const command_session::model::Cell &c,
                            int zOffset) -> render::Pe32SubTilePos {
          return {c.x * 32 + 16, c.y * 32 + 16, std::max(0, c.z * 16 + zOffset)};
        };
        auto lightningRng = [&]() -> std::uint32_t {
          pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
          return pe32ParticleRng_;
        };
        const bool newlySeen = (prevIt == trackedExtendedEffects_.end());
        const unsigned prevApplied = newlySeen ? 0u : prevIt->second.appliedCount;
        const std::size_t prevTrail = newlySeen ? 0u : prevIt->second.trailCount;
        if (ex.kind == command_session::NativeExtendedEffectKind::lightning) {
          if (ef.spell == 72u) {
            // Exact Chaos.exe 0x00497c12..0x00497cb8 + 0x00491810:
            // ET 0x15 Lightning flashes SPELL[72].SpellStrength (3) crackling forked
            // sky strikes during its 6-tick descent (pulseCounter 0, 2, 4; lifetime=2)
            // before dealing damage and morphing into ground Fire on tick 6.
            const bool cracklePulse =
                newlySeen ||
                (dt > 0u && !ex.resolved &&
                 (ex.pulseCounter == 2u || ex.pulseCounter == 4u)) ||
                ex.appliedCount > prevApplied;
            if (cracklePulse) {
              const bool hitCreature = (ex.target < state.world.creatures.size());
              const auto impactCell =
                  hitCreature ? state.world.creatures[ex.target].ai.position : ex.aim;
              const int zOff = hitCreature ? 12 : 16; // top surface of solid ground tile
              if (pe32Lightning_->spawnSkyStrike(
                      cellToSub(impactCell, zOff), 2, true, lightningRng)) {
                ++totalPe32LightningBoltsSpawned_;
              }
            }
          } else if ((ef.spell == 87u || ef.spell == 100u) &&
                     (newlySeen || ex.trailCells.size() > prevTrail ||
                      ex.appliedCount > prevApplied)) {
            if (!ex.trailCells.empty()) {
              const std::size_t startIdx = newlySeen ? 0u : prevTrail;
              for (std::size_t ti = startIdx; ti < ex.trailCells.size(); ++ti) {
                const auto fromCell = (ti == 0u) ? ex.origin : ex.trailCells[ti - 1u];
                const auto toCell = ex.trailCells[ti];
                if (pe32Lightning_->spawnEntityArc(
                        cellToSub(fromCell, 12), cellToSub(toCell, 12),
                        5, 0, 0, 0, 4, 32, lightningRng)) {
                  ++totalPe32LightningBoltsSpawned_;
                }
              }
            } else if (newlySeen) {
              if (pe32Lightning_->spawnEntityArc(
                      cellToSub(ex.origin, 12), cellToSub(ex.aim, 12),
                      5, 0, 0, 0, 4, 32, lightningRng)) {
                ++totalPe32LightningBoltsSpawned_;
              }
            }
          }
        } else if (ex.kind == command_session::NativeExtendedEffectKind::castDelivery &&
                   ef.placement.active &&
                   (ef.placement.type == 0x2au || ef.placement.type == 0x2eu) &&
                   newlySeen) {
          // Exact Chaos.exe 0x00498a9c (ET 0x2e Guardian bolt: style=2, life=3, subdiv=3, jitter=32)
          // & 0x00498b03 (ET 0x2a Totem of Life bolt: style=3, life=3, subdiv=3, jitter=32):
          // spawn 3D fractal midpoint-displacement beam via 0x004918b0 from totem muzzle to target.
          const render::Pe32SubTilePos fromSub{
              int(ef.placement.parameters[0]), int(ef.placement.parameters[1]),
              std::max(0, int(ef.placement.parameters[2]))};
          const render::Pe32SubTilePos toSub{
              int(ef.placement.parameters[3]), int(ef.placement.parameters[4]),
              std::max(0, int(ef.placement.parameters[5]))};
          const int arcStyle = (ef.placement.type == 0x2au) ? 3 : 2;
          if (pe32Lightning_->spawnEntityArc(fromSub, toSub, 3, arcStyle, 0, 0, 3, 32,
                                             lightningRng)) {
            ++totalPe32LightningBoltsSpawned_;
          }
        } else if (ex.kind == command_session::NativeExtendedEffectKind::bombardment &&
                   ef.spell == 88u &&
                   !state.native.wizards->economy.originalRules &&
                   ((newlySeen && ex.appliedCount > 0u) || ex.appliedCount > prevApplied)) {
          // Non-originalRules fallback only: in originalRules mode each Storm strike
          // allocates a real child SPELL_72 (ET 0x15) effect that owns the sky strike.
          const auto strikeCell = ex.trailCells.empty() ? ex.aim : ex.trailCells.back();
          if (pe32Lightning_->spawnSkyStrike(cellToSub(strikeCell, 16), 3, true, lightningRng))
            ++totalPe32LightningBoltsSpawned_;
        }
      }
      nextExtended.emplace(
          key, TrackedExtendedEffectVisual{ef.spell, ex.kind, fine, cell,
                                           ex.appliedCount, ex.trailCells.size(),
                                           ex.resolved, explodedNow});
      if (dt > 0u && ex.kind == command_session::NativeExtendedEffectKind::areaProjectile &&
          ef.placement.active && (ef.spell == 71u || ef.spell == 62u || ef.spell == 89u)) {
        spawnSmokeTrailEffect(fine, cell, state.world.dimensions, ef.spell);
      } else if (ex.kind == command_session::NativeExtendedEffectKind::terrainEdit &&
                 ef.placement.active && ef.placement.type == 0x0bu &&
                 prevIt == trackedExtendedEffects_.end() && pe32Particles_) {
        // Exact Chaos.exe 0x00468ea2 -> ET 0x0b Holy Water radiant burst sparkles.
        const render::Pe32SubTilePos origin{fine.x, fine.y, std::max(8, fine.z)};
        for (int k = 0; k < 12; ++k) {
          const int vx = nextPe32ParticleRandSigned(5);
          const int vy = nextPe32ParticleRandSigned(5);
          const int vz = 2 + int(nextPe32ParticleRand() % 5u);
          if (pe32Particles_->spawnSpellCastParticle(origin, vx, vy, vz, 48,
                                                     static_cast<std::uint32_t>(k & 1))) {
            ++totalPe32ParticlesSpawned_;
          }
        }
      } else if (dt > 0u &&
                 ex.kind == command_session::NativeExtendedEffectKind::castDelivery &&
                 ef.placement.active && pe32Particles_) {
        // Emit trailing magic sparkles for AGENT3 (LOF_PARTICLE), Totem bolts (0x2a/0x2e),
        // and THROWCAST/STRAIGHTCAST orbs.
        const bool isTotemBolt = (ef.placement.type == 0x2au || ef.placement.type == 0x2eu);
        const bool isAgent3 = (ex.hopsRemaining == 30u);
        const std::uint32_t colorTag =
            (ef.placement.type == 0x2au) ? 1u
            : (ef.placement.type == 0x2eu) ? 2u
            : (ef.spell == 50u || ef.spell == 91u || ef.spell == 92u) ? 0u
            : (ef.spell == 33u || ef.spell == 52u || ef.spell == 58u) ? 2u
                                                                      : 1u;
        const int sparks = isAgent3 ? 4 : (isTotemBolt ? 3 : 1);
        const render::Pe32SubTilePos origin{fine.x, fine.y, std::max(4, fine.z)};
        for (int k = 0; k < sparks; ++k) {
          pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
          const int vx = int((pe32ParticleRng_ >> 16) % 5u) - 2;
          pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
          const int vy = int((pe32ParticleRng_ >> 16) % 5u) - 2;
          const int vz = isAgent3 ? 1 : 0;
          if (pe32Particles_->spawnSpellCastParticle(origin, vx, vy, vz, 36, colorTag))
            ++totalPe32ParticlesSpawned_;
        }
      }
    }
  }
  std::set<std::pair<unsigned, unsigned>> exactImpactKeys;
  for (const auto &imp : encounter::effectImpacts(state)) {
    if (imp.seq <= lastSeenEffectImpactSeq_)
      continue;
    lastSeenEffectImpactSeq_ = imp.seq;
    exactImpactKeys.emplace(imp.effectSlot, imp.effectGeneration);
    const game::Point impFine{imp.fine.x, imp.fine.y, imp.fine.z};
    const game::Point impCell{imp.cell.x, imp.cell.y, imp.cell.z};
    spawnExplosionEffect(impFine, impCell, state.world.dimensions, imp.largeExplosion);
    explodedCellsThisTick.insert({impCell.x, impCell.y, impCell.z});
  }
  // Exact Chaos.exe 0x0048bcab (Disenchant SPELL_43), 0x0048d461 (Bury SPELL_38),
  // 0x0048b375 (Super Fireball SPELL_62 / Explode SPELL_89), and 0x0048dc0f (Fire SPELL_58):
  // BlastWave detonation records a kPe32SoundBlastExplode (1013) cue with aux == spellId.
  // Spawn the exact 0x00489200 staggered 3D BlastWave sprite wave ([ANI_51]/[ANI_48]/[ANI_59]).
  std::set<std::tuple<int, int, int>> fireBlastWaveCellsThisTick;
  for (const auto &cue : encounter::simulationCues(state)) {
    if (cue.seq <= lastSeenBlastSparkleCueSeq_)
      continue;
    if (cue.kind != encounter::SimulationCueKind::effectCue ||
        cue.spellOrCueId != game::kPe32SoundBlastExplode) {
      continue;
    }
    if (cue.auxArg == 38u || cue.auxArg == 43u) {
      lastSeenBlastSparkleCueSeq_ = cue.seq;
      if (burySparkleCellsThisTick.insert({cue.position.x, cue.position.y, cue.position.z}).second) {
        spawnBurySparkleCurtain(
            game::Point{cue.position.x, cue.position.y, cue.position.z},
            cue.auxArg, state);
      }
    } else if (cue.auxArg == 58u || cue.auxArg == 62u || cue.auxArg == 89u) {
      lastSeenBlastSparkleCueSeq_ = cue.seq;
      if (fireBlastWaveCellsThisTick.insert({cue.position.x, cue.position.y, cue.position.z}).second) {
        spawnFireBlastWaveCloud(
            game::Point{cue.position.x, cue.position.y, cue.position.z},
            cue.auxArg, state);
      }
    }
  }
  if (pe32Particles_) {
    // Exact Chaos.exe 0x00467a2f..0x00467b26 + 0x00549a00 (type 0x19):
    // Consume Syrinx Pipes visible charm cues and spawn (width*(height+1)+1)*6 sparkles.
    for (const auto &cue : encounter::simulationCues(state)) {
      if (cue.seq <= lastSeenCharmCueSeq_)
        continue;
      if (cue.kind != encounter::SimulationCueKind::effectCue ||
          cue.spellOrCueId != 0x19u) {
        continue;
      }
      lastSeenCharmCueSeq_ = cue.seq;
      render::Pe32SubTilePos basePos{
          cue.position.x * 32 + 16,
          cue.position.y * 32 + 16,
          std::max(0, cue.position.z * 16)};
      int w = 1;
      int h = 1;
      if (cue.actorSlot < state.world.creatures.size()) {
        const auto &cr = state.world.creatures[cue.actorSlot];
        basePos = {cr.finePosition.x + int(cr.aimXY),
                   cr.finePosition.y + int(cr.aimXY),
                   std::max(0, cr.finePosition.z)};
        w = std::max(1, int(cr.width));
        h = std::max(1, int(cr.height));
      }
      totalPe32ParticlesSpawned_ +=
          pe32Particles_->spawnCharmBurst(basePos, w, h, cue.actorSlot);
    }
  }
  for (const auto &[key, prev] : trackedExtendedEffects_) {
    if (nextExtended.find(key) != nextExtended.end() || prev.explosionSpawned ||
        exactImpactKeys.count(key) != 0u)
      continue;
    if (prev.spell == 71u) {
      spawnExplosionEffect(prev.fine, prev.cell, state.world.dimensions, false);
    } else if (prev.spell == 62u || prev.spell == 89u) {
      spawnExplosionEffect(prev.fine, prev.cell, state.world.dimensions, true);
    } else if (prev.spell == 79u || prev.spell == 90u) {
      if (explodedCellsThisTick.insert({prev.cell.x, prev.cell.y, prev.cell.z}).second)
        spawnExplosionEffect(prev.fine, prev.cell, state.world.dimensions, true);
    }
  }
  trackedExtendedEffects_ = std::move(nextExtended);

  std::map<std::pair<unsigned, unsigned>, TrackedCreatureProjectileVisual> nextProj;
  for (unsigned pi = 0; pi < state.native.projectiles.size(); ++pi) {
    const auto &pr = state.native.projectiles[pi];
    if (!pr.active || !pr.placement.active)
      continue;
    const game::Point fine{int(pr.placement.units[0]), int(pr.placement.units[1]),
                           int(pr.placement.units[2])};
    const game::Point cell{int(pr.placement.position[0]), int(pr.placement.position[1]),
                           int(pr.placement.position[2])};
    nextProj.emplace(std::make_pair(pi, pr.generation),
                     TrackedCreatureProjectileVisual{pr.spell, fine, cell});
    if (pe32Lightning_ && pr.spell == 100u &&
        trackedCreatureProjectiles_.find(std::make_pair(pi, pr.generation)) ==
            trackedCreatureProjectiles_.end() &&
        pr.attacker < state.world.creatures.size()) {
      const auto &att = state.world.creatures[pr.attacker];
      const render::Pe32SubTilePos fromSub{
          att.ai.position.x * 32 + 16, att.ai.position.y * 32 + 16,
          std::max(0, att.ai.position.z * 16 + 12)};
      const render::Pe32SubTilePos toSub{fine.x, fine.y, std::max(0, fine.z)};
      auto lightningRng = [&]() -> std::uint32_t {
        pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
        return pe32ParticleRng_;
      };
      if (pe32Lightning_->spawnEntityArc(fromSub, toSub, 3, 2, 0, 0, 3, 28, lightningRng))
        ++totalPe32LightningBoltsSpawned_;
    }
    if (dt > 0u && (pr.spell == 94u || pr.spell == 99u)) {
      spawnSmokeTrailEffect(fine, cell, state.world.dimensions, pr.spell);
    }
  }
  for (const auto &[key, prev] : trackedCreatureProjectiles_) {
    if (nextProj.find(key) != nextProj.end() ||
        exactImpactKeys.count({0x80000000u | key.first, key.second}) != 0u)
      continue;
    if (prev.spell == 99u) // Fire Attack (Hellhound / Dragon)
      spawnExplosionEffect(prev.fine, prev.cell, state.world.dimensions, false);
  }
  trackedCreatureProjectiles_ = std::move(nextProj);
}

void EncounterScene::advanceWizardParticles(const command_session::Continuation &state,
                                            std::uint32_t dt) {
  // Emit PE32 spell-cast particles for active wizard cast windups / new casts and
  // orbiting Pest Flies for active Pestilence (spell 65) hazards, then step 20 Hz pool.
  if (!pe32Particles_ || dt == 0u)
    return;
  if (state.native.wizards) {
    const auto &ws = *state.native.wizards;
    const bool castIncremented = ws.casts > lastObservedWizardCasts_;
    lastObservedWizardCasts_ = ws.casts;
    for (const auto &ctrl : ws.controllers) {
      if (ctrl.actor >= state.world.creatures.size())
        continue;
      const auto &wiz = state.world.creatures[ctrl.actor];
      if (!wiz.ai.active || wiz.ai.health == 0)
        continue;
      const std::uint32_t alignTag =
          ctrl.spellbook.alignmentBalance > 0 ? 1u
                                              : (ctrl.spellbook.alignmentBalance < 0 ? 2u : 0u);
      if (ctrl.pendingCast.has_value() && pe32VfxConfig_.particlesPerFrame > 0) {
        spawnPe32CastBurst(wiz, std::min(pe32VfxConfig_.particlesPerFrame, 4), alignTag);
      } else if (castIncremented && pe32VfxConfig_.particlesPerFrame > 0) {
        spawnPe32CastBurst(wiz, std::min(pe32VfxConfig_.particlesPerFrame, 4), alignTag);
      }
    }
    std::vector<std::uint32_t> activePestTags;
    for (std::size_t idx = 0; idx < ws.effects.size(); ++idx) {
      const auto &eff = ws.effects[idx];
      if (!eff.active || !eff.extended || eff.spell != 65u)
        continue;
      const std::uint32_t tag = static_cast<std::uint32_t>(idx + 1u);
      activePestTags.push_back(tag);
      if (pe32Particles_->countKind(render::Pe32ParticleKind::pestFly) < 16u) {
        const render::Pe32SubTilePos anchor{
            eff.extended->aim.x * 32 + 16,
            eff.extended->aim.y * 32 + 16,
            std::max(12, eff.extended->aim.z * 16 + 16)};
        const render::Pe32SubTilePos start{
            anchor.x + nextPe32ParticleRandSigned(16),
            anchor.y + nextPe32ParticleRandSigned(16),
            std::max(4, anchor.z + nextPe32ParticleRandSigned(6))};
        if (pe32Particles_->spawnPestFly(start, anchor, tag))
          ++totalPe32ParticlesSpawned_;
      }
    }
    // Rising emerald healing sparkles complementing authentic Cure (41) [ANI_74] sprite.
    for (const auto &eff : ws.effects) {
      if (!eff.active || eff.extended || eff.spell != 41u)
        continue;
      game::Point cp{eff.cure.position.x, eff.cure.position.y, eff.cure.position.z};
      if (eff.cure.target < state.world.creatures.size()) {
        const auto &tgt = state.world.creatures[eff.cure.target];
        if (tgt.ai.active && tgt.ai.health > 0) {
          cp = {tgt.finePosition.x + int(tgt.aimXY),
                tgt.finePosition.y + int(tgt.aimXY),
                tgt.finePosition.z + tgt.aimZ};
        }
      }
      const render::Pe32SubTilePos origin{cp.x, cp.y, std::max(6, cp.z)};
      for (int k = 0; k < 3; ++k) {
        if (pe32Particles_->spawnSpellCastParticle(
                origin, nextPe32ParticleRandSigned(3), nextPe32ParticleRandSigned(3),
                2 + int(nextPe32ParticleRand() % 3u), 38, 1u))
          ++totalPe32ParticlesSpawned_;
      }
    }
    pe32Particles_->pruneKindNotInTags(render::Pe32ParticleKind::pestFly, activePestTags);
  }
  for (std::uint32_t s = 0; s < dt; ++s)
    (void)pe32Particles_->stepTick();
}

void EncounterScene::advancePe32EnvironmentEffects(
    const command_session::Continuation &state, std::uint32_t dt) {
  // Exact PE32 Phase 16 (Magic Mist 0x00534380), Phase 17a (Animated Map Tiles 0x004f2e20),
  // and Phase 17b (Places-of-Power 15x8 timer matrix 0x004f3900).
  if (dt == 0u)
    return;
  if (pe32MagicMist_ && state.native.wizards) {
    const auto &wiz = *state.native.wizards;
    const auto dims = state.world.dimensions;
    const int maxZ = std::max(0, dims.z - 1);
    for (std::size_t ei = 0u; ei < wiz.effects.size(); ++ei) {
      const auto &eff = wiz.effects[ei];
      if (!eff.active || !eff.extended)
        continue;
      if (eff.spell == 77u) {
        const std::uint64_t mistKey =
            (std::uint64_t(ei) << 32u) | std::uint64_t(eff.generation);
        const auto mit = wiz.magicMistColumns.find(mistKey);
        if (mit != wiz.magicMistColumns.end() && !mit->second.empty()) {
          for (const auto &[colKey, zRange] : mit->second) {
            const int cx = static_cast<int>(colKey & 0xffffu);
            const int cy = static_cast<int>((colKey >> 16u) & 0xffffu);
            if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
              continue;
            const auto existing = pe32MagicMist_->cellAt(cx, cy);
            const std::uint8_t frame =
                existing.ttl > 0u
                    ? existing.animFrame
                    : static_cast<std::uint8_t>((cx * 7 + cy * 13) % 6);
            const std::uint8_t delay =
                existing.ttl > 0u ? existing.animDelay
                                  : static_cast<std::uint8_t>(1 + ((cx + cy) & 3));
            const std::int8_t z0 = static_cast<std::int8_t>(std::clamp(zRange.first, 0, maxZ));
            const std::int8_t z1 = static_cast<std::int8_t>(std::clamp(zRange.second, int(z0), maxZ));
            pe32MagicMist_->setCell(cx, cy, 16u, z0, z1, frame, delay);
          }
        } else if (eff.extended->appliedCount > 0u) {
          const int rad = std::clamp<int>(static_cast<int>(eff.extended->radius), 1, 10);
          const int z0 = std::clamp<int>(eff.extended->aim.z, 0, maxZ);
          const int z1 = std::min<int>(z0 + 2, maxZ);
          pe32MagicMist_->stampDisk(
              eff.extended->aim.x, eff.extended->aim.y, rad, 16u,
              static_cast<std::int8_t>(z0), static_cast<std::int8_t>(z1));
        }
      }
    }
  }
  for (std::uint32_t s = 0; s < dt; ++s) {
    pe32PowerPointTimers_.stepTick();
    (void)pe32AnimatedTiles_.stepTick();
    if (pe32MagicMist_)
      pe32MagicMist_->stepTick();
    if (pe32Lightning_)
      (void)pe32Lightning_->stepTick();
  }
  // Advance authentic Chaos.exe Effect Type 0x11 (Effects5.ani seq 6) playback
  // for occupied Place-of-Power sites (wind-up -> sustain loop -> wind-down).
  if (!encounterProfile_)
    return;
  const auto sites = encounter::realmPowerSites(state, *encounterProfile_);
  if (powerSiteEffects_.size() != sites.size())
    powerSiteEffects_.assign(sites.size(), PowerSiteEffectState{});
  if (!powerPointChargeVisual_)
    return;
  const auto &vis = *powerPointChargeVisual_;
  for (std::size_t i = 0; i < sites.size(); ++i) {
    const auto &site = sites[i];
    const bool occupied =
        !site.contested && (site.player >= 0 || site.enemy >= 0 || site.controllingOwner >= 0);
    auto &st = powerSiteEffects_[i];
    // Ambient Place of Power pulse (Chaos.exe tick ~151: Effect Type 0x11 + 1029 'Mana recharge')
    // periodically triggers on revealed unoccupied sites as well.
    const bool cellVisible =
        !inWorldFogOfWar_ ||
        (site.position.x >= 0 && site.position.x < state.world.dimensions.x &&
         site.position.y >= 0 && site.position.y < state.world.dimensions.y &&
         currentVisibility_.size() ==
             std::size_t(state.world.dimensions.x) * std::size_t(state.world.dimensions.y) &&
         currentVisibility_[std::size_t(site.position.y) *
                                std::size_t(state.world.dimensions.x) +
                            std::size_t(site.position.x)] >= 2u);
    if (!occupied && cellVisible && state.native.tick >= 150u &&
        ((state.native.tick + std::uint32_t(i * 37u)) % 150u) < dt &&
        st.ambientPulseTicks == 0u) {
      st.ambientPulseTicks = 18u;
      ++totalPowerSiteAmbientPulses_;
      lastPowerSiteAmbientCell_ = game::Point{site.position.x, site.position.y, site.position.z};
    }
    for (std::uint32_t s = 0; s < dt; ++s) {
      if (st.ambientPulseTicks > 0u)
        --st.ambientPulseTicks;
      const bool activeVisual = occupied || st.ambientPulseTicks > 0u;
      if (activeVisual) {
        if (st.phase == PowerSiteEffectState::Phase::idle ||
            st.phase == PowerSiteEffectState::Phase::winddown) {
          st.phase = vis.windup.empty() ? PowerSiteEffectState::Phase::sustain
                                        : PowerSiteEffectState::Phase::windup;
          st.index = 0u;
          if (occupied) {
            ++totalPowerSiteChargeActivations_;
            lastPowerSiteChargeCell_ =
                game::Point{site.position.x, site.position.y, site.position.z};
          }
        } else if (st.phase == PowerSiteEffectState::Phase::windup) {
          if (++st.index >= vis.windup.size()) {
            st.phase = PowerSiteEffectState::Phase::sustain;
            st.index = 0u;
          }
        } else if (st.phase == PowerSiteEffectState::Phase::sustain) {
          st.index = (st.index + 1u) % vis.sustain.size();
          if (occupied && cellVisible && st.index == 0u) {
            ++totalPowerSiteChargeActivations_;
            lastPowerSiteChargeCell_ =
                game::Point{site.position.x, site.position.y, site.position.z};
          }
        }
      } else {
        if (st.phase == PowerSiteEffectState::Phase::windup ||
            st.phase == PowerSiteEffectState::Phase::sustain) {
          if (!vis.winddown.empty()) {
            st.phase = PowerSiteEffectState::Phase::winddown;
            st.index = 0u;
          } else {
            st.phase = PowerSiteEffectState::Phase::idle;
            st.index = 0u;
          }
        } else if (st.phase == PowerSiteEffectState::Phase::winddown) {
          if (++st.index >= vis.winddown.size()) {
            st.phase = PowerSiteEffectState::Phase::idle;
            st.index = 0u;
          }
        }
      }
    }
  }
}

void EncounterScene::updatePrintFxTracker(const command_session::Continuation &state) {
  const std::uint32_t dt =
      state.native.tick > lastPrintFxTick_
          ? std::min<std::uint32_t>(state.native.tick - lastPrintFxTick_, 64u)
          : 0u;
  lastPrintFxTick_ = state.native.tick;

  advanceActivePrintFx(state, dt);

  // Advance any already-running wizard death explosions/fireworks and transient event
  // bursts before detecting newly spawned/dying actors on this tick so fresh bursts start at frame 0.
  if (dt > 0u) {
    advanceWizardDeathEffects(state.world.dimensions, dt);
    advanceTransientEffects(dt);
    advanceBodyPartGibs(state.world.dimensions, dt);
    if (groundOrderBeacon_.active) {
      groundOrderBeacon_.ageTicks += dt;
      if (groundOrderBeacon_.ageTicks >= groundOrderBeacon_.maxTicks)
        groundOrderBeacon_.active = false;
    }
  }

  syncArtifactPickupVisuals(state, dt);

  std::set<std::tuple<int, int, int>> explodedCellsThisTick;
  trackActorPrintFxAndDeaths(state, dt, explodedCellsThisTick);
  trackExtendedEffectAndProjectileVisuals(state, dt, explodedCellsThisTick);
  advanceWizardParticles(state, dt);
  advancePe32EnvironmentEffects(state, dt);
  advancePortalEffects(dt);
}

void EncounterScene::advancePortalEffects(std::uint32_t dt) {
  if (mission_) {
    const auto &portals = mission_->portals();
    if (portalVisualStates_.size() < portals.size()) {
      for (std::size_t i = portalVisualStates_.size(); i < portals.size(); ++i) {
        const auto &p = portals[i];
        PortalVisualState st;
        st.eventId = p.eventId;
        st.cell = {p.arenaPosition.x, p.arenaPosition.y, p.arenaPosition.z};
        st.sawEntryStarted = false;
        if (p.open && portalVisual_) {
          st.phase = portalVisual_->windup.empty() ? PortalVisualState::Phase::sustain
                                                   : PortalVisualState::Phase::windup;
          st.index = 0u;
        }
        portalVisualStates_.push_back(st);
      }
    }
    const std::size_t count = std::min(portals.size(), portalVisualStates_.size());
    for (std::size_t i = 0; i < count; ++i) {
      const auto &p = portals[i];
      auto &st = portalVisualStates_[i];
      st.cell = {p.arenaPosition.x, p.arenaPosition.y, p.arenaPosition.z};
      // Trigger 4-quadrant PORTAL_RING (0x3f, Effects8.ani seq 1..4, 61 frames) when
      // actor entry begins on this portal (Chaos.exe 0x00493270).
      if (p.entryStarted && !st.sawEntryStarted) {
        st.sawEntryStarted = true;
        ActivePortalRingEffect ring;
        ring.slotBase = nextPortalRingSlot_;
        nextPortalRingSlot_ += 4u;
        if (nextPortalRingSlot_ >= 63000u)
          nextPortalRingSlot_ = 62000u;
        ring.eventId = p.eventId;
        ring.cell = st.cell;
        ring.frameIndex = 0u;
        activePortalRings_.push_back(ring);
      }
      if (portalVisual_ && dt > 0u) {
        const auto &vis = *portalVisual_;
        for (std::uint32_t s = 0u; s < dt; ++s) {
          if (p.open) {
            if (st.phase == PortalVisualState::Phase::idle ||
                st.phase == PortalVisualState::Phase::winddown) {
              st.phase = vis.windup.empty() ? PortalVisualState::Phase::sustain
                                            : PortalVisualState::Phase::windup;
              st.index = 0u;
            } else if (st.phase == PortalVisualState::Phase::windup) {
              if (++st.index >= vis.windup.size()) {
                st.phase = PortalVisualState::Phase::sustain;
                st.index = 0u;
              }
            } else if (st.phase == PortalVisualState::Phase::sustain) {
              st.index = (st.index + 1u) % vis.sustain.size();
            }
          } else {
            if (st.phase == PortalVisualState::Phase::windup ||
                st.phase == PortalVisualState::Phase::sustain) {
              if (!vis.winddown.empty()) {
                st.phase = PortalVisualState::Phase::winddown;
                st.index = 0u;
              } else {
                st.phase = PortalVisualState::Phase::idle;
                st.index = 0u;
              }
            } else if (st.phase == PortalVisualState::Phase::winddown) {
              if (++st.index >= vis.winddown.size()) {
                st.phase = PortalVisualState::Phase::idle;
                st.index = 0u;
              }
            }
          }
        }
      }
    }
  }

  // Advance active 61-tick 4-quadrant PORTAL_RING (0x3f) effects.
  if (dt > 0u && !activePortalRings_.empty()) {
    const std::size_t maxFrames =
        portalRingVisual_ ? portalRingVisual_->quadrants[0].size() : 61u;
    for (auto it = activePortalRings_.begin(); it != activePortalRings_.end();) {
      it->frameIndex += dt;
      if (it->frameIndex >= maxFrames)
        it = activePortalRings_.erase(it);
      else
        ++it;
    }
  }
}

} // namespace mnm::scene
