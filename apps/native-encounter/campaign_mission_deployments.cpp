#include "campaign_mission_internal.hpp"
#include "../../game/simulation/pe32_doors_traps.hpp"
#include "../../game/simulation/pe32_spell_mechanics.hpp"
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
    if (c.native.worldObjects.size() >= 128u)
      return false;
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
  if (dep.canCastOnAllies && c.native.wizards) {
    for (auto &ctrl : c.native.wizards->controllers) {
      if (ctrl.actor == chosenSlot) {
        ctrl.canCastOnAllies = *dep.canCastOnAllies;
        break;
      }
    }
  }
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
      // Exact Chaos.exe 0x00568d5b..0x00568dc0 (2=BOW): allocate a SpellEffect
      // (ET 0x34 / spell 78) and roll back bow equip if the effect pool is full.
      bool bowEffectAllocated = true;
      if (c.native.wizards && !c.native.wizards->effects.empty()) {
        bowEffectAllocated = false;
        for (auto &ef : c.native.wizards->effects) {
          if (!ef.active) {
            const unsigned prevGen = ef.generation;
            ef = {};
            ef.generation = prevGen + 1u;
            if (ef.generation == 0u)
              ef.generation = 1u;
            ef.active = true;
            ef.spell = 78u;
            ef.placement.active = true;
            ef.placement.type = 0x34u;
            cs::NativeExtendedEffect ex{};
            ex.kind = cs::NativeExtendedEffectKind::targetedBuff;
            ex.resolved = true;
            ex.source = chosenSlot;
            ex.target = chosenSlot;
            ex.owner = actor.ai.owner >= 0 ? unsigned(actor.ai.owner) : 0u;
            ex.origin = actor.ai.position;
            ex.aim = actor.ai.position;
            ex.remainingTicks = kScriptEquipDuration;
            ex.pulseInterval = 1u;
            ef.extended = std::move(ex);
            bowEffectAllocated = true;
            break;
          }
        }
      }
      if (bowEffectAllocated) {
        actor.rangedDistance =
            static_cast<unsigned>(game::kPe32ScythianBowDefaultRangeTiles);
        if (chosenSlot < c.maintenance.size())
          c.maintenance[chosenSlot].status8c5 = kScriptEquipDuration;
        if (chosenSlot < c.execution.size()) {
          c.execution[chosenSlot].rangedDeadline = 0u;
          c.execution[chosenSlot].dirtyValue = 1;
        }
      }
    } else if (equip == game::simulation::Pe32EvtEquipment::Wings) {
      // Exact Chaos.exe 0x0051ff00 mode 3 (Ornithopter / WINGS): grant flight (+0x104=1),
      // equip mode (+0x7cd=3), and flight fuel (+0x809).
      actor.flag104 = 1u;
      actor.animationKind = 3u;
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
    if (chosenSlot < c.maintenance.size()) {
      c.maintenance[chosenSlot].status8d5 = static_cast<unsigned>(*dep.initialPoison);
      c.maintenance[chosenSlot].status8d9 = c.native.tick;
      // Exact Chaos.exe: script-applied InitialPoison (e.g. Medieval R9/R14 Ariadne)
      // is unattributed (owner = -1), NEVER owner 0 (Cornelius), so scripted poison
      // ticks never trigger Army::RecordDamage friendly-fire alliance betrayal!
      c.maintenance[chosenSlot].status8dd = UINT32_MAX;
    }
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
  // Note: for live ticks (tick > 0), Chaos.exe calls Creature::Spawn (flag704=0,
  // registering into Brain 0 and drawing 0x004166ec at 0x005064c5) BEFORE setting
  // flag704=1 at 0x005690bb, so live-tick Guard=True is applied right after
  // registerDeployedSummonOwnership().
  actor.ai.flag704 = (c.native.tick == 0u && !isWiz && dep.guard) ? 1u : 0u;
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
    unreserveOwnedActorOccupancy(c, profile_, actor);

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
    actor.intelligence = wizTemplate.intelligence;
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

  actor.ai.active = false;
  unreserveOwnedActorOccupancy(c, profile, actor);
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
    if (c.native.ownerSources && c.native.tick > 0u)
      cs::updateNativeWorldPlannerSources(c);
  } else if (slot >= firstCreatureSlot) {
    if (c.native.worldSummonGenerations && slot < c.native.worldSummonGenerations->size())
      (*c.native.worldSummonGenerations)[slot] = 0u;
    if (c.native.wizards && slot < c.native.wizards->usedSummonSlots.size())
      c.native.wizards->usedSummonSlots[slot] = 0u;
    syncMixedSummonSource(c, slot);
    if (c.native.ownerSources && c.native.tick > 0u)
      cs::updateNativeWorldPlannerSources(c);
  } else if (c.native.ownerSources) {
    cs::updateNativeWorldPlannerSources(c);
  }
}

