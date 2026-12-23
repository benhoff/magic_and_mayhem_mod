#include "campaign_mission_internal.hpp"
#include "../../game/simulation/pe32_los_projectile.hpp"
#include "../../game/simulation/pe32_spell_ai_scoring.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include "../../reconstruction/rendering/effect_placement.hpp"
#include "../../reconstruction/rendering/effect_trajectory_initializer.hpp"
#include "../command-session/native_facing.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include "../command-session/native_regional.hpp"
#include "../command-session/native_regional_graph.hpp"
#include "species.hpp"
#include "spell_catalog.hpp"
#include <algorithm>
#include <cstring>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace mnm::encounter {
using namespace mission_detail;

void CampaignMissionSession::applyDeployment(const game::ScenarioDeploymentAction &dep) {
  const int owner = ensureArmyOwner(dep.army.empty() ? dep.characterName : dep.army);
  const bool isWiz = dep.wizard || (dep.creatureType && *dep.creatureType == 0);
  const unsigned requestedSpecies =
      isWiz ? 0u : (dep.creatureType && *dep.creatureType > 0 ? unsigned(*dep.creatureType) : 10u);

  // Determine target script position.
  // Exact Chaos.exe EVT DEPLOYMENT: when a named DeploymentLocation does not
  // exist on the generated region map (e.g. an unselected Random section such
  // as GM12/GL10), skip spawning rather than falling back to (5, 5, 2).
  if (!dep.locationName.empty() && !dep.resolvedLocation &&
      dep.deployNextToCharacter.empty()) {
    return;
  }
  game::Point scriptPos{5, 5, 2};
  if (dep.resolvedLocation) {
    scriptPos = *dep.resolvedLocation;
  } else if (!dep.deployNextToCharacter.empty()) {
    if (const auto *other = findActor(dep.deployNextToCharacter))
      scriptPos = other->lastScriptPosition;
  }

  unsigned chosenSlot = UINT32_MAX;
  std::uint32_t chosenGen = 0;
  cs::model::Cell placedCell{};

  session_.mutateWithCommands([&](cs::Continuation &c,
                                  cs::model::OwnedCreatureCommands &commands) {
    // Handle standalone deployed artefact even if no creature is spawned.
    if (dep.deployedArtefact && *dep.deployedArtefact > 0) {
      const auto arenaPos = config_.coordTransform.toArena(scriptPos, c.world.dimensions.z);
      const auto artId = static_cast<unsigned>(*dep.deployedArtefact);
      if (artId >= 97u && artId <= 117u && c.native.wizards) {
        cs::NativeMapItem item;
        item.position = arenaPos;
        item.active = true;
        item.kind = cs::NativeMapItemKind::ingredient;
        item.itemId = artId - 97u;
        c.native.wizards->strategic.items.push_back(item);
      } else {
        cs::NativeWorldObject obj;
        obj.active = true;
        obj.objectType = artId;
        obj.category = cs::NativeWorldObjectKind::manaArtifact;
        obj.position = arenaPos;
        obj.owner = owner;
        encounter::addWorldObject(c, obj);
      }
    }

    if (dep.characterName.empty() && !dep.creatureType && !dep.wizard)
      return;

    const unsigned firstCreatureSlot =
        (c.native.wizards && !c.native.wizards->controllers.empty())
            ? unsigned(c.native.wizards->controllers.size())
            : 2u;
    // Pick slot:
    // - Player wizard re-deployment (e.g. GreekScript4 "Deploy Cornelius") reuses slot 0.
    // - Rival wizard deployment matches a dormant controller slot (1..firstCreatureSlot-1)
    //   already owned by this army, preserving the owner-planner commander invariant.
    // - Additional wizards (e.g. third-army NPC wizards without a controller slot) and all
    //   creatures use free slots >= firstCreatureSlot.
    if (isWiz && owner == 0 && !dep.characterName.empty() &&
        eqIgnoreCase(dep.characterName, config_.playerName)) {
      chosenSlot = 0u;
    } else if (isWiz && c.native.wizards) {
      for (const auto &ctrl : c.native.wizards->controllers) {
        if (ctrl.actor > 0 && ctrl.actor < c.world.creatures.size() &&
            c.world.creatures[ctrl.actor].ai.owner == owner &&
            !c.world.creatures[ctrl.actor].ai.active) {
          chosenSlot = ctrl.actor;
          break;
        }
      }
      if (chosenSlot == UINT32_MAX && !dep.characterName.empty()) {
        if (const auto *existing = findActor(dep.characterName);
            existing && existing->isWizard && existing->slot > 0 &&
            existing->slot < firstCreatureSlot &&
            existing->slot < c.world.creatures.size() &&
            c.world.creatures[existing->slot].ai.owner == owner) {
          chosenSlot = existing->slot;
        }
      }
    }
    if (chosenSlot == UINT32_MAX) {
      auto canUseCreatureSlot = [&](unsigned s) {
        if (c.native.ownerPlanner) {
          const auto &primary = *c.native.ownerPlanner;
          if (primary.actor == s ||
              std::find(primary.members.begin(), primary.members.end(), s) !=
                  primary.members.end()) {
            return false;
          }
        }
        if (!isWiz && c.native.worldSummonGenerations &&
            s < c.native.worldSummonGenerations->size() &&
            (*c.native.worldSummonGenerations)[s] == 0u) {
          return false;
        }
        return true;
      };
      // Reuse an existing active slot when a script re-deploys / difficulty-overrides
      // the same named non-wizard character (e.g. CelticScript1 EVENT_5 + EVENT_24 Redcap2_1).
      if (!isWiz && !dep.characterName.empty()) {
        if (const auto *existing = findActor(dep.characterName);
            existing && !existing->isWizard &&
            existing->slot >= firstCreatureSlot &&
            existing->slot < c.world.creatures.size() &&
            c.world.creatures[existing->slot].ai.active &&
            canUseCreatureSlot(existing->slot)) {
          chosenSlot = existing->slot;
        }
      }
      // Find dormant slot >= firstCreatureSlot first, else recycle a dead slot.
      if (chosenSlot == UINT32_MAX) {
        for (unsigned s = firstCreatureSlot; s < c.world.creatures.size(); ++s) {
          if (!c.world.creatures[s].ai.active && canUseCreatureSlot(s)) {
            chosenSlot = s;
            break;
          }
        }
      }
      if (chosenSlot == UINT32_MAX) {
        for (unsigned s = firstCreatureSlot; s < c.world.creatures.size(); ++s) {
          if (c.world.creatures[s].ai.health == 0 && canUseCreatureSlot(s)) {
            chosenSlot = s;
            break;
          }
        }
      }
    }
    if (chosenSlot == UINT32_MAX)
      return;

    auto &actor = c.world.creatures[chosenSlot];
    const bool reusingActiveActor = actor.ai.active;
    cs::NativeCreatureGeometry geom(c, profile_.native);
    if (actor.ai.active)
      geom.reserve(actor, actor.ai.position, false);

    unsigned effectiveSpecies = requestedSpecies;
    if (!isWiz) {
      if (!profile_.dynamicSpecies.count(effectiveSpecies)) {
        // Fallback to first loaded species in profile if a campaign script names
        // a species not bundled into a bounded test fixture.
        if (!profile_.dynamicSpecies.empty())
          effectiveSpecies = profile_.dynamicSpecies.begin()->first;
        else
          return;
      }
      if (!reusingActiveActor && cs::isOrdinaryCombatType(effectiveSpecies) &&
          chosenSlot < c.generations.size() && chosenSlot >= firstCreatureSlot) {
        ++c.generations[chosenSlot];
      }
      chosenGen = chosenSlot < c.generations.size() ? c.generations[chosenSlot] : 1u;
      const auto &sp = profile_.dynamicSpecies.at(effectiveSpecies);
      applyLoadedSpeciesToActor(c, chosenSlot, owner, sp);
      if (c.native.ownerVisibility &&
          chosenSlot < c.native.ownerVisibility->definitions.size()) {
        c.native.ownerVisibility->definitions[chosenSlot] = sp.sight;
        const auto &sharing = c.native.ownerVisibility->sharing;
        const unsigned actorOwner = static_cast<unsigned>(owner);
        for (unsigned observer = 0; observer < 8u; ++observer) {
          actor.ai.visible[observer] =
              (observer == actorOwner ||
               (c.world.relation[actorOwner][observer] &&
                sharing[actorOwner][observer]))
                  ? 30
                  : 0;
        }
      }
      resetCombatSlot(c, chosenSlot, sp.maximumHealth);
    } else {
      chosenGen = chosenSlot < c.generations.size() ? c.generations[chosenSlot] : 1u;
      const bool existingControllerSlot = chosenSlot < firstCreatureSlot;
      const unsigned preservedMaxHealth = actor.ai.maximumHealth;
      const auto preservedHth = actor.ai.hth;
      const auto &wizTemplate = c.world.creatures[0];
      const auto &wizDef = profile_.native.types.at(0);
      actor.ai.slot = chosenSlot;
      actor.ai.owner = owner;
      actor.ai.type = 0;
      actor.ai.kind = 0;
      actor.width = static_cast<unsigned>(wizDef.width);
      actor.height = static_cast<unsigned>(wizDef.height);
      actor.movementKind = static_cast<unsigned>(wizDef.movementKind);
      actor.aimXY = actor.width == 1 ? 16 : 32;
      actor.aimZ = int(actor.height) * 8;
      actor.flag104 = wizTemplate.flag104;
      actor.formCapability = wizTemplate.formCapability;
      actor.block723 = wizTemplate.block723;
      actor.rangedDistance = wizTemplate.rangedDistance;
      actor.specialVision = 0u;
      actor.ai.flying = 0;
      actor.ai.physical = 0u;
      actor.ai.ranged = wizTemplate.ai.ranged;
      actor.ai.bravery = wizTemplate.ai.bravery;
      actor.ai.hth = existingControllerSlot ? preservedHth : wizTemplate.ai.hth;
      actor.ai.enemyRadius = wizTemplate.ai.enemyRadius;
      actor.ai.allyRadius = wizTemplate.ai.allyRadius;
      actor.ai.retaliateThreshold = wizTemplate.ai.retaliateThreshold;
      // Preserve immutable profile maximumHealth on wizard controller slots
      // (required by validateNativeWizardConfiguration on subsequent commands).
      if (existingControllerSlot && preservedMaxHealth > 0u) {
        actor.ai.maximumHealth = preservedMaxHealth;
      } else {
        actor.ai.maximumHealth = std::max(100u, actor.ai.maximumHealth);
      }
      if (existingControllerSlot && chosenSlot < c.execution.size() &&
          chosenSlot < c.maintenance.size() && c.maintenance[chosenSlot].status821 == 0u) {
        c.execution[chosenSlot].valueScale8ed = profile_.wizardBaseCombatRating(chosenSlot);
      }
      actor.ai.health = actor.ai.maximumHealth;
      if (c.native.ownerVisibility &&
          chosenSlot < c.native.ownerVisibility->definitions.size() &&
          !c.native.ownerVisibility->definitions.empty()) {
        c.native.ownerVisibility->definitions[chosenSlot] =
            c.native.ownerVisibility->definitions[0];
        const auto &sharing = c.native.ownerVisibility->sharing;
        const unsigned actorOwner = static_cast<unsigned>(owner);
        for (unsigned observer = 0; observer < 8u; ++observer) {
          actor.ai.visible[observer] =
              (observer == actorOwner ||
               (c.world.relation[actorOwner][observer] &&
                sharing[actorOwner][observer]))
                  ? 30
                  : 0;
        }
      }
      resetCombatSlot(c, chosenSlot, actor.ai.maximumHealth);
      if (existingControllerSlot && owner >= 0 &&
          unsigned(owner) < c.environment.ownerController.size()) {
        c.environment.ownerController[unsigned(owner)] = int(chosenSlot);
      }
      if (chosenSlot >= firstCreatureSlot) {
        if (c.native.worldSummonGenerations &&
            chosenSlot < c.native.worldSummonGenerations->size()) {
          (*c.native.worldSummonGenerations)[chosenSlot] = 0u;
        }
        if (c.native.wizards && chosenSlot < c.native.wizards->usedSummonSlots.size()) {
          c.native.wizards->usedSummonSlots[chosenSlot] = 0u;
        }
        syncMixedSummonSource(c, chosenSlot);
      }
    }

    if (chosenSlot < c.native.animation.size())
      c.native.animation[chosenSlot] = {};
    if (chosenSlot < c.actions.motion.size()) {
      const unsigned dir = c.actions.motion[chosenSlot].direction;
      c.actions.motion[chosenSlot] = {};
      c.actions.motion[chosenSlot].direction = dir;
    }

    if (isWiz && dep.initialMana && *dep.initialMana >= 0 && c.native.wizards &&
        chosenSlot < c.native.wizards->admission.resource.size()) {
      unsigned maxMana = 0u;
      for (const auto &ctrl : c.native.wizards->controllers) {
        if (ctrl.actor == chosenSlot) {
          maxMana = ctrl.maximumMana;
          break;
        }
      }
      // Exact Chaos.exe EVT DEPLOYMENT InitialMana: percentage (0..100) of wizard MaxMana
      // (e.g. MedievalScript16 EVENT_20 ChaosOverlord MaxMana=1000 InitialMana=50 -> 500).
      const unsigned scaledMana = static_cast<unsigned>(
          (std::uint64_t(maxMana) * std::uint64_t(*dep.initialMana)) / 100u);
      const unsigned boundedMana = std::min(scaledMana, maxMana);
      c.native.wizards->admission.resource[chosenSlot] = boundedMana * 256u;
    }
    // Exact Chaos.exe EVT DEPLOYMENT status setters (0x00568e09..0x00568e62):
    // +0x374 Invisibility -> +0x8c (specialVision), +0x378 Bloodlust -> +0x94 (timer94),
    // +0x37c IronSkin -> +0x90 (mitigation90), +0x380 Haste -> +0x778 (status778),
    // +0x384 InitialPoison -> +0x8d5 (status8d5).
    if (dep.invisibilityTicks && *dep.invisibilityTicks > 0)
      actor.specialVision = static_cast<unsigned>(*dep.invisibilityTicks);
    if (dep.bloodlustTicks && *dep.bloodlustTicks > 0) {
      actor.ai.bloodLust = true;
      if (chosenSlot < c.maintenance.size())
        c.maintenance[chosenSlot].timer94 = static_cast<unsigned>(*dep.bloodlustTicks);
    }
    if (dep.ironSkinTicks && *dep.ironSkinTicks > 0) {
      if (chosenSlot < c.execution.size())
        c.execution[chosenSlot].mitigation90 = static_cast<unsigned>(*dep.ironSkinTicks);
    }
    if (dep.hasteTicks && *dep.hasteTicks > 0) {
      if (chosenSlot < c.maintenance.size())
        c.maintenance[chosenSlot].status778 = static_cast<unsigned>(*dep.hasteTicks);
    }
    if (dep.initialPoison && *dep.initialPoison > 0) {
      if (chosenSlot < c.maintenance.size())
        c.maintenance[chosenSlot].status8d5 = static_cast<unsigned>(*dep.initialPoison);
    }
    if (dep.undead)
      actor.ai.physical = 1u;

    // Apply scripted deployment AI directives (exact Chaos.exe 0x005690bb & 0x00569169..0x005691d9):
    // +0x3ac Guard -> +0x704 flag704 (also gates Brain::RegisterCreature 0x004165de) and
    // defaults +0xbef fearBias = 5; explicit non-zero +0x3c0 Aggression overrides fearBias;
    // +0x3b0 WanderRange -> +0xbdb roamRange, +0x3b8 WanderDistance -> +0xbe3 roamAnnulus,
    // +0x3bc WanderDelay -> +0xbe7 roamInterval; guard without WanderRange keeps roamRange = 0.
    actor.ai.flag704 = (!isWiz && dep.guard) ? 1u : 0u;
    if (chosenSlot < c.execution.size()) {
      auto &exec = c.execution[chosenSlot];
      exec.fearBias = (!isWiz && dep.guard) ? 5 : 0;
      if (dep.wanderRange && *dep.wanderRange != 0) {
        exec.roamRange = std::clamp(*dep.wanderRange, 0, 64);
      } else if (dep.guard) {
        exec.roamRange = 0;
      }
      if (dep.wanderDistance && *dep.wanderDistance != 0) {
        exec.roamAnnulus = std::clamp(*dep.wanderDistance, 0, 64);
      }
      if (dep.wanderDelay && *dep.wanderDelay != 0) {
        exec.roamInterval = std::clamp(*dep.wanderDelay, 0, 1000);
      }
      if (dep.aggression && *dep.aggression != 0) {
        exec.fearBias = *dep.aggression;
      }
    }

    const auto arenaTarget = config_.coordTransform.toArena(scriptPos, c.world.dimensions.z);
    const auto stand = findLegalStandNear(c, actor, arenaTarget, actor.ai.flying != 0);
    if (!stand) {
      actor.ai.active = false;
      actor.ai.health = 0;
      chosenSlot = UINT32_MAX;
      return;
    }
    actor.ai.active = true;
    actor.ai.position = *stand;
    actor.ai.home = *stand;
    actor.destination = *stand;
    actor.chosenDestination = *stand;
    if (!c.native.regions.empty()) {
      int bestReg = -1;
      int bestDist = INT32_MAX;
      for (std::size_t ri = 0; ri < c.native.regions.size(); ++ri) {
        const int d =
            cs::model::creatureDistance(*stand, c.native.regions[ri].position, c.world.dimensions);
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
    // Exact Chaos.exe Creature::Spawn initial facing (0x00506ac0..0x00506bcc):
    // wizards and creatures without a living owner wizard face direction 3 (SE);
    // creatures with a living owner wizard face toward their owner wizard (0x00508250).
    if (chosenSlot < c.actions.motion.size() && chosenSlot < c.execution.size()) {
      unsigned initDir = 3u;
      if (!isWiz && c.native.wizards) {
        for (const auto &ctrl : c.native.wizards->controllers) {
          if (ctrl.actor < c.world.creatures.size()) {
            const auto &wiz = c.world.creatures[ctrl.actor];
            if (wiz.ai.active && wiz.ai.health > 0u && wiz.ai.owner == owner) {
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
      c.actions.motion[chosenSlot].direction = initDir;
      c.execution[chosenSlot].animationFacing =
          (initDir - 2u * profile_.native.cameraTurn) & 7u;
    }
    commands.reset(actor);
    placedCell = *stand;

    const bool plannerSummonEligible =
        !isWiz && cs::isOrdinaryCombatType(actor.ai.type) && actor.ai.kind == 1;
    if (plannerSummonEligible && chosenSlot >= firstCreatureSlot) {
      if (c.native.worldSummonGenerations && chosenSlot < c.native.worldSummonGenerations->size()) {
        (*c.native.worldSummonGenerations)[chosenSlot] = chosenGen;
      }
      if (c.native.wizards && chosenSlot < c.native.wizards->usedSummonSlots.size()) {
        c.native.wizards->usedSummonSlots[chosenSlot] = 1u;
      }
      syncMixedSummonSource(c, chosenSlot);
    } else if (chosenSlot >= firstCreatureSlot) {
      if (c.native.worldSummonGenerations && chosenSlot < c.native.worldSummonGenerations->size()) {
        (*c.native.worldSummonGenerations)[chosenSlot] = 0u;
      }
      if (c.native.wizards && chosenSlot < c.native.wizards->usedSummonSlots.size()) {
        c.native.wizards->usedSummonSlots[chosenSlot] = 0u;
      }
      syncMixedSummonSource(c, chosenSlot);
    } else if (c.native.ownerSources) {
      cs::updateNativeWorldPlannerSources(c);
    }

    // Exact Chaos.exe EVT DEPLOYMENT Rank promotion (LORD +50%, KING +100% HP/MR/combat)
    // runs after slot/summon registration and before InitialHealth % scaling
    // (e.g. Galahad Rank=LORD + InitialHealth=75 -> 337/450).
    if (!isWiz && !dep.rank.empty()) {
      if (eqIgnoreCase(dep.rank, "LORD")) {
        grantPe32TrapPromotion(c, profile_, {chosenSlot, chosenGen},
                               game::Pe32TrapPromotion::Lord);
      } else if (eqIgnoreCase(dep.rank, "KING")) {
        grantPe32TrapPromotion(c, profile_, {chosenSlot, chosenGen},
                               game::Pe32TrapPromotion::King);
      }
    }
    if (dep.initialHealth && *dep.initialHealth > 0) {
      // Exact Chaos.exe 0x005692d0..0x00569302: EVT DEPLOYMENT InitialHealth is
      // a percentage of GetMaxHealth() (including values > 100%, e.g. Giant 140% = 588).
      // Preserve actor.ai.maximumHealth so profile/rank invariants and selectEnemy
      // aggro-range scaling (health / maximumHealth) match PE32.
      const unsigned scaledHp = std::max(
          1u, static_cast<unsigned>(
                  (std::uint64_t(actor.ai.maximumHealth) *
                   std::uint64_t(*dep.initialHealth)) /
                  100u));
      actor.ai.health = scaledHp;
    }
  });

  if (chosenSlot != UINT32_MAX) {
    ++stats_.deploymentsExecuted;
    const std::string actorName =
        dep.characterName.empty() ? ("Unit_" + std::to_string(chosenSlot)) : dep.characterName;
    if (auto *existing = findActorMutable(actorName)) {
      existing->slot = chosenSlot;
      existing->generation = chosenGen;
      existing->owner = owner;
      existing->army = dep.army.empty() ? existing->army : dep.army;
      existing->speciesId = static_cast<std::int32_t>(requestedSpecies);
      existing->isWizard = isWiz;
      existing->keyCharacter = dep.keyCharacter;
      existing->guard = dep.guard;
      existing->exited = false;
      existing->artefacts = dep.artefacts;
      existing->lastArenaPosition = placedCell;
      existing->lastScriptPosition = scriptPos;
    } else {
      MissionActorBinding b;
      b.name = actorName;
      b.army = dep.army.empty() ? actorName : dep.army;
      b.slot = chosenSlot;
      b.generation = chosenGen;
      b.owner = owner;
      b.speciesId = static_cast<std::int32_t>(requestedSpecies);
      b.isWizard = isWiz;
      b.keyCharacter = dep.keyCharacter;
      b.guard = dep.guard;
      b.artefacts = dep.artefacts;
      b.lastArenaPosition = placedCell;
      b.lastScriptPosition = scriptPos;
      actors_.push_back(std::move(b));
    }
  }
}

void CampaignMissionSession::applyTrap(const game::ScenarioTrapAction &trap) {
  ++stats_.trapsExecuted;
  const auto terrainEventKind = trap.pe32TerrainEvent();
  const bool isTerrainTrap =
      terrainEventKind != game::Pe32TrapTerrainEvent::None || trap.createdTerrain.has_value();

  // Route DESTRUCTION / COLLAPSE / CREATION traps targeting registered doors/gates through
  // DoorGateSystem first so state transitions, events, and 3D terrain deltas stay synced.
  if (isTerrainTrap && !doors_.doors().empty()) {
    game::ScenarioTrapAction arenaTrap = trap;
    if (arenaTrap.resolvedTargetLocation) {
      const auto dims = session_.continuation().world.dimensions;
      const auto arenaCell =
          config_.coordTransform.toArena(*arenaTrap.resolvedTargetLocation, dims.z);
      arenaTrap.resolvedTargetLocation = {arenaCell.x, arenaCell.y, arenaCell.z};
    }
    game::DoorStepResult doorStep;
    if (doors_.applyScenarioTrap(arenaTrap, &doorStep) > 0u) {
      applyDoorStepResult(doorStep);
      return;
    }
  }

  bool terrainEdited = false;

  session_.mutateWithCommands(
      [&](cs::Continuation &c, cs::model::OwnedCreatureCommands &commands) {
    const auto dims = c.world.dimensions;
    const auto resolveTargetActorSlot = [&]() -> std::optional<unsigned> {
      if (!trap.trapTargetCharacter.empty()) {
        if (const auto *tgt = findActor(trap.trapTargetCharacter);
            tgt && tgt->slot < c.world.creatures.size()) {
          return tgt->slot;
        }
      }
      const auto targetKind = trap.pe32Target();
      if ((targetKind == game::Pe32TrapTarget::Active ||
           targetKind == game::Pe32TrapTarget::Triggering) &&
          !trap.triggeringCharacter.empty()) {
        if (const auto *trig = findActor(trap.triggeringCharacter);
            trig && trig->slot < c.world.creatures.size()) {
          return trig->slot;
        }
      }
      return std::nullopt;
    };

    const auto targetActorSlot = resolveTargetActorSlot();

    cs::model::Cell targetCell{dims.x / 2, dims.y / 2, std::min(2, std::max(1, dims.z - 2))};
    if (trap.resolvedTargetLocation) {
      targetCell = config_.coordTransform.toArena(*trap.resolvedTargetLocation, dims.z);
    } else if (targetActorSlot) {
      targetCell = c.world.creatures[*targetActorSlot].ai.position;
    }

    if (isTerrainTrap) {
      // Exact PE32 0x0056A32A terrain dispatch:
      //   DESTRUCTION (1): clear tile + clear door bits (0xFE7F) + 0x004ec8b0 drop check
      //   COLLAPSE (2): 0x0046f3c0 clear tile + 0x004ec8b0 drop check + falling block crush
      //   CREATION (3): write createdTerrain + set blocking + clear door bits (0xFE7F) + update nav
      const bool creating = (terrainEventKind == game::Pe32TrapTerrainEvent::Creation) ||
                            (terrainEventKind == game::Pe32TrapTerrainEvent::None &&
                             trap.createdTerrain.has_value());
      std::vector<cs::model::Cell> targetCells;
      const auto matchedAreas = !trap.trapTargetLocation.empty()
                                    ? runner_.areas().findAreas(trap.trapTargetLocation)
                                    : std::vector<game::ScenarioAreaBox>{};
      if (!matchedAreas.empty()) {
        for (const auto &box : matchedAreas) {
          const auto lo = config_.coordTransform.toArena(box.minPoint, dims.z);
          const auto hi = config_.coordTransform.toArena(box.maxPoint, dims.z);
          const int x0 = std::max(0, std::min(lo.x, hi.x));
          const int x1 = std::min(dims.x - 1, std::max(lo.x, hi.x));
          const int y0 = std::max(0, std::min(lo.y, hi.y));
          const int y1 = std::min(dims.y - 1, std::max(lo.y, hi.y));
          const int z0 = std::max(0, std::min(lo.z, hi.z));
          const int z1 = std::min(dims.z - 1, std::max(lo.z, hi.z));
          for (int z = z0; z <= z1; ++z) {
            for (int y = y0; y <= y1; ++y) {
              for (int x = x0; x <= x1; ++x)
                targetCells.push_back({x, y, z});
            }
          }
        }
      } else {
        for (int dy = -1; dy <= 1; ++dy) {
          for (int dx = -1; dx <= 1; ++dx) {
            const int x = targetCell.x + dx;
            const int y = targetCell.y + dy;
            if (x >= 1 && x < dims.x - 1 && y >= 1 && y < dims.y - 1)
              targetCells.push_back({x, y, targetCell.z});
          }
        }
      }
      std::vector<cs::NativeTerrainEdit> edits;
      std::vector<cs::model::Cell> clearedCells;
      std::vector<std::pair<cs::model::Cell, std::uint16_t>> collapsedTiles;
      for (const auto &tc : targetCells) {
        const std::size_t idx =
            (static_cast<std::size_t>(tc.z) * static_cast<std::size_t>(dims.y) +
             static_cast<std::size_t>(tc.y)) *
                static_cast<std::size_t>(dims.x) +
            static_cast<std::size_t>(tc.x);
        if (idx >= c.native.cells.size())
          continue;
        const auto cell = c.native.cells[idx];
        std::uint16_t targetKind = cell.kind;
        const std::uint16_t flagMask =
            static_cast<std::uint16_t>(0x4000u | game::kPe32DoorTileFlagUnlocked |
                                       game::kPe32DoorTileFlagLocked);
        std::uint16_t flagValue = 0u;
        if (creating) {
          if (trap.createdTerrain && *trap.createdTerrain >= 0 &&
              static_cast<std::size_t>(*trap.createdTerrain) < profile_.native.terrain.size()) {
            targetKind = static_cast<std::uint16_t>(*trap.createdTerrain);
          }
          flagValue = 0x4000u;
        } else {
          if (cell.kind == 0u && terrainEventKind == game::Pe32TrapTerrainEvent::Collapse)
            continue;
          targetKind = 0u;
          flagValue = 0u;
          clearedCells.push_back(tc);
          if (terrainEventKind == game::Pe32TrapTerrainEvent::Collapse && cell.kind != 0u)
            collapsedTiles.emplace_back(tc, cell.kind);
        }
        edits.push_back({tc, targetKind, flagMask, flagValue});
      }
      if (!edits.empty()) {
        cs::editNativeTerrain(c, profile_.native, edits);
        terrainEdited = true;
      }
      // Exact Chaos.exe 0x0046f3c0 -> 0x0046f49f (EffectType 0x17 falling collapsed tile):
      // spawn one falling-block effect per collapsed non-empty tile with exact 0x004e1190
      // voxel collapse weight so 0x00488bd0 / 0x0049a240 crushes creatures underneath.
      if (!collapsedTiles.empty() && c.native.wizards) {
        auto &ws = *c.native.wizards;
        const std::size_t maxSlots = std::max<std::size_t>(ws.effectCapacity, ws.effects.size());
        for (const auto &[tc, oldKind] : collapsedTiles) {
          unsigned collapseWeight = 0u;
          if (oldKind < profile_.native.terrain.size()) {
            const auto *raw = reinterpret_cast<const std::uint8_t *>(
                &profile_.native.terrain[oldKind]);
            std::uint32_t h = 0u;
            std::memcpy(&h, raw + 0x80, 4);
            const unsigned layers = std::min<unsigned>(h << 2, 16u);
            for (unsigned bi = 0u; bi < layers * 8u; ++bi) {
              unsigned byteVal = raw[bi];
              while (byteVal != 0u) {
                collapseWeight += byteVal & 1u;
                byteVal >>= 1u;
              }
            }
          }
          std::size_t chosen = ws.effects.size();
          for (std::size_t slot = 0; slot < ws.effects.size(); ++slot) {
            if (!ws.effects[slot].active) {
              chosen = slot;
              break;
            }
          }
          if (chosen == ws.effects.size() && ws.effects.size() < maxSlots)
            ws.effects.emplace_back();
          if (chosen >= ws.effects.size())
            break;
          auto &e = ws.effects[chosen];
          const unsigned prevGen = e.generation;
          e = {};
          e.generation = prevGen + 1u;
          if (e.generation == 0u)
            e.generation = 1u;
          e.active = true;
          e.spell = 38u; // Terrain catalog ID (Bury) for EffectType 0x17 falling tile
          e.movement.candidate = reconstruction::NoCreature;

          cs::NativeExtendedEffect ex;
          ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
          ex.resolved = true;
          ex.source = UINT32_MAX;
          ex.target = UINT32_MAX;
          ex.owner = 0u;
          ex.origin = tc;
          ex.aim = tc;
          ex.radius = 0x17u; // Tag: Chaos.exe EffectType 0x17 falling collapsed block
          ex.damage = static_cast<int>(collapseWeight);
          ex.strength = tc.z * 16; // Exact fineZ (z << 4)
          ex.appliedCount = 0u;    // +0x222 gravityArmed (armed on first tick)
          ex.pulseCounter = 0u;    // +0x226 fallSpeed (0, 1, 2, ...)
          ex.pulseInterval = 1u;
          ex.remainingTicks = 256u;
          e.extended = std::move(ex);
        }
      }
      // Exact Chaos.exe 0x004ec8b0 -> 0x00521670 (Creature::StartFall):
      // any non-flying creature standing on or directly above a cleared/collapsed tile
      // that lost ground support immediately enters behavior 16 / action 24 (falling).
      if (!creating && !clearedCells.empty()) {
        cs::NativeCreatureGeometry geom(c, profile_.native);
        for (auto &a : c.world.creatures) {
          if (!isLiving(a) || a.ai.flying || a.ai.motion || a.ai.behavior == 16u ||
              a.ai.type == 27u)
            continue;
          bool affected = false;
          for (const auto &cc : clearedCells) {
            if (a.ai.position.x == cc.x && a.ai.position.y == cc.y &&
                (a.ai.position.z == cc.z || a.ai.position.z == cc.z + 1)) {
              affected = true;
              break;
            }
          }
          if (!affected || geom.ground(a, a.ai.position))
            continue;
          if (a.ai.slot < c.movement.size())
            c.movement[a.ai.slot].landingKind = unsigned(std::max(0, a.ai.position.z));
          a.ai.marker = 0u;
          a.blockDE3 = 0u;
          if (a.ai.slot < c.execution.size()) {
            c.execution[a.ai.slot].block962 = 0u;
            c.execution[a.ai.slot].block963 = 0u;
          }
          a.ai.readiness = 0u;
          if (a.ai.engaged && a.ai.action == 10u && a.ai.target >= 0 &&
              unsigned(a.ai.target) < c.world.creatures.size()) {
            auto &opp = c.world.creatures[unsigned(a.ai.target)];
            a.ai.engaged = 0u;
            if (opp.ai.incoming > 0u)
              --opp.ai.incoming;
          }
          commands.transition(a, 16u);
        }
      }
      return;
    }

    // 1. Exact PE32 Spell Trap dispatch (0x00569EE0):
    //    Spell 55 = Teleport swap, Spell 60 = Direct Unsummon (sound 728), others = projectile cast.
    const auto spellDispatch = trap.pe32SpellDispatch();
    if (spellDispatch == game::Pe32TrapSpellDispatch::TeleportSwap) {
      if (targetActorSlot && trap.resolvedSourceLocation) {
        auto &actor = c.world.creatures[*targetActorSlot];
        if (isLiving(actor)) {
          cs::model::Cell dest =
              config_.coordTransform.toArena(*trap.resolvedSourceLocation, dims.z);
          dest.x = std::clamp(dest.x, 1, std::max(1, dims.x - 2));
          dest.y = std::clamp(dest.y, 1, std::max(1, dims.y - 2));
          dest.z = std::clamp(dest.z, 1, std::max(1, dims.z - 2));
          cs::NativeCreatureGeometry geom(c, profile_.native);
          geom.reserve(actor, actor.ai.position, false);
          actor.ai.motion = false;
          actor.ai.position = dest;
          actor.destination = dest;
          actor.ai.home = dest;
          c.execution.at(*targetActorSlot).roamHome = dest;
          geom.snap(actor, dest);
          geom.reserve(actor, dest, true);
          if (c.native.wizards)
            ++c.native.wizards->teleports;
        }
      }
    } else if (spellDispatch == game::Pe32TrapSpellDispatch::DirectUnsummon) {
      if (targetActorSlot) {
        auto &actor = c.world.creatures[*targetActorSlot];
        if (isLiving(actor) && !game::pe32DoorIsWizardSpecies(static_cast<std::int32_t>(actor.ai.type))) {
          cs::NativeCreatureGeometry geom(c, profile_.native);
          geom.reserve(actor, actor.ai.position, false);
          actor.ai.motion = false;
          actor.ai.health = 0;
          actor.ai.active = false;
        }
      }
    } else if (spellDispatch == game::Pe32TrapSpellDispatch::GenericSpellCast &&
               trap.trapSpell && *trap.trapSpell > 0) {
      const unsigned rawSpell = static_cast<unsigned>(*trap.trapSpell);
      // Spell 44 (Earthbind, e.g. Greek R10 Attica E62 arena boundary trap) is a non-damaging
      // anti-flight grounding spell — never turn it into a 25-damage projectile against grounded actors.
      if (rawSpell == 44u) {
        if (targetActorSlot && *targetActorSlot < c.world.creatures.size()) {
          auto &actor = c.world.creatures[*targetActorSlot];
          if (isLiving(actor) && actor.ai.flying != 0) {
            actor.ai.flying = 0;
            actor.block71c = 1u;
            if (*targetActorSlot < c.maintenance.size())
              c.maintenance[*targetActorSlot].flight110 = 0u;
          }
        }
        return;
      }
      cs::model::Cell srcCell = targetCell;
      if (trap.resolvedSourceLocation)
        srcCell = config_.coordTransform.toArena(*trap.resolvedSourceLocation, dims.z);
      srcCell.x = std::clamp(srcCell.x, 1, std::max(1, dims.x - 2));
      srcCell.y = std::clamp(srcCell.y, 1, std::max(1, dims.y - 2));
      srcCell.z = std::clamp(srcCell.z, 1, std::max(1, dims.z - 2));
      targetCell.x = std::clamp(targetCell.x, 1, std::max(1, dims.x - 2));
      targetCell.y = std::clamp(targetCell.y, 1, std::max(1, dims.y - 2));
      targetCell.z = std::clamp(targetCell.z, 1, std::max(1, dims.z - 2));
      const unsigned trapTarget = targetActorSlot ? *targetActorSlot : 0u;
      int targetOwner = 0;
      if (targetActorSlot && *targetActorSlot < c.world.creatures.size()) {
        targetOwner = c.world.creatures[*targetActorSlot].ai.owner;
      } else if (!trap.triggeringCharacter.empty()) {
        if (const auto *trig = findActor(trap.triggeringCharacter);
            trig && trig->slot < c.world.creatures.size()) {
          targetOwner = c.world.creatures[trig->slot].ai.owner;
        }
      }
      // Choose an environmental owner hostile to targetOwner so friendly-fire guards
      // never suppress scripted trap damage (e.g. CelticScript1 EVENT_2 fireball on
      // Redcap1_1, Medieval/REGION15).
      int trapOwner = -1;
      const int preferred = (targetOwner == 0) ? 2 : 0;
      if (targetOwner < 0 || targetOwner >= 8 ||
          c.world.relation[static_cast<std::size_t>(preferred)]
                          [static_cast<std::size_t>(targetOwner)] == 0) {
        trapOwner = preferred;
      } else {
        for (int candidate = 0; candidate < 8; ++candidate) {
          if (candidate != targetOwner &&
              c.world.relation[static_cast<std::size_t>(candidate)]
                              [static_cast<std::size_t>(targetOwner)] == 0) {
            trapOwner = candidate;
            break;
          }
        }
      }
      if (trapOwner < 0)
        trapOwner = (targetOwner == 0) ? 2 : 0;
      // Environmental map traps (e.g. CelticScript1 EVENT_2 Fireball from CF50 Fireball Source)
      // have no creature caster in Chaos.exe; passing UINT32_MAX avoids falsely crediting
      // slot 0 (Cornelius) as victim.ai.recent attacker and triggering premature retaliation/flee.
      unsigned trapAttacker = UINT32_MAX;
      if (!trap.resolvedSourceLocation) {
        trapAttacker =
            (trapOwner == 0) ? 0u : (1u < c.world.creatures.size() ? 1u : 0u);
        if (targetActorSlot && trapAttacker == *targetActorSlot && c.world.creatures.size() > 1u) {
          trapAttacker = (*targetActorSlot == 0u) ? 1u : 0u;
        }
      }
      const int spellDamage =
          (c.native.wizards && rawSpell < c.native.wizards->spellMeta.size() &&
           c.native.wizards->spellMeta[rawSpell].damage > 0)
              ? c.native.wizards->spellMeta[rawSpell].damage
              : 25;

      // Launch from mid-cell height toward creature chest height so projectiles
      // clear ground-layer props (such as the CF50 crashed wagon) cleanly.
      const bool isWizardFireball = (rawSpell == 71u || rawSpell == 62u || rawSpell == 89u);
      if (!isWizardFireball &&
          launchScriptedTrapSpell(c, profile_, rawSpell, srcCell, targetCell,
                                  targetActorSlot, trapAttacker, trapOwner)) {
        return;
      }
      auto srcPx = game::pe32TrapTileToPixelCenter(srcCell.x, srcCell.y, srcCell.z);
      const auto tgtPx = game::pe32TrapTileToPixelCenter(targetCell.x, targetCell.y, targetCell.z);
      const int maxFineZ = std::max(8, dims.z * 16 - 1);
      int launchZ = std::clamp(srcPx.z + 8, 0, maxFineZ);
      const int aimZ = std::clamp(tgtPx.z + (targetActorSlot ? 16 : 8), 0, maxFineZ);

      // Statue/wall-mounted TrapSpell emitters (e.g. Medieval/REGION15 MM03 Fire Gen 3)
      // can sit inside a solid terrain block or solid subcell bitmask, causing instant
      // step-1 terrain self-collision. Lift above or step out toward the target cell
      // until the initial tick trajectory clears solid terrain.
      {
        const unsigned w = static_cast<unsigned>(dims.x);
        const unsigned h = static_cast<unsigned>(dims.y);
        const unsigned l = static_cast<unsigned>(dims.z);
        const auto cellBlockedAt = [&](unsigned cx, unsigned cy, unsigned cz) -> bool {
          if (cx >= w || cy >= h || cz >= l)
            return true;
          const std::size_t idx = (std::size_t(cz) * h + cy) * w + cx;
          return idx >= c.native.cells.size() || (c.native.cells[idx].flags & 0x4000u) != 0u;
        };
        const auto subcellSolid = [&](unsigned terrainKind, unsigned fx, unsigned fy,
                                      unsigned fz) -> bool {
          if (terrainKind >= profile_.native.terrain.size())
            return true;
          const unsigned lx = (fx >> 2) & 7u;
          const unsigned ly = (fy >> 2) & 7u;
          const unsigned lz = (fz >> 2) & 3u;
          const auto byte = std::to_integer<std::uint8_t>(
              profile_.native.terrain[terrainKind].unknown_00[ly + lz * 8u]);
          return (byte & (0x80u >> lx)) != 0u;
        };
        const auto wrapCoord = [](std::uint32_t raw, unsigned period) -> unsigned {
          const std::int64_t s =
              raw <= 0x7fffffffu ? std::int64_t(raw) : std::int64_t(raw) - 0x100000000ll;
          const std::int64_t p = static_cast<std::int64_t>(period);
          std::int64_t m = s % p;
          if (m < 0)
            m += p;
          return static_cast<unsigned>(m);
        };
        const auto probeLaunchClear = [&](const cs::model::Cell &candCell, int candLaunchZ,
                                          unsigned stepCount) -> bool {
          if (candCell.x < 1 || candCell.x >= dims.x - 1 ||
              candCell.y < 1 || candCell.y >= dims.y - 1 ||
              candCell.z < 0 || candCell.z >= dims.z)
            return false;
          const auto candPx = game::pe32TrapTileToPixelCenter(candCell.x, candCell.y, candCell.z);
          const int clampedZ = std::clamp(candLaunchZ, 0, maxFineZ);
          const unsigned startCx = static_cast<unsigned>(candPx.x) >> 5;
          const unsigned startCy = static_cast<unsigned>(candPx.y) >> 5;
          const unsigned startCz = static_cast<unsigned>(clampedZ) >> 4;
          if (cellBlockedAt(startCx, startCy, startCz))
            return false;
          const std::size_t startIdx = (std::size_t(startCz) * h + startCy) * w + startCx;
          if (subcellSolid(c.native.cells[startIdx].kind, static_cast<unsigned>(candPx.x),
                           static_cast<unsigned>(candPx.y), static_cast<unsigned>(clampedZ)))
            return false;
          if (stepCount == 0u)
            return true;
          const std::array<std::uint32_t, 3> from{
              static_cast<std::uint32_t>(candPx.x),
              static_cast<std::uint32_t>(candPx.y),
              static_cast<std::uint32_t>(clampedZ)};
          const std::array<std::uint32_t, 3> to{
              static_cast<std::uint32_t>(tgtPx.x),
              static_cast<std::uint32_t>(tgtPx.y),
              static_cast<std::uint32_t>(aimZ)};
          reconstruction::EffectTrajectory traj{};
          std::uint32_t changes = 0u;
          reconstruction::initializeEffectTrajectory(traj, from, to, {w, h}, 32, changes);
          std::array<std::uint32_t, 3> u = from;
          for (unsigned st = 0u; st < stepCount; ++st) {
            traj.step(u, changes);
            if (u[2] >= l * 16u)
              return false;
            const unsigned ux = wrapCoord(u[0], w * 32u);
            const unsigned uy = wrapCoord(u[1], h * 32u);
            const unsigned cx = ux >> 5;
            const unsigned cy = uy >> 5;
            const unsigned cz = u[2] >> 4;
            if (cellBlockedAt(cx, cy, cz))
              return false;
            const std::size_t idx = (std::size_t(cz) * h + cy) * w + cx;
            if (subcellSolid(c.native.cells[idx].kind, ux, uy, u[2]))
              return false;
          }
          return true;
        };

        const int dx = targetCell.x - srcCell.x;
        const int dy = targetCell.y - srcCell.y;
        const int cheb = std::max(std::abs(dx), std::abs(dy));
        const unsigned probeSteps = cheb > 1 ? (isWizardFireball ? 24u : 28u) : 0u;
        if (!probeLaunchClear(srcCell, launchZ, probeSteps)) {
          std::vector<cs::model::Cell> candidates;
          candidates.reserve(40);
          // 1. Lift vertically above the emitter tile (e.g. brazier/pedestal/statue).
          for (int dz : {1, 2}) {
            candidates.push_back({srcCell.x, srcCell.y, srcCell.z + dz});
          }
          // 2. Step 1..3 cells toward the target (staying strictly short of targetCell).
          if (cheb > 1) {
            const int maxStep = std::min(3, cheb - 1);
            for (int dist = 1; dist <= maxStep; ++dist) {
              const int nx = srcCell.x + static_cast<int>(std::lround(double(dx) * dist / cheb));
              const int ny = srcCell.y + static_cast<int>(std::lround(double(dy) * dist / cheb));
              for (int dz : {0, 1, -1, 2}) {
                candidates.push_back({nx, ny, srcCell.z + dz});
              }
            }
          }
          // 3. Adjacent ring around srcCell sorted by closeness to targetCell.
          std::array<std::pair<int, int>, 8> ring{{
              {1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}}};
          std::sort(ring.begin(), ring.end(), [&](const auto &a, const auto &b) {
            const int da = (srcCell.x + a.first - targetCell.x) * (srcCell.x + a.first - targetCell.x) +
                           (srcCell.y + a.second - targetCell.y) * (srcCell.y + a.second - targetCell.y);
            const int db = (srcCell.x + b.first - targetCell.x) * (srcCell.x + b.first - targetCell.x) +
                           (srcCell.y + b.second - targetCell.y) * (srcCell.y + b.second - targetCell.y);
            return da < db;
          });
          for (const auto &[ox, oy] : ring) {
            for (int dz : {0, 1, 2}) {
              candidates.push_back({srcCell.x + ox, srcCell.y + oy, srcCell.z + dz});
            }
          }

          bool adjusted = false;
          for (const auto &cand : candidates) {
            const int candZ = std::clamp(cand.z * 16 + 8, 0, maxFineZ);
            if (probeLaunchClear(cand, candZ, probeSteps)) {
              srcCell = cand;
              srcPx = game::pe32TrapTileToPixelCenter(srcCell.x, srcCell.y, srcCell.z);
              launchZ = candZ;
              adjusted = true;
              break;
            }
          }
          if (!adjusted && probeSteps > 0u) {
            // Fallback: at least ensure the starting cell/subcell is clear so addSlot succeeds.
            for (const auto &cand : candidates) {
              const int candZ = std::clamp(cand.z * 16 + 8, 0, maxFineZ);
              if (probeLaunchClear(cand, candZ, 0u)) {
                srcCell = cand;
                srcPx = game::pe32TrapTileToPixelCenter(srcCell.x, srcCell.y, srcCell.z);
                launchZ = candZ;
                break;
              }
            }
          }
        }
      }

      std::array<std::uint32_t, 63> input{};
      input[0] = static_cast<std::uint32_t>(srcPx.x);
      input[1] = static_cast<std::uint32_t>(srcPx.y);
      input[2] = static_cast<std::uint32_t>(launchZ);
      input[3] = static_cast<std::uint32_t>(tgtPx.x);
      input[4] = static_cast<std::uint32_t>(tgtPx.y);
      input[5] = static_cast<std::uint32_t>(aimZ);
      input[6] = trapAttacker;
      input[7] = trapTarget;
      input[8] = 73u; // Type-3 projectile collision kind
      input[9] = 24u;

      bool spawnedWizardEffect = false;
      if (isWizardFireball && c.native.wizards) {
        auto &ws = *c.native.wizards;
        const std::size_t maxSlots = std::max<std::size_t>(ws.effectCapacity, ws.effects.size());
        std::size_t chosen = ws.effects.size();
        for (std::size_t slot = 0; slot < ws.effects.size(); ++slot) {
          if (!ws.effects[slot].active) {
            chosen = slot;
            break;
          }
        }
        if (chosen == ws.effects.size() && ws.effects.size() < maxSlots) {
          ws.effects.emplace_back();
        }
        if (chosen < ws.effects.size()) {
          auto &e = ws.effects[chosen];
          const unsigned prevGen = e.generation;
          e = {};
          e.generation = prevGen + 1u;
          if (e.generation == 0u)
            e.generation = 1u;
          e.active = true;
          e.spell = rawSpell;
          e.movement.candidate = reconstruction::NoCreature;

          cs::NativeExtendedEffect ex;
          ex.kind = cs::NativeExtendedEffectKind::areaProjectile;
          ex.source = trapAttacker;
          ex.target = trapTarget;
          ex.owner = static_cast<unsigned>(trapOwner);
          ex.origin = srcCell;
          ex.aim = targetCell;
          ex.radius = (rawSpell == 62u || rawSpell == 89u) ? 3u : 2u;
          ex.damage = spellDamage;
          ex.strength = spellDamage;
          ex.remainingTicks = 48u;
          ex.pulseInterval = 1u;
          initializeType3Projectile(c, input, e.placement, e.movement.movement);
          e.extended = std::move(ex);
          spawnedWizardEffect = true;
        }
      }

      if (!spawnedWizardEffect && c.native.projectiles.size() < 64) {
        // Fallback to creature projectile pool (99 = Fire Attack, 97 = magic bolt, 93..100).
        unsigned projSpell = 97u;
        unsigned dmgKind = 1u;
        if (rawSpell >= 93u && rawSpell <= 100u) {
          projSpell = rawSpell;
          dmgKind = (rawSpell == 99u || rawSpell == 100u) ? 2u : 1u;
        } else if (rawSpell == 71u || rawSpell == 62u || rawSpell == 58u || rawSpell == 89u) {
          projSpell = 99u;
          dmgKind = 2u;
        }
        cs::NativeCreatureProjectile pr{};
        pr.active = true;
        pr.generation = static_cast<unsigned>(c.native.projectiles.size() + 1u);
        pr.spell = projSpell;
        pr.attacker = trapAttacker;
        pr.owner = trapOwner;
        pr.target = trapTarget;
        pr.damage = spellDamage;
        pr.damageKind = dmgKind;
        pr.remaining = 36u;
        pr.movement.candidate = reconstruction::NoCreature;
        input[9] = projSpell == 94u ? 16u : 28u;
        const unsigned rangeTiles =
            unsigned(game::pe32DefaultCreatureProjectileRangeTiles(projSpell));
        initializeCreatureProjectile(c, profile_, projSpell, rangeTiles, input,
                                     pr.placement, pr.movement.movement);
        c.native.projectiles.push_back(pr);
      }
    }

    // 2. Exact PE32 PoisonCharacter & Promotion (0x0056A799..0x0056A85F).
    if (targetActorSlot && *targetActorSlot < c.world.creatures.size()) {
      const auto &actor = c.world.creatures[*targetActorSlot];
      if (isLiving(actor)) {
        if (trap.poisonCharacter && *trap.poisonCharacter > 0 &&
            *targetActorSlot < c.maintenance.size()) {
          const bool undead = actor.ai.type < profile_.native.types.size() &&
                              profile_.native.types[actor.ai.type].isUndead;
          if (!undead) {
            c.maintenance[*targetActorSlot].status8d5 =
                std::min(1000u, c.maintenance[*targetActorSlot].status8d5 +
                                    static_cast<unsigned>(*trap.poisonCharacter));
          }
        }
        const auto promo = trap.pe32Promotion();
        if (promo != game::Pe32TrapPromotion::Common &&
            *targetActorSlot < c.generations.size()) {
          (void)grantPe32TrapPromotion(
              c, profile_, {*targetActorSlot, c.generations[*targetActorSlot]}, promo);
        }
      }
    }
  });
  if (terrainEdited)
    ++stats_.terrainEditsExecuted;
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
      cs::NativeWorldObject obj;
      obj.active = true;
      obj.objectType = static_cast<unsigned>(std::max(0, artId));
      obj.category = cs::NativeWorldObjectKind::manaArtifact;
      obj.position = cont.world.creatures[actor->slot].ai.position;
      obj.owner = -1;
      const unsigned newId = encounter::addWorldObject(cont, obj);
      knownActiveWorldObjects_.insert(newId);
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

void CampaignMissionSession::applyCommand(const game::ScenarioCommandAction &cmd) {
  auto *actor = findActorMutable(cmd.commandCharacter);
  if (!actor || actor->exited)
    return;
  const auto &c = session_.continuation();
  if (actor->slot >= c.world.creatures.size() || !isLiving(c.world.creatures[actor->slot]))
    return;

  auto upperAscii = [](std::string s) {
    for (char &ch : s)
      if (ch >= 'a' && ch <= 'z')
        ch = char(ch - 'a' + 'A');
    return s;
  };
  const std::string destTypeUpper = upperAscii(cmd.destinationType);

  game::CreatureIntent intent;
  intent.actor = {actor->slot, actor->generation};

  if (cmd.spellToCast && *cmd.spellToCast > 0 && actor->isWizard) {
    const unsigned spell = static_cast<unsigned>(*cmd.spellToCast);
    const std::string targetMode = upperAscii(cmd.spellTarget);
    const MissionActorBinding *resolvedTarget = nullptr;
    if (!cmd.targetCharacter.empty()) {
      resolvedTarget = findActor(cmd.targetCharacter);
    } else if (!cmd.spellTarget.empty() && targetMode != "CHARACTER" &&
               targetMode != "LOCATION" && targetMode != "SELF" &&
               targetMode != "WIZARD") {
      resolvedTarget = findActor(cmd.spellTarget);
    } else if (targetMode == "SELF" || targetMode == "WIZARD") {
      resolvedTarget = actor;
    } else if (!cmd.destinationCharacter.empty()) {
      resolvedTarget = findActor(cmd.destinationCharacter);
    }

    if (actor->owner == 0) {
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
        cs::NativeCreatureGeometry geom(cont, profile_.native);
        game::Pe32AiStandSearchInput sin;
        sin.start = {wiz.ai.position.x, wiz.ai.position.y, wiz.ai.position.z};
        sin.mapWidth = dims.x;
        sin.mapHeight = dims.y;
        sin.mapDepth = dims.z;
        sin.maxExpansions = 80;
        sin.maxRadiusTiles = 6;
        sin.motionSpeed =
            wiz.ai.type < profile_.native.types.size() &&
                    profile_.native.types[wiz.ai.type].scalar.type_3c > 0
                ? int(profile_.native.types[wiz.ai.type].scalar.type_3c)
                : 720;
        sin.wrapXY = false;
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
            });
        if (res.found) {
          standCell = cs::model::Cell{res.stand.x, res.stand.y, res.stand.z};
          travelTicks = res.travelTicks;
        }
      }
      if (!(standCell == wiz.ai.position)) {
        const bool wasMoving = wiz.ai.behavior == 2u &&
                               !(wiz.destination == wiz.ai.position) &&
                               !(wiz.destination == standCell);
        const cs::model::Cell prevDest = wiz.destination;
        const bool wasAttacking = wiz.ai.behavior == 3u && wiz.ai.target >= 0;
        const int prevTarget = wiz.ai.target;
        commands.move(wiz, standCell);
        if ((wasMoving || wasAttacking) && actor->slot < cont.execution.size()) {
          auto &exec = cont.execution[actor->slot];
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
      if (ctrl->active) {
        ++ws.retirements;
        ctrl->active.reset();
        ctrl->executionComplete = false;
      }
      auto &serial = !ws.mixed ? ws.nextSerial
                               : cont.native.ownerSources
                                     ? cont.native.ownerSources->nextSerial
                                     : cont.native.ownerPlanner->nextSerial;
      const int life = std::max(30, travelTicks + 40);
      const float prio =
          cmd.rating ? std::clamp(float(*cmd.rating) / 100.0f, 0.0f, 1.0f) : 1.0f;
      const auto installed = cs::model::installOwnerTask(
          serial, int(ws.tick), life, prio, false, {});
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
      ctrl->active = plan;
      ctrl->executionComplete = false;
      ctrl->nextThink = ws.tick;
      installedScriptCast = true;
    });
    if (installedScriptCast)
      ++stats_.commandsIssued;
    return;
  }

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
  if (cmd.giveArtefact || isKind5Drop || isArtefactPickup) {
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
        return;
    }

    const int octDist =
        pi.hasDestination
            ? cs::model::creatureDistance(curActor.ai.position, pi.destination, dims)
            : 0;
    const int immediateThreshold =
        !pi.targetActorName.empty() ? pi.arrivalRange : 4;
    if (!pi.hasDestination || octDist < immediateThreshold) {
      if (executeInteractionAction(pi))
        ++stats_.commandsIssued;
      return;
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
      if (actor->owner == 0) {
        intent.kind = game::CreatureOrderKind::move;
        intent.position = game::Point{stand->x, stand->y, stand->z};
        try {
          session_.command(intent);
        } catch (const std::invalid_argument &) {
        }
      } else {
        session_.mutateWithCommands([&](cs::Continuation &cont,
                                        cs::model::OwnedCreatureCommands &commands) {
          auto &a = cont.world.creatures.at(actor->slot);
          if (isLiving(a))
            commands.move(a, *stand);
        });
      }
    }
    pendingInteractions_.push_back(std::move(pi));
    ++stats_.commandsIssued;
    return;
  }

  if (!cmd.targetCharacter.empty()) {
    if (const auto *tgt = findActor(cmd.targetCharacter);
        tgt && !tgt->exited && tgt->slot < c.world.creatures.size() &&
        isLiving(c.world.creatures[tgt->slot])) {
      if (actor->owner == 0) {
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
      return;
    }
  }

  std::optional<game::Point> destScript = cmd.resolvedDestination;
  if (!destScript && !cmd.destinationCharacter.empty()) {
    if (const auto *destActor = findActor(cmd.destinationCharacter))
      destScript = destActor->lastScriptPosition;
  }
  if (destScript) {
    const auto arenaGoal = config_.coordTransform.toArena(*destScript, c.world.dimensions.z);
    const auto stand = findLegalStandNear(c, c.world.creatures[actor->slot], arenaGoal,
                                          c.world.creatures[actor->slot].ai.flying != 0);
    if (stand) {
      if (actor->owner == 0) {
        intent.kind = game::CreatureOrderKind::move;
        intent.position = game::Point{stand->x, stand->y, stand->z};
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
          if (isLiving(a)) {
            commands.move(a, *stand);
            issued = true;
          }
        });
        if (issued)
          ++stats_.commandsIssued;
      }
    }
  }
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
}

void CampaignMissionSession::applyPortal(std::uint32_t eventId,
                                         const game::ScenarioPortalAction &portal) {
  ++stats_.portalsOpened;
  MissionPortal mp;
  mp.eventId = eventId;
  mp.locationName = portal.portalLocation;
  mp.countdown = portal.countdown;
  mp.open = true;
  if (portal.resolvedLocation) {
    mp.scriptPosition = *portal.resolvedLocation;
  } else if (!portal.portalCharacter.empty()) {
    if (const auto *a = findActor(portal.portalCharacter))
      mp.scriptPosition = a->lastScriptPosition;
  }
  const auto &cont = session_.continuation();
  mp.arenaPosition = config_.coordTransform.toArena(
      mp.scriptPosition, cont.world.dimensions.z);
  // Exact Chaos.exe 0x0049635F -> 0x004F5B00: snap portal to a legal ground
  // stand and verify reachability from the player wizard via regional A*
  // (budget 500, no danger/traffic penalties). If the portal's region is
  // unreachable, relocate it to the closest reachable navigation region so
  // campaign exit portals cannot soft-lock progression.
  bool regionalSnapped = false;
  if (!cont.world.creatures.empty() && cont.world.creatures[0].ai.active &&
      cont.native.route.useRegions && !cont.native.regions.empty()) {
    session_.mutate([&](cs::Continuation &c) {
      cs::NativeCreatureGeometry geom(c, profile_.native);
      const auto snap = cs::nativeSnapPortalToReachableRegion(
          c, profile_.native, geom, c.world.creatures[0], mp.arenaPosition,
          [&](cs::model::Cell candidate) {
            return findLegalStandNear(c, c.world.creatures[0], candidate, false);
          },
          500);
      if (snap.ok) {
        if (snap.snappedToNearestRegion) {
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
  if (!regionalSnapped && !cont.world.creatures.empty()) {
    // Fallback when regional graph is absent/disabled or wizard is inactive:
    // snap portal elevation to walkable ground at or immediately beside column.
    if (const auto stand = findLegalStandNear(cont, cont.world.creatures[0], mp.arenaPosition, false)) {
      const int dxy = std::max(std::abs(stand->x - mp.arenaPosition.x),
                               std::abs(stand->y - mp.arenaPosition.y));
      if (dxy <= 1)
        mp.arenaPosition = *stand;
    }
  }
  mp.openedTick = cont.native.tick;
  if (!portal.portalCharacter.empty() &&
      !eqIgnoreCase(portal.portalCharacter, config_.playerName)) {
    if (const auto *a = findActor(portal.portalCharacter); a && !a->exited) {
      // Exact Chaos.exe 0x00493434..0x004934b0: a portal opened directly on a defeated
      // non-player character (e.g. Camulos in CelticScript1 EVENT_16) captures them and
      // calls 0x0056c3b0 (EXITED_FROM_BATTLE) after 25 ticks, enabling EVENT_17 / EVENT_21.
      mp.exitCharacter = a->name;
      mp.exitDelayTicks = 25;
      mp.entryStarted = true;
      mp.entryElapsedTicks = 0;
      mp.exitingSlot = a->slot;
    }
  }
  portals_.push_back(mp);
  rewardHistory_.push_back(
      {runner_.elapsedTicks(), MissionRewardKind::portalOpened,
       static_cast<std::int64_t>(eventId),
       mp.locationName.empty()
           ? std::string("Exit portal opened")
           : ("Exit portal opened at " + mp.locationName)});

  // Add an observation point at the portal so the player can see the exit portal.
  session_.mutate([&](cs::Continuation &c) {
    cs::NativeObservationPoint op;
    op.position = mp.arenaPosition;
    op.owner = 0;
    op.range = 6;
    op.permanent = true;
    op.trueSight = false;
    addObservationPoint(c, op);
  });
}

void CampaignMissionSession::dispatchHermesDeparture(const game::ScenarioDialogueAction &dlg) {
  // Exact Chaos.exe 0x00568171 -> 0x00568290 (script.cpp):
  // When a dialogue spoken by "Hermes" completes with HermesWait == false,
  // order Hermes's creature to fly up to z = mapZ - 1 (at the first traversable
  // active neighbor region if available, else straight above current X/Y).
  const std::string &speaker =
      !dlg.speakingCharacter.empty() ? dlg.speakingCharacter : dlg.speakerName;
  if (speaker != "Hermes" || dlg.hermesWait)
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
  ++stats_.dialoguesEmitted;
  const bool autoAck = !runner_.pendingDialogueEventId().has_value() ||
                       *runner_.pendingDialogueEventId() != action.eventId;
  dialogues_.push_back({action.eventId, action.tick, dlg, autoAck});
  if (autoAck)
    dispatchHermesDeparture(dlg);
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
