#include "campaign_mission_internal.hpp"
#include "../../game/simulation/pe32_terrain_placement_intel.hpp"
#include "../command-session/native_facing.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include "../command-session/native_regional.hpp"
#include "../command-session/native_regional_graph.hpp"
#include "species.hpp"
#include "spell_catalog.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace mnm::encounter {
using namespace mission_detail;

namespace {

bool isPlannerOwnedSlot(const cs::Continuation &c, unsigned slot) {
  if (!c.native.ownerPlanner)
    return false;
  const auto &primary = *c.native.ownerPlanner;
  return primary.actor == slot ||
         std::find(primary.members.begin(), primary.members.end(), slot) !=
             primary.members.end();
}

unsigned allocateHermesPoolSlot(cs::Continuation &c,
                                const Profile &profile,
                                const MissionActorBinding *existing) {
  const unsigned firstCreatureSlot =
      (c.native.wizards && !c.native.wizards->controllers.empty())
          ? unsigned(c.native.wizards->controllers.size())
          : 2u;

  // Despawn prior active Hermes if present (0x00567630..0x00567672),
  // and reuse Hermes's previously allocated dynamic pool slot when valid.
  if (existing && existing->slot >= firstCreatureSlot &&
      existing->slot < c.world.creatures.size() &&
      !isPlannerOwnedSlot(c, existing->slot)) {
    auto &prev = c.world.creatures[existing->slot];
    if (prev.ai.active) {
      unreserveOwnedActorOccupancy(c, profile, prev);
      prev.ai.motion = false;
      prev.ai.health = 0;
      prev.ai.active = false;
      if (existing->slot < c.maintenance.size())
        c.maintenance[existing->slot].status8cd = 0;
      if (c.scheduler.continuation && c.scheduler.cursor == int(existing->slot)) {
        c.scheduler.continuation = false;
        c.native.route.active = 0;
        c.native.route.scratchDirty = true;
        c.native.regionalSearch = {};
        if (!c.native.search.empty()) {
          c.native.search[0].initialized = false;
          c.native.search[0].open.clear();
          c.native.search[0].records.clear();
        }
      }
      if (existing->slot < c.native.routeMetadata.size())
        c.native.routeMetadata[existing->slot] = {};
      syncMixedSummonSource(c, existing->slot);
    }
    return existing->slot;
  }

  // Allocate a dynamic pool slot (only reservedPoolSlot slots so
  // validateNativeWizardConfiguration stays satisfied for species 27).
  auto canAllocNew = [&](unsigned s) {
    if (isPlannerOwnedSlot(c, s))
      return false;
    if (c.native.worldSummonGenerations &&
        s < c.native.worldSummonGenerations->size() &&
        (*c.native.worldSummonGenerations)[s] == 0u) {
      return false;
    }
    return true;
  };
  for (unsigned s = firstCreatureSlot; s < c.world.creatures.size(); ++s) {
    if (!c.world.creatures[s].ai.active && canAllocNew(s))
      return s;
  }
  for (unsigned s = firstCreatureSlot; s < c.world.creatures.size(); ++s) {
    if (c.world.creatures[s].ai.health == 0 && canAllocNew(s))
      return s;
  }
  return UINT32_MAX;
}

void clearHermesSummonSlotTags(cs::Continuation &c, unsigned chosenSlot) {
  if (c.native.worldSummonGenerations &&
      chosenSlot < c.native.worldSummonGenerations->size()) {
    (*c.native.worldSummonGenerations)[chosenSlot] = 0u;
  }
  if (c.native.wizards && chosenSlot < c.native.wizards->usedSummonSlots.size())
    c.native.wizards->usedSummonSlots[chosenSlot] = 0u;
  syncMixedSummonSource(c, chosenSlot);
}

void issueHermesPostSpawnOrder(const game::ScenarioDialogueAction &dlg,
                               cs::Continuation &c,
                               const Profile &profile,
                               cs::NativeCreatureGeometry &geom,
                               cs::model::OwnedCreatureCommands &commands,
                               cs::model::AutonomousCreature &actor,
                               unsigned chosenSlot) {
  // Exact Chaos.exe 0x00567a48..0x00567a7f:
  // Reset (wait) ONLY when HermesWait == true (drawing a second idle anim
  // 0x0050dbee after 0x00567816 Creature::Spawn), else issue immediate fly-away
  // Move without a redundant Reset; always set status8cd = 200 (0xc8).
  if (dlg.hermesWait) {
    commands.reset(actor);
  } else if (c.world.dimensions.z > 0) {
    game::simulation::Pe32EvtHermesCaps caps;
    caps.width = static_cast<std::int32_t>(actor.width);
    caps.height = static_cast<std::int32_t>(actor.height);
    caps.canFly = actor.flag104 != 0u;
    caps.moveCategory = static_cast<std::int32_t>(actor.movementKind);
    std::vector<game::simulation::Pe32EvtHermesRegionLink> links;
    if (!c.native.regions.empty()) {
      const auto services = cs::nativeRegionalServices(c, profile.native, geom, actor);
      const auto query = cs::nativeRegionalQuery(geom, actor, cs::model::ActorRegionQuery{});
      int curRegion = cs::model::lookupNavigationRegion(
          c.native.regions, actor.ai.position, query, c.world.dimensions,
          profile.native.boundary, 0, 0, services);
      if (curRegion >= 0) {
        actor.region = curRegion;
      } else if (actor.region >= 0 &&
                 static_cast<std::size_t>(actor.region) < c.native.regions.size()) {
        curRegion = actor.region;
      }
      if (curRegion >= 0 &&
          static_cast<std::size_t>(curRegion) < c.native.regions.size()) {
        const auto &node = c.native.regions[static_cast<std::size_t>(curRegion)];
        links.reserve(node.connections.size());
        for (const auto &conn : node.connections) {
          game::simulation::Pe32EvtHermesRegionLink link;
          link.cost = conn.cost;
          link.targetRegionId = conn.destination;
          link.clearance = conn.clearance;
          if (conn.destination >= 0 &&
              static_cast<std::size_t>(conn.destination) < c.native.regions.size()) {
            const auto &dst = c.native.regions[static_cast<std::size_t>(conn.destination)];
            link.targetX = dst.position.x;
            link.targetY = dst.position.y;
            link.targetParameter = dst.parameter;
          }
          links.push_back(link);
        }
      }
    }
    const auto outcome = game::simulation::pe32EvtEvaluateHermesDeparture(
        "Hermes", false, actor.ai.position.x, actor.ai.position.y,
        c.world.dimensions.z, caps, links);
    if (outcome.shouldDepart) {
      commands.move(actor, cs::model::Cell{outcome.destinationX, outcome.destinationY,
                                           outcome.destinationZ});
    }
  }
  if (chosenSlot < c.maintenance.size())
    c.maintenance[chosenSlot].status8cd = 200;
}

} // namespace

