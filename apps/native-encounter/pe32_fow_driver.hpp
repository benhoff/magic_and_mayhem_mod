#pragma once

#include "../command-session/runtime.hpp"
#include "../../renderer/scenes/pe32_light_fow_mist.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mnm::encounter {

// Shared stateful driver for Chaos.exe's 5-buffer 3D toroidal FOW & dynamic lighting
// grid (0x004f27a0 / 0x004f27d0 / 0x004f2dd0 / 0x0051ea96 / 0x005670b1).
//
// Used by both the headless PE32 parity dumper (pe32_parity_dump_main.cpp) and the
// live Qt/OpenGL game (EncounterScene::updateMinimapVisibility) so PE32 FOW rules
// (fixed pe32PhaseSlots probe ordering, spawn/teleport force-refresh, Subversion
// non-refresh, Hermes localized reveal, and pre/post-FOW dialogue illumination) stay
// strictly unified without duplicating logic across harness and renderer.
class Pe32FowDriver {
public:
  struct StepOptions {
    int localOwner = 0;
    bool spectatorPostDeath = false;
    int spectatorCameraX = 0;
    int spectatorCameraY = 0;
    bool detectSpawnsAndTeleports = true;
    bool suppressHermesFallback = false;
    // true: literal Chaos.exe rep movsd (stampPe32ImmediateFowReveal) for oracle hash parity.
    // false: live-renderer stampImmediateFowReveal (preserves reveal across 2-tick dynLights).
    bool strictPe32ImmediateReveal = false;
    const std::vector<render::Pe32DynamicLightSource> *dynamicLights = nullptr;
    // Slots deployed in Phase 24 (EventManager::Update, AFTER Phase 23 UpdateFow):
    // excluded from the current tick's Phase 23 probes, with 0x004f2dd0 force-refresh
    // deferred until after stepTick so it runs on tick t+1.
    const std::vector<unsigned> *postFowDeployedSlots = nullptr;
    // Optional pre-Phase-24 creature positions for actors relocated by post-FOW
    // EVT Script VM actions on the current tick (pairs of {nativeSlot, preEvtCell}).
    const std::vector<std::pair<unsigned, command_session::model::Cell>> *preFowPositionOverrides =
        nullptr;
  };

  struct StepResult {
    render::Pe32LightFowStepReport report{};
    bool startedFullCycle = false;
    bool triggeredForceRefresh = false;
    bool appliedImmediateReveal = false;
  };

  // Exact Chaos.exe 0x004f287b..0x004f28b2 (LightMap::UpdateCreatureFow):
  // another army shares FOW vision with localOwner iff BOTH friendly (+0x18)
  // and sharedVision/canView (+0x20, ownerVisibility->sharing) are set.
  static bool ownerSharesFowVision(const command_session::Continuation &c,
                                   int owner, int localOwner) {
    if (owner < 0 || owner >= 8 || localOwner < 0 || localOwner >= 8)
      return false;
    if (owner == localOwner)
      return true;
    if (c.world.relation[static_cast<std::size_t>(owner)]
                        [static_cast<std::size_t>(localOwner)] == 0)
      return false;
    if (c.native.ownerVisibility) {
      return c.native.ownerVisibility->sharing[static_cast<std::size_t>(owner)]
                                              [static_cast<std::size_t>(localOwner)] != 0;
    }
    return true;
  }

