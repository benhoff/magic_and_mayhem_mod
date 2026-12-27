#include "encounter_scene.hpp"
#include "../../game/simulation/pe32_ballistic_solver.hpp"
#include "../native-encounter/encounter_combat_api.hpp"
#include "../native-encounter/encounter_types.hpp"
#include "../../reconstruction/rendering/terrain_camera.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace mnm::scene {
void EncounterScene::updateMinimapVisibility(const command_session::Continuation &c) {
  const auto d = c.world.dimensions;
  if (!c.native.ownerVisibility || d.x <= 0 || d.y <= 0) {
    if (!currentVisibility_.empty()) {
      currentVisibility_.clear();
      ++visibilityRevision_;
    }
    return;
  }
  const std::size_t area = std::size_t(d.x) * std::size_t(d.y);
  if (exploredVisibility_.size() != area)
    exploredVisibility_.assign(area, 0u);
  scratchVisibility_ = exploredVisibility_;

  auto wrapAxis = [](int coord, int span) {
    int r = coord % span;
    return r < 0 ? r + span : r;
  };
  auto revealDisk = [&](int cx, int cy, int radius) {
    const int r = std::clamp(radius, 1, 48);
    const int r2 = r * r;
    for (int dy = -r; dy <= r; ++dy) {
      const int y = wrapAxis(cy + dy, d.y);
      const std::size_t rowOff = std::size_t(y) * std::size_t(d.x);
      for (int dx = -r; dx <= r; ++dx) {
        if (dx * dx + dy * dy <= r2) {
          const int x = wrapAxis(cx + dx, d.x);
          const std::size_t idx = rowOff + std::size_t(x);
          scratchVisibility_[idx] = 2u;
          exploredVisibility_[idx] = 1u;
        }
      }
    }
  };

  // Exact Chaos.exe 0x004f2825..0x004f2834 & 0x004f2a9f..0x004f2ac3:
  // when the local human wizard dies or exits in campaign, g_localOwner (0x00644520)
  // becomes -1: zero creatures emit FOW sight light (not even allied/CanView armies),
  // and only the spectator camera circle illuminates the map.
  const bool spectatorPostDeath =
      !observerOwner_.has_value() && c.environment.localOwner < 0 &&
      c.native.wizards && c.native.wizards->economy.originalRules &&
      c.native.wizards->quickBattleRuntimes.empty();

  // Exact Chaos.exe 0x004f287b..0x004f28b2 (LightMap::UpdateCreatureFow):
  // another army shares FOW vision with localPlayer iff BOTH friendly (+0x18)
  // and sharedVision/canView (+0x20, ownerVisibility->sharing[sourceOwner][localOwner]) are set.
  const int localOwner = viewOwner(c);
  const std::size_t localIdx = static_cast<std::size_t>(localOwner);
  const auto isAlliedToLocal = [&](int owner) -> bool {
    if (spectatorPostDeath)
      return false;
    if (owner == localOwner)
      return true;
    if (owner >= 0 && owner < 8 && c.native.ownerVisibility) {
      return c.world.relation[static_cast<std::size_t>(owner)][localIdx] != 0 &&
             c.native.ownerVisibility->sharing[static_cast<std::size_t>(owner)][localIdx] != 0;
    }
    if (encounterProfile_ && localIdx < encounterProfile_->wizardTeams.size() &&
        owner >= 0 && std::size_t(owner) < encounterProfile_->wizardTeams.size()) {
      return encounterProfile_->wizardTeams[std::size_t(owner)] ==
             encounterProfile_->wizardTeams[localIdx];
    }
    return false;
  };
  const auto &vis = *c.native.ownerVisibility;
  if (spectatorPostDeath) {
    if (scene_) {
      revealDisk(int(scene_->camera().column), int(scene_->camera().row), 17);
    }
  } else {
    for (unsigned i = 0; i < c.world.creatures.size(); ++i) {
      const auto &a = c.world.creatures[i].ai;
      if (!a.active || !a.health || !isAlliedToLocal(a.owner))
        continue;
      const int range = i < vis.definitions.size() ? std::max(5, vis.definitions[i].range) : 8;
      revealDisk(a.position.x, a.position.y, range);
    }
    for (const auto &op : c.native.observationPoints) {
      if (!isAlliedToLocal(op.owner) || (!op.permanent && op.remaining == 0))
        continue;
      revealDisk(op.position.x, op.position.y, std::max(1, op.range));
    }
  }
  if (dialogueFocus_.active && dialogueFocus_.illuminate) {
    revealDisk(dialogueFocus_.speakerCell.x, dialogueFocus_.speakerCell.y, 7);
  }
  std::vector<command_session::model::Cell> newIlluminationStamps;
  if (mission_ && consumedIlluminationStamps_ < mission_->illuminationStamps().size()) {
    const auto &allStamps = mission_->illuminationStamps();
    newIlluminationStamps.assign(allStamps.begin() + std::ptrdiff_t(consumedIlluminationStamps_),
                                 allStamps.end());
    consumedIlluminationStamps_ = allStamps.size();
    for (const auto &sc : newIlluminationStamps)
      revealDisk(sc.x, sc.y, 17);
  }
  if (scratchVisibility_ != currentVisibility_) {
    currentVisibility_.swap(scratchVisibility_);
    ++visibilityRevision_;
  }

  // Exact PE32 5-buffer 3D octant FOW (8-tick amortised) & dynamic lighting (2-tick
  // saturating additive) compositor (0x004f27a0 / 0x004f27d0 / 0x004f2ad0).
  if (d.z > 0 && pe32LightConfig_.fowAndLightsEnabled) {
    if (!pe32LightFow_ || pe32LightFow_->width() != d.x ||
        pe32LightFow_->height() != d.y || pe32LightFow_->depth() != d.z) {
      pe32LightFow_.emplace(d.x, d.y, d.z, pe32LightConfig_);
      pe32LightSeeded_ = false;
      pe32SavedShroudApplied_ = false;
    }
    const bool needInitial = !pe32LightSeeded_;
    bool appliedSavedShroudNow = false;
    if (!pe32SavedShroudApplied_ && mission_ && !mission_->savedFowShroudGrid().empty()) {
      const auto &shroud = mission_->savedFowShroudGrid();
      const std::size_t halfDepth = static_cast<std::size_t>(pe32LightFow_->halfDepth());
      if (shroud.size() == area * halfDepth) {
        pe32LightFow_->loadShroudGrid(shroud);
        pe32SavedShroudApplied_ = true;
        appliedSavedShroudNow = true;
        // Also seed 2D minimap exploredVisibility_ from any explored half-Z layer.
        bool minimapSeeded = false;
        for (std::size_t flat = 0u; flat < area; ++flat) {
          for (std::size_t zh = 0u; zh < halfDepth; ++zh) {
            if (shroud[zh * area + flat] > render::kPe32LightDarkest) {
              if (exploredVisibility_[flat] == 0u) {
                exploredVisibility_[flat] = 1u;
                minimapSeeded = true;
              }
              if (currentVisibility_.size() == area && currentVisibility_[flat] == 0u) {
                currentVisibility_[flat] = 1u;
                minimapSeeded = true;
              }
              break;
            }
          }
        }
        if (minimapSeeded)
          ++visibilityRevision_;
      }
    }
    bool forceTeleportRefresh = false;
    // Exact Chaos.exe 0x00567065..0x00567ca2: when a dialogue sets Illuminate = True
    // (adding an allied observation point) or spawns Hermes (species 27, owner 0),
    // immediately force a full FOW stamp so shroudGrid_ and displayGrid_ light up on
    // that tick instead of waiting up to two 8-tick amortised cycles.
    std::uint64_t obsPointSig = 14695981039346656037ull;
    for (const auto &op : c.native.observationPoints) {
      if (!isAlliedToLocal(op.owner) || (!op.permanent && op.remaining == 0))
        continue;
      obsPointSig ^= static_cast<std::uint64_t>(op.position.x + 1) * 1099511628211ull;
      obsPointSig ^= static_cast<std::uint64_t>(op.position.y + 17) * 0x9e3779b97f4a7c15ull;
      obsPointSig ^= static_cast<std::uint64_t>(op.position.z + 31) * 0xbf58476d1ce4e5b9ull;
    }
    if (obsPointSig != lastPe32ObsPointSig_) {
      if (pe32LightSeeded_ && obsPointSig != 14695981039346656037ull)
        forceTeleportRefresh = true;
      lastPe32ObsPointSig_ = obsPointSig;
    }
    bool hermesActiveNow = false;
    for (const auto &cr : c.world.creatures) {
      if (cr.ai.active && cr.ai.health > 0 && cr.ai.type == 27u && isAlliedToLocal(cr.ai.owner)) {
        hermesActiveNow = true;
        break;
      }
    }
    if (hermesActiveNow && !lastPe32HermesActive_ && pe32LightSeeded_)
      forceTeleportRefresh = true;
    lastPe32HermesActive_ = hermesActiveNow;
    std::optional<game::Point> curPlayerCell;
    const unsigned localWizSlot =
        (c.native.wizards && localIdx < c.native.wizards->controllers.size())
            ? c.native.wizards->controllers[localIdx].actor
            : 0u;
    if (localWizSlot < c.world.creatures.size() && c.world.creatures[localWizSlot].ai.active &&
        c.world.creatures[localWizSlot].ai.health > 0) {
      const auto &p0 = c.world.creatures[localWizSlot].ai.position;
      curPlayerCell = game::Point{p0.x, p0.y, p0.z};
      if (lastPlayerLightCell_) {
        auto wrappedAbs = [](int a, int b, int span) {
          int delta = std::abs(a - b);
          return span > 0 ? std::min(delta, span - delta) : delta;
        };
        const int jump = std::max(wrappedAbs(p0.x, lastPlayerLightCell_->x, d.x),
                                  wrappedAbs(p0.y, lastPlayerLightCell_->y, d.y));
        if (jump > 3)
          forceTeleportRefresh = true;
      }
      if (!forceTeleportRefresh && pe32LightVisibility_.size() == area &&
          p0.x >= 0 && p0.x < d.x && p0.y >= 0 && p0.y < d.y &&
          pe32LightVisibility_[std::size_t(p0.y) * std::size_t(d.x) + std::size_t(p0.x)] == 0u) {
        forceTeleportRefresh = true;
      }
    }
    const std::uint32_t lightDt =
        c.native.tick > lastPe32LightTick_
            ? std::min<std::uint32_t>(c.native.tick - lastPe32LightTick_, 8u)
            : 0u;
    if (needInitial || forceTeleportRefresh || lightDt > 0u || !newIlluminationStamps.empty()) {
      lastPe32LightTick_ = c.native.tick;
      pe32LightSeeded_ = true;
      lastPlayerLightCell_ = curPlayerCell;
      std::vector<render::Pe32FowUnitProbe> probes;
      probes.reserve(c.world.creatures.size() + c.native.observationPoints.size());
      for (unsigned i = 0; i < c.world.creatures.size(); ++i) {
        const auto &a = c.world.creatures[i].ai;
        // Exact 0x004f27d0 -> 0x004f2140(x, y, z, 0x21): preserve fixed slot indices
        // (active/alive flags checked inside Pe32LightFowGrid) so mid-cycle deaths do
        // not shift later slots past fowCursor_.
        probes.push_back({a.position.x, a.position.y, a.position.z, a.owner,
                          a.active, a.health > 0u, render::kPe32FowRadiusIndex});
      }
      for (const auto &op : c.native.observationPoints) {
        if (!op.permanent && op.remaining == 0)
          continue;
        probes.push_back({op.position.x, op.position.y, op.position.z, op.owner,
                          true, true, render::kPe32FowRadiusIndex});
      }
      if (dialogueFocus_.active && dialogueFocus_.illuminate) {
        probes.push_back({dialogueFocus_.speakerCell.x, dialogueFocus_.speakerCell.y,
                          dialogueFocus_.speakerCell.z, 0, true, true,
                          render::kPe32FowRadiusIndex});
      }

      auto resolvePe32LightRadiusIndex = [&](std::uint32_t fxaType) -> int {
        if (fxaType == 0u)
          return 0;
        if (!effectTypeCatalog_.effects.empty()) {
          const auto it = std::lower_bound(
              effectTypeCatalog_.effects.begin(), effectTypeCatalog_.effects.end(), fxaType,
              [](const assets::EffectTypeSpec &a, std::uint32_t id) { return a.id < id; });
          if (it == effectTypeCatalog_.effects.end() || it->id != fxaType ||
              it->lightSourceDiameter <= 0) {
            return 0;
          }
          // Exact Chaos.exe 0x0049cf60 -> 0x004f1c60: effects.cfg LightSourceDiameter
          // is passed directly as the 1..33 kernel index (radius = (idx >> 1) + 1).
          return std::clamp(it->lightSourceDiameter, render::kPe32MinKernelIndex,
                            render::kPe32MaxKernelIndex);
        }
        // Shipped effects.cfg fallback when catalog is unavailable in synthetic tests.
        switch (fxaType) {
        case 3u:  return 4;  // [FXA_3]  Fireball
        case 13u: return 6;  // [FXA_13] Explode
        case 21u: return 10; // [FXA_21] Lightning
        case 22u: return 10; // [FXA_22] Wizard Die
        case 24u: return 5;  // [FXA_24] Fire ignition spawner (ET 0x18, 12 ticks)
        case 36u: return 4;  // [FXA_36] Meteor impact
        default:  return 0;
        }
      };

      std::vector<render::Pe32DynamicLightSource> dynLights;
      if (c.native.wizards) {
        for (const auto &e : c.native.wizards->effects) {
          if (!e.active)
            continue;
          // Storm Lightning (SPELL_88, ET 0x09 -> [FXA_9]) has LightSourceDiameter = 0
          // in effects.cfg; only child SPELL_72 bolts ([FXA_21], diameter 10) emit light.
          if (e.extended && e.spell == 88u &&
              e.extended->kind == command_session::NativeExtendedEffectKind::bombardment) {
            continue;
          }
          int lx = 0, ly = 0, lz = 0;
          if (e.placement.active) {
            lx = static_cast<int>(e.placement.units[0]) / 32;
            ly = static_cast<int>(e.placement.units[1]) / 32;
            lz = static_cast<int>(e.placement.units[2]) / 16;
          } else if (e.extended) {
            lx = e.extended->aim.x;
            ly = e.extended->aim.y;
            lz = e.extended->aim.z;
          } else {
            continue;
          }
          std::uint32_t fxaType = e.placement.type;
          if (e.spell == 58u) {
            // Exact Chaos.exe 0x00494ab0 / 0x004970e0:
            // - Burning ground Fire tiles are ET 0x0e ([FXA_14], LightSourceDiameter = 0)
            //   and emit ZERO dynamic terrain light.
            // - Only the brief 12-tick fire-ignition spawner ET 0x18 ([FXA_24],
            //   LightSourceDiameter = 5) emits a single point light at its origin.
            const bool isBriefFireSpawner =
                e.placement.type == 24u ||
                (e.placement.type != 14u && e.extended &&
                 e.extended->kind == command_session::NativeExtendedEffectKind::persistentZone &&
                 e.extended->appliedCount < 12u && e.extended->hopsRemaining != 64u);
            fxaType = isBriefFireSpawner ? 24u : 14u;
          } else if (fxaType == 0u && e.extended) {
            // Descending Meteor Shower (SPELL_34) children reuse extended->kind == lightning
            // as a carrier, but [FXA_35] has LightSourceDiameter = 0 in effects.cfg; only
            // Lightning bolts (72/87/88/100) emit [FXA_21]'s diameter-10 dynamic light.
            if (e.extended->kind == command_session::NativeExtendedEffectKind::lightning &&
                e.spell != 34u)
              fxaType = 21u; // [FXA_21] LightSourceDiameter = 10
            else if (e.spell == 71u || e.spell == 62u || e.spell == 89u)
              fxaType = 3u;  // [FXA_3] LightSourceDiameter = 4
          }
          const int radiusIdx = resolvePe32LightRadiusIndex(fxaType);
          if (radiusIdx <= 0)
            continue;
          dynLights.push_back({lx, ly, lz, radiusIdx, true, true});
        }
      }
      for (const auto &pr : c.native.projectiles) {
        if (!pr.active || !pr.placement.active)
          continue;
        const std::uint32_t fxaId = game::pe32CreatureProjectileEffectType(pr.spell);
        const int radiusIdx = resolvePe32LightRadiusIndex(fxaId);
        if (radiusIdx <= 0)
          continue;
        dynLights.push_back({static_cast<int>(pr.placement.units[0]) / 32,
                             static_cast<int>(pr.placement.units[1]) / 32,
                             static_cast<int>(pr.placement.units[2]) / 16,
                             radiusIdx, true, true});
      }
      const int wizDieRadiusIdx = resolvePe32LightRadiusIndex(22u);
      if (wizDieRadiusIdx > 0) {
        for (const auto &eff : wizardDeathEffects_) {
          dynLights.push_back({eff.cell.x, eff.cell.y, eff.cell.z, wizDieRadiusIdx, true, true});
        }
      }
      for (const auto &eff : transientEffects_) {
        if (!eff.emitLight || eff.delayTicks > 0u)
          continue;
        const int radiusIdx = resolvePe32LightRadiusIndex(eff.effectType);
        if (radiusIdx <= 0)
          continue;
        dynLights.push_back({eff.cell.x, eff.cell.y, eff.cell.z, radiusIdx, true, true});
      }
      // [FXA_17] (Place of Power charging Effect 0x11) has LightSourceDiameter = 0,
      // so occupied Places of Power do not emit dynamic terrain light (prevents
      // shrouded/unexplored PoPs from remaining illuminated through FOW).

      render::Pe32VisionRelations rel;
      if (spectatorPostDeath) {
        rel.localPlayer = -1;
        if (scene_) {
          rel.spectatorCameraX = int(scene_->camera().column);
          rel.spectatorCameraY = int(scene_->camera().row);
        }
      } else {
        rel.localPlayer = localOwner;
        rel.alliedSharedVision = [&](int owner, int local) {
          return local == localOwner && isAlliedToLocal(owner);
        };
      }
      if (needInitial || forceTeleportRefresh)
        pe32LightFow_->requestForceRefresh();
      const std::uint32_t steps =
          (needInitial || forceTeleportRefresh) ? std::max<std::uint32_t>(1u, lightDt) : lightDt;
      bool anyCommit = needInitial || forceTeleportRefresh;
      for (std::uint32_t s = 0; s < steps; ++s) {
        const auto rep = pe32LightFow_->stepTick(probes, rel, dynLights);
        if (rep.fowCommitted || rep.lightsCommitted)
          anyCommit = true;
      }
      if (appliedSavedShroudNow && mission_ && mission_->savedWorldCounter() > 0u) {
        // Align the 8-tick amortised FOW commit cycle with retail Chaos.exe's
        // global 0x6c4830 tick counter saved in the .sav file.
        pe32LightFow_->setFowSubTick(static_cast<int>(
            (mission_->savedWorldCounter() + c.native.tick) %
            static_cast<std::uint32_t>(render::kPe32FowAmortizedTicks)));
      }
      for (const auto &sc : newIlluminationStamps) {
        pe32LightFow_->stampImmediateFowReveal(
            sc.x, sc.y, sc.z, render::kPe32FowRadiusIndex);
        anyCommit = true;
      }
      if (anyCommit || pe32LightVisibility_.size() != area) {
        auto exported = pe32LightFow_->exportFowOverlayVisibilityU8();
        if (anyCommit || exported != pe32LightVisibility_) {
          pe32LightVisibility_.swap(exported);
          std::size_t shaded = 0u;
          for (std::uint8_t v : pe32LightVisibility_) {
            if (v < 255u)
              ++shaded;
          }
          pe32LightShadedTiles_ = shaded;
          ++lightVisibilityRevision_;
        }
      }
    }
  }
}

