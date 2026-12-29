#include "campaign_mission_internal.hpp"
#include "pe32_dual_owner_brain.hpp"
#include "../../game/simulation/pe32_spell_ai_spatial.hpp"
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

std::string toUpperAscii(std::string s) {
  for (char &ch : s) {
    if (ch >= 'a' && ch <= 'z')
      ch = char(ch - 'a' + 'A');
  }
  return s;
}

void findScriptedCastStandCell(cs::Continuation &cont, const Profile &profile,
                               unsigned actorSlot, unsigned spell,
                               cs::model::Cell aimCell, unsigned rng,
                               cs::model::Cell &standCell, int &travelTicks) {
  const auto &wiz = cont.world.creatures[actorSlot];
  const auto dims = cont.world.dimensions;
  cs::NativeCreatureGeometry geom(cont, profile.native);
  game::Pe32AiStandSearchInput sin;
  sin.start = {wiz.ai.position.x, wiz.ai.position.y, wiz.ai.position.z};
  sin.mapWidth = dims.x;
  sin.mapHeight = dims.y;
  sin.mapDepth = dims.z;
  sin.maxExpansions = 80;
  sin.maxRadiusTiles = 6;
  const auto ovIt = cont.native.actorMotionOverrides.find(actorSlot);
  const std::uint32_t effType3c =
      ovIt != cont.native.actorMotionOverrides.end()
          ? ovIt->second.type_3c
          : (wiz.ai.type < profile.native.types.size()
                 ? profile.native.types[wiz.ai.type].scalar.type_3c
                 : 0u);
  sin.motionSpeed = effType3c > 0 ? int(effType3c) : 720;
  sin.wrapXY = false;
  auto standRng = cs::model::seedRandom(
      (actorSlot * 2654435761u) ^ (spell * 40503u) ^ cont.native.tick);
  const auto res = game::pe32AiFindSpellCastStand(
      sin,
      [&](game::Pe32AiGridCell cand) {
        const cs::model::Cell cCell{cand.x, cand.y, cand.z};
        return unsigned(cs::model::creatureDistance(cCell, aimCell, dims)) <=
               rng * 2u;
      },
      [&](game::Pe32AiGridCell from,
          std::vector<game::Pe32AiStandNeighbor> &out) {
        constexpr int kDirs[8][3] = {
            {0, -1, 10}, {1, 0, 10}, {0, 1, 10}, {-1, 0, 10},
            {1, -1, 14}, {1, 1, 14}, {-1, 1, 14}, {-1, -1, 14}};
        const cs::model::Cell fc{from.x, from.y, from.z};
        for (const auto &d : kDirs) {
          const int nx = from.x + d[0], ny = from.y + d[1];
          if (nx < 1 || nx >= dims.x - 1 || ny < 1 || ny >= dims.y - 1)
            continue;
          for (int dz : {0, 1, -1}) {
            const int nz = from.z + dz;
            if (nz < 1 || nz >= dims.z - 1)
              continue;
            const cs::model::Cell q{nx, ny, nz};
            unsigned cat = 0u;
            if (geom.move(wiz, fc, q, cat)) {
              out.push_back({{nx, ny, nz}, d[2]});
              break;
            }
          }
        }
      },
      [&]() { return cs::model::nextRandom(standRng); });
  if (res.found) {
    standCell = cs::model::Cell{res.stand.x, res.stand.y, res.stand.z};
    travelTicks = res.travelTicks;
  }
}

void queueScriptedStandMoveAndResume(cs::Continuation &cont,
                                     cs::model::OwnedCreatureCommands &commands,
                                     unsigned actorSlot,
                                     cs::model::Cell standCell) {
  auto &wiz = cont.world.creatures[actorSlot];
  const bool wasMoving = wiz.ai.behavior == 2u &&
                         !(wiz.destination == wiz.ai.position) &&
                         !(wiz.destination == standCell);
  const cs::model::Cell prevDest = wiz.destination;
  const bool wasAttacking = wiz.ai.behavior == 3u && wiz.ai.target >= 0;
  const int prevTarget = wiz.ai.target;
  commands.move(wiz, standCell);
  if ((wasMoving || wasAttacking) && actorSlot < cont.execution.size()) {
    auto &exec = cont.execution[actorSlot];
    if (exec.orders.empty()) {
      cs::model::CreatureOrder standLeg;
      standLeg.kind = 2u;
      standLeg.serial = exec.nextOrderSerial++;
      standLeg.destination = standCell;
      standLeg.referenceDestination = standCell;
      cs::model::CreatureOrder resume;
      resume.kind = wasMoving ? 2u : 3u;
      resume.serial = exec.nextOrderSerial++;
      if (wasMoving) {
        resume.destination = prevDest;
        resume.referenceDestination = prevDest;
      } else {
        resume.target = prevTarget;
      }
      exec.orders.push_back(standLeg);
      exec.orders.push_back(resume);
      exec.orderCursor = standLeg.serial;
      exec.queuedCount = 2u;
      exec.queuedFlag = 0u;
    }
  }
}

void installScriptedAiWizardPlan(cs::Continuation &cont,
                                 cs::NativeWizardState &ws,
                                 cs::NativeWizardController &ctrl,
                                 unsigned spell, unsigned targetSlot,
                                 cs::model::Cell standCell,
                                 cs::model::Cell aimCell, int travelTicks,
                                 std::optional<std::int32_t> rating) {
  if (ctrl.active) {
    ++ws.retirements;
    ctrl.active.reset();
    ctrl.executionComplete = false;
  }
  auto &serial = !ws.mixed ? ws.nextSerial
                           : cont.native.ownerSources
                                 ? cont.native.ownerSources->nextSerial
                                 : cont.native.ownerPlanner->nextSerial;
  const int life = std::max(30, travelTicks + 40);
  const float prio =
      rating ? std::clamp(float(*rating) / 100.0f, 0.0f, 1.0f) : 1.0f;
  const auto installed =
      cs::model::installOwnerTask(serial, int(ws.tick), life, prio, false, {});
  if (ws.mixed)
    ++ws.nextSerial;
  cs::NativeWizardPlan plan;
  plan.spell = spell;
  plan.target = targetSlot;
  plan.stand = standCell;
  plan.aim = aimCell;
  plan.score = prio;
  plan.serial = installed.serial;
  plan.started = unsigned(installed.task.started);
  plan.expires = unsigned(installed.task.expires);
  plan.summonWait = 0;
  ctrl.active = plan;
  ctrl.executionComplete = false;
  ctrl.nextThink = ws.tick;
}

bool issueActorMoveOrder(cs::LiveSession &session,
                         const MissionActorBinding &actor,
                         cs::model::Cell stand) {
  if (actor.owner == 0) {
    game::CreatureIntent intent;
    intent.actor = {actor.slot, actor.generation};
    intent.kind = game::CreatureOrderKind::move;
    intent.position = game::Point{stand.x, stand.y, stand.z};
    try {
      session.command(intent);
      return true;
    } catch (const std::invalid_argument &) {
      return false;
    }
  }
  bool issued = false;
  session.mutateWithCommands([&](cs::Continuation &cont,
                                 cs::model::OwnedCreatureCommands &commands) {
    auto &a = cont.world.creatures.at(actor.slot);
    if (isLiving(a)) {
      commands.move(a, stand);
      issued = true;
    }
  });
  return issued;
}

} // namespace

const MissionActorBinding *CampaignMissionSession::resolveScriptedCastTarget(
    const game::ScenarioCommandAction &cmd,
    const MissionActorBinding *actor) const {
  const std::string targetMode = toUpperAscii(cmd.spellTarget);
  if (!cmd.targetCharacter.empty())
    return findActor(cmd.targetCharacter);
  if (!cmd.spellTarget.empty() && targetMode != "CHARACTER" &&
      targetMode != "LOCATION" && targetMode != "SELF" &&
      targetMode != "WIZARD") {
    return findActor(cmd.spellTarget);
  }
  if (targetMode == "SELF" || targetMode == "WIZARD")
    return actor;
  if (!cmd.destinationCharacter.empty())
    return findActor(cmd.destinationCharacter);
  return nullptr;
}

void CampaignMissionSession::applyScriptedWizardCast(
    const game::ScenarioCommandAction &cmd, const MissionActorBinding *actor) {
  const auto &c = session_.continuation();
  const unsigned spell = static_cast<unsigned>(*cmd.spellToCast);
  const MissionActorBinding *resolvedTarget = resolveScriptedCastTarget(cmd, actor);

  if (actor->owner == 0) {
    game::CreatureIntent intent;
    intent.actor = {actor->slot, actor->generation};
    intent.kind = game::CreatureOrderKind::cast;
    intent.spell = spell;
    if (resolvedTarget && !resolvedTarget->exited)
      intent.target = game::Handle{resolvedTarget->slot, resolvedTarget->generation};
    if (cmd.resolvedDestination) {
      const auto cell =
          config_.coordTransform.toArena(*cmd.resolvedDestination, c.world.dimensions.z);
      intent.position = game::Point{cell.x, cell.y, cell.z};
    }
    try {
      session_.command(intent);
      ++stats_.commandsIssued;
    } catch (const std::invalid_argument &) {
      // Fail-closed if wizard lacks mana/LOS/learned spell at the instant of script command.
    }
    return;
  }

  // Exact PE32 Kind-58 CampaignScriptCast (owner_campaign_script_cast.cpp):
  // Install scripted spell cast for AI/rival/allied wizards (owner != 0), supporting
  // ManaBoost -> fundCast, target/ground aim resolution, and 0x0042ed60 stand-move.
  bool installedScriptCast = false;
  session_.mutateWithCommands([&](cs::Continuation &cont,
                                  cs::model::OwnedCreatureCommands &commands) {
    if (!cont.native.wizards || !cs::isWizardSpell(spell) ||
        actor->slot >= cont.world.creatures.size())
      return;
    auto &ws = *cont.native.wizards;
    auto &wiz = cont.world.creatures[actor->slot];
    if (!isLiving(wiz) || !cs::model::isWizardKind(wiz.ai.kind))
      return;
    cs::NativeWizardController *ctrl = nullptr;
    for (auto &v : ws.controllers) {
      if (v.actor == actor->slot) {
        ctrl = &v;
        break;
      }
    }
    if (!ctrl)
      return;
    if (!ctrl->learned[spell]) {
      if (!cmd.manaBoost)
        return;
      ctrl->learned[spell] = true;
    }
    if (cmd.manaBoost && spell < ws.admission.spells.size()) {
      const unsigned cost = ws.admission.spells[spell].cost;
      if (cost > 0u) {
        if (ctrl->maximumMana < cost)
          ctrl->maximumMana = cost;
        if ((ws.admission.resource.at(actor->slot) >> 8) < cost)
          ws.admission.resource[actor->slot] = cost * 256u;
      }
    }
    const bool isGround = cs::spellTargetsGround(spell);
    const bool isSummon = cs::isSummonSpell(spell);
    unsigned targetSlot = actor->slot;
    if (resolvedTarget && !resolvedTarget->exited &&
        resolvedTarget->slot < cont.world.creatures.size() &&
        isLiving(cont.world.creatures[resolvedTarget->slot])) {
      targetSlot = resolvedTarget->slot;
    }
    cs::model::Cell aimCell = wiz.ai.position;
    if (cmd.resolvedDestination) {
      aimCell = config_.coordTransform.toArena(
          *cmd.resolvedDestination, cont.world.dimensions.z);
      aimCell.x = std::clamp(aimCell.x, 1, std::max(1, cont.world.dimensions.x - 2));
      aimCell.y = std::clamp(aimCell.y, 1, std::max(1, cont.world.dimensions.y - 2));
      aimCell.z = std::clamp(aimCell.z, 1, std::max(1, cont.world.dimensions.z - 2));
    } else if (targetSlot < cont.world.creatures.size()) {
      aimCell = cont.world.creatures[targetSlot].ai.position;
    }
    const unsigned rng =
        spell < ws.spells.size() ? unsigned(std::max(1, ws.spells[spell].range)) : 8u;
    const auto dims = cont.world.dimensions;
    cs::model::Cell standCell = wiz.ai.position;
    int travelTicks = 0;
    const bool needsMove =
        !isSummon && targetSlot != actor->slot &&
        unsigned(cs::model::creatureDistance(wiz.ai.position, aimCell, dims)) >
            rng * 2u;
    const bool needsGroundMove =
        isGround &&
        unsigned(cs::model::creatureDistance(wiz.ai.position, aimCell, dims)) >
            rng * 2u;
    if ((needsMove || needsGroundMove) &&
        !wiz.block7c && !wiz.block71c && !wiz.block723 && !wiz.blockDE3) {
      findScriptedCastStandCell(cont, profile_, actor->slot, spell, aimCell,
                                rng, standCell, travelTicks);
    }
    if (!(standCell == wiz.ai.position))
      queueScriptedStandMoveAndResume(cont, commands, actor->slot, standCell);
    installScriptedAiWizardPlan(cont, ws, *ctrl, spell, targetSlot, standCell,
                                aimCell, travelTicks, cmd.rating);
    installedScriptCast = true;
  });
  if (installedScriptCast)
    ++stats_.commandsIssued;
}