  // Exact Chaos.exe 0x004f27d0 (UpdateFow): iterates fixed CreatureManager pool
  // slots (pe32PhaseSlots) with fowCursor_ (0x006e8d9c), skipping inactive/dead
  // slots in place without compacting (and never appending observationPoints) so
  // mid-cycle deaths and .sav slot remapping preserve exact sub-tick assignment.
  static std::vector<render::Pe32FowUnitProbe> buildProbes(
      const command_session::Continuation &c,
      const std::vector<bool> *skipMask = nullptr,
      const std::vector<std::pair<unsigned, command_session::model::Cell>>
          *positionOverrides = nullptr) {
    auto probePositionFor = [&](std::size_t ci,
                                const command_session::model::Cell &cur) {
      if (positionOverrides) {
        for (const auto &kv : *positionOverrides) {
          if (kv.first == ci)
            return kv.second;
        }
      }
      return cur;
    };
    std::vector<render::Pe32FowUnitProbe> probes;
    if (!c.native.pe32PhaseSlots.empty()) {
      std::size_t maxSlot = c.world.creatures.size();
      for (std::size_t ci = 0u;
           ci < c.world.creatures.size() && ci < c.native.pe32PhaseSlots.size(); ++ci) {
        const unsigned pSlot = c.native.pe32PhaseSlots[ci];
        if (pSlot != UINT32_MAX && static_cast<std::size_t>(pSlot) + 1u > maxSlot)
          maxSlot = static_cast<std::size_t>(pSlot) + 1u;
      }
      probes.assign(maxSlot, render::Pe32FowUnitProbe{
                                 0, 0, 0, -1, false, false, render::kPe32FowRadiusIndex});
      for (std::size_t ci = 0u; ci < c.world.creatures.size(); ++ci) {
        const auto &cr = c.world.creatures[ci];
        if (!cr.ai.active)
          continue;
        const unsigned pSlot =
            (ci < c.native.pe32PhaseSlots.size() &&
             c.native.pe32PhaseSlots[ci] != UINT32_MAX)
                ? c.native.pe32PhaseSlots[ci]
                : static_cast<unsigned>(ci);
        if (pSlot >= probes.size())
          continue;
        const bool skipThisTick = (skipMask && ci < skipMask->size() && (*skipMask)[ci]);
        const auto pos = probePositionFor(ci, cr.ai.position);
        probes[pSlot] = {pos.x, pos.y, pos.z,
                         cr.ai.owner, cr.ai.active && !skipThisTick,
                         cr.ai.health > 0u && !skipThisTick,
                         render::kPe32FowRadiusIndex};
      }
    } else {
      probes.reserve(c.world.creatures.size());
      for (std::size_t ci = 0u; ci < c.world.creatures.size(); ++ci) {
        const auto &cr = c.world.creatures[ci];
        const bool skipThisTick = (skipMask && ci < skipMask->size() && (*skipMask)[ci]);
        const auto pos = probePositionFor(ci, cr.ai.position);
        probes.push_back({pos.x, pos.y, pos.z,
                          cr.ai.owner, cr.ai.active && !skipThisTick,
                          cr.ai.health > 0u && !skipThisTick,
                          render::kPe32FowRadiusIndex});
      }
    }
    return probes;
  }

  static void alignMidCycleFromSavedShroud(render::Pe32LightFowGrid &grid,
                                           int subTickOverride,
                                           const command_session::Continuation &c,
                                           int localOwner) {
    render::Pe32VisionRelations initRel;
    initRel.localPlayer = localOwner;
    initRel.alliedSharedVision = [&](int owner, int local) -> bool {
      return ownerSharesFowVision(c, owner, local);
    };
    const auto initProbes = buildProbes(c, nullptr);
    grid.alignMidCycleCursor(subTickOverride, initProbes, initRel);
  }

  static void applyImmediateReveal(render::Pe32LightFowGrid &grid,
                                   const command_session::model::Cell &cell,
                                   bool strictPe32ImmediateReveal,
                                   int radiusIndex = render::kPe32FowRadiusIndex) {
    if (strictPe32ImmediateReveal) {
      grid.stampPe32ImmediateFowReveal(cell.x, cell.y, cell.z, radiusIndex);
    } else {
      grid.stampImmediateFowReveal(cell.x, cell.y, cell.z, radiusIndex);
    }
  }

  static bool applyPreFowIlluminationStamps(
      render::Pe32LightFowGrid &grid,
      const std::vector<command_session::model::Cell> &stamps,
      const std::vector<bool> &preFowFlags,
      std::size_t consumedBefore,
      bool strictPe32ImmediateReveal) {
    bool appliedAny = false;
    for (std::size_t si = consumedBefore; si < stamps.size(); ++si) {
      if (si < preFowFlags.size() && preFowFlags[si]) {
        applyImmediateReveal(grid, stamps[si], strictPe32ImmediateReveal);
        appliedAny = true;
      }
    }
    return appliedAny;
  }

  static bool applyPostFowIlluminationStamps(
      render::Pe32LightFowGrid &grid,
      const std::vector<command_session::model::Cell> &stamps,
      const std::vector<bool> &preFowFlags,
      std::size_t &consumedStamps,
      bool strictPe32ImmediateReveal) {
    bool appliedAny = false;
    for (std::size_t si = consumedStamps; si < stamps.size(); ++si) {
      if (si < preFowFlags.size() && preFowFlags[si])
        continue;
      applyImmediateReveal(grid, stamps[si], strictPe32ImmediateReveal);
      appliedAny = true;
    }
    consumedStamps = stamps.size();
    return appliedAny;
  }

  void reset() {
    seeded_ = false;
    lastLocalOwner_ = -1;
    prevProbesAlive_.clear();
    prevAnyAlive_.clear();
    prevProbePos_.clear();
  }

  bool seeded() const { return seeded_; }