std::uint64_t EncounterScene::currentStateRevision() const {
  return mission_ ? (mission_->session().mutationRevision() ^
                     (static_cast<std::uint64_t>(mission_->portals().size()) << 40))
                  : static_cast<std::uint64_t>(simulation_.worldView().state().sequence);
}

const std::vector<encounter::RealmPowerSite> &EncounterScene::cachedPowerSites(
    const command_session::Continuation &state) const {
  if (!encounterProfile_) {
    static const std::vector<encounter::RealmPowerSite> kEmpty;
    return kEmpty;
  }
  const std::uint64_t rev = currentStateRevision();
  const bool isCurrent = (current_.get() == &state);
  if (isCurrent && cachedPowerSitesValid_ &&
      cachedPowerSitesEpoch_ == epoch_ &&
      cachedPowerSitesRevision_ == rev &&
      cachedPowerSitesTick_ == state.native.tick) {
    return cachedPowerSites_;
  }
  cachedPowerSites_ = encounter::realmPowerSites(state, *encounterProfile_);
  cachedPowerSitesEpoch_ = epoch_;
  cachedPowerSitesRevision_ = rev;
  cachedPowerSitesTick_ = state.native.tick;
  cachedPowerSitesValid_ = isCurrent;
  return cachedPowerSites_;
}

