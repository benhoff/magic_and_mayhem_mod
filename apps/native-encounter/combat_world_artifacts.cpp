#include "combat_internal.hpp"
#include "spell_catalog_internal.hpp"
#include "../../game/simulation/pe32_ai_session_rules.hpp"
#include "../../game/simulation/pe32_mana_wizard_rules.hpp"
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
  // Exact Chaos.exe 0x00468700 -> EffectManager::Alloc(0x58 / ET 88):
  // wizard world pickup spawns a 26-tick floating icon effect in the lowest
  // free EffectManager slot (or above an active BlastWave/Magic Mist cloud).
  if (kind == ArtifactPickupKind::wizardPickup && c.native.wizards &&
      c.native.wizards->economy.originalRules &&
      pe32DynamicEffectPoolUsed(*c.native.wizards, c.native.tick, &c) < 1875u) {
    auto &ws = *c.native.wizards;
    bool blastLeasePlugged = hasActivePe32BlastCloud(ws);
    if (!blastLeasePlugged) {
      unsigned prevPlugEndTick = 0u;
      for (const auto &lease : ws.blastPoolLeases) {
        if (lease.admitted < 64u)
          continue;
        unsigned firstExpireDt = 32u;
        for (unsigned dt = 0u; dt < lease.expireHistogram.size(); ++dt) {
          if (lease.expireHistogram[dt] > 0u) {
            firstExpireDt = dt;
            break;
          }
        }
        if (lease.startTick < prevPlugEndTick)
          continue; // Stacked above an earlier active cloud; does not plug low slots.
        prevPlugEndTick = lease.startTick + firstExpireDt;
        if (c.native.tick >= lease.startTick && c.native.tick < prevPlugEndTick) {
          blastLeasePlugged = true;
          break;
        }
      }
    }
    const unsigned minSlot =
        blastLeasePlugged
            ? std::min<unsigned>(
                  ws.effects.size() > 8u ? unsigned(ws.effects.size() - 8u) : 0u,
                  32u)
            : 0u;
    unsigned efSlot = UINT32_MAX;
    for (unsigned j = minSlot; j < ws.effects.size(); ++j) {
      if (!ws.effects[j].active && !isPe32EffectSlotBusy(c, j) &&
          ws.effects[j].placement.parameters[63] != c.native.tick + 1u) {
        efSlot = j;
        break;
      }
    }
    if (efSlot == UINT32_MAX && minSlot > 0u) {
      for (unsigned j = 0u; j < minSlot && j < ws.effects.size(); ++j) {
        if (!ws.effects[j].active && !isPe32EffectSlotBusy(c, j) &&
            ws.effects[j].placement.parameters[63] != c.native.tick + 1u) {
          efSlot = j;
          break;
        }
      }
    }
    const std::size_t cap = std::max<std::size_t>(ws.effectCapacity, ws.effects.size());
    if (efSlot == UINT32_MAX && ws.effects.size() < cap) {
      efSlot = unsigned(ws.effects.size());
      ws.effects.emplace_back();
    }
    if (efSlot != UINT32_MAX) {
      auto &ef = ws.effects[efSlot];
      const unsigned gen = ef.generation;
      ef = {};
      ef.generation = gen ? gen + 1u : 1u;
      ef.active = true;
      ef.spell = 38u;
      ef.placement.type = 0x58u;
      ef.movement.candidate = reconstruction::NoCreature;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
      ex.resolved = true;
      ex.source = carrierSlot;
      ex.target = UINT32_MAX;
      ex.owner = unsigned(std::max(0, owner));
      if (carrierSlot < c.world.creatures.size()) {
        ex.origin = c.world.creatures[carrierSlot].ai.position;
        ex.aim = c.world.creatures[carrierSlot].ai.position;
      }
      ex.pulseInterval = 1u;
      ex.hopsRemaining = 0x58u;
      // Exact Chaos.exe 0x00495bf0 -> 0x004986ca (ET 88 Destroy on EVENT 2):
      // ticks to op=5 a1=2 in objects.cfg -> effectani.cfg Data1 (Effects6.ani):
      // most pickups = 26t; objects {29, 35} = 30t (+2 delay-1 frames);
      // {0, 120, 121, 122} = 27t; {21} = 18t; {81, 83, 84} = 1t.
      unsigned pickupTicks = 26u;
      if (objectType == 29u || objectType == 35u)
        pickupTicks = 30u;
      else if (objectType == 0u || (objectType >= 120u && objectType <= 122u))
        pickupTicks = 27u;
      else if (objectType == 21u)
        pickupTicks = 18u;
      else if (objectType == 81u || objectType == 83u || objectType == 84u)
        pickupTicks = 1u;
      ex.remainingTicks = pickupTicks;
      ef.extended = std::move(ex);
      if (ws.economy.originalRules) {
        unsigned et88Ord = spell_detail::assignPe32FireClusterLowOrd(
            ws, efSlot, c.native.tick, 1u, &c.native.projectiles);
        // Exact Chaos.exe tick order: Creature::Update (world pickup -> ET 88)
        // runs BEFORE EffectManager::Update (ET 6 arrival -> ET 84). Since Native
        // runs wizard pickups after wizard effects, swap ord with any same-tick
        // ET 84 that claimed a lower Fire-cluster ordinal earlier this tick.
        for (unsigned j = 0u; j < ws.effects.size(); ++j) {
          if (j == efSlot)
            continue;
          auto &other = ws.effects[j];
          if (!other.active || !other.extended || other.placement.type != 84u)
            continue;
          if (other.extended->remainingTicks != 8u &&
              other.extended->appliedCount != c.native.tick + 1u)
            continue;
          const unsigned oOrd =
              other.placement.parameters[spell_detail::kPe32FireClusterOrdParam];
          const bool oLower =
              (oOrd == 1023u && et88Ord != 1023u) ||
              (oOrd > 0u && oOrd < 1023u && et88Ord != 1023u &&
               (et88Ord == 0u || oOrd < et88Ord));
          if (oLower) {
            other.placement.parameters[spell_detail::kPe32FireClusterOrdParam] = et88Ord;
            et88Ord = oOrd;
            break;
          }
        }
        ef.placement.parameters[spell_detail::kPe32FireClusterOrdParam] = et88Ord;
      }
    }
  }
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
  // Exact Chaos.exe 0x00509e24 (Creature::CountUniqueItemsAndSpells 0x00509dd0):
  // adds wizard's known spells count (Creature+0x56c, capped at 30, excluding
  // sentinel spell IDs {0, 24, 25, 26}) to unique inventory item count.
  std::uint32_t baseSpellCount = 0u;
  if (c.native.wizards) {
    for (const auto &ctrl : c.native.wizards->controllers) {
      if (ctrl.actor == a.ai.slot) {
        for (unsigned sp = 1u; sp < ctrl.learned.size(); ++sp) {
          if (sp == 24u || sp == 25u || sp == 26u)
            continue;
          if (ctrl.learned[sp])
            ++baseSpellCount;
        }
        if (baseSpellCount > 30u)
          baseSpellCount = 30u;
        break;
      }
    }
  }
  const std::uint32_t uniqueCount =
      game::pe32WizardCountUniqueActiveSpellsPlusBase(invSlots, baseSpellCount);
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
        // G08 (0x005099a8): emit 2D UI pickup sound 0x322 (802) via PlaySoundId
        // unless Mana Sprite (19) or !notifyUi. Use auxArg=8 so kind==0 (Meat)
        // never collides with auxArg==0 (3D PlaySound3D).
        if (notifyUi && kind != 19u) {
          recordSimulationCue(
              c, {0u, c.native.tick, SimulationCueKind::artifactAudio,
                  game::kPe32SoundInventoryPickup, a.ai.slot, 8u, a.ai.position});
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

} // namespace mnm::encounter::combat_detail