bool CampaignMissionSession::executeInteractionAction(
    const MissionPendingInteraction &pi) {
  auto *actor = findActorMutable(pi.actorName);
  if (!actor || actor->exited)
    return false;
  const auto &c = session_.continuation();
  if (actor->slot >= c.world.creatures.size() ||
      !isLiving(c.world.creatures[actor->slot]))
    return false;

  auto eraseArtefact = [](std::vector<std::int32_t> &arts,
                          std::int32_t requestedId) -> std::optional<std::int32_t> {
    if (requestedId >= 0) {
      const auto it = std::find(arts.begin(), arts.end(), requestedId);
      if (it != arts.end()) {
        arts.erase(it);
        return requestedId;
      }
      return requestedId;
    }
    if (!arts.empty()) {
      const std::int32_t back = arts.back();
      arts.pop_back();
      return back;
    }
    return std::nullopt;
  };

  if (pi.actionKind == MissionInteractionActionKind::giveArtefact) {
    auto *recipient = findActorMutable(pi.targetActorName);
    if (!recipient || recipient->exited)
      return false;
    const auto artOpt = eraseArtefact(actor->artefacts, pi.artefactId);
    if (!artOpt || *artOpt < 0)
      return false;
    const std::int32_t artId = *artOpt;
    if (std::find(recipient->artefacts.begin(), recipient->artefacts.end(), artId) ==
        recipient->artefacts.end()) {
      recipient->artefacts.push_back(artId);
    }
    if (recipient->owner == 0)
      gainedItems_.insert(artId);
    session_.mutate([&](cs::Continuation &cont) {
      if (actor->slot < cont.world.creatures.size()) {
        auto &ga = cont.world.creatures[actor->slot];
        for (auto &slot : ga.inventory) {
          if (slot.available && slot.count > 0u &&
              static_cast<std::int32_t>(slot.kind) == artId) {
            --slot.count;
            if (slot.count == 0u) {
              slot = {};
              if (ga.inventoryCount > 0u)
                --ga.inventoryCount;
            }
            break;
          }
        }
      }
      if (recipient->slot < cont.world.creatures.size()) {
        auto &ra = cont.world.creatures[recipient->slot];
        bool alreadyInInv = false;
        for (auto &slot : ra.inventory) {
          if (slot.available && static_cast<std::int32_t>(slot.kind) == artId) {
            alreadyInInv = true;
            break;
          }
        }
        if (!alreadyInInv && ra.inventoryCount < ra.inventory.size()) {
          for (auto &slot : ra.inventory) {
            if (!slot.available) {
              slot.available = 1u;
              slot.kind = static_cast<unsigned>(artId);
              slot.count = 1u;
              slot.magnitude = 1u;
              ++ra.inventoryCount;
              break;
            }
          }
        }
      }
    });
    return true;
  }

  if (pi.actionKind == MissionInteractionActionKind::dropArtefact) {
    const auto artOpt = eraseArtefact(actor->artefacts, pi.artefactId);
    if (!artOpt || *artOpt < 0)
      return false;
    const std::int32_t artId = *artOpt;
    session_.mutate([&](cs::Continuation &cont) {
      if (actor->slot < cont.world.creatures.size()) {
        auto &ga = cont.world.creatures[actor->slot];
        for (auto &slot : ga.inventory) {
          if (slot.available && slot.count > 0u &&
              static_cast<std::int32_t>(slot.kind) == artId) {
            --slot.count;
            if (slot.count == 0u) {
              slot = {};
              if (ga.inventoryCount > 0u)
                --ga.inventoryCount;
            }
            break;
          }
        }
      }
      const auto origin = cont.world.creatures[actor->slot].ai.position;
      const bool onPedestal = std::any_of(
          cont.native.worldObjects.begin(), cont.native.worldObjects.end(),
          [&](const cs::NativeWorldObject &existing) {
            return existing.active &&
                   existing.objectType == game::kPe32PedestalObjectType &&
                   existing.position.x == origin.x &&
                   existing.position.y == origin.y &&
                   existing.position.z == origin.z;
          });
      std::optional<cs::model::Cell> dropPos = origin;
      if (!onPedestal && !cont.native.cells.empty()) {
        dropPos = encounter::findArtifactDropCell(cont, profile_, origin);
        if (!dropPos)
          dropPos = origin;
      }
      cs::NativeWorldObject obj;
      obj.active = true;
      obj.objectType = static_cast<unsigned>(std::max(0, artId));
      obj.category = cs::NativeWorldObjectKind::manaArtifact;
      obj.position = *dropPos;
      obj.owner = -1;
      const auto spawned = encounter::spawnWorldObjectOrTriggerPedestal(
          cont, profile_, std::move(obj), /*checkPedestalFlag=*/onPedestal,
          /*charges=*/1u);
      if (spawned.spawned)
        knownActiveWorldObjects_.insert(spawned.objectId);
    });
    return true;
  }

  if (pi.actionKind == MissionInteractionActionKind::pickupArtefact) {
    bool pickedUp = false;
    std::int32_t pickedType = pi.artefactId;
    session_.mutate([&](cs::Continuation &cont) {
      for (auto &obj : cont.native.worldObjects) {
        if (!obj.active || obj.category == cs::NativeWorldObjectKind::destructible)
          continue;
        const bool idMatch = (pi.worldObjectId != 0u && obj.id == pi.worldObjectId);
        const bool typeMatch =
            (pi.worldObjectId == 0u && pi.artefactId >= 0 &&
             static_cast<std::int32_t>(obj.objectType) == pi.artefactId);
        if (!idMatch && !typeMatch)
          continue;
        obj.active = false;
        knownActiveWorldObjects_.erase(obj.id);
        pickedType = static_cast<std::int32_t>(obj.objectType);
        pickedUp = true;
        if (actor->slot < cont.world.creatures.size()) {
          auto &ra = cont.world.creatures[actor->slot];
          if (ra.inventoryCount < ra.inventory.size()) {
            for (auto &slot : ra.inventory) {
              if (!slot.available) {
                slot.available = 1u;
                slot.kind = obj.objectType;
                slot.count = 1u;
                slot.magnitude = 1u;
                ++ra.inventoryCount;
                break;
              }
            }
          }
        }
        break;
      }
    });
    if (pickedUp && pickedType >= 0) {
      if (std::find(actor->artefacts.begin(), actor->artefacts.end(), pickedType) ==
          actor->artefacts.end()) {
        actor->artefacts.push_back(pickedType);
      }
      if (actor->owner == 0)
        gainedItems_.insert(pickedType);
    }
    return pickedUp;
  }

  return false;
}

