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

bool deployStandaloneArtefact(cs::Continuation &c, const Profile &profile,
                              cs::model::Cell arenaPos, int owner,
                              unsigned artId) {
  // Exact Chaos.exe 0x005687b3 (ExecuteDeployment -> ArtifactManager::FindDropCell
  // 0x004694e0): resolve a valid ground drop cell when full terrain cells are
  // available; abort the drop if FindDropCell fails.
  const auto dims = c.world.dimensions;
  const std::size_t expectedCells =
      dims.x > 0 && dims.y > 0 && dims.z > 0
          ? std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z)
          : 0u;
  if (expectedCells > 0u && c.native.cells.size() == expectedCells &&
      !profile.native.terrain.empty()) {
    const auto dropCell = encounter::findArtifactDropCell(c, profile, arenaPos);
    if (!dropCell)
      return false;
    arenaPos = *dropCell;
  }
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
  return true;
}

void applyDeploymentStatusesAndDirectives(
    cs::Continuation &c, const Profile &profile,
    const game::ScenarioDeploymentAction &dep,
    cs::model::AutonomousCreature &actor, unsigned chosenSlot, bool isWiz) {
  // Exact Chaos.exe: script key typo 'InitalMana' (e.g. CelticScript5 EVENT_1)
  // is ignored by Chaos.exe's parser, leaving wizard mana at full MaxMana.
  // Exact Chaos.exe 0x00569003..0x00569041 (G05): drain maxMana<<8 then add
  // (pct * maxMana / 100) << 8, allowing 0% and >100% without clamping to maxMana.
  if (dep.initialMana && !dep.initialManaFromTypo && *dep.initialMana >= 0 &&
      c.native.wizards && chosenSlot < c.native.wizards->admission.resource.size()) {
    unsigned maxMana = 0u;
    bool hasController = false;
    for (const auto &ctrl : c.native.wizards->controllers) {
      if (ctrl.actor == chosenSlot) {
        maxMana = ctrl.maximumMana;
        hasController = true;
        break;
      }
    }
    if (hasController) {
      const unsigned scaledMana = static_cast<unsigned>(
          (std::uint64_t(maxMana) * std::uint64_t(*dep.initialMana)) / 100u);
      c.native.wizards->admission.resource[chosenSlot] = scaledMana * 256u;
    }
  }
  // Exact Chaos.exe EVT DEPLOYMENT Equipment (0x00568ced..0x00568dd0 -> 0x0051ff00):
  //   1 SWORD (Excalibur), 2 BOW (Scythian Bow), 3 WINGS (Ornithopter).
  if (!dep.equipment.empty()) {
    const auto equip = game::simulation::pe32EvtParseEquipment(dep.equipment);
    constexpr unsigned kScriptEquipDuration = 100000u;
    if (equip == game::simulation::Pe32EvtEquipment::Sword) {
      if (chosenSlot < c.execution.size()) {
        const unsigned baseCombat =
            isWiz ? profile.wizardBaseCombatRating(chosenSlot) : 0u;
        c.execution[chosenSlot].valueScale8ed = baseCombat + 10u;
        c.execution[chosenSlot].dirtyValue = 1;
      }
      if (chosenSlot < c.maintenance.size())
        c.maintenance[chosenSlot].status821 = kScriptEquipDuration;
    } else if (equip == game::simulation::Pe32EvtEquipment::Bow) {
      actor.rangedDistance =
          static_cast<unsigned>(game::kPe32ScythianBowDefaultRangeTiles);
      if (chosenSlot < c.maintenance.size())
        c.maintenance[chosenSlot].status8c5 = kScriptEquipDuration;
      if (chosenSlot < c.execution.size()) {
        c.execution[chosenSlot].rangedDeadline = 0u;
        c.execution[chosenSlot].dirtyValue = 1;
      }
    } else if (equip == game::simulation::Pe32EvtEquipment::Wings) {
      if (actor.ai.type < profile.native.types.size() &&
          profile.native.types[actor.ai.type].scalar.type_d8[24] != 0) {
        actor.flag104 = 1u;
      }
      actor.protection8c9 = kScriptEquipDuration;
      if (chosenSlot < c.maintenance.size()) {
        c.maintenance[chosenSlot].flight110 = 0u;
        c.maintenance[chosenSlot].flight809 = kScriptEquipDuration;
      }
      if (chosenSlot < c.execution.size())
        c.execution[chosenSlot].dirtyValue = 1;
    }
  }
  // Exact Chaos.exe 0x00569077..0x005690af -> 0x005097b0: EVT DEPLOYMENT ArtefactN
  // bounds-checks artId against the objects.cfg table ([0x6b1254]/[0x6b1250]) and
  // populates creature inventory slot count (Data4 initialCharges) and magnitude (Data1).
  if (!dep.artefacts.empty()) {
    for (std::int32_t artId : dep.artefacts) {
      if (artId < 0)
        continue;
      const auto *spec =
          profile.artifactCatalog.find(static_cast<std::uint32_t>(artId));
      const unsigned initCount = spec ? std::max(1u, spec->initialCharges) : 1u;
      const unsigned initMag =
          (spec && spec->data1 > 0) ? static_cast<unsigned>(spec->data1) : 1u;
      bool alreadyInInv = false;
      for (const auto &slot : actor.inventory) {
        if (slot.available && static_cast<std::int32_t>(slot.kind) == artId) {
          alreadyInInv = true;
          break;
        }
      }
      if (!alreadyInInv && actor.inventoryCount < actor.inventory.size()) {
        for (auto &slot : actor.inventory) {
          if (!slot.available) {
            slot.available = 1u;
            slot.kind = static_cast<unsigned>(artId);
            slot.count = initCount;
            slot.magnitude = initMag;
            ++actor.inventoryCount;
            break;
          }
        }
      }
    }
  }
  // Exact Chaos.exe EVT DEPLOYMENT status setters (0x00568e09..0x00568ffb):
  // +0x374 Invisibility -> +0x8c (specialVision), +0x378 Bloodlust -> +0x94 (timer94),
  // +0x37c IronSkin -> +0x90 (mitigation90), +0x380 Haste -> +0x778 (status778),
  // +0x384 Levitation -> 0x520c70 (flag104/status819), +0x388 GorgonStare -> 0x50d060 (applied
  // after commands.reset in applyDeployment), +0x38c EarthBind -> 0x520fe0/0x51ef60 (flight110),
  // +0x398 InitialPoison -> +0x8d5 (status8d5).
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
  if (dep.levitationTicks && *dep.levitationTicks > 0) {
    actor.blockDE3 = 0u;
    actor.flag104 = 1u;
    if (chosenSlot < c.maintenance.size()) {
      c.maintenance[chosenSlot].status114 = 0u;
      c.maintenance[chosenSlot].status819 = static_cast<unsigned>(*dep.levitationTicks);
    }
    if (chosenSlot < c.execution.size())
      c.execution[chosenSlot].dirtyValue = 1;
  }
  if (dep.earthBindTicks && *dep.earthBindTicks > 0) {
    actor.flag104 = 0u;
    actor.ai.flying = 0;
    if (chosenSlot < c.maintenance.size()) {
      c.maintenance[chosenSlot].flight809 = 0u;
      c.maintenance[chosenSlot].status819 = 0u;
      c.maintenance[chosenSlot].flight110 = static_cast<unsigned>(*dep.earthBindTicks);
    }
    if (chosenSlot < c.execution.size())
      c.execution[chosenSlot].dirtyValue = 1;
  }
  if (dep.initialPoison && *dep.initialPoison > 0) {
    if (chosenSlot < c.maintenance.size())
      c.maintenance[chosenSlot].status8d5 = static_cast<unsigned>(*dep.initialPoison);
  }
  if (dep.unsummonDuration && *dep.unsummonDuration > 0 &&
      chosenSlot < c.maintenance.size()) {
    c.maintenance[chosenSlot].lifespan = static_cast<unsigned>(*dep.unsummonDuration);
  } else if (dep.illusion && chosenSlot < c.maintenance.size() &&
             c.maintenance[chosenSlot].lifespan == 0u) {
    c.maintenance[chosenSlot].lifespan = 1000u;
  }
  // Exact Chaos.exe 0x00568dea..0x00568e09 (G03): set undead flag (+0xf8 = 1)
  // and push color 3 (0x54dcb0) when status slot (+0x98 / invisibility) is clear.
  if (dep.undead) {
    actor.ai.physical = 1u;
    if (actor.specialVision == 0u)
      pushActorColorBit(c, chosenSlot, 3u);
  }

  // Apply scripted deployment AI directives (exact Chaos.exe 0x005690bb & 0x00569169..0x005691d9):
  actor.ai.flag704 = (!isWiz && dep.guard) ? 1u : 0u;
  if (chosenSlot < c.execution.size()) {
    auto &exec = c.execution[chosenSlot];
    exec.fearBias = (!isWiz && dep.guard) ? 5 : 0;
    if (dep.wanderMode)
      exec.roamKind = *dep.wanderMode;
    if (dep.wanderRange && *dep.wanderRange != 0) {
      exec.roamRange = std::clamp(*dep.wanderRange, 0, 64);
    } else if (dep.guard) {
      exec.roamRange = 0;
    }
    if (dep.wanderDistance && *dep.wanderDistance != 0)
      exec.roamAnnulus = std::clamp(*dep.wanderDistance, 0, 64);
    if (dep.wanderDelay && *dep.wanderDelay != 0)
      exec.roamInterval = std::clamp(*dep.wanderDelay, 0, 1000);
    if (dep.aggression && *dep.aggression != 0)
      exec.fearBias = *dep.aggression;
  }
}