  void seed(const command_session::Continuation &c,
            int localOwner,
            bool spectatorPostDeath = false) {
    prevProbesAlive_.assign(c.world.creatures.size(), false);
    prevAnyAlive_.assign(c.world.creatures.size(), false);
    prevProbePos_.assign(c.world.creatures.size(), command_session::model::Cell{0, 0, 0});
    for (std::size_t s = 0u; s < c.world.creatures.size(); ++s) {
      const auto &cr = c.world.creatures[s];
      if (cr.ai.active && cr.ai.health > 0u) {
        prevAnyAlive_[s] = true;
        if (!spectatorPostDeath && ownerSharesFowVision(c, cr.ai.owner, localOwner)) {
          prevProbesAlive_[s] = true;
          prevProbePos_[s] = cr.ai.position;
        }
      }
    }
    lastLocalOwner_ = spectatorPostDeath ? -1 : localOwner;
    seeded_ = true;
  }

  StepResult step(
      render::Pe32LightFowGrid &grid,
      const command_session::Continuation &c,
      const StepOptions &opts,
      const std::vector<command_session::model::Cell> *stamps = nullptr,
      const std::vector<bool> *preFowFlags = nullptr,
      std::size_t *consumedStamps = nullptr) {
    StepResult out{};
    std::vector<command_session::model::Cell> hermesImmediateReveals;
    std::vector<std::size_t> preFowHermesSpawns;
    std::vector<bool> skipProbeThisTick(c.world.creatures.size(), false);
    bool deferForceRefreshAfterTick = false;
    auto isPostFowDeployed = [&](std::size_t slot) -> bool {
      if (!opts.postFowDeployedSlots)
        return false;
      for (unsigned ds : *opts.postFowDeployedSlots) {
        if (std::size_t(ds) == slot)
          return true;
      }
      return false;
    };

    if (opts.detectSpawnsAndTeleports) {
      const int effectiveOwner = opts.spectatorPostDeath ? -1 : opts.localOwner;
      if (!seeded_) {
        seed(c, opts.localOwner, opts.spectatorPostDeath);
      } else if (!opts.spectatorPostDeath && lastLocalOwner_ >= 0 &&
                 effectiveOwner >= 0 && effectiveOwner != lastLocalOwner_) {
        // Live observer switched perspective (e.g., replay view switch): re-seed
        // for the new local owner and refresh immediately so vision updates cleanly.
        seed(c, opts.localOwner, false);
        grid.requestForceRefresh();
        out.triggeredForceRefresh = true;
      } else {
        if (prevProbesAlive_.size() < c.world.creatures.size()) {
          prevProbesAlive_.resize(c.world.creatures.size(), false);
          prevAnyAlive_.resize(c.world.creatures.size(), false);
          prevProbePos_.resize(c.world.creatures.size(), command_session::model::Cell{0, 0, 0});
        }
        const auto dimsF = c.world.dimensions;
        auto wrappedDelta = [](int a, int b, int span) -> int {
          int d = std::abs(a - b);
          if (span > 0 && d > span / 2)
            d = span - d;
          return d;
        };
        for (std::size_t s = 0u; s < c.world.creatures.size(); ++s) {
          const auto &cr = c.world.creatures[s];
          const bool anyAliveNow = (cr.ai.active && cr.ai.health > 0u);
          const bool nowAlive =
              (!opts.spectatorPostDeath && anyAliveNow &&
               ownerSharesFowVision(c, cr.ai.owner, opts.localOwner));
          if (nowAlive && !prevProbesAlive_[s]) {
            // Chaos.exe 0x004f2dd0: newly summoned/deployed local/allied combat units
            // request an immediate full FOW refresh (resetting fowSubTick -> 0), whereas
            // Hermes/story NPCs (species 27) spawn via 0x00567630 without triggering
            // 0x004f2dd0 or entering the current tick's UpdateFow pass (any DIALOGUE
            // illumination is applied via illuminationStamps / fallback reveal).
            // Owner conversion of an already-living enemy (e.g. SPELL_85 Subversion
            // 0x0051ec40) does NOT call 0x004f2dd0; it enters UpdateFow naturally on its
            // next round-robin sub-tick.
            if (cr.ai.type == 27u) {
              // Exact Chaos.exe 0x00567630 + Phase 23 UpdateFow (0x004f27d0):
              // - Post-FOW Hermes spawns (Phase 24 EventManager::Update) were not
              //   alive during Phase 23 UpdateFow, so skip probing on this tick
              //   and apply the immediate reveal after stepTick.
              // - Pre-FOW Hermes spawns (e.g. Phase 11 TriggerLocation dialogue,
              //   such as Celtic_R6 @t54) ARE in the live creature pool during
              //   Phase 23 UpdateFow: if a forceRefresh executes on the same tick
              //   (e.g. local summon spawn), UpdateFow scans all live slots
              //   including Hermes; otherwise skip probing until the next cycle.
              if (isPostFowDeployed(s)) {
                skipProbeThisTick[s] = true;
                hermesImmediateReveals.push_back(cr.ai.position);
              } else {
                preFowHermesSpawns.push_back(s);
              }
            } else if (!prevAnyAlive_[s]) {
              if (isPostFowDeployed(s)) {
                // Exact Chaos.exe Phase 24 EventManager::Update deployment:
                // Creature::Spawn (0x0048f902..0x0048f916) only calls 0x004f2dd0
                // when creature->owner == localOwner, and does so AFTER Phase 23
                // UpdateFow has already run on tick t, so the unit is absent from
                // tick t's FOW probes and any local force-refresh runs on tick t+1.
                skipProbeThisTick[s] = true;
                if (cr.ai.owner == opts.localOwner)
                  deferForceRefreshAfterTick = true;
              } else if (cr.ai.owner == opts.localOwner) {
                // Exact Chaos.exe 0x0048f902..0x0048f916: summon spawn only calls
                // 0x004f2dd0 (g_fowForceImmediate = 1) when creature->owner == localOwner,
                // NOT for allied owners sharing FOW vision.
                grid.requestForceRefresh();
                out.triggeredForceRefresh = true;
              }
            }
          } else if (nowAlive && prevProbesAlive_[s] && cr.ai.type == 27u) {
            // Dialogue EVT relocation/teleport of Hermes (species 27) stamps an
            // immediate FOW reveal at the new site without resetting fowSubTick.
            const auto &prevPos = prevProbePos_[s];
            const int jump = std::max({wrappedDelta(cr.ai.position.x, prevPos.x, dimsF.x),
                                       wrappedDelta(cr.ai.position.y, prevPos.y, dimsF.y),
                                       std::abs(cr.ai.position.z - prevPos.z)});
            if (jump > 2) {
              hermesImmediateReveals.push_back(cr.ai.position);
            }
          } else if (nowAlive && prevProbesAlive_[s] &&
                     cr.ai.behavior != 15u && cr.ai.behavior != 16u) {
            // Exact Chaos.exe 0x0051ea96: Event 9 Teleport landing (> 1 tile jump)
            // triggers g_fowForceImmediate = 1.
            const auto &prevPos = prevProbePos_[s];
            const int dx = wrappedDelta(cr.ai.position.x, prevPos.x, dimsF.x);
            const int dy = wrappedDelta(cr.ai.position.y, prevPos.y, dimsF.y);
            if (dx > 1 || dy > 1) {
              grid.requestForceRefresh();
              out.triggeredForceRefresh = true;
            }
          }
          prevProbesAlive_[s] = nowAlive;
          prevAnyAlive_[s] = anyAliveNow;
          if (nowAlive)
            prevProbePos_[s] = cr.ai.position;
        }
        if (!grid.forceRefreshPending() && grid.fowSubTick() != 0) {
          for (std::size_t hs : preFowHermesSpawns)
            skipProbeThisTick[hs] = true;
        }
        lastLocalOwner_ = effectiveOwner;
      }
    }

    if (grid.fowSubTick() == 0 || grid.forceRefreshPending())
      out.startedFullCycle = true;

    const auto probes = buildProbes(c, &skipProbeThisTick, opts.preFowPositionOverrides);
    render::Pe32VisionRelations rel;
    if (opts.spectatorPostDeath) {
      rel.localPlayer = -1;
      rel.spectatorCameraX = opts.spectatorCameraX;
      rel.spectatorCameraY = opts.spectatorCameraY;
    } else {
      rel.localPlayer = opts.localOwner;
      rel.alliedSharedVision = [&](int owner, int local) -> bool {
        return ownerSharesFowVision(c, owner, local);
      };
    }

    static const std::vector<render::Pe32DynamicLightSource> kEmptyLights{};
    out.report = grid.stepTick(probes, rel, opts.dynamicLights ? *opts.dynamicLights : kEmptyLights);
    if (deferForceRefreshAfterTick) {
      grid.requestForceRefresh();
    }

    bool hadExplicitIllum = false;
    if (stamps && consumedStamps) {
      static const std::vector<bool> kEmptyFlags{};
      hadExplicitIllum = applyPostFowIlluminationStamps(
          grid, *stamps, preFowFlags ? *preFowFlags : kEmptyFlags,
          *consumedStamps, opts.strictPe32ImmediateReveal);
      if (hadExplicitIllum)
        out.appliedImmediateReveal = true;
    }
    if (!hadExplicitIllum && !opts.suppressHermesFallback) {
      for (const auto &hc : hermesImmediateReveals) {
        applyImmediateReveal(grid, hc, opts.strictPe32ImmediateReveal);
        out.appliedImmediateReveal = true;
      }
    }
    return out;
  }

private:
  bool seeded_ = false;
  int lastLocalOwner_ = -1;
  std::vector<bool> prevProbesAlive_;
  std::vector<bool> prevAnyAlive_;
  std::vector<command_session::model::Cell> prevProbePos_;
};

} // namespace mnm::encounter