void CampaignMissionSession::preserveRestoredActiveCommands() {
  preservedContinuousCommandEventIds_.clear();
  commandPostPauseResumeTick_.clear();
  const auto snap = runner_.snapshot();
  const auto &events = runner_.script().events;
  const auto &cont = session_.continuation();
  for (std::size_t i = 0; i < events.size() && i < snap.slots.size(); ++i) {
    const auto &ev = events[i];
    const auto &slot = snap.slots[i];
    if (!slot.activeCommand || slot.completed ||
        ev.type != assets::ScenarioEventType::command)
      continue;
    if (!ev.command.commandCharacter || ev.command.commandCharacter->empty())
      continue;
    const auto *actor = findActor(*ev.command.commandCharacter);
    if (!actor || actor->exited || actor->slot >= cont.world.creatures.size() ||
        !isLiving(cont.world.creatures[actor->slot]))
      continue;
    // Reconstruct active Brain TaskKind 5 tracking for DestinationType=CHARACTER
    // COMMAND events saved in state == 1 (e.g. Medieval_R12 EVENT_4 Pellinore
    // pursuing Unicorn, Medieval_R13 EVENT_47 Manticore 1 pursuing Cornelius)
    // so the 20-tick TaskKind5::Update (0x004418c3..0x00441a82) re-targets when
    // the pursued character moves >= 10 octiles from the saved destination.
    const std::string dtUpper =
        ev.command.destinationType ? toUpperAscii(*ev.command.destinationType) : std::string{};
    const bool hasSpecialAction =
        ev.command.commandArtefact.has_value() ||
        ev.command.dropArtefact.value_or(false) ||
        ev.command.giveArtefact.value_or(false) ||
        (ev.command.spellToCast.has_value() && *ev.command.spellToCast > 0);
    if (runner_.config().deferCommandCompletion && dtUpper == "CHARACTER" &&
        !hasSpecialAction && ev.command.destinationCharacter &&
        !ev.command.destinationCharacter->empty()) {
      const auto &cr = cont.world.creatures[actor->slot];
      MissionPendingInteraction pi;
      pi.eventId = ev.id;
      pi.actorName = actor->name;
      pi.actionKind = MissionInteractionActionKind::moveOnly;
      pi.targetActorName = *ev.command.destinationCharacter;
      pi.destination = cr.destination;
      pi.hasDestination = true;
      pi.arrivalRange = 10;
      pi.remainingTicks = 600;
      pi.ticksElapsed = 2;
      pendingInteractions_.erase(
          std::remove_if(pendingInteractions_.begin(), pendingInteractions_.end(),
                         [&](const MissionPendingInteraction &existing) {
                           return eqIgnoreCase(existing.actorName, actor->name);
                         }),
          pendingInteractions_.end());
      pendingInteractions_.push_back(std::move(pi));
      continue;
    }
    // Exact Chaos.exe 0x00441886..0x00441e60 (TaskKind5::Update): reconstruct
    // active Brain TaskKind 5 tracking for DestinationType=LOCATION COMMAND
    // events saved in state == 1 (e.g. Medieval_R13 EVENT_33 Kay, EVENT_48..51
    // Manticores 2..5) so both exact arrival (0x00441886) and 20-tick offCourse
    // MoveTo re-issue after friendly displacement (0x00441dbc..0x00441e60) run.
    if (runner_.config().deferCommandCompletion && dtUpper == "LOCATION" &&
        !hasSpecialAction && ev.command.destinationLocation &&
        !ev.command.destinationLocation->empty()) {
      if (const auto center =
              runner_.areas().centerOf(*ev.command.destinationLocation)) {
        const auto &cr = cont.world.creatures[actor->slot];
        const auto dims = cont.world.dimensions;
        const cs::model::Cell loc =
            config_.coordTransform.toArena(*center, dims.z);
        cs::model::Cell dest = loc;
        const bool savedDestInBounds =
            cr.destination.x >= 0 && cr.destination.x < dims.x &&
            cr.destination.y >= 0 && cr.destination.y < dims.y &&
            cr.destination.z >= 0 && cr.destination.z < dims.z;
        if (cr.ai.behavior == 2u && !(cr.destination == cr.ai.position) &&
            savedDestInBounds &&
            (cs::model::creatureDistance(cr.destination, loc, dims) <= 6 ||
             runner_.areas().contains(
                 *ev.command.destinationLocation,
                 config_.coordTransform.toScript(cr.destination),
                 /*strictZ=*/false))) {
          dest = cr.destination;
        } else {
          const bool canFly = cr.ai.flying != 0;
          cs::NativeCreatureGeometry geom(
              const_cast<cs::Continuation &>(cont), profile_.native);
          const bool exactWalkable =
              geom.legal(cr, loc) && (canFly || geom.ground(cr, loc));
          if (!exactWalkable) {
            std::optional<cs::model::Cell> resolved;
            if (!canFly) {
              for (int tz = loc.z - 1; tz >= 0; --tz) {
                const cs::model::Cell dropCell{loc.x, loc.y, tz};
                if (geom.legal(cr, dropCell) && geom.ground(cr, dropCell)) {
                  resolved = dropCell;
                  break;
                }
              }
            }
            if (!resolved) {
              if (auto near = findLegalStandNear(cont, cr, loc, canFly);
                  near && std::abs(near->z - loc.z) <= 2) {
                resolved = *near;
              }
            }
            if (resolved)
              dest = *resolved;
          }
        }
        // If the actor is already stationary at the saved destination while the
        // COMMAND event is still state == 1 in .sav (e.g. Medieval_R11 EVENT_2
        // Dragulya), do not trigger an immediate tick+1 stoppedAtDest completion;
        // preserve it in preservedContinuousCommandEventIds_ instead.
        if (cr.ai.position == dest && cr.ai.motion == 0u) {
          preservedContinuousCommandEventIds_.insert(ev.id);
          continue;
        }
        MissionPendingInteraction pi;
        pi.eventId = ev.id;
        pi.actorName = actor->name;
        pi.actionKind = MissionInteractionActionKind::moveOnly;
        pi.destination = dest;
        pi.hasDestination = true;
        pi.arrivalRange = 6;
        pi.remainingTicks = 4000;
        pi.ticksElapsed = 2;
        pendingInteractions_.erase(
            std::remove_if(pendingInteractions_.begin(), pendingInteractions_.end(),
                           [&](const MissionPendingInteraction &existing) {
                             return eqIgnoreCase(existing.actorName, actor->name);
                           }),
            pendingInteractions_.end());
        pendingInteractions_.push_back(std::move(pi));
        continue;
      }
    }
    preservedContinuousCommandEventIds_.insert(ev.id);
  }
  // Exact Chaos.exe 0x00441c9f..0x00441ce8 -> 0x00441810..0x0044186f:
  // When a repeatable COMMAND event (NumberOfActions < 0, PostPause > 0) finishes
  // its move in Wine's continuous run, TaskKind5::Update resets event.state = 0
  // immediately while holding task+0x18a = PostPause (not serialized in .sav).
  // Defer already-ready repeatable PostPause COMMAND events in state == 0 across
  // their PostPause window so continuous-run reloads do not spuriously re-fire
  // TaskKind 5 on tick t0+1 while Wine's live TaskKind 5 is still in PostPause.
  const auto worldAtT0 = buildWorldView();
  for (std::size_t i = 0; i < events.size() && i < snap.slots.size(); ++i) {
    const auto &ev = events[i];
    const auto &slot = snap.slots[i];
    if (slot.activeCommand || slot.completed ||
        ev.type != assets::ScenarioEventType::command)
      continue;
    if (ev.numberOfActions.value_or(1) >= 0 || ev.postPause.value_or(0) <= 0)
      continue;
    if (!ev.command.commandCharacter || ev.command.commandCharacter->empty())
      continue;
    const auto *actor = findActor(*ev.command.commandCharacter);
    if (!actor || actor->exited || actor->slot >= cont.world.creatures.size() ||
        !isLiving(cont.world.creatures[actor->slot]))
      continue;
    const auto ready = runner_.readyBrainCommandEventIndices(worldAtT0, actor->name);
    if (std::find(ready.begin(), ready.end(), i) == ready.end())
      continue;
    commandPostPauseResumeTick_[ev.id] =
        cont.native.tick + static_cast<std::uint32_t>(*ev.postPause);
  }
}

void CampaignMissionSession::completeCommandWithTaskPostPause(std::uint32_t eventId) {
  if (eventId == 0u)
    return;
  if (!runner_.completeActiveCommand(eventId))
    return;
  // Exact Chaos.exe 0x00441c9f..0x00441ce8 -> 0x00441810..0x0044186f:
  // TaskKind5::Update sets task+0x18a = initPostPause and calls CompleteEvent
  // (state = 0). The task then decrements task+0x18a over ticks T+1..T+PostPause,
  // exits on T+PostPause, and Brain 0 evaluates + commits the next TaskKind5 on
  // T+PostPause+1 -> T+PostPause+2 (e.g. Medieval_R13 EVENT_33 PostPause=25 -> +27).
  for (const auto &ev : runner_.script().events) {
    if (ev.id == eventId && ev.type == assets::ScenarioEventType::command &&
        ev.numberOfActions.value_or(1) < 0 && ev.postPause.value_or(0) > 0) {
      commandPostPauseResumeTick_[eventId] =
          activeStepTick_ + static_cast<std::uint32_t>(*ev.postPause) + 2u;
      break;
    }
  }
}