void assignDeploymentInitialFacing(cs::Continuation &c, const Profile &profile,
                                   unsigned chosenSlot, int owner, bool isWiz,
                                   cs::model::Cell stand) {
  // Exact Chaos.exe Creature::Spawn initial facing (0x00506ac0..0x00506bcc):
  // wizards and creatures without a living owner wizard face direction 3 (SE);
  // creatures with a living owner wizard face toward their owner wizard (0x00508250).
  if (chosenSlot >= c.actions.motion.size() || chosenSlot >= c.execution.size())
    return;
  unsigned initDir = 3u;
  if (!isWiz && c.native.wizards) {
    for (const auto &ctrl : c.native.wizards->controllers) {
      if (ctrl.actor < c.world.creatures.size()) {
        const auto &wiz = c.world.creatures[ctrl.actor];
        if (wiz.ai.active && wiz.ai.health > 0u && wiz.ai.owner == owner) {
          const auto dims = c.world.dimensions;
          int dx = wiz.ai.position.x - stand.x;
          int dy = wiz.ai.position.y - stand.y;
          if (dims.x > 0) {
            if (dx > dims.x / 2) dx -= dims.x;
            else if (dx < -dims.x / 2) dx += dims.x;
          }
          if (dims.y > 0) {
            if (dy > dims.y / 2) dy -= dims.y;
            else if (dy < -dims.y / 2) dy += dims.y;
          }
          if (auto f = cs::nativeFacingFromDelta(dx, dy, profile.native.cameraTurn, false))
            initDir = f->direction;
          break;
        }
      }
    }
  }
  c.actions.motion[chosenSlot].direction = initDir;
  c.execution[chosenSlot].animationFacing =
      (initDir - 2u * profile.native.cameraTurn) & 7u;
}

} // namespace

