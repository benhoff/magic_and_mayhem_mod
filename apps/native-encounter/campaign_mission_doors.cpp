#include "campaign_mission_internal.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include "../command-session/native_regional_graph.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace mnm::encounter {
using namespace mission_detail;

game::DoorActorProbe CampaignMissionSession::buildDoorActorProbe(unsigned actorSlot) const {
  game::DoorActorProbe probe;
  const auto &c = session_.continuation();
  if (actorSlot >= c.world.creatures.size()) {
    probe.alive = false;
    return probe;
  }
  const auto &a = c.world.creatures[actorSlot];
  probe.owner = a.ai.owner;
  probe.position = {a.ai.position.x, a.ai.position.y, a.ai.position.z};
  probe.alive = isLiving(a);
  probe.speciesId = static_cast<std::int32_t>(a.ai.type);
  probe.footprint2x2 = (a.ai.type < profile_.native.types.size() &&
                        profile_.native.types[a.ai.type].width > 1);
  for (const auto &b : actors_) {
    if (b.slot == actorSlot && !b.exited) {
      probe.actorName = b.name;
      probe.carriedObjects = b.artefacts;
      break;
    }
  }
  if (probe.actorName.empty())
    probe.actorName = "Unit_" + std::to_string(actorSlot);
  if (a.ai.owner == 0) {
    for (std::int32_t item : gainedItems_) {
      if (std::find(probe.carriedObjects.begin(), probe.carriedObjects.end(), item) ==
          probe.carriedObjects.end()) {
        probe.carriedObjects.push_back(item);
      }
    }
  }
  return probe;
}

std::vector<game::DoorActorProbe> CampaignMissionSession::buildDoorActorProbes() const {
  std::vector<game::DoorActorProbe> probes;
  const auto &c = session_.continuation();
  probes.reserve(c.world.creatures.size());
  for (unsigned slot = 0; slot < c.world.creatures.size(); ++slot) {
    const auto &a = c.world.creatures[slot];
    if (!isLiving(a))
      continue;
    probes.push_back(buildDoorActorProbe(slot));
  }
  return probes;
}

void CampaignMissionSession::applyDoorTerrainDeltas(
    const std::vector<game::DoorTerrainDelta> &deltas) {
  if (deltas.empty())
    return;
  bool appliedAny = false;
  session_.mutate([&](cs::Continuation &c) {
    const auto dims = c.world.dimensions;
    std::vector<cs::NativeTerrainEdit> edits;
    edits.reserve(deltas.size());
    for (const auto &delta : deltas) {
      const int x = delta.cell.x;
      const int y = delta.cell.y;
      const int z = delta.cell.z;
      if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
        continue;
      const std::size_t idx =
          (static_cast<std::size_t>(z) * static_cast<std::size_t>(dims.y) +
           static_cast<std::size_t>(y)) *
              static_cast<std::size_t>(dims.x) +
          static_cast<std::size_t>(x);
      if (idx >= c.native.cells.size())
        continue;
      const auto &cell = c.native.cells[idx];
      std::uint16_t targetKind = cell.kind;
      if (delta.tileKind > 0 &&
          static_cast<std::size_t>(delta.tileKind) < profile_.native.terrain.size()) {
        targetKind = static_cast<std::uint16_t>(delta.tileKind);
      } else if (delta.passable) {
        // Map-authored EVT doors (closedTileKind == 0) and synthetic doors alike
        // clear the occupied door tile to air (kind 0) when opened/destroyed (0x0056A32A).
        targetKind = 0u;
      }
      // Exact Chaos.exe 0x0056a466 (andw $0xfe7f): CREATION of a real tile (>0) clears
      // door/animated flags without setting the 0x4000 map-border void seal bit; only
      // synthetic zero-tile closed doors use 0x4000 to block passage.
      const std::uint16_t flagMask =
          delta.passable ? 0x4180u : (targetKind > 0u ? 0x0188u : 0x4000u);
      const std::uint16_t flagValue =
          delta.passable ? 0u : (targetKind > 0u ? 0u : 0x4000u);
      edits.push_back({{x, y, z}, targetKind, flagMask, flagValue});
    }
    if (!edits.empty()) {
      cs::editNativeTerrain(c, profile_.native, edits);
      appliedAny = true;
    }
  });
  if (appliedAny)
    ++stats_.terrainEditsExecuted;
}