void EncounterScene::invalidatePostDrawCaches() {
  cachedPostDrawsValid_ = false;
  cachedWaterValid_ = false;
  cachedPowerSitesValid_ = false;
}

void EncounterScene::redraw(SceneFramePlan next,
                            const command_session::Continuation *stateOverride,
                            double visualTickOffset) {
  const auto renderStart = std::chrono::steady_clock::now();
  const auto &state = stateOverride ? *stateOverride : committed();
  std::size_t baseDraws = next.rasterizedDrawCount();
  if (baseDraws == 0u) {
    if (next.hasFlatDraws()) {
      baseDraws = next.draws.size();
    } else {
      for (const auto &entry : next.queue) {
        if (!entry.rasterize)
          continue;
        ++baseDraws;
        if (entry.draw.visible)
          baseDraws += entry.continuations.size();
      }
    }
  }
  const std::size_t effectiveDrawLimit =
      std::max<std::size_t>(sceneDrawLimit_, 32768u);
  const std::size_t maxExtra =
      effectiveDrawLimit > baseDraws ? (effectiveDrawLimit - baseDraws) : 0u;
  const render::Rect vp{
      manifest_.viewport.left, manifest_.viewport.top,
      manifest_.viewport.right, manifest_.viewport.bottom};
  EncounterEnvironmentConfig envCfg;
  if (inWorldAmbientEnvironment_) {
    // SceneSession already renders authentic Z-occluded Chaos.exe PRT_WATER ripples
    // (0x4f8e94..0x4f8f88); suppress the redundant unoccluded screen-space shimmer overlay.
    envCfg.enableWaterVfx = false;
    envCfg.enableWeatherVfx = true;
    envCfg.waterLevel = encounterProfile_ ? encounterProfile_->waterLevel : 0u;
    envCfg.weather = activeWeather();
    envCfg.terrainCatalog = profile_ ? &profile_->terrain : nullptr;
  }
  const auto &cam = scene_->camera();
  const auto dims = state.world.dimensions;
  const std::size_t mapArea =
      (dims.x > 0 && dims.y > 0) ? static_cast<std::size_t>(dims.x) * static_cast<std::size_t>(dims.y) : 0u;
  const bool usePe32Light =
      pe32LightConfig_.fowAndLightsEnabled &&
      pe32LightSeeded_ &&
      pe32LightFow_.has_value() &&
      pe32LightFow_->width() == dims.x &&
      pe32LightFow_->height() == dims.y &&
      pe32LightFow_->depth() == dims.z &&
      mapArea > 0u && pe32LightVisibility_.size() == mapArea;
  const auto &fowGrid = usePe32Light ? pe32LightVisibility_ : currentVisibility_;
  const std::uint64_t fowRev = usePe32Light ? lightVisibilityRevision_ : visibilityRevision_;

  bool subtickDynamic = false;
  if (inWorldAmbientEnvironment_ && envCfg.enableWeatherVfx &&
      envCfg.weather.kind != render::WeatherKind::none &&
      envCfg.weather.intensity > 0.0f) {
    subtickDynamic = true;
  } else if (inWorldSpellVfx_) {
    if ((pe32Particles_ && pe32Particles_->activeCount() > 0u) ||
        !wizardDeathFireworks_.empty()) {
      subtickDynamic = true;
    } else if (state.native.wizards) {
      for (const auto &e : state.native.wizards->effects) {
        if (!e.active || !e.extended)
          continue;
        const auto kind = e.extended->kind;
        if ((kind == command_session::NativeExtendedEffectKind::persistentZone &&
             e.spell != 33u && e.spell != 35u && e.spell != 58u &&
             e.spell != 75u && e.spell != 77u) ||
            (kind == command_session::NativeExtendedEffectKind::totem &&
             e.spell != 69u && e.spell != 70u && e.spell != 91u && e.spell != 92u) ||
            (kind == command_session::NativeExtendedEffectKind::bombardment &&
             e.spell != 88u)) {
          subtickDynamic = true;
          break;
        }
      }
    }
  }

  const bool canUsePostDrawCache = (stateOverride == nullptr || stateOverride == current_.get());
  const PostDrawCacheKey postKey{
      epoch_,
      currentStateRevision(),
      state.native.tick,
      deathFinaleTicks_,
      state.native.cellEpoch,
      dims.x, dims.y, dims.z,
      cam.view, cam.span, cam.diagonal, cam.cutLevel, cam.mode,
      cam.column, cam.row,
      cam.f11, cam.f15, cam.f41, cam.f45, cam.f49, cam.f4d, cam.f51, cam.f55,
      cam.wrapColumnPriority, cam.wrapRowPriority,
      cam.specialLayer,
      vp.left, vp.top, vp.right, vp.bottom,
      maxExtra,
      inWorldSpellVfx_,
      inWorldFogOfWar_,
      usePe32Light,
      inWorldAmbientEnvironment_,
      bindings_.enableStatusPrintFx,
      fowRev,
      visibilityRevision_,
      envCfg.enableWaterVfx,
      envCfg.enableWeatherVfx,
      envCfg.waterLevel,
      envCfg.weather.kind,
      envCfg.weather.intensity,
      weatherOverrideRevision_,
      bloodSplatters_.size(),
      transientEffects_.size(),
      nextTransientEffectSlot_,
      wizardDeathEffects_.size(),
      nextWizardDeathSlot_,
      wizardDeathFireworks_.size(),
      pe32Particles_ ? pe32Particles_->activeCount() : 0u,
      totalPe32ParticlesSpawned_,
      pe32Lightning_ ? pe32Lightning_->activeCount() : 0u,
      totalPe32LightningBoltsSpawned_,
      pe32MagicMist_ && pe32MagicMist_->active(),
      subtickDynamic,
      subtickDynamic ? visualTickOffset : 0.0,
  };

  if (canUsePostDrawCache && cachedPostDrawsValid_ && cachedPostDrawsKey_ == postKey) {
    next.postDraws = cachedPostDraws_;
    lastVfxStats_ = cachedPostDrawStats_;
    ++postDrawCacheHits_;
  } else {
    std::optional<std::vector<encounter::MissionPortal>> portals;
    if (mission_)
      portals = mission_->portals();
    const std::vector<render::SceneDraw> *precomputedFow = nullptr;
    static const std::vector<render::SceneDraw> kNoOverlayFow;
    if (inWorldFogOfWar_ && dims.x > 0 && dims.y > 0 && dims.z > 0 &&
        fowGrid.size() == mapArea) {
      if (usePe32Light) {
        // Native PE32 3D per-tile palette shading (source.publishedLight) handles FOW
        // directly in SceneSession without blocky 2D screen-space quadtree rectangles.
        precomputedFow = &kNoOverlayFow;
      } else {
        const FowCacheKey key{
            dims.x, dims.y, dims.z,
            cam.view, cam.span, cam.diagonal, cam.cutLevel, cam.mode,
            cam.column, cam.row,
            cam.f11, cam.f15, cam.f41, cam.f45, cam.f49, cam.f4d, cam.f51, cam.f55,
            cam.wrapColumnPriority, cam.wrapRowPriority,
            cam.specialLayer,
            vp.left, vp.top, vp.right, vp.bottom,
            fowRev,
        };
        if (!cachedFowValid_ || !(cachedFowKey_ == key)) {
          const auto transform = buildEncounterFogTransform(dims.x, dims.y, dims.z, cam);
          render::IsometricFogStyle style;
          style.minTileSize = 8;
          style.bilinearFeather = true;
          cachedFowDraws_ = render::emitIsometricFogOfWarDraws(
              dims.x, dims.y, fowGrid, transform, vp, style);
          cachedFowKey_ = key;
          cachedFowValid_ = true;
        }
        precomputedFow = &cachedFowDraws_;
      }
    }
    const std::vector<render::SceneDraw> *precomputedWater = nullptr;
    std::size_t precomputedWaterTiles = 0u;
    if (canUsePostDrawCache && inWorldAmbientEnvironment_ &&
        envCfg.enableWaterVfx && envCfg.waterLevel > 0u) {
      const WaterCacheKey wkey{
          epoch_,
          state.native.cellEpoch,
          state.native.tick / 2u,
          dims.x, dims.y, dims.z,
          cam.view, cam.span, cam.diagonal, cam.cutLevel, cam.mode,
          cam.column, cam.row,
          cam.f11, cam.f15, cam.f41, cam.f45, cam.f49, cam.f4d, cam.f51, cam.f55,
          cam.wrapColumnPriority, cam.wrapRowPriority,
          cam.specialLayer,
          vp.left, vp.top, vp.right, vp.bottom,
          envCfg.waterLevel,
          inWorldFogOfWar_,
          inWorldFogOfWar_ ? fowRev : 0u,
          envCfg.maxWaterTiles,
      };
      if (cachedWaterValid_ && cachedWaterKey_ == wkey) {
        ++waterDrawCacheHits_;
      } else {
        static const std::vector<std::uint8_t> kNoFogVisibility;
        const auto waterTiles = buildEncounterWaterTiles(
            state, cam, vp, envCfg.waterLevel, envCfg.terrainCatalog,
            inWorldFogOfWar_ ? fowGrid : kNoFogVisibility, envCfg.maxWaterTiles);
        cachedWaterTileCount_ = waterTiles.size();
        if (!waterTiles.empty()) {
          auto style = envCfg.waterStyle;
          style.shimmerMode = render::CompositeMode::additive;
          style.foamMode = render::CompositeMode::additive;
          const float waterTimeSeconds = static_cast<float>((state.native.tick / 2u) * 0.16);
          cachedWaterDraws_ = render::emitWaterSurfaceDraws(
              waterTiles, vp, waterTimeSeconds, style);
        } else {
          cachedWaterDraws_.clear();
        }
        cachedWaterKey_ = wkey;
        cachedWaterValid_ = true;
      }
      precomputedWater = &cachedWaterDraws_;
      precomputedWaterTiles = cachedWaterTileCount_;
    }
    const std::vector<encounter::RealmPowerSite> *powerSitesPtr = nullptr;
    if (encounterProfile_ && inWorldSpellVfx_) {
      const auto &sites = cachedPowerSites(state);
      if (!sites.empty())
        powerSitesPtr = &sites;
    }
    next.postDraws = buildEncounterPostDraws(
        state, cam, vp, inWorldSpellVfx_, inWorldFogOfWar_,
        fowGrid, portals ? &*portals : nullptr, maxExtra, &lastVfxStats_,
        bindings_.enableStatusPrintFx ? &effectTypeCatalog_ : nullptr,
        inWorldAmbientEnvironment_ ? &envCfg : nullptr, visualTickOffset,
        precomputedFow,
        (inWorldSpellVfx_ && pe32Particles_) ? &*pe32Particles_ : nullptr,
        (inWorldSpellVfx_ && pe32MagicMist_ && pe32MagicMist_->active()) ? &*pe32MagicMist_ : nullptr,
        powerSitesPtr,
        (inWorldSpellVfx_ && pe32Lightning_) ? &*pe32Lightning_ : nullptr,
        precomputedWater, precomputedWaterTiles);
    if (inWorldSpellVfx_ && !bloodSplatters_.empty() && dims.x > 0 && dims.y > 0) {
      static const render::Image kBloodBright{
          2, 2,
          std::vector<std::uint32_t>(
              4u, static_cast<std::uint16_t>(((122u >> 3) << 11) | ((18u >> 2) << 5) | (18u >> 3)))};
      static const render::Image kBloodDark{
          2, 2,
          std::vector<std::uint32_t>(
              4u, static_cast<std::uint16_t>(((86u >> 3) << 11) | ((12u >> 2) << 5) | (12u >> 3)))};
      const reconstruction::TerrainViewProjection proj(dims.x, dims.y, cam);
      const bool hasVis =
          inWorldFogOfWar_ && currentVisibility_.size() == std::size_t(dims.x) * std::size_t(dims.y);
      for (const auto &sp : bloodSplatters_) {
        if (sp.cell.x < 0 || sp.cell.x >= dims.x || sp.cell.y < 0 || sp.cell.y >= dims.y)
          continue;
        if (hasVis && currentVisibility_[std::size_t(sp.cell.y) * std::size_t(dims.x) +
                                         std::size_t(sp.cell.x)] == 0u)
          continue;
        const auto [cx, cy] = proj.project(sp.fine.x, sp.fine.y, sp.fine.z);
        if (cx < vp.left - 24 || cx >= vp.right + 24 || cy < vp.top - 24 || cy >= vp.bottom + 24)
          continue;
        std::uint32_t rng = sp.seed ? sp.seed : 0x51a77e1u;
        for (int k = 0; k < 5; ++k) {
          rng = rng * 1664525u + 1013904223u;
          const int ox = int((rng >> 16) % 21u) - 10;
          rng = rng * 1664525u + 1013904223u;
          const int oy = int((rng >> 16) % 11u) - 5;
          render::SceneDraw d;
          d.anchorX = cx + ox;
          d.anchorY = cy + oy;
          d.viewport = vp;
          d.clip = true;
          d.visible = true;
          d.colourRectangle = render::ColourRectangle{(k % 2 == 0) ? kBloodBright : kBloodDark};
          next.postDraws.push_back(std::move(d));
        }
      }
    }
    if (inWorldSpellVfx_ &&
        (!wizardDeathEffects_.empty() || !wizardDeathFireworks_.empty() || !transientEffects_.empty()) &&
        dims.x > 0 && dims.y > 0) {
      const reconstruction::TerrainViewProjection proj(dims.x, dims.y, cam);
      const bool hasVis =
          inWorldFogOfWar_ && currentVisibility_.size() == std::size_t(dims.x) * std::size_t(dims.y);
      auto lightCellVisible = [&](int cx, int cy) -> bool {
        if (!hasVis)
          return true;
        if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
          return false;
        return currentVisibility_[std::size_t(cy) * std::size_t(dims.x) + std::size_t(cx)] >= 2u;
      };
      std::vector<render::DynamicPointLight> deathLights;
      deathLights.reserve(wizardDeathEffects_.size() + wizardDeathFireworks_.size() + transientEffects_.size());
      for (const auto &eff : wizardDeathEffects_) {
        if (!lightCellVisible(eff.cell.x, eff.cell.y))
          continue;
        const auto [sx, sy] = proj.project(eff.fine.x, eff.fine.y, std::max(0, eff.fine.z - 28));
        const float lifeFrac = std::clamp(1.0f - float(eff.ageTicks) / 40.0f, 0.0f, 1.0f);
        const float pulse = eff.ageTicks < 6u
                                ? (0.65f + 0.35f * (float(eff.ageTicks) / 5.0f))
                                : lifeFrac;
        const int radius = std::clamp(int(std::lround(70.0f + 55.0f * pulse)), 24, 136);
        const std::uint8_t intensity =
            static_cast<std::uint8_t>(std::clamp(int(std::lround(175.0f * pulse)), 16, 210));
        deathLights.push_back({sx, sy - 8, radius, render::Rgb8{255, 218, 132}, intensity});
      }
      const double alpha = std::clamp(1.0 + visualTickOffset, 0.0, 1.0);
      const int spanFx = dims.x * 32;
      const int spanFy = dims.y * 32;
      auto wrapFine = [](int v, int span) {
        if (span <= 0)
          return 0;
        int r = v % span;
        return r < 0 ? r + span : r;
      };
      auto wrappedDelta = [](int cur, int old, int span) {
        int d = cur - old;
        if (span > 0) {
          if (d > span / 2)
            d -= span;
          else if (d < -span / 2)
            d += span;
        }
        return d;
      };
      for (const auto &fw : wizardDeathFireworks_) {
        if (!lightCellVisible(fw.fine.x >> 5, fw.fine.y >> 5))
          continue;
        const int dx = wrappedDelta(fw.fine.x, fw.prevFine.x, spanFx);
        const int dy = wrappedDelta(fw.fine.y, fw.prevFine.y, spanFy);
        const int ix = wrapFine(int(std::lround(double(fw.prevFine.x) + double(dx) * alpha)), spanFx);
        const int iy = wrapFine(int(std::lround(double(fw.prevFine.y) + double(dy) * alpha)), spanFy);
        const int iz = int(std::lround(double(fw.prevFine.z) + double(fw.fine.z - fw.prevFine.z) * alpha));
        const auto [sx, sy] = proj.project(ix, iy, iz);
        const render::Rgb8 rgb = fw.colorIndex == 0u
                                     ? render::Rgb8{116, 156, 255}
                                     : (fw.colorIndex == 1u ? render::Rgb8{120, 245, 148}
                                                            : render::Rgb8{255, 132, 104});
        deathLights.push_back({sx, sy, 24, rgb, 28u});
      }
      // Transient effects (summons, explosions, Bury, pickups) illuminate through
      // the 3D pe32LightFow_ tile lightmap when effects.cfg LightSourceDiameter > 0,
      // never via 2D additive spotlight discs over sprites.
      if (!deathLights.empty()) {
        auto lightDraws = render::emitDynamicPointLightDraws(deathLights, vp, 192u);
        next.postDraws.insert(next.postDraws.end(),
                              std::make_move_iterator(lightDraws.begin()),
                              std::make_move_iterator(lightDraws.end()));
      }
    }
    if (inWorldFogOfWar_ && usePe32Light) {
      lastVfxStats_.fowShadedTiles = pe32LightShadedTiles_;
    }
    if (canUsePostDrawCache) {
      cachedPostDraws_ = next.postDraws;
      cachedPostDrawStats_ = lastVfxStats_;
      cachedPostDrawsKey_ = postKey;
      cachedPostDrawsValid_ = true;
    }
  }

  render::SceneBatchBudget budget;
  if (bindings_.animations.size() > 1) {
    budget.draws = 4096;
    budget.time = std::chrono::milliseconds(50);
  }
  pendingGpuFrame_ = scene_->renderAndPresentGpu(next, budget);
  scene_->reclaimPlan(std::move(frame_));
  frame_ = std::move(next);
  ++renderedFrameCount_;
  lastStepTiming_.renderMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - renderStart)
          .count();
}