void CampaignMissionSession::advancePendingInteractions(std::uint32_t simTick) {
  // Exact Chaos.exe 0x00564bbf..0x00564c77: any active COMMAND event (state == 1,
  // prePause == 0, postPause == 0) whose Brain TaskKind 5 is not running (e.g.
  // restored from .sav where Brain tasks are not serialized) resets to state 0.
  {
    std::set<std::uint32_t> liveEventIds;
    for (const auto &pi : pendingInteractions_) {
      if (pi.eventId != 0u)
        liveEventIds.insert(pi.eventId);
    }
    if (!preservedContinuousCommandEventIds_.empty()) {
      const auto &cont = session_.continuation();
      for (auto it = preservedContinuousCommandEventIds_.begin();
           it != preservedContinuousCommandEventIds_.end();) {
        const std::uint32_t evId = *it;
        const assets::ScenarioEvent *matchedEv = nullptr;
        for (const auto &ev : runner_.script().events) {
          if (ev.id == evId && ev.type == assets::ScenarioEventType::command) {
            matchedEv = &ev;
            break;
          }
        }
        if (!matchedEv || !matchedEv->command.commandCharacter ||
            matchedEv->command.commandCharacter->empty()) {
          it = preservedContinuousCommandEventIds_.erase(it);
          continue;
        }
        const auto *actor = findActor(*matchedEv->command.commandCharacter);
        if (!actor || actor->exited) {
          runner_.completeActiveCommand(evId);
          it = preservedContinuousCommandEventIds_.erase(it);
          continue;
        }
        if (actor->slot >= cont.world.creatures.size() ||
            !isLiving(cont.world.creatures[actor->slot])) {
          const bool interruptible = matchedEv->dialogue.interrupt.value_or(true);
          if (interruptible)
            runner_.abortActiveCommand(evId);
          else
            runner_.completeActiveCommand(evId);
          it = preservedContinuousCommandEventIds_.erase(it);
          continue;
        }
        // Exact Chaos.exe 0x004418c3..0x00441d3c: check periodic (worldTick % 20 == 0)
        // arrival completion for preserved continuous COMMAND events restored from .sav.
        const std::uint32_t pTick = simTick;
        if ((pTick % 20u) == 0u) {
          const auto &a = cont.world.creatures[actor->slot];
          const auto dims = cont.world.dimensions;
          bool completedNow = false;
          if (matchedEv->command.destinationType &&
              asciiLower(*matchedEv->command.destinationType) == "character" &&
              matchedEv->command.destinationCharacter &&
              !matchedEv->command.destinationCharacter->empty()) {
            const auto *tgt = findActor(*matchedEv->command.destinationCharacter);
            if (!tgt || tgt->exited || tgt->slot >= cont.world.creatures.size() ||
                !isLiving(cont.world.creatures[tgt->slot])) {
              completedNow = true;
            } else {
              const int octDist = cs::model::creatureDistance(
                  a.ai.position, cont.world.creatures[tgt->slot].ai.position, dims);
              if (octDist < 10)
                completedNow = true;
            }
          } else if (matchedEv->command.destinationType &&
                     asciiLower(*matchedEv->command.destinationType) == "location" &&
                     matchedEv->command.destinationLocation &&
                     !matchedEv->command.destinationLocation->empty() &&
                     a.ai.behavior == 1u) {
            if (const auto center =
                    runner_.areas().centerOf(*matchedEv->command.destinationLocation)) {
              const auto loc = config_.coordTransform.toArena(*center, dims.z);
              const int octDist = cs::model::creatureDistance(a.ai.position, loc, dims);
              if (octDist < 6)
                completedNow = true;
            }
          }
          if (completedNow) {
            if (a.ai.behavior != 8u && (a.ai.motion != 0u || a.ai.behavior != 1u)) {
              session_.mutateWithCommands([&](cs::Continuation &mut,
                                              cs::model::OwnedCreatureCommands &commands) {
                if (actor->slot < mut.world.creatures.size()) {
                  auto &ma = mut.world.creatures[actor->slot];
                  if (isLiving(ma) && ma.ai.behavior != 8u &&
                      (ma.ai.motion != 0u || ma.ai.behavior != 1u)) {
                    commands.reset(ma);
                  }
                }
              });
            }
            completeCommandWithTaskPostPause(evId);
            it = preservedContinuousCommandEventIds_.erase(it);
            continue;
          }
        }
        liveEventIds.insert(evId);
        ++it;
      }
    }
    if (!profile_.pe32DualOwnerBrain) {
      (void)runner_.resetOrphanActiveCommands(liveEventIds);
    }
  }
  if (pendingInteractions_.empty())
    return;
  // Exact Chaos.exe 0x004418d0 / 0x00441cfc / 0x00441dbc (World::counter % 20 == 0).
  const bool periodicTick = (simTick % 20u) == 0u;

  std::vector<MissionPendingInteraction> nextQueue;
  nextQueue.reserve(pendingInteractions_.size());
  for (auto &pi : pendingInteractions_) {
    if (pi.createdOnTick != 0u && pi.createdOnTick == simTick) {
      nextQueue.push_back(std::move(pi));
      continue;
    }
    auto *actor = findActorMutable(pi.actorName);
    if (!actor || actor->exited) {
      if (pi.eventId != 0u)
        runner_.completeActiveCommand(pi.eventId);
      continue;
    }
    const auto &cont = session_.continuation();
    if (actor->slot >= cont.world.creatures.size() ||
        !isLiving(cont.world.creatures[actor->slot])) {
      if (pi.eventId != 0u) {
        // Exact Chaos.exe 0x00441e92..0x00441ece: when a COMMAND event's actor dies
        // while the event is active (state == 1), reset state 1 -> 0 (pending) without
        // decrementing remainingActions when Interrupt != False.
        bool interruptible = true;
        for (const auto &ev : runner_.script().events) {
          if (ev.id == pi.eventId && ev.type == assets::ScenarioEventType::command) {
            interruptible = ev.dialogue.interrupt.value_or(true);
            break;
          }
        }
        if (interruptible)
          runner_.abortActiveCommand(pi.eventId);
        else
          runner_.completeActiveCommand(pi.eventId);
      }
      continue;
    }
    ++pi.ticksElapsed;
    const bool periodic = periodicTick;
    if (pi.remainingTicks <= 0) {
      if (pi.eventId != 0u)
        runner_.completeActiveCommand(pi.eventId);
      continue;
    }
    --pi.remainingTicks;

    const auto &a = cont.world.creatures[actor->slot];
    const auto dims = cont.world.dimensions;
    cs::model::Cell goalCell = pi.destination;
    bool goalValid = pi.hasDestination;

    if (!pi.targetActorName.empty()) {
      const auto *tgt = findActor(pi.targetActorName);
      if (!tgt || tgt->exited || tgt->slot >= cont.world.creatures.size() ||
          !isLiving(cont.world.creatures[tgt->slot])) {
        if (pi.eventId != 0u)
          runner_.completeActiveCommand(pi.eventId);
        continue;
      }
      goalCell = cont.world.creatures[tgt->slot].ai.position;
      goalValid = true;
      // Exact Chaos.exe 0x004418d0..0x004419e8 (TaskKind5::Update): on the
      // 20-tick periodic cadence, snap the target character's cell via
      // Map::FindNearestWalkable (0x004f5230) BEFORE testing arrival (< 10)
      // and target-moved (>= 10), so 2x2 pursuers (e.g. Manticore 1 in
      // Medieval_R13 EVENT_47) measure exact PE32 snapped distances.
      if (periodic && pi.actionKind == MissionInteractionActionKind::moveOnly &&
          pi.eventId != 0u) {
        // Exact Chaos.exe 0x004f5291..0x004f52c3 (Map::FindNearestWalkable):
        // reseeds Map::m_rng (0x006e8968) from the anchor's linear cell index.
        const std::uint32_t cellSeed = std::uint32_t(
            std::max(0, goalCell.z) * dims.y * dims.x +
            std::max(0, goalCell.y) * dims.x +
            std::max(0, goalCell.x));
        auto localRng = cs::model::seedRandom(cellSeed);
        game::Pe32NearestPlacementInput pin{};
        pin.anchor = {goalCell.x, goalCell.y, goalCell.z};
        pin.speciesId = int(a.ai.type);
        pin.canFly = a.ai.flying != 0;
        pin.movementKind = int(a.movementKind);
        pin.waterLevel = int(profile_.waterLevel);
        pin.mapWidthTiles = dims.x;
        pin.mapHeightTiles = dims.y;
        pin.mapDepthTiles = dims.z;
        pin.wrapToroidal = profile_.navigationSeal.empty();
        std::optional<cs::model::Cell> snapped;
        session_.mutate([&](cs::Continuation &mut) {
          cs::NativeCreatureGeometry geom(mut, profile_.native);
          auto mh = geom.movement();
          const auto params = reconstruction::creature_movement_parameters(geom.actor(a.ai.slot));
          const auto &mutMover = mut.world.creatures[actor->slot];
          const auto placed = game::pe32FindNearestValidPlacement(
              pin,
              [&]() { return cs::model::nextRandom(localRng); },
              [&](game::Pe32IntVec3 q) {
                return mh.check(reconstruction::MovementCheck::check_46b0, {q.x, q.y, q.z}, params);
              },
              [&](game::Pe32IntVec3 q) {
                return mh.check(reconstruction::MovementCheck::check_41a0, {q.x, q.y, q.z}, params);
              },
              [&](game::Pe32IntVec3 q) { return geom.ground(mutMover, {q.x, q.y, q.z}); },
              [&](game::Pe32IntVec3 q) { return geom.cell(mutMover, {q.x, q.y, q.z}); });
          if (placed.found)
            snapped = cs::model::Cell{placed.cell.x, placed.cell.y, placed.cell.z};
        });
        if (snapped)
          goalCell = *snapped;
      }
    } else if (pi.actionKind == MissionInteractionActionKind::pickupArtefact) {
      bool foundObj = false;
      for (const auto &obj : cont.native.worldObjects) {
        if (!obj.active || obj.category == cs::NativeWorldObjectKind::destructible)
          continue;
        if ((pi.worldObjectId != 0u && obj.id == pi.worldObjectId) ||
            (pi.worldObjectId == 0u && pi.artefactId >= 0 &&
             static_cast<std::int32_t>(obj.objectType) == pi.artefactId)) {
          pi.worldObjectId = obj.id;
          goalCell = obj.position;
          foundObj = true;
          break;
        }
      }
      if (!foundObj) {
        if (pi.eventId != 0u)
          runner_.completeActiveCommand(pi.eventId);
        continue;
      }
      goalValid = true;
    }

    const int octDist =
        goalValid ? cs::model::creatureDistance(a.ai.position, goalCell, dims) : 0;
    const bool stoppedAtDest =
        pi.hasDestination && (a.ai.position == pi.destination) && (a.ai.motion == 0u);
    const int threshold =
        !pi.targetActorName.empty()
            ? std::max(4, pi.arrivalRange)
            : ((pi.actionKind == MissionInteractionActionKind::moveOnly &&
                pi.eventId == 0u)
                   ? 2
                   : 4);
    // Exact Chaos.exe 0x004418c3..0x00441a2d (TaskKind5::Update):
    //   - DestinationType=CHARACTER (moveOnly with targetActorName) checks distance < 10
    //     strictly on the 20-tick periodic cadence (simTick % 20 == 0), then calls
    //     Creature::Reset (if beh != 8) and EventManager::FinishEvent (0x00564d60).
    //   - DestinationType=LOCATION (moveOnly without targetActorName) completes when
    //     stoppedAtDest or on periodic cadence when idle with dist < 6 (0x00441d3c).
    bool arrived = false;
    if (pi.actionKind == MissionInteractionActionKind::moveOnly) {
      if (!pi.targetActorName.empty()) {
        arrived = !goalValid || stoppedAtDest ||
                  (periodic && octDist < threshold);
      } else if (pi.eventId != 0u) {
        arrived = !goalValid || stoppedAtDest ||
                  (periodic && a.ai.behavior == 1u && octDist < 6);
      } else {
        arrived = !goalValid || stoppedAtDest || (octDist < threshold);
      }
    } else {
      arrived = !goalValid || stoppedAtDest || (octDist < threshold);
    }

    if (arrived) {
      if (pi.actionKind != MissionInteractionActionKind::moveOnly || pi.eventId != 0u) {
        session_.mutateWithCommands([&](cs::Continuation &mut,
                                        cs::model::OwnedCreatureCommands &commands) {
          if (actor->slot < mut.world.creatures.size()) {
            auto &ma = mut.world.creatures[actor->slot];
            if (isLiving(ma) && ma.ai.behavior != 8u &&
                (ma.ai.motion != 0u ||
                 (pi.actionKind == MissionInteractionActionKind::moveOnly &&
                  ma.ai.behavior != 1u))) {
              commands.reset(ma);
            }
          }
        });
      }
      if (pi.actionKind != MissionInteractionActionKind::moveOnly)
        (void)executeInteractionAction(pi);
      if (pi.eventId != 0u)
        completeCommandWithTaskPostPause(pi.eventId);
      continue;
    }

    if (periodic) {
      const bool targetMoved =
          !pi.hasDestination ||
          cs::model::creatureDistance(pi.destination, goalCell, dims) >= 10;
      // Exact Chaos.exe 0x00441dbc..0x00441e60 (TaskKind5::Update non-idle branch):
      // on the 20-tick periodic cadence, if creature->destination (+0x96b..+0x973)
      // diverged from task->dest (e.g. autonomous AI or friendly displacement
      // redirected the actor before arrival), re-issue MoveTo unless the actor is
      // stunned, actively casting, or flagged dirty932 (+0x932 != 0).
      const bool canReissueMove =
          a.ai.behavior != 8u && a.ai.action != 8u && a.ai.action != 9u &&
          a.ai.dirty932 == 0u;
      const bool offCourse =
          pi.actionKind == MissionInteractionActionKind::moveOnly &&
          pi.hasDestination && canReissueMove &&
          !(a.destination == pi.destination);
      // Exact Chaos.exe 0x00441d40 vs 0x00441dbc: an active COMMAND event only
      // re-issues MoveTo for a stationary actor when idle (behavior == 1); a non-idle
      // actor (e.g. behavior == 2 opportunity melee action == 20) only re-issues when
      // offCourse (creature->destination != task->dest) or targetMoved.
      const bool stalled =
          !stoppedAtDest &&
          ((pi.eventId != 0u)
               ? (a.ai.behavior == 1u && a.ai.motion == 0u)
               : (a.ai.motion == 0u && (a.ai.behavior != 2u || a.cooldown == 0u)));
      if (targetMoved || stalled || offCourse) {
        const auto stand =
            (pi.actionKind == MissionInteractionActionKind::moveOnly &&
             pi.hasDestination)
                ? std::optional<cs::model::Cell>(goalCell)
                : findLegalStandNear(cont, a, goalCell, a.ai.flying != 0);
        if (stand) {
          pi.destination = *stand;
          pi.hasDestination = true;
          session_.mutateWithCommands([&](cs::Continuation &mut,
                                          cs::model::OwnedCreatureCommands &commands) {
            if (mut.native.wizards &&
                pi.actionKind == MissionInteractionActionKind::moveOnly) {
              auto &orders = mut.native.wizards->strategic.orders;
              for (auto &ord : orders) {
                ord.members.erase(
                    std::remove(ord.members.begin(), ord.members.end(), actor->slot),
                    ord.members.end());
              }
              orders.erase(
                  std::remove_if(orders.begin(), orders.end(),
                                 [](const auto &ord) { return ord.members.empty(); }),
                  orders.end());
            }
            if (actor->slot < mut.world.creatures.size()) {
              auto &ma = mut.world.creatures[actor->slot];
              if (isLiving(ma) && !ma.block7c && !ma.block71c && !ma.block723)
                commands.move(ma, *stand);
            }
          });
        }
      }
    }
    // Also strip any autonomous strategic order (e.g. Kind-8 PoP capture) trying to
    // hijack an NPC wizard/KeyCharacter while an authoritative moveOnly script task is active.
    if (pi.actionKind == MissionInteractionActionKind::moveOnly && cont.native.wizards) {
      bool hijacked = false;
      for (const auto &ord : cont.native.wizards->strategic.orders) {
        if (std::find(ord.members.begin(), ord.members.end(), actor->slot) != ord.members.end()) {
          hijacked = true;
          break;
        }
      }
      if (hijacked) {
        session_.mutate([&](cs::Continuation &mut) {
          if (!mut.native.wizards)
            return;
          auto &orders = mut.native.wizards->strategic.orders;
          for (auto &ord : orders) {
            ord.members.erase(
                std::remove(ord.members.begin(), ord.members.end(), actor->slot),
                ord.members.end());
          }
          orders.erase(
              std::remove_if(orders.begin(), orders.end(),
                             [](const auto &ord) { return ord.members.empty(); }),
              orders.end());
        });
      }
    }
    nextQueue.push_back(std::move(pi));
  }
  pendingInteractions_ = std::move(nextQueue);
}