bool CampaignMissionSession::resolvePortalInitialPosition(
    const game::ScenarioPortalAction &portal, MissionPortal &mp,
    cs::model::Cell &preScatterPos, bool &scatteredPortal) {
  const auto &cont = session_.continuation();
  bool arenaResolvedDirectly = false;
  // Exact Chaos.exe 0x00569661..0x00569729 (PortalPosition == ARTEFACT):
  // scan active world objects for the target artefact's cell.
  if (eqIgnoreCase(portal.portalPosition, "ARTEFACT") && portal.portalArtefact) {
    const unsigned wantedArt =
        static_cast<unsigned>(std::max<std::int32_t>(0, *portal.portalArtefact));
    for (const auto &obj : cont.native.worldObjects) {
      if (obj.active && obj.objectType == wantedArt) {
        mp.arenaPosition = obj.position;
        mp.scriptPosition = config_.coordTransform.toScript(obj.position);
        arenaResolvedDirectly = true;
        break;
      }
    }
  }
  if (!arenaResolvedDirectly) {
    if (portal.resolvedLocation) {
      mp.scriptPosition = *portal.resolvedLocation;
    } else if (!portal.portalCharacter.empty()) {
      if (const auto *a = findActor(portal.portalCharacter))
        mp.scriptPosition = a->lastScriptPosition;
    }
    mp.arenaPosition = config_.coordTransform.toArena(
        mp.scriptPosition, cont.world.dimensions.z);
  }
  // Exact Chaos.exe 0x005697f9 (PortalRadius / RangeFromCharacter PRNG scatter)
  // and 0x005698ce (moving-character active route waypoint snap).
  preScatterPos = mp.arenaPosition;
  scatteredPortal =
      !arenaResolvedDirectly && !portal.portalCharacter.empty() &&
      portal.rangeFromCharacter.value_or(0) > 0;
  if (!arenaResolvedDirectly && !portal.portalCharacter.empty()) {
    const int radius = portal.rangeFromCharacter.value_or(0);
    if (radius > 0) {
      session_.mutate([&](cs::Continuation &c) {
        const auto rX = cs::model::nextRandom(c.native.random) & 0x7fffffffu;
        const auto rY = cs::model::nextRandom(c.native.random) & 0x7fffffffu;
        int sx = mp.arenaPosition.x + (radius / 2) - int(rX % unsigned(radius));
        int sy = mp.arenaPosition.y + (radius / 2) - int(rY % unsigned(radius));
        if (c.world.dimensions.x > 0) {
          sx %= c.world.dimensions.x;
          if (sx < 0)
            sx += c.world.dimensions.x;
        }
        if (c.world.dimensions.y > 0) {
          sy %= c.world.dimensions.y;
          if (sy < 0)
            sy += c.world.dimensions.y;
        }
        mp.arenaPosition.x = sx;
        mp.arenaPosition.y = sy;
      });
    } else if (const auto *a = findActor(portal.portalCharacter);
               a && !a->exited && a->slot < cont.world.creatures.size()) {
      const auto &actor = cont.world.creatures[a->slot];
      if (isLiving(actor) && actor.ai.motion &&
          a->slot < cont.actions.segments.size()) {
        const auto &seg = cont.actions.segments[a->slot];
        if (seg.cursor < seg.count && seg.cursor < seg.route.size()) {
          mp.arenaPosition = seg.route[seg.cursor].position;
        }
      }
    }
  }
  return arenaResolvedDirectly;
}

void CampaignMissionSession::snapPortalToLegalStand(
    const game::ScenarioPortalAction &portal, MissionPortal &mp,
    cs::model::Cell preScatterPos, bool scatteredPortal) {
  // Exact Chaos.exe 0x00569c0d (ScriptManager::ExecutePortal): a direct portal
  // (RangeFromCharacter == 0) opened on a grounded character spawns ET 0x41 on
  // the character's exact cell rather than snapping to a neighbor because the
  // character occupies that tile.
  const auto &cont = session_.continuation();
  if (!scatteredPortal && !portal.portalCharacter.empty() &&
      portal.rangeFromCharacter.value_or(0) == 0) {
    if (const auto *a = findActor(portal.portalCharacter);
        a && !a->exited && a->slot < cont.world.creatures.size()) {
      const auto &actor = cont.world.creatures[a->slot];
      if (actor.flag104 == 0u && actor.ai.flying == 0)
        return;
    }
  }
  // Exact Chaos.exe 0x0049635F -> 0x004F5B00: snap portal to a legal ground
  // stand and verify reachability from the player wizard via regional A*
  // (budget 500, no danger/traffic penalties).
  bool regionalSnapped = false;
  std::optional<cs::model::Cell> regionalFallbackPos;
  if (!cont.world.creatures.empty() && cont.world.creatures[0].ai.active &&
      cont.native.route.useRegions && !cont.native.regions.empty()) {
    session_.mutate([&](cs::Continuation &c) {
      cs::NativeCreatureGeometry geom(c, profile_.native);
      const auto snap = cs::nativeSnapPortalToReachableRegion(
          c, profile_.native, geom, c.world.creatures[0], mp.arenaPosition,
          [&](cs::model::Cell candidate) -> std::optional<cs::model::Cell> {
            // Exact Chaos.exe 0x004f5b00 -> 0x004f5230 (1-2KB #10 G02):
            // probe PE32 8-octant concentric placement (r = 0..5) under originalRules.
            if (c.native.wizards && c.native.wizards->economy.originalRules) {
              const auto &wiz = c.world.creatures[0];
              const auto d = c.world.dimensions;
              const std::uint32_t seedCell = std::uint32_t(
                  (std::clamp(candidate.z, 0, std::max(0, d.z - 1)) * d.y +
                   std::clamp(candidate.y, 0, std::max(0, d.y - 1))) *
                      d.x +
                  std::clamp(candidate.x, 0, std::max(0, d.x - 1)));
              auto localRng = cs::model::seedRandom(seedCell);
              game::Pe32NearestPlacementInput pin{};
              pin.anchor = {candidate.x, candidate.y, candidate.z};
              pin.speciesId = int(wiz.ai.type);
              pin.canFly = false;
              pin.movementKind = int(wiz.movementKind);
              pin.waterLevel = int(profile_.waterLevel);
              pin.mapWidthTiles = d.x;
              pin.mapHeightTiles = d.y;
              pin.mapDepthTiles = d.z;
              pin.wrapToroidal = profile_.navigationSeal.empty();
              auto mh = geom.movement();
              const auto params = reconstruction::creature_movement_parameters(geom.actor(wiz.ai.slot));
              const auto placed = game::pe32FindNearestValidPlacement(
                  pin,
                  [&]() { return cs::model::nextRandom(localRng); },
                  [&](game::Pe32IntVec3 q) {
                    return mh.check(reconstruction::MovementCheck::check_46b0, {q.x, q.y, q.z}, params);
                  },
                  [&](game::Pe32IntVec3 q) {
                    return mh.check(reconstruction::MovementCheck::check_41a0, {q.x, q.y, q.z}, params);
                  },
                  [&](game::Pe32IntVec3 q) { return geom.ground(wiz, {q.x, q.y, q.z}); },
                  [&](game::Pe32IntVec3 q) { return geom.cell(wiz, {q.x, q.y, q.z}); });
              if (placed.found)
                return cs::model::Cell{placed.cell.x, placed.cell.y, placed.cell.z};
              return std::nullopt;
            }
            return findLegalStandNear(c, c.world.creatures[0], candidate, false);
          },
          500);
      if (snap.ok) {
        regionalFallbackPos = snap.position;
        // Only allow cross-map regional relocation (snappedToNearestRegion) for
        // character-anchored portals (e.g. opened on a flying/unreachable actor).
        // Explicit PortalPosition=LOCATION portals (e.g. Medieval R15 EVENT_2
        // behind maze walls beyond the 500-node A* budget) must stay at their
        // authored location rather than snapping onto the player's starting cell.
        if (snap.snappedToNearestRegion && !portal.portalCharacter.empty()) {
          mp.arenaPosition = snap.position;
          regionalSnapped = true;
        } else {
          const int dxy = std::max(std::abs(snap.position.x - mp.arenaPosition.x),
                                   std::abs(snap.position.y - mp.arenaPosition.y));
          if (dxy <= 1) {
            mp.arenaPosition = snap.position;
            regionalSnapped = true;
          }
        }
      }
    });
  }
  const auto &afterRegional = session_.continuation();
  std::optional<cs::model::Cell> localStandPos;
  bool localSnapped = false;
  if (!regionalSnapped && !afterRegional.world.creatures.empty()) {
    localStandPos =
        findLegalStandNear(afterRegional, afterRegional.world.creatures[0], mp.arenaPosition, false);
    if (localStandPos) {
      const int dxy = std::max(std::abs(localStandPos->x - mp.arenaPosition.x),
                               std::abs(localStandPos->y - mp.arenaPosition.y));
      if (dxy <= 1) {
        mp.arenaPosition = *localStandPos;
        localSnapped = true;
      }
    }
  }
  // INTENTIONAL NATIVE FIX (RBF-14, see docs/retail-bug-fixes.md):
  // Boss death portals with RangeFromCharacter > 0 (e.g. Esclados/Valerin range=15,
  // Yeorick range=6, Medea/Evrain/LawOverlord range=5) can scatter onto deep water,
  // cliffs, or walls where no legal stand exists within dxy <= 1. Rather than
  // stranding the exit portal on an impassable tile, snap to the nearest reachable
  // legal ground stand or fall back to the boss's pre-scatter cell.
  if (!config_.strictPe32PortalScatter && scatteredPortal &&
      !regionalSnapped && !localSnapped && !afterRegional.world.creatures.empty()) {
    if (regionalFallbackPos) {
      mp.arenaPosition = *regionalFallbackPos;
    } else if (localStandPos) {
      mp.arenaPosition = *localStandPos;
    } else if (const auto anchorStand = findLegalStandNear(
                   afterRegional, afterRegional.world.creatures[0], preScatterPos, false)) {
      mp.arenaPosition = *anchorStand;
    } else {
      mp.arenaPosition = preScatterPos;
    }
  }
}