void EncounterScene::setInWorldSpellVfx(bool enabled) {
  if (inWorldSpellVfx_ == enabled)
    return;
  inWorldSpellVfx_ = enabled;
  redraw(scene_->recompose());
}

void EncounterScene::setInWorldFogOfWar(bool enabled) {
  if (inWorldFogOfWar_ == enabled)
    return;
  inWorldFogOfWar_ = enabled;
  lastSyncedPublishTick_ = UINT32_MAX;
  cachedPublishedLight_.reset();
  publishState(committed());
}

void EncounterScene::setInWorldAmbientEnvironment(bool enabled) {
  if (inWorldAmbientEnvironment_ == enabled)
    return;
  inWorldAmbientEnvironment_ = enabled;
  redraw(scene_->recompose());
}

void EncounterScene::setWeatherOverride(std::optional<render::WeatherConfig> weather) {
  weatherOverride_ = std::move(weather);
  ++weatherOverrideRevision_;
  if (inWorldAmbientEnvironment_)
    redraw(scene_->recompose());
}

void EncounterScene::capturePreviousFinePositions(const command_session::Continuation &state) {
  previousFinePositions_.clear();
  for (unsigned i = 0; i < state.world.creatures.size(); ++i) {
    const auto &a = state.world.creatures[i];
    if (!a.ai.active || i >= state.generations.size() || !state.generations[i])
      continue;
    const SceneIdentity id{game::Family::creature, i, state.generations[i]};
    previousFinePositions_[id] = {a.finePosition.x, a.finePosition.y, a.finePosition.z};
  }
  if (state.native.wizards) {
    const std::size_t effLimit =
        std::min<std::size_t>(state.native.wizards->effects.size(), effect_slots::kPrimaryCap);
    for (unsigned ei = 0; ei < effLimit; ++ei) {
      const auto &ef = state.native.wizards->effects[ei];
      if (!ef.active || !ef.extended || !ef.placement.active ||
          (ef.extended->kind != command_session::NativeExtendedEffectKind::areaProjectile &&
           ef.extended->kind != command_session::NativeExtendedEffectKind::summonThrow &&
           ef.extended->kind != command_session::NativeExtendedEffectKind::castDelivery))
        continue;
      const int lift =
          ef.extended->kind == command_session::NativeExtendedEffectKind::areaProjectile ? 16 : 0;
      const SceneIdentity id{game::Family::missileEffect, effect_slots::kPrimaryBase + ei,
                             ef.generation ? ef.generation : 1u};
      previousFinePositions_[id] = {int(ef.placement.units[0]),
                                    int(ef.placement.units[1]),
                                    int(ef.placement.units[2]) + lift};
    }
  }
  const std::size_t projLimit =
      std::min<std::size_t>(state.native.projectiles.size(), effect_slots::kProjectileCap);
  for (unsigned pi = 0; pi < projLimit; ++pi) {
    const auto &pr = state.native.projectiles[pi];
    if (!pr.active || !pr.placement.active || !pr.generation)
      continue;
    const SceneIdentity id{game::Family::missileEffect, effect_slots::kProjectileBase + pi,
                           pr.generation};
    previousFinePositions_[id] = {int(pr.placement.units[0]),
                                  int(pr.placement.units[1]),
                                  int(pr.placement.units[2])};
  }
}

