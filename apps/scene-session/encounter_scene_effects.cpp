#include "encounter_scene.hpp"
#include "../../game/simulation/pe32_blast_wave.hpp"
#include "../../game/simulation/pe32_spell_parity.hpp"
#include "../native-encounter/encounter_combat_api.hpp"
#include "../native-encounter/encounter_cues.hpp"
#include "../native-encounter/spell_catalog.hpp"
#include "../../reconstruction/rendering/effect_animation_selection.hpp"
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace mnm::scene {
namespace {

// Exact Chaos.exe 0x004eac10 (approxDist3D): sorts (|a|, |b|, |c|) into
// hi >= mid >= lo and returns 2*hi + mid + lo.
int pe32ApproxDist3D(int a, int b, int c) noexcept {
  a = std::abs(a);
  b = std::abs(b);
  c = std::abs(c);
  if (a < b) std::swap(a, b);
  if (b < c) std::swap(b, c);
  if (a < b) std::swap(a, b);
  return a * 2 + b + c;
}

} // namespace

void EncounterScene::syncActivePrintFxBindings() {
  bindings_.activePrintFxSteps.clear();
  if (!bindings_.enableStatusPrintFx || activePrintFx_.empty())
    return;
  for (const auto &[id, playback] : activePrintFx_) {
    if (const auto *step = render::currentPrintFxStep(playback, printFxCatalog_))
      bindings_.activePrintFxSteps[id] = *step;
  }
}

void EncounterScene::syncPe32MagicMistFromState(const command_session::Continuation &state) {
  if (!pe32MagicMist_ || !state.native.wizards)
    return;
  const auto &wiz = *state.native.wizards;
  const auto dims = state.world.dimensions;
  const int maxZ = std::max(0, dims.z - 1);
  for (std::size_t ei = 0u; ei < wiz.effects.size(); ++ei) {
    const auto &eff = wiz.effects[ei];
    if (!eff.active || !eff.extended || eff.spell != 77u)
      continue;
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
    if (mission_) {
      for (const auto &seg : mission_->savedLightningSegments()) {
        render::Pe32LightningPoolSegment ps;
        ps.seg = {seg.x0, seg.y0, seg.z0, seg.x1, seg.y1, seg.z1};
        ps.remainingTicks = seg.remainingTicks;
        ps.style = seg.style;
        ps.param20 = seg.param20;
        ps.param24 = seg.param24;
        (void)pe32Lightning_->restoreSegment(ps);
      }
    }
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
  trackedManaSprites_.clear();
  manaSpritesSeeded_ = false;
  powerSiteEffects_.clear();
  portalVisualStates_.clear();
  activePortalRings_.clear();
  nextPortalRingSlot_ = 62000u;
  if (mission_) {
    const std::size_t maxRingFrames =
        portalRingVisual_ ? portalRingVisual_->quadrants[0].size() : 61u;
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
      if (portal.entryStarted && portal.entryElapsedTicks < maxRingFrames) {
        ActivePortalRingEffect ring;
        ring.slotBase = nextPortalRingSlot_;
        nextPortalRingSlot_ += 4u;
        if (nextPortalRingSlot_ >= 63000u)
          nextPortalRingSlot_ = 62000u;
        ring.eventId = portal.eventId;
        ring.cell = st.cell;
        ring.frameIndex = portal.entryElapsedTicks;
        activePortalRings_.push_back(ring);
      }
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
  pe32SavedShroudApplied_ = false;
  pe32FowDriver_.reset();
  consumedIlluminationStamps_ = 0u;
  wizardDeathEffects_.clear();
  wizardDeathFireworks_.clear();
  nextWizardDeathSlot_ = 1u;
  deathFinaleTicks_ = 0u;
  transientEffects_.clear();
  nextTransientEffectSlot_ = 1u;
  if (mission_ && !mission_->savedBlastSparkles().empty()) {
    constexpr std::uint32_t kBuryAniOrdinal = 51u;
    if (kBuryAniOrdinal < effectAniRecipes_.size() &&
        !effectAniRecipes_[kBuryAniOrdinal].records.empty()) {
      const auto dims = state.world.dimensions;
      const int maxFx = std::max(0, dims.x * 32 - 1);
      const int maxFy = std::max(0, dims.y * 32 - 1);
      const int maxFz = std::max(0, dims.z * 16 - 1);
      std::uint32_t fallbackSourceSlot = UINT32_MAX;
      if (state.native.wizards) {
        for (const auto &hw : state.native.wizards->holyWaterNodes) {
          if (hw.source < state.world.creatures.size()) {
            fallbackSourceSlot = hw.source;
            break;
          }
        }
      }
      for (const auto &sp : mission_->savedBlastSparkles()) {
        if (transientEffects_.size() >= 2500u)
          break;
        ActiveTransientEffect eff;
        eff.slotId = nextTransientEffectSlot_++;
        eff.generation = 1u;
        eff.effectType = 45u; // PE32 Effect 0x2d ([FXA_45]: LightSourceDiameter = 0)
        eff.aniOrdinal = kBuryAniOrdinal;
        eff.cell = {std::clamp(sp.cell.x, 0, std::max(0, dims.x - 1)),
                    std::clamp(sp.cell.y, 0, std::max(0, dims.y - 1)),
                    std::clamp(sp.cell.z, 0, std::max(0, dims.z - 1))};
        // Exact Chaos.exe Effect::Render (0x004f9331): ET 44/45 stores tile-corner
        // fine coords (tileX*32, tileY*32, tileZ*16) and projects relative to
        // visit->anchorY (session_compose_entities.cpp subtracts 16px for ET 45).
        // Normalize legacy pre-fix +16 center-offset checkpoints back to tile-corner.
        const bool hasSavedFine = (sp.fine.x != 0 || sp.fine.y != 0 || sp.fine.z != 0);
        const bool legacyCentered =
            hasSavedFine &&
            sp.fine.x == eff.cell.x * 32 + 16 &&
            sp.fine.y == eff.cell.y * 32 + 16;
        eff.fine = hasSavedFine
            ? game::Point{std::clamp(legacyCentered ? eff.cell.x * 32 : sp.fine.x, 0, maxFx),
                          std::clamp(legacyCentered ? eff.cell.y * 32 : sp.fine.y, 0, maxFy),
                          std::clamp(sp.fine.z, 0, maxFz)}
            : game::Point{std::clamp(eff.cell.x * 32, 0, maxFx),
                          std::clamp(eff.cell.y * 32, 0, maxFy),
                          std::clamp(eff.cell.z * 16, 0, maxFz)};
        eff.ageTicks = 0u;
        eff.maxTicks = 32u;
        eff.delayTicks = sp.delayTicks;
        eff.sourceSlot = fallbackSourceSlot;
        eff.emitLight = false;
        eff.lightColor = render::Rgb8{124, 154, 255};
        eff.controller.emplace(effectAniRecipes_[kBuryAniOrdinal].records);
        if (eff.delayTicks == 0u) {
          eff.controller->start(false);
          bool ended = false;
          // Exact Chaos.exe Anim::Load (0x00465370): frameIndex is pc directly;
          // start(false) already displays record 0 at pc=0.
          const unsigned steps = std::min<unsigned>(sp.startFrame, 30u);
          for (unsigned k = 0u; k < steps; ++k) {
            if (eff.controller->tick() == 1 || !eff.controller->state().forward.active) {
              ended = true;
              break;
            }
          }
          if (ended || !eff.controller->state().forward.displayedRecord.has_value())
            continue;
          eff.ageTicks = sp.startFrame;
        }
        transientEffects_.push_back(std::move(eff));
      }
    }
  }
  activePickupVisuals_.clear();
  nextPickupVisualSlot_ = 30000u;
  trackedExtendedEffects_.clear();
  lastSeenEffectImpactSeq_ = 0u;
  lastSeenBlastSparkleCueSeq_ = 0u;
  lastExplosionFine_.reset();
  for (const auto &imp : encounter::effectImpacts(state))
    lastSeenEffectImpactSeq_ = std::max(lastSeenEffectImpactSeq_, imp.seq);
  for (const auto &cue : encounter::simulationCues(state))
    lastSeenBlastSparkleCueSeq_ = std::max(lastSeenBlastSparkleCueSeq_, cue.seq);
  trackedCreatureProjectiles_.clear();
  totalSummonBurstVisualsSpawned_ = 0u;
  totalCreateSpellVisualsSpawned_ = 0u;
  totalExplosionVisualsSpawned_ = 0u;
  totalSmokeTrailVisualsSpawned_ = 0u;
  totalBuryBurstVisualsSpawned_ = 0u;
  totalFloatingNumberDigitsSpawned_ = 0u;
  if (mission_ && mission_->hasOwnerMarkerColors())
    bindings_.ownerMarkerColors = mission_->ownerMarkerColors();
  bindings_.savedWorldCounter = mission_ ? mission_->savedWorldCounter() : 0u;
  const int localOwner =
      (state.world.localOwner >= 0 && state.world.localOwner < 8) ? state.world.localOwner : 0;
  for (unsigned i = 0; i < state.world.creatures.size(); ++i) {
    const auto &creature = state.world.creatures[i];
    const auto &a = creature.ai;
    const bool alive = a.active && a.health > 0;
    trackedActors_[i] = TrackedActorVisual{
        alive, a.health, a.owner,
        game::Point{a.position.x, a.position.y, a.position.z}};
    if (!alive || !bindings_.enableStatusPrintFx ||
        i >= state.generations.size() || state.generations[i] == 0u) {
      continue;
    }
    const SceneIdentity id{game::Family::creature, i, state.generations[i]};
    bool seededFromSaved = false;
    if (mission_) {
      const auto &savedPfx = mission_->savedCreaturePrintFx();
      if (const auto it = savedPfx.find(i); it != savedPfx.end() && it->second.programId > 0u) {
        if (const auto *prog = printFxCatalog_.find(it->second.programId);
            prog && !prog->steps.empty()) {
          render::PrintFxPlaybackState st = render::startPrintFx(it->second.programId);
          st.stepIndex = std::min<std::size_t>(it->second.stepIndex, prog->steps.size() - 1u);
          st.stepTick = it->second.stepTick;
          activePrintFx_[id] = st;
          seededFromSaved = true;
        }
      }
    }
    if (!seededFromSaved) {
      if (i < state.maintenance.size() && state.maintenance[i].status8cd < 0) {
        activePrintFx_[id] = render::startPrintFx(render::PrintFxId::unsummon);
      } else if (creature.block7c != 0u && a.owner == localOwner) {
        activePrintFx_[id] = render::startPrintFx(
            a.type == 13u ? render::PrintFxId::illusionWraith : render::PrintFxId::illusionNormal);
      }
    }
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
      if (ef.placement.type == 22u && ex.hopsRemaining == 22u &&
          dims.x > 0 && dims.y > 0 && dims.z > 0) {
        // Restore in-flight ET 22 WIZARD_DIE ([FXA_22] LightSourceDiameter = 10 + Effects9.ani)
        // visual controller on .sav load / re-anchor.
        const int maxFx = std::max(0, dims.x * 32 - 1);
        const int maxFy = std::max(0, dims.y * 32 - 1);
        const int maxFz = std::max(0, dims.z * 16 - 1);
        ActiveWizardDeathEffect wEff;
        wEff.slotId = nextWizardDeathSlot_++;
        wEff.generation = 1u;
        wEff.cell = cell;
        const int wfx = ef.placement.active ? int(ef.placement.units[0]) : (cell.x * 32 + 16);
        const int wfy = ef.placement.active ? int(ef.placement.units[1]) : (cell.y * 32 + 16);
        const int wfz = ef.placement.active ? int(ef.placement.units[2]) : (cell.z * 16 + 48);
        wEff.fine = {
            std::clamp(wfx, 0, maxFx),
            std::clamp(wfy, 0, maxFy),
            std::clamp(wfz, 0, maxFz)};
        const std::uint32_t age =
            (state.native.tick >= ex.appliedCount) ? (state.native.tick - ex.appliedCount) : 0u;
        wEff.ageTicks = age;
        if (!wizardDieRecords_.empty()) {
          wEff.controller.emplace(wizardDieRecords_);
          wEff.controller->start(false);
          bool done = false;
          for (std::uint32_t f = 0u; f <= std::min<std::uint32_t>(age, 36u); ++f) {
            if (wEff.controller->tick() == -1) {
              done = true;
              break;
            }
          }
          if (!done)
            wizardDeathEffects_.push_back(std::move(wEff));
        } else {
          wizardDeathEffects_.push_back(std::move(wEff));
        }
      }
    }
    // Restore in-flight Disenchant (SPELL_43, ET 44/45) [ANI_48] (EFFECTS1 seq 13)
    // BlastWave sparkle curtain directly from saved/restored disenchantNodes on .sav
    // load or re-anchor (exact Chaos.exe 0x00489200: spell 43 -> ANI_48, spell 38 -> ANI_51).
    std::uint32_t disenchantAniOrdinal = 48u;
    if (disenchantAniOrdinal >= effectAniRecipes_.size() ||
        effectAniRecipes_[disenchantAniOrdinal].records.empty()) {
      disenchantAniOrdinal = 51u;
    }
    if (!state.native.wizards->disenchantNodes.empty() &&
        disenchantAniOrdinal < effectAniRecipes_.size() &&
        !effectAniRecipes_[disenchantAniOrdinal].records.empty() &&
        dims.x > 0 && dims.y > 0 && dims.z > 0) {
      const int spanFx = dims.x * 32;
      const int spanFy = dims.y * 32;
      const int maxFz = std::max(0, dims.z * 16 - 1);
      auto wrapAxis = [](int v, int span) {
        int rem = v % span;
        return rem < 0 ? rem + span : rem;
      };
      std::size_t seeded = 0u;
      for (const auto &node : state.native.wizards->disenchantNodes) {
        if (seeded >= 1875u || transientEffects_.size() >= 4096u)
          break;
        const std::uint32_t ticksUntilFire =
            node.fireTick > state.native.tick ? (node.fireTick - state.native.tick) : 0u;
        const int cx = wrapAxis(node.cell.x, dims.x);
        const int cy = wrapAxis(node.cell.y, dims.y);
        const int cz = std::clamp(node.cell.z, 0, dims.z - 1);
        ActiveTransientEffect eff;
        eff.slotId = nextTransientEffectSlot_++;
        eff.generation = 1u;
        eff.effectType = 45u; // PE32 Effect 0x2d ([FXA_45]: LightSourceDiameter = 0)
        eff.aniOrdinal = disenchantAniOrdinal;
        eff.fine = {
            wrapAxis(cx * 32, spanFx),
            wrapAxis(cy * 32, spanFy),
            std::clamp(cz * 16, 0, maxFz)};
        eff.cell = {cx, cy, cz};
        eff.maxTicks = 32u;
        eff.emitLight = false;
        eff.lightColor = render::Rgb8{124, 154, 255};
        if (node.owner < state.native.wizards->controllers.size()) {
          const unsigned casterActor = state.native.wizards->controllers[node.owner].actor;
          if (casterActor < state.world.creatures.size())
            eff.sourceSlot = casterActor;
        }
        eff.controller.emplace(effectAniRecipes_[disenchantAniOrdinal].records);
        if (ticksUntilFire > 13u) {
          // Still waiting in ET 44 warmup before transitioning into ET 45 [ANI_48].
          eff.ageTicks = 0u;
          eff.delayTicks = ticksUntilFire - 13u;
        } else {
          // Already playing ET 45 [ANI_48] at frame (13 - ticksUntilFire).
          const std::uint32_t frameIdx = 13u - ticksUntilFire;
          eff.delayTicks = 0u;
          eff.ageTicks = frameIdx;
          eff.controller->start(false);
          bool finished = false;
          for (std::uint32_t f = 0u; f < frameIdx; ++f) {
            const std::int32_t ev = eff.controller->tick();
            if (ev == 1 || !eff.controller->state().forward.active) {
              finished = true;
              break;
            }
          }
          if (finished)
            continue;
        }
        transientEffects_.push_back(std::move(eff));
        ++seeded;
      }
      if (seeded > 0u)
        ++totalBuryBurstVisualsSpawned_;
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
  syncPe32MagicMistFromState(state);
  syncArtifactPickupVisuals(state, 0u);
  syncActivePrintFxBindings();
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
  // Exact PE32 0x004969ee..0x00496a83 (ET 71 visual variant roll % 3 -> {0x14, 0x15, 0x0d} << 4):
  const auto fwVariant = game::pe32RollEffect71VisualVariant(nextRand());
  const std::uint8_t colorIdx = static_cast<std::uint8_t>(fwVariant.variantIndex);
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
  std::uint32_t emitSlot = 0u;
  if (!wizardDieResource_.name.empty()) {
    for (const auto &eff : wizardDeathEffects_) {
      if (emitSlot >= effect_slots::kWizardDeathCap)
        break;
      if (!eff.controller || !eff.controller->state().forward.displayedRecord.has_value())
        continue;
      NativeSceneSourceBindings::WizardDeathSpriteVisual vis;
      vis.slotId = emitSlot++;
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
      if (emitSlot >= effect_slots::kWizardDeathCap)
        break;
      if (!fw.controller || !fw.controller->state().forward.displayedRecord.has_value())
        continue;
      const std::uint32_t localSlot = emitSlot++;
      NativeSceneSourceBindings::WizardDeathSpriteVisual vis;
      vis.slotId = localSlot;
      vis.generation = fw.generation;
      vis.effectType = 71u;
      vis.fine = fw.fine;
      vis.resource = fireworkResource_;
      vis.sequence = fireworkSequences_[fw.colorIndex % 3u];
      vis.continuation = fw.controller->state();
      const SceneIdentity fwId{game::Family::missileEffect,
                               effect_slots::kWizardDeathBase + localSlot, fw.generation};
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
  eff.emitLight = false; // Exact Chaos.exe [FXA_41] LightSourceDiameter = 0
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

  // Authentic Chaos.exe 0x00494ab0 case 0x29 (SUMMON_CREATURE) transitions in-place
  // into case 8 (CREATESPELL) on the same effect slot — emit ONE swirl sprite (not two
  // stacked additive copies at the same coordinate) while preserving the telemetry count.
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
  eff.emitLight = !largeExplosion; // [FXA_13] LightSourceDiameter=6, [FXA_45] LightSourceDiameter=0
  eff.lightColor = largeExplosion ? render::Rgb8{255, 190, 92} : render::Rgb8{255, 152, 64};
  if (aniOrdinal < effectAniRecipes_.size() && !effectAniRecipes_[aniOrdinal].records.empty()) {
    eff.controller.emplace(effectAniRecipes_[aniOrdinal].records);
    eff.controller->start(false);
    (void)eff.controller->tick();
  }
  transientEffects_.push_back(std::move(eff));
  lastExplosionFine_ = game::Point{fx, fy, fz};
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
    game::Point aimCell, unsigned spellId,
    const command_session::Continuation &state,
    std::uint32_t sourceSlot) {
  // Exact PE32 BlastWave sparkle curtains (0x0048d417 Bury SPELL_38 -> [ANI_51] EFFECTS5 seq 8,
  // 0x0048bcab Disenchant SPELL_43 -> [ANI_48] EFFECTS1 seq 13):
  // Propagates the exact 0x0049f6e0 terrain-blocked 3D BlastWave (Disenchant: 250/25,
  // Bury: 35/3, ignoreResistance=true) in MSVC offset order capped at EffectManager's
  // 1875-slot dynamic pool (0x0049d020), with exact 0x004a0455 delay (dist >> 1) + 1.
  const auto dims = state.world.dimensions;
  std::uint32_t aniOrdinal = (spellId == 43u) ? 48u : 51u;
  if (aniOrdinal >= effectAniRecipes_.size() || effectAniRecipes_[aniOrdinal].records.empty()) {
    aniOrdinal = 51u;
  }
  if (aniOrdinal >= effectAniRecipes_.size() ||
      effectAniRecipes_[aniOrdinal].records.empty() ||
      dims.x <= 0 || dims.y <= 0 || dims.z <= 0) {
    return;
  }
  const int spanFx = dims.x * 32;
  const int spanFy = dims.y * 32;
  const int maxFz = std::max(0, dims.z * 16 - 1);
  auto wrapAxis = [](int v, int span) {
    int rem = v % span;
    return rem < 0 ? rem + span : rem;
  };
  constexpr std::size_t kPe32BlastDynamicPoolCap = 1875u; // 0x0049d010: 2000 - 0x7d (125)
  std::size_t spawned = 0u;
  const auto emitSparkle = [&](int cx, int cy, int cz, int adx, int ady, int adz) {
    const int dist = pe32ApproxDist3D(adx, ady, adz);
    ActiveTransientEffect eff;
    eff.slotId = nextTransientEffectSlot_++;
    eff.generation = 1u;
    eff.effectType = 45u; // PE32 Effect 0x2d ([FXA_45]: LightSourceDiameter = 0)
    eff.aniOrdinal = aniOrdinal;
    eff.fine = {
        wrapAxis(cx * 32, spanFx),
        wrapAxis(cy * 32, spanFy),
        std::clamp(cz * 16, 0, maxFz)};
    eff.cell = {cx, cy, cz};
    eff.ageTicks = 0u;
    eff.maxTicks = 32u; // Let animation controller play to its natural terminal frame
    // Exact Chaos.exe 0x004a0455 + 0x004986f5 (ET 44 -> ET 45):
    // remainingTicks = (approxDist3D(|dx|, |dy|, |dz| >> 1) >> 1) + 1;
    // ET 44 decrements remainingTicks and transitions only when old remainingTicks <= 0,
    // waiting remainingTicks + 1 ticks = (dist >> 1) + 2 before Anim::Start displays frame 0.
    eff.delayTicks = static_cast<std::uint32_t>((dist >> 1) + 2);
    eff.sourceSlot = sourceSlot;
    eff.emitLight = false;
    eff.lightColor = render::Rgb8{124, 154, 255};
    eff.controller.emplace(effectAniRecipes_[aniOrdinal].records);
    transientEffects_.push_back(std::move(eff));
    ++spawned;
  };

  if (encounterProfile_) {
    const int initPower = (spellId == 43u) ? 250 : 35;
    const int falloff = (spellId == 43u) ? 25 : 3;
    const auto bw = encounter::propagateNativeBlastWave(
        state, *encounterProfile_, {aimCell.x, aimCell.y, aimCell.z},
        initPower, falloff, /*ignoreResistance=*/true);
    const bool wrap = encounterProfile_->navigationSeal.empty();
    for (const auto &off : game::pe32BlastOrderMsvcOffsets()) {
      if (spawned >= kPe32BlastDynamicPoolCap || transientEffects_.size() >= 4096u)
        break;
      if (bw.atOffset(off.x, off.y, off.z) <= 0)
        continue;
      const int cz = aimCell.z + off.z;
      if (cz < 0 || cz >= dims.z)
        continue;
      const int cy = wrap ? wrapAxis(aimCell.y + off.y, dims.y) : (aimCell.y + off.y);
      const int cx = wrap ? wrapAxis(aimCell.x + off.x, dims.x) : (aimCell.x + off.x);
      if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
        continue;
      emitSparkle(cx, cy, cz, std::abs(off.x), std::abs(off.y), std::abs(off.z) >> 1);
    }
  } else {
    const int baseZ = std::clamp(aimCell.z, 0, dims.z - 1);
    constexpr int kMaxR = 9;
    constexpr int kMaxOz = 8;
    for (int dy = -kMaxR; dy <= kMaxR && spawned < kPe32BlastDynamicPoolCap; ++dy) {
      for (int dx = -kMaxR; dx <= kMaxR && spawned < kPe32BlastDynamicPoolCap; ++dx) {
        const double hDist = std::hypot(double(dx), double(dy));
        if (33.0 - 3.0 * hDist <= 0.0)
          continue;
        const int cx = wrapAxis(aimCell.x + dx, dims.x);
        const int cy = wrapAxis(aimCell.y + dy, dims.y);
        for (int oz = 0; oz <= kMaxOz && spawned < kPe32BlastDynamicPoolCap; ++oz) {
          const int cz = baseZ + oz;
          if (cz >= dims.z || 33.0 - 3.0 * hDist - 2.4 * double(oz) <= 0.0)
            break;
          emitSparkle(cx, cy, cz, std::abs(dx), std::abs(dy), oz >> 1);
        }
      }
    }
  }
  if (spawned > 0u)
    ++totalBuryBurstVisualsSpawned_;
}

void EncounterScene::spawnFireBlastWaveCloud(
    game::Point aimCell, unsigned spellId,
    const command_session::Continuation &state,
    std::uint32_t sourceSlot) {
  // Exact Chaos.exe 0x00489200 + 0x0049f5c0 -> 0x0049f6e0 -> 0x004a02e0 -> ET 44 -> ET 45:
  // Super Fireball (SPELL_62), Explode (SPELL_89), and Fire THROWCAST (SPELL_58) spawn a
  // staggered 3D BlastWave cloud of golden-orange [ANI_59] explosion sprites across every
  // reachable voxel in MSVC offset order, capped at EffectManager's 1875-slot dynamic pool,
  // with exact 0x004a0455 delay (dist >> 1) + 1.
  const auto dims = state.world.dimensions;
  std::uint32_t aniOrdinal = 59u;
  if (aniOrdinal >= effectAniRecipes_.size() || effectAniRecipes_[aniOrdinal].records.empty()) {
    aniOrdinal = 56u;
  }
  if (aniOrdinal >= effectAniRecipes_.size() ||
      effectAniRecipes_[aniOrdinal].records.empty() ||
      dims.x <= 0 || dims.y <= 0 || dims.z <= 0) {
    return;
  }
  int initPower = (spellId == 89u) ? 200 : ((spellId == 58u) ? 140 : 180);
  int falloff = (spellId == 58u) ? 20 : 25;
  const bool ignoreResistance = (spellId == 58u);
  if (state.native.wizards) {
    const auto &wiz = *state.native.wizards;
    if (spellId == 58u) {
      // Exact Chaos.exe 0x0048dc31 / 0x00514253: SPELL[58].Radius enum (0=SMALL,
      // 1=MEDIUM, 2=LARGE; NativeSpellMetadata stores tile radius 3/5/7) yields
      // initPower = (enum * 5 + 15) * 4 (= 80 for MEDIUM) with falloff = 20.
      const unsigned metaRad =
          (58u < wiz.spellMeta.size() && wiz.spellMeta[58u].radius > 0u)
              ? wiz.spellMeta[58u].radius
              : 5u;
      const int fireRadEnum = metaRad >= 3u ? int((metaRad - 3u) / 2u) : 0;
      initPower = (fireRadEnum * 5 + 15) * 4;
      falloff = 20;
    } else if (spellId < wiz.spellMeta.size()) {
      const auto &sm = wiz.spellMeta[spellId];
      if (sm.damage > 0)
        initPower = sm.damage;
      if (sm.strength > 0)
        falloff = sm.strength;
    }
  }
  const int spanFx = dims.x * 32;
  const int spanFy = dims.y * 32;
  const int maxFz = std::max(0, dims.z * 16 - 1);
  auto wrapAxis = [](int v, int span) {
    int rem = v % span;
    return rem < 0 ? rem + span : rem;
  };
  constexpr std::size_t kPe32BlastDynamicPoolCap = 1875u;
  std::size_t spawned = 0u;
  const auto emitCloud = [&](int cx, int cy, int cz, int adx, int ady, int adz) {
    const int dist = pe32ApproxDist3D(adx, ady, adz);
    ActiveTransientEffect eff;
    eff.slotId = nextTransientEffectSlot_++;
    eff.generation = 1u;
    eff.effectType = 45u; // PE32 Effect 0x2d ([FXA_45]: LightSourceDiameter = 0)
    eff.aniOrdinal = aniOrdinal;
    eff.fine = {
        wrapAxis(cx * 32, spanFx),
        wrapAxis(cy * 32, spanFy),
        std::clamp(cz * 16, 0, maxFz)};
    eff.cell = {cx, cy, cz};
    eff.ageTicks = 0u;
    eff.maxTicks = 24u;
    // Exact Chaos.exe 0x004a0455 + 0x004986f5 (ET 44 -> ET 45): waits remainingTicks + 1 ticks.
    eff.delayTicks = static_cast<std::uint32_t>((dist >> 1) + 2);
    eff.sourceSlot = sourceSlot;
    eff.emitLight = false;
    eff.lightColor = render::Rgb8{255, 184, 68};
    eff.controller.emplace(effectAniRecipes_[aniOrdinal].records);
    transientEffects_.push_back(std::move(eff));
    ++spawned;
  };

  if (encounterProfile_) {
    const auto bw = encounter::propagateNativeBlastWave(
        state, *encounterProfile_, {aimCell.x, aimCell.y, aimCell.z},
        std::max(1, initPower), std::max(1, falloff), ignoreResistance);
    const bool wrap = encounterProfile_->navigationSeal.empty();
    for (const auto &off : game::pe32BlastOrderMsvcOffsets()) {
      if (spawned >= kPe32BlastDynamicPoolCap || transientEffects_.size() >= 4096u)
        break;
      if (bw.atOffset(off.x, off.y, off.z) <= 0)
        continue;
      const int cz = aimCell.z + off.z;
      if (cz < 0 || cz >= dims.z)
        continue;
      const int cy = wrap ? wrapAxis(aimCell.y + off.y, dims.y) : (aimCell.y + off.y);
      const int cx = wrap ? wrapAxis(aimCell.x + off.x, dims.x) : (aimCell.x + off.x);
      if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
        continue;
      emitCloud(cx, cy, cz, std::abs(off.x), std::abs(off.y), std::abs(off.z) >> 1);
    }
  } else {
    const int baseZ = std::clamp(aimCell.z, 0, dims.z - 1);
    const int maxR = std::clamp(initPower / std::max(1, falloff), 1, 7);
    for (int dy = -maxR; dy <= maxR && spawned < kPe32BlastDynamicPoolCap; ++dy) {
      for (int dx = -maxR; dx <= maxR && spawned < kPe32BlastDynamicPoolCap; ++dx) {
        if (dx * dx + dy * dy > maxR * maxR)
          continue;
        emitCloud(wrapAxis(aimCell.x + dx, dims.x),
                  wrapAxis(aimCell.y + dy, dims.y),
                  baseZ, std::abs(dx), std::abs(dy), 0);
      }
    }
  }
  if (spawned > 0u)
    ++totalExplosionVisualsSpawned_;
}

void EncounterScene::spawnMagicMistCloudWave(
    game::Point aimCell,
    const command_session::Continuation &state,
    std::uint32_t sourceSlot) {
  // Exact Chaos.exe Magic Mist (SPELL_77, 0x0048d679 -> 0x0049f5c0(center, 40, 5,
  // ignoreResistance=true) -> 0x004a02e0 -> ET 0x2c -> ET 0x2d): during the warmup
  // before MagicMist::Add (0x005340b0) populates the white 4-point star field, spawns
  // a staggered 3D BlastWave cloud of billowing golden [ANI_28] (EFFECTS5 seq 63,
  // SpritePrinter = TRANSPARENT, LightSourceAffected = False) sprites in MSVC offset
  // order with exact 0x004a0455 + 0x004986f5 delay (approxDist3D >> 1) + 2.
  const auto dims = state.world.dimensions;
  constexpr std::uint32_t kMagicMistAniOrdinal = 28u;
  if (kMagicMistAniOrdinal >= effectAniRecipes_.size() ||
      effectAniRecipes_[kMagicMistAniOrdinal].records.empty() ||
      dims.x <= 0 || dims.y <= 0 || dims.z <= 0) {
    return;
  }
  int initPower = 40;
  if (state.native.wizards && 77u < state.native.wizards->spellMeta.size() &&
      state.native.wizards->spellMeta[77u].damage > 0) {
    initPower = state.native.wizards->spellMeta[77u].damage;
  }
  constexpr int kMagicMistFalloff = 5;
  const int spanFx = dims.x * 32;
  const int spanFy = dims.y * 32;
  const int maxFz = std::max(0, dims.z * 16 - 1);
  auto wrapAxis = [](int v, int span) {
    int rem = v % span;
    return rem < 0 ? rem + span : rem;
  };
  constexpr std::size_t kPe32BlastDynamicPoolCap = 1875u;
  std::size_t spawned = 0u;
  const auto emitMist = [&](int cx, int cy, int cz, int adx, int ady, int adz) {
    const int dist = pe32ApproxDist3D(adx, ady, adz);
    ActiveTransientEffect eff;
    eff.slotId = nextTransientEffectSlot_++;
    eff.generation = 1u;
    eff.effectType = 45u; // PE32 Effect 0x2d ([FXA_45] LightSourceAffected = False, Diameter = 0)
    eff.aniOrdinal = kMagicMistAniOrdinal;
    eff.fine = {
        wrapAxis(cx * 32, spanFx),
        wrapAxis(cy * 32, spanFy),
        std::clamp(cz * 16, 0, maxFz)};
    eff.cell = {cx, cy, cz};
    eff.ageTicks = 0u;
    eff.maxTicks = 24u;
    // Exact Chaos.exe 0x004a0455 + 0x004986f5 (ET 44 -> ET 45): waits remainingTicks + 1 ticks.
    eff.delayTicks = static_cast<std::uint32_t>((dist >> 1) + 2);
    eff.sourceSlot = sourceSlot;
    eff.emitLight = false;
    eff.lightColor = render::Rgb8{255, 210, 88};
    eff.controller.emplace(effectAniRecipes_[kMagicMistAniOrdinal].records);
    transientEffects_.push_back(std::move(eff));
    ++spawned;
  };

  if (encounterProfile_) {
    const auto bw = encounter::propagateNativeBlastWave(
        state, *encounterProfile_, {aimCell.x, aimCell.y, aimCell.z},
        std::max(1, initPower), kMagicMistFalloff, /*ignoreResistance=*/true);
    const bool wrap = encounterProfile_->navigationSeal.empty();
    for (const auto &off : game::pe32BlastOrderMsvcOffsets()) {
      if (spawned >= kPe32BlastDynamicPoolCap || transientEffects_.size() >= 4096u)
        break;
      if (bw.atOffset(off.x, off.y, off.z) <= 0)
        continue;
      const int cz = aimCell.z + off.z;
      if (cz < 0 || cz >= dims.z)
        continue;
      const int cy = wrap ? wrapAxis(aimCell.y + off.y, dims.y) : (aimCell.y + off.y);
      const int cx = wrap ? wrapAxis(aimCell.x + off.x, dims.x) : (aimCell.x + off.x);
      if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
        continue;
      emitMist(cx, cy, cz, std::abs(off.x), std::abs(off.y), std::abs(off.z) >> 1);
    }
  } else {
    const int cz = std::clamp(aimCell.z, 0, dims.z - 1);
    constexpr int kRadius = 5;
    for (int dy = -kRadius; dy <= kRadius && spawned < kPe32BlastDynamicPoolCap; ++dy) {
      for (int dx = -kRadius; dx <= kRadius && spawned < kPe32BlastDynamicPoolCap; ++dx) {
        if (dx * dx + dy * dy > 29)
          continue;
        if (transientEffects_.size() >= 4096u)
          return;
        emitMist(wrapAxis(aimCell.x + dx, dims.x),
                 wrapAxis(aimCell.y + dy, dims.y),
                 cz, std::abs(dx), std::abs(dy), 0);
      }
    }
  }
}

void EncounterScene::spawnFloatingNumberEffect(game::Point cell,
                                               int value,
                                               const command_session::Continuation &state) {
  // Exact Chaos.exe 0x0049d720 (EffectManager::SpawnFloatingNumber) +
  // 0x00496aa9 (Effect::Setup[0x52]): visual-only 1/2/3-digit counter,
  // zero simulation PRNG draws.
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  auto wrapAxis = [](int v, int span) {
    if (span <= 0)
      return 0;
    const int r = v % span;
    return r < 0 ? r + span : r;
  };
  const int cx = wrapAxis(cell.x, dims.x);
  const int cy = wrapAxis(cell.y, dims.y);
  const int cz = std::clamp(cell.z, 0, dims.z - 1);
  int terrainHeightSub = 0;
  const std::size_t idx =
      (std::size_t(cz) * std::size_t(dims.y) + std::size_t(cy)) * std::size_t(dims.x) +
      std::size_t(cx);
  if (idx < state.native.cells.size()) {
    const auto kind = state.native.cells[idx].kind;
    if (kind != 0 && kind < bindings_.terrainHeights.size())
      terrainHeightSub = int(bindings_.terrainHeights[kind]);
  }
  const auto digits =
      render::pe32BuildFloatingNumberDigits({cx, cy, cz}, value, terrainHeightSub);
  if (digits.empty())
    return;
  const int maxFz = std::max(0, dims.z * 16 - 1);
  for (const auto &d : digits) {
    const auto it = floatingDigitRecipes_.find(d.effects5Sequence);
    if (it == floatingDigitRecipes_.end() || it->second.records.empty())
      continue;
    ActiveTransientEffect eff;
    eff.slotId = nextTransientEffectSlot_++;
    eff.generation = 1u;
    eff.effectType = render::kPe32EffectTypeDigit;
    eff.aniOrdinal = d.aniOrdinal;
    eff.overrideDigitSequence = d.effects5Sequence;
    eff.fine = {d.finePos.x, d.finePos.y, std::clamp(d.finePos.z, 0, maxFz)};
    eff.cell = {cx, cy, cz};
    eff.ageTicks = 0u;
    eff.maxTicks = 64u;
    eff.delayTicks = 0u;
    eff.emitLight = false; // [FXA_82]: LightSourceDiameter=0, LightSourceAffected=False
    eff.controller.emplace(it->second.records);
    eff.controller->start(false);
    (void)eff.controller->tick();
    transientEffects_.push_back(std::move(eff));
    ++totalFloatingNumberDigitsSpawned_;
  }
}

void EncounterScene::advanceTransientEffects(std::uint32_t dt) {
  if (dt == 0u || transientEffects_.empty())
    return;
  for (std::uint32_t step = 0u; step < dt; ++step) {
    for (auto it = transientEffects_.begin(); it != transientEffects_.end();) {
      if (it->delayTicks > 0u) {
        --it->delayTicks;
        if (it->delayTicks == 0u && it->controller) {
          // Exact Chaos.exe 0x00464cb0 (Anim::Start): leaves pc=0 with record 0
          // displayed on the activation tick; Anim::Tick advances on tick+1.
          it->controller->start(false);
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
  activeBindings.linkedEffects.clear();
  for (unsigned s = 0u; s < state.world.creatures.size(); ++s) {
    const auto &cr = state.world.creatures[s];
    if (!cr.ai.active || cr.animationKind != 2u || s >= state.generations.size())
      continue;
    activeBindings.linkedEffects[{game::Family::creature, s, state.generations[s]}] =
        std::nullopt;
  }
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const bool hasPe32Light =
      inWorldFogOfWar_ && pe32LightConfig_.fowAndLightsEnabled && pe32LightSeeded_ &&
      pe32LightFow_.has_value() && pe32LightFow_->width() == dims.x &&
      pe32LightFow_->height() == dims.y && pe32LightFow_->depth() == dims.z;
  const bool hasVis =
      inWorldFogOfWar_ &&
      currentVisibility_.size() == std::size_t(dims.x) * std::size_t(dims.y);
  const bool spectatorPostDeath =
      !observerOwner_.has_value() && state.environment.localOwner < 0 &&
      state.native.wizards && state.native.wizards->economy.originalRules &&
      state.native.wizards->quickBattleRuntimes.empty();
  const int localVisOwner = std::clamp(state.world.localOwner, 0, 7);
  auto cellVisibleInFow = [&](int cx, int cy, int cz,
                              std::uint32_t effectType = 0u,
                              std::uint32_t sourceSlot = UINT32_MAX) -> bool {
    if (!inWorldFogOfWar_ || spectatorPostDeath)
      return true;
    if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
      return false;
    // Exact Chaos.exe 0x0049aa30 (Effect::IgnoreFow) -> 0x00506220
    // (Creature::IsOwnedByLocalPlayer): selected effect types and effects whose
    // sourceCreature (+0x44) is owned by the local player bypass the tile FOW threshold.
    if (effectType == 0x55u || effectType == 0x46u || effectType == 0x2bu ||
        effectType == 0x57u || effectType == 0x0eu || effectType == 0x4eu) {
      return true;
    }
    if (sourceSlot < state.world.creatures.size()) {
      const auto &src = state.world.creatures[sourceSlot].ai;
      if (src.active && src.owner == localVisOwner)
        return true;
    }
    // Exact Chaos.exe Map::Render effect visibility check (0x004f8960):
    // DAT_005e18e8 < (short)local_c4 + 0xf  <=>  displayLight + 15 > ambientLight.
    if (hasPe32Light)
      return static_cast<int>(pe32LightFow_->displayAt(cx, cy, cz)) + 15 >
             pe32LightConfig_.ambientLight;
    if (hasVis)
      return currentVisibility_[std::size_t(cy) * std::size_t(dims.x) + std::size_t(cx)] >= 2u;
    return true;
  };

  // Resolve controller's already-ticked sprite frame + offset directly to fixedFrame so
  // large BlastWave curtains (up to 1,875 sparkles per Disenchant/Bury/Fire cast) bypass
  // SceneAnimationBindings Track allocation and cannot exhaust SceneAnimationLimits::receivers.
  auto bindResolvedFrame =
      [](const std::vector<assets::AnimationRecord> &records,
         const reconstruction::NoCdAnimationController &ctrl,
         NativeSceneSourceBindings::TransientEffectSpriteVisual &vis) {
        const auto st = ctrl.state();
        if (st.forward.displayedRecord.has_value() &&
            *st.forward.displayedRecord < records.size()) {
          const auto &disp = records[*st.forward.displayedRecord];
          if (disp.opcode == 0u && disp.argument >= 0) {
            vis.fixedFrame = static_cast<std::uint32_t>(disp.argument);
            vis.fixedFrameOffset = reconstruction::spriteOffset(disp, 1u, 0u);
            return;
          }
        }
        vis.continuation = st;
      };

  // 1. One-shot event bursts (SUMMON_CREATURE ANI_14..19, EXPLODE ANI_6, LARGE_EXPLOSION ANI_56,
  //    Bury ANI_51, and EffectType 0x52 DIGIT floating numbers from EFFECTS5 seq 12..61).
  std::uint32_t emitTransientSlot = 0u;
  for (const auto &eff : transientEffects_) {
    if (emitTransientSlot >= effect_slots::kTransientCap)
      break;
    if (eff.delayTicks > 0u)
      continue;
    const LoadedEffectAniRecipe *recPtr = nullptr;
    if (eff.overrideDigitSequence.has_value()) {
      if (const auto it = floatingDigitRecipes_.find(*eff.overrideDigitSequence);
          it != floatingDigitRecipes_.end()) {
        recPtr = &it->second;
      }
    } else if (eff.aniOrdinal < effectAniRecipes_.size()) {
      recPtr = &effectAniRecipes_[eff.aniOrdinal];
    }
    if (!recPtr || !recPtr->registeredInSession || !eff.controller ||
        !eff.controller->state().forward.displayedRecord.has_value())
      continue;
    if (!cellVisibleInFow(eff.cell.x, eff.cell.y, eff.cell.z, eff.effectType, eff.sourceSlot))
      continue;
    const auto &rec = *recPtr;
    NativeSceneSourceBindings::TransientEffectSpriteVisual vis;
    vis.slotId = emitTransientSlot++;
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
    } else if (eff.effectType == render::kPe32EffectTypeDigit) {
      vis.lit = false; // [FXA_82] LightSourceAffected=False
    } else {
      vis.lit = (rec.printer == 31u || eff.effectType == 19u);
    }
    bindResolvedFrame(rec.records, *eff.controller, vis);
    activeBindings.transientEffectVisuals.push_back(std::move(vis));
  }

  // 2. Open campaign mission portals now render via authentic Chaos.exe Terrain 0x16e
  //    stone pedestal + Effect 0x4e (ANI_95, Effects10.ani seq 2) + 4-quadrant
  //    Effect 0x3f (ANI_68, Effects8.ani seq 1..4) in prepareSharedTerrain() and
  //    applyPortalVisualEffects().

  // 2b. Authentic Chaos.exe artifact pickup, food eating, and teleport-to-wizard visuals
  //     (Effect 38 EAT_FOOD, Effect 39 OBJECT_TELEPORT, Effect 55 ARTIFACT_TELEPORT, Effect 88 wizard pickup).
  for (const auto &[pickupId, pv] : activePickupVisuals_) {
    (void)pickupId;
    if (emitTransientSlot >= effect_slots::kTransientCap)
      break;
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
      const std::uint32_t localSlot = emitTransientSlot++;
      NativeSceneSourceBindings::TransientEffectSpriteVisual vis;
      vis.slotId = localSlot;
      vis.generation = pv.generation;
      vis.effectType = 55u; // ARTIFACT_TELEPORT
      vis.fine = pv.fine;
      vis.resource = artifactTeleportRecipe_->resource;
      vis.sequence = artifactTeleportRecipe_->sequence;
      vis.printer = artifactTeleportRecipe_->printer;
      vis.lit = false;
      bindResolvedFrame(artifactTeleportRecipe_->records, *pv.teleportController, vis);
      const SceneIdentity sid{game::Family::missileEffect,
                              effect_slots::kTransientBase + localSlot, pv.generation};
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
    const std::uint32_t localSlot = emitTransientSlot++;
    NativeSceneSourceBindings::TransientEffectSpriteVisual vis;
    vis.slotId = localSlot;
    vis.generation = pv.generation;
    vis.effectType = static_cast<std::uint32_t>(pv.kind);
    vis.fine = pv.fine;
    vis.resource = rec->resource;
    vis.sequence = rec->sequence;
    vis.printer = rec->printer;
    vis.lit = (rec->printer == 31u);
    bindResolvedFrame(rec->records, *pv.controller, vis);
    const SceneIdentity sid{game::Family::missileEffect,
                            effect_slots::kTransientBase + localSlot, pv.generation};
    activeBindings.previousFinePositions[sid] = {pv.prevFine.x, pv.prevFine.y, pv.prevFine.z};
    activeBindings.transientEffectVisuals.push_back(std::move(vis));
  }

  // 3. Occupied Places of Power are rendered natively via applyPowerPointChargeEffects
  //    using authentic Chaos.exe Effect Type 0x11 (0x494ab0 case 0x11 -> [ANI_62],
  //    EFFECTS5 seq 6, SpritePrinter = TRANSPARENT 4-pass blend).
}

} // namespace mnm::scene