void CampaignMissionSession::configurePortalCaptureAndEffectType(
    std::uint32_t eventId, const game::ScenarioPortalAction &portal,
    bool arenaResolvedDirectly, MissionPortal &mp) {
  const auto &cont = session_.continuation();
  mp.openedTick = cont.native.tick;
  bool targetAirborne = false;
  bool deadDependentPortalCapture = false;
  if (!portal.portalCharacter.empty()) {
    for (const auto &ev : runner_.script().events) {
      if (ev.valid && ev.id == eventId && ev.conditions.dependentCharacter &&
          eqIgnoreCase(*ev.conditions.dependentCharacter, portal.portalCharacter) &&
          ev.conditions.dependentCharacterStatus &&
          game::simulation::pe32EvtParseDependentCharStatus(
              *ev.conditions.dependentCharacterStatus) ==
              game::simulation::Pe32EvtDependentCharStatus::DeadInBattle) {
        deadDependentPortalCapture = true;
        break;
      }
    }
  }
  if (!portal.portalCharacter.empty() &&
      !eqIgnoreCase(portal.portalCharacter, config_.playerName)) {
    if (const auto *a = findActor(portal.portalCharacter); a && !a->exited) {
      // Exact Chaos.exe 0x00569934 (ScriptManager::ExecutePortal G04):
      // When DependentCharacter == PortalCharacter && DependentCharacterStatus ==
      // DEAD_IN_BATTLE (2), run 0x50d060(-1, 3, 0) freeze + set status8cd = 0x37 (55),
      // and force ET 0x3e (non-capture) when the actor is airborne (+0x104/+0x108 != 0).
      const bool depDeadCapture =
          deadDependentPortalCapture ||
          (eqIgnoreCase(portal.dependentCharacter, portal.portalCharacter) &&
           game::simulation::pe32EvtParseDependentCharStatus(
               portal.dependentCharacterStatus) ==
               game::simulation::Pe32EvtDependentCharStatus::DeadInBattle);
      bool actorAirborne = false;
      if (a->slot < cont.world.creatures.size()) {
        const auto &actor = cont.world.creatures[a->slot];
        actorAirborne = (actor.flag104 != 0u || actor.ai.flying != 0);
        targetAirborne = actorAirborne;
      }
      if (depDeadCapture) {
        const cs::model::Cell portalCell = mp.arenaPosition;
        const bool preservePreFatalHp = !actorAirborne && a->prevHealth > 0u;
        const unsigned savedHp = a->prevHealth;
        const std::int32_t savedTarget = a->prevTarget;
        session_.mutate([&](cs::Continuation &c) {
          if (a->slot < c.world.creatures.size()) {
            auto &cr = c.world.creatures[a->slot];
            // Exact Chaos.exe 0x00514a9b -> 0x0056c290 -> 0x00569930..0x005699c6:
            // When a synchronous Death Portal opens directly on a dying grounded
            // character, OnActorDeath returns 1 BEFORE Creature::Damage zeroes
            // health or runs Creature::Die, leaving the character active with
            // pre-fatal health, target, Stun(-1, mode=3) (beh=8, action=14), status8cd=0x37.
            if (preservePreFatalHp && cr.ai.health == 0u) {
              cr.ai.active = true;
              cr.ai.health = savedHp;
              cr.ai.target = savedTarget;
              cr.ai.motion = false;
              cr.ai.action = 14u;
              cr.mode = 3u;
              cr.ai.behavior = 8u;
              cr.ai.position = portalCell;
              cr.destination = portalCell;
              cr.chosenDestination = portalCell;
              cs::NativeCreatureGeometry geom(c, profile_.native);
              geom.snap(cr, portalCell);
              const auto d = c.world.dimensions;
              bool cellFree = true;
              for (unsigned y = 0; y < cr.width && cellFree; ++y) {
                for (unsigned x = 0; x < cr.width && cellFree; ++x) {
                  for (unsigned z = 0; z < cr.height && portalCell.z + int(z) < d.z; ++z) {
                    const std::size_t idx =
                        (std::size_t(portalCell.z + int(z)) * std::size_t(d.y) +
                         std::size_t((portalCell.y + int(y)) % d.y)) *
                            std::size_t(d.x) +
                        std::size_t((portalCell.x + int(x)) % d.x);
                    if (idx >= c.native.cells.size()) {
                      cellFree = false;
                      break;
                    }
                    const auto &cell = c.native.cells[idx];
                    if ((cell.flags & 3u) != 0u && cell.occupant != 0xffffu &&
                        cell.occupant != cr.ai.slot + 1u) {
                      cellFree = false;
                      break;
                    }
                  }
                }
              }
              if (cellFree)
                geom.reserve(cr, portalCell, true);
              if (a->slot < c.native.animation.size())
                c.native.animation[a->slot].body.bound = false;
              if (a->slot < c.execution.size())
                c.execution[a->slot].actionCallback = 0u;
              // Exact Chaos.exe 0x00514a9b: OnActorDeath returned 1 BEFORE Creature::Die,
              // so peers targeting this captured actor never had ai.target cleared.
              for (std::size_t pi = 0u;
                   pi < c.world.creatures.size() && pi < preStepCreatureTargets_.size();
                   ++pi) {
                if (pi == a->slot)
                  continue;
                auto &peer = c.world.creatures[pi];
                if (peer.ai.active && peer.ai.health > 0u &&
                    preStepCreatureTargets_[pi] == int(a->slot) &&
                    peer.ai.target == -1) {
                  peer.ai.target = int(a->slot);
                }
              }
              syncMixedSummonSource(c, a->slot);
              if (c.native.ownerSources)
                cs::updateNativeWorldPlannerSources(c);
            } else if (cr.ai.active) {
              cr.mode = 3u;
              cr.ai.behavior = 8u;
            }
          }
          if (a->slot < c.maintenance.size())
            c.maintenance[a->slot].status8cd = 0x37;
        });
      }
      if (actorAirborne) {
        // Exact 0x00569b6c / 0x00569c15: airborne creature forces ET 0x3e instead of direct capture.
        mp.forcedAirbornePortal = true;
      } else {
        // Exact Chaos.exe 0x00493434..0x004934b0: a portal opened directly on a defeated
        // non-player character (e.g. Camulos in CelticScript1 EVENT_16) captures them and
        // calls 0x0056c3b0 (EXITED_FROM_BATTLE) after 25 ticks, enabling EVENT_17 / EVENT_21.
        mp.exitCharacter = a->name;
        mp.exitDelayTicks = 25;
        mp.entryStarted = true;
        mp.deathPortalDeferredAudio = true;
        mp.entryElapsedTicks = 0;
        mp.exitingSlot = a->slot;
        // INTENTIONAL NATIVE FIX (RBF-15, see docs/retail-bug-fixes.md):
        // For bosses scripted to escape through their Death Portal (EXITED_FROM_BATTLE,
        // e.g. Ariadne in GreekScript3, Camulos in CelticScript1, Medea in GreekScript8/11,
        // Mordred in MedievalScript4/9), keep the wizard upright on the portal cell with
        // health >= 1 while the 25-tick portal vanish plays instead of dropping dead as a
        // corpse (strictPe32BossDeathPortal=true preserves raw health=0 behavior).
        if (!config_.strictPe32BossDeathPortal && runner_.hasExitedEventFor(a->name)) {
          const unsigned exitSlot = a->slot;
          const cs::model::Cell portalCell = mp.arenaPosition;
          const bool hasPedestal = 0x16eu < profile_.native.terrain.size();
          session_.mutate([&](cs::Continuation &c) {
            if (exitSlot >= c.world.creatures.size())
              return;
            auto &wiz = c.world.creatures[exitSlot];
            wiz.ai.active = true;
            if (wiz.ai.health == 0u)
              wiz.ai.health = 1u;
            wiz.ai.position = portalCell;
            wiz.destination = portalCell;
            wiz.chosenDestination = portalCell;
            wiz.finePosition = {portalCell.x * 32, portalCell.y * 32,
                                portalCell.z * 16 + (hasPedestal ? 8 : 0)};
            wiz.ai.motion = 0;
            wiz.ai.behavior = 8;
            wiz.mode = 3;
            syncMixedSummonSource(c, exitSlot);
            if (c.native.ownerSources)
              cs::updateNativeWorldPlannerSources(c);
          });
        }
      }
    }
  } else if (!portal.portalCharacter.empty()) {
    if (const auto *a = findActor(portal.portalCharacter);
        a && !a->exited && a->slot < cont.world.creatures.size()) {
      const auto &actor = cont.world.creatures[a->slot];
      targetAirborne = (actor.flag104 != 0u || actor.ai.flying);
    }
  }
  // Exact Chaos.exe 0x00569c0d (1-2KB #12 G06): direct on grounded character
  // (PortalRadius == 0 && !airborne) spawns EffectType 0x41 (65); otherwise 0x3e (62).
  const bool directOnGroundedCharacter =
      !arenaResolvedDirectly && !portal.portalCharacter.empty() &&
      portal.rangeFromCharacter.value_or(0) == 0 && !targetAirborne;
  mp.effectType = directOnGroundedCharacter ? 0x41u : 0x3eu;
}