void EncounterScene::attachPublishedLight(
    SceneSourceSnapshot &source,
    const command_session::Continuation &state) const {
  if (terrainTintOverride_)
    source.terrainTint = terrainTintOverride_;
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const bool hasPe32Grid =
      pe32LightConfig_.fowAndLightsEnabled &&
      pe32LightSeeded_ &&
      pe32LightFow_.has_value() &&
      pe32LightFow_->width() == dims.x &&
      pe32LightFow_->height() == dims.y &&
      pe32LightFow_->depth() == dims.z;
  const std::uint32_t specialLayer = scene_ ? scene_->camera().specialLayer : manifest_.camera.specialLayer;
  const bool hasWaterLayer = specialLayer > 0u && specialLayer < unsigned(dims.z);
  if (!hasPe32Grid && !hasWaterLayer)
    return;

  const CachedLightKey lkey{inWorldFogOfWar_, hasPe32Grid, hasWaterLayer,
                            lightVisibilityRevision_, manifest_.shading.count,
                            dims.x, dims.y, dims.z};
  if (cachedPublishedLight_ && cachedLightKey_ == lkey) {
    source.sharedPublishedLight = cachedPublishedLight_;
    return;
  }

  const std::size_t halfZ = static_cast<std::size_t>((dims.z + 1) / 2);
  const std::size_t total =
      static_cast<std::size_t>(dims.x) * static_cast<std::size_t>(dims.y) * halfZ;
  auto light = std::make_shared<ScenePublishedLight>();
  // Exact Chaos.exe 0x004fcf50 (DAT_005e41ac = 0x100 / TerrainLightLevels):
  // CFG/prefs.cfg defaults to TerrainLightLevels=256 (quantum=1), whereas
  // hardcoding quantum=4 truncated 75% of shaded tiles upward by +1..+3 light units.
  const unsigned shadingLevels = std::clamp(manifest_.shading.count, 1u, 256u);
  light->quantum = std::max(1, static_cast<int>(256u / shadingLevels));
  // Retail Chaos.exe (0x004bfda0 TerrainView::TerrainView, 0x004f849d imul 0x71(%esi),%edi):
  // TerrainView+0x71 (0x006899a1) is never written and remains 0 in .bss (chaos.cfg's
  // UWLightGradient at 0x00657fe4 is parsed at 0x004e5461 but never read). Using a non-zero
  // ramp crushes deep underwater tiles (e.g., Greek 6 Styx z=1..4) to near-black.
  light->layerRamp = 0;
  light->forceVisible = true;
  if (!inWorldFogOfWar_ || !hasPe32Grid) {
    light->samples.assign(total, 0);
  } else {
    const auto &raw = pe32LightFow_->displayGrid();
    light->samples.resize(total);
    // Use the authentic PE32 3D octant light/FOW field directly (LightRamp=7,
    // AmbientLight=-50) without artificially over-brightening the inner ring.
    for (std::size_t i = 0; i < total; ++i) {
      const int v = static_cast<int>(raw[i]);
      light->samples[i] = static_cast<std::int8_t>(
          std::clamp(v, static_cast<int>(render::kPe32LightDarkest), 0));
    }
  }
  cachedLightKey_ = lkey;
  cachedPublishedLight_ = light;
  source.sharedPublishedLight = std::move(light);
}