std::int32_t resolveRivalWizardBindingSpecies(
    const std::vector<MissionActorBinding> &actors,
    const std::vector<cs::model::AutonomousCreature> &creatures,
    const MissionActorBinding *existing, unsigned requestedSpecies, bool isWiz,
    unsigned chosenSlot) {
  std::int32_t bindingSpecies = static_cast<std::int32_t>(requestedSpecies);
  if (!isWiz || chosenSlot == 0u)
    return bindingSpecies;
  // Exact Chaos.exe 0x005927a5..0x005927e7 -> 0x00505b40 + 0x00506f79:
  // global usedWizardSlots[4] (0x6e980c) tracks species {0, 24, 25, 26} for
  // currently active wizards; dying/exiting clears the slot, and Wizard::Spawn
  // assigns the lowest free index (so if Cornelius has exited/died, a newly
  // deployed wizard such as Greek_R4 Gaea receives species 0).
  auto isActiveSlot = [&](unsigned slot) {
    return slot < creatures.size() && creatures[slot].ai.active;
  };
  if (existing && existing->isWizard &&
      (existing->speciesId == 0 ||
       (existing->speciesId >= 24 && existing->speciesId <= 26)) &&
      isActiveSlot(existing->slot))
    return existing->speciesId;

  static constexpr std::array<std::int32_t, 4> kWizardSpecies{0, 24, 25, 26};
  std::array<bool, 4> used{};
  if (!creatures.empty() && creatures[0].ai.active &&
      cs::model::isWizardKind(creatures[0].ai.kind) && chosenSlot != 0u)
    used[0] = true;
  for (const auto &a : actors) {
    if (!a.isWizard || a.exited || a.slot == chosenSlot || !isActiveSlot(a.slot))
      continue;
    if (a.speciesId == 0)
      used[0] = true;
    else if (a.speciesId >= 24 && a.speciesId <= 26)
      used[static_cast<std::size_t>(a.speciesId - 23)] = true;
  }
  for (std::size_t idx = 0; idx < used.size(); ++idx) {
    if (!used[idx])
      return kWizardSpecies[idx];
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
    existing->temporary = dep.temporary;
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
  b.temporary = dep.temporary;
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
  bool resolvedFromCharacter = false;
  const bool explicitCharType = eqIgnoreCase(dep.deploymentType, "CHARACTER");
  // Exact Chaos.exe 0x00568a64..0x00568af7: DeploymentType=CHARACTER checks
  // DeployNextToCharacter ahead of DeploymentLocation (even if both fields are present).
  if ((explicitCharType || !dep.resolvedLocation) && !dep.deployNextToCharacter.empty()) {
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
  if (!resolvedFromCharacter && dep.resolvedLocation) {
    scriptPos = *dep.resolvedLocation;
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
      // Exact Chaos.exe 0x0056860c..0x00568816 (1-2KB #19 G01): standalone
      // artefact deployment (+0x310 != -1) is mutually exclusive with character spawn.
      return;
    }
    if (dep.characterName.empty() && !dep.creatureType && !dep.wizard)
      return;

    const unsigned firstCreatureSlot =
        (c.native.wizards && !c.native.wizards->controllers.empty())
            ? unsigned(c.native.wizards->controllers.size())
            : 2u;
    auto *existingNamed = dep.characterName.empty() ? nullptr : findActorMutable(dep.characterName);
    const bool alreadyActiveNamed =
        existingNamed != nullptr && existingNamed->slot < c.world.creatures.size() &&
        c.world.creatures[existingNamed->slot].ai.active &&
        c.world.creatures[existingNamed->slot].ai.health > 0u;
    // Exact Chaos.exe 0x00568adc: EffectManager::Alloc pool check when deploying
    // a new ordinary creature via summon effect (0x40 / 0x29). Never let the
    // bounded native 32-slot effect pool silently drop a scripted wizard or
    // KeyCharacter (e.g. NeutralOverlord / LawOverlord in Medieval R16), which
    // would permanently softlock the campaign.
    if (!alreadyActiveNamed && !isWiz && !dep.keyCharacter && !hasFreeWizardEffectSlot(c))
      return;

    // Exact Chaos.exe 0x005688e4..0x0056893d -> 0x00568be0:
    // If the named DeployedCharacter is already ALIVE_IN_BATTLE (e.g. MedievalScript10
    // EVENT_4 re-deploying Cornelius with InitialMana=0, or boss mana/buff re-deploys),
    // apply deployment directives in place and return WITHOUT relocating or resetting.
    if (alreadyActiveNamed) {
      chosenSlot = existingNamed->slot;
      chosenGen = chosenSlot < c.generations.size() ? c.generations[chosenSlot] : 1u;
      existingNamed->temporary = dep.temporary;
      existingNamed->keyCharacter = dep.keyCharacter;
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
    std::optional<cs::model::Cell> stand;
    if (isWiz && c.native.wizards && c.native.wizards->economy.originalRules) {
      // Exact Chaos.exe 0x005928dd / 0x004f5230 (1-2KB #01/#07 G02 Wizard::Spawn):
      // probe PE32 8-octant concentric placement (r = 0..5) seeded by exact cell index
      // (0x004f5291..0x004f52c3 overwrites the static 0x499602d2 init seed on every call).
      const auto d = c.world.dimensions;
      const std::uint32_t seedCell = std::uint32_t(
          (std::clamp(arenaTarget.z, 0, std::max(0, d.z - 1)) * d.y +
           std::clamp(arenaTarget.y, 0, std::max(0, d.y - 1))) *
              d.x +
          std::clamp(arenaTarget.x, 0, std::max(0, d.x - 1)));
      auto localRng = cs::model::seedRandom(seedCell);
      game::Pe32NearestPlacementInput pin{};
      pin.anchor = {arenaTarget.x, arenaTarget.y, arenaTarget.z};
      pin.speciesId = int(actor.ai.type);
      pin.canFly = canFly;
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
    if (!stand)
      stand = findLegalStandNear(c, actor, arenaTarget, canFly);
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
    // Exact Chaos.exe 0x0050b177: +0x650/+0x654/+0x658 (chosenDestination) is zero-initialized on spawn.
    actor.chosenDestination = {0, 0, 0};
    assignDeployedActorRegion(c, profile_, geom, actor, *stand);
    if (chosenSlot < c.execution.size())
      c.execution[chosenSlot].roamHome = *stand;
    geom.snap(actor, *stand);
    geom.reserve(actor, *stand, true);
    // Exact Chaos.exe 0x005065c9 -> 0x0051aa30: Creature::Init morphs trampled
    // terrain (+0xc8 morphKind) under the placed creature's footprint.
    morphTerrainUnderCreatureFootprint(c, profile_, actor);
    if (chosenSlot < c.native.pe32PhaseSlots.size()) {
      unsigned cand = 0u;
      for (;;) {
        bool inUse = false;
        for (unsigned i = 0u; i < c.world.creatures.size() && i < c.native.pe32PhaseSlots.size(); ++i) {
          if (i != chosenSlot && c.world.creatures[i].ai.active && c.native.pe32PhaseSlots[i] == cand) {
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
    if (!isWiz) {
      c.native.actorMotionOverrides.erase(chosenSlot);
    } else if (owner >= 0 &&
               static_cast<std::size_t>(owner) < profile_.allWizardAnimFiles.size() &&
               !profile_.native.types.empty()) {
      std::string animKey = trim(profile_.allWizardAnimFiles[static_cast<std::size_t>(owner)]);
      const auto slash = animKey.find_last_of("/\\");
      if (slash != std::string::npos)
        animKey = animKey.substr(slash + 1u);
      for (char &ch : animKey)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
      if (animKey.size() > 4u && animKey.substr(animKey.size() - 4u) == ".ani")
        animKey.resize(animKey.size() - 4u);
      if (const auto it = profile_.wizardAnimMotionSamples.find(animKey);
          it != profile_.wizardAnimMotionSamples.end()) {
        const bool diffSamples = it->second.type_d8 != profile_.native.types[0].scalar.type_d8;
        const bool diffRivalBody = (chosenSlot != 0u &&
                                    it->second.animationAsset < profile_.native.animation.size());
        if (diffSamples || diffRivalBody) {
          cs::NativeProviderState::ActorMotionOverride ov;
          ov.type_d8 = it->second.type_d8;
          ov.type_3c = reconstruction::groundMovementMaximum(ov.type_d8);
          ov.routeCostFactor = std::max(1, int(ov.type_3c));
          ov.bodyAsset = it->second.animationAsset;
          c.native.actorMotionOverrides[chosenSlot] = ov;
        }
      }
    }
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
    if (c.native.tick > 0u && !isWiz && dep.guard)
      actor.ai.flag704 = 1u;
    // Exact Chaos.exe EVT DEPLOYMENT Rank promotion (LORD +50%, KING +100% HP/MR/combat)
    // runs before InitialHealth % scaling (0x00568c96..0x00568ced -> 0x514e40, no wizard gate here).
    applyDeploymentRankPromotion(c, profile_, dep, chosenSlot, chosenGen);
    if (applyDeploymentInitialHealthScaling(c, profile_, dep, actor, chosenSlot, firstCreatureSlot,
                                            priorGen, false)) {
      deployedDead = true;
      return;
    }
    // Exact Chaos.exe Creature::Init -> UpdateCreatureValue (0x005244f0):
    // populate combatValue[0..5] immediately on EVT deployment so regional
    // danger/deduction and AI valuation observe live threat before the first tick.
    refreshPe32CreatureValuation(c, profile_, chosenSlot);
    // Exact Chaos.exe Army::SetCommander (0x0041d4ce..0x0041d4db): deploying a
    // living wizard activates its owner's commander and regional danger/deduction pass.
    if (isWiz && owner >= 0 && owner < 8) {
      const auto uo = static_cast<std::size_t>(owner);
      c.environment.ownerController[uo] = static_cast<int>(chosenSlot);
      c.world.ownerEligible[uo] = true;
      if (c.native.regionalDanger) {
        c.native.regionalDanger->inputs.commander[uo] = static_cast<int>(chosenSlot);
        c.native.regionalDanger->inputs.enabled[uo] = !c.world.human[uo];
      }
    }
    // Exact Chaos.exe 0x00496219 / 0x00499040..0x0049907d: when an EVT deployment
    // spawns a living creature onto a Place of Power during a live tick (after
    // Phase 15 advanceExtendedWizardEffects), Creature+0xfc (gateFC) becomes 1
    // and ET 17 emits its 1st 0x405 (1029) SFX on that same tick (t, t+1, t+2).
    if (c.native.wizards && c.native.wizards->economy.originalRules &&
        isRealmBattle(profile_.bytes) && isLiving(actor)) {
      auto &ws = *c.native.wizards;
      const auto sites = realmPowerSites(c, profile_);
      if (ws.popEffectAllocTick.size() < sites.size())
        ws.popEffectAllocTick.resize(sites.size(), 0u);
      const int span = std::max(1, int(actor.width));
      for (std::size_t si = 0u; si < sites.size(); ++si) {
        if (sites[si].position.x >= actor.ai.position.x &&
            sites[si].position.x < actor.ai.position.x + span &&
            sites[si].position.y >= actor.ai.position.y &&
            sites[si].position.y < actor.ai.position.y + span &&
            sites[si].position.z == actor.ai.position.z &&
            actor.finePosition.z >= sites[si].position.z * 16) {
          if (actor.block7c == 0u && actor.ai.gateFC == 0u) {
            actor.ai.gateFC = 1u;
            if (actor.ai.slot < c.maintenance.size()) {
              c.maintenance[actor.ai.slot].upkeepDeadline =
                  std::max(1u, c.native.tick) + profile_.native.maintenance.upkeepInterval;
            }
          }
          if (c.native.tick >= 1u && ws.popEffectAllocTick[si] == 0u) {
            ws.popEffectAllocTick[si] = c.native.tick;
            recordSimulationCue(
                c, {0u, c.native.tick, SimulationCueKind::effectCue,
                    1029u, 0u, 0u, sites[si].position});
          }
          break;
        }
      }
    }
    // Exact Chaos.exe EVT DEPLOYMENT (both initial tick-1 and mid-battle) spawns an
    // ET 8 spawn-puff effect in the lowest free EffectManager slot for 9 ticks
    // (active spawnTick..spawnTick+8), matching wizards_summons.cpp so subsequent
    // spells (e.g. Chain Lightning ET 48, Tangle Vine ET 56) observe exact
    // EffectManager slot occupancy and lower-slot recycle timing.
    if (c.native.tick >= 1u && c.native.wizards &&
        c.native.wizards->economy.originalRules) {
      auto &s = *c.native.wizards;
      unsigned puffSlot = UINT32_MAX;
      for (unsigned j = 0u; j < s.effects.size(); ++j) {
        if (!s.effects[j].active) {
          puffSlot = j;
          break;
        }
      }
      const std::size_t cap = std::max<std::size_t>(s.effectCapacity, s.effects.size());
      if (puffSlot == UINT32_MAX && s.effects.size() < cap) {
        puffSlot = unsigned(s.effects.size());
        s.effects.emplace_back();
      }
      if (puffSlot != UINT32_MAX) {
        auto &pe = s.effects[puffSlot];
        const unsigned pgen = pe.generation;
        pe = {};
        pe.generation = pgen;
        ++pe.generation;
        pe.active = true;
        pe.spell = 38u;
        pe.placement.active = false;
        pe.placement.type = 8u;
        cs::NativeExtendedEffect pex{};
        pex.kind = cs::NativeExtendedEffectKind::terrainEdit;
        pex.resolved = true;
        pex.source = chosenSlot;
        pex.owner = unsigned(std::max(0, owner));
        pex.origin = *stand;
        pex.aim = *stand;
        pex.radius = 0u;
        pex.pulseInterval = 1u;
        pex.hopsRemaining = 8u;
        // Exact Chaos.exe 0x00489200 + 0x00494ab0 (ET 8 CREATESPELL animation length):
        // 2x2/special species {2, 4, 6, 7, 8, 9, 17, 18} select ANI_17..19 (8 ticks);
        // standard species select ANI_14 (Chaos, 9t), ANI_15 (Law, 9t), or ANI_16 (Neutral, 8t).
        // Tick-1 EVT deployments run before EffectManager::Update on t=1, so they tick on
        // t=1 itself (appliedCount = 0) rather than skipping to t+1.
        const unsigned sp = c.world.creatures.at(chosenSlot).ai.type;
        const bool isLargeOrSpecialCreateAnim =
            sp == 2u || sp == 4u || sp == 6u || sp == 7u ||
            sp == 8u || sp == 9u || sp == 17u || sp == 18u;
        const unsigned align =
            (sp >= 1u && sp < s.spellMeta.size()) ? s.spellMeta[sp].alignment : 1u;
        if (c.native.tick <= 1u) {
          pex.remainingTicks =
              (!isLargeOrSpecialCreateAnim && (align == 0u || align == 2u)) ? 9u : 8u;
          pex.appliedCount = 0u;
        } else {
          pex.remainingTicks =
              (!isLargeOrSpecialCreateAnim && (align == 0u || align == 2u)) ? 9u : 8u;
          pex.appliedCount = c.native.tick + 1u;
        }
        pe.extended = std::move(pex);
      }
    }
    // Exact Chaos.exe 0x00506505 -> 0x0051a8f0: record initial tile-entry pickup anchor
    // at deploy time so a world object dropped AFTER this deployment (e.g. a later EVT
    // DeployedArtefact onto the same cell) does NOT trigger passive standing pickup on
    // tick t+1 until the creature steps/lands/teleports onto the tile.
    {
      const auto &depActor = c.world.creatures.at(chosenSlot);
      const int depSpan = std::max(1, int(depActor.width));
      bool hasExistingWorldObj = false;
      for (const auto &wo : c.native.worldObjects) {
        if (!wo.active || wo.objectType == 61u ||
            wo.category == cs::NativeWorldObjectKind::destructible ||
            (wo.category == cs::NativeWorldObjectKind::chest && wo.owner == 2))
          continue;
        if (wo.position.z == stand->z &&
            wo.position.x >= stand->x && wo.position.x < stand->x + depSpan &&
            wo.position.y >= stand->y && wo.position.y < stand->y + depSpan) {
          hasExistingWorldObj = true;
          break;
        }
      }
      recordCreaturePickupAnchor(c, chosenSlot, *stand, hasExistingWorldObj);
    }
  });

  if (chosenSlot == UINT32_MAX)
    return;
  ++stats_.deploymentsExecuted;
  if (deployedDead)
    return;
  if (!recordingPreFowIllumination_ && activeStepTick_ > 0u)
    lastStepPostFowDeployedSlots_.push_back(chosenSlot);

  const std::string actorName =
      dep.characterName.empty() ? ("Unit_" + std::to_string(chosenSlot)) : dep.characterName;
  auto *existing = findActorMutable(actorName);
  const bool effectiveIsWiz = isWiz || (existing && existing->isWizard);
  const std::int32_t bindingSpecies = resolveRivalWizardBindingSpecies(
      actors_, session_.continuation().world.creatures, existing, requestedSpecies, effectiveIsWiz,
      chosenSlot);
  // When deployment displaced the actor off the authored arenaTarget cell
  // (e.g. Celtic R4 EVENT_60 C4ALLFaun displaced off occupied CV0 PoP),
  // record the actual placed script coordinates so DependentLocation / NotAtLocation
  // predicates observe the real position instead of the occupied authored cell.
  const auto authoredArenaPos =
      config_.coordTransform.toArena(scriptPos, session_.continuation().world.dimensions.z);
  const game::Point placedScriptPos =
      (placedCell == authoredArenaPos) ? scriptPos : config_.coordTransform.toScript(placedCell);
  upsertMissionActorBinding(actors_, existing, actorName, dep, chosenSlot, chosenGen, owner,
                            bindingSpecies, effectiveIsWiz, placedCell, placedScriptPos);
}

} // namespace mnm::encounter
