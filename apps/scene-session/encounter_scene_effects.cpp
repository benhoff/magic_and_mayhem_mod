#include "encounter_scene.hpp"
#include "../native-encounter/encounter.hpp"
#include "../../reconstruction/rendering/effect_animation_selection.hpp"
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace mnm::scene {
void EncounterScene::seedPrintFxTracker(const command_session::Continuation &state) {
  trackedActors_.clear();
  activePrintFx_.clear();
  lastPrintFxTick_ = state.native.tick;
  lastObservedWizardCasts_ = state.native.wizards ? state.native.wizards->casts : 0u;
  totalPe32ParticlesSpawned_ = 0u;
  totalPe32LightningBoltsSpawned_ = 0u;
  pe32ParticleRng_ = state.seed ? (state.seed ^ 0x9e3779b9u) : 0x13572468u;
  const auto dims = state.world.dimensions;
  if (dims.x > 0 && dims.y > 0 && dims.z > 0) {
    pe32Particles_.emplace(
        dims.x << render::kPe32SubTileShiftXY,
        dims.y << render::kPe32SubTileShiftXY,
        dims.z << render::kPe32SubTileShiftZ,
        pe32VfxConfig_, pe32ParticleRng_);
    pe32Lightning_.emplace(
        dims.x << render::kPe32SubTileShiftXY,
        dims.y << render::kPe32SubTileShiftXY);
    pe32LightFow_.emplace(dims.x, dims.y, dims.z, pe32LightConfig_);
    pe32MagicMist_.emplace(dims.x, dims.y);
  } else {
    pe32Particles_.reset();
    pe32Lightning_.reset();
    pe32LightFow_.reset();
    pe32MagicMist_.reset();
  }
  pe32AnimatedTiles_.clear();
  pe32PowerPointTimers_.resetAll();
  pe32ManaSpriteSpawner_.reset(state.native.tick);
  powerSiteEffects_.clear();
  portalVisualStates_.clear();
  activePortalRings_.clear();
  nextPortalRingSlot_ = 62000u;
  if (mission_) {
    for (const auto &portal : mission_->portals()) {
      PortalVisualState st;
      st.eventId = portal.eventId;
      st.cell = {portal.arenaPosition.x, portal.arenaPosition.y, portal.arenaPosition.z};
      st.sawEntryStarted = portal.entryStarted;
      if (portal.open && portalVisual_) {
        st.phase = PortalVisualState::Phase::sustain;
        st.index = 0u;
      }
      portalVisualStates_.push_back(st);
    }
  }
  if (encounterProfile_) {
    const auto sites = encounter::realmPowerSites(state, *encounterProfile_);
    powerSiteEffects_.resize(sites.size());
    for (std::size_t i = 0; i < sites.size(); ++i) {
      const auto &site = sites[i];
      const bool occupied =
          !site.contested && (site.player >= 0 || site.enemy >= 0 || site.controllingOwner >= 0);
      if (occupied && powerPointChargeVisual_) {
        powerSiteEffects_[i].phase = powerPointChargeVisual_->windup.empty()
                                         ? PowerSiteEffectState::Phase::sustain
                                         : PowerSiteEffectState::Phase::windup;
        powerSiteEffects_[i].index = 0u;
      }
    }
  }
  pe32LightVisibility_.clear();
  ++lightVisibilityRevision_;
  lastPe32LightTick_ = state.native.tick;
  pe32LightSeeded_ = false;
  lastPlayerLightCell_.reset();
  wizardDeathEffects_.clear();
  wizardDeathFireworks_.clear();
  nextWizardDeathSlot_ = 1u;
  deathFinaleTicks_ = 0u;
  transientEffects_.clear();
  nextTransientEffectSlot_ = 1u;
  activePickupVisuals_.clear();
  nextPickupVisualSlot_ = 30000u;
  trackedExtendedEffects_.clear();
  trackedCreatureProjectiles_.clear();
  totalSummonBurstVisualsSpawned_ = 0u;
  totalCreateSpellVisualsSpawned_ = 0u;
  totalExplosionVisualsSpawned_ = 0u;
  totalSmokeTrailVisualsSpawned_ = 0u;
  totalBuryBurstVisualsSpawned_ = 0u;
  for (unsigned i = 0; i < state.world.creatures.size(); ++i) {
    const auto &a = state.world.creatures[i].ai;
    trackedActors_[i] = TrackedActorVisual{
        a.active && a.health > 0, a.health, a.owner,
        game::Point{a.position.x, a.position.y, a.position.z}};
  }
  if (state.native.wizards) {
    for (unsigned i = 0; i < state.native.wizards->effects.size(); ++i) {
      const auto &ef = state.native.wizards->effects[i];
      if (!ef.active || !ef.extended)
        continue;
      const auto &ex = *ef.extended;
      const game::Point fine =
          ((ex.kind == command_session::NativeExtendedEffectKind::areaProjectile ||
            ex.kind == command_session::NativeExtendedEffectKind::summonThrow ||
            ex.kind == command_session::NativeExtendedEffectKind::castDelivery) &&
           ef.placement.active)
              ? game::Point{int(ef.placement.units[0]), int(ef.placement.units[1]), int(ef.placement.units[2])}
              : game::Point{ex.aim.x * 32 + 16, ex.aim.y * 32 + 16, ex.aim.z * 16 + 16};
      const game::Point cell{ex.aim.x, ex.aim.y, ex.aim.z};
      trackedExtendedEffects_[{i, ef.generation}] =
          TrackedExtendedEffectVisual{ef.spell, ex.kind, fine, cell, ex.appliedCount, ex.resolved, false};
    }
  }
  for (unsigned pi = 0; pi < state.native.projectiles.size(); ++pi) {
    const auto &pr = state.native.projectiles[pi];
    if (!pr.active || !pr.placement.active)
      continue;
    const game::Point fine{int(pr.placement.units[0]), int(pr.placement.units[1]), int(pr.placement.units[2])};
    const game::Point cell{int(pr.placement.position[0]), int(pr.placement.position[1]), int(pr.placement.position[2])};
    trackedCreatureProjectiles_[{pi, pr.generation}] =
        TrackedCreatureProjectileVisual{pr.spell, fine, cell};
  }
}

void EncounterScene::spawnWizardDeathExplosion(
    const command_session::model::AutonomousCreature &wizard,
    const command_session::model::Extent &dims) {
  // Exact PE32 0x0049d640 -> 0x004896b0 -> Effect 22 (WIZARD_DIE):
  //   fineX = wizard.fineX + aimXY (+16), fineY = wizard.fineY + aimXY (+16),
  //   fineZ = wizard.fineZ + wizard.height * 16 (+32) plus +16 vertical anchor
  //   compensation (matching session.cpp:1621 creature -16px baseline) so
  //   Effects9.ani's +40px sprite offset centers squarely on the dying wizard.
  const int maxFx = std::max(0, dims.x * 32 - 1);
  const int maxFy = std::max(0, dims.y * 32 - 1);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  const int fx = std::clamp(wizard.finePosition.x + 16, 0, maxFx);
  const int fy = std::clamp(wizard.finePosition.y + 16, 0, maxFy);
  const int heightOffset = int(std::max(1u, wizard.height)) * 16;
  const int fz = std::clamp(wizard.finePosition.z + heightOffset + 16, 0, maxFz);

  ActiveWizardDeathEffect eff;
  eff.slotId = nextWizardDeathSlot_++;
  eff.generation = 1u;
  eff.fine = {fx, fy, fz};
  eff.cell = {
      std::clamp(wizard.ai.position.x, 0, std::max(0, dims.x - 1)),
      std::clamp(wizard.ai.position.y, 0, std::max(0, dims.y - 1)),
      std::clamp(wizard.ai.position.z, 0, std::max(0, dims.z - 1))};
  eff.ageTicks = 0u;
  if (!wizardDieRecords_.empty()) {
    eff.controller.emplace(wizardDieRecords_);
    eff.controller->start(false);
    const auto ev = eff.controller->tick();
    if (ev == 2)
      spawnWizardDeathFirework(eff, dims);
  }
  wizardDeathEffects_.push_back(std::move(eff));

  // Initial golden/magic burst of PE32 spark particles around the dying wizard.
  if (pe32Particles_) {
    auto nextRand = [&]() -> std::uint32_t {
      pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
      return (pe32ParticleRng_ >> 16) & 0x7fffu;
    };
    auto randSigned = [&](int span) -> int {
      return span > 0 ? int(nextRand() % static_cast<std::uint32_t>(span * 2 + 1)) - span : 0;
    };
    const render::Pe32SubTilePos origin{
        fx, fy, std::clamp(wizard.finePosition.z + 16, 8, maxFz)};
    for (int k = 0; k < 22; ++k) {
      const int vx = randSigned(6);
      const int vy = randSigned(6);
      const int vz = 2 + int(nextRand() % 6u);
      const std::uint32_t colorTag = static_cast<std::uint32_t>(k % 3);
      if (pe32Particles_->spawnSpellCastParticle(origin, vx, vy, vz, 64, colorTag))
        ++totalPe32ParticlesSpawned_;
    }
  }
}

void EncounterScene::spawnWizardDeathFirework(
    const ActiveWizardDeathEffect &parent,
    const command_session::model::Extent &dims) {
  // Exact PE32 0x00493c30 -> Effect 71 (FIREWORKS): dx,dy in [-6..+5] tiles, dz = +5 tiles,
  // speed = 20 sub-units/tick, color = rand() % 3 (0=blue seq 7, 1=green seq 8, 2=red seq 6).
  auto nextRand = [&]() -> std::uint32_t {
    pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
    return (pe32ParticleRng_ >> 16) & 0x7fffu;
  };
  auto wrapAxis = [](int v, int span) {
    if (span <= 0)
      return 0;
    int r = v % span;
    return r < 0 ? r + span : r;
  };
  const int dxTiles = int(nextRand() % 12u) - 6;
  const int dyTiles = int(nextRand() % 12u) - 6;
  const int targetTileX = wrapAxis(parent.cell.x + dxTiles, dims.x);
  const int targetTileY = wrapAxis(parent.cell.y + dyTiles, dims.y);
  const int targetTileZ = std::min(std::max(0, dims.z - 1), parent.cell.z + 5);
  const std::uint8_t colorIdx = static_cast<std::uint8_t>(nextRand() % 3u);
  const int launchZ = std::clamp(parent.cell.z * 16 + 20, 0, std::max(0, dims.z * 16 - 1));

  ActiveWizardFirework fw;
  fw.slotId = nextWizardDeathSlot_++;
  fw.generation = 1u;
  fw.colorIndex = colorIdx;
  fw.fine = {parent.fine.x, parent.fine.y, launchZ};
  fw.prevFine = fw.fine;
  fw.targetFine = {targetTileX * 32 + 16, targetTileY * 32 + 16, targetTileZ * 16 + 8};
  fw.ageTicks = 0u;
  if (!fireworkRecords_[colorIdx].empty()) {
    fw.controller.emplace(fireworkRecords_[colorIdx]);
    fw.controller->start(false);
    fw.controller->tick();
  }
  wizardDeathFireworks_.push_back(std::move(fw));
}

void EncounterScene::advanceWizardDeathEffects(
    const command_session::model::Extent &dims, std::uint32_t dt) {
  if (dt == 0u || (wizardDeathEffects_.empty() && wizardDeathFireworks_.empty()))
    return;
  auto nextRand = [&]() -> std::uint32_t {
    pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
    return (pe32ParticleRng_ >> 16) & 0x7fffu;
  };
  auto randSigned = [&](int span) -> int {
    return span > 0 ? int(nextRand() % static_cast<std::uint32_t>(span * 2 + 1)) - span : 0;
  };

  for (std::uint32_t step = 0u; step < dt; ++step) {
    // 1. Advance active WIZARD_DIE (Effect 22) animations and spawn FIREWORKS on op=5 arg=2 events.
    for (auto it = wizardDeathEffects_.begin(); it != wizardDeathEffects_.end();) {
      ++it->ageTicks;
      bool finished = false;
      if (it->controller) {
        const std::int32_t ev = it->controller->tick();
        if (ev == 2) {
          spawnWizardDeathFirework(*it, dims);
        } else if (ev == 1 || !it->controller->state().forward.active) {
          finished = true;
        }
      } else {
        // Fallback when effectani.cfg assets are unavailable in synthetic fixtures.
        if (it->ageTicks == 6u || it->ageTicks == 10u || it->ageTicks == 14u ||
            it->ageTicks == 19u || it->ageTicks == 24u) {
          spawnWizardDeathFirework(*it, dims);
        }
        if (it->ageTicks >= 38u)
          finished = true;
      }
      if (finished)
        it = wizardDeathEffects_.erase(it);
      else
        ++it;
    }

    // 2. Advance active FIREWORKS (Effect 71) orbs at speed 20 sub-units/tick with RGB spark trails.
    const int spanFx = std::max(1, dims.x * 32);
    const int spanFy = std::max(1, dims.y * 32);
    const int maxFz = std::max(0, dims.z * 16 - 1);
    auto wrapFine = [](int v, int span) {
      int r = v % span;
      return r < 0 ? r + span : r;
    };
    auto wrappedDelta = [](int target, int cur, int span) {
      int d = target - cur;
      if (d > span / 2)
        d -= span;
      else if (d < -span / 2)
        d += span;
      return d;
    };
    for (auto it = wizardDeathFireworks_.begin(); it != wizardDeathFireworks_.end();) {
      ++it->ageTicks;
      it->prevFine = it->fine;
      const double dx = double(wrappedDelta(it->targetFine.x, it->fine.x, spanFx));
      const double dy = double(wrappedDelta(it->targetFine.y, it->fine.y, spanFy));
      const double dz = double(it->targetFine.z - it->fine.z);
      const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
      constexpr double kFireworkSpeed = 20.0; // PE32 0x00493d89: push $0x14
      const bool arrived = dist <= kFireworkSpeed || it->ageTicks >= 36u;
      if (arrived) {
        it->fine = it->targetFine;
      } else {
        const double inv = kFireworkSpeed / dist;
        it->fine.x = wrapFine(int(std::lround(it->fine.x + dx * inv)), spanFx);
        it->fine.y = wrapFine(int(std::lround(it->fine.y + dy * inv)), spanFy);
        it->fine.z = std::clamp(int(std::lround(it->fine.z + dz * inv)), 0, maxFz);
      }

      if (pe32Particles_) {
        const int trailCount = arrived ? 6 : std::max(1, std::min(pe32VfxConfig_.particlesPerFrame, 4));
        const render::Pe32SubTilePos origin{it->fine.x, it->fine.y, std::max(4, it->fine.z)};
        // Map PE32 firework color (0=blue, 1=green, 2=red) onto spell-cast spark palette tags.
        const std::uint32_t tag = it->colorIndex == 0u ? 0u : (it->colorIndex == 1u ? 1u : 2u);
        for (int k = 0; k < trailCount; ++k) {
          const int vx = arrived ? randSigned(4) : randSigned(2);
          const int vy = arrived ? randSigned(4) : randSigned(2);
          const int vz = arrived ? (1 + int(nextRand() % 4u)) : randSigned(2);
          if (pe32Particles_->spawnSpellCastParticle(origin, vx, vy, vz, 64, tag))
            ++totalPe32ParticlesSpawned_;
        }
      }

      if (arrived) {
        it = wizardDeathFireworks_.erase(it);
      } else {
        if (it->controller) {
          const std::int32_t ev = it->controller->tick();
          if (ev == 1 || !it->controller->state().forward.active) {
            it->controller->rewind();
            it->controller->tick();
          }
        }
        ++it;
      }
    }
  }
}

void EncounterScene::populateWizardDeathBindings(
    NativeSceneSourceBindings &activeBindings) const {
  activeBindings.wizardDeathVisuals.clear();
  if (wizardDeathEffects_.empty() && wizardDeathFireworks_.empty())
    return;
  const auto &c = committed();
  const unsigned baseSlot =
      (c.native.wizards ? unsigned(c.native.wizards->effects.size()) : 0u) +
      unsigned(c.native.projectiles.size()) + 1024u;
  if (!wizardDieResource_.name.empty()) {
    for (const auto &eff : wizardDeathEffects_) {
      if (!eff.controller || !eff.controller->state().forward.displayedRecord.has_value())
        continue;
      NativeSceneSourceBindings::WizardDeathSpriteVisual vis;
      vis.slotId = eff.slotId;
      vis.generation = eff.generation;
      vis.effectType = 22u;
      vis.fine = eff.fine;
      vis.resource = wizardDieResource_;
      vis.sequence = wizardDieSequence_;
      vis.continuation = eff.controller->state();
      activeBindings.wizardDeathVisuals.push_back(std::move(vis));
    }
  }
  if (!fireworkResource_.name.empty()) {
    for (const auto &fw : wizardDeathFireworks_) {
      if (!fw.controller || !fw.controller->state().forward.displayedRecord.has_value())
        continue;
      NativeSceneSourceBindings::WizardDeathSpriteVisual vis;
      vis.slotId = fw.slotId;
      vis.generation = fw.generation;
      vis.effectType = 71u;
      vis.fine = fw.fine;
      vis.resource = fireworkResource_;
      vis.sequence = fireworkSequences_[fw.colorIndex % 3u];
      vis.continuation = fw.controller->state();
      const SceneIdentity fwId{game::Family::missileEffect, baseSlot + fw.slotId, fw.generation};
      activeBindings.previousFinePositions[fwId] = {fw.prevFine.x, fw.prevFine.y, fw.prevFine.z};
      activeBindings.wizardDeathVisuals.push_back(std::move(vis));
    }
  }
}

void EncounterScene::spawnSummonBurstEffect(
    const command_session::model::AutonomousCreature &creature,
    const command_session::Continuation &state) {
  // Exact PE32 Effect 41 (SUMMON_CREATURE): selectEffectAnimation picks ANI_14..19
  // (EFFECTS1 seq 0..5, TRANSPARENT) by alignment (Law/Neutral/Chaos) and 1x1 vs 2x2 footprint.
  static constexpr std::array<std::uint32_t, 28> kDefaultSpeciesAlignment{{
      1u, // 0: Wizard (Neutral)
      0u, 0u, 0u, 0u, 0u, 0u, 0u, // 1..7: Law (Brownie..Unicorn)
      2u, 2u, 2u, 2u, 2u, 2u, 2u, // 8..14: Chaos (Hellhound..Zombie)
      1u, 1u, 1u, 1u, 1u,         // 15..19: Neutral (Bat..Faun)
      0u,                         // 20: Champion of Law
      1u, 1u,                     // 21..22: Troll, Spying Eye
      2u,                         // 23: Champion of Chaos
      1u, 1u, 1u, 1u              // 24..27: Rival wizards / Hermes
  }};
  std::vector<std::uint32_t> kindClasses(28u, 1u);
  for (std::size_t s = 0; s < 28u; ++s)
    kindClasses[s] = kDefaultSpeciesAlignment[s];
  if (state.native.wizards) {
    const auto &meta = state.native.wizards->spellMeta;
    for (std::size_t s = 1; s < std::min<std::size_t>(meta.size(), 28u); ++s) {
      if (meta[s].alignment <= 2u)
        kindClasses[s] = meta[s].alignment;
    }
  }
  std::uint32_t aniOrdinal = 16u; // Default Neutral 1x1 swirl
  if (creature.ai.type < 27u) {
    const std::uint32_t selected = reconstruction::selectEffectAnimation(
        41u, creature.ai.type, kindClasses, UINT32_MAX, {});
    if (selected != reconstruction::NoEffectAnimation)
      aniOrdinal = selected;
  } else {
    aniOrdinal = (creature.width >= 2u) ? 19u : 16u;
  }
  const auto &dims = state.world.dimensions;
  const int maxFx = std::max(0, dims.x * 32 - 1);
  const int maxFy = std::max(0, dims.y * 32 - 1);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  const int fx = std::clamp(creature.finePosition.x + 16, 0, maxFx);
  const int fy = std::clamp(creature.finePosition.y + 16, 0, maxFy);
  const int fz = std::clamp(creature.finePosition.z + 16, 0, maxFz);

  ActiveTransientEffect eff;
  eff.slotId = nextTransientEffectSlot_++;
  eff.generation = 1u;
  eff.effectType = 41u; // SUMMON_CREATURE
  eff.aniOrdinal = aniOrdinal;
  eff.fine = {fx, fy, fz};
  eff.cell = {
      std::clamp(creature.ai.position.x, 0, std::max(0, dims.x - 1)),
      std::clamp(creature.ai.position.y, 0, std::max(0, dims.y - 1)),
      std::clamp(creature.ai.position.z, 0, std::max(0, dims.z - 1))};
  eff.ageTicks = 0u;
  eff.maxTicks = 28u;
  eff.emitLight = true;
  const std::uint32_t align =
      creature.ai.type < kindClasses.size() ? kindClasses[creature.ai.type] : 1u;
  eff.lightColor = align == 0u   ? render::Rgb8{120, 210, 255}
                   : align == 2u ? render::Rgb8{255, 118, 128}
                                 : render::Rgb8{152, 245, 190};
  if (aniOrdinal < effectAniRecipes_.size() && !effectAniRecipes_[aniOrdinal].records.empty()) {
    eff.controller.emplace(effectAniRecipes_[aniOrdinal].records);
    eff.controller->start(false);
    (void)eff.controller->tick();
  }
  transientEffects_.push_back(std::move(eff));
  ++totalSummonBurstVisualsSpawned_;

  // Authentic Chaos.exe 0x00494ab0 case 8 (CREATESPELL): paired creation swirl
  // spawned alongside every SUMMON_CREATURE (41) at the same world location.
  ActiveTransientEffect createEff;
  createEff.slotId = nextTransientEffectSlot_++;
  createEff.generation = 1u;
  createEff.effectType = 8u; // CREATESPELL
  createEff.aniOrdinal = aniOrdinal;
  createEff.fine = {fx, fy, fz};
  createEff.cell = {
      std::clamp(creature.ai.position.x, 0, std::max(0, dims.x - 1)),
      std::clamp(creature.ai.position.y, 0, std::max(0, dims.y - 1)),
      std::clamp(creature.ai.position.z, 0, std::max(0, dims.z - 1))};
  createEff.ageTicks = 0u;
  createEff.maxTicks = 18u;
  createEff.emitLight = false;
  if (aniOrdinal < effectAniRecipes_.size() && !effectAniRecipes_[aniOrdinal].records.empty()) {
    createEff.controller.emplace(effectAniRecipes_[aniOrdinal].records);
    createEff.controller->start(false);
    (void)createEff.controller->tick();
  }
  transientEffects_.push_back(std::move(createEff));
  ++totalCreateSpellVisualsSpawned_;
}

void EncounterScene::spawnSmokeTrailEffect(
    game::Point fine, game::Point cell,
    const command_session::model::Extent &dims,
    unsigned spellId) {
  // Exact Chaos.exe 0x00494ab0 case 0x13 (SMOKETRAIL) effectani.cfg ordinals:
  //   0x44 (68 Sloth) -> ANI_89, 0x5d/0x62 (93/98 Arrow) -> ANI_40,
  //   0x5e (94 Stone) -> ANI_76, 0x60 (96 Quill) -> ANI_77,
  //   default (71 Fireball / 62 / 89) -> ANI_29.
  std::uint32_t aniOrdinal = 29u;
  switch (spellId) {
  case 68u: aniOrdinal = 89u; break;
  case 93u:
  case 98u: aniOrdinal = 40u; break;
  case 94u: aniOrdinal = 76u; break;
  case 96u: aniOrdinal = 77u; break;
  default:  aniOrdinal = 29u; break;
  }
  if (aniOrdinal >= effectAniRecipes_.size() || effectAniRecipes_[aniOrdinal].records.empty()) {
    if (29u < effectAniRecipes_.size() && !effectAniRecipes_[29u].records.empty())
      aniOrdinal = 29u;
  }
  const int maxFx = std::max(0, dims.x * 32 - 1);
  const int maxFy = std::max(0, dims.y * 32 - 1);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  ActiveTransientEffect eff;
  eff.slotId = nextTransientEffectSlot_++;
  eff.generation = 1u;
  eff.effectType = 19u; // SMOKETRAIL
  eff.aniOrdinal = aniOrdinal;
  eff.fine = {
      std::clamp(fine.x, 0, maxFx),
      std::clamp(fine.y, 0, maxFy),
      std::clamp(fine.z, 0, maxFz)};
  eff.cell = {
      std::clamp(cell.x, 0, std::max(0, dims.x - 1)),
      std::clamp(cell.y, 0, std::max(0, dims.y - 1)),
      std::clamp(cell.z, 0, std::max(0, dims.z - 1))};
  eff.ageTicks = 0u;
  eff.maxTicks = 10u;
  eff.emitLight = false;
  if (aniOrdinal < effectAniRecipes_.size() && !effectAniRecipes_[aniOrdinal].records.empty()) {
    eff.controller.emplace(effectAniRecipes_[aniOrdinal].records);
    eff.controller->start(false);
    (void)eff.controller->tick();
  }
  transientEffects_.push_back(std::move(eff));
  ++totalSmokeTrailVisualsSpawned_;
}

void EncounterScene::spawnExplosionEffect(
    game::Point fine, game::Point cell,
    const command_session::model::Extent &dims,
    bool largeExplosion) {
  // Exact Chaos.exe 0x004950b9: Effect 13 (EXPLODE) -> add $0x10 -> [ANI_1] (EFFECTS3 seq 7,
  // TRANSPARENT), matching Effect 45 (LARGE_EXPLOSION -> [ANI_56], EFFECTS3 seq 7).
  // Previously used ANI_6 (EFFECTS3 seq 0), which is a tall lingering flame pillar.
  std::uint32_t aniOrdinal = largeExplosion ? 56u : 1u;
  if (aniOrdinal >= effectAniRecipes_.size() || effectAniRecipes_[aniOrdinal].records.empty()) {
    if (1u < effectAniRecipes_.size() && !effectAniRecipes_[1u].records.empty())
      aniOrdinal = 1u;
  }
  const int maxFx = std::max(0, dims.x * 32 - 1);
  const int maxFy = std::max(0, dims.y * 32 - 1);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  const int fx = std::clamp(fine.x, 0, maxFx);
  const int fy = std::clamp(fine.y, 0, maxFy);
  const int fz = std::clamp(fine.z, 0, maxFz);

  ActiveTransientEffect eff;
  eff.slotId = nextTransientEffectSlot_++;
  eff.generation = 1u;
  eff.effectType = largeExplosion ? 45u : 13u;
  eff.aniOrdinal = aniOrdinal;
  eff.fine = {fx, fy, fz};
  eff.cell = {
      std::clamp(cell.x, 0, std::max(0, dims.x - 1)),
      std::clamp(cell.y, 0, std::max(0, dims.y - 1)),
      std::clamp(cell.z, 0, std::max(0, dims.z - 1))};
  eff.ageTicks = 0u;
  eff.maxTicks = largeExplosion ? 26u : 20u;
  eff.emitLight = true;
  eff.lightColor = largeExplosion ? render::Rgb8{255, 190, 92} : render::Rgb8{255, 152, 64};
  if (aniOrdinal < effectAniRecipes_.size() && !effectAniRecipes_[aniOrdinal].records.empty()) {
    eff.controller.emplace(effectAniRecipes_[aniOrdinal].records);
    eff.controller->start(false);
    (void)eff.controller->tick();
  }
  transientEffects_.push_back(std::move(eff));
  ++totalExplosionVisualsSpawned_;

  // Fiery ember burst particles complementing the authentic explosion sprite.
  if (pe32Particles_) {
    auto nextRand = [&]() -> std::uint32_t {
      pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
      return (pe32ParticleRng_ >> 16) & 0x7fffu;
    };
    auto randSigned = [&](int span) -> int {
      return span > 0 ? int(nextRand() % static_cast<std::uint32_t>(span * 2 + 1)) - span : 0;
    };
    const int count = largeExplosion ? 12 : 7;
    const render::Pe32SubTilePos origin{fx, fy, std::max(4, fz)};
    for (int k = 0; k < count; ++k) {
      const int vx = randSigned(largeExplosion ? 5 : 4);
      const int vy = randSigned(largeExplosion ? 5 : 4);
      const int vz = 2 + int(nextRand() % 5u);
      if (pe32Particles_->spawnSpellCastParticle(origin, vx, vy, vz, 52, 2u))
        ++totalPe32ParticlesSpawned_;
    }
  }
}

void EncounterScene::spawnBurySparkleCurtain(
    game::Point aimCell, unsigned radius,
    const command_session::model::Extent &dims) {
  // Exact PE32 Bury (SPELL_38, 0x0048d486 -> 0x004a02e0 -> Effect 0x2c -> 0x2d):
  // Spawns staggered 3D flood-fill volume of [ANI_51] (EFFECTS5 seq 8, SpritePrinter=TRANSPARENT)
  // blue/violet falling sparkles across the buried area, delayed outward by distance/2 ticks.
  constexpr std::uint32_t kBuryAniOrdinal = 51u;
  if (kBuryAniOrdinal >= effectAniRecipes_.size() ||
      effectAniRecipes_[kBuryAniOrdinal].records.empty() ||
      dims.x <= 0 || dims.y <= 0 || dims.z <= 0) {
    return;
  }
  const int r = std::clamp(int(radius), 2, 4);
  const int spanFx = dims.x * 32;
  const int spanFy = dims.y * 32;
  const int maxFz = std::max(0, dims.z * 16 - 1);
  auto wrapAxis = [](int v, int span) {
    int rem = v % span;
    return rem < 0 ? rem + span : rem;
  };
  const int maxDz = std::min(4, std::max(1, dims.z - 1 - std::max(0, aimCell.z)));
  std::size_t spawned = 0u;
  for (int dy = -r; dy <= r; ++dy) {
    for (int dx = -r; dx <= r; ++dx) {
      const int distSq = dx * dx + dy * dy;
      if (distSq > r * r + 2)
        continue;
      const int cx = wrapAxis(aimCell.x + dx, dims.x);
      const int cy = wrapAxis(aimCell.y + dy, dims.y);
      const int dist = int(std::lround(std::sqrt(double(distSq))));
      // Dense core + checkerboard outer columns keeps the curtain lush and within draw budgets.
      if (dist >= 3 && (((dx + dy) & 1) != 0))
        continue;
      for (int dz = 0; dz <= maxDz; ++dz) {
        if (dz > 0 && dist >= 2 && (((dx + dy + dz) & 1) != 0))
          continue;
        const int cz = std::clamp(aimCell.z + dz, 0, dims.z - 1);
        const int jitterX = ((dx * 11 + dy * 7 + dz * 13) % 9) - 4;
        const int jitterY = ((dx * 5 - dy * 9 + dz * 7) % 9) - 4;
        ActiveTransientEffect eff;
        eff.slotId = nextTransientEffectSlot_++;
        eff.generation = 1u;
        eff.effectType = 45u; // PE32 Effect 0x2d (LARGE_EXPLOSION) after 0x2c delay
        eff.aniOrdinal = kBuryAniOrdinal;
        eff.fine = {
            wrapAxis(cx * 32 + 16 + jitterX, spanFx),
            wrapAxis(cy * 32 + 16 + jitterY, spanFy),
            std::clamp(cz * 16 + 12, 0, maxFz)};
        eff.cell = {cx, cy, cz};
        eff.ageTicks = 0u;
        eff.maxTicks = 32u;
        eff.delayTicks = static_cast<std::uint32_t>(dist / 2 + (dz > 0 ? 1 : 0));
        eff.emitLight = (dx == 0 && dy == 0 && dz == 0);
        eff.lightColor = render::Rgb8{124, 154, 255};
        eff.controller.emplace(effectAniRecipes_[kBuryAniOrdinal].records);
        if (eff.delayTicks == 0u) {
          eff.controller->start(false);
          (void)eff.controller->tick();
        }
        transientEffects_.push_back(std::move(eff));
        ++spawned;
        if (spawned >= 110u)
          break;
      }
      if (spawned >= 110u)
        break;
    }
    if (spawned >= 110u)
      break;
  }
  if (spawned > 0u)
    ++totalBuryBurstVisualsSpawned_;
}

void EncounterScene::advanceTransientEffects(std::uint32_t dt) {
  if (dt == 0u || transientEffects_.empty())
    return;
  for (std::uint32_t step = 0u; step < dt; ++step) {
    for (auto it = transientEffects_.begin(); it != transientEffects_.end();) {
      if (it->delayTicks > 0u) {
        --it->delayTicks;
        if (it->delayTicks == 0u && it->controller) {
          it->controller->start(false);
          (void)it->controller->tick();
        }
        ++it;
        continue;
      }
      ++it->ageTicks;
      bool finished = (it->ageTicks >= it->maxTicks);
      if (it->controller) {
        const std::int32_t ev = it->controller->tick();
        if (ev == 1 || !it->controller->state().forward.active)
          finished = true;
      }
      if (finished)
        it = transientEffects_.erase(it);
      else
        ++it;
    }
  }
}

void EncounterScene::populateTransientEffectBindings(
    NativeSceneSourceBindings &activeBindings,
    const command_session::Continuation &state) const {
  activeBindings.transientEffectVisuals.clear();
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const bool hasVis =
      inWorldFogOfWar_ &&
      currentVisibility_.size() == std::size_t(dims.x) * std::size_t(dims.y);
  auto cellExplored = [&](int cx, int cy) -> bool {
    if (!hasVis)
      return true;
    if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
      return false;
    return currentVisibility_[std::size_t(cy) * std::size_t(dims.x) + std::size_t(cx)] > 0u;
  };

  // 1. One-shot event bursts (SUMMON_CREATURE ANI_14..19, EXPLODE ANI_6, LARGE_EXPLOSION ANI_56, Bury ANI_51).
  for (const auto &eff : transientEffects_) {
    if (eff.delayTicks > 0u || eff.aniOrdinal >= effectAniRecipes_.size())
      continue;
    const auto &rec = effectAniRecipes_[eff.aniOrdinal];
    if (!rec.registeredInSession || !eff.controller ||
        !eff.controller->state().forward.displayedRecord.has_value())
      continue;
    if (!cellExplored(eff.cell.x, eff.cell.y))
      continue;
    NativeSceneSourceBindings::TransientEffectSpriteVisual vis;
    vis.slotId = eff.slotId;
    vis.generation = eff.generation;
    vis.effectType = eff.effectType;
    vis.fine = eff.fine;
    vis.resource = rec.resource;
    vis.sequence = rec.sequence;
    vis.printer = rec.printer;
    if (!effectTypeCatalog_.effects.empty()) {
      const auto meta =
          render::resolveEffectRenderMetadata(eff.effectType, effectTypeCatalog_, 16);
      vis.lit = meta.lightSourceAffected;
    } else {
      vis.lit = (rec.printer == 31u || eff.effectType == 19u);
    }
    vis.continuation = eff.controller->state();
    activeBindings.transientEffectVisuals.push_back(std::move(vis));
  }

  // 2. Open campaign mission portals now render via authentic Chaos.exe Terrain 0x16e
  //    stone pedestal + Effect 0x4e (ANI_95, Effects10.ani seq 2) + 4-quadrant
  //    Effect 0x3f (ANI_68, Effects8.ani seq 1..4) in prepareSharedTerrain() and
  //    applyPortalVisualEffects().

  // 2b. Authentic Chaos.exe artifact pickup, food eating, and teleport-to-wizard visuals
  //     (Effect 38 EAT_FOOD, Effect 39 OBJECT_TELEPORT, Effect 55 ARTIFACT_TELEPORT, Effect 88 wizard pickup).
  const unsigned baseTransientSlot =
      (state.native.wizards ? unsigned(state.native.wizards->effects.size()) : 0u) +
      unsigned(state.native.projectiles.size()) + 4096u;
  for (const auto &[pickupId, pv] : activePickupVisuals_) {
    (void)pickupId;
    if (pv.followedSlot >= state.world.creatures.size())
      continue;
    const auto &actor = state.world.creatures[pv.followedSlot];
    if (!actor.ai.active || actor.ai.health == 0u)
      continue;
    // Match Chaos.exe 0x004982b6 / 0x00498566: hide overhead pickup when actor is invisible to player.
    if (!actorVisibleToLocal(state, pv.followedSlot)) {
      continue;
    }
    const bool inTeleportFlash =
        (pv.phase == encounter::ArtifactPickupPhase::teleportOut ||
         pv.phase == encounter::ArtifactPickupPhase::teleportIn);
    if (inTeleportFlash && artifactTeleportRecipe_ &&
        artifactTeleportRecipe_->registeredInSession &&
        pv.teleportController &&
        pv.teleportController->state().forward.displayedRecord.has_value()) {
      NativeSceneSourceBindings::TransientEffectSpriteVisual vis;
      vis.slotId = pv.slotId;
      vis.generation = pv.generation;
      vis.effectType = 55u; // ARTIFACT_TELEPORT
      vis.fine = pv.fine;
      vis.resource = artifactTeleportRecipe_->resource;
      vis.sequence = artifactTeleportRecipe_->sequence;
      vis.printer = artifactTeleportRecipe_->printer;
      vis.lit = false;
      vis.continuation = pv.teleportController->state();
      const SceneIdentity sid{game::Family::missileEffect, baseTransientSlot + pv.slotId,
                              pv.generation};
      activeBindings.previousFinePositions[sid] = {pv.prevFine.x, pv.prevFine.y, pv.prevFine.z};
      activeBindings.transientEffectVisuals.push_back(std::move(vis));
      continue;
    }
    const LoadedEffectAniRecipe *rec = nullptr;
    if (pv.kind == encounter::ArtifactPickupKind::eatFood) {
      if (auto it = foodEatRecipes_.find(pv.objectType); it != foodEatRecipes_.end())
        rec = &it->second;
    }
    if (!rec) {
      if (auto it = objectPickupRecipes_.find(pv.objectType); it != objectPickupRecipes_.end())
        rec = &it->second;
    }
    if (!rec || !rec->registeredInSession || !pv.controller ||
        !pv.controller->state().forward.displayedRecord.has_value()) {
      continue;
    }
    NativeSceneSourceBindings::TransientEffectSpriteVisual vis;
    vis.slotId = pv.slotId;
    vis.generation = pv.generation;
    vis.effectType = static_cast<std::uint32_t>(pv.kind);
    vis.fine = pv.fine;
    vis.resource = rec->resource;
    vis.sequence = rec->sequence;
    vis.printer = rec->printer;
    vis.lit = (rec->printer == 31u);
    vis.continuation = pv.controller->state();
    const SceneIdentity sid{game::Family::missileEffect, baseTransientSlot + pv.slotId,
                            pv.generation};
    activeBindings.previousFinePositions[sid] = {pv.prevFine.x, pv.prevFine.y, pv.prevFine.z};
    activeBindings.transientEffectVisuals.push_back(std::move(vis));
  }

  // 3. Occupied Places of Power are rendered natively via applyPowerPointChargeEffects
  //    using authentic Chaos.exe Effect Type 0x11 (0x494ab0 case 0x11 -> [ANI_62],
  //    EFFECTS5 seq 6, SpritePrinter = TRANSPARENT 4-pass blend).
}

void EncounterScene::updatePrintFxTracker(const command_session::Continuation &state) {
  const std::uint32_t dt =
      state.native.tick > lastPrintFxTick_
          ? std::min<std::uint32_t>(state.native.tick - lastPrintFxTick_, 64u)
          : 0u;
  lastPrintFxTick_ = state.native.tick;

  if (!bindings_.enableStatusPrintFx) {
    activePrintFx_.clear();
  } else {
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
      if (it->second.finished || expiredFlash)
        it = activePrintFx_.erase(it);
      else
        ++it;
    }
  }

  auto nextRand = [&]() -> std::uint32_t {
    pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
    return (pe32ParticleRng_ >> 16) & 0x7fffu;
  };
  auto randSigned = [&](int span) -> int {
    if (span <= 0)
      return 0;
    return int(nextRand() % static_cast<std::uint32_t>(span * 2 + 1)) - span;
  };
  auto spawnBloodBurst = [&](const command_session::model::AutonomousCreature &creature,
                             int baseCount) {
    if (!pe32Particles_ || pe32VfxConfig_.bloodLevel <= 0 || baseCount <= 0)
      return;
    const int count = std::clamp((baseCount * pe32VfxConfig_.bloodLevel + 50) / 100, 1, 12);
    const render::Pe32SubTilePos origin{
        creature.finePosition.x,
        creature.finePosition.y,
        std::max(4, creature.finePosition.z + 8)};
    for (int k = 0; k < count; ++k) {
      const int vx = randSigned(4);
      const int vy = randSigned(4);
      const int vz = 2 + int(nextRand() % 5u);
      if (pe32Particles_->spawnBloodOrGore(origin, vx, vy, vz, creature.ai.slot + k))
        ++totalPe32ParticlesSpawned_;
    }
  };
  auto spawnCastBurst = [&](const command_session::model::AutonomousCreature &caster,
                            int count, std::uint32_t colorTag) {
    if (!pe32Particles_ || count <= 0)
      return;
    const render::Pe32SubTilePos origin{
        caster.finePosition.x,
        caster.finePosition.y,
        std::max(8, caster.finePosition.z + 12)};
    const int speed = std::max(1, pe32VfxConfig_.castSpeed);
    for (int k = 0; k < count; ++k) {
      const int vx = randSigned(speed);
      const int vy = randSigned(speed);
      const int vz = 1 + int(nextRand() % 4u);
      if (pe32Particles_->spawnSpellCastParticle(origin, vx, vy, vz, 64, colorTag))
        ++totalPe32ParticlesSpawned_;
    }
  };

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

  // Sync authentic Chaos.exe artifact pickup / eat / teleport-to-wizard visual controllers
  // (Effects6 Data1 pickup seq, Effects6 171+foodId eat seq, Effects5 seq 3 teleport sparkle).
  {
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
                      origin, randSigned(3), randSigned(3), 1 + int(nextRand() % 3u), 32, 0u)) {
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

  std::set<std::tuple<int, int, int>> explodedCellsThisTick;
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
        if (bindings_.enableStatusPrintFx)
          activePrintFx_[id] = render::startPrintFx(render::PrintFxId::summon);
        const bool isWizardType =
            (a.type == 0u || a.type == 24u || a.type == 25u || a.type == 26u);
        if (!isWizardType)
          spawnSummonBurstEffect(creature, state);
        if (dt > 0u)
          spawnCastBurst(creature, std::max(2, pe32VfxConfig_.particlesPerFrame),
                         static_cast<std::uint32_t>(a.owner & 3));
      } else if (prev.owner >= 0 && prev.owner != a.owner) {
        if (bindings_.enableStatusPrintFx)
          activePrintFx_[id] = render::startPrintFx(render::PrintFxId::subvert);
        if (dt > 0u)
          spawnCastBurst(creature, std::min(6, std::max(2, pe32VfxConfig_.subvertFailParticles / 5)),
                         2u);
      } else if (std::abs(a.position.x - prev.position.x) +
                     std::abs(a.position.y - prev.position.y) >= 4) {
        if (bindings_.enableStatusPrintFx)
          activePrintFx_[id] = render::startPrintFx(render::PrintFxId::reappearTeleport);
        if (dt > 0u)
          spawnCastBurst(creature, std::max(2, pe32VfxConfig_.particlesPerFrame), 0u);
      } else if (i < state.maintenance.size() && state.maintenance[i].status8cd == -1) {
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
          spawnBloodBurst(creature, 3);
      }
    } else if (prev.active && !nowAlive && a.health == 0) {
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
          spawnBloodBurst(creature, 8);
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
              nextRand() ^ (i * 2654435761u)});
        }
      }
    }
    trackedActors_[i] = TrackedActorVisual{
        nowAlive, a.health, a.owner,
        game::Point{a.position.x, a.position.y, a.position.z}};
  }

  // Track extended wizard effects & creature projectiles to spawn authentic
  // EXPLODE (E13 ANI_6) / LARGE_EXPLOSION (E45 ANI_56) bursts on impact/resolution.
  {
    std::map<std::pair<unsigned, unsigned>, TrackedExtendedEffectVisual> nextExtended;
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
                              int(ef.placement.units[2]) +
                                  (ex.kind == command_session::NativeExtendedEffectKind::areaProjectile ? 16 : 0)}
                : game::Point{ex.aim.x * 32 + 16, ex.aim.y * 32 + 16, ex.aim.z * 16 + 16};
        const game::Point cell{
            isMovingProj ? (int(ef.placement.units[0]) >> 5) : ex.aim.x,
            isMovingProj ? (int(ef.placement.units[1]) >> 5) : ex.aim.y,
            isMovingProj ? (int(ef.placement.units[2]) >> 4) : ex.aim.z};
        const auto prevIt = trackedExtendedEffects_.find(key);
        const bool alreadyExploded = prevIt != trackedExtendedEffects_.end() && prevIt->second.explosionSpawned;
        bool explodedNow = alreadyExploded;
        if (!explodedNow && (ef.spell == 79u || ef.spell == 90u) && ex.resolved) {
          if (explodedCellsThisTick.insert({cell.x, cell.y, cell.z}).second)
            spawnExplosionEffect(fine, cell, state.world.dimensions, true);
          explodedNow = true;
        } else if (!explodedNow && ef.spell == 38u &&
                   ex.kind == command_session::NativeExtendedEffectKind::terrainEdit &&
                   ex.resolved) {
          spawnBurySparkleCurtain(game::Point{ex.aim.x, ex.aim.y, ex.aim.z},
                                  ex.radius, state.world.dimensions);
          explodedNow = true;
        } else if (ef.spell == 34u && prevIt != trackedExtendedEffects_.end() &&
                   ex.appliedCount > prevIt->second.appliedCount) {
          spawnExplosionEffect(fine, cell, state.world.dimensions, true);
        }
        // Spawn PE32 3D fractal midpoint-displacement lightning bolts (0x004e08a0 /
        // 0x00491810 sky strike & 0x004918b0 entity arc) for Lightning (72),
        // Chain Lightning (87), Storm Lightning (88), and Bolt Lightning (100).
        if (pe32Lightning_) {
          auto cellToSub = [](const command_session::model::Cell &c) -> render::Pe32SubTilePos {
            return {c.x * 32 + 16, c.y * 32 + 16, std::max(0, c.z * 16 + 12)};
          };
          auto lightningRng = [&]() -> std::uint32_t {
            pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
            return pe32ParticleRng_;
          };
          const bool newlySeen = (prevIt == trackedExtendedEffects_.end());
          const unsigned prevApplied = newlySeen ? 0u : prevIt->second.appliedCount;
          const std::size_t prevTrail = newlySeen ? 0u : prevIt->second.trailCount;
          if (ex.kind == command_session::NativeExtendedEffectKind::lightning) {
            if (ef.spell == 72u && (newlySeen || ex.appliedCount > prevApplied)) {
              const auto impactCell =
                  (ex.target < state.world.creatures.size())
                      ? state.world.creatures[ex.target].ai.position
                      : ex.aim;
              if (pe32Lightning_->spawnSkyStrike(cellToSub(impactCell), 4, true, lightningRng))
                ++totalPe32LightningBoltsSpawned_;
            } else if ((ef.spell == 87u || ef.spell == 100u) &&
                       (newlySeen || ex.trailCells.size() > prevTrail ||
                        ex.appliedCount > prevApplied)) {
              if (!ex.trailCells.empty()) {
                const std::size_t startIdx = newlySeen ? 0u : prevTrail;
                for (std::size_t ti = startIdx; ti < ex.trailCells.size(); ++ti) {
                  const auto fromCell = (ti == 0u) ? ex.origin : ex.trailCells[ti - 1u];
                  const auto toCell = ex.trailCells[ti];
                  if (pe32Lightning_->spawnEntityArc(
                          cellToSub(fromCell), cellToSub(toCell), 5, 0, 0, 0, 4, 32, lightningRng)) {
                    ++totalPe32LightningBoltsSpawned_;
                  }
                }
              } else if (newlySeen) {
                if (pe32Lightning_->spawnEntityArc(
                        cellToSub(ex.origin), cellToSub(ex.aim), 5, 0, 0, 0, 4, 32, lightningRng)) {
                  ++totalPe32LightningBoltsSpawned_;
                }
              }
            }
          } else if (ex.kind == command_session::NativeExtendedEffectKind::bombardment &&
                     ef.spell == 88u &&
                     ((newlySeen && ex.appliedCount > 0u) || ex.appliedCount > prevApplied)) {
            const auto strikeCell = ex.trailCells.empty() ? ex.aim : ex.trailCells.back();
            if (pe32Lightning_->spawnSkyStrike(cellToSub(strikeCell), 5, true, lightningRng))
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
        } else if (dt > 0u &&
                   ex.kind == command_session::NativeExtendedEffectKind::castDelivery &&
                   ef.placement.active && pe32Particles_) {
          // Emit trailing magic sparkles for AGENT3 (LOF_PARTICLE) and THROWCAST/STRAIGHTCAST orbs.
          const bool isAgent3 = (ex.hopsRemaining == 30u);
          const std::uint32_t colorTag =
              (ef.spell == 50u || ef.spell == 91u || ef.spell == 92u) ? 0u
              : (ef.spell == 33u || ef.spell == 52u || ef.spell == 58u) ? 2u
                                                                        : 1u;
          const int sparks = isAgent3 ? 4 : 1;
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
    for (const auto &[key, prev] : trackedExtendedEffects_) {
      if (nextExtended.find(key) != nextExtended.end() || prev.explosionSpawned)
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
      const game::Point fine{int(pr.placement.units[0]), int(pr.placement.units[1]), int(pr.placement.units[2]) + 16};
      const game::Point cell{int(pr.placement.position[0]), int(pr.placement.position[1]), int(pr.placement.position[2])};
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
      if (nextProj.find(key) != nextProj.end())
        continue;
      if (prev.spell == 99u) { // Fire Attack (Hellhound / Dragon)
        spawnExplosionEffect(prev.fine, prev.cell, state.world.dimensions, false);
      }
    }
    trackedCreatureProjectiles_ = std::move(nextProj);
  }

  // Emit PE32 spell-cast particles for active wizard cast windups / new casts and
  // orbiting Pest Flies for active Pestilence (spell 65) hazards, then step 20 Hz pool.
  if (pe32Particles_ && dt > 0u) {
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
          spawnCastBurst(wiz, std::min(pe32VfxConfig_.particlesPerFrame, 4), alignTag);
        } else if (castIncremented && pe32VfxConfig_.particlesPerFrame > 0) {
          spawnCastBurst(wiz, std::min(pe32VfxConfig_.particlesPerFrame, 4), alignTag);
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
              anchor.x + randSigned(16),
              anchor.y + randSigned(16),
              std::max(4, anchor.z + randSigned(6))};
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
                  origin, randSigned(3), randSigned(3), 2 + int(nextRand() % 3u), 38, 1u))
            ++totalPe32ParticlesSpawned_;
        }
      }
      pe32Particles_->pruneKindNotInTags(render::Pe32ParticleKind::pestFly, activePestTags);
    }
    for (std::uint32_t s = 0; s < dt; ++s)
      (void)pe32Particles_->stepTick();
  }

  // Exact PE32 Phase 16 (Magic Mist 0x00534380), Phase 17a (Animated Map Tiles 0x004f2e20),
  // and Phase 17b (Places-of-Power 15x8 timer matrix 0x004f3900).
  if (dt > 0u) {
    if (pe32MagicMist_ && state.native.wizards) {
      for (const auto &eff : state.native.wizards->effects) {
        if (!eff.active || !eff.extended)
          continue;
        if (eff.spell == 47u || eff.spell == 65u) {
          const int rad = std::clamp<int>(static_cast<int>(eff.extended->radius), 1, 5);
          const int z0 = std::clamp<int>(eff.extended->aim.z, 0, std::max(0, state.world.dimensions.z - 1));
          const int z1 = std::min<int>(z0 + 2, std::max(0, state.world.dimensions.z - 1));
          pe32MagicMist_->stampDisk(
              eff.extended->aim.x, eff.extended->aim.y, rad, 16u,
              static_cast<std::int8_t>(z0), static_cast<std::int8_t>(z1));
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
    if (encounterProfile_) {
      const auto sites = encounter::realmPowerSites(state, *encounterProfile_);
      if (powerSiteEffects_.size() != sites.size())
        powerSiteEffects_.assign(sites.size(), PowerSiteEffectState{});
      if (powerPointChargeVisual_) {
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
          if (!occupied && cellVisible && dt > 0u && state.native.tick >= 150u &&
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
    }
  }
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