void EncounterScene::applyPowerPointTerrainAnimation(
    SceneSourceSnapshot &source,
    const command_session::Continuation &state) const {
  if (!source.terrain || !encounterProfile_ || !profile_ ||
      powerPointTerrainAnim_.empty())
    return;
  auto &map = *source.terrain;
  const auto &sites = cachedPowerSites(state);
  const std::uint32_t animTick =
      state.native.tick + (mission_ ? mission_->savedWorldCounter() : 0u);
  const unsigned animFrame = powerPointTerrainAnim_.frameAt(animTick);
  if (animFrame >= profile_->terrain.size() ||
      profile_->terrain[animFrame].classification_94 != 16) {
    return;
  }
  // Authentic Chaos.exe 0x4ecc80 -> 0x4f2f20: Place-of-Power center stones loop
  // realm terrain.ani sequence 16 (frames 285..291) continuously.
  for (const auto &site : sites) {
    const auto &pt = site.position;
    const int gz = pt.z - 1;
    if (pt.x < 0 || unsigned(pt.x) >= map.width ||
        pt.y < 0 || unsigned(pt.y) >= map.height ||
        gz < 0 || unsigned(gz) >= map.layers) {
      continue;
    }
    const std::size_t idx =
        (std::size_t(gz) * map.height + std::size_t(pt.y)) * map.width + std::size_t(pt.x);
    if (idx >= map.cells.size())
      continue;
    const unsigned curDef = map.cells[idx].definition;
    if (curDef < 285u || curDef > 291u)
      continue;
    map.cells[idx].definition = std::uint16_t(animFrame);
  }
}

void EncounterScene::applyPowerPointChargeEffects(
    SceneSourceSnapshot &source,
    const command_session::Continuation &state) const {
  if (!encounterProfile_ || !powerPointChargeVisual_ || powerSiteEffects_.empty())
    return;
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const auto &sites = cachedPowerSites(state);
  const std::size_t count = std::min(sites.size(), powerSiteEffects_.size());
  const auto &vis = *powerPointChargeVisual_;
  const bool hasFow = inWorldFogOfWar_ && currentVisibility_.size() ==
                                              std::size_t(dims.x) * std::size_t(dims.y);
  for (std::size_t i = 0; i < count; ++i) {
    const auto &st = powerSiteEffects_[i];
    if (st.phase == PowerSiteEffectState::Phase::idle)
      continue;
    const PowerPointChargeVisual::FrameStep *step = nullptr;
    if (st.phase == PowerSiteEffectState::Phase::windup && st.index < vis.windup.size())
      step = &vis.windup[st.index];
    else if (st.phase == PowerSiteEffectState::Phase::sustain && st.index < vis.sustain.size())
      step = &vis.sustain[st.index];
    else if (st.phase == PowerSiteEffectState::Phase::winddown && st.index < vis.winddown.size())
      step = &vis.winddown[st.index];
    if (!step)
      continue;
    const auto &site = sites[i];
    if (site.position.x < 0 || site.position.x >= dims.x ||
        site.position.y < 0 || site.position.y >= dims.y ||
        site.position.z < 0 || site.position.z >= dims.z)
      continue;
    if (hasFow) {
      const std::uint8_t cellVis = currentVisibility_[
          std::size_t(site.position.y) * std::size_t(dims.x) + std::size_t(site.position.x)];
      if (cellVis < 2u)
        continue;
      if (site.controllingActor >= 0 &&
          unsigned(site.controllingActor) < state.world.creatures.size() &&
          !actorVisibleToLocal(state, unsigned(site.controllingActor)))
        continue;
    }
    // Exact Chaos.exe 0x49d120 / 0x494ab0 case 0x11 / [FXA_17]:
    // Spawn Effect Type 0x11 at (x*32+16, y*32+16, (z+1)*16) with SpritePrinter = TRANSPARENT (2),
    // LightSourceAffected = TRUE, LightSourceDiameter = 0.
    // SceneSession projects non-cell-projected entities at visit(z).anchorY + 16 for fineZ = z*16,
    // so fineZ = (z+1)*16 matches both Chaos.exe's depth layer and visit(z+1).anchorY via dy - 16.
    if (i >= effect_slots::kPowerPointCap)
      break;
    SceneEntitySource entity;
    entity.identity = {game::Family::missileEffect,
                       effect_slots::kPowerPointBase + static_cast<std::uint32_t>(i), 1u};
    entity.type = 0x11u;
    entity.owner = -1;
    entity.requiresLightAdmission = false;
    entity.cell = {site.position.x, site.position.y,
                   std::clamp(site.position.z + 1, 0, dims.z - 1)};
    entity.fine = {site.position.x * 32 + 16, site.position.y * 32 + 16,
                   (site.position.z + 1) * 16};
    entity.effectDraw = SceneEffectDrawState{vis.printerKind, true, true, false, false};
    SceneLayerSource layer;
    layer.channel = 3;
    layer.kind = static_cast<int>(vis.printerKind);
    layer.lit = true;
    layer.priority = 7;
    layer.animation.resource = vis.resource;
    layer.animation.fixedFrame = step->frame;
    layer.animation.fixedFrameOffset =
        reconstruction::AnimationOffset{step->dx, step->dy - 16};
    entity.layers.push_back(std::move(layer));
    source.entities.push_back(std::move(entity));
  }
}

