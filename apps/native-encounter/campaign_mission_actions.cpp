#include "campaign_mission_internal.hpp"
#include "../../game/simulation/pe32_spell_ai_scoring.hpp"
#include "../../game/simulation/pe32_spell_handlers.hpp"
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
  sin.motionSpeed =
      wiz.ai.type < profile.native.types.size() &&
              profile.native.types[wiz.ai.type].scalar.type_3c > 0
          ? int(profile.native.types[wiz.ai.type].scalar.type_3c)
          : 720;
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

void CampaignMissionSession::advancePendingInteractions() {
  if (pendingInteractions_.empty())
    return;
  const std::uint32_t simTick = session_.tick();
  // Exact PE32 owner_campaign_interaction.cpp:287 periodic re-issue cadence.
  const bool periodic = (simTick % 20u) == 0u;

  std::vector<MissionPendingInteraction> nextQueue;
  nextQueue.reserve(pendingInteractions_.size());
  for (auto &pi : pendingInteractions_) {
    auto *actor = findActorMutable(pi.actorName);
    if (!actor || actor->exited)
      continue;
    const auto &cont = session_.continuation();
    if (actor->slot >= cont.world.creatures.size() ||
        !isLiving(cont.world.creatures[actor->slot]))
      continue;
    ++pi.ticksElapsed;
    if (pi.remainingTicks <= 0)
      continue;
    --pi.remainingTicks;

    const auto &a = cont.world.creatures[actor->slot];
    const auto dims = cont.world.dimensions;
    cs::model::Cell goalCell = pi.destination;
    bool goalValid = pi.hasDestination;

    if (!pi.targetActorName.empty()) {
      const auto *tgt = findActor(pi.targetActorName);
      if (!tgt || tgt->exited || tgt->slot >= cont.world.creatures.size() ||
          !isLiving(cont.world.creatures[tgt->slot])) {
        continue;
      }
      goalCell = cont.world.creatures[tgt->slot].ai.position;
      goalValid = true;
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
      if (!foundObj)
        continue;
      goalValid = true;
    }

    const int octDist =
        goalValid ? cs::model::creatureDistance(a.ai.position, goalCell, dims) : 0;
    const bool stoppedAtDest =
        pi.hasDestination && (a.ai.position == pi.destination) && (a.ai.motion == 0u);
    const int threshold =
        !pi.targetActorName.empty() ? std::max(4, pi.arrivalRange) : 4;
    const bool arrived = !goalValid || stoppedAtDest || (octDist < threshold);

    if (arrived) {
      session_.mutateWithCommands([&](cs::Continuation &mut,
                                      cs::model::OwnedCreatureCommands &commands) {
        if (actor->slot < mut.world.creatures.size()) {
          auto &ma = mut.world.creatures[actor->slot];
          if (isLiving(ma) && ma.ai.motion != 0u)
            commands.reset(ma);
        }
      });
      (void)executeInteractionAction(pi);
      continue;
    }

    if (periodic) {
      const bool targetMoved =
          !pi.hasDestination ||
          cs::model::creatureDistance(pi.destination, goalCell, dims) >= 10;
      const bool stalled = (a.ai.motion == 0u);
      if (targetMoved || stalled) {
        const auto stand = findLegalStandNear(cont, a, goalCell, a.ai.flying != 0);
        if (stand) {
          pi.destination = *stand;
          pi.hasDestination = true;
          session_.mutateWithCommands([&](cs::Continuation &mut,
                                          cs::model::OwnedCreatureCommands &commands) {
            if (actor->slot < mut.world.creatures.size()) {
              auto &ma = mut.world.creatures[actor->slot];
              if (isLiving(ma) && !ma.block7c && !ma.block71c && !ma.block723)
                commands.move(ma, *stand);
            }
          });
        }
      }
    }
    nextQueue.push_back(std::move(pi));
  }
  pendingInteractions_ = std::move(nextQueue);
}

bool CampaignMissionSession::applyArtefactInteractionCommand(
    const game::ScenarioCommandAction &cmd, const MissionActorBinding *actor,
    const std::string &destTypeUpper) {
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
  pi.actorName = actor->name;
  pi.remainingTicks = 300;
  pi.arrivalRange = 10;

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
    return true;
  }

  // Replace any stale pending interaction for the same actor and begin travel.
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

void CampaignMissionSession::applyMoveCommand(
    const game::ScenarioCommandAction &cmd, const MissionActorBinding *actor,
    const std::string &destTypeUpper) {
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
    return;
  const auto arenaGoal = config_.coordTransform.toArena(*destScript, c.world.dimensions.z);
  // For LOCATION move commands (e.g. Celtic R4 EVENT_61 C4ALLFaun -> CV0 PoP),
  // target the exact authored destination cell even if another friendly creature
  // currently occupies it so the movement engine naturally displaces them.
  std::optional<cs::model::Cell> stand;
  if (destTypeUpper == "LOCATION" &&
      arenaGoal.x >= 0 && arenaGoal.x < c.world.dimensions.x &&
      arenaGoal.y >= 0 && arenaGoal.y < c.world.dimensions.y &&
      arenaGoal.z >= 0 && arenaGoal.z < c.world.dimensions.z) {
    stand = arenaGoal;
  }
  if (!stand) {
    stand = findLegalStandNear(c, c.world.creatures[actor->slot], arenaGoal,
                               c.world.creatures[actor->slot].ai.flying != 0);
  }
  if (stand && issueActorMoveOrder(session_, *actor, *stand))
    ++stats_.commandsIssued;
}

void CampaignMissionSession::applyCommand(const game::ScenarioCommandAction &cmd) {
  auto *actor = findActorMutable(cmd.commandCharacter);
  if (!actor || actor->exited)
    return;
  const auto &c = session_.continuation();
  if (actor->slot >= c.world.creatures.size() || !isLiving(c.world.creatures[actor->slot]))
    return;

  const std::string destTypeUpper = toUpperAscii(cmd.destinationType);
  if (cmd.spellToCast && *cmd.spellToCast > 0 && actor->isWizard) {
    applyScriptedWizardCast(cmd, actor);
    return;
  }
  if (applyArtefactInteractionCommand(cmd, actor, destTypeUpper))
    return;
  if (applyAttackCommand(cmd, actor))
    return;
  applyMoveCommand(cmd, actor, destTypeUpper);
}

void CampaignMissionSession::applyDiplomacy(const game::ScenarioDiplomacyAction &dip) {
  ++stats_.diplomacyUpdates;
  syncDiplomacyToSession();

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
    applyCommand(std::get<game::ScenarioCommandAction>(action.payload));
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