bool CampaignMissionSession::applyArtefactInteractionCommand(
    std::uint32_t eventId, const game::ScenarioCommandAction &cmd,
    const MissionActorBinding *actor, const std::string &destTypeUpper) {
  // Exact PE32 Kind-5 scripted artefact interactions (owner_campaign_interaction.cpp /
  // 0x004408e0..0x00442040): GiveArtefact (CelticScript4/6, GreekScript8/9,
  // MedievalScript5/13/14), DropArtefact with DestinationType/CommandArtefact
  // (CelticScript5, GreekScript12), and DestinationType = ARTEFACT pickup
  // (MedievalScript13 EVENT_37).
  // When a synthetic DropArtefact omits both DestinationType and CommandArtefact,
  // execute an immediate drop at current cell and continue to issue any move order.
  if (cmd.dropArtefact && !cmd.giveArtefact && destTypeUpper.empty() &&
      !cmd.commandArtefact.has_value()) {
    MissionPendingInteraction immediateDrop;
    immediateDrop.actorName = actor->name;
    immediateDrop.actionKind = MissionInteractionActionKind::dropArtefact;
    immediateDrop.artefactId = -1;
    if (executeInteractionAction(immediateDrop))
      ++stats_.commandsIssued;
  }

  const bool isArtefactPickup =
      destTypeUpper == "ARTEFACT" || cmd.destinationArtefact.has_value();
  const bool isKind5Drop =
      cmd.dropArtefact && (!destTypeUpper.empty() || cmd.commandArtefact.has_value());
  if (!cmd.giveArtefact && !isKind5Drop && !isArtefactPickup)
    return false;

  const auto &c = session_.continuation();
  const auto &curActor = c.world.creatures[actor->slot];
  const auto dims = c.world.dimensions;
  MissionPendingInteraction pi;
  pi.eventId = eventId;
  pi.actorName = actor->name;
  pi.remainingTicks = 300;
  pi.arrivalRange = 10;
  pi.createdOnTick = activeStepTick_;

  if (cmd.giveArtefact) {
    pi.actionKind = MissionInteractionActionKind::giveArtefact;
    pi.targetActorName =
        !cmd.destinationCharacter.empty() ? cmd.destinationCharacter : cmd.targetCharacter;
    pi.artefactId = cmd.commandArtefact
                        ? *cmd.commandArtefact
                        : (!actor->artefacts.empty() ? actor->artefacts.back() : -1);
    if (const auto *rec = findActor(pi.targetActorName);
        rec && !rec->exited && rec->slot < c.world.creatures.size() &&
        isLiving(c.world.creatures[rec->slot])) {
      pi.destination = c.world.creatures[rec->slot].ai.position;
      pi.hasDestination = true;
    } else if (cmd.resolvedDestination) {
      pi.destination =
          config_.coordTransform.toArena(*cmd.resolvedDestination, dims.z);
      pi.hasDestination = true;
    }
  } else if (cmd.dropArtefact) {
    pi.actionKind = MissionInteractionActionKind::dropArtefact;
    pi.artefactId = cmd.commandArtefact
                        ? *cmd.commandArtefact
                        : (!actor->artefacts.empty() ? actor->artefacts.back() : -1);
    if (destTypeUpper == "CHARACTER" || !cmd.destinationCharacter.empty()) {
      pi.targetActorName =
          !cmd.destinationCharacter.empty() ? cmd.destinationCharacter : cmd.targetCharacter;
      if (const auto *rec = findActor(pi.targetActorName);
          rec && !rec->exited && rec->slot < c.world.creatures.size() &&
          isLiving(c.world.creatures[rec->slot])) {
        pi.destination = c.world.creatures[rec->slot].ai.position;
        pi.hasDestination = true;
      }
    } else if (destTypeUpper == "MESSAGE" || destTypeUpper == "EFFECT_3E") {
      // Exact Chaos.exe 0x00440b01 case 5 (CampaignInteractionGoal::message):
      // Queries active effects for an active EffectType 0x3e (62) position.
      if (c.native.wizards) {
        for (const auto &ef : c.native.wizards->effects) {
          if (!ef.active)
            continue;
          if (ef.projectile.type == 0x3eu ||
              (ef.extended && ef.spell == 62u)) {
            pi.destination =
                ef.extended ? ef.extended->aim
                            : cs::model::Cell{int(ef.placement.position[0]),
                                              int(ef.placement.position[1]),
                                              int(ef.placement.position[2])};
            pi.hasDestination = true;
            break;
          }
        }
      }
    } else if (cmd.resolvedDestination) {
      pi.destination =
          config_.coordTransform.toArena(*cmd.resolvedDestination, dims.z);
      pi.hasDestination = true;
    }
  } else {
    pi.actionKind = MissionInteractionActionKind::pickupArtefact;
    pi.artefactId = cmd.destinationArtefact.value_or(-1);
    const int maxRangeOct =
        cmd.rangeToArtefact ? (*cmd.rangeToArtefact * 2) : INT32_MAX;
    int bestDist = INT32_MAX;
    for (const auto &obj : c.native.worldObjects) {
      if (!obj.active || obj.category == cs::NativeWorldObjectKind::destructible)
        continue;
      if (pi.artefactId >= 0 &&
          static_cast<std::int32_t>(obj.objectType) != pi.artefactId)
        continue;
      const int d = cs::model::creatureDistance(curActor.ai.position, obj.position, dims);
      if (d <= maxRangeOct && d < bestDist) {
        bestDist = d;
        pi.worldObjectId = obj.id;
        pi.artefactId = static_cast<std::int32_t>(obj.objectType);
        pi.destination = obj.position;
        pi.hasDestination = true;
      }
    }
    if (!pi.hasDestination)
      return true;
  }

  const int octDist =
      pi.hasDestination
          ? cs::model::creatureDistance(curActor.ai.position, pi.destination, dims)
          : 0;
  const int immediateThreshold = !pi.targetActorName.empty() ? pi.arrivalRange : 4;
  if (!pi.hasDestination || octDist < immediateThreshold) {
    if (executeInteractionAction(pi))
      ++stats_.commandsIssued;
    if (eventId != 0u)
      runner_.completeActiveCommand(eventId);
    return true;
  }

  // Replace any stale pending interaction for the same actor and begin travel.
  for (const auto &existing : pendingInteractions_) {
    if (eqIgnoreCase(existing.actorName, actor->name) && existing.eventId != 0u &&
        existing.eventId != eventId) {
      runner_.completeActiveCommand(existing.eventId);
    }
  }
  pendingInteractions_.erase(
      std::remove_if(pendingInteractions_.begin(), pendingInteractions_.end(),
                     [&](const MissionPendingInteraction &existing) {
                       return eqIgnoreCase(existing.actorName, actor->name);
                     }),
      pendingInteractions_.end());
  if (const auto stand =
          findLegalStandNear(c, curActor, pi.destination, curActor.ai.flying != 0)) {
    pi.destination = *stand;
    (void)issueActorMoveOrder(session_, *actor, *stand);
  }
  pendingInteractions_.push_back(std::move(pi));
  ++stats_.commandsIssued;
  return true;
}