void CampaignMissionSession::finalizeOpenedPortalEffects(
    const game::ScenarioPortalAction &portal, const MissionPortal &mp) {
  // Add an observation point at the portal so the player can see the exit portal,
  // enforce 0x00569b84 slot-0 eviction when the effect pool is full, and emit
  // immediate portal SFX when Sound is configured with SoundDelay == 0
  // (exact Chaos.exe 0x00569c33..0x00569c61).
  session_.mutate([&](cs::Continuation &c) {
    // Exact Chaos.exe 0x00569b84..0x00569b9d (1-2KB #12 G05): if effect pool is
    // full when spawning a portal effect, retire slot 0 cleanly to guarantee room.
    if (c.native.wizards && !c.native.wizards->effects.empty()) {
      bool hasFree = false;
      for (const auto &ef : c.native.wizards->effects) {
        if (!ef.active) {
          hasFree = true;
          break;
        }
      }
      if (!hasFree) {
        c.native.wizards->effects[0].active = false;
        c.native.wizards->effects[0].extended.reset();
      }
    }
    cs::NativeObservationPoint op;
    op.position = mp.arenaPosition;
    op.owner = 0;
    op.range = 6;
    op.permanent = true;
    op.trueSight = false;
    addObservationPoint(c, op);
    // Exact Chaos.exe 0x0049335c (Effect::Init 0x3e/0x41): stamp the stone
    // portal pedestal terrain tile 0x16e (366) onto the opened portal cell
    // without invalidating unrelated creatures' cached routes across the map.
    if (0x16eu < profile_.native.terrain.size() && !mp.forcedAirbornePortal) {
      const auto d = c.world.dimensions;
      if (mp.arenaPosition.x >= 0 && mp.arenaPosition.x < d.x &&
          mp.arenaPosition.y >= 0 && mp.arenaPosition.y < d.y &&
          mp.arenaPosition.z >= 0 && mp.arenaPosition.z < d.z) {
        const std::size_t idx =
            (std::size_t(mp.arenaPosition.z) * std::size_t(d.y) +
             std::size_t(mp.arenaPosition.y)) *
                std::size_t(d.x) +
            std::size_t(mp.arenaPosition.x);
        if (idx < c.native.cells.size()) {
          c.native.cells[idx].kind = 0x16eu;
        }
      }
    }
    if (mp.entryStarted && mp.deathPortalDeferredAudio && mp.exitingSlot) {
      // Exact Chaos.exe 0x00514a9d -> 0x0056c290 (OnActorDeath): when a Death Portal
      // captures a dying boss, TakeDamage skips PlayCreatureDeathSound (0x00514ab3).
      cancelPendingDeathCue(c, *mp.exitingSlot);
    }
    if (mp.entryStarted && !mp.deathPortalDeferredAudio) {
      // Exact Chaos.exe 0x00493433: PlaySound3D(0x410 = 1040) on portal entry capture.
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::actionAudio, 1040u,
              mp.exitingSlot.value_or(0u), 0u, mp.arenaPosition});
    }
    if (!portal.sound.empty() && portal.soundDelay.value_or(0) == 0) {
      unsigned cueId = 0u;
      try {
        std::size_t pos = 0;
        const long parsed = std::stol(portal.sound, &pos, 10);
        if (pos == portal.sound.size() && parsed >= 0)
          cueId = static_cast<unsigned>(parsed);
      } catch (...) {
      }
      SimulationAudioCue cue;
      cue.tick = c.native.tick;
      cue.kind = SimulationCueKind::actionAudio;
      cue.spellOrCueId = cueId;
      cue.actorSlot = 0u;
      cue.auxArg = 0u;
      cue.position = mp.arenaPosition;
      recordSimulationCue(c, cue);
    }
  });
}

void CampaignMissionSession::applyPortal(std::uint32_t eventId,
                                         const game::ScenarioPortalAction &portal) {
  ++stats_.portalsOpened;
  MissionPortal mp;
  mp.eventId = eventId;
  mp.locationName = portal.portalLocation;
  mp.countdown = portal.countdown;
  mp.open = true;

  cs::model::Cell preScatterPos{};
  bool scatteredPortal = false;
  const bool arenaResolvedDirectly =
      resolvePortalInitialPosition(portal, mp, preScatterPos, scatteredPortal);
  snapPortalToLegalStand(portal, mp, preScatterPos, scatteredPortal);
  configurePortalCaptureAndEffectType(eventId, portal, arenaResolvedDirectly, mp);

  portals_.push_back(mp);
  // If a collectible item (e.g. wizard death drop) sits directly on the newly
  // opened portal cell, nudge it to a valid adjacent drop cell so it remains
  // visible and collectible without forcing the player into the exit portal.
  relocateCollectibleItemsOffOpenPortals();
  rewardHistory_.push_back(
      {runner_.elapsedTicks(), MissionRewardKind::portalOpened,
       static_cast<std::int64_t>(eventId),
       mp.locationName.empty()
           ? std::string("Exit portal opened")
           : ("Exit portal opened at " + mp.locationName)});
  finalizeOpenedPortalEffects(portal, mp);
}

