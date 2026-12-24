#include "combat_internal.hpp"
#include "../../game/simulation/pe32_gameplay_rules.hpp"
#include "../../game/simulation/pe32_los_projectile.hpp"
#include "../../game/simulation/pe32_spell_handlers.hpp"
#include "../command-session/native_facing.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include "../command-session/native_regional_graph.hpp"
#include "../command-session/native_route.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include <algorithm>

namespace mnm::encounter {

std::optional<cs::model::Cell> findArtifactDropCell(
    const cs::Continuation &c, const Profile &p, cs::model::Cell origin,
    std::optional<cs::model::Cell> excludedCell) {
  const auto dims = c.world.dimensions;
  const std::size_t expectedCells =
      dims.x > 0 && dims.y > 0 && dims.z > 0
          ? std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z)
          : 0u;
  if (expectedCells == 0u || c.native.cells.size() != expectedCells)
    return std::nullopt;
  const bool wrapToroidal = p.navigationSeal.empty();
  int x = origin.x;
  int y = origin.y;
  int z = origin.z;
  auto probeCell = [&](int cx, int cy, int cz) -> game::Pe32ArtifactDropCellProbe {
    game::Pe32ArtifactDropCellProbe pr;
    const std::size_t idx =
        (std::size_t(cz) * std::size_t(dims.y) + std::size_t(cy)) *
            std::size_t(dims.x) +
        std::size_t(cx);
    const auto &cell = c.native.cells[idx];
    pr.isVoid = (cell.flags & 0x4000u) != 0u;
    pr.terrainId = cell.kind;
    if (cell.kind < p.native.terrain.size()) {
      pr.classification94 = p.native.terrain[cell.kind].classification_94;
      pr.flagsB0 = p.native.terrain[cell.kind].flags_b0;
    }
    if (cz > 0) {
      const std::size_t belowIdx =
          (std::size_t(cz - 1) * std::size_t(dims.y) + std::size_t(cy)) *
              std::size_t(dims.x) +
          std::size_t(cx);
      const auto &below = c.native.cells[belowIdx];
      pr.belowTerrainId = below.kind;
      if (below.kind < p.native.terrain.size()) {
        pr.belowClassification94 = p.native.terrain[below.kind].classification_94;
        pr.belowFlagsB0 = p.native.terrain[below.kind].flags_b0;
      }
    }
    if (excludedCell && excludedCell->x == cx && excludedCell->y == cy &&
        excludedCell->z == cz) {
      pr.hasObject = true;
      pr.objectType = 0u;
      return pr;
    }
    for (const auto &obj : c.native.worldObjects) {
      if (!obj.active)
        continue;
      if (obj.position.x == cx && obj.position.y == cy && obj.position.z == cz) {
        pr.hasObject = true;
        pr.objectType = obj.objectType;
        break;
      }
    }
    return pr;
  };
  if (!game::pe32FindArtifactDropCell(x, y, z, dims.x, dims.y, dims.z,
                                      probeCell, wrapToroidal)) {
    return std::nullopt;
  }
  return cs::model::Cell{x, y, z};
}

unsigned dropActorInventoryOnDeath(cs::Continuation &c, const Profile &p,
                                   cs::model::AutonomousCreature &a,
                                   bool skipManaSpriteInMp) {
  // Exact Chaos.exe 0x005137d0 -> 0x00469000 (Creature::DropAllInventoryOnDeath):
  // Pass 1 drops campaign relics & spell ingredients (kind > 96);
  // Pass 2 drops all remaining carried items (skipping Mana Sprite 19 in MP).
  unsigned droppedCount = 0u;
  auto dropSlot = [&](cs::model::InventoryEntry &slot) {
    if (!slot.available || slot.count == 0u)
      return;
    const unsigned kind = slot.kind;
    bool onEmptyPedestal = false;
    for (const auto &existing : c.native.worldObjects) {
      if (existing.active &&
          existing.objectType == game::kPe32PedestalObjectType &&
          existing.magnitude == 0u && existing.position == a.ai.position) {
        onEmptyPedestal = true;
        break;
      }
    }
    std::optional<cs::model::Cell> dropPos;
    if (onEmptyPedestal) {
      dropPos = a.ai.position;
    } else {
      dropPos = findArtifactDropCell(c, p, a.ai.position);
      if (!dropPos && c.native.cells.empty())
        dropPos = a.ai.position;
    }
    if (!dropPos)
      return;
    cs::NativeWorldObject dropped;
    dropped.active = true;
    dropped.objectType = kind;
    dropped.category = (kind <= 6u && kind != 5u)
                           ? cs::NativeWorldObjectKind::food
                           : cs::NativeWorldObjectKind::manaArtifact;
    dropped.position = *dropPos;
    dropped.magnitude = slot.magnitude;
    dropped.spellGrant = 0u;
    const auto res = spawnWorldObjectOrTriggerPedestal(
        c, p, std::move(dropped), /*checkPedestalFlag=*/onEmptyPedestal,
        slot.count);
    if (res.spawned || res.triggeredPedestal) {
      slot.available = 0u;
      slot.kind = 0u;
      slot.magnitude = 0u;
      slot.count = 0u;
      if (a.inventoryCount > 0u)
        --a.inventoryCount;
      ++droppedCount;
    }
  };
  for (auto &slot : a.inventory) {
    if (slot.available && slot.count > 0u && slot.kind > 96u)
      dropSlot(slot);
  }
  for (auto &slot : a.inventory) {
    if (slot.available && slot.count > 0u &&
        !(skipManaSpriteInMp && slot.kind == 19u)) {
      dropSlot(slot);
    }
  }
  return droppedCount;
}

SpawnOrPedestalResult spawnWorldObjectOrTriggerPedestal(
    cs::Continuation &c, const Profile &p, cs::NativeWorldObject object,
    bool checkPedestalFlag, unsigned charges,
    const std::function<std::optional<std::uint16_t>(std::uint32_t seq)>
        &resolveDoorsAniTile) {
  SpawnOrPedestalResult out;
  const auto dims = c.world.dimensions;
  const std::size_t expectedCells =
      dims.x > 0 && dims.y > 0 && dims.z > 0
          ? std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z)
          : 0u;
  const bool hasGrid = expectedCells > 0u && c.native.cells.size() == expectedCells;

  cs::NativeWorldObject *pedestalObj = nullptr;
  if (checkPedestalFlag) {
    for (auto &existing : c.native.worldObjects) {
      if (!existing.active)
        continue;
      if (existing.objectType == game::kPe32PedestalObjectType &&
          existing.position.x == object.position.x &&
          existing.position.y == object.position.y &&
          existing.position.z == object.position.z) {
        pedestalObj = &existing;
        break;
      }
    }
  }

  std::array<game::Pe32PedestalNeighborProbe, 4> neighbors{};
  if (pedestalObj && hasGrid) {
    for (std::size_t dir = 0u; dir < 4u; ++dir) {
      const int nx = object.position.x + game::kPe32DoorWallCardinalOffsets[dir].first;
      const int ny = object.position.y + game::kPe32DoorWallCardinalOffsets[dir].second;
      const int nz = object.position.z;
      if (nx < 0 || nx >= dims.x || ny < 0 || ny >= dims.y || nz < 0 || nz >= dims.z)
        continue;
      const std::size_t nIdx =
          (std::size_t(nz) * std::size_t(dims.y) + std::size_t(ny)) *
              std::size_t(dims.x) +
          std::size_t(nx);
      const auto kind = c.native.cells[nIdx].kind;
      if (kind < p.native.terrain.size())
        neighbors[dir].wallFlagsB0 = p.native.terrain[kind].flags_b0;
      if (nz + 1 < dims.z) {
        const std::size_t upIdx =
            (std::size_t(nz + 1) * std::size_t(dims.y) + std::size_t(ny)) *
                std::size_t(dims.x) +
            std::size_t(nx);
        neighbors[dir].upperTileId = c.native.cells[upIdx].kind;
        neighbors[dir].upperAlreadyAnimated =
            (c.native.cells[upIdx].flags & 0x0008u) != 0u;
      }
    }
  }

  game::Pe32SpawnWorldObjectRequest req;
  req.itemType = object.objectType;
  req.x = object.position.x;
  req.y = object.position.y;
  req.z = object.position.z;
  req.data6a = object.magnitude;
  req.data6e = object.spellGrant;
  req.data72 = 0u;
  req.data76 = charges;
  req.checkPedestalFlag = checkPedestalFlag;

  const auto decision = game::pe32EvaluateSpawnWorldObjectOrTriggerPedestal(
      req, pedestalObj != nullptr, neighbors);
  if (decision.triggeredPedestal && pedestalObj) {
    out.triggeredPedestal = true;
    out.doorsAniSequence = decision.doorsAniSequence;
    out.objectId = pedestalObj->id;
    // Exact 0x004692ec: write itemType to pedestal worldObj + 0x6a.
    pedestalObj->magnitude = decision.pedestalStoredItemType;
    if (decision.attachDoorsAnim && hasGrid &&
        decision.upperCellX >= 0 && decision.upperCellX < dims.x &&
        decision.upperCellY >= 0 && decision.upperCellY < dims.y &&
        decision.upperCellZ >= 0 && decision.upperCellZ < dims.z) {
      const cs::model::Cell upPos{decision.upperCellX, decision.upperCellY,
                                  decision.upperCellZ};
      const std::size_t upIdx =
          (std::size_t(upPos.z) * std::size_t(dims.y) + std::size_t(upPos.y)) *
              std::size_t(dims.x) +
          std::size_t(upPos.x);
      std::uint16_t targetKind = c.native.cells[upIdx].kind;
      if (resolveDoorsAniTile) {
        if (const auto mapped = resolveDoorsAniTile(decision.doorsAniSequence);
            mapped && *mapped < p.native.terrain.size()) {
          targetKind = *mapped;
        }
      }
      // Exact 0x004f2f20: mark animated tile flag (flags_b2 & 0x08) and swap upper tile.
      cs::editNativeTerrain(c, p.native, {{upPos, targetKind, 0x0008u, 0x0008u}});
      out.modifiedUpperCell = upPos;
    }
    return out;
  }

  out.spawnData76 = decision.spawnData76;
  if (c.native.worldObjects.size() < 128u) {
    out.objectId = addWorldObject(c, std::move(object));
    out.spawned = true;
  }
  return out;
}

} // namespace mnm::encounter