bool CampaignMissionSession::applyAttackCommand(
    const game::ScenarioCommandAction &cmd, const MissionActorBinding *actor) {
  if (cmd.targetCharacter.empty())
    return false;
  const auto &c = session_.continuation();
  const auto *tgt = findActor(cmd.targetCharacter);
  if (!tgt || tgt->exited || tgt->slot >= c.world.creatures.size() ||
      !isLiving(c.world.creatures[tgt->slot])) {
    return false;
  }
  if (actor->owner == 0) {
    game::CreatureIntent intent;
    intent.actor = {actor->slot, actor->generation};
    intent.kind = game::CreatureOrderKind::attack;
    intent.target = game::Handle{tgt->slot, tgt->generation};
    try {
      session_.command(intent);
      ++stats_.commandsIssued;
    } catch (const std::invalid_argument &) {
    }
  } else {
    bool issued = false;
    session_.mutateWithCommands([&](cs::Continuation &cont,
                                    cs::model::OwnedCreatureCommands &commands) {
      auto &a = cont.world.creatures.at(actor->slot);
      if (isLiving(a) && tgt->slot < cont.world.creatures.size() &&
          isLiving(cont.world.creatures[tgt->slot])) {
        commands.target(a, static_cast<std::int32_t>(tgt->slot));
        issued = true;
      }
    });
    if (issued)
      ++stats_.commandsIssued;
  }
  return true;
}

bool CampaignMissionSession::applyMoveCommand(
    std::uint32_t eventId, const game::ScenarioCommandAction &cmd,
    const MissionActorBinding *actor, const std::string &destTypeUpper) {
  const auto &c = session_.continuation();
  std::optional<game::Point> destScript = cmd.resolvedDestination;
  if (!destScript && destTypeUpper == "PORTAL" && !portals_.empty()) {
    // Exact Chaos.exe DestinationType = PORTAL (5, ValidateEvent 0x005613be):
    // route actor toward nearest open exit portal.
    const auto &curPos = c.world.creatures[actor->slot].ai.position;
    int bestDist = INT32_MAX;
    for (const auto &p : portals_) {
      if (!p.open)
        continue;
      const int d = cs::model::creatureDistance(curPos, p.arenaPosition, c.world.dimensions);
      if (d < bestDist) {
        bestDist = d;
        destScript = p.scriptPosition;
      }
    }
  }
  if (!destScript && !cmd.destinationCharacter.empty()) {
    if (const auto *destActor = findActor(cmd.destinationCharacter))
      destScript = destActor->lastScriptPosition;
  }
  if (!destScript)
    return false;
  const auto arenaGoal = config_.coordTransform.toArena(*destScript, c.world.dimensions.z);
  // For LOCATION move commands targeting an open portal location (e.g. Greek R7
  // EVENT_88 COMMAND Lucan -> "GV22 Deploy Portal"), route directly to the portal's
  // resolved arenaPosition (which may sit on an upper parapet above the raw box center).
  std::optional<cs::model::Cell> stand;
  if (destTypeUpper == "LOCATION" && !cmd.destinationLocation.empty()) {
    for (const auto &p : portals_) {
      if (p.open && eqIgnoreCase(p.locationName, cmd.destinationLocation)) {
        stand = p.arenaPosition;
        break;
      }
    }
  }
  // For other LOCATION move commands (e.g. Celtic R4 EVENT_61 C4ALLFaun -> CV0 PoP),
  // target the exact authored destination cell if it is genuinely walkable/grounded
  // (or occupied by another standing creature), else snap via findLegalStandNear so
  // raw box centers inside solid terrain or mid-air never freeze NPC pathfinding.
  if (!stand && destTypeUpper == "LOCATION" &&
      arenaGoal.x >= 0 && arenaGoal.x < c.world.dimensions.x &&
      arenaGoal.y >= 0 && arenaGoal.y < c.world.dimensions.y &&
      arenaGoal.z >= 0 && arenaGoal.z < c.world.dimensions.z) {
    const auto &curActor = c.world.creatures[actor->slot];
    const bool canFly = curActor.ai.flying != 0;
    cs::NativeCreatureGeometry geom(const_cast<cs::Continuation &>(c), profile_.native);
    const bool exactWalkable =
        geom.legal(curActor, arenaGoal) && (canFly || geom.ground(curActor, arenaGoal));
    bool occupiedByStandingCreature = false;
    if (!exactWalkable) {
      for (const auto &other : c.world.creatures) {
        if (isLiving(other) && other.ai.position == arenaGoal) {
          occupiedByStandingCreature = true;
          break;
        }
      }
    }
    if (exactWalkable || occupiedByStandingCreature) {
      stand = arenaGoal;
    } else {
      // Exact Chaos.exe TaskKind 5 DestinationType=LOCATION: if the authored 3D
      // location box center sits mid-air above walkable ground (e.g. CF50 Hermes1
      // center [13,63,7] above ground [13,63,4]), drop straight down the column
      // to ground first before falling back to findLegalStandNear.
      if (!canFly) {
        for (int tz = arenaGoal.z - 1; tz >= 0; --tz) {
          const cs::model::Cell dropCell{arenaGoal.x, arenaGoal.y, tz};
          if (geom.legal(curActor, dropCell) && geom.ground(curActor, dropCell)) {
            stand = dropCell;
            break;
          }
        }
      }
      if (!stand) {
        if (auto near = findLegalStandNear(c, curActor, arenaGoal, canFly);
            near && std::abs(near->z - arenaGoal.z) <= 2) {
          stand = *near;
        } else {
          stand = arenaGoal;
        }
      }
    }
  }
  // Exact Chaos.exe 0x00440b47..0x00440bc8 + 0x004419e3 (TaskKind 5
  // DestinationType=CHARACTER): offset the target character's cell by +/-1
  // along X and Y toward the commanded actor (toroidally), then probe PE32
  // concentric 8-octant placement (0x004f5230) so approach paths match retail.
  if (!stand && destTypeUpper == "CHARACTER") {
    const auto &mover = c.world.creatures[actor->slot];
    const auto d = c.world.dimensions;
    auto stepToward = [](int targetCoord, int moverCoord, int span) -> int {
      int out = targetCoord;
      if (span <= 0)
        return out;
      if (moverCoord > targetCoord) {
        const int diff = moverCoord - targetCoord;
        out = (diff < span / 2) ? (targetCoord + 1) : (targetCoord - 1);
      } else {
        const int diff = targetCoord - moverCoord;
        out = (diff < span / 2) ? (targetCoord - 1) : (targetCoord + 1);
      }
      out %= span;
      if (out < 0)
        out += span;
      return out;
    };
    const cs::model::Cell approachAnchor{
        stepToward(arenaGoal.x, mover.ai.position.x, d.x),
        stepToward(arenaGoal.y, mover.ai.position.y, d.y),
        arenaGoal.z};
    auto localRng = cs::model::seedRandom(0x499602d2u);
    game::Pe32NearestPlacementInput pin{};
    pin.anchor = {approachAnchor.x, approachAnchor.y, approachAnchor.z};
    pin.speciesId = int(mover.ai.type);
    pin.canFly = mover.ai.flying != 0;
    pin.movementKind = int(mover.movementKind);
    pin.waterLevel = int(profile_.waterLevel);
    pin.mapWidthTiles = d.x;
    pin.mapHeightTiles = d.y;
    pin.mapDepthTiles = d.z;
    pin.wrapToroidal = profile_.navigationSeal.empty();
    session_.mutate([&](cs::Continuation &mut) {
      cs::NativeCreatureGeometry geom(mut, profile_.native);
      auto mh = geom.movement();
      const auto params = reconstruction::creature_movement_parameters(geom.actor(mover.ai.slot));
      const auto &mutMover = mut.world.creatures[actor->slot];
      const auto placed = game::pe32FindNearestValidPlacement(
          pin,
          [&]() { return cs::model::nextRandom(localRng); },
          [&](game::Pe32IntVec3 q) {
            return mh.check(reconstruction::MovementCheck::check_46b0, {q.x, q.y, q.z}, params);
          },
          [&](game::Pe32IntVec3 q) {
            return mh.check(reconstruction::MovementCheck::check_41a0, {q.x, q.y, q.z}, params);
          },
          [&](game::Pe32IntVec3 q) { return geom.ground(mutMover, {q.x, q.y, q.z}); },
          [&](game::Pe32IntVec3 q) { return geom.cell(mutMover, {q.x, q.y, q.z}); });
      if (placed.found)
        stand = cs::model::Cell{placed.cell.x, placed.cell.y, placed.cell.z};
    });
  }
  if (!stand) {
    stand = findLegalStandNear(c, c.world.creatures[actor->slot], arenaGoal,
                               c.world.creatures[actor->slot].ai.flying != 0);
  }
  if (!stand)
    return false;
  if (actor->owner == 0 || (eventId != 0u && runner_.config().deferCommandCompletion)) {
    if (!issueActorMoveOrder(session_, *actor, *stand))
      return false;
    ++stats_.commandsIssued;
    if (eventId != 0u && runner_.config().deferCommandCompletion) {
      // Exact Chaos.exe 0x00441669 -> 0x00441886 -> 0x00441c9f -> 0x00441ce3:
      // when TaskKind5::Init issues MoveTo on a LOCATION destination the actor
      // is already stationary on (e.g. Medieval_R13 EVENT_33 Kay after PostPause),
      // same-tick TaskKind5::Update immediately completes the event (state 0 -> 1 -> 0)
      // and arms task+0x18a = initPostPause.
      const auto &afterMoveC = session_.continuation();
      if (destTypeUpper == "LOCATION" &&
          actor->slot < afterMoveC.world.creatures.size()) {
        const auto &aNow = afterMoveC.world.creatures[actor->slot];
        if (aNow.ai.position == *stand && aNow.ai.motion == 0u) {
          completeCommandWithTaskPostPause(eventId);
          return true;
        }
      }
      MissionPendingInteraction pi;
      pi.eventId = eventId;
      pi.actorName = actor->name;
      pi.actionKind = MissionInteractionActionKind::moveOnly;
      if (destTypeUpper == "CHARACTER" && !cmd.destinationCharacter.empty())
        pi.targetActorName = cmd.destinationCharacter;
      pi.destination = *stand;
      pi.hasDestination = true;
      pi.arrivalRange = 10;
      pi.remainingTicks = 600;
      pi.createdOnTick = activeStepTick_;
      for (const auto &existing : pendingInteractions_) {
        if (eqIgnoreCase(existing.actorName, actor->name) && existing.eventId != 0u &&
            existing.eventId != eventId) {
          runner_.completeActiveCommand(existing.eventId);
        }
      }
      pendingInteractions_.erase(
          std::remove_if(pendingInteractions_.begin(), pendingInteractions_.end(),
                         [&](const MissionPendingInteraction &existing) {
                           return eqIgnoreCase(existing.actorName, actor->name);
                         }),
          pendingInteractions_.end());
      pendingInteractions_.push_back(std::move(pi));
      return true;
    }
    return false;
  }
  // Never allow an older repeating background COMMAND (e.g. Medieval R14 EVENT_27
  // "stay by church") to override a newer equal-or-higher-rating persistent moveOnly
  // task (e.g. EVENT_47 "go to altar") for the same NPC actor.
  if (eventId != 0u) {
    for (const auto &existing : pendingInteractions_) {
      if (existing.actionKind == MissionInteractionActionKind::moveOnly &&
          eqIgnoreCase(existing.actorName, actor->name) &&
          existing.worldObjectId > eventId &&
          !(existing.destination == *stand)) {
        return false;
      }
    }
  }
  bool issued = false;
  bool alreadyHeadingThere = false;
  session_.mutateWithCommands([&](cs::Continuation &cont,
                                  cs::model::OwnedCreatureCommands &commands) {
    if (cont.native.wizards && cmd.rating.value_or(0) >= 80 &&
        (destTypeUpper == "LOCATION" || destTypeUpper == "PORTAL")) {
      auto &orders = cont.native.wizards->strategic.orders;
      for (auto &ord : orders) {
        ord.members.erase(
            std::remove(ord.members.begin(), ord.members.end(), actor->slot),
            ord.members.end());
      }
      orders.erase(
          std::remove_if(orders.begin(), orders.end(),
                         [](const auto &ord) { return ord.members.empty(); }),
          orders.end());
    }
    auto &a = cont.world.creatures.at(actor->slot);
    if (isLiving(a)) {
      // Do not re-issue orderMove on every tick of a NumberOfActions=-1 repeating
      // COMMAND when the NPC is already actively moving or planning toward the same
      // destination (orderMove resets routePhase=1 & cooldown=10, paralyzing NPCs
      // such as Ariadne in Medieval R14 EVENT_14/27/47 and KreepinSocks in R4 E130).
      if (a.ai.behavior == 2u && (a.ai.motion != 0u || a.routePhase != 0u) &&
          cs::model::creatureDistance(a.destination, *stand, cont.world.dimensions) <= 4) {
        alreadyHeadingThere = true;
      } else {
        commands.move(a, *stand);
        issued = true;
      }
    }
  });
  if (issued)
    ++stats_.commandsIssued;
  if (issued || alreadyHeadingThere) {
    // Exact Chaos.exe persistent Rating=100 Strategy move task (e.g. Medieval R2
    // EVENT_74 NumberOfActions=1 COMMAND Lucan -> MF04 Portal): persist high-rating
    // LOCATION/PORTAL move orders on KeyCharacters/wizards across combat detours
    // via MissionInteractionActionKind::moveOnly until arrival!
    if ((actor->keyCharacter || actor->isWizard) && cmd.rating.value_or(0) >= 80 &&
        (destTypeUpper == "LOCATION" || destTypeUpper == "PORTAL")) {
      bool alreadyTracked = false;
      for (auto &existing : pendingInteractions_) {
        if (existing.actionKind == MissionInteractionActionKind::moveOnly &&
            eqIgnoreCase(existing.actorName, actor->name) &&
            existing.destination == *stand) {
          existing.remainingTicks = 4000;
          if (eventId > existing.worldObjectId)
            existing.worldObjectId = eventId;
          alreadyTracked = true;
          break;
        }
      }
      if (!alreadyTracked) {
        pendingInteractions_.erase(
            std::remove_if(pendingInteractions_.begin(), pendingInteractions_.end(),
                           [&](const MissionPendingInteraction &existing) {
                             return eqIgnoreCase(existing.actorName, actor->name);
                           }),
            pendingInteractions_.end());
        MissionPendingInteraction moveTask;
        moveTask.actorName = actor->name;
        moveTask.actionKind = MissionInteractionActionKind::moveOnly;
        moveTask.worldObjectId = eventId;
        moveTask.destination = *stand;
        moveTask.hasDestination = true;
        moveTask.arrivalRange = 2;
        moveTask.remainingTicks = 4000;
        moveTask.createdOnTick = activeStepTick_;
        pendingInteractions_.push_back(std::move(moveTask));
      }
    }
  }
  return false;
}