void EncounterScene::applyPortalVisualEffects(
    SceneSourceSnapshot &source,
    const command_session::Continuation &state) const {
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const bool hasFow = inWorldFogOfWar_ && currentVisibility_.size() ==
                                              std::size_t(dims.x) * std::size_t(dims.y);
  auto cellExplored = [&](int x, int y) -> bool {
    if (!hasFow)
      return true;
    if (x < 0 || x >= dims.x || y < 0 || y >= dims.y)
      return false;
    return currentVisibility_[std::size_t(y) * std::size_t(dims.x) + std::size_t(x)] > 0u;
  };
  auto wrapAxis = [](int v, int span) -> int {
    if (span <= 0)
      return 0;
    int r = v % span;
    return r < 0 ? r + span : r;
  };

  // 1. Exact Chaos.exe Effect Type 0x4e (PORTAL_VISUAL, ANI_95: Effects10.ani seq 2,
  //    SpritePrinter = TRANSPARENT / kind 2, LightSourceAffected = TRUE, ClippedToHeight = TRUE)
  //    spawned at (x*32+16, y*32+16, (z+1)*16) looping infinitely over the 0x16e stone pedestal.
  if (portalVisual_ && !portalVisualStates_.empty()) {
    const auto &vis = *portalVisual_;
    for (std::size_t i = 0; i < portalVisualStates_.size(); ++i) {
      const auto &st = portalVisualStates_[i];
      if (st.phase == PortalVisualState::Phase::idle)
        continue;
      const PowerPointChargeVisual::FrameStep *step = nullptr;
      if (st.phase == PortalVisualState::Phase::windup && st.index < vis.windup.size())
        step = &vis.windup[st.index];
      else if (st.phase == PortalVisualState::Phase::sustain && st.index < vis.sustain.size())
        step = &vis.sustain[st.index];
      else if (st.phase == PortalVisualState::Phase::winddown && st.index < vis.winddown.size())
        step = &vis.winddown[st.index];
      if (!step)
        continue;
      if (st.cell.x < 0 || st.cell.x >= dims.x ||
          st.cell.y < 0 || st.cell.y >= dims.y ||
          st.cell.z < 0 || st.cell.z >= dims.z)
        continue;
      if (!cellExplored(st.cell.x, st.cell.y))
        continue;
      if (i >= effect_slots::kPortalCap)
        break;
      const int vz = std::clamp(st.cell.z + 1, 0, dims.z - 1);
      SceneEntitySource entity;
      entity.identity = {game::Family::missileEffect,
                         effect_slots::kPortalBase + static_cast<std::uint32_t>(i), 1u};
      entity.type = 0x4eu;
      entity.owner = -1;
      entity.requiresLightAdmission = false;
      entity.cell = {st.cell.x, st.cell.y, vz};
      entity.fine = {st.cell.x * 32 + 16, st.cell.y * 32 + 16, vz * 16};
      entity.effectDraw = SceneEffectDrawState{vis.printerKind, true, true, false, false};
      SceneLayerSource layer;
      layer.channel = 3;
      layer.kind = static_cast<int>(vis.printerKind);
      layer.lit = true;
      layer.priority = 7;
      layer.animation.resource = vis.resource;
      layer.animation.fixedFrame = step->frame;
      layer.animation.fixedFrameOffset =
          reconstruction::AnimationOffset{step->dx, step->dy - 16};
      entity.layers.push_back(std::move(layer));
      source.entities.push_back(std::move(entity));
    }
  }

  // 2. Exact Chaos.exe 0x00493270 -> 4 camera-oriented Effect Type 0x3f (PORTAL_RING,
  //    ANI_68: Effects8.ani seq 1..4, SpritePrinter = TRANSPARENT / kind 2,
  //    [FXA_63] LightSourceAffected = FALSE) spawned at diagonal offsets
  //    (-1,-1), (-1,+1), (+1,+1), (+1,-1) so back quadrants depth-sort behind the wizard
  //    and front quadrants depth-sort in front of the wizard for all 61 ticks.
  if (portalRingVisual_ && !activePortalRings_.empty()) {
    const auto &ringVis = *portalRingVisual_;
    static constexpr int kDiagOffsets[4][2] = {{-1, -1}, {-1, +1}, {+1, +1}, {+1, -1}};
    // Exact Chaos.exe camera-view quadrant mapping table at 0x005dfd78..0x005dfdb8 (0-based).
    static constexpr unsigned kViewQuad[4][4] = {
        {0u, 1u, 2u, 3u},
        {1u, 2u, 3u, 0u},
        {2u, 3u, 0u, 1u},
        {3u, 0u, 1u, 2u},
    };
    const unsigned camView = scene_ ? (scene_->camera().view & 3u) : 0u;
    std::uint32_t ringSlotCursor = 0u;
    for (const auto &ring : activePortalRings_) {
      if (ringSlotCursor + 4u > effect_slots::kPortalRingCap)
        break;
      if (!cellExplored(ring.cell.x, ring.cell.y))
        continue;
      const int cz = std::clamp(ring.cell.z, 0, dims.z - 1);
      for (unsigned q = 0u; q < 4u; ++q) {
        const unsigned seqSlot = kViewQuad[camView][q];
        const auto &frames = ringVis.quadrants[seqSlot];
        if (ring.frameIndex >= frames.size())
          continue;
        const auto &step = frames[ring.frameIndex];
        const int cx = wrapAxis(ring.cell.x + kDiagOffsets[q][0], dims.x);
        const int cy = wrapAxis(ring.cell.y + kDiagOffsets[q][1], dims.y);
        SceneEntitySource entity;
        entity.identity = {game::Family::missileEffect,
                           effect_slots::kPortalRingBase + ringSlotCursor++, 1u};
        entity.type = 0x3fu;
        entity.owner = -1;
        entity.requiresLightAdmission = false;
        entity.cell = {cx, cy, cz};
        entity.fine = {cx * 32 + 16, cy * 32 + 16, cz * 16};
        entity.effectDraw = SceneEffectDrawState{ringVis.printerKind, false, true, false, false};
        SceneLayerSource layer;
        layer.channel = 3;
        layer.kind = static_cast<int>(ringVis.printerKind);
        layer.lit = false; // [FXA_63] LightSourceAffected = FALSE
        layer.priority = 7;
        layer.animation.resource = ringVis.resource;
        layer.animation.fixedFrame = step.frame;
        layer.animation.fixedFrameOffset =
            reconstruction::AnimationOffset{step.dx, step.dy - 16};
        entity.layers.push_back(std::move(layer));
        source.entities.push_back(std::move(entity));
      }
    }
  }
}