namespace mnm::encounter::combat_detail {

void Combat::grantOwnerMana(int owner, unsigned manaAmount, unsigned spellGrant) {
  if (!c.native.wizards)
    return;
  auto &ws = *c.native.wizards;
  for (auto &ctrl : ws.controllers) {
    const auto &wiz = c.world.creatures.at(ctrl.actor);
    if (wiz.ai.active && wiz.ai.health && wiz.ai.owner == owner) {
      if (manaAmount > 0) {
        auto &res = ws.admission.resource.at(ctrl.actor);
        const unsigned cap = ctrl.maximumMana * 256u;
        res = std::min(cap, res + manaAmount * 256u);
      }
      if (spellGrant > 0 && spellGrant < 104)
        ctrl.learned[spellGrant] = true;
      return;
    }
  }
}

std::optional<unsigned> Combat::findOwnerWizardSlot(int owner) const {
  if (c.native.wizards) {
    for (const auto &ctrl : c.native.wizards->controllers) {
      if (ctrl.actor < c.world.creatures.size()) {
        const auto &wiz = c.world.creatures[ctrl.actor];
        if (wiz.ai.active && wiz.ai.health > 0 && wiz.ai.owner == owner)
          return ctrl.actor;
      }
    }
  }
  for (const auto &cand : c.world.creatures) {
    if (cand.ai.active && cand.ai.health > 0 && cand.ai.owner == owner &&
        (m::isWizardKind(cand.ai.kind) || cand.ai.type == 0u)) {
      return cand.ai.slot;
    }
  }
  return std::nullopt;
}

void Combat::spawnArtifactPickupEffect(ArtifactPickupKind kind, unsigned objectType,
                                       unsigned magnitude, unsigned spellGrant,
                                       unsigned charges, unsigned carrierSlot,
                                       unsigned wizardSlot, int owner) {
  if (!aux)
    return;
  std::vector<ActiveArtifactPickup> snapshot;
  std::uint64_t nextId = 1u;
  {
    std::lock_guard<std::mutex> lock(auxRegistryMutex());
    if (aux->activePickups.size() >= 64u)
      aux->activePickups.erase(aux->activePickups.begin());
    ActiveArtifactPickup entry;
    entry.id = aux->nextPickupId++;
    entry.kind = kind;
    entry.phase = (kind == ArtifactPickupKind::eatFood)
                      ? ArtifactPickupPhase::eating
                      : ArtifactPickupPhase::risingOnCarrier;
    entry.objectType = objectType;
    entry.magnitude = magnitude;
    entry.spellGrant = spellGrant;
    entry.charges = std::max(1u, charges);
    entry.carrierSlot = carrierSlot;
    entry.wizardSlot = wizardSlot;
    entry.owner = owner;
    entry.phaseTick = 0u;
    entry.totalTick = 0u;
    entry.bitesApplied = 0u;
    aux->activePickups.push_back(entry);
    snapshot = aux->activePickups;
    nextId = aux->nextPickupId;
  }
  savePickupsToBackend(c, snapshot, nextId);
}

bool Combat::deliverItemToWizard(m::AutonomousCreature &wiz, unsigned objectType,
                                 unsigned magnitude, unsigned spellGrant,
                                 unsigned charges, bool spawnVisual) {
  const game::ArtifactRuleSpec *artSpec =
      objectType <= 122u ? p->artifactCatalog.find(objectType) : nullptr;
  const auto kind = artSpec ? artSpec->dispatchKind : game::Pe32ObjectDispatchKind::noOp;
  if (kind == game::Pe32ObjectDispatchKind::scroll) {
    // Exact Chaos.exe 0x004efe6f: prefer MPS authored scroll index (magnitude) when present.
    const unsigned scrollId =
        magnitude > 0u
            ? magnitude
            : ((objectType >= 53u && objectType <= 56u) ? (objectType - 52u) : 1u);
    if (aux->scrollEvents.size() < 128u) {
      aux->scrollEvents.push_back(
          CollectedScrollEvent{scrollId, wiz.ai.slot, wiz.ai.owner, c.native.tick});
    }
    // Exact Chaos.exe 0x004db080 ScrollViewer::OpenScroll: play 3D pan sound 0x32d (813).
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::artifactAudio,
            game::kPe32ScrollOpenSoundId, wiz.ai.slot, scrollId, wiz.ai.position});
    if (spellGrant > 0u)
      grantOwnerMana(wiz.ai.owner, 0u, spellGrant);
    if (spawnVisual) {
      spawnArtifactPickupEffect(ArtifactPickupKind::wizardPickup, objectType,
                                magnitude, spellGrant, 1u, wiz.ai.slot,
                                wiz.ai.slot, wiz.ai.owner);
    }
    return true;
  }
  if (kind == game::Pe32ObjectDispatchKind::manaSprite) {
    // Exact Chaos.exe Switch 1 case 1 (0x00468597..0x0046867f):
    // Mana Sprite (object 19) is stored in the wizard's inventory (+0x17c via 0x005097b0)
    // so it appears in the spell/artifact list for on-demand +Data1 mana restoration
    // (matching CelticScript2 EVENT_48), plays 3D sound 0x401 (1025), and triggers
    // in-place [ANI_37] dissipation on the world object (no floating wizardPickup icon).
    const unsigned manaAmt =
        magnitude > 0u
            ? magnitude
            : (artSpec && artSpec->manaRestore > 0 ? unsigned(artSpec->manaRestore) : 30u);
    if (!addToInventory(wiz, 19u, manaAmt, 1u))
      return false;
    if (spellGrant > 0u)
      grantOwnerMana(wiz.ai.owner, 0u, spellGrant);
    SimulationAudioCue cue;
    cue.tick = c.native.tick;
    cue.kind = SimulationCueKind::artifactAudio;
    cue.spellOrCueId = 1025u; // Exact Chaos.exe 0x004685cb PlaySound3D(0x401)
    cue.actorSlot = wiz.ai.slot;
    cue.auxArg = 0u;
    cue.position = wiz.ai.position;
    recordSimulationCue(c, cue);
    return true;
  }
  if (kind == game::Pe32ObjectDispatchKind::campaignRelic) {
    const bool stored = addToInventory(wiz, objectType, magnitude > 0u ? magnitude : 1u, 1u);
    if (stored && objectType >= 97u && objectType <= 117u && c.native.wizards) {
      const unsigned ingId = objectType - 97u;
      for (auto &ctrl : c.native.wizards->controllers) {
        if (ctrl.actor == wiz.ai.slot) {
          ctrl.spellbook.ingredients[ingId] =
              std::min(99u, ctrl.spellbook.ingredients[ingId] + 1u);
          if (ctrl.spellbook.enabled)
            cs::recomputeWizardSpellbook(ctrl, c.native.wizards->ingredientRecipes);
          break;
        }
      }
    }
    if (magnitude > 0u || spellGrant > 0u)
      grantOwnerMana(wiz.ai.owner, magnitude, spellGrant);
    if (stored && spawnVisual) {
      spawnArtifactPickupEffect(ArtifactPickupKind::wizardPickup, objectType,
                                magnitude, spellGrant, 1u, wiz.ai.slot,
                                wiz.ai.slot, wiz.ai.owner);
    }
    return stored;
  }
  if (kind == game::Pe32ObjectDispatchKind::food) {
    const unsigned healAmt =
        magnitude > 0u
            ? magnitude
            : (artSpec && artSpec->healthRestore > 0 ? unsigned(artSpec->healthRestore) : 60u);
    if (!addToInventory(wiz, objectType, healAmt, std::max(1u, charges)))
      return false;
    if (spawnVisual) {
      spawnArtifactPickupEffect(ArtifactPickupKind::wizardPickup, objectType,
                                healAmt, 0u, std::max(1u, charges), wiz.ai.slot,
                                wiz.ai.slot, wiz.ai.owner);
    }
    return true;
  }
  // Standard artifacts (7..18, 20..49, 51..52, 57..96): store full Data4 charges in wizard inventory
  // matching Chaos.exe Switch 1 (0x0046873d -> 0x005097b0 -> 0x004680f0 Effect 88).
  const unsigned effCharges =
      charges > 0u ? charges : (artSpec ? std::max(1u, artSpec->initialCharges) : 1u);
  const unsigned effMag = magnitude > 0u ? magnitude : (spellGrant > 0u ? spellGrant : 1u);
  if (!addToInventory(wiz, objectType, effMag, effCharges))
    return false;
  if (spellGrant > 0u)
    grantOwnerMana(wiz.ai.owner, 0u, spellGrant);
  if (spawnVisual) {
    spawnArtifactPickupEffect(ArtifactPickupKind::wizardPickup, objectType,
                              effMag, spellGrant, effCharges, wiz.ai.slot,
                              wiz.ai.slot, wiz.ai.owner);
  }
  return true;
}

bool Combat::addToInventory(m::AutonomousCreature &a, unsigned kind,
                    unsigned magnitude, unsigned charges, bool notifyUi) {
  if (charges == 0u)
    return true;
  // Exact Chaos.exe 0x005097b0..0x005099c5 (Creature::AddInventoryItem):
  // G01/G02 (0x005097c9 / 0x005097ce): 26-unique-item cap via 0x00509dd0,
  // exempting campaign relics/ingredients (kind >= 97 / 0x61) and duplicates.
  std::vector<game::Pe32WizardSpellbookSlot> invSlots;
  invSlots.reserve(a.inventory.size());
  bool duplicateKind = false;
  for (const auto &slot : a.inventory) {
    invSlots.push_back({slot.kind, slot.available != 0u && slot.count > 0u});
    if (slot.available && slot.count > 0u && slot.kind == kind)
      duplicateKind = true;
  }
  const std::uint32_t uniqueCount =
      game::pe32WizardCountUniqueActiveSpellsPlusBase(invSlots, 0u);
  const bool capBlocked =
      (uniqueCount >= game::kPe32WizardMaxUniqueSpellCount) &&
      (kind < 97u) && !duplicateKind;

  // G03/G04 (0x005097f5 / 0x005097ff): if inventory full (>= 42) or cap-blocked,
  // silently evict first non-{23,25} slot when !notifyUi && kind in {23, 25} (Runes).
  if (a.inventoryCount >= a.inventory.size() || capBlocked) {
    if (!notifyUi && (kind == 23u || kind == 25u)) {
      bool evicted = false;
      for (auto &slot : a.inventory) {
        if (slot.available && slot.kind != 23u && slot.kind != 25u) {
          slot.available = 0u;
          slot.kind = 0u;
          slot.magnitude = 0u;
          slot.count = 0u;
          if (a.inventoryCount > 0u)
            --a.inventoryCount;
          evicted = true;
          break;
        }
      }
      if (!evicted)
        return false;
    } else {
      if (notifyUi && a.ai.owner == c.world.localOwner) {
        recordSimulationCue(
            c, {0u, c.native.tick, SimulationCueKind::artifactAudio, 1011u,
                a.ai.slot, 7u, a.ai.position});
      }
      return false;
    }
  }

  // G05 (0x00509868): always allocate a distinct inactive slot (no charge merging).
  for (auto &slot : a.inventory) {
    if (!slot.available) {
      slot.kind = kind;
      slot.magnitude = magnitude;
      slot.count = charges;
      slot.available = 1;
      ++a.inventoryCount;
      // G06/G07 (0x005098dc / 0x00509911): local-player Grimoire discovery + 20-entry queue.
      if (a.ai.owner == c.world.localOwner) {
        const auto disc = game::pe32GrimoireDiscoveryForObjectId(kind);
        if (disc.valid &&
            c.native.grimoireDiscoveryQueue.size() < game::kPe32GrimoireDiscoveryQueueCap) {
          const std::pair<std::uint32_t, std::uint32_t> entry{disc.chapter, disc.section};
          if (std::find(c.native.grimoireDiscoveryQueue.begin(),
                        c.native.grimoireDiscoveryQueue.end(),
                        entry) == c.native.grimoireDiscoveryQueue.end()) {
            c.native.grimoireDiscoveryQueue.push_back(entry);
          }
        }
        // G08 (0x005099a8): emit pickup sound 0x322 unless Mana Sprite (19) or !notifyUi.
        if (notifyUi && kind != 19u) {
          recordSimulationCue(
              c, {0u, c.native.tick, SimulationCueKind::artifactAudio,
                  game::kPe32SoundInventoryPickup, a.ai.slot, kind, a.ai.position});
        }
      }
      return true;
    }
  }
  return false;
}