void CampaignMissionSession::applyCommand(std::uint32_t eventId,
                                          const game::ScenarioCommandAction &cmd) {
  auto *actor = findActorMutable(cmd.commandCharacter);
  if (!actor || actor->exited) {
    if (eventId != 0u)
      runner_.completeActiveCommand(eventId);
    return;
  }
  const auto &c = session_.continuation();
  if (actor->slot >= c.world.creatures.size() || !isLiving(c.world.creatures[actor->slot])) {
    if (eventId != 0u)
      runner_.completeActiveCommand(eventId);
    return;
  }

  const std::string destTypeUpper = toUpperAscii(cmd.destinationType);
  if (cmd.spellToCast && *cmd.spellToCast > 0 && actor->isWizard) {
    applyScriptedWizardCast(cmd, actor);
    if (eventId != 0u)
      runner_.completeActiveCommand(eventId);
    return;
  }
  if (applyArtefactInteractionCommand(eventId, cmd, actor, destTypeUpper))
    return;
  // Exact Chaos.exe 0x004418c3..0x00441a87 (Brain TaskKind 5):
  // When DestinationType == CHARACTER with DestinationCharacter set, issue a
  // scripted move toward DestinationCharacter (beh=2, target=-1) rather than
  // an immediate melee attack target override.
  if (destTypeUpper == "CHARACTER" && !cmd.destinationCharacter.empty()) {
    if (!applyMoveCommand(eventId, cmd, actor, destTypeUpper) && eventId != 0u)
      runner_.completeActiveCommand(eventId);
    return;
  }
  if (applyAttackCommand(cmd, actor)) {
    if (eventId != 0u)
      runner_.completeActiveCommand(eventId);
    return;
  }
  if (!applyMoveCommand(eventId, cmd, actor, destTypeUpper) && eventId != 0u)
    runner_.completeActiveCommand(eventId);
}

void CampaignMissionSession::applyDiplomacy(const game::ScenarioDiplomacyAction &dip) {
  ++stats_.diplomacyUpdates;
  syncDiplomacyToSession();

  // Exact Chaos.exe 0x0056abe5..0x0056ad3a (ScriptManager::ExecuteDiplomacy FriendlyArmy):
  // Iterate living creatures in slot order; for each member of DiplomacyArmy or FriendlyArmy:
  //   1. Call 0x0051edf0 (cancel any now-friendly attacker targeting this creature first).
  //   2. Clear active combat/pursuit behaviors (3, 9, 10, 11 -> Creature::Reset 0x0050ab30;
  //      pending == 3 -> 0) on the creature itself.
  // Running 0x0051edf0 before self-reset matches retail PRNG idle-animation order.
  if (!dip.diplomacyArmy.empty() && !dip.friendlyArmy.empty()) {
    const int ownerA = ensureArmyOwner(dip.diplomacyArmy);
    const int ownerB = ensureArmyOwner(dip.friendlyArmy);
    session_.mutateWithCommands([&](cs::Continuation &c,
                                    cs::model::OwnedCreatureCommands &commands) {
      auto resetCombatIfActive = [&](cs::model::AutonomousCreature &targetCr) {
        if (targetCr.ai.behavior == 3u || targetCr.ai.behavior == 9u ||
            targetCr.ai.behavior == 10u || targetCr.ai.behavior == 11u) {
          commands.reset(targetCr);
        }
        if (targetCr.ai.pending == 3u)
          targetCr.ai.pending = 0u;
      };
      for (std::size_t si = 0; si < c.world.creatures.size(); ++si) {
        auto &cr = c.world.creatures[si];
        if (!isLiving(cr))
          continue;
        if (cr.ai.owner != ownerA && cr.ai.owner != ownerB)
          continue;
        const int crSlot = static_cast<int>(cr.ai.slot);
        const int crOwner = cr.ai.owner;
        // 1a. Exact 0x005178c0 (called first by 0x0051edf0): disengage cr itself
        // and interrupt ALL active attackers (melee action 10/20 or ranged action 8,
        // regardless of alliance) currently locked onto cr via SetAction(15).
        if (cr.ai.engaged != 0u) {
          if (cr.ai.action == 10u && cr.ai.target >= 0 &&
              static_cast<std::size_t>(cr.ai.target) < c.world.creatures.size()) {
            cr.ai.engaged = 0u;
            auto &peer = c.world.creatures[static_cast<std::size_t>(cr.ai.target)];
            if (peer.ai.incoming > 0u)
              --peer.ai.incoming;
          } else if (cr.ai.action == 20u && cr.alternateTarget >= 0 &&
                     static_cast<std::size_t>(cr.alternateTarget) < c.world.creatures.size()) {
            cr.ai.engaged = 0u;
            auto &peer = c.world.creatures[static_cast<std::size_t>(cr.alternateTarget)];
            if (peer.ai.incoming > 0u)
              --peer.ai.incoming;
          }
        }
        for (std::size_t oi = 0; oi < c.world.creatures.size(); ++oi) {
          auto &other = c.world.creatures[oi];
          if (!other.ai.active)
            continue;
          if (other.ai.engaged != 0u) {
            if (other.ai.action == 10u && other.ai.target == crSlot) {
              other.ai.engaged = 0u;
              if (cr.ai.incoming > 0u)
                --cr.ai.incoming;
              commands.action(other, 15u);
            } else if (other.ai.action == 20u && other.alternateTarget == crSlot) {
              other.ai.engaged = 0u;
              if (cr.ai.incoming > 0u)
                --cr.ai.incoming;
              commands.action(other, 15u);
            }
          }
          if (other.ai.action == 8u && other.ai.target == crSlot) {
            other.ai.readiness = 0u;
            commands.action(other, 15u);
          }
        }
        if (cr.ai.action == 10u || cr.ai.action == 20u)
          commands.action(cr, 15u);
        // 1b. Exact 0x0051edf0: cancel friendly creatures targeting cr.
        for (std::size_t oi = 0; oi < c.world.creatures.size(); ++oi) {
          auto &other = c.world.creatures[oi];
          if (!isLiving(other))
            continue;
          const bool friendlyToCr =
              (static_cast<int>(other.ai.slot) == crSlot) ||
              (crOwner >= 0 && crOwner < 8 && other.ai.owner >= 0 && other.ai.owner < 8 &&
               c.world.relation[static_cast<std::size_t>(crOwner)]
                               [static_cast<std::size_t>(other.ai.owner)] != 0);
          if (!friendlyToCr)
            continue;
          if (other.ai.action == 20u && other.alternateTarget == crSlot) {
            if (other.ai.engaged != 0u) {
              other.ai.engaged = 0u;
              if (cr.ai.incoming > 0u)
                --cr.ai.incoming;
            }
            other.targetMovingAttacker = 0u;
            other.alternateTarget = -1;
          }
          if (other.ai.target != crSlot)
            continue;
          resetCombatIfActive(other);
        }
        // 2. Exact 0x0056ac60 / 0x0056aca3: reset cr itself.
        resetCombatIfActive(cr);
      }
    });
  }

  // Exact Chaos.exe 0x0056acf0..0x0056ad11 (FriendlyArmy) & 0x0056af88..0x0056b02d
  // (CanView = True): when two armies are mutually friendly and share vision, call
  // Creature::SetVisibleToOwner(cr, 1, otherOwner, 0) (0x00508ca0 -> visible = 30
  // plus transitive friendly+sharing owners) for every living creature of both armies.
  auto applySharedVisibilityPair = [&](const std::string &armyA, const std::string &armyB) {
    if (armyA.empty() || armyB.empty())
      return;
    const int ownerA = ensureArmyOwner(armyA);
    const int ownerB = ensureArmyOwner(armyB);
    if (ownerA < 0 || ownerA >= 8 || ownerB < 0 || ownerB >= 8 || ownerA == ownerB)
      return;
    session_.mutate([&](cs::Continuation &c) {
      if (!c.native.ownerVisibility)
        return;
      const auto &sharing = c.native.ownerVisibility->sharing;
      const auto uA = static_cast<std::size_t>(ownerA);
      const auto uB = static_cast<std::size_t>(ownerB);
      if (c.world.relation[uA][uB] == 0 && c.world.relation[uB][uA] == 0)
        return;
      if (!sharing[uA][uB] && !sharing[uB][uA])
        return;
      auto setVisibleWithShare = [&](cs::model::AutonomousCreature &cr, std::size_t observer) {
        cr.ai.visible[observer] = 30;
        for (std::size_t k = 0; k < 8u; ++k) {
          if (c.world.relation[observer][k] != 0 && sharing[observer][k])
            cr.ai.visible[k] = 30;
        }
      };
      for (auto &cr : c.world.creatures) {
        if (!isLiving(cr))
          continue;
        if (cr.ai.owner == ownerA)
          setVisibleWithShare(cr, uB);
        if (cr.ai.owner == ownerB)
          setVisibleWithShare(cr, uA);
      }
    });
  };
  if (!dip.diplomacyArmy.empty() && !dip.friendlyArmy.empty())
    applySharedVisibilityPair(dip.diplomacyArmy, dip.friendlyArmy);
  if (!dip.diplomacyArmy.empty() && !dip.viewArmy.empty() && dip.canView.value_or(false))
    applySharedVisibilityPair(dip.diplomacyArmy, dip.viewArmy);

  if (!dip.diplomacyCharacter.empty() && !dip.newArmy.empty()) {
    if (auto *actor = findActorMutable(dip.diplomacyCharacter)) {
      const int newOwner = ensureArmyOwner(dip.newArmy);
      actor->army = dip.newArmy;
      actor->owner = newOwner;
      session_.mutate([&](cs::Continuation &c) {
        if (actor->slot < c.world.creatures.size()) {
          // Never reassign the owner of an active owner-planner commander slot
          // (slot 0 player wizard or slot 1 rival planner), which would violate
          // regionalDanger->inputs.commander[owner] owner parity.
          const bool pinnedCommander =
              actor->slot == 0u ||
              (c.native.ownerPlanner && actor->slot == c.native.ownerPlanner->actor);
          if (!pinnedCommander) {
            const int prevOwner = c.world.creatures[actor->slot].ai.owner;
            c.world.creatures[actor->slot].ai.owner = newOwner;
            if (c.native.regionalDanger && prevOwner >= 0 && prevOwner < 8 &&
                prevOwner != newOwner &&
                c.native.regionalDanger->inputs.commander[static_cast<std::size_t>(prevOwner)] ==
                    int(actor->slot)) {
              c.native.regionalDanger->inputs.commander[static_cast<std::size_t>(prevOwner)] = -1;
            }
            syncMixedSummonSource(c, actor->slot);
          }
        }
      });
    }
  }
}