std::optional<cs::model::Cell> CampaignMissionSession::resolveHermesTargetArena(
    const game::ScenarioDialogueAction &dlg, cs::Continuation &c) const {
  // Exact Chaos.exe 0x0056729c..0x005673f4 (HermesAtCharacter == true):
  // Spawn Hermes at the speaking character's first traversable neighbor navigation
  // region (x, y, z), falling back to the speaking character's own cell.
  if (dlg.hermesAtCharacter) {
    const cs::model::AutonomousCreature *speakerActor = nullptr;
    if (!dlg.speakingCharacter.empty()) {
      if (const MissionActorBinding *b = findActor(dlg.speakingCharacter)) {
        if (!b->exited && b->slot < c.world.creatures.size() &&
            isLiving(c.world.creatures[b->slot])) {
          speakerActor = &c.world.creatures[b->slot];
        }
      }
    }
    if (!speakerActor && !c.world.creatures.empty() && isLiving(c.world.creatures[0]))
      speakerActor = &c.world.creatures[0];
    if (speakerActor) {
      game::simulation::Pe32EvtHermesCaps caps;
      caps.width = static_cast<std::int32_t>(speakerActor->width);
      caps.height = static_cast<std::int32_t>(speakerActor->height);
      caps.canFly = speakerActor->flag104 != 0u;
      caps.moveCategory = static_cast<std::int32_t>(speakerActor->movementKind);
      std::vector<game::simulation::Pe32EvtHermesRegionLink> links;
      if (!c.native.regions.empty()) {
        int curRegion = speakerActor->region;
        if (curRegion < 0 ||
            static_cast<std::size_t>(curRegion) >= c.native.regions.size()) {
          cs::NativeCreatureGeometry geom(c, profile_.native);
          const auto services = cs::nativeRegionalServices(c, profile_.native, geom, *speakerActor);
          const auto query = cs::nativeRegionalQuery(geom, *speakerActor, cs::model::ActorRegionQuery{});
          curRegion = cs::model::lookupNavigationRegion(
              c.native.regions, speakerActor->ai.position, query, c.world.dimensions,
              profile_.native.boundary, 0, 0, services);
        }
        if (curRegion >= 0 &&
            static_cast<std::size_t>(curRegion) < c.native.regions.size()) {
          const auto &node = c.native.regions[static_cast<std::size_t>(curRegion)];
          links.reserve(node.connections.size());
          for (const auto &conn : node.connections) {
            game::simulation::Pe32EvtHermesRegionLink link;
            link.cost = conn.cost;
            link.targetRegionId = conn.destination;
            link.clearance = conn.clearance;
            if (conn.destination >= 0 &&
                static_cast<std::size_t>(conn.destination) < c.native.regions.size()) {
              const auto &dst = c.native.regions[static_cast<std::size_t>(conn.destination)];
              link.targetX = dst.position.x;
              link.targetY = dst.position.y;
              link.targetZ = dst.position.z;
              link.targetParameter = dst.parameter;
            }
            links.push_back(link);
          }
        }
      }
      const auto out = game::simulation::pe32EvtResolveHermesAtCharacterTarget(
          speakerActor->ai.position.x, speakerActor->ai.position.y,
          speakerActor->ai.position.z, caps, links);
      return cs::model::Cell{out.targetX, out.targetY, out.targetZ};
    }
  }
  // 0x0056748b..0x00567620: SpeechLocation -> SpeechArtefact active world object -> player fallback.
  if (!dlg.locationName.empty() && dlg.resolvedLocation)
    return config_.coordTransform.toArena(*dlg.resolvedLocation, c.world.dimensions.z);
  if (!dlg.speechArtefact.empty()) {
    int wantedArt = -1;
    try {
      std::size_t pos = 0;
      const long parsed = std::stol(dlg.speechArtefact, &pos, 10);
      if (pos == dlg.speechArtefact.size() && parsed >= 0)
        wantedArt = static_cast<int>(parsed);
    } catch (...) {
    }
    if (wantedArt >= 0) {
      for (const auto &obj : c.native.worldObjects) {
        if (obj.active && static_cast<int>(obj.objectType) == wantedArt)
          return obj.position;
      }
    }
  }
  if (!c.world.creatures.empty() && isLiving(c.world.creatures[0]))
    return c.world.creatures[0].ai.position;
  if (dlg.resolvedLocation)
    return config_.coordTransform.toArena(*dlg.resolvedLocation, c.world.dimensions.z);
  return std::nullopt;
}