void CampaignMissionSession::applyDoorStepResult(const game::DoorStepResult &step) {
  if (!step.terrainDeltas.empty())
    applyDoorTerrainDeltas(step.terrainDeltas);
  for (const auto &[actorName, keyId] : step.consumedKeys) {
    // Exact Chaos.exe 0x0050f9b2..0x0050f9c5: decrement multi-use key (+0x10 usesLeft)
    // and only remove key from inventory once usesLeft reaches 0 (Hand of Glory 0x10 = 3 uses).
    game::Pe32DoorInventorySlot slot{};
    slot.objectId = keyId;
    slot.active = true;
    auto it = keyUsesRemaining_.find(keyId);
    if (it == keyUsesRemaining_.end()) {
      slot.usesLeft = (keyId == game::kPe32DoorKeyMultiUseObjectId)
                          ? game::kPe32DoorKeyMultiUseCharges
                          : 1;
    } else {
      slot.usesLeft = it->second;
    }
    const bool depleted = game::pe32DoorConsumeKeyUse(slot);
    if (!depleted) {
      keyUsesRemaining_[keyId] = slot.usesLeft;
      continue;
    }
    keyUsesRemaining_.erase(keyId);
    gainedItems_.erase(keyId);
    if (auto *actor = findActorMutable(actorName)) {
      actor->artefacts.erase(
          std::remove(actor->artefacts.begin(), actor->artefacts.end(), keyId),
          actor->artefacts.end());
    }
  }
  for (const auto &ev : step.events) {
    doorEventHistory_.push_back(ev);
    if (ev.kind == game::DoorEventKind::opened ||
        ev.kind == game::DoorEventKind::closed ||
        ev.kind == game::DoorEventKind::destroyed ||
        ev.kind == game::DoorEventKind::sealed) {
      ++stats_.doorsTriggered;
    }
  }
}

std::size_t CampaignMissionSession::registerScriptDoors(
    const assets::ScenarioScript &script,
    const game::ScenarioAreaIndex &areas,
    std::uint32_t defaultDoorTypeId,
    bool doorsAndGatesOnly) {
  const auto dims = session_.continuation().world.dimensions;
  doors_.setMapDimensions(dims.x, dims.y);
  game::DoorGateSystem staged(config_.doorCatalog);
  const std::size_t found = staged.registerDoorsFromScript(
      script, areas, defaultDoorTypeId, doorsAndGatesOnly);
  if (found == 0u)
    return 0u;
  std::size_t registered = 0u;
  for (auto inst : staged.doors()) {
    const auto arenaMin = config_.coordTransform.toArena(inst.minCorner, dims.z);
    const auto arenaMax = config_.coordTransform.toArena(inst.maxCorner, dims.z);
    inst.id = 0;
    inst.minCorner = {std::min(arenaMin.x, arenaMax.x), std::min(arenaMin.y, arenaMax.y),
                      std::min(arenaMin.z, arenaMax.z)};
    inst.maxCorner = {std::max(arenaMin.x, arenaMax.x), std::max(arenaMin.y, arenaMax.y),
                      std::max(arenaMin.z, arenaMax.z)};
    if (inst.maxCorner.x - inst.minCorner.x >= game::DoorGateSystem::kMaxFootprintSpan)
      inst.maxCorner.x = inst.minCorner.x + game::DoorGateSystem::kMaxFootprintSpan - 1;
    if (inst.maxCorner.y - inst.minCorner.y >= game::DoorGateSystem::kMaxFootprintSpan)
      inst.maxCorner.y = inst.minCorner.y + game::DoorGateSystem::kMaxFootprintSpan - 1;
    if (!inst.locationName.empty() && doors_.findDoorByLocation(inst.locationName) != nullptr)
      continue;
    (void)doors_.addDoor(std::move(inst));
    ++registered;
  }
  return registered;
}

std::uint32_t CampaignMissionSession::addDoor(game::DoorInstance spec) {
  const std::uint32_t id = doors_.addDoor(std::move(spec));
  if (const auto *door = doors_.findDoor(id); door && door->blocksPassage()) {
    std::vector<game::DoorTerrainDelta> initialDeltas;
    for (const auto &cell : door->occupiedCells())
      initialDeltas.push_back({door->id, cell, false, door->closedTileKind});
    applyDoorTerrainDeltas(initialDeltas);
  }
  return id;
}