bool Combat::consumeLockedChestKey(m::AutonomousCreature &a) {
  for (auto &slot : a.inventory) {
    if (slot.available && slot.count > 0u &&
        game::pe32UnlocksLockedChest(slot.kind)) {
      --slot.count;
      if (slot.count == 0u) {
        slot.available = 0u;
        slot.kind = 0u;
        slot.magnitude = 0u;
        if (a.inventoryCount > 0u)
          --a.inventoryCount;
      }
      return true;
    }
  }
  return false;
}

void Combat::grantWeightedChestLoot(m::AutonomousCreature &a) {
  unsigned totalWeight = 0u;
  std::vector<const game::ArtifactRuleSpec *> pool;
  for (const auto &spec : p->artifactCatalog.artifacts) {
    if (spec.weighting <= 0)
      continue;
    if (spec.dispatchKind == game::Pe32ObjectDispatchKind::noOp ||
        spec.dispatchKind == game::Pe32ObjectDispatchKind::errorBuzzer ||
        spec.dispatchKind == game::Pe32ObjectDispatchKind::chest)
      continue;
    totalWeight += unsigned(spec.weighting);
    pool.push_back(&spec);
  }
  if (totalWeight == 0u || pool.empty()) {
    grantOwnerMana(a.ai.owner, 25u, 0u);
    return;
  }
  const unsigned rngWord =
      c.native.wizards ? m::nextRandom(c.native.wizards->random)
                       : m::nextRandom(c.native.random);
  unsigned pick = rngWord % totalWeight;
  const game::ArtifactRuleSpec *chosen = pool.front();
  for (const auto *spec : pool) {
    const unsigned w = unsigned(spec->weighting);
    if (pick < w) {
      chosen = spec;
      break;
    }
    pick -= w;
  }
  if (chosen->dispatchKind == game::Pe32ObjectDispatchKind::food) {
    const unsigned healAmt =
        chosen->healthRestore > 0 ? unsigned(chosen->healthRestore) : 40u;
    if (a.ai.health < a.ai.maximumHealth)
      health(a, m::Entry::signedHealth, int(healAmt), a.ai.owner,
             int(a.ai.slot), false);
    else
      addToInventory(a, chosen->objectId, healAmt, 1u);
    grantOwnerMana(a.ai.owner, 15u, 0u);
  } else if (chosen->dispatchKind == game::Pe32ObjectDispatchKind::manaSprite) {
    grantOwnerMana(a.ai.owner,
                   chosen->manaRestore > 0 ? unsigned(chosen->manaRestore) : 30u,
                   0u);
  } else {
    addToInventory(a, chosen->objectId, 1u, std::max(1u, chosen->initialCharges));
    grantOwnerMana(a.ai.owner, 15u, 0u);
  }
}

void Combat::spawnTalismanFireballVisual(const m::AutonomousCreature &caster,
                                 const m::AutonomousCreature &target) {
  if (!c.native.wizards || caster.ai.position == target.ai.position)
    return;
  const auto dims = c.world.dimensions;
  auto clampFine = [](int v, int limit) -> unsigned {
    return unsigned(std::clamp(v, 0, std::max(0, limit - 1)));
  };
  const unsigned sx = clampFine(caster.finePosition.x + caster.aimXY, dims.x * 32);
  const unsigned sy = clampFine(caster.finePosition.y + caster.aimXY, dims.y * 32);
  const unsigned sz = clampFine(caster.finePosition.z + caster.aimZ, dims.z * 16);
  const unsigned tx = clampFine(target.finePosition.x + target.aimXY, dims.x * 32);
  const unsigned ty = clampFine(target.finePosition.y + target.aimXY, dims.y * 32);
  const unsigned tz = clampFine(target.finePosition.z + target.aimZ, dims.z * 16);
  if (sx == tx && sy == ty && sz == tz)
    return;
  const std::size_t startIdx =
      (std::size_t(sz >> 4) * std::size_t(dims.y) + std::size_t(sy >> 5)) *
          std::size_t(dims.x) +
      std::size_t(sx >> 5);
  if (startIdx >= c.native.cells.size() || (c.native.cells[startIdx].flags & 0x4000u))
    return;
  auto &ws = *c.native.wizards;
  for (auto &e : ws.effects) {
    if (e.active)
      continue;
    const unsigned prevGen = e.generation;
    e = {};
    e.generation = prevGen + 1u;
    if (e.generation == 0u)
      e.generation = 1u;
    e.active = true;
    e.spell = 71u; // SPELL_71 Fireball
    e.movement.candidate = reconstruction::NoCreature;
    cs::NativeExtendedEffect ex;
    ex.kind = cs::NativeExtendedEffectKind::areaProjectile;
    ex.source = caster.ai.slot;
    ex.target = target.ai.slot;
    ex.owner = unsigned(std::max(0, caster.ai.owner));
    ex.origin = caster.ai.position;
    ex.aim = target.ai.position;
    ex.radius = 2u;
    ex.damage = 0; // Hit damage already resolved cleanly; visual Fireball projectile flight
    ex.strength = 20;
    ex.remainingTicks = 8u;
    ex.pulseInterval = 1u;
    std::array<std::uint32_t, 63> input{};
    input[0] = sx;
    input[1] = sy;
    input[2] = sz;
    input[3] = tx;
    input[4] = ty;
    input[5] = tz;
    input[6] = caster.ai.slot;
    input[7] = target.ai.slot;
    input[8] = 73u;
    input[9] = 28u;
    initializeType3Projectile(c, input, e.placement, e.movement.movement);
    e.extended = std::move(ex);
    break;
  }
}

