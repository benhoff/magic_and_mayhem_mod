#include "combat_internal.hpp"
#include "../../game/simulation/pe32_mana_wizard_rules.hpp"
#include "../command-session/native_facing.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include "../command-session/native_regional_graph.hpp"
#include "../command-session/native_route.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include <algorithm>

namespace mnm::encounter::combat_detail {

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
        // Fruit (objectType == 2) has a 5th event-2 crunch cue at phaseTick 65
        // (total 4 healing bites across 17, 29, 41, 53 plus 0-heal crunch at 65).
        std::array<unsigned, 4> biteTicks{{20u, 32u, 44u, 56u}};
        unsigned extraCrunchTick = 0u;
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
          extraCrunchTick = 65u;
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
        } else if (extraCrunchTick > 0u && pk.phaseTick == extraCrunchTick) {
          SimulationAudioCue cue;
          cue.tick = c.native.tick;
          cue.kind = SimulationCueKind::artifactAudio;
          cue.spellOrCueId = (pk.objectType == 4u) ? 1028u : 1027u;
          cue.actorSlot = eater.ai.slot;
          cue.auxArg = 0u;
          cue.position = eater.ai.position;
          recordSimulationCue(c, cue);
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
      // 1. risingOnCarrier (27t) -> 2. teleportOut (6t) -> 3. teleportIn (6t) -> 4. descendingOnWizard (15t)
      if (pk.phase == ArtifactPickupPhase::risingOnCarrier) {
        if (pk.carrierSlot >= c.world.creatures.size())
          continue;
        const auto &carrier = c.world.creatures[pk.carrierSlot];
        if (!carrier.ai.active || carrier.ai.health == 0u)
          continue;
        // RBF-20 (docs/retail-bug-fixes.md): retail Effects6.ani Data1 sequences for
        // Weighting=0 items 47, 58, 81, 83, 84 lack opcode-5 event-2, so Chaos.exe
        // Effect 39 terminates without emitting sound 1022 or delivering to wizard.
        if (p->strictPe32EmptyCourierPickupAni &&
            (pk.objectType == 47u || pk.objectType == 58u ||
             pk.objectType == 81u || pk.objectType == 83u ||
             pk.objectType == 84u)) {
          continue;
        }
        if (pk.phaseTick >= 27u) {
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
        if (pk.phaseTick >= 7u) {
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
        if (pk.phaseTick >= 7u) {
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
        if (pk.phaseTick >= 16u) {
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
  const bool origRulesLoop =
      c.native.wizards && c.native.wizards->economy.originalRules;
  std::vector<bool> slotEligibleForPickup(c.world.creatures.size(), true);
  if (origRulesLoop && aux) {
    std::lock_guard<std::mutex> lock(auxRegistryMutex());
    if (aux->tilePickupAnchors.size() < c.world.creatures.size())
      aux->tilePickupAnchors.resize(c.world.creatures.size());
    for (std::size_t si = 0u; si < c.world.creatures.size(); ++si) {
      const auto &a = c.world.creatures[si];
      auto &anchor = aux->tilePickupAnchors[si];
      if (!a.ai.active || !a.ai.health) {
        anchor = {};
        slotEligibleForPickup[si] = false;
        continue;
      }
      bool trigger = anchor.pendingTrigger;
      if (!anchor.initialized) {
        anchor.initialized = true;
        anchor.cell = a.ai.position;
        trigger = true;
      } else if (!(anchor.cell == a.ai.position)) {
        anchor.cell = a.ai.position;
        trigger = true;
      }
      anchor.pendingTrigger = false;
      slotEligibleForPickup[si] = trigger;
    }
  }
  if (c.native.worldObjects.empty())
    return;
  // Exact Chaos.exe 0x0051a8f0 -> 0x004684cb -> 0x0051e7d0 (SetOnPoP) and
  // 0x00512570 (clear +0xfc on leave): sync a.ai.gateFC for all living creatures
  // overlapping an active Place of Power (OBJECT_61), independent of artifactUseMask.
  bool hasActivePoP = false;
  for (const auto &obj : c.native.worldObjects) {
    if (obj.active && obj.owner != 2 && obj.objectType == 61u) {
      hasActivePoP = true;
      break;
    }
  }
  if (hasActivePoP) {
    for (auto &a : c.world.creatures) {
      if (!a.ai.active || !a.ai.health)
        continue;
      const int span = std::max(1, int(a.width));
      bool onPoP = false;
      for (const auto &obj : c.native.worldObjects) {
        if (!obj.active || obj.owner == 2 || obj.objectType != 61u)
          continue;
        if (obj.position.z == a.ai.position.z &&
            obj.position.x >= a.ai.position.x &&
            obj.position.x < a.ai.position.x + span &&
            obj.position.y >= a.ai.position.y &&
            obj.position.y < a.ai.position.y + span) {
          onPoP = true;
          break;
        }
      }
      if (!a.block7c && onPoP) {
        if (a.ai.gateFC == 0u) {
          a.ai.gateFC = 1u;
          if (a.ai.slot < c.maintenance.size())
            c.maintenance[a.ai.slot].upkeepDeadline =
                c.native.tick + p->native.maintenance.upkeepInterval;
        } else if (a.ai.gateFC == 2u) {
          a.ai.gateFC = 1u;
        }
      } else if (!onPoP) {
        if (!origRulesLoop || a.ai.gateFC != 2u || a.ai.motion || a.ai.action == 2u ||
            a.ai.behavior == 5u || a.ai.health == 0u) {
          a.ai.gateFC = 0u;
        }
      }
    }
  }
  // Advance transient dissipating WorldObjects (e.g. Chaos.exe 0x004685dc
  // Mana Sprite ANI_37 in-place 7-tick dissipation spawned on chest open).
  auto isTransientDissipatingManaSprite = [](const cs::NativeWorldObject &obj) {
    return obj.owner == 2 &&
           obj.category == cs::NativeWorldObjectKind::manaArtifact &&
           obj.objectType == 19u && obj.maximumHealth == 7u;
  };
  for (auto &obj : c.native.worldObjects) {
    if (!obj.active || !isTransientDissipatingManaSprite(obj))
      continue;
    if (obj.health > 0u)
      --obj.health;
    if (obj.health == 0u)
      obj.active = false;
  }
  for (int maxDist : {0, 1}) {
    for (auto &a : c.world.creatures) {
      if (!a.ai.active || !a.ai.health)
        continue;
      if (origRulesLoop && a.ai.slot < slotEligibleForPickup.size() &&
          !slotEligibleForPickup[a.ai.slot])
        continue;
      const auto &nt = p->native.types.at(a.ai.type);
      const unsigned mask = nt.artifactUseMask;
      if (!mask)
        continue;
      const bool isWizard = m::isWizardKind(a.ai.kind) || a.ai.type == 0u;
      const std::size_t initialWorldObjCount = c.native.worldObjects.size();
      for (std::size_t objIdx = 0u; objIdx < initialWorldObjCount; ++objIdx) {
        auto &obj = c.native.worldObjects[objIdx];
        if (!obj.active || isTransientDissipatingManaSprite(obj) ||
            (obj.category == cs::NativeWorldObjectKind::chest && obj.owner == 2))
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
        // Exact Chaos.exe 0x0051a8f0..0x0051a962 (Creature::TriggerTileWorldObject):
        // Passive world-object pickup (including chests via 0x00468470 -> 0x004681f0)
        // strictly checks the creature's own footprint cells (dist3 == 0).
        const bool origRules =
            c.native.wizards && c.native.wizards->economy.originalRules;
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
        if (isChestObj && !origRules) {
          if (dist3 != maxDist)
            continue;
        } else {
          if (maxDist > 0 || dist3 != 0)
            continue;
        }
        auto markConsumed = [&] {
          obj.active = false;
          if (obj.objectType == 19u && c.native.activeManaSpriteCount > 0u)
            --c.native.activeManaSpriteCount;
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
                if (origRulesLoop && aux) {
                  std::lock_guard<std::mutex> lock(auxRegistryMutex());
                  if (a.ai.slot >= aux->tilePickupAnchors.size())
                    aux->tilePickupAnchors.resize(a.ai.slot + 1u);
                  aux->tilePickupAnchors[a.ai.slot].pendingTrigger = true;
                }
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
              if (origRules) {
                // Exact Chaos.exe 0x00468428..0x00468466:
                // Chest OBJECT_50 stays active with emptied payload (+0x6a = -1 -> owner=2).
                // For Mana Sprite (19), 0x0046842d allocates a transient WorldObject at the
                // creature's cell and 0x004685dc plays 7-tick ANI_37 dissipation before despawn.
                const auto spawnPos = a.ai.position;
                unlinkActionObject(c, obj.position,
                                   obj.objectType ? obj.objectType : 62u);
                obj.magnitude = 0u;
                obj.owner = 2;
                if (c.native.wizards)
                  ++c.native.wizards->strategic.itemsCollected;
                count(5);
                if (payloadId == 19u && c.native.worldObjects.size() < 128u) {
                  // Opening a chest containing a Mana Sprite consumes the world-counted
                  // Mana Sprite (0x0046842d -> World::OnManaSpriteCollected decrements
                  // activeManaSpriteCount while spawning the 7-tick ANI_37 dissipation VFX).
                  if (c.native.activeManaSpriteCount > 0u)
                    --c.native.activeManaSpriteCount;
                  cs::NativeWorldObject dissipating{};
                  dissipating.active = true;
                  dissipating.category = cs::NativeWorldObjectKind::manaArtifact;
                  dissipating.objectType = 19u;
                  dissipating.position = spawnPos;
                  dissipating.owner = 2;
                  dissipating.health = 7u;
                  dissipating.maximumHealth = 7u;
                  addWorldObject(c, dissipating);
                }
                continue;
              }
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
            if (objType == 19u && origRules) {
              // Exact Chaos.exe 0x004685da..0x004685eb: wizard pickup of a ground
              // Mana Sprite (object 19) decrements activeManaSpriteCount immediately
              // and plays 7-tick [ANI_37] dissipation in-place before despawning.
              if (c.native.activeManaSpriteCount > 0u)
                --c.native.activeManaSpriteCount;
              if (c.native.wizards)
                ++c.native.wizards->strategic.itemsCollected;
              count(5);
              obj.owner = 2;
              obj.category = cs::NativeWorldObjectKind::manaArtifact;
              obj.objectType = 19u;
              obj.health = 7u;
              obj.maximumHealth = 7u;
            } else {
              markConsumed();
            }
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
  // Exact Chaos.exe 0x0046b8b9..0x0046b8ea -> 0x004f7540 (Map::TryRegenManaSprite):
  // Periodically regenerate a Mana Sprite (objectId=19) at a random respawn cell
  // using world PRNG (0x6e1ac8 = c.native.random) once ticks > manaSpriteRegenRate.
  // Runs in both Campaign and Multiplayer whenever MaxManaSprites > 0 and respawn cells exist.
  if (c.native.wizards && p->manaSpriteRegenRate > 0u &&
      p->maxManaSprites > 0u && !c.native.manaSpriteRespawnCells.empty()) {
    ++c.native.wizards->manaSpriteRegenTicks;
    if (c.native.wizards->manaSpriteRegenTicks > p->manaSpriteRegenRate) {
      bool shouldResetTimer = false;
      if (c.native.activeManaSpriteCount >= p->maxManaSprites) {
        // Exact 0x004f7553 -> 0x004f7659: at cap returns TRUE and resets timer.
        shouldResetTimer = true;
      } else if (c.native.worldObjects.size() < 128u) {
        const std::size_t nCells = c.native.manaSpriteRespawnCells.size();
        const std::size_t idx =
            std::size_t(m::nextRandom(c.native.random) & 0x7fffffffu) % nCells;
        const auto &cand = c.native.manaSpriteRespawnCells[idx];
        bool blocked = false;
        for (const auto &wo : c.native.worldObjects) {
          if (wo.active && wo.position == cand) {
            blocked = true;
            break;
          }
        }
        if (!blocked && !c.native.cells.empty()) {
          const auto dims = c.world.dimensions;
          if (cand.x >= 0 && cand.x < dims.x && cand.y >= 0 && cand.y < dims.y &&
              cand.z >= 0 && cand.z < dims.z) {
            const std::size_t cIdx =
                (std::size_t(cand.z) * std::size_t(dims.y) + std::size_t(cand.y)) *
                    std::size_t(dims.x) +
                std::size_t(cand.x);
            if (cIdx < c.native.cells.size()) {
              const unsigned k = c.native.cells[cIdx].kind;
              if (k != 0u && k < p->native.terrain.size() &&
                  p->native.terrain[k].classification_94 == 0x10) {
                blocked = true;
              }
            }
          }
        }
        if (!blocked) {
          const auto *spec = p->artifactCatalog.find(19u);
          cs::NativeWorldObject sprite;
          sprite.active = true;
          sprite.objectType = 19u;
          sprite.category = cs::NativeWorldObjectKind::manaArtifact;
          sprite.position = cand;
          sprite.magnitude =
              spec && spec->manaRestore > 0 ? unsigned(spec->manaRestore) : 30u;
          (void)addWorldObject(c, std::move(sprite));
          ++c.native.activeManaSpriteCount;
          shouldResetTimer = true;
        }
      }
      if (shouldResetTimer)
        c.native.wizards->manaSpriteRegenTicks = 0u;
      else
        c.native.wizards->manaSpriteRegenTicks = p->manaSpriteRegenRate + 1u;
    }
  }
}

void Combat::advancePreCreatureSystems() {
  ensureArtifactSlots();
  if (c.native.wizards) {
    // Exact Chaos.exe 0x0046ba24..0x0046bb79: Quick Battle GameTime expiry ends
    // the match and zeroes PlayerInfo[0..3].remainingLives for all players.
    auto &wsQb = *c.native.wizards;
    if (!wsQb.quickBattleRuntimes.empty() && !wsQb.quickBattleTimeExpired &&
        wsQb.quickBattleRemainingTicks > 0u) {
      --wsQb.quickBattleRemainingTicks;
      if (wsQb.quickBattleRemainingTicks == 0u) {
        wsQb.quickBattleTimeExpired = true;
        for (auto &rt : wsQb.quickBattleRuntimes) {
          rt.remainingLives = 0u;
          rt.respawnTimerTicks = 0u;
        }
      }
    }
    // Exact Chaos.exe 0x004724c0: advance Quick Battle 50-tick wizard respawn timers.
    auto &qb = c.native.wizards->quickBattleRuntimes;
    for (unsigned w = 0u; w < qb.size() && w < c.native.wizards->controllers.size(); ++w) {
      auto &rt = qb[w];
      if (rt.respawnTimerTicks == 0u || rt.remainingLives == 0u)
        continue;
      --rt.respawnTimerTicks;
      if (rt.respawnTimerTicks > 0u)
        continue;
      auto &ctrl = c.native.wizards->controllers[w];
      if (ctrl.actor >= c.world.creatures.size())
        continue;
      auto &wiz = c.world.creatures[ctrl.actor];
      if (wiz.ai.active && wiz.ai.health > 0u)
        continue;
      // Pick an unoccupied Place of Power if available, else wizard's original home cell
      // or nearest legal unoccupied tile (avoiding occupancy reservation conflicts when
      // summoned creatures occupy the PoP / home cell).
      cs::NativeCreatureGeometry geom(c, p->native);
      const auto dims = c.world.dimensions;
      auto footprintFree = [&](const m::Cell &pos) -> bool {
        if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 ||
            pos.z < 0 || pos.z >= dims.z)
          return false;
        const unsigned wSpan = std::max(1u, wiz.width);
        const unsigned hSpan = std::max(1u, wiz.height);
        for (unsigned dy = 0u; dy < wSpan; ++dy) {
          for (unsigned dx = 0u; dx < wSpan; ++dx) {
            for (unsigned dz = 0u; dz < hSpan && pos.z + int(dz) < dims.z; ++dz) {
              const int cx = ((pos.x + int(dx)) % dims.x + dims.x) % dims.x;
              const int cy = ((pos.y + int(dy)) % dims.y + dims.y) % dims.y;
              const int cz = pos.z + int(dz);
              const std::size_t idx =
                  (std::size_t(cz) * std::size_t(dims.y) + std::size_t(cy)) *
                      std::size_t(dims.x) +
                  std::size_t(cx);
              if (idx >= c.native.cells.size())
                return false;
              const auto &cell = c.native.cells[idx];
              if ((cell.flags & 3u) != 0u && cell.occupant != 0xffffu &&
                  cell.occupant != wiz.ai.slot + 1u)
                return false;
            }
          }
        }
        return true;
      };
      std::optional<m::Cell> chosenRespawn;
      const std::vector<m::Cell> *livePowerPoints = nullptr;
      if (c.native.wizards && !c.native.wizards->strategic.powerPoints.empty())
        livePowerPoints = &c.native.wizards->strategic.powerPoints;
      else if (p->mps && !p->mps->powerPoints.empty())
        livePowerPoints = &p->mps->powerPoints;
      if (livePowerPoints) {
        const std::size_t nPops = livePowerPoints->size();
        const std::size_t startIdx =
            std::size_t(m::nextRandom(c.native.wizards->random) & 0x7fffffffu) % nPops;
        for (std::size_t i = 0u; i < nPops; ++i) {
          const auto &pt = (*livePowerPoints)[(startIdx + i) % nPops];
          if (footprintFree(pt) && geom.legal(wiz, pt)) {
            chosenRespawn = pt;
            break;
          }
        }
      }
      if (!chosenRespawn && footprintFree(wiz.ai.home) && geom.legal(wiz, wiz.ai.home))
        chosenRespawn = wiz.ai.home;
      if (!chosenRespawn && dims.x > 0 && dims.y > 0 && dims.z > 0) {
        for (int rad = 1; rad <= 8 && !chosenRespawn; ++rad) {
          for (int dy = -rad; dy <= rad && !chosenRespawn; ++dy) {
            for (int dx = -rad; dx <= rad && !chosenRespawn; ++dx) {
              if (std::abs(dx) != rad && std::abs(dy) != rad)
                continue;
              const int cx = ((wiz.ai.home.x + dx) % dims.x + dims.x) % dims.x;
              const int cy = ((wiz.ai.home.y + dy) % dims.y + dims.y) % dims.y;
              for (int dz : {0, 1, -1, 2, -2}) {
                const int cz = wiz.ai.home.z + dz;
                if (cz < 0 || cz >= dims.z)
                  continue;
                const m::Cell cand{cx, cy, cz};
                if (footprintFree(cand) && geom.legal(wiz, cand)) {
                  chosenRespawn = cand;
                  break;
                }
              }
            }
          }
        }
      }
      if (!chosenRespawn) {
        // Every nearby stand is momentarily occupied; retry on the next tick.
        rt.respawnTimerTicks = 1u;
        continue;
      }
      const m::Cell respawnPos = *chosenRespawn;
      if (wiz.ai.active)
        geom.reserve(wiz, wiz.ai.position, false);
      resetCombatSlot(c, ctrl.actor, wiz.ai.maximumHealth);
      wiz.ai.active = true;
      wiz.ai.health = wiz.ai.maximumHealth;
      wiz.ai.corpseA = 0u;
      wiz.ai.corpseB = 0u;
      wiz.ai.action = 0u;
      wiz.ai.behavior = 1u;
      wiz.ai.pending = 0u;
      wiz.ai.motion = 0u;
      wiz.ai.flying = 0u;
      wiz.ai.incoming = 0u;
      wiz.ai.target = -1;
      wiz.ai.engaged = 0u;
      wiz.mode = 0u;
      wiz.form = 0u;
      wiz.block71c = 0u;
      wiz.block723 = 0u;
      wiz.block784 = 0u;
      wiz.blockDE3 = 0u;
      wiz.ai.position = respawnPos;
      wiz.destination = respawnPos;
      geom.snap(wiz, respawnPos);
      geom.reserve(wiz, respawnPos, true);
      if (ctrl.actor < c.bindings.size())
        c.bindings[ctrl.actor] = m::CommandBehaviorBinding::idle;
      if (ctrl.actor < c.native.animation.size())
        c.native.animation[ctrl.actor] = {};
      if (ctrl.actor < c.actions.callbacks.size())
        c.actions.callbacks[ctrl.actor] = {};
      if (ctrl.actor < c.actions.motion.size())
        c.actions.motion[ctrl.actor] = {};
      if (ctrl.actor < c.actions.segments.size())
        c.actions.segments[ctrl.actor] = {};
      if (ctrl.actor < c.native.wizards->admission.resource.size())
        c.native.wizards->admission.resource[ctrl.actor] = ctrl.maximumMana * 256u;
      if (ctrl.active) {
        ++c.native.wizards->retirements;
        ctrl.active.reset();
      }
      ctrl.pendingCast.reset();
      ctrl.executionComplete = false;
      if (ctrl.actor < c.execution.size()) {
        auto &ex = c.execution[ctrl.actor];
        ex.orders.clear();
        ex.orderCursor = 0u;
        ex.actionCallback = 15u;
        ex.commandMode = 0u;
        ex.absorptionTimer = 0u;
        ex.block722 = 0u;
        ex.block855 = 0u;
      }
      if (ctrl.actor < c.maintenance.size()) {
        auto &mt = c.maintenance[ctrl.actor];
        mt = {};
      }
      if (commands)
        commands->reset(wiz);
      // Re-admit respawned wizard into ownerSources mixed World roster.
      cs::updateNativeWorldPlannerSources(c);
    }
    auto &aa = c.native.wizards->activeArtifacts;
    for (auto it = aa.begin(); it != aa.end();) {
      for (auto &entry : it->second) {
        if (entry.second > 0u)
          --entry.second;
      }
      it->second.erase(
          std::remove_if(it->second.begin(), it->second.end(),
                         [](const std::pair<unsigned, unsigned> &e) { return e.second == 0u; }),
          it->second.end());
      if (it->second.empty())
        it = aa.erase(it);
      else
        ++it;
    }
  }
  for (unsigned slot = 0; slot < aux->actorArtifacts.size(); ++slot) {
    if (!c.native.wizards) {
      auto &effects = aux->actorArtifacts[slot];
      if (!effects.empty())
        game::tickActiveArtifactEffects(effects, 1u);
    }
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
    // Exact Chaos.exe Creature::Update MR recovery (0x0050a7d3..0x0050a808):
    // compares creature+0x84 against raw CreatureDef[species].MagicResist (+0x28),
    // without applying Lord/King rank MR boosters.
    unsigned maxMr = p->native.types[a.ai.type].magicResist;
    const bool origRules = c.native.wizards && c.native.wizards->economy.originalRules;
    if (!origRules && !m::isWizardKind(a.ai.kind) && isCombatCreature(a.ai.type) &&
        isVeterancyBattle(p->bytes) && c.backend.size() > xpOffset(c, 0)) {
      const unsigned rank =
          (p->strictPe32KingDeathSuccession && a.ai.slot < c.execution.size())
              ? c.execution[a.ai.slot].bonusMode124
              : pe32CreatureRank(c, *p, {a.ai.slot, c.generations.at(a.ai.slot)});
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

void Combat::advancePostCreatureSystems(bool skipActivePickups) {
  for (auto &mt : c.maintenance) {
    if (mt.status780 == 0u && mt.statusEffect == 50u)
      mt.statusEffect.reset();
  }
  advanceActiveArtifactTimers();
  advanceCreatureMrRecovery();
  advanceCreatureDrowning();
  // Advance pre-existing long-lived EAT_FOOD (0x26) / pickup animations before
  // short-lived creature projectiles (0x04/0x05), matching EffectManager slot order.
  if (!skipActivePickups)
    advanceActivePickups();
  advanceScythianBow();
  advanceCreatureProjectiles();
  const std::uint64_t nextIdBeforeObjects = [&]() {
    if (!aux)
      return std::uint64_t(0u);
    std::lock_guard<std::mutex> lock(auxRegistryMutex());
    return aux->nextPickupId;
  }();
  advanceWorldObjects();
  if (aux) {
    std::vector<ActiveArtifactPickup> snapshot;
    std::uint64_t nextId = 1u;
    bool touched = false;
    {
      std::lock_guard<std::mutex> lock(auxRegistryMutex());
      for (auto &pk : aux->activePickups) {
        if (pk.id >= nextIdBeforeObjects && pk.phaseTick == 0u) {
          pk.phaseTick = 1u;
          pk.totalTick = 1u;
          touched = true;
        }
      }
      if (touched) {
        snapshot = aux->activePickups;
        nextId = aux->nextPickupId;
      }
    }
    if (touched)
      savePickupsToBackend(c, snapshot, nextId);
  }
}

void Combat::advanceWorldSystems() {
  advancePreCreatureSystems();
  advancePostCreatureSystems();
}

} // namespace mnm::encounter::combat_detail