std::optional<cs::model::Cell> CampaignMissionSession::initializeHermesActorAndStand(
    cs::Continuation &c, unsigned chosenSlot,
    const LoadedSpecies &hermesSp, cs::model::Cell targetArena) {
  cs::NativeCreatureGeometry geom(c, profile_.native);
  auto &actor = c.world.creatures[chosenSlot];
  if (actor.ai.active) {
    unreserveOwnedActorOccupancy(c, profile_, actor);
    actor.ai.motion = false;
  }

  // Populate species 27 (Hermes) owned by Cornelius (owner 0).
  // Keep c.generations[chosenSlot] unchanged because worldSummonGenerations[chosenSlot]
  // is cleared to 0 for non-ordinary species (Runtime::project requires matching generation).
  applyLoadedSpeciesToActor(c, chosenSlot, 0, hermesSp);
  if (c.native.ownerVisibility &&
      chosenSlot < c.native.ownerVisibility->definitions.size()) {
    c.native.ownerVisibility->definitions[chosenSlot] = hermesSp.sight;
    const auto &sharing = c.native.ownerVisibility->sharing;
    for (unsigned observer = 0; observer < 8u; ++observer) {
      actor.ai.visible[observer] =
          (observer == 0u || (c.world.relation[0][observer] && sharing[0][observer]))
              ? 30
              : 0;
    }
  }
  resetCombatSlot(c, chosenSlot, hermesSp.maximumHealth);
  // Exact Chaos.exe 0x00567630: despawned Hermes is destroyed and recreated fresh,
  // so reusing existing->slot must also clear stale cooldown/route/segment state.
  actor.cooldown = 0;
  actor.routePhase = 0;
  actor.routeMode = 0;
  if (chosenSlot < c.actions.segments.size())
    c.actions.segments[chosenSlot] = {};
  if (chosenSlot < c.native.animation.size())
    c.native.animation[chosenSlot] = {};
  if (chosenSlot < c.actions.motion.size())
    c.actions.motion[chosenSlot] = {};

  // Find nearest legal flying cell (0x00567782 -> 0x004f5230).
  std::optional<cs::model::Cell> stand;
  if (c.native.wizards && c.native.wizards->economy.originalRules &&
      c.world.dimensions.x > 0 && c.world.dimensions.y > 0 && c.world.dimensions.z > 0) {
    const auto d = c.world.dimensions;
    auto wrapCoord = [](int v, int span) {
      int m = v % span;
      return m < 0 ? m + span : m;
    };
    const cs::model::Cell anchor{
        wrapCoord(targetArena.x, d.x),
        wrapCoord(targetArena.y, d.y),
        std::clamp(targetArena.z, 0, d.z - 1)};
    const std::uint32_t seedCell =
        std::uint32_t((anchor.z * d.y + anchor.y) * d.x + anchor.x);
    auto localRng = cs::model::seedRandom(seedCell);
    game::Pe32NearestPlacementInput pin{};
    pin.anchor = {anchor.x, anchor.y, anchor.z};
    pin.speciesId = int(actor.ai.type);
    pin.canFly = true;
    pin.movementKind = int(actor.movementKind);
    pin.waterLevel = int(profile_.waterLevel);
    pin.mapWidthTiles = d.x;
    pin.mapHeightTiles = d.y;
    pin.mapDepthTiles = d.z;
    pin.wrapToroidal = profile_.navigationSeal.empty();
    auto mh = geom.movement();
    const auto params = reconstruction::creature_movement_parameters(geom.actor(chosenSlot));
    const auto placed = game::pe32FindNearestValidPlacement(
        pin,
        [&]() { return cs::model::nextRandom(localRng); },
        [&](game::Pe32IntVec3 q) {
          return mh.check(reconstruction::MovementCheck::check_46b0, {q.x, q.y, q.z}, params);
        },
        [&](game::Pe32IntVec3 q) {
          return mh.check(reconstruction::MovementCheck::check_41a0, {q.x, q.y, q.z}, params);
        },
        [&](game::Pe32IntVec3 q) { return geom.ground(actor, {q.x, q.y, q.z}); },
        [&](game::Pe32IntVec3 q) { return geom.cell(actor, {q.x, q.y, q.z}); },
        [&](game::Pe32IntVec3 from, game::Pe32IntVec3 to) {
          return geom.line(actor, {from.x, from.y, from.z}, {to.x, to.y, to.z});
        });
    if (placed.found)
      stand = cs::model::Cell{placed.cell.x, placed.cell.y, placed.cell.z};
  }
  if (!stand) {
    // Fallback: check one layer above target first if ground cell is occupied by an object/unit,
    // otherwise exact target cell or nearest airborne cell.
    cs::model::Cell probeTarget = targetArena;
    if (probeTarget.z + 1 < c.world.dimensions.z - 1) {
      bool targetOccupied = false;
      for (const auto &obj : c.native.worldObjects) {
        if (obj.active && obj.position == probeTarget) {
          targetOccupied = true;
          break;
        }
      }
      if (!targetOccupied && !geom.legal(actor, probeTarget))
        targetOccupied = true;
      if (targetOccupied)
        ++probeTarget.z;
    }
    stand = findLegalStandNear(c, actor, probeTarget, /*allowAir=*/true);
  }
  if (!stand) {
    actor.ai.active = false;
    actor.ai.health = 0;
    resetCombatSlot(c, chosenSlot, actor.ai.maximumHealth);
    // Clear summon-slot generation tag before returning: applyLoadedSpeciesToActor
    // already set actor.ai.type = 27u (non-ordinary), so leaving a non-zero
    // worldSummonGenerations entry would fail validateNativeWizards.
    clearHermesSummonSlotTags(c, chosenSlot);
    return std::nullopt;
  }

  actor.ai.active = true;
  actor.ai.position = *stand;
  actor.ai.flying = geom.ground(actor, *stand) ? 0u : 1u;
  refreshPe32CreatureValuation(c, profile_, chosenSlot);
  actor.ai.home = *stand;
  actor.destination = *stand;
  // Exact Chaos.exe: +0x650/+0x654/+0x658 (chosenDestination) is zero-initialized on spawn.
  actor.chosenDestination = {0, 0, 0};
  if (!c.native.regions.empty()) {
    int bestReg = -1;
    int bestDist = INT32_MAX;
    for (std::size_t ri = 0; ri < c.native.regions.size(); ++ri) {
      const int d = cs::model::creatureDistance(
          *stand, c.native.regions[ri].position, c.world.dimensions);
      if (d < bestDist) {
        bestDist = d;
        bestReg = int(ri);
      }
    }
    actor.region = bestReg;
  }
  if (chosenSlot < c.execution.size())
    c.execution[chosenSlot].roamHome = *stand;
  geom.snap(actor, *stand);
  geom.reserve(actor, *stand, true);
  // Exact Chaos.exe 0x004684cb / 0x0051e7d0: when Hermes spawns or relocates onto
  // a Place of Power during a live dialogue EVT (after Phase 15 PoP sync), set
  // Creature+0xfc (gateFC) immediately on that same tick.
  if (c.native.wizards && c.native.wizards->economy.originalRules &&
      isRealmBattle(profile_.bytes)) {
    const auto sites = realmPowerSites(c, profile_);
    const int span = std::max(1, int(actor.width));
    bool onPop = false;
    for (const auto &site : sites) {
      if (site.position.x >= actor.ai.position.x &&
          site.position.x < actor.ai.position.x + span &&
          site.position.y >= actor.ai.position.y &&
          site.position.y < actor.ai.position.y + span &&
          site.position.z == actor.ai.position.z &&
          actor.finePosition.z >= site.position.z * 16) {
        onPop = true;
        break;
      }
    }
    if (!actor.block7c && onPop) {
      if (actor.ai.gateFC == 0u) {
        actor.ai.gateFC = 1u;
        if (chosenSlot < c.maintenance.size()) {
          c.maintenance[chosenSlot].upkeepDeadline =
              std::max(1u, c.native.tick) + profile_.native.maintenance.upkeepInterval;
        }
      }
    } else if (!onPop) {
      actor.ai.gateFC = 0u;
    }
  }
  if (chosenSlot < c.native.pe32PhaseSlots.size()) {
    unsigned cand = 0u;
    for (;;) {
      bool inUse = false;
      for (unsigned i = 0u; i < c.world.creatures.size() && i < c.native.pe32PhaseSlots.size();
           ++i) {
        if (i != chosenSlot && c.world.creatures[i].ai.active &&
            c.native.pe32PhaseSlots[i] == cand) {
          inUse = true;
          break;
        }
      }
      if (!inUse)
        break;
      ++cand;
    }
    c.native.pe32PhaseSlots[chosenSlot] = cand;
    if (cand + 1u > c.native.nextPe32PhaseSlot)
      c.native.nextPe32PhaseSlot = cand + 1u;
  }

  // Exact Chaos.exe 0x00567816 -> 0x00506ac9..0x00506af2 (Creature::Spawn):
  // every non-wizard creature faces its owner's wizard (default facing 3 if
  // no living owner wizard).
  unsigned initDir = 3u;
  if (c.native.wizards) {
    for (const auto &ctrl : c.native.wizards->controllers) {
      if (ctrl.actor < c.world.creatures.size()) {
        const auto &wiz = c.world.creatures[ctrl.actor];
        if (wiz.ai.active && wiz.ai.health > 0u && wiz.ai.owner == 0u) {
          const auto dims = c.world.dimensions;
          int dx = wiz.ai.position.x - stand->x;
          int dy = wiz.ai.position.y - stand->y;
          if (dims.x > 0) {
            if (dx > dims.x / 2) dx -= dims.x;
            else if (dx < -dims.x / 2) dx += dims.x;
          }
          if (dims.y > 0) {
            if (dy > dims.y / 2) dy -= dims.y;
            else if (dy < -dims.y / 2) dy += dims.y;
          }
          if (auto f = cs::nativeFacingFromDelta(dx, dy, profile_.native.cameraTurn, false))
            initDir = f->direction;
          break;
        }
      }
    }
  }
  if (chosenSlot < c.actions.motion.size())
    c.actions.motion[chosenSlot].direction = initDir;
  if (chosenSlot < c.execution.size()) {
    c.execution[chosenSlot].animationFacing =
        (initDir - 2u * profile_.native.cameraTurn) & 7u;
  }

  // Mark pool slot as non-summon (species 27 is not an ordinary combatant).
  clearHermesSummonSlotTags(c, chosenSlot);
  return stand;
}

void CampaignMissionSession::upsertHermesActorBinding(unsigned chosenSlot,
                                                      std::uint32_t chosenGen,
                                                      cs::model::Cell placedCell) {
  const auto placedScript = config_.coordTransform.toScript(placedCell);
  MissionActorBinding *target = findActorMutable("Hermes");
  if (!target) {
    actors_.push_back({});
    target = &actors_.back();
    target->name = "Hermes";
  }
  target->army = config_.playerArmy;
  target->owner = 0;
  target->slot = chosenSlot;
  target->generation = chosenGen;
  target->speciesId = 27;
  target->isWizard = false;
  target->keyCharacter = false;
  target->exited = false;
  target->discovered = true;
  target->lastArenaPosition = placedCell;
  target->lastScriptPosition = placedScript;
}