bool EncounterScene::actorVisibleToLocal(const command_session::Continuation &state,
                                         unsigned slot) const {
  if (slot >= state.world.creatures.size())
    return false;
  // Exact Chaos.exe 0x004f966b: when g_localOwner == -1 (post-death spectator),
  // all creatures bypass FOW visibility culling.
  if (!observerOwner_.has_value() && state.environment.localOwner < 0 &&
      state.native.wizards && state.native.wizards->economy.originalRules &&
      state.native.wizards->quickBattleRuntimes.empty()) {
    return true;
  }
  const auto &actor = state.world.creatures[slot];
  const int localOwner = viewOwner(state);
  if (actor.ai.owner == localOwner)
    return true;
  if (actor.specialVision > 0 && actor.ai.visible[unsigned(localOwner)] == 0u)
    return false;
  if (!inWorldFogOfWar_ || !state.native.ownerVisibility)
    return true;
  return actor.ai.visible[unsigned(localOwner)] != 0u;
}

bool EncounterScene::actorVisibleToLocal(unsigned slot) const {
  return actorVisibleToLocal(committed(), slot);
}

void EncounterScene::applyEntityVisibilityPolicy(
    SceneSourceSnapshot &source,
    const command_session::Continuation &state) const {
  const bool spectatorPostDeath =
      !observerOwner_.has_value() && state.environment.localOwner < 0 &&
      state.native.wizards && state.native.wizards->economy.originalRules &&
      state.native.wizards->quickBattleRuntimes.empty();
  const int localOwner = viewOwner(state);
  if (!state.native.ownerVisibility || spectatorPostDeath) {
    source.entityVisibilityPlayer = -1;
    return;
  }
  source.entityVisibilityPlayer = localOwner;
  if (!inWorldFogOfWar_) {
    for (auto &entity : source.entities) {
      if (entity.identity.family != game::Family::creature)
        continue;
      if (actorVisibleToLocal(state, entity.identity.slot))
        entity.visible[unsigned(localOwner)] = 1u;
    }
  }
}

void EncounterScene::publish(SceneSourceSnapshot source,
                             const command_session::Continuation *stateOverride,
                             double visualTickOffset) {
  const auto &lightState = stateOverride ? *stateOverride : committed();
  if (mission_ && mission_->savedWorldCounter() > 0u)
    source.waveTickOffset = mission_->savedWorldCounter();
  if (!source.traversalViewport)
    source.traversalViewport = reconstruction::terrainTraversalViewport(manifest_.viewport);
  applyEntityVisibilityPolicy(source, lightState);
  applyPowerPointTerrainAnimation(source, lightState);
  applyPowerPointChargeEffects(source, lightState);
  applyPortalVisualEffects(source, lightState);
  applyHermesVisual(source, lightState);
  applyBattlefieldSprites(source, lightState);
  attachPublishedLight(source, lightState);
  std::size_t lutActors = 0;
  std::size_t pfxActors = 0;
  for (const auto &entity : source.entities) {
    bool hasLut = false;
    bool hasPfx = false;
    for (const auto &layer : entity.layers) {
      if (layer.colorLut != render::ColorLutEffect::normal)
        hasLut = true;
      if (layer.printFxStep.has_value())
        hasPfx = true;
    }
    if (hasLut)
      ++lutActors;
    if (hasPfx)
      ++pfxActors;
  }
  lastColorLutActors_ = lutActors;
  lastPrintFxActors_ = pfxActors;
  const auto tick = source.tick;
  const auto sourceEpoch = source.epoch;
  SceneFrameOptions frameOptions;
  if (preparedEpoch_ == sourceEpoch && tick > preparedTick_) {
    for (const auto &entity : source.entities) {
      if (entity.identity.family != game::Family::creature || entity.type != 0)
        continue;
      const bool hasOwnedAniLayer = std::any_of(
          entity.layers.begin(), entity.layers.end(), [](const SceneLayerSource &layer) {
            return !layer.animation.fixedFrame && !layer.animation.continuation &&
                   !layer.animation.pose;
          });
      if (hasOwnedAniLayer)
        frameOptions.visualTicks.push_back(entity.identity);
    }
  }
  const auto prepareStart = std::chrono::steady_clock::now();
  auto next = scene_->prepare(std::move(source), frameOptions);
  lastStepTiming_.prepareMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - prepareStart)
          .count();
  preparedEpoch_ = sourceEpoch;
  preparedTick_ = tick;
  redraw(std::move(next), stateOverride, visualTickOffset);
  tick_ = tick;
}

void EncounterScene::syncRoofCutLevel(const command_session::Continuation &state) {
  if (!scene_ || lockRoofCutLevel_)
    return;
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 2 ||
      state.native.cells.size() !=
          std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z)) {
    return;
  }
  auto wrapAxis = [](int coord, int span) {
    int r = coord % span;
    return r < 0 ? r + span : r;
  };
  auto hasSolidAt = [&](int x, int y, int z) -> bool {
    if (dims.x <= 0 || dims.y <= 0 || z < 0 || z >= dims.z)
      return false;
    const int wx = wrapAxis(x, dims.x);
    const int wy = wrapAxis(y, dims.y);
    const auto &cell = state.native.cells[(std::size_t(z) * dims.y + wy) * dims.x + wx];
    return cell.kind != 0u;
  };
  bool underRoof = false;
  int cutBaseZ = dims.z;
  int firstRoofZ = dims.z;
  auto cam = scene_->camera();
  auto probeCellRoof = [&](int px, int py, int pz) {
    const int zMin = pz + 2;
    const int zMax = std::min(dims.z - 1, pz + 10);
    for (int rz = zMin; rz <= zMax && !underRoof; ++rz) {
      if (!hasSolidAt(px, py, rz))
        continue;
      int coveredCols = 0;
      for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
          if (hasSolidAt(px + dx, py + dy, rz) ||
              hasSolidAt(px + dx, py + dy, rz - 1) ||
              hasSolidAt(px + dx, py + dy, rz + 1)) {
            ++coveredCols;
          }
        }
      }
      if (coveredCols >= 6) {
        underRoof = true;
        firstRoofZ = rz;
        cutBaseZ = pz;
      }
    }
  };
  // Exact Chaos.exe 0x00567e3d (ScriptManager::ExecuteDialogue G07):
  // When a tutorial/mission dialogue focuses a covered indoor speaker or creature,
  // auto-peel the overhead roof so the subject remains clearly visible.
  if (dialogueFocus_.active) {
    probeCellRoof(dialogueFocus_.speakerCell.x, dialogueFocus_.speakerCell.y,
                  dialogueFocus_.speakerCell.z);
  }
  if (!underRoof && !state.world.creatures.empty()) {
    const auto &wiz = state.world.creatures[0].ai;
    if (wiz.active && wiz.health > 0) {
      cutBaseZ = wiz.position.z;
      auto wrappedAbs = [](int a, int b, int span) {
        int delta = std::abs(a - b);
        return span > 0 ? std::min(delta, span - delta) : delta;
      };
      const int camDist = std::max(wrappedAbs(int(cam.column), wiz.position.x, dims.x),
                                   wrappedAbs(int(cam.row), wiz.position.y, dims.y));
      if (camDist <= 14) {
        probeCellRoof(wiz.position.x, wiz.position.y, wiz.position.z);
      }
    }
  }
  autoRoofCutActive_ = underRoof;
  const std::uint32_t fullCut = static_cast<std::uint32_t>(dims.z);
  const int targetCutZ =
      autoRoofCutActive_ && !manualRoofRemoval_
          ? std::max(cutBaseZ + 1, firstRoofZ - (cam.view == 0u ? 1 : 0))
          : (cutBaseZ + (cam.view == 0u ? 1 : 2));
  const std::uint32_t desiredCut =
      (manualRoofRemoval_ || autoRoofCutActive_)
          ? static_cast<std::uint32_t>(std::clamp(targetCutZ, 1, dims.z))
          : fullCut;
  if (cam.cutLevel != desiredCut || cam.mode != 0u) {
    cam.cutLevel = desiredCut;
    cam.mode = 0u;
    scene_->setCamera(cam);
  }
}

void EncounterScene::setManualRoofRemoval(bool active) {
  if (manualRoofRemoval_ == active)
    return;
  manualRoofRemoval_ = active;
  lastSyncedPublishTick_ = UINT32_MAX;
  publishState(committed());
}
} // namespace mnm::scene