std::int64_t CampaignMissionSession::scaledTotalExperience() const {
  if (totalExperience_ <= 0)
    return totalExperience_;
  return static_cast<std::int64_t>(game::scaleExperienceReward(
      static_cast<std::uint64_t>(totalExperience_), profile_.difficulty));
}

std::int64_t CampaignMissionSession::maxRegionExperience() const {
  const auto diff = static_cast<std::uint32_t>(profile_.difficulty);
  std::int64_t total = 0;
  for (const auto &ev : runner_.script().events) {
    if (!ev.valid || ev.type != assets::ScenarioEventType::experience)
      continue;
    if (!game::pe32ScenarioDifficultyAllows(
            diff, ev.minimumDifficulty.value_or(-1),
            ev.maximumDifficulty.value_or(-1))) {
      continue;
    }
    const std::int32_t pts = ev.experience.experiencePoints.value_or(0);
    if (pts > 0)
      total += static_cast<std::int64_t>(pts);
  }
  return total;
}

game::Pe32CampaignRating CampaignMissionSession::pe32MissionRating() const {
  game::Pe32CampaignRating rating;
  if (outcome_ != MissionOutcome::victory)
    return rating;
  const auto clampI32 = [](std::int64_t v) -> std::int32_t {
    if (v <= 0)
      return 0;
    if (v > static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max()))
      return std::numeric_limits<std::int32_t>::max();
    return static_cast<std::int32_t>(v);
  };
  rating.recordVictory(clampI32(maxRegionExperience()),
                       clampI32(totalExperience_),
                       static_cast<std::uint32_t>(profile_.difficulty));
  return rating;
}

void CampaignMissionSession::applyExperience(const game::ScenarioExperienceAction &xp) {
  ++stats_.experienceAwards;
  totalExperience_ += xp.points;
  if (xp.points != 0) {
    rewardHistory_.push_back(
        {runner_.elapsedTicks(), MissionRewardKind::experience, xp.points,
         (xp.points > 0 ? "+" : "") + std::to_string(xp.points) + " XP"});
  }
  // Exact Chaos.exe 0x0049d7b0..0x0049d860 (SpawnFloatingXpDigits):
  // Positive XP awards in [1, 999] spawn 1/2/3 EffectType 0x52 (ET 82)
  // floating digit effects (spellId 85..87) that hold EffectManager slots
  // for 24 ticks (matching Effect::Update slot recycling in subsequent casts).
  if (xp.points > 0 && xp.points < 1000) {
    const unsigned digits =
        xp.points < 10 ? 1u : (xp.points < 100 ? 2u : 3u);
    session_.mutate([&](cs::Continuation &mut) {
      if (!mut.native.wizards || !mut.native.wizards->economy.originalRules)
        return;
      auto &ws = *mut.native.wizards;
      for (unsigned d = 0u; d < digits; ++d) {
        if (pe32DynamicEffectPoolUsed(ws, mut.native.tick, &mut) >= 1875u)
          break;
        unsigned slot = ws.effects.size();
        for (unsigned j = 0u; j < ws.effects.size(); ++j) {
          if (!ws.effects[j].active && !isPe32EffectSlotBusy(mut, j)) {
            slot = j;
            break;
          }
        }
        if (slot == ws.effects.size()) {
          if (ws.effects.size() >= ws.effectCapacity)
            break;
          ws.effects.emplace_back();
        }
        auto &ef = ws.effects[slot];
        const unsigned gen = ef.generation;
        ef = cs::NativeWizardEffect{};
        ef.generation = gen ? gen + 1u : 1u;
        ef.active = true;
        ef.spell = 85u + d;
        ef.placement.type = 0x52u;
        ef.movement.candidate = reconstruction::NoCreature;
        cs::NativeExtendedEffect ex{};
        ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
        ex.resolved = true;
        ex.source = UINT32_MAX;
        ex.target = UINT32_MAX;
        ex.owner = 0u;
        if (!mut.world.creatures.empty()) {
          ex.origin = mut.world.creatures[0].ai.position;
          ex.aim = mut.world.creatures[0].ai.position;
        }
        ex.pulseInterval = 1u;
        ex.hopsRemaining = 0x52u;
        ex.remainingTicks = 23u;
        ef.extended = std::move(ex);
      }
    });
  }
  // Exact Chaos.exe 0x0056b3c8 (ExecuteExperience ItemGained +0x3d0):
  // Shipped CelticScript2 EVENT_40 (ItemGained=2 Tincal) and CelticScript4 EVENT_43
  // (ItemGained=9 Clover) store direct ingredient indices 0..20, while 0x0056b3d3
  // subtracts 0x61 (97) for artefact-space ingredient IDs 97..117.
  if (xp.itemGained) {
    const std::int32_t rawId = *xp.itemGained;
    if (rawId >= 0 && rawId < 21) {
      awardIngredient(static_cast<std::uint32_t>(rawId));
    } else if (rawId >= 97 && rawId <= 117) {
      awardIngredient(static_cast<std::uint32_t>(rawId - 97));
    } else if (rawId > 0) {
      grantItem(rawId);
    }
  }
}

void CampaignMissionSession::applyAction(const game::ScenarioAction &action) {
  switch (action.type) {
  case assets::ScenarioEventType::deployment:
    applyDeployment(std::get<game::ScenarioDeploymentAction>(action.payload));
    break;
  case assets::ScenarioEventType::trap:
    applyTrap(std::get<game::ScenarioTrapAction>(action.payload));
    break;
  case assets::ScenarioEventType::command:
    applyCommand(action.eventId, std::get<game::ScenarioCommandAction>(action.payload));
    break;
  case assets::ScenarioEventType::diplomacy:
    applyDiplomacy(std::get<game::ScenarioDiplomacyAction>(action.payload));
    break;
  case assets::ScenarioEventType::experience:
    applyExperience(std::get<game::ScenarioExperienceAction>(action.payload));
    break;
  case assets::ScenarioEventType::portal:
    applyPortal(action.eventId, std::get<game::ScenarioPortalAction>(action.payload));
    break;
  case assets::ScenarioEventType::dialogue:
    applyDialogue(action, std::get<game::ScenarioDialogueAction>(action.payload));
    break;
  case assets::ScenarioEventType::flag:
    ++stats_.flagsSet;
    break;
  case assets::ScenarioEventType::none:
  case assets::ScenarioEventType::unknown:
    break;
  }
}

} // namespace mnm::encounter