void CampaignMissionSession::spawnHermesForDialogue(const game::ScenarioDialogueAction &dlg) {
  // Exact Chaos.exe 0x0056748b..0x00567a80 (ScriptManager::ExecuteDialogue):
  // When SpeakingCharacter == "Hermes" and Disembodied == false, spawn Hermes
  // (species 27, owner 0, facing 5) above SpeechLocation (or SpeechArtefact /
  // player fallback), set status8cd = 200 lifetime, and issue Reset (if
  // HermesWait == true) or departure Move (if HermesWait == false).
  const auto spIt = profile_.dynamicSpecies.find(27u);
  if (spIt == profile_.dynamicSpecies.end())
    return;
  const auto &hermesSp = spIt->second;

  unsigned chosenSlot = UINT32_MAX;
  std::uint32_t chosenGen = 0u;
  cs::model::Cell placedCell{};

  session_.mutateWithCommands([&](cs::Continuation &c,
                                  cs::model::OwnedCreatureCommands &commands) {
    const auto targetArena = resolveHermesTargetArena(dlg, c);
    if (!targetArena)
      return;
    cs::NativeCreatureGeometry geom(c, profile_.native);
    // Exact Chaos.exe Phase 23 -> Phase 24 ordering (0x004f27d0 before 0x0046b90b):
    // capture an already-living Hermes's pre-relocation cell BEFORE
    // allocateHermesPoolSlot clears its active/health fields, so Phase 23
    // UpdateFow stamps Hermes at its pre-Phase-24 cell before Phase 24 moves it
    // and stamps the immediate dialogue reveal.
    const MissionActorBinding *existingHermes = findActor("Hermes");
    std::optional<std::pair<unsigned, cs::model::Cell>> prevLivingHermes;
    if (!recordingPreFowIllumination_ && existingHermes &&
        existingHermes->slot < c.world.creatures.size() &&
        isLiving(c.world.creatures[existingHermes->slot])) {
      prevLivingHermes = {existingHermes->slot,
                          c.world.creatures[existingHermes->slot].ai.position};
    }
    chosenSlot = allocateHermesPoolSlot(c, profile_, existingHermes);
    if (chosenSlot == UINT32_MAX)
      return;
    if (prevLivingHermes && prevLivingHermes->first == chosenSlot) {
      const bool alreadyRecorded = std::any_of(
          preFowPositionOverrides_.begin(), preFowPositionOverrides_.end(),
          [chosenSlot](const auto &kv) { return kv.first == chosenSlot; });
      if (!alreadyRecorded) {
        preFowPositionOverrides_.push_back(*prevLivingHermes);
      }
    }
    chosenGen = chosenSlot < c.generations.size() ? c.generations[chosenSlot] : 1u;
    const auto stand = initializeHermesActorAndStand(c, chosenSlot, hermesSp, *targetArena);
    if (!stand) {
      chosenSlot = UINT32_MAX;
      return;
    }
    // Exact Chaos.exe 0x00567816 (Creature::Spawn -> Reset -> SetActionAnim(1)):
    // enters idle and draws the initial 0x0050dbee idle anim before the
    // post-spawn HermesWait Reset / Move branch at 0x00567a49..0x00567a6a.
    commands.reset(c.world.creatures[chosenSlot]);
    issueHermesPostSpawnOrder(dlg, c, profile_, geom, commands,
                              c.world.creatures[chosenSlot], chosenSlot);
    placedCell = *stand;
  });

  if (chosenSlot == UINT32_MAX)
    return;
  if (!recordingPreFowIllumination_ && activeStepTick_ > 0u)
    lastStepPostFowDeployedSlots_.push_back(chosenSlot);
  upsertHermesActorBinding(chosenSlot, chosenGen, placedCell);
}

void CampaignMissionSession::dispatchHermesDeparture(const game::ScenarioDialogueAction &dlg) {
  // Exact Chaos.exe 0x00568171 -> 0x00568290 (script.cpp):
  // When a dialogue spoken by "Hermes" completes with HermesWait == false,
  // order Hermes's creature to fly up to z = mapZ - 1 (at the first traversable
  // active neighbor region if available, else straight above current X/Y).
  const std::string &speaker =
      !dlg.speakingCharacter.empty() ? dlg.speakingCharacter : dlg.speakerName;
  if (!eqIgnoreCase(speaker, "Hermes") || dlg.hermesWait)
    return;
  const MissionActorBinding *hermesBinding = findActor("Hermes");
  if (!hermesBinding || hermesBinding->exited)
    return;

  session_.mutateWithCommands([&](cs::Continuation &c,
                                  cs::model::OwnedCreatureCommands &commands) {
    if (hermesBinding->slot >= c.world.creatures.size())
      return;
    auto &hermes = c.world.creatures[hermesBinding->slot];
    if (!isLiving(hermes))
      return;
    const auto dims = c.world.dimensions;
    if (dims.z <= 0)
      return;

    game::simulation::Pe32EvtHermesCaps caps;
    caps.width = static_cast<std::int32_t>(hermes.width);
    caps.height = static_cast<std::int32_t>(hermes.height);
    caps.canFly = hermes.flag104 != 0u;
    caps.moveCategory = static_cast<std::int32_t>(hermes.movementKind);

    std::vector<game::simulation::Pe32EvtHermesRegionLink> links;
    if (!c.native.regions.empty()) {
      cs::NativeCreatureGeometry geometry(c, profile_.native);
      const auto services = cs::nativeRegionalServices(c, profile_.native, geometry, hermes);
      const auto query = cs::nativeRegionalQuery(geometry, hermes, cs::model::ActorRegionQuery{});
      int curRegion = cs::model::lookupNavigationRegion(
          c.native.regions, hermes.ai.position, query, dims, profile_.native.boundary, 0, 0,
          services);
      if (curRegion >= 0) {
        hermes.region = curRegion;
      } else if (hermes.region >= 0 &&
                 static_cast<std::size_t>(hermes.region) < c.native.regions.size()) {
        curRegion = hermes.region;
      }
      if (curRegion >= 0 && static_cast<std::size_t>(curRegion) < c.native.regions.size()) {
        const auto &node = c.native.regions[static_cast<std::size_t>(curRegion)];
        links.reserve(node.connections.size());
        for (const auto &conn : node.connections) {
          game::simulation::Pe32EvtHermesRegionLink link;
          link.cost = conn.cost;
          link.targetRegionId = conn.destination;
          link.clearance = conn.clearance;
          if (conn.destination >= 0 &&
              static_cast<std::size_t>(conn.destination) < c.native.regions.size()) {
            const auto &dst = c.native.regions[static_cast<std::size_t>(conn.destination)];
            link.targetX = dst.position.x;
            link.targetY = dst.position.y;
            link.targetParameter = dst.parameter;
          }
          links.push_back(link);
        }
      }
    }

    const auto outcome = game::simulation::pe32EvtEvaluateHermesDeparture(
        speaker, dlg.hermesWait, hermes.ai.position.x, hermes.ai.position.y, dims.z, caps, links);
    if (outcome.shouldDepart) {
      commands.move(hermes, cs::model::Cell{outcome.destinationX, outcome.destinationY,
                                            outcome.destinationZ});
    }
  });
}