unsigned CampaignMissionSession::chooseDeploymentSlot(
    const cs::Continuation &c, const game::ScenarioDeploymentAction &dep,
    int owner, bool isWiz, unsigned firstCreatureSlot) const {
  // Pick slot:
  // - Player wizard re-deployment (e.g. GreekScript4 "Deploy Cornelius") reuses slot 0.
  // - Rival wizard deployment matches a dormant controller slot (1..firstCreatureSlot-1)
  //   already owned by this army, preserving the owner-planner commander invariant.
  // - Additional wizards (e.g. third-army NPC wizards without a controller slot) and all
  //   creatures use free slots >= firstCreatureSlot.
  if (isWiz && owner == 0 && !dep.characterName.empty() &&
      eqIgnoreCase(dep.characterName, config_.playerName)) {
    return 0u;
  }
  if (isWiz && c.native.wizards) {
    for (const auto &ctrl : c.native.wizards->controllers) {
      if (ctrl.actor > 0 && ctrl.actor < c.world.creatures.size() &&
          c.world.creatures[ctrl.actor].ai.owner == owner &&
          !c.world.creatures[ctrl.actor].ai.active) {
        return ctrl.actor;
      }
    }
    if (!dep.characterName.empty()) {
      if (const auto *existing = findActor(dep.characterName);
          existing && existing->isWizard && existing->slot > 0 &&
          existing->slot < firstCreatureSlot &&
          existing->slot < c.world.creatures.size() &&
          c.world.creatures[existing->slot].ai.owner == owner) {
        return existing->slot;
      }
    }
  }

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
        c.world.creatures[existing->slot].ai.health > 0u &&
        canUseCreatureSlot(existing->slot)) {
      return existing->slot;
    }
  }
  // Find dormant slot >= firstCreatureSlot first, else recycle a dead slot.
  for (unsigned s = firstCreatureSlot; s < c.world.creatures.size(); ++s) {
    if (!c.world.creatures[s].ai.active && canUseCreatureSlot(s))
      return s;
  }
  for (unsigned s = firstCreatureSlot; s < c.world.creatures.size(); ++s) {
    if (c.world.creatures[s].ai.health == 0 && canUseCreatureSlot(s))
      return s;
  }
  return UINT32_MAX;
}