Combat::ArtifactUseOutcome Combat::executeArtifactEffect(m::AutonomousCreature &a,
                                         const game::ArtifactRuleSpec &artSpec,
                                         unsigned objMagnitude,
                                         unsigned objSpellGrant,
                                         bool fromInventory) {
  ensureArtifactSlots();
  const auto act = game::activateArtifact(
      artSpec, a.ai.type == 0, aux->actorArtifacts[a.ai.slot]);
  if (act.playedErrorBuzzer) {
    count(5);
    return ArtifactUseOutcome::errorBuzzer;
  }
  if (!act.applied)
    return ArtifactUseOutcome::notTriggered;
  switch (artSpec.dispatchKind) {
  case game::Pe32ObjectDispatchKind::food: {
    const unsigned healAmt =
        objMagnitude > 0u
            ? objMagnitude
            : (artSpec.healthRestore > 0 ? unsigned(artSpec.healthRestore) : 40u);
    health(a, m::Entry::signedHealth, int(healAmt), a.ai.owner,
           int(a.ai.slot), false);
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::manaSprite: {
    const unsigned manaAmt =
        objMagnitude > 0u
            ? objMagnitude
            : (artSpec.manaRestore > 0 ? unsigned(artSpec.manaRestore) : 30u);
    grantOwnerMana(a.ai.owner, manaAmt, objSpellGrant);
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::gauntletOfMight:
  case game::Pe32ObjectDispatchKind::cloakOfInvisibility:
  case game::Pe32ObjectDispatchKind::glassesOfVision:
  case game::Pe32ObjectDispatchKind::hexPendant:
  case game::Pe32ObjectDispatchKind::amuletOfProtection:
  case game::Pe32ObjectDispatchKind::salamanderSkin:
  case game::Pe32ObjectDispatchKind::sevenLeagueBoots:
    if (artSpec.durationTicks > 0u) {
      auto &mt = c.maintenance.at(a.ai.slot);
      if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::gauntletOfMight) {
        // Exact PE32 +0x81d (do NOT overwrite +0x821 Hex Pendant!).
        mt.status81d = std::max(mt.status81d, artSpec.durationTicks);
      } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::cloakOfInvisibility) {
        a.specialVision = std::max(a.specialVision, artSpec.durationTicks);
      } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::hexPendant) {
        // Exact PE32 +0x821 magic immunity.
        mt.status821 = std::max(mt.status821, artSpec.durationTicks);
      } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::amuletOfProtection) {
        // Exact PE32 +0x8c5 damage invulnerability (does not set rangedDistance).
        mt.status8c5 = std::max(mt.status8c5, artSpec.durationTicks);
      } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::salamanderSkin) {
        // Exact PE32 +0x8c9 fire immunity (read by spell_catalog.cpp + typedDamage).
        a.protection8c9 = std::max(a.protection8c9, artSpec.durationTicks);
      } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::sevenLeagueBoots) {
        mt.status778 = std::max(mt.status778, artSpec.durationTicks);
        mt.status77c = 0u;
      } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::glassesOfVision) {
        // Do NOT touch mt.status819 (used for Levitate); expand live sight radius cleanly.
        if (c.native.ownerVisibility &&
            a.ai.slot < c.native.ownerVisibility->definitions.size() &&
            artSpec.viewRangeBonus > 0) {
          auto &def = c.native.ownerVisibility->definitions[a.ai.slot];
          if (aux->glassesSavedSightRange.find(a.ai.slot) ==
              aux->glassesSavedSightRange.end()) {
            aux->glassesSavedSightRange[a.ai.slot] = def.range;
          }
          def.range = std::min(128, aux->glassesSavedSightRange[a.ai.slot] +
                                        artSpec.viewRangeBonus);
        }
      }
      c.execution.at(a.ai.slot).dirtyValue = 1;
    }
    return ArtifactUseOutcome::triggered;
  case game::Pe32ObjectDispatchKind::thorsHammer: {
    // Exact Chaos.exe 0x00466f40 (Artifact::UseThorsHammer):
    // 1. Scan living hostiles within Data2 (20) tiles (0x004e1380) passing
    //    Creature::HasClearShotAtCreature (0x00515620: visibility + clear 3D LOS
    //    at rangeTiles << 5), picking strictly nearest (init bestDist=2000).
    // 2. Allocate free effect slot (0x00467063) and spawn EffectType 0x39 (57) thrown
    //    hammer projectile with OBJECT[10].Data3 (10) and speed 0x14 (20).
    const auto dims = c.world.dimensions;
    const int rangeTiles = act.areaRadius > 0 ? act.areaRadius : 20;
    const std::int32_t maxSubRange = static_cast<std::int32_t>(rangeTiles) << 5;
    const game::Pe32IntVec3 startSub{
        a.finePosition.x + a.aimXY, a.finePosition.y + a.aimXY,
        a.finePosition.z + a.aimZ};
    auto hasClearLosTo = [&](const m::AutonomousCreature &other) -> bool {
      if (c.native.cells.empty() || dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
        return true;
      const game::Pe32IntVec3 endSub{
          other.finePosition.x + other.aimXY, other.finePosition.y + other.aimXY,
          other.finePosition.z + other.aimZ};
      const auto terrainCount = p->native.terrain.size();
      auto probeVoxelBlocked = [&](std::int32_t tx, std::int32_t ty, std::int32_t tz,
                                   std::int32_t vx, std::int32_t vy, std::int32_t vz) -> bool {
        if (tz < 0 || tz >= dims.z)
          return true;
        std::int32_t wx = tx % dims.x;
        if (wx < 0)
          wx += dims.x;
        std::int32_t wy = ty % dims.y;
        if (wy < 0)
          wy += dims.y;
        const std::size_t idx =
            (std::size_t(tz) * std::size_t(dims.y) + std::size_t(wy)) *
                std::size_t(dims.x) +
            std::size_t(wx);
        if (idx >= c.native.cells.size())
          return true;
        const auto &cell = c.native.cells[idx];
        if ((cell.flags & 0x4000u) != 0u)
          return true;
        if (cell.kind == 0u || (cell.flags & 0x80u) != 0u || cell.kind >= terrainCount)
          return false;
        const auto *mask = reinterpret_cast<const game::Pe32VoxelMask32 *>(
            p->native.terrain[cell.kind].unknown_00.data());
        return game::pe32IsTerrainVoxelSolid(*mask, vx, vy, vz);
      };
      auto probeMist = [&](std::int32_t, std::int32_t, std::int32_t) -> bool {
        return false;
      };
      return game::pe32TraceLineOfSightQuarterSub(
          startSub, endSub, maxSubRange, dims.x, dims.y,
          probeVoxelBlocked, probeMist, a.ai.type == 22u);
    };
    m::AutonomousCreature *nearest = nullptr;
    int bestDist = 2000;
    for (auto &other : c.world.creatures) {
      if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
        continue;
      if (c.world.relation.at(unsigned(a.ai.owner))
              .at(unsigned(other.ai.owner)) != 0)
        continue;
      if (a.ai.owner < 0 || a.ai.owner >= 8 ||
          !other.ai.visible.at(unsigned(a.ai.owner)))
        continue;
      const auto rCheck = game::pe32CheckTileRange3D(
          {a.ai.position.x, a.ai.position.y, a.ai.position.z},
          {other.ai.position.x, other.ai.position.y, other.ai.position.z},
          rangeTiles, dims.x, dims.y);
      if (!rCheck.withinRange)
        continue;
      if (!hasClearLosTo(other))
        continue;
      if (rCheck.distTiles < bestDist) {
        bestDist = rCheck.distTiles;
        nearest = &other;
      }
    }
    if (nearest) {
      if (c.native.wizards) {
        auto &ws = *c.native.wizards;
        const std::size_t cap = std::max<std::size_t>(ws.effectCapacity, ws.effects.size());
        std::size_t chosen = ws.effects.size();
        for (std::size_t slot = 0u; slot < ws.effects.size(); ++slot) {
          if (!ws.effects[slot].active) {
            chosen = slot;
            break;
          }
        }
        if (chosen == ws.effects.size() && ws.effects.size() < cap)
          ws.effects.emplace_back();
        if (chosen >= ws.effects.size()) {
          if (fromInventory)
            count(5);
          return ArtifactUseOutcome::notTriggered;
        }
        auto &ef = ws.effects[chosen];
        const unsigned prevGen = ef.generation;
        ef = {};
        ef.generation = prevGen + 1u;
        if (ef.generation == 0u)
          ef.generation = 1u;
        ef.active = true;
        ef.spell = 71u; // Extended areaProjectile driver (ex.hopsRemaining == 0x39u routes to ET 57)
        ef.movement.candidate = reconstruction::NoCreature;
        std::array<std::uint32_t, 63> input{};
        const int maxFineZ = std::max(1, dims.z * 16 - 1);
        auto wrapFine = [](int v, int span) -> unsigned {
          if (span <= 0)
            return 0u;
          int m = v % span;
          return static_cast<unsigned>(m < 0 ? m + span : m);
        };
        input[0] = wrapFine(startSub.x, std::max(1, dims.x * 32));
        input[1] = wrapFine(startSub.y, std::max(1, dims.y * 32));
        input[2] = static_cast<std::uint32_t>(std::clamp(startSub.z, 0, maxFineZ));
        input[3] = wrapFine(nearest->finePosition.x + nearest->aimXY, std::max(1, dims.x * 32));
        input[4] = wrapFine(nearest->finePosition.y + nearest->aimXY, std::max(1, dims.y * 32));
        input[5] = static_cast<std::uint32_t>(
            std::clamp(nearest->finePosition.z + nearest->aimZ, 0, maxFineZ));
        input[6] = a.ai.slot;
        input[7] = nearest->ai.slot;
        input[8] = 73u;   // Type-3 linear projectile collision kind
        input[9] = 0x14u; // Speed = 20 (0x00467193)
        initializeType3Projectile(c, input, ef.placement, ef.movement.movement);
        // Exact Chaos.exe 0x00467063 / 0x00488af2: EffectType 0x39 (57) thrown hammer
        // uses (OBJECT[10].Data1 + 1) << 5 range check in StepLinearProjectile.
        ef.placement.type = 0x39u;
        cs::NativeExtendedEffect ex;
        ex.kind = cs::NativeExtendedEffectKind::areaProjectile;
        ex.source = a.ai.slot;
        ex.target = nearest->ai.slot;
        ex.owner = static_cast<unsigned>(a.ai.owner);
        ex.origin = a.ai.position;
        ex.aim = nearest->ai.position;
        ex.radius = 20u; // Exact Chaos.exe 0x00467164: 0x14 speed/param
        ex.damage = act.areaDamage > 0 ? act.areaDamage : 29;
        // Exact 0x00467164..0x00467183: OBJECT[10].Data3 (10 = Thor's Hammer drop ID).
        ex.strength = artSpec.effectParam > 0 ? artSpec.effectParam : 10;
        ex.hopsRemaining = 0x39u; // Tag: ET 57 (0x39) thrown artifact projectile
        ex.remainingTicks = 48u;
        ex.pulseInterval = 1u;
        ef.extended = std::move(ex);
        return ArtifactUseOutcome::triggered;
      }
      typedDamage(*nearest, act.areaDamage > 0 ? act.areaDamage : 29,
                  DamageKind::magic, a.ai.owner, int(a.ai.slot), true);
      return ArtifactUseOutcome::triggered;
    }
    if (fromInventory)
      count(5);
    return ArtifactUseOutcome::notTriggered;
  }
  case game::Pe32ObjectDispatchKind::campaniformBell: {
    // Chaos.exe 0x004671c0: stun living creatures within Data1 (20) tiles for Data2 (200) ticks.
    const unsigned stunTicks =
        act.stunDurationTicks > 0u ? act.stunDurationTicks : 200u;
    for (auto &other : c.world.creatures) {
      if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
        continue;
      if (m::isWizardKind(other.ai.kind))
        continue;
      if (m::creatureDistance(a.ai.position, other.ai.position,
                              c.world.dimensions) <= act.areaRadius) {
        stun(other, stunTicks, 0);
      }
    }
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::holyWater: {
    // Chaos.exe 0x00468e48: damage nearby living undead hostiles.
    const int radius = act.areaRadius > 0 ? act.areaRadius : 6;
    for (auto &other : c.world.creatures) {
      if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
        continue;
      if (c.world.relation.at(unsigned(a.ai.owner))
              .at(unsigned(other.ai.owner)) != 0)
        continue;
      if (!p->native.types.at(other.ai.type).isUndead)
        continue;
      if (m::creatureDistance(a.ai.position, other.ai.position,
                              c.world.dimensions) <= radius) {
        typedDamage(other, act.areaDamage > 0 ? act.areaDamage : 100,
                    DamageKind::magic, a.ai.owner, int(a.ai.slot), true);
      }
    }
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::talismanOfSpite: {
    // Chaos.exe 0x00467610: cast SPELL_71 Fireball at up to 8 hostiles within Data1 (8) tiles.
    const unsigned maxTargets =
        act.maxProjectileTargets > 0u ? act.maxProjectileTargets : 8u;
    const int fbDmg = (c.native.wizards &&
                       c.native.wizards->spellMeta.size() > 71u &&
                       c.native.wizards->spellMeta[71].damage > 0)
                          ? c.native.wizards->spellMeta[71].damage
                          : 20;
    unsigned hits = 0;
    for (auto &other : c.world.creatures) {
      if (hits >= maxTargets)
        break;
      if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
        continue;
      if (c.world.relation.at(unsigned(a.ai.owner))
              .at(unsigned(other.ai.owner)) != 0)
        continue;
      if (m::creatureDistance(a.ai.position, other.ai.position,
                              c.world.dimensions) <= act.areaRadius) {
        spawnTalismanFireballVisual(a, other);
        typedDamage(other, fbDmg, DamageKind::fire, a.ai.owner,
                    int(a.ai.slot), true);
        ++hits;
      }
    }
    return hits > 0u ? ArtifactUseOutcome::triggered
                     : ArtifactUseOutcome::notTriggered;
  }
  case game::Pe32ObjectDispatchKind::syrinxPipes: {
    // Exact Chaos.exe 0x004677f0 (Artifact::UseSyrinxPipes):
    // 1. Validate caster army (0x0046783d) and living owner wizard (0x00467863 -> 0x466870).
    // 2. Scan living hostile non-wizard creatures ({0, 24..26} excluded) within Data1 (5) tiles.
    // 3. Roll hyperbolic charm chance against dynamic runtime caster->+0x84 (e.power84).
    // 4. Enforce wizard creature cap (0x004679c9: army->maxCreatures > wizard->activeCreatures)
    //    before transferring ownership.
    if (a.ai.owner < 0 || a.ai.owner >= 8)
      return ArtifactUseOutcome::notTriggered;
    const auto wizSlot = findOwnerWizardSlot(a.ai.owner);
    if (!wizSlot)
      return ArtifactUseOutcome::notTriggered;
    unsigned maxCreatures = 8u;
    if (c.native.wizards) {
      for (const auto &ctrl : c.native.wizards->controllers) {
        if (ctrl.actor == *wizSlot) {
          maxCreatures = ctrl.spellbook.controlLimit;
          break;
        }
      }
    }
    unsigned activeCreatures = 0u;
    for (const auto &unit : c.world.creatures) {
      if (unit.ai.active && unit.ai.health > 0u && unit.ai.owner == a.ai.owner &&
          !m::isWizardKind(unit.ai.kind) && unit.ai.type != 0u &&
          unit.ai.type != 24u && unit.ai.type != 25u && unit.ai.type != 26u) {
        ++activeCreatures;
      }
    }
    const int strength = act.charmStrength > 0 ? act.charmStrength : 80;
    const int casterStat84 =
        a.ai.slot < c.execution.size()
            ? int(c.execution[a.ai.slot].power84)
            : int(p->native.types.at(a.ai.type).magicResist);
    const int threshold =
        game::pe32SyrinxPipesCharmChancePct(strength, casterStat84);
    for (auto &other : c.world.creatures) {
      if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
        continue;
      if (m::isWizardKind(other.ai.kind) || other.ai.type == 0u ||
          other.ai.type == 24u || other.ai.type == 25u || other.ai.type == 26u)
        continue;
      if (other.ai.owner < 0 || other.ai.owner >= 8 ||
          c.world.relation.at(unsigned(a.ai.owner))
                  .at(unsigned(other.ai.owner)) != 0)
        continue;
      if (m::creatureDistance(a.ai.position, other.ai.position,
                              c.world.dimensions) > act.areaRadius)
        continue;
      const unsigned roll =
          c.native.wizards
              ? ((m::nextRandom(c.native.wizards->random) & 0x7fffffffu) % 100u)
              : ((c.native.tick * 37u + other.ai.slot * 17u) % 100u);
      if (int(roll) <= threshold) {
        // Exact 0x004679c9: refuse charm when activeCreatures >= maxCreatures.
        if (activeCreatures >= maxCreatures)
          continue;
        other.ai.owner = a.ai.owner;
        ++activeCreatures;
        if (other.ai.slot < c.execution.size())
          c.execution[other.ai.slot].dirtyValue = 1u;
        if (commands)
          commands->reset(other);
        for (auto &peer : c.world.creatures) {
          if (peer.ai.active && peer.ai.target == int(other.ai.slot) &&
              peer.ai.owner >= 0 && peer.ai.owner < 8 &&
              c.world.relation.at(unsigned(peer.ai.owner))
                      .at(unsigned(other.ai.owner)) != 0) {
            if (commands)
              commands->reset(peer);
          }
        }
        if (c.native.ownerVisibility) {
          const auto &sharing = c.native.ownerVisibility->sharing;
          const unsigned newOwner = unsigned(other.ai.owner);
          for (unsigned obs = 0; obs < 8; ++obs) {
            other.ai.visible[obs] =
                (obs == newOwner ||
                 (c.world.relation[newOwner][obs] &&
                  sharing[newOwner][obs]))
                    ? 30
                    : 0;
          }
        }
        // Exact Chaos.exe 0x00467a2f..0x00467b26 (G08): if charmed creature is visible
        // to local player [0x644520], emit (width * (height + 1) + 1) * 6 charm particles
        // (type 0x19 = 25); skip when not visible to local player.
        const int localOwner = p->native.maintenance.localOwner;
        const bool visibleToLocal =
            (localOwner >= 0 && localOwner < 8 &&
             other.ai.visible[unsigned(localOwner)] != 0u);
        const std::uint32_t charmParticles = game::pe32SyrinxCharmParticleCount(
            visibleToLocal, other.width, other.height);
        if (charmParticles > 0u) {
          recordSimulationCue(
              c, {0u, c.native.tick, SimulationCueKind::effectCue,
                  game::kPe32SyrinxCharmParticleType, other.ai.slot,
                  charmParticles, other.ai.position});
        }
        cs::updateNativeWorldPlannerSources(c);
        if (c.native.wizards)
          ++c.native.wizards->subversions;
      }
    }
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::dragonsTeeth:
  case game::Pe32ObjectDispatchKind::summoningStatue: {
    // Chaos.exe 0x004672c0 (Skeleton 11) & 0x00467b60 (28..49 -> 1..22, 58 -> 23).
    if (commands && act.summonSpeciesId &&
        performArtifactSummon(c, *p, *commands, a.ai.slot,
                              *act.summonSpeciesId, a.ai.position)) {
      return ArtifactUseOutcome::triggered;
    }
    return ArtifactUseOutcome::notTriggered;
  }
  case game::Pe32ObjectDispatchKind::creatureEffigy: {
    // Chaos.exe 0x00468d6b: hit all living actors of species (id - 61) with atoi(Data1).
    if (act.effigySpeciesId && act.areaDamage > 0) {
      for (auto &other : c.world.creatures) {
        if (!other.ai.active || !other.ai.health)
          continue;
        if (other.ai.type == *act.effigySpeciesId) {
          typedDamage(other, act.areaDamage, DamageKind::magic,
                      a.ai.owner, int(a.ai.slot), true);
        }
      }
    }
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::drumOfConvocation: {
    // Chaos.exe 0x00468c4d: recall all living friendly non-wizard creatures.
    if (commands) {
      for (auto &other : c.world.creatures) {
        if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
          continue;
        if (other.ai.owner != a.ai.owner || m::isWizardKind(other.ai.kind))
          continue;
        performTeleport(c, *p, *commands, other.ai.slot, a.ai.position);
      }
    }
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::shiftingSands: {
    // Chaos.exe 0x00466d70: random teleport within +/-Data1 (20) tiles clamped to map.
    if (commands) {
      const int radius = act.areaRadius > 0 ? act.areaRadius : 20;
      const auto dims = c.world.dimensions;
      const int minX = std::max(1, a.ai.position.x - radius);
      const int maxX = std::min(std::max(1, dims.x - 2), a.ai.position.x + radius);
      const int minY = std::max(1, a.ai.position.y - radius);
      const int maxY = std::min(std::max(1, dims.y - 2), a.ai.position.y + radius);
      const unsigned spanX = unsigned(std::max(1, maxX - minX + 1));
      const unsigned spanY = unsigned(std::max(1, maxY - minY + 1));
      const unsigned rx =
          c.native.wizards ? m::nextRandom(c.native.wizards->random)
                           : (c.native.tick * 1103515245u + 12345u);
      const unsigned ry =
          c.native.wizards ? m::nextRandom(c.native.wizards->random)
                           : (rx * 1103515245u + 12345u);
      m::Cell dest{minX + int(rx % spanX), minY + int(ry % spanY),
                   a.ai.position.z};
      if (performTeleport(c, *p, *commands, a.ai.slot, dest))
        return ArtifactUseOutcome::triggered;
    }
    return ArtifactUseOutcome::notTriggered;
  }
  case game::Pe32ObjectDispatchKind::tangleSeed: {
    // Chaos.exe 0x00467ce0: place Tangle Vine trap 1 tile behind caster.
    if (spawnTangleSeedTrap(c, *p, a.ai.slot, act.trapDurationTicks))
      return ArtifactUseOutcome::triggered;
    return ArtifactUseOutcome::notTriggered;
  }
  case game::Pe32ObjectDispatchKind::scroll: {
    const unsigned scrollId =
        artSpec.objectId >= 53u && artSpec.objectId <= 56u
            ? (artSpec.objectId - 52u)
            : 1u;
    if (aux->scrollEvents.size() < 128u) {
      aux->scrollEvents.push_back(
          CollectedScrollEvent{scrollId, a.ai.slot, a.ai.owner, c.native.tick});
    }
    if (objMagnitude > 0u || objSpellGrant > 0u)
      grantOwnerMana(a.ai.owner, objMagnitude, objSpellGrant);
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::campaignRelic:
    if (objMagnitude > 0u || objSpellGrant > 0u)
      grantOwnerMana(a.ai.owner, objMagnitude, objSpellGrant);
    return ArtifactUseOutcome::triggered;
  case game::Pe32ObjectDispatchKind::keyUnlock: {
    // Exact Chaos.exe 0x00468b10 (Hand of Glory 16 / Door Key 51 / Chest Key 52, GAP-1K-14):
    // Unlock the nearest adjacent locked chest within Chebyshev distance 1,
    // granting its loot and unlinking its map object; else play error buzzer 0x3f3.
    for (auto &obj : c.native.worldObjects) {
      if (!obj.active)
        continue;
      const game::ArtifactRuleSpec *objSpec =
          obj.objectType <= 122u ? p->artifactCatalog.find(obj.objectType) : nullptr;
      const bool isChestObj =
          obj.category == cs::NativeWorldObjectKind::chest ||
          (objSpec && objSpec->dispatchKind == game::Pe32ObjectDispatchKind::chest);
      if (!isChestObj)
        continue;
      const bool locked =
          obj.health > 0u || (obj.spellGrant == 0u && obj.magnitude == 0u);
      if (!locked)
        continue;
      const int dxy = std::max(std::abs(a.ai.position.x - obj.position.x),
                               std::abs(a.ai.position.y - obj.position.y));
      const int dz = std::abs(a.ai.position.z - obj.position.z);
      if (dxy > 1 || dz > 1)
        continue;
      obj.health = 0u;
      if (obj.magnitude > 0u || obj.spellGrant > 0u) {
        grantOwnerMana(a.ai.owner, obj.magnitude, obj.spellGrant);
        if (obj.magnitude > 0u && a.ai.health < a.ai.maximumHealth)
          health(a, m::Entry::signedHealth, int(obj.magnitude), a.ai.owner,
                 int(a.ai.slot), false);
      } else {
        grantWeightedChestLoot(a);
      }
      unlinkActionObject(c, obj.position, obj.objectType ? obj.objectType : 62u);
      obj.active = false;
      if (c.native.wizards)
        ++c.native.wizards->strategic.itemsCollected;
      return ArtifactUseOutcome::triggered;
    }
    return ArtifactUseOutcome::errorBuzzer;
  }
  case game::Pe32ObjectDispatchKind::chest:
  case game::Pe32ObjectDispatchKind::errorBuzzer:
  case game::Pe32ObjectDispatchKind::noOp:
    return ArtifactUseOutcome::notTriggered;
  }
  return ArtifactUseOutcome::notTriggered;
}

bool Combat::activateInventorySlot(unsigned actorSlot, unsigned invIndex) {
  if (actorSlot >= c.world.creatures.size())
    return false;
  auto &a = c.world.creatures[actorSlot];
  if (!a.ai.active || !a.ai.health || invIndex >= a.inventory.size())
    return false;
  auto &slot = a.inventory[invIndex];
  if (!slot.available || slot.count == 0u)
    return false;
  const game::ArtifactRuleSpec *artSpec =
      slot.kind <= 122u ? p->artifactCatalog.find(slot.kind) : nullptr;
  if (!artSpec)
    return false;

  auto hasFreeEffectSlot = [&]() -> bool {
    if (!c.native.wizards)
      return true;
    for (const auto &ef : c.native.wizards->effects) {
      if (!ef.active)
        return true;
    }
    return false;
  };
  auto emitErrorBuzzer = [&]() {
    SimulationAudioCue cue;
    cue.tick = c.native.tick;
    cue.kind = SimulationCueKind::artifactAudio;
    cue.spellOrCueId = 1011u; // Chaos.exe 0x3f3 error buzzer
    cue.actorSlot = a.ai.slot;
    cue.auxArg = 0u;
    cue.position = a.ai.position;
    recordSimulationCue(c, cue);
  };

  // Chaos.exe UseItem 0x00468b3c / 0x00468b56 (GAP-1K-14): using food from inventory
  // requires a free effect slot (0x26); if full, play error buzzer 0x3f3 without
  // spending the inventory charge.
  if (artSpec->dispatchKind == game::Pe32ObjectDispatchKind::food) {
    if (!hasFreeEffectSlot()) {
      emitErrorBuzzer();
      return false;
    }
    const unsigned foodId = (slot.kind <= 6u && slot.kind != 5u) ? slot.kind : 0u;
    const unsigned healAmt =
        slot.magnitude > 0u
            ? slot.magnitude
            : (artSpec->healthRestore > 0 ? unsigned(artSpec->healthRestore) : 60u);
    spawnArtifactPickupEffect(ArtifactPickupKind::eatFood, foodId, healAmt, 0u,
                              1u, a.ai.slot, a.ai.slot, a.ai.owner);
    --slot.count;
    if (slot.count == 0u) {
      slot.available = 0u;
      slot.kind = 0u;
      slot.magnitude = 0u;
      if (a.inventoryCount > 0u)
        --a.inventoryCount;
    }
    count(5);
    return true;
  }

  // Exact Chaos.exe 0x00468ea2 (GAP-1K-14): Holy Water (18) requires a free
  // effect slot (0x0b); if full, play error buzzer 0x3f3 without spending charge.
  if (artSpec->dispatchKind == game::Pe32ObjectDispatchKind::holyWater &&
      !hasFreeEffectSlot()) {
    emitErrorBuzzer();
    return false;
  }

  const auto outcome = executeArtifactEffect(
      a, *artSpec, slot.magnitude, /*objSpellGrant=*/0u, /*fromInventory=*/true);
  if (outcome != ArtifactUseOutcome::triggered) {
    if (outcome == ArtifactUseOutcome::errorBuzzer ||
        artSpec->dispatchKind == game::Pe32ObjectDispatchKind::thorsHammer ||
        artSpec->dispatchKind == game::Pe32ObjectDispatchKind::talismanOfSpite ||
        artSpec->dispatchKind == game::Pe32ObjectDispatchKind::dragonsTeeth ||
        artSpec->dispatchKind == game::Pe32ObjectDispatchKind::summoningStatue) {
      emitErrorBuzzer();
    }
    return false;
  }
  const unsigned usedObjectId = artSpec->objectId;
  --slot.count;
  if (slot.count == 0u) {
    slot.available = 0u;
    slot.kind = 0u;
    slot.magnitude = 0u;
    if (a.inventoryCount > 0u)
      --a.inventoryCount;
  }
  SimulationAudioCue cue;
  cue.tick = c.native.tick;
  cue.kind = SimulationCueKind::artifactAudio;
  cue.spellOrCueId = usedObjectId;
  cue.actorSlot = a.ai.slot;
  cue.auxArg = 1u; // Play object activation sound via SoundCatalog::objectSoundId
  cue.position = a.ai.position;
  recordSimulationCue(c, cue);
  count(5);
  return true;
}

void Combat::advanceActivePickups() {
  if (!aux)
    return;
  std::vector<ActiveArtifactPickup> pickups;
  {
    std::lock_guard<std::mutex> lock(auxRegistryMutex());
    if (aux->activePickups.empty())
      goto aiWizardFoodCheck;
    pickups.swap(aux->activePickups);
  }
  {
    std::vector<ActiveArtifactPickup> remaining;
    remaining.reserve(pickups.size());
    for (auto &pk : pickups) {
      ++pk.phaseTick;
      ++pk.totalTick;

      if (pk.kind == ArtifactPickupKind::eatFood) {
        if (pk.carrierSlot >= c.world.creatures.size())
          continue;
        auto &eater = c.world.creatures[pk.carrierSlot];
        if (!eater.ai.active || eater.ai.health == 0u)
          continue;
        // Exact Chaos.exe Effects6.ani (0x0049592d -> 0x00498264 -> 0x00464ec0)
        // per-foodId bite ticks from NoCdAnimationPlayer (delay=5 => 12 ticks between
        // event-2 bites; advanceWorldObjects runs before advanceActivePickups so both
        // world pickup and inventory use_item tick phaseTick=1 on their spawn tick).
        std::array<unsigned, 4> biteTicks{{20u, 32u, 44u, 56u}};
        unsigned endTick = 62u;
        switch (pk.objectType) {
        case 1u:
        case 4u:
        case 6u:
          biteTicks = {{18u, 30u, 42u, 54u}};
          endTick = 60u;
          break;
        case 2u:
          biteTicks = {{17u, 29u, 41u, 53u}};
          endTick = 71u;
          break;
        case 3u:
          biteTicks = {{27u, 39u, 51u, 63u}};
          endTick = 69u;
          break;
        default:
          break;
        }
        if (pk.bitesApplied < 4u && pk.phaseTick == biteTicks[pk.bitesApplied]) {
          const unsigned total = pk.magnitude > 0u ? pk.magnitude : 60u;
          const unsigned baseBite = total / 4u;
          unsigned biteHeal = 0u;
          if (total < 4u) {
            biteHeal = (pk.bitesApplied < total) ? 1u : 0u;
          } else {
            biteHeal = (pk.bitesApplied < 3u) ? baseBite : (total - baseBite * 3u);
          }
          if (biteHeal > 0u) {
            health(eater, m::Entry::signedHealth, int(biteHeal), eater.ai.owner,
                   int(eater.ai.slot), false);
          }
          SimulationAudioCue cue;
          cue.tick = c.native.tick;
          cue.kind = SimulationCueKind::artifactAudio;
          // Chaos.exe 0x00498338 / 0x00498358: 0x404 (1028 drink) for Wine (4), 0x403 (1027 eat) else.
          cue.spellOrCueId = (pk.objectType == 4u) ? 1028u : 1027u;
          cue.actorSlot = eater.ai.slot;
          cue.auxArg = 0u;
          cue.position = eater.ai.position;
          recordSimulationCue(c, cue);
          ++pk.bitesApplied;
        }
        if (pk.phaseTick < endTick)
          remaining.push_back(pk);
        continue;
      }

      if (pk.kind == ArtifactPickupKind::wizardPickup) {
        if (pk.carrierSlot >= c.world.creatures.size())
          continue;
        const auto &wiz = c.world.creatures[pk.carrierSlot];
        if (!wiz.ai.active || wiz.ai.health == 0u)
          continue;
        // Chaos.exe Effect 88 (0x58): floats above wizard's head until event 2 (~25 ticks).
        if (pk.phaseTick < 26u)
          remaining.push_back(pk);
        continue;
      }

      // ArtifactPickupKind::objectTeleport (Effect 39 + Effect 55):
      // 1. risingOnCarrier (25t) -> 2. teleportOut (6t) -> 3. teleportIn (6t) -> 4. descendingOnWizard (17t)
      if (pk.phase == ArtifactPickupPhase::risingOnCarrier) {
        if (pk.carrierSlot >= c.world.creatures.size())
          continue;
        const auto &carrier = c.world.creatures[pk.carrierSlot];
        if (!carrier.ai.active || carrier.ai.health == 0u)
          continue;
        if (pk.phaseTick >= 25u) {
          pk.phase = ArtifactPickupPhase::teleportOut;
          pk.phaseTick = 0u;
          SimulationAudioCue cue;
          cue.tick = c.native.tick;
          cue.kind = SimulationCueKind::artifactAudio;
          cue.spellOrCueId = 1022u; // Chaos.exe 0x00496165: sound 0x3fe (ARTIFACT_TELEPORT)
          cue.actorSlot = carrier.ai.slot;
          cue.auxArg = 0u;
          cue.position = carrier.ai.position;
          recordSimulationCue(c, cue);
        }
        remaining.push_back(pk);
        continue;
      }

      if (pk.phase == ArtifactPickupPhase::teleportOut) {
        if (pk.carrierSlot >= c.world.creatures.size())
          continue;
        const auto &carrier = c.world.creatures[pk.carrierSlot];
        if (!carrier.ai.active || carrier.ai.health == 0u)
          continue;
        if (pk.phaseTick >= 6u) {
          auto wizSlot = findOwnerWizardSlot(pk.owner);
          if (!wizSlot || *wizSlot >= c.world.creatures.size())
            continue;
          pk.wizardSlot = *wizSlot;
          pk.phase = ArtifactPickupPhase::teleportIn;
          pk.phaseTick = 0u;
        }
        remaining.push_back(pk);
        continue;
      }

      if (pk.phase == ArtifactPickupPhase::teleportIn) {
        if (pk.wizardSlot >= c.world.creatures.size())
          continue;
        const auto &wiz = c.world.creatures[pk.wizardSlot];
        if (!wiz.ai.active || wiz.ai.health == 0u)
          continue;
        if (pk.phaseTick >= 6u) {
          pk.phase = ArtifactPickupPhase::descendingOnWizard;
          pk.phaseTick = 0u;
        }
        remaining.push_back(pk);
        continue;
      }

      if (pk.phase == ArtifactPickupPhase::descendingOnWizard) {
        if (pk.wizardSlot >= c.world.creatures.size())
          continue;
        auto &wiz = c.world.creatures[pk.wizardSlot];
        if (!wiz.ai.active || wiz.ai.health == 0u)
          continue;
        if (pk.phaseTick >= 17u) {
          const bool delivered = deliverItemToWizard(
              wiz, pk.objectType, pk.magnitude, pk.spellGrant, pk.charges,
              /*spawnVisual=*/false);
          if (!delivered && c.native.worldObjects.size() < 128u) {
            // Chaos.exe 0x004985da -> 0x004694e0 (FindDropCell) -> 0x00468ad0/0x00469170:
            // search 5x5x5 spiral (z+2..z-2) for a valid standable drop cell.
            auto dropPos = findArtifactDropCell(c, *p, wiz.ai.position);
            if (!dropPos && c.native.cells.empty())
              dropPos = wiz.ai.position;
            if (dropPos) {
              cs::NativeWorldObject dropped;
              dropped.active = true;
              dropped.objectType = pk.objectType;
              dropped.category = (pk.objectType <= 6u && pk.objectType != 5u)
                                     ? cs::NativeWorldObjectKind::food
                                     : cs::NativeWorldObjectKind::manaArtifact;
              dropped.position = *dropPos;
              dropped.magnitude = pk.magnitude;
              dropped.spellGrant = pk.spellGrant;
              (void)spawnWorldObjectOrTriggerPedestal(
                  c, *p, std::move(dropped), /*checkPedestalFlag=*/false,
                  pk.charges);
            }
          }
          continue;
        }
        remaining.push_back(pk);
      }
    }
    std::vector<ActiveArtifactPickup> snapshot;
    std::uint64_t nextId = 1u;
    {
      std::lock_guard<std::mutex> lock(auxRegistryMutex());
      for (auto &pk : remaining)
        aux->activePickups.push_back(std::move(pk));
      snapshot = aux->activePickups;
      nextId = aux->nextPickupId;
    }
    savePickupsToBackend(c, snapshot, nextId);
  }

aiWizardFoodCheck:
  // AI wizards eat carried food from inventory when wounded (just like Chaos.exe AI UseItem).
  if (c.native.wizards) {
    for (const auto &ctrl : c.native.wizards->controllers) {
      if (ctrl.actor >= c.world.creatures.size())
        continue;
      auto &wiz = c.world.creatures[ctrl.actor];
      if (!wiz.ai.active || wiz.ai.health == 0u)
        continue;
      if (wiz.ai.owner >= 0 && wiz.ai.owner < int(c.world.human.size()) &&
          c.world.human[unsigned(wiz.ai.owner)] != 0)
        continue;
      if (wiz.ai.health * 4u >= wiz.ai.maximumHealth * 3u)
        continue;
      bool alreadyEating = false;
      {
        std::lock_guard<std::mutex> lock(auxRegistryMutex());
        for (const auto &pk : aux->activePickups) {
          if (pk.kind == ArtifactPickupKind::eatFood && pk.carrierSlot == wiz.ai.slot) {
            alreadyEating = true;
            break;
          }
        }
      }
      if (alreadyEating)
        continue;
      for (unsigned idx = 0u; idx < wiz.inventory.size(); ++idx) {
        const auto &slot = wiz.inventory[idx];
        if (!slot.available || slot.count == 0u)
          continue;
        if (slot.kind <= 6u && slot.kind != 5u) {
          (void)activateInventorySlot(wiz.ai.slot, idx);
          break;
        }
      }
    }
  }
}

void Combat::advanceWorldObjects() {
  if (c.native.worldObjects.empty())
    return;
  for (int maxDist : {0, 1}) {
    for (auto &a : c.world.creatures) {
      if (!a.ai.active || !a.ai.health)
        continue;
      const auto &nt = p->native.types.at(a.ai.type);
      const unsigned mask = nt.artifactUseMask;
      if (!mask)
        continue;
      const bool isWizard = m::isWizardKind(a.ai.kind) || a.ai.type == 0u;
      for (auto &obj : c.native.worldObjects) {
        if (!obj.active)
          continue;
        if (obj.category == cs::NativeWorldObjectKind::destructible)
          continue;
        const game::ArtifactRuleSpec *artSpec =
            obj.objectType <= 122u ? p->artifactCatalog.find(obj.objectType) : nullptr;
        const bool isChestObj =
            obj.category == cs::NativeWorldObjectKind::chest ||
            (artSpec && artSpec->dispatchKind == game::Pe32ObjectDispatchKind::chest);
        // Exact Chaos.exe 0x00468470 G02 (0x004684a0..0x004684c4):
        // When !g_isMultiplayer ([0x68991c] == 0) and !Creature::IsPlayer (0x506220,
        // owner != localOwner), reject all world objects outside Food (0..6),
        // Mana Sprite (19), and Place of Power (61). Prevents enemy AI armies in
        // single-player campaign from stealing dropped ingredients, relics, scrolls,
        // chests, or artefacts.
        if (!p->multiplayer && a.ai.owner != c.world.localOwner) {
          const bool allowedFood =
              obj.category == cs::NativeWorldObjectKind::food ||
              (obj.objectType <= 6u && !isChestObj &&
               obj.category != cs::NativeWorldObjectKind::talisman);
          const bool allowedManaSprite =
              obj.objectType == 19u ||
              (obj.category == cs::NativeWorldObjectKind::manaArtifact &&
               obj.objectType == 0u);
          const bool allowedPoP = (obj.objectType == 61u);
          if (!allowedFood && !allowedManaSprite && !allowedPoP)
            continue;
        }
        // Exact Chaos.exe 0x0051a8f0..0x0051a962: passive world-object pickup checks
        // the creature's exact cell/footprint (dxy == 0 && dz == 0). Impassable chests
        // retain adjacent (maxDist == 1) interaction.
        const int footprintSpan = std::max(1, int(a.width));
        const int dx = obj.position.x < a.ai.position.x
                           ? (a.ai.position.x - obj.position.x)
                           : (obj.position.x >= a.ai.position.x + footprintSpan
                                  ? (obj.position.x - (a.ai.position.x + footprintSpan - 1))
                                  : 0);
        const int dy = obj.position.y < a.ai.position.y
                           ? (a.ai.position.y - obj.position.y)
                           : (obj.position.y >= a.ai.position.y + footprintSpan
                                  ? (obj.position.y - (a.ai.position.y + footprintSpan - 1))
                                  : 0);
        const int dxy = std::max(dx, dy);
        const int dz = std::abs(a.ai.position.z - obj.position.z);
        const int dist3 = std::max(dxy, dz);
        if (isChestObj) {
          if (dist3 != maxDist)
            continue;
        } else {
          if (maxDist > 0 || dist3 != 0)
            continue;
        }
        auto markConsumed = [&] {
          obj.active = false;
          if (c.native.wizards)
            ++c.native.wizards->strategic.itemsCollected;
          count(5);
        };

        // 1. Chests (OBJECT_50 / NativeWorldObjectKind::chest) — Exact 0x004681f0:
        if (obj.category == cs::NativeWorldObjectKind::chest ||
            (artSpec && artSpec->dispatchKind == game::Pe32ObjectDispatchKind::chest)) {
          if ((mask & ArtifactUseOpenChest) && !a.block7c) {
            // G02 (0x00468219): explicit unlocked sentinel (obj.owner == 1) vs locked
            // (+0x6e != -1 -> health > 0), with fallback for legacy synthetic tests.
            const bool locked =
                (obj.owner != 1) &&
                (obj.health > 0u ||
                 (obj.maximumHealth == 0u && obj.spellGrant == 0u && obj.magnitude == 0u));
            if (locked) {
              // G03 (0x0046822c): ONLY wizards (0x411e50 & +0x7c==0) may consume their OWN key.
              if (isWizard && consumeLockedChestKey(a)) {
                // G04 (0x0046824d): two-step unlock — clear lock (+0x6e = -1) and RETURN without opening yet.
                obj.health = 0u;
                obj.maximumHealth = 1u;
                obj.owner = 1;
                count(5);
                continue;
              }
              // G05 (0x0046828b): local player receives HUD locked-chest message (4).
              if (a.ai.owner == c.world.localOwner) {
                recordSimulationCue(
                    c, {0u, c.native.tick, SimulationCueKind::artifactAudio, 1011u,
                        a.ai.slot, 4u, obj.position});
              }
              continue;
            }
            m::AutonomousCreature *recipient = &a;
            if (!isWizard) {
              if (const auto wizSlot = findOwnerWizardSlot(a.ai.owner);
                  wizSlot && *wizSlot < c.world.creatures.size()) {
                recipient = &c.world.creatures[*wizSlot];
              }
            }
            // Authored MPS chest payload: 1000..1122 -> itemId 0..122 (Chaos.exe 0x00468404).
            const bool hasAuthoredPayload =
                (obj.magnitude >= 1000u && obj.magnitude <= 1122u);
            const unsigned payloadId =
                hasAuthoredPayload ? (obj.magnitude - 1000u) : 0u;
            // G07 (0x004683de): refuse to open if owner wizard inventory >= 42 or unique >= 26.
            if (m::isWizardKind(recipient->ai.kind) || recipient->ai.type == 0u) {
              std::vector<game::Pe32WizardSpellbookSlot> recSlots;
              recSlots.reserve(recipient->inventory.size());
              bool hasPayloadDup = false;
              for (const auto &sl : recipient->inventory) {
                recSlots.push_back({sl.kind, sl.available != 0u && sl.count > 0u});
                if (hasAuthoredPayload && sl.available && sl.count > 0u &&
                    sl.kind == payloadId) {
                  hasPayloadDup = true;
                }
              }
              const std::uint32_t recUnique =
                  game::pe32WizardCountUniqueActiveSpellsPlusBase(recSlots, 0u);
              const bool payloadExempt =
                  hasAuthoredPayload && ((payloadId >= 97u) || hasPayloadDup);
              if (recipient->inventoryCount >= recipient->inventory.size() ||
                  (recUnique >= game::kPe32WizardMaxUniqueSpellCount && !payloadExempt)) {
                continue;
              }
            }
            // G06/G08 (0x0046834c / 0x00468404): scan 4 cardinal neighbors for chest-wall
            // flags_b0 & 0x10 (and z+1 upper tile flags_b0 & 0x10, 0xc9..0xcc +8 anim offset).
            unsigned chestOpenAnimIdx = 0u;
            if (!c.native.cells.empty() && c.world.dimensions.x > 0 &&
                c.world.dimensions.y > 0 && c.world.dimensions.z > 0) {
              constexpr int kCardDx[4] = {0, 1, 0, -1};
              constexpr int kCardDy[4] = {-1, 0, 1, 0};
              const auto d = c.world.dimensions;
              for (unsigned dir = 0u; dir < 4u; ++dir) {
                const int nx = (obj.position.x + kCardDx[dir] + d.x) % d.x;
                const int ny = (obj.position.y + kCardDy[dir] + d.y) % d.y;
                const std::size_t idx0 =
                    (std::size_t(obj.position.z) * std::size_t(d.y) + std::size_t(ny)) *
                        std::size_t(d.x) +
                    std::size_t(nx);
                if (idx0 >= c.native.cells.size())
                  continue;
                const unsigned k0 = c.native.cells[idx0].kind;
                if (k0 < p->native.terrain.size() &&
                    (p->native.terrain[k0].flags_b0 & 0x10u) != 0u &&
                    obj.position.z + 1 < d.z) {
                  const std::size_t idx1 =
                      (std::size_t(obj.position.z + 1) * std::size_t(d.y) + std::size_t(ny)) *
                          std::size_t(d.x) +
                      std::size_t(nx);
                  if (idx1 < c.native.cells.size()) {
                    const unsigned k1 = c.native.cells[idx1].kind;
                    if (k1 < p->native.terrain.size() &&
                        (p->native.terrain[k1].flags_b0 & 0x10u) != 0u) {
                      chestOpenAnimIdx = dir + ((k1 >= 0xc9u && k1 <= 0xccu) ? 8u : 0u);
                      break;
                    }
                  }
                }
              }
            }
            (void)chestOpenAnimIdx;
            // G08 (0x00468404 -> 0x00468470): spawn/deliver authored chest payload +0x6a when present.
            if (hasAuthoredPayload) {
              const auto *payloadSpec = p->artifactCatalog.find(payloadId);
              const unsigned payloadCharges =
                  payloadSpec ? std::max(1u, payloadSpec->initialCharges) : 1u;
              (void)deliverItemToWizard(*recipient, payloadId, 0u, 0u,
                                        payloadCharges, /*spawnVisual=*/true);
            } else if (obj.magnitude > 0u || obj.spellGrant > 0u) {
              grantOwnerMana(recipient->ai.owner, obj.magnitude, obj.spellGrant);
              if (obj.magnitude > 0u && recipient->ai.health < recipient->ai.maximumHealth)
                health(*recipient, m::Entry::signedHealth, int(obj.magnitude),
                       recipient->ai.owner, int(recipient->ai.slot), false);
            } else {
              grantWeightedChestLoot(*recipient);
            }
            unlinkActionObject(c, obj.position,
                               obj.objectType ? obj.objectType : 62u);
            markConsumed();
          }
          continue;
        }

        // Objects with UsedBy=NONE (57 NA, 61 Place of Power) are never picked up.
        if (artSpec && !artSpec->usableByWizard && !artSpec->usableByCreature &&
            obj.category != cs::NativeWorldObjectKind::talisman &&
            obj.category != cs::NativeWorldObjectKind::food) {
          continue;
        }

        const bool isFood =
            obj.category == cs::NativeWorldObjectKind::food ||
            (artSpec && artSpec->dispatchKind == game::Pe32ObjectDispatchKind::food);
        const bool isTalisman = obj.category == cs::NativeWorldObjectKind::talisman;

        // 2. Wizard world pickup (Chaos.exe Switch 1: 0x00468571..0x00468743)
        if (isWizard) {
          if (a.block7c)
            continue;
          if (!(mask & (ArtifactUsePickup | ArtifactUseCollect | ArtifactUseEat)))
            continue;
          if (isTalisman) {
            const unsigned talId = obj.objectType > 0u ? obj.objectType : 20u;
            if (addToInventory(a, talId, obj.spellGrant, 1u)) {
              grantOwnerMana(a.ai.owner, obj.magnitude, obj.spellGrant);
              spawnArtifactPickupEffect(ArtifactPickupKind::wizardPickup, talId,
                                        obj.magnitude, obj.spellGrant, 1u,
                                        a.ai.slot, a.ai.slot, a.ai.owner);
              markConsumed();
            }
            continue;
          }
          unsigned objType = obj.objectType;
          if (isFood) {
            objType = (obj.objectType <= 6u && obj.objectType != 5u) ? obj.objectType : 0u;
          } else if (obj.category == cs::NativeWorldObjectKind::manaArtifact &&
                     (artSpec == nullptr || obj.objectType == 19u ||
                      artSpec->dispatchKind == game::Pe32ObjectDispatchKind::noOp)) {
            objType = 19u;
          }
          const game::ArtifactRuleSpec *effSpec =
              objType <= 122u ? p->artifactCatalog.find(objType) : nullptr;
          if (effSpec && effSpec->dispatchKind == game::Pe32ObjectDispatchKind::noOp)
            continue;
          const unsigned charges =
              effSpec ? std::max(1u, effSpec->initialCharges) : 1u;
          if (deliverItemToWizard(a, objType, obj.magnitude, obj.spellGrant,
                                  charges, /*spawnVisual=*/true)) {
            markConsumed();
          }
          continue;
        }

        // 3. Creature world pickup (Chaos.exe Switch 2: 0x00468744..0x004689ed)
        if (a.block7c)
          continue;
        if (artSpec && artSpec->usableByWizard && !artSpec->usableByCreature)
          continue;

        if (isFood) {
          const unsigned foodId =
              (obj.objectType <= 6u && obj.objectType != 5u) ? obj.objectType : 0u;
          const unsigned healAmt =
              obj.magnitude > 0u
                  ? obj.magnitude
                  : (artSpec && artSpec->healthRestore > 0
                         ? unsigned(artSpec->healthRestore)
                         : 60u);
          if ((mask & ArtifactUseEat) && a.ai.health < a.ai.maximumHealth) {
            // Chaos.exe 0x0046877f -> Effect 38 (EAT_FOOD): floats above creature's head and heals in 4 bites.
            spawnArtifactPickupEffect(ArtifactPickupKind::eatFood, foodId, healAmt,
                                      0u, 1u, a.ai.slot, a.ai.slot, a.ai.owner);
            markConsumed();
          } else if (mask & ArtifactUsePickup) {
            // Chaos.exe 0x004688d5 -> 0x00467fe0 -> Effect 39 (OBJECT_TELEPORT):
            // floats above creature's head -> teleports -> appears over wizard -> enters wizard inventory!
            if (const auto wizSlot = findOwnerWizardSlot(a.ai.owner)) {
              spawnArtifactPickupEffect(ArtifactPickupKind::objectTeleport, foodId,
                                        healAmt, 0u, 1u, a.ai.slot, *wizSlot,
                                        a.ai.owner);
              markConsumed();
            }
          }
          continue;
        }

        if (mask & (ArtifactUsePickup | ArtifactUseCollect)) {
          unsigned objType = obj.objectType;
          if (isTalisman && objType == 0u)
            objType = 20u;
          else if (obj.category == cs::NativeWorldObjectKind::manaArtifact &&
                   (artSpec == nullptr ||
                    artSpec->dispatchKind == game::Pe32ObjectDispatchKind::noOp))
            objType = 19u;
          const game::ArtifactRuleSpec *effSpec =
              objType <= 122u ? p->artifactCatalog.find(objType) : nullptr;
          if (effSpec && effSpec->dispatchKind == game::Pe32ObjectDispatchKind::noOp)
            continue;
          const unsigned charges =
              effSpec ? std::max(1u, effSpec->initialCharges) : 1u;
          if (const auto wizSlot = findOwnerWizardSlot(a.ai.owner)) {
            // Chaos.exe 0x004689a6 -> 0x00467fe0 -> Effect 39 (OBJECT_TELEPORT)
            spawnArtifactPickupEffect(ArtifactPickupKind::objectTeleport, objType,
                                      obj.magnitude, obj.spellGrant, charges,
                                      a.ai.slot, *wizSlot, a.ai.owner);
            markConsumed();
          } else if (addToInventory(a, objType,
                                    obj.magnitude > 0u ? obj.magnitude : 1u,
                                    charges)) {
            markConsumed();
          }
        }
      }
    }
  }
}

void Combat::advancePreCreatureSystems() {
  ensureArtifactSlots();
  for (unsigned slot = 0; slot < aux->actorArtifacts.size(); ++slot) {
    auto &effects = aux->actorArtifacts[slot];
    if (!effects.empty())
      game::tickActiveArtifactEffects(effects, 1u);
    syncSlotArtifactsFromMaintenance(slot);
  }
}

void Combat::advanceCreatureDrowning() {
  if (p->waterLevel == 0u || p->pe32WaterDrowning.rateOfDrowning <= 0)
    return;
  const std::int32_t waterLevel = static_cast<std::int32_t>(p->waterLevel);
  const std::int32_t rate = p->pe32WaterDrowning.rateOfDrowning;
  const auto dims = c.world.dimensions;
  const bool hasCells =
      dims.x > 0 && dims.y > 0 && dims.z > 0 &&
      c.native.cells.size() ==
          std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z);
  auto hasSurfaceSupport = [&](const auto &pos) -> bool {
    if (!hasCells || pos.x < 0 || pos.x >= dims.x || pos.y < 0 ||
        pos.y >= dims.y)
      return false;
    const int checkZ = pos.z - 1;
    if (checkZ < 0 || checkZ >= dims.z)
      return false;
    const auto &cell =
        c.native.cells[cellIndex(dims, {pos.x, pos.y, checkZ})];
    return cell.kind != 0u;
  };
  for (auto &a : c.world.creatures) {
    if (!a.ai.active || !a.ai.health || a.ai.flying)
      continue;
    const std::int32_t height =
        static_cast<std::int32_t>(std::max(1u, a.height));
    const std::int32_t swim = static_cast<std::int32_t>(a.movementKind);
    const std::int32_t delta = game::pe32ComputeDrowningHealthDelta(
        a.ai.position.z, height, waterLevel, swim,
        hasSurfaceSupport(a.ai.position), rate);
    if (delta < 0)
      health(a, m::Entry::signedHealth, delta, -1, -1, true);
  }
}

void Combat::advanceCreatureMrRecovery() {
  if (!c.native.wizards)
    return;
  const unsigned delay =
      unsigned(std::max<std::int32_t>(1, p->pe32StatusTick.mrRecoveryDelay));
  for (auto &a : c.world.creatures) {
    if (!a.ai.active || !a.ai.health || a.ai.type >= p->native.types.size())
      continue;
    // Exact Chaos.exe Creature::Update MR recovery (0x4f9e90..0x4f9ecb):
    // compares creature+0x84 against CreatureDef[species].MagicResist (+0x28; 50 for wizards).
    unsigned maxMr = p->native.types[a.ai.type].magicResist;
    if (!m::isWizardKind(a.ai.kind) && isCombatCreature(a.ai.type) &&
        isVeterancyBattle(p->bytes) && c.backend.size() > xpOffset(c, 0)) {
      const unsigned rank =
          pe32CreatureRank(c, *p, {a.ai.slot, c.generations.at(a.ai.slot)});
      if (rank > 0u) {
        maxMr = unsigned(std::max<std::int32_t>(
            0, game::pe32ApplyCreatureRankBooster(int(maxMr), rank, p->pe32ManaSystemRules)));
      }
    }
    auto &e = c.execution.at(a.ai.slot);
    auto &m = c.maintenance.at(a.ai.slot);
    if (e.power84 < maxMr && c.native.tick > m.powerDeadline) {
      ++e.power84;
      m.powerDeadline = c.native.tick + delay;
    }
  }
}

void Combat::advanceActiveArtifactTimers() {
  ensureArtifactSlots();
  const std::size_t countSlots =
      std::min(aux->actorArtifacts.size(), c.world.creatures.size());
  for (std::size_t slot = 0u; slot < countSlots; ++slot) {
    if (!aux->actorArtifacts[slot].empty()) {
      game::tickActiveArtifactEffects(aux->actorArtifacts[slot], 1u);
    }
    syncSlotArtifactsFromMaintenance(static_cast<unsigned>(slot));
  }
}

void Combat::advancePostCreatureSystems() {
  for (auto &mt : c.maintenance) {
    if (mt.status780 == 0u && mt.statusEffect == 50u)
      mt.statusEffect.reset();
  }
  advanceActiveArtifactTimers();
  advanceCreatureMrRecovery();
  advanceCreatureDrowning();
  advanceScythianBow();
  advanceCreatureProjectiles();
  advanceWorldObjects();
  advanceActivePickups();
}

void Combat::advanceWorldSystems() {
  advancePreCreatureSystems();
  advancePostCreatureSystems();
}

} // namespace mnm::encounter::combat_detail