void CampaignMissionSession::applyDialogue(const game::ScenarioAction &action,
                                           const game::ScenarioDialogueAction &dlg) {
  // Exact Chaos.exe 0x00566e9a..0x00566eec (ScriptManager::ExecuteDialogue):
  //   1. Dialogue suppression active (config_.suppressDialogues) -> immediately
  //      auto-complete without pausing or emitting a dialogue box.
  //   2. Player wizard (slot 0) dead or inactive -> immediately auto-complete
  //      without pausing or emitting a dialogue box.
  const auto &cont = session_.continuation();
  const bool playerWizardAlive =
      !cont.world.creatures.empty() && isLiving(cont.world.creatures[0]);
  if (config_.suppressDialogues || !playerWizardAlive) {
    runner_.acknowledgeDialogue(action.eventId);
    if (config_.suppressDialogues)
      dispatchHermesDeparture(dlg);
    return;
  }

  game::ScenarioDialogueAction recordedDlg = dlg;

  // Exact Chaos.exe 0x00566fd1 / 0x00567166 / 0x0056721f..0x00567a80:
  // When SpeakingCharacter == "Hermes" OR HermesAtCharacter == true (and not
  // Disembodied), spawn the flying Hermes owl world-actor (species 27, owner 0,
  // status8cd = 200 lifetime) at the dialogue target before illumination.
  const std::string &dialogueSpeaker =
      !recordedDlg.speakingCharacter.empty() ? recordedDlg.speakingCharacter
                                             : recordedDlg.speakerName;
  const bool isHermesSpawnDialogue =
      (eqIgnoreCase(dialogueSpeaker, "Hermes") || recordedDlg.hermesAtCharacter) &&
      !recordedDlg.disembodied;
  if (isHermesSpawnDialogue) {
    spawnHermesForDialogue(recordedDlg);
  }

  // Exact Chaos.exe 0x00566f86..0x00567bc0 (ScriptManager::ExecuteDialogue G03):
  //   - Roster path (speaker in script roster): when no explicit SpeechLocation
  //     is set, resolve live coordinates if alive, else cached death/exit
  //     coordinates (lastScriptPosition, 0x0056717a / 0x0056717f).
  //     For HermesAtCharacter (0x00567464 / 0x00567a82), focus and illuminate the
  //     spawned Hermes actor rather than the reference character.
  //   - Non-roster path (not in roster and not Hermes): default empty portrait
  //     to "Redcap portrait" (0x00567ac6) and focus SpeechArtefact world position
  //     if SpeechLocation is unset.
  const MissionActorBinding *rosterSpeaker =
      isHermesSpawnDialogue
          ? findActor("Hermes")
          : (!recordedDlg.speakingCharacter.empty()
                 ? findActor(recordedDlg.speakingCharacter)
                 : nullptr);
  if (!rosterSpeaker && !recordedDlg.speakingCharacter.empty())
    rosterSpeaker = findActor(recordedDlg.speakingCharacter);
  const auto &postHermesCont = session_.continuation();
  if (rosterSpeaker != nullptr) {
    if (!recordedDlg.resolvedLocation) {
      if (!rosterSpeaker->exited &&
          rosterSpeaker->slot < postHermesCont.world.creatures.size() &&
          isLiving(postHermesCont.world.creatures[rosterSpeaker->slot])) {
        recordedDlg.resolvedLocation = config_.coordTransform.toScript(
            postHermesCont.world.creatures[rosterSpeaker->slot].ai.position);
      } else {
        recordedDlg.resolvedLocation = rosterSpeaker->lastScriptPosition;
      }
    }
  } else {
    if (!dialogueSpeaker.empty() && !eqIgnoreCase(dialogueSpeaker, "Hermes") &&
        recordedDlg.portrait.empty()) {
      recordedDlg.portrait = "Redcap portrait";
    }
    if (!recordedDlg.resolvedLocation && !recordedDlg.speechArtefact.empty()) {
      unsigned wantedArt = 0u;
      bool parsedArt = true;
      for (char ch : recordedDlg.speechArtefact) {
        if (ch < '0' || ch > '9') {
          parsedArt = false;
          break;
        }
        wantedArt = wantedArt * 10u + unsigned(ch - '0');
      }
      if (parsedArt) {
        for (const auto &obj : postHermesCont.native.worldObjects) {
          if (obj.active && obj.objectType == wantedArt) {
            recordedDlg.resolvedLocation = config_.coordTransform.toScript(obj.position);
            break;
          }
        }
        if (!recordedDlg.resolvedLocation && wantedArt >= 97u && wantedArt <= 117u &&
            postHermesCont.native.wizards) {
          const unsigned itemId = wantedArt - 97u;
          for (const auto &item : postHermesCont.native.wizards->strategic.items) {
            if (item.active && item.kind == cs::NativeMapItemKind::ingredient &&
                item.itemId == itemId) {
              recordedDlg.resolvedLocation =
                  config_.coordTransform.toScript(item.position);
              break;
            }
          }
        }
      }
    }
  }

  // Exact Chaos.exe 0x00567065..0x005670de & 0x00567c6a..0x00567ca2:
  // Illuminate = True reveals an unseen living speaking character (visible[0] == 0
  // -> visible[0] = 30) and executes a one-shot Map::StampFowCircle(x, y, z, 0x21) +
  // immediate display commit. When the living speaker is ALREADY visible to the local
  // player (0x00567075..0x0056707b: visible[localOwner] != 0 -> jne 0x5670de),
  // Chaos.exe skips Map::StampFowCircle entirely so unexplored terrain behind the
  // speaker stays shrouded (e.g. Celtic R1 EVENT_9 Camulos dialogue).
  if (recordedDlg.illuminate) {
    const MissionActorBinding *speaker = rosterSpeaker;
    std::optional<cs::model::Cell> revealCell;
    session_.mutate([&](cs::Continuation &c) {
      // Exact Chaos.exe 0x005673df..0x00567486 (HermesAtCharacter + Illuminate):
      // resolves Hermes's target stand cell (adjacent nav region / Hermes placed
      // tile) and stamps it unconditionally via Map::StampFowCircle (0x004f2140)
      // + display commit, rather than SpeakingCharacter's own cell.
      if (isHermesSpawnDialogue && recordedDlg.hermesAtCharacter) {
        if (const auto *hermesRec = findActor("Hermes");
            hermesRec && !hermesRec->exited &&
            hermesRec->slot < c.world.creatures.size() &&
            isLiving(c.world.creatures[hermesRec->slot])) {
          revealCell = c.world.creatures[hermesRec->slot].ai.position;
          return;
        }
      }
      // Exact Chaos.exe 0x005674c9..0x00567533: Hermes spawn dialogue with
      // explicit SpeechLocation stamps SpeechLocation via Map::StampFowCircle
      // BEFORE spawning Hermes, rather than stamping Hermes's placed tile.
      if (isHermesSpawnDialogue && recordedDlg.resolvedLocation) {
        revealCell = config_.coordTransform.toArena(
            *recordedDlg.resolvedLocation, c.world.dimensions.z);
        return;
      }
      if (speaker && !speaker->exited && speaker->slot < c.world.creatures.size()) {
        auto &spActor = c.world.creatures[speaker->slot];
        if (isLiving(spActor)) {
          if (spActor.ai.visible[0] == 0) {
            spActor.ai.visible[0] = 30;
            revealCell = spActor.ai.position;
          }
          return;
        }
      }
      if (recordedDlg.resolvedLocation) {
        revealCell = config_.coordTransform.toArena(
            *recordedDlg.resolvedLocation, c.world.dimensions.z);
      }
    });
    if (revealCell) {
      illuminationStamps_.push_back(*revealCell);
      illuminationStampPreFow_.push_back(recordingPreFowIllumination_);
    }
  }

  // Exact Chaos.exe 0x00567cfe..0x00567dcb: tutorial CREATURE_SELECTED focus
  // locates the first living player-owned creature matching tutorialSelected
  // species and directs the dialogue camera target to its position.
  if (recordedDlg.tutorialSelected && *recordedDlg.tutorialSelected >= 0 &&
      (eqIgnoreCase(recordedDlg.tutorialCommand, "CREATURE_SELECTED") ||
       !recordedDlg.resolvedLocation.has_value())) {
    const unsigned wantedSpecies = static_cast<unsigned>(*recordedDlg.tutorialSelected);
    for (const auto &a : cont.world.creatures) {
      if (isLiving(a) && a.ai.owner == 0 && a.ai.type == wantedSpecies) {
        recordedDlg.resolvedLocation = config_.coordTransform.toScript(a.ai.position);
        break;
      }
    }
  }

  // Exact Chaos.exe 0x005680d3..0x005680eb (G08): when TutorialCommand == 1
  // (SPELL_SELECTED) and TutorialSpell (+0x474) is present, latch the highlighted
  // tutorial spell for UI consumers (0x0046f020) until selected or replaced.
  if (eqIgnoreCase(recordedDlg.tutorialCommand, "SPELL_SELECTED") &&
      recordedDlg.tutorialSpell && *recordedDlg.tutorialSpell >= 0) {
    highlightedTutorialSpell_ = *recordedDlg.tutorialSpell;
  } else if (!recordedDlg.tutorialCommand.empty()) {
    highlightedTutorialSpell_.reset();
  }

  ++stats_.dialoguesEmitted;
  const bool autoAck = !runner_.pendingDialogueEventId().has_value() ||
                       *runner_.pendingDialogueEventId() != action.eventId;
  dialogues_.push_back({action.eventId, action.tick, recordedDlg, autoAck});
  if (autoAck)
    dispatchHermesDeparture(recordedDlg);
}

} // namespace mnm::encounter