bool CampaignMissionSession::initializeDeployedActor(
    cs::Continuation &c, const game::ScenarioDeploymentAction &dep,
    unsigned chosenSlot, int owner, bool isWiz, unsigned requestedSpecies,
    unsigned firstCreatureSlot, std::uint32_t &chosenGen) {
  auto &actor = c.world.creatures[chosenSlot];
  const bool reusingActiveActor = actor.ai.active;
  cs::NativeCreatureGeometry geom(c, profile_.native);
  if (actor.ai.active)
    geom.reserve(actor, actor.ai.position, false);

  if (!isWiz) {
    unsigned effectiveSpecies = requestedSpecies;
    if (!profile_.dynamicSpecies.count(effectiveSpecies)) {
      // Fallback to first loaded ordinary combatant species in profile if a
      // campaign script names a species not bundled into a bounded test fixture.
      bool foundFallback = false;
      for (const auto &kv : profile_.dynamicSpecies) {
        if (cs::isOrdinaryCombatType(kv.first)) {
          effectiveSpecies = kv.first;
          foundFallback = true;
          break;
        }
      }
      if (!foundFallback)
        return false;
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
    actor.hazardSensitive = wizDef.burnDamage != 0u ? 1u : 0u;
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
      if (c.native.wizards && chosenSlot < c.native.wizards->usedSummonSlots.size())
        c.native.wizards->usedSummonSlots[chosenSlot] = 0u;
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
  applyDeploymentStatusesAndDirectives(c, profile_, dep, actor, chosenSlot, isWiz);
  return true;
}

namespace {

std::optional<cs::model::Cell> findActiveArtefactAnchor(const cs::Continuation &c,
                                                        std::int32_t artefactId) {
  const unsigned wantedArt = static_cast<unsigned>(std::max<std::int32_t>(0, artefactId));
  for (const auto &obj : c.native.worldObjects) {
    if (obj.active && obj.objectType == wantedArt)
      return obj.position;
  }
  return std::nullopt;
}

bool hasFreeWizardEffectSlot(const cs::Continuation &c) {
  if (!c.native.wizards || c.native.wizards->effects.empty())
    return true;
  for (const auto &ef : c.native.wizards->effects) {
    if (!ef.active)
      return true;
  }
  return false;
}

void applyDeploymentRankPromotion(cs::Continuation &c, const Profile &profile,
                                  const game::ScenarioDeploymentAction &dep, unsigned slot,
                                  std::uint32_t gen) {
  if (dep.rank.empty())
    return;
  if (eqIgnoreCase(dep.rank, "LORD")) {
    grantPe32TrapPromotion(c, profile, {slot, gen}, game::Pe32TrapPromotion::Lord);
  } else if (eqIgnoreCase(dep.rank, "KING")) {
    grantPe32TrapPromotion(c, profile, {slot, gen}, game::Pe32TrapPromotion::King);
  }
}

// Exact Chaos.exe 0x005692d0..0x00569348: EVT DEPLOYMENT InitialHealth is a
// percentage of GetMaxHealth() (including values > 100%, e.g. Giant 140% = 588).
// Returns true if the resulting HP is 0 and the actor was deactivated as dead.
bool applyDeploymentInitialHealthScaling(cs::Continuation &c, const Profile &profile,
                                         const game::ScenarioDeploymentAction &dep,
                                         cs::model::AutonomousCreature &actor, unsigned slot,
                                         unsigned firstCreatureSlot,
                                         std::optional<std::uint32_t> restoreGenOnDeath,
                                         bool refreshOwnerSourcesOnWizardDeath) {
  if (!dep.initialHealth || *dep.initialHealth < 0)
    return false;
  const unsigned scaledHp = static_cast<unsigned>(
      (std::uint64_t(actor.ai.maximumHealth) * std::uint64_t(*dep.initialHealth)) / 100u);
  actor.ai.health = scaledHp;
  if (scaledHp != 0u)
    return false;

  cs::NativeCreatureGeometry geom(c, profile.native);
  actor.ai.active = false;
  geom.reserve(actor, actor.ai.position, false);
  if (restoreGenOnDeath && slot < c.generations.size())
    c.generations[slot] = *restoreGenOnDeath;
  resetCombatSlot(c, slot, actor.ai.maximumHealth);
  if (slot >= firstCreatureSlot) {
    if (c.native.worldSummonGenerations && slot < c.native.worldSummonGenerations->size())
      (*c.native.worldSummonGenerations)[slot] = 0u;
    if (c.native.wizards && slot < c.native.wizards->usedSummonSlots.size())
      c.native.wizards->usedSummonSlots[slot] = 0u;
    syncMixedSummonSource(c, slot);
  } else if (refreshOwnerSourcesOnWizardDeath && c.native.ownerSources) {
    cs::updateNativeWorldPlannerSources(c);
  }
  return true;
}

void assignDeployedActorRegion(cs::Continuation &c, const Profile &profile,
                               cs::NativeCreatureGeometry &geom,
                               cs::model::AutonomousCreature &actor, cs::model::Cell stand) {
  if (c.native.regions.empty())
    return;
  const auto regQuery =
      cs::nativeRegionalQuery(geom, actor, {actor.ai.slot, actor.ai.owner, 0, 0});
  const auto regServices = cs::nativeRegionalServices(c, profile.native, geom, actor);
  int bestReg = cs::model::lookupNavigationRegion(c.native.regions, stand, regQuery,
                                                  c.world.dimensions, profile.native.boundary, 0, 0,
                                                  regServices);
  if (bestReg < 0) {
    int bestDist = INT32_MAX;
    for (std::size_t ri = 0; ri < c.native.regions.size(); ++ri) {
      const int d =
          cs::model::creatureDistance(stand, c.native.regions[ri].position, c.world.dimensions);
      if (d < bestDist) {
        bestDist = d;
        bestReg = int(ri);
      }
    }
  }
  actor.region = bestReg;
}

void registerDeployedSummonOwnership(cs::Continuation &c,
                                     const cs::model::AutonomousCreature &actor, unsigned slot,
                                     std::uint32_t gen, bool isWiz, unsigned firstCreatureSlot) {
  // Register summon-slot ownership BEFORE EVT Rank promotion (grantPe32TrapPromotion
  // writes veterancy XP and immediately re-validates checkBackend(c, true), which
  // rejects XP on a slot whose worldSummonGenerations != 0 and usedSummonSlots == 0).
  const bool plannerSummonEligible =
      !isWiz && cs::isOrdinaryCombatType(actor.ai.type) && actor.ai.kind == 1;
  if (plannerSummonEligible && slot >= firstCreatureSlot) {
    if (c.native.worldSummonGenerations && slot < c.native.worldSummonGenerations->size())
      (*c.native.worldSummonGenerations)[slot] = gen;
    if (c.native.wizards && slot < c.native.wizards->usedSummonSlots.size())
      c.native.wizards->usedSummonSlots[slot] = 1u;
    syncMixedSummonSource(c, slot);
  } else if (slot >= firstCreatureSlot) {
    if (c.native.worldSummonGenerations && slot < c.native.worldSummonGenerations->size())
      (*c.native.worldSummonGenerations)[slot] = 0u;
    if (c.native.wizards && slot < c.native.wizards->usedSummonSlots.size())
      c.native.wizards->usedSummonSlots[slot] = 0u;
    syncMixedSummonSource(c, slot);
  } else if (c.native.ownerSources) {
    cs::updateNativeWorldPlannerSources(c);
  }
}

std::int32_t resolveRivalWizardBindingSpecies(const std::vector<MissionActorBinding> &actors,
                                              const MissionActorBinding *existing,
                                              unsigned requestedSpecies, bool isWiz,
                                              unsigned chosenSlot) {
  std::int32_t bindingSpecies = static_cast<std::int32_t>(requestedSpecies);
  if (!isWiz || chosenSlot == 0u)
    return bindingSpecies;
  // Exact Chaos.exe: rival wizards deployed via EVT Wizard=True are assigned
  // PE32 species 24, 25, 26 sequentially in deployment order regardless of any
  // script CreatureType field (e.g. CelticScript7 EVENT_2 Percival -> 24,
  // MedievalScript4 EVENT_14 Ambrosius -> 26).
  if (existing && existing->isWizard && existing->speciesId >= 24 && existing->speciesId <= 26)
    return existing->speciesId;

  std::array<bool, 3> used{};
  for (const auto &a : actors) {
    if (a.isWizard && a.speciesId >= 24 && a.speciesId <= 26)
      used[static_cast<std::size_t>(a.speciesId - 24)] = true;
  }
  for (std::size_t idx = 0; idx < used.size(); ++idx) {
    if (!used[idx])
      return static_cast<std::int32_t>(24 + idx);
  }
  return 24;
}

void upsertMissionActorBinding(std::vector<MissionActorBinding> &actors,
                               MissionActorBinding *existing, const std::string &actorName,
                               const game::ScenarioDeploymentAction &dep, unsigned chosenSlot,
                               std::uint32_t chosenGen, int owner, std::int32_t bindingSpecies,
                               bool isWiz, cs::model::Cell placedCell,
                               game::Point placedScriptPos) {
  if (existing) {
    existing->slot = chosenSlot;
    existing->generation = chosenGen;
    existing->owner = owner;
    existing->army = dep.army.empty() ? existing->army : dep.army;
    existing->speciesId = bindingSpecies;
    existing->isWizard = isWiz;
    existing->keyCharacter = dep.keyCharacter;
    existing->guard = dep.guard;
    existing->exited = false;
    existing->artefacts = dep.artefacts;
    existing->lastArenaPosition = placedCell;
    existing->lastScriptPosition = placedScriptPos;
    return;
  }
  MissionActorBinding b;
  b.name = actorName;
  b.army = dep.army.empty() ? actorName : dep.army;
  b.slot = chosenSlot;
  b.generation = chosenGen;
  b.owner = owner;
  b.speciesId = bindingSpecies;
  b.isWizard = isWiz;
  b.keyCharacter = dep.keyCharacter;
  b.guard = dep.guard;
  b.artefacts = dep.artefacts;
  b.lastArenaPosition = placedCell;
  b.lastScriptPosition = placedScriptPos;
  actors.push_back(std::move(b));
}

} // namespace

void CampaignMissionSession::applyDeployment(const game::ScenarioDeploymentAction &dep) {
  const int owner = ensureArmyOwner(dep.army.empty() ? dep.characterName : dep.army);
  // Exact Chaos.exe 0x00568b73..0x00568b82: wizard species are {0, 24, 25, 26}.
  const bool isWiz =
      dep.wizard ||
      (dep.creatureType &&
       (*dep.creatureType == 0 || (*dep.creatureType >= 24 && *dep.creatureType <= 26)));
  const unsigned requestedSpecies =
      isWiz ? 0u : (dep.creatureType && *dep.creatureType > 0 ? unsigned(*dep.creatureType) : 10u);

  // Exact Chaos.exe EVT DEPLOYMENT: when a named DeploymentLocation does not
  // exist on the generated region map (e.g. an unselected Random section such
  // as GM12/GL10), skip spawning rather than falling back to (5, 5, 2).
  const bool artefactAnchored =
      eqIgnoreCase(dep.deploymentType, "ARTEFACT") || dep.deployNextToArtefactId.has_value();
  if (!dep.locationName.empty() && !dep.resolvedLocation && dep.deployNextToCharacter.empty() &&
      !artefactAnchored) {
    return;
  }
  game::Point scriptPos{5, 5, 2};
  bool resolvedFromCharacter =
      eqIgnoreCase(dep.deploymentType, "CHARACTER") ||
      (!dep.deployNextToCharacter.empty() && dep.locationName.empty());
  if (dep.resolvedLocation) {
    scriptPos = *dep.resolvedLocation;
  } else if (!dep.deployNextToCharacter.empty()) {
    if (const auto *other = findActor(dep.deployNextToCharacter)) {
      scriptPos = other->lastScriptPosition;
      resolvedFromCharacter = true;
    } else if (!artefactAnchored) {
      // Exact Chaos.exe 0x00568a64..0x00568af7: DeploymentType=CHARACTER
      // (DeployNextToCharacter) skips spawning when the anchor character has
      // not been deployed into battle yet (e.g. GreekScript3 EVENT_48/49
      // referencing Dionysus before his deployment).
      return;
    }
  }

  unsigned chosenSlot = UINT32_MAX;
  std::uint32_t chosenGen = 0;
  cs::model::Cell placedCell{};
  bool deployedDead = false;

  session_.mutateWithCommands([&](cs::Continuation &c,
                                  cs::model::OwnedCreatureCommands &commands) {
    // Exact Chaos.exe 0x00568631..0x0056868d (DeployLocationType == 3 ARTEFACT):
    // scan active world objects for the anchor artefact's position.
    std::optional<cs::model::Cell> artefactAnchorArena;
    if (artefactAnchored && dep.deployNextToArtefactId) {
      artefactAnchorArena = findActiveArtefactAnchor(c, *dep.deployNextToArtefactId);
      if (!artefactAnchorArena && !dep.resolvedLocation)
        return;
    }

    if (dep.deployedArtefact && *dep.deployedArtefact > 0) {
      cs::model::Cell dropOrigin = artefactAnchorArena.value_or(
          config_.coordTransform.toArena(scriptPos, c.world.dimensions.z));
      // Exact Chaos.exe 0x00568760 / 0x00568785: standalone artefact deployed
      // next to a character offsets X by +1 before calling FindDropCell.
      if (resolvedFromCharacter && !artefactAnchorArena) {
        dropOrigin.x += 1;
        if (c.world.dimensions.x > 0)
          dropOrigin.x %= c.world.dimensions.x;
      }
      (void)deployStandaloneArtefact(c, profile_, dropOrigin, owner,
                                     static_cast<unsigned>(*dep.deployedArtefact));
    }
    if (dep.characterName.empty() && !dep.creatureType && !dep.wizard)
      return;

    const unsigned firstCreatureSlot =
        (c.native.wizards && !c.native.wizards->controllers.empty())
            ? unsigned(c.native.wizards->controllers.size())
            : 2u;
    const auto *existingNamed = dep.characterName.empty() ? nullptr : findActor(dep.characterName);
    const bool alreadyActiveNamed =
        existingNamed != nullptr && existingNamed->slot < c.world.creatures.size() &&
        c.world.creatures[existingNamed->slot].ai.active &&
        c.world.creatures[existingNamed->slot].ai.health > 0u;
    // Exact Chaos.exe 0x00568adc: EffectManager::Alloc pool check when deploying
    // a new character via summon effect (0x40 / 0x29). Skip spawn when the
    // effect pool is completely exhausted and actor is not already active.
    if (!alreadyActiveNamed && !hasFreeWizardEffectSlot(c))
      return;

    // Exact Chaos.exe 0x005688e4..0x0056893d -> 0x00568be0:
    // If the named DeployedCharacter is already ALIVE_IN_BATTLE (e.g. MedievalScript10
    // EVENT_4 re-deploying Cornelius with InitialMana=0, or boss mana/buff re-deploys),
    // apply deployment directives in place and return WITHOUT relocating or resetting.
    if (alreadyActiveNamed) {
      chosenSlot = existingNamed->slot;
      chosenGen = chosenSlot < c.generations.size() ? c.generations[chosenSlot] : 1u;
      auto &actor = c.world.creatures[chosenSlot];
      placedCell = actor.ai.position;
      applyDeploymentRankPromotion(c, profile_, dep, chosenSlot, chosenGen);
      if (applyDeploymentInitialHealthScaling(c, profile_, dep, actor, chosenSlot,
                                              firstCreatureSlot, std::nullopt, true)) {
        deployedDead = true;
        return;
      }
      applyDeploymentStatusesAndDirectives(c, profile_, dep, actor, chosenSlot, isWiz);
      return;
    }

    chosenSlot = chooseDeploymentSlot(c, dep, owner, isWiz, firstCreatureSlot);
    if (chosenSlot == UINT32_MAX)
      return;
    const std::uint32_t priorGen =
        chosenSlot < c.generations.size() ? c.generations[chosenSlot] : 0u;
    if (!initializeDeployedActor(c, dep, chosenSlot, owner, isWiz, requestedSpecies,
                                 firstCreatureSlot, chosenGen)) {
      if (chosenSlot < c.generations.size())
        c.generations[chosenSlot] = priorGen;
      chosenSlot = UINT32_MAX;
      return;
    }

    auto &actor = c.world.creatures[chosenSlot];
    cs::NativeCreatureGeometry geom(c, profile_.native);
    auto arenaTarget = artefactAnchorArena.value_or(
        config_.coordTransform.toArena(scriptPos, c.world.dimensions.z));
    // Exact Chaos.exe 0x00568a8c / 0x00568ab5: DeploymentType=CHARACTER
    // (DeployNextToCharacter) offsets X by +1 before summoning via Effect 0x29/0x40.
    if (resolvedFromCharacter && !artefactAnchorArena && c.world.dimensions.x > 0)
      arenaTarget.x = (arenaTarget.x + 1) % c.world.dimensions.x;
    const bool canFly = (actor.ai.type < profile_.native.types.size() &&
                         profile_.native.types[actor.ai.type].canFly) ||
                        actor.flag104 != 0u;
    const auto stand = findLegalStandNear(c, actor, arenaTarget, canFly);
    if (!stand) {
      actor.ai.active = false;
      actor.ai.health = 0;
      if (chosenSlot < c.generations.size())
        c.generations[chosenSlot] = priorGen;
      resetCombatSlot(c, chosenSlot, actor.ai.maximumHealth);
      chosenSlot = UINT32_MAX;
      return;
    }

    actor.ai.active = true;
    actor.ai.position = *stand;
    if (canFly && !geom.ground(actor, *stand))
      actor.ai.flying = 1u;
    actor.ai.home = *stand;
    actor.destination = *stand;
    actor.chosenDestination = *stand;
    assignDeployedActorRegion(c, profile_, geom, actor, *stand);
    if (chosenSlot < c.execution.size())
      c.execution[chosenSlot].roamHome = *stand;
    geom.snap(actor, *stand);
    geom.reserve(actor, *stand, true);
    if (chosenSlot < c.native.pe32PhaseSlots.size())
      c.native.pe32PhaseSlots[chosenSlot] = c.native.nextPe32PhaseSlot++;
    assignDeploymentInitialFacing(c, profile_, chosenSlot, owner, isWiz, *stand);
    commands.reset(actor);
    // Exact Chaos.exe 0x00568f0d..0x00568f1d: EVT DEPLOYMENT +0x388 GorgonStare
    // calls Creature::Stun(ticks, mode=1, force=0) (0x0050d060) after spawn reset.
    if (!isWiz && dep.gorgonStareTicks && *dep.gorgonStareTicks > 0) {
      actor.mode = 1u;
      if (chosenSlot < c.execution.size()) {
        c.execution[chosenSlot].absorptionTimer = static_cast<unsigned>(*dep.gorgonStareTicks);
        c.execution[chosenSlot].dirtyValue = 1;
      }
      commands.transition(actor, 8u);
    }
    placedCell = *stand;

    registerDeployedSummonOwnership(c, actor, chosenSlot, chosenGen, isWiz, firstCreatureSlot);
    // Exact Chaos.exe EVT DEPLOYMENT Rank promotion (LORD +50%, KING +100% HP/MR/combat)
    // runs before InitialHealth % scaling (0x00568c96..0x00568ced -> 0x514e40, no wizard gate here).
    applyDeploymentRankPromotion(c, profile_, dep, chosenSlot, chosenGen);
    if (applyDeploymentInitialHealthScaling(c, profile_, dep, actor, chosenSlot, firstCreatureSlot,
                                            priorGen, false)) {
      deployedDead = true;
      return;
    }
  });

  if (chosenSlot == UINT32_MAX)
    return;
  ++stats_.deploymentsExecuted;
  if (deployedDead)
    return;

  const std::string actorName =
      dep.characterName.empty() ? ("Unit_" + std::to_string(chosenSlot)) : dep.characterName;
  auto *existing = findActorMutable(actorName);
  const std::int32_t bindingSpecies = resolveRivalWizardBindingSpecies(
      actors_, existing, requestedSpecies, isWiz, chosenSlot);
  // When deployment displaced the actor off the authored arenaTarget cell
  // (e.g. Celtic R4 EVENT_60 C4ALLFaun displaced off occupied CV0 PoP),
  // record the actual placed script coordinates so DependentLocation / NotAtLocation
  // predicates observe the real position instead of the occupied authored cell.
  const auto authoredArenaPos =
      config_.coordTransform.toArena(scriptPos, session_.continuation().world.dimensions.z);
  const game::Point placedScriptPos =
      (placedCell == authoredArenaPos) ? scriptPos : config_.coordTransform.toScript(placedCell);
  upsertMissionActorBinding(actors_, existing, actorName, dep, chosenSlot, chosenGen, owner,
                            bindingSpecies, isWiz, placedCell, placedScriptPos);
}

void CampaignMissionSession::applyScriptedWizardCast(
    const game::ScenarioCommandAction &cmd, const MissionActorBinding *actor) {
  const auto &c = session_.continuation();
  const unsigned spell = static_cast<unsigned>(*cmd.spellToCast);
  auto upperAscii = [](std::string s) {
    for (char &ch : s)
      if (ch >= 'a' && ch <= 'z')
        ch = char(ch - 'a' + 'A');
    return s;
  };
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

  if (cmd.spellToCast && *cmd.spellToCast > 0 && actor->isWizard) {
    applyScriptedWizardCast(cmd, actor);
    return;
  }

  game::CreatureIntent intent;
  intent.actor = {actor->slot, actor->generation};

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
  if (destScript) {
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

void CampaignMissionSession::applyPortal(std::uint32_t eventId,
                                         const game::ScenarioPortalAction &portal) {
  ++stats_.portalsOpened;
  MissionPortal mp;
  mp.eventId = eventId;
  mp.locationName = portal.portalLocation;
  mp.countdown = portal.countdown;
  mp.open = true;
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
  // Exact Chaos.exe 0x0049635F -> 0x004F5B00: snap portal to a legal ground
  // stand and verify reachability from the player wizard via regional A*
  // (budget 500, no danger/traffic penalties).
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
  if (!regionalSnapped && !cont.world.creatures.empty()) {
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
      // Exact Chaos.exe 0x00569934 (ScriptManager::ExecutePortal G04):
      // When DependentCharacter == PortalCharacter && DependentCharacterStatus ==
      // DEAD_IN_BATTLE (2), run 0x50d060(-1, 3, 0) freeze + set status8cd = 0x37 (55),
      // and force ET 0x3e (non-capture) when the actor is airborne (+0x108 / flying != 0).
      const bool depDeadCapture =
          eqIgnoreCase(portal.dependentCharacter, portal.portalCharacter) &&
          game::simulation::pe32EvtParseDependentCharStatus(
              portal.dependentCharacterStatus) ==
              game::simulation::Pe32EvtDependentCharStatus::DeadInBattle;
      bool actorAirborne = false;
      if (a->slot < cont.world.creatures.size()) {
        actorAirborne = cont.world.creatures[a->slot].ai.flying != 0;
      }
      if (depDeadCapture) {
        session_.mutate([&](cs::Continuation &c) {
          if (a->slot < c.world.creatures.size()) {
            auto &cr = c.world.creatures[a->slot];
            if (cr.ai.active) {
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
        mp.entryElapsedTicks = 0;
        mp.exitingSlot = a->slot;
      }
    }
  }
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

  // Add an observation point at the portal so the player can see the exit portal,
  // and emit immediate portal SFX when Sound is configured with SoundDelay == 0
  // (exact Chaos.exe 0x00569c33..0x00569c61).
  session_.mutate([&](cs::Continuation &c) {
    cs::NativeObservationPoint op;
    op.position = mp.arenaPosition;
    op.owner = 0;
    op.range = 6;
    op.permanent = true;
    op.trueSight = false;
    addObservationPoint(c, op);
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
    cs::NativeCreatureGeometry geom(c, profile_.native);

    // 1. Resolve target cell (0x0056748b..0x00567620):
    //    SpeechLocation -> SpeechArtefact active world object -> player wizard fallback.
    std::optional<cs::model::Cell> targetArena;
    if (!dlg.locationName.empty() && dlg.resolvedLocation) {
      targetArena = config_.coordTransform.toArena(*dlg.resolvedLocation, c.world.dimensions.z);
    } else if (!dlg.speechArtefact.empty()) {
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
          if (obj.active && static_cast<int>(obj.objectType) == wantedArt) {
            targetArena = obj.position;
            break;
          }
        }
      }
    }
    if (!targetArena && !c.world.creatures.empty() && isLiving(c.world.creatures[0]))
      targetArena = c.world.creatures[0].ai.position;
    if (!targetArena && dlg.resolvedLocation)
      targetArena = config_.coordTransform.toArena(*dlg.resolvedLocation, c.world.dimensions.z);
    if (!targetArena)
      return;

    const unsigned firstCreatureSlot =
        (c.native.wizards && !c.native.wizards->controllers.empty())
            ? unsigned(c.native.wizards->controllers.size())
            : 2u;
    auto isPlannerOwned = [&](unsigned s) {
      if (!c.native.ownerPlanner)
        return false;
      const auto &primary = *c.native.ownerPlanner;
      return primary.actor == s ||
             std::find(primary.members.begin(), primary.members.end(), s) !=
                 primary.members.end();
    };

    // 2. Despawn prior active Hermes if present (0x00567630..0x00567672),
    //    and reuse Hermes's previously allocated dynamic pool slot when valid.
    unsigned reuseSlot = UINT32_MAX;
    if (const auto *existing = findActor("Hermes")) {
      if (existing->slot >= firstCreatureSlot &&
          existing->slot < c.world.creatures.size() &&
          !isPlannerOwned(existing->slot)) {
        auto &prev = c.world.creatures[existing->slot];
        if (prev.ai.active) {
          geom.reserve(prev, prev.ai.position, false);
          prev.ai.motion = false;
          prev.ai.health = 0;
          prev.ai.active = false;
          if (existing->slot < c.maintenance.size())
            c.maintenance[existing->slot].status8cd = 0;
          syncMixedSummonSource(c, existing->slot);
        }
        reuseSlot = existing->slot;
      }
    }

    // 3. Allocate a dynamic pool slot (only reservedPoolSlot slots so
    //    validateNativeWizardConfiguration stays satisfied for species 27).
    if (reuseSlot != UINT32_MAX) {
      chosenSlot = reuseSlot;
    } else {
      auto canAllocNew = [&](unsigned s) {
        if (isPlannerOwned(s))
          return false;
        if (c.native.worldSummonGenerations &&
            s < c.native.worldSummonGenerations->size() &&
            (*c.native.worldSummonGenerations)[s] == 0u) {
          return false;
        }
        return true;
      };
      for (unsigned s = firstCreatureSlot; s < c.world.creatures.size(); ++s) {
        if (!c.world.creatures[s].ai.active && canAllocNew(s)) {
          chosenSlot = s;
          break;
        }
      }
      if (chosenSlot == UINT32_MAX) {
        for (unsigned s = firstCreatureSlot; s < c.world.creatures.size(); ++s) {
          if (c.world.creatures[s].ai.health == 0 && canAllocNew(s)) {
            chosenSlot = s;
            break;
          }
        }
      }
    }
    if (chosenSlot == UINT32_MAX)
      return;

    auto &actor = c.world.creatures[chosenSlot];
    if (actor.ai.active)
      geom.reserve(actor, actor.ai.position, false);

    // 4. Populate species 27 (Hermes) owned by Cornelius (owner 0).
    //    Keep c.generations[chosenSlot] unchanged because worldSummonGenerations[chosenSlot]
    //    is cleared to 0 for non-ordinary species (Runtime::project requires matching generation).
    chosenGen = chosenSlot < c.generations.size() ? c.generations[chosenSlot] : 1u;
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
    if (chosenSlot < c.native.animation.size())
      c.native.animation[chosenSlot] = {};
    if (chosenSlot < c.actions.motion.size())
      c.actions.motion[chosenSlot] = {};

    // 5. Find nearest legal flying cell (0x00567782 -> 0x004f5230).
    //    Check one layer above target first if ground cell is occupied by an object/unit,
    //    otherwise exact target cell or nearest airborne cell.
    cs::model::Cell probeTarget = *targetArena;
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
    const auto stand = findLegalStandNear(c, actor, probeTarget, /*allowAir=*/true);
    if (!stand) {
      actor.ai.active = false;
      actor.ai.health = 0;
      resetCombatSlot(c, chosenSlot, actor.ai.maximumHealth);
      // Clear summon-slot generation tag before returning: applyLoadedSpeciesToActor
      // already set actor.ai.type = 27u (non-ordinary), so leaving a non-zero
      // worldSummonGenerations entry would fail validateNativeWizards.
      if (c.native.worldSummonGenerations &&
          chosenSlot < c.native.worldSummonGenerations->size()) {
        (*c.native.worldSummonGenerations)[chosenSlot] = 0u;
      }
      if (c.native.wizards && chosenSlot < c.native.wizards->usedSummonSlots.size())
        c.native.wizards->usedSummonSlots[chosenSlot] = 0u;
      syncMixedSummonSource(c, chosenSlot);
      chosenSlot = UINT32_MAX;
      return;
    }

    actor.ai.active = true;
    actor.ai.position = *stand;
    actor.ai.flying = geom.ground(actor, *stand) ? 0u : 1u;
    actor.ai.home = *stand;
    actor.destination = *stand;
    actor.chosenDestination = *stand;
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

    // Exact Chaos.exe 0x0056781b: initial facing 5 (SW, toward camera).
    if (chosenSlot < c.actions.motion.size())
      c.actions.motion[chosenSlot].direction = 5u;
    if (chosenSlot < c.execution.size()) {
      c.execution[chosenSlot].animationFacing =
          (5u - 2u * profile_.native.cameraTurn) & 7u;
    }

    // Mark pool slot as non-summon (species 27 is not an ordinary combatant).
    if (c.native.worldSummonGenerations &&
        chosenSlot < c.native.worldSummonGenerations->size()) {
      (*c.native.worldSummonGenerations)[chosenSlot] = 0u;
    }
    if (c.native.wizards && chosenSlot < c.native.wizards->usedSummonSlots.size())
      c.native.wizards->usedSummonSlots[chosenSlot] = 0u;
    syncMixedSummonSource(c, chosenSlot);

    // 6. Exact Chaos.exe 0x00567a48..0x00567a7f:
    //    Reset (wait) when HermesWait == true, else issue immediate fly-away Move;
    //    always set status8cd = 200 (0xc8) lifetime countdown.
    commands.reset(actor);
    if (!dlg.hermesWait && c.world.dimensions.z > 0) {
      game::simulation::Pe32EvtHermesCaps caps;
      caps.width = static_cast<std::int32_t>(actor.width);
      caps.height = static_cast<std::int32_t>(actor.height);
      caps.canFly = actor.flag104 != 0u;
      caps.moveCategory = static_cast<std::int32_t>(actor.movementKind);
      std::vector<game::simulation::Pe32EvtHermesRegionLink> links;
      if (!c.native.regions.empty()) {
        const auto services = cs::nativeRegionalServices(c, profile_.native, geom, actor);
        const auto query = cs::nativeRegionalQuery(geom, actor, cs::model::ActorRegionQuery{});
        int curRegion = cs::model::lookupNavigationRegion(
            c.native.regions, actor.ai.position, query, c.world.dimensions,
            profile_.native.boundary, 0, 0, services);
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

    placedCell = *stand;
  });

  if (chosenSlot == UINT32_MAX)
    return;

  const auto placedScript = config_.coordTransform.toScript(placedCell);
  if (auto *existing = findActorMutable("Hermes")) {
    existing->army = config_.playerArmy;
    existing->owner = 0;
    existing->slot = chosenSlot;
    existing->generation = chosenGen;
    existing->speciesId = 27;
    existing->isWizard = false;
    existing->keyCharacter = false;
    existing->exited = false;
    existing->discovered = true;
    existing->lastArenaPosition = placedCell;
    existing->lastScriptPosition = placedScript;
  } else {
    MissionActorBinding binding;
    binding.name = "Hermes";
    binding.army = config_.playerArmy;
    binding.owner = 0;
    binding.slot = chosenSlot;
    binding.generation = chosenGen;
    binding.speciesId = 27;
    binding.isWizard = false;
    binding.keyCharacter = false;
    binding.exited = false;
    binding.discovered = true;
    binding.lastArenaPosition = placedCell;
    binding.lastScriptPosition = placedScript;
    actors_.push_back(std::move(binding));
  }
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

  // Exact Chaos.exe 0x0056748b..0x00567a80: when Hermes speaks (and is not
  // Disembodied), spawn the flying Hermes owl world-actor (species 27, owner 0,
  // status8cd = 200 lifetime) above the dialogue target before illumination.
  const std::string &dialogueSpeaker =
      !recordedDlg.speakingCharacter.empty() ? recordedDlg.speakingCharacter
                                             : recordedDlg.speakerName;
  if (eqIgnoreCase(dialogueSpeaker, "Hermes") && !recordedDlg.disembodied) {
    spawnHermesForDialogue(recordedDlg);
  }

  // Exact Chaos.exe 0x00566f86..0x00567bc0 (ScriptManager::ExecuteDialogue G03):
  //   - Roster path (speaker in script roster): when no explicit SpeechLocation
  //     is set, resolve live coordinates if alive, else cached death/exit
  //     coordinates (lastScriptPosition, 0x0056717a / 0x0056717f).
  //   - Non-roster path (not in roster and not Hermes): default empty portrait
  //     to "Redcap portrait" (0x00567ac6) and focus SpeechArtefact world position
  //     if SpeechLocation is unset.
  const MissionActorBinding *rosterSpeaker =
      !recordedDlg.speakingCharacter.empty()
          ? findActor(recordedDlg.speakingCharacter)
          : nullptr;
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

  // Exact Chaos.exe 0x00567065..0x005670d4 & 0x00567c6a..0x00567ca2:
  // Illuminate = True reveals an unseen speaking character (visible[0] = 30)
  // and adds a player observation point so fog-of-war illuminates the speaker
  // or speech location.
  if (recordedDlg.illuminate) {
    const MissionActorBinding *speaker = rosterSpeaker;
    session_.mutate([&](cs::Continuation &c) {
      std::optional<cs::model::Cell> revealCell;
      if (speaker && !speaker->exited && speaker->slot < c.world.creatures.size()) {
        auto &spActor = c.world.creatures[speaker->slot];
        if (isLiving(spActor)) {
          if (spActor.ai.visible[0] == 0)
            spActor.ai.visible[0] = 30;
          revealCell = spActor.ai.position;
        }
      }
      if (!revealCell && recordedDlg.resolvedLocation) {
        revealCell = config_.coordTransform.toArena(
            *recordedDlg.resolvedLocation, c.world.dimensions.z);
      }
      if (revealCell) {
        cs::NativeObservationPoint op;
        op.position = *revealCell;
        op.owner = 0;
        op.range = 6;
        op.remaining = 30u;
        op.permanent = false;
        op.trueSight = false;
        addObservationPoint(c, op);
      }
    });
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