game::DoorInteractionResult CampaignMissionSession::interactDoor(std::uint32_t doorId,
                                                                 unsigned actorSlot) {
  const auto probe = buildDoorActorProbe(actorSlot);
  const auto allProbes = buildDoorActorProbes();
  game::DoorStepResult step;
  const auto res = doors_.tryToggle(doorId, probe, allProbes, &step);
  applyDoorStepResult(step);
  return res;
}

bool CampaignMissionSession::unlockDoorByScript(std::uint32_t doorId, bool alsoOpen) {
  game::DoorStepResult step;
  const bool ok = doors_.unlockByScript(doorId, alsoOpen, &step);
  if (ok)
    applyDoorStepResult(step);
  return ok;
}

bool CampaignMissionSession::sealDoorByScript(
    std::uint32_t doorId,
    std::optional<std::int32_t> createdTileKind) {
  game::DoorStepResult step;
  const bool ok = doors_.sealByScript(doorId, createdTileKind, &step);
  if (ok)
    applyDoorStepResult(step);
  return ok;
}

bool CampaignMissionSession::destroyDoor(std::uint32_t doorId) {
  game::DoorStepResult step;
  const bool ok = doors_.destroyDoor(doorId, &step);
  if (ok)
    applyDoorStepResult(step);
  return ok;
}

const game::DoorInstance *CampaignMissionSession::findDoorNear(cs::model::Cell arenaCell,
                                                               int maxChebyshevXY,
                                                               int maxDeltaZ) const {
  const game::Point pt{arenaCell.x, arenaCell.y, arenaCell.z};
  for (const auto &door : doors_.doors()) {
    if (door.state == game::DoorState::destroyed)
      continue;
    const int dxy = door.distanceXY(pt);
    const int dz = std::abs(arenaCell.z - door.minCorner.z);
    if (dxy <= maxChebyshevXY && dz <= maxDeltaZ + std::max(0, door.tileHeight))
      return &door;
  }
  return nullptr;
}

std::optional<cs::model::Cell>
CampaignMissionSession::resolveDoorInteractionStand(const game::DoorInstance &door,
                                                    cs::model::Cell fromCell) const {
  const auto &c = session_.continuation();
  if (c.world.creatures.empty())
    return std::nullopt;
  unsigned probeSlot = 0u;
  if (const auto *player = findActor(config_.playerName);
      player && player->slot < c.world.creatures.size()) {
    probeSlot = player->slot;
  }
  const auto &probe = c.world.creatures[probeSlot];
  const auto dims = c.world.dimensions;
  cs::NativeCreatureGeometry geom(const_cast<cs::Continuation &>(c), profile_.native);
  const int maxX = std::max(1, dims.x - int(probe.width));
  const int maxY = std::max(1, dims.y - int(probe.width));
  const bool allowAir = probe.ai.flying != 0;

  std::optional<cs::model::Cell> best;
  int bestScore = 1 << 30;
  for (int y = door.minCorner.y - 1; y <= door.maxCorner.y + 1; ++y) {
    for (int x = door.minCorner.x - 1; x <= door.maxCorner.x + 1; ++x) {
      if (x < 1 || x > maxX || y < 1 || y > maxY)
        continue;
      if (door.blocksPassage() && door.containsFootprintXY({x, y, door.minCorner.z}))
        continue;
      for (int dz : {0, 1, -1, 2, -2}) {
        const int z = door.minCorner.z + dz;
        if (z < 1 || z >= dims.z - 1)
          continue;
        const cs::model::Cell q{x, y, z};
        if (!geom.legal(probe, q) || (!allowAir && !geom.ground(probe, q)))
          continue;
        const int dist = std::abs(x - fromCell.x) + std::abs(y - fromCell.y) +
                         std::abs(z - fromCell.z) * 2;
        if (dist < bestScore) {
          bestScore = dist;
          best = q;
        }
        break;
      }
    }
  }
  if (best)
    return best;
  const cs::model::Cell center{(door.minCorner.x + door.maxCorner.x) / 2,
                               (door.minCorner.y + door.maxCorner.y) / 2,
                               door.minCorner.z};
  return findLegalStandNear(c, probe, center, allowAir);
}

bool CampaignMissionSession::actorHasDoorKey(unsigned actorSlot,
                                             std::int32_t keyObjectId) const {
  const auto probe = buildDoorActorProbe(actorSlot);
  return std::find(probe.carriedObjects.begin(), probe.carriedObjects.end(), keyObjectId) !=
         probe.carriedObjects.end();
}

} // namespace mnm::encounter
