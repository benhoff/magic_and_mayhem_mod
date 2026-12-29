#include "campaign_mission_internal.hpp"
#include "combat_internal.hpp"
#include "pe32_dual_owner_brain.hpp"
#include "spell_catalog.hpp"
#include "../../game/simulation/pe32_terrain_placement_intel.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace mnm::encounter {
using namespace mission_detail;
namespace {

const char *missionIngredientName(std::uint32_t ingredientId) {
  static constexpr const char *kNames[21] = {
      "Ginseng Root",     "Brimstone",       "Mandrake Root",   "Dragon Scale",
      "Phoenix Feather",  "Bat Wing",        "Eye of Newt",     "Unicorn Horn",
      "Basilisk Fang",    "Spider Silk",     "Vampire Blood",   "Wraith Ectoplasm",
      "Manticore Quill",  "Troll Hide",      "Elf Leaf",        "Faun Pipe",
      "Skeleton Bone",    "Meteorite Shard", "Lightning Stone", "Sacred Amber",
      "Chaos Crystal"};
  return ingredientId < 21u ? kNames[ingredientId] : "Ingredient";
}

} // namespace

cs::model::Cell MissionCoordinateTransform::toArena(const game::Point &p, int arenaDepth) const {
  const int maxZ = std::max(1, arenaDepth - 2);
  const int az = std::clamp(p.z, 1, maxZ);
  if (scriptWidth <= 0 || scriptHeight <= 0 || arenaWidth <= 4 || arenaHeight <= 4) {
    return {p.x, p.y, az};
  }
  const int usableW = std::max(1, arenaWidth - 5);
  const int usableH = std::max(1, arenaHeight - 5);
  const int sx = std::clamp(p.x, 0, scriptWidth - 1);
  const int sy = std::clamp(p.y, 0, scriptHeight - 1);
  const int ax = 2 + (sx * usableW) / std::max(1, scriptWidth - 1);
  const int ay = 2 + (sy * usableH) / std::max(1, scriptHeight - 1);
  return {ax, ay, az};
}

game::Point MissionCoordinateTransform::toScript(const cs::model::Cell &c) const {
  if (scriptWidth <= 0 || scriptHeight <= 0 || arenaWidth <= 4 || arenaHeight <= 4) {
    return {c.x, c.y, c.z};
  }
  const int usableW = std::max(1, arenaWidth - 5);
  const int usableH = std::max(1, arenaHeight - 5);
  const int ax = std::clamp(c.x - 2, 0, usableW);
  const int ay = std::clamp(c.y - 2, 0, usableH);
  const int sx = (ax * std::max(1, scriptWidth - 1)) / usableW;
  const int sy = (ay * std::max(1, scriptHeight - 1)) / usableH;
  return {sx, sy, c.z};
}

int CampaignMissionSession::ensureArmyOwner(std::string_view armyName) {
  const std::string key = asciiLower(trim(armyName));
  if (key.empty())
    return 0;
  if (const auto it = armyOwners_.find(key); it != armyOwners_.end())
    return it->second;
  // Allocate next unused owner slot 0..7.
  bool used[8] = {};
  for (const auto &[k, v] : armyOwners_) {
    (void)k;
    if (v >= 0 && v < 8) used[v] = true;
  }
  for (int owner = 0; owner < 8; ++owner) {
    if (!used[owner]) {
      armyOwners_[key] = owner;
      if (const auto it = config_.pe32ArmyMarkerColors.find(key);
          it != config_.pe32ArmyMarkerColors.end()) {
        ownerMarkerColors_[static_cast<std::size_t>(owner)] = it->second;
        hasOwnerMarkerColors_ = true;
      }
      return owner;
    }
  }
  // Fallback to owner 7 if more than 8 army names appear.
  armyOwners_[key] = 7;
  return 7;
}

int CampaignMissionSession::ownerForArmy(std::string_view armyName) const {
  const std::string key = asciiLower(trim(armyName));
  const auto it = armyOwners_.find(key);
  return it != armyOwners_.end() ? it->second : -1;
}

int CampaignMissionSession::pe32OwnerForNativeOwner(int nativeOwner) const {
  if (!config_.pe32ArmyIndices.empty()) {
    for (const auto &[armyKey, ownerVal] : armyOwners_) {
      if (ownerVal == nativeOwner) {
        if (const auto it = config_.pe32ArmyIndices.find(armyKey);
            it != config_.pe32ArmyIndices.end()) {
          return it->second;
        }
      }
    }
  }
  return nativeOwner;
}

bool CampaignMissionSession::isActorScriptControlled(std::string_view actorName) const {
  return runner_.hasPendingCommandForCharacter(actorName);
}

const MissionActorBinding *CampaignMissionSession::findActor(std::string_view name) const {
  for (const auto &a : actors_) {
    if (eqIgnoreCase(a.name, name))
      return &a;
  }
  return nullptr;
}

MissionActorBinding *CampaignMissionSession::findActorMutable(std::string_view name) {
  for (auto &a : actors_) {
    if (eqIgnoreCase(a.name, name))
      return &a;
  }
  return nullptr;
}

std::optional<cs::model::Cell> CampaignMissionSession::findLegalStandNear(
    const cs::Continuation &c,
    const cs::model::AutonomousCreature &probe,
    cs::model::Cell target,
    bool allowAir) const {
  cs::NativeCreatureGeometry geom(const_cast<cs::Continuation &>(c), profile_.native);
  const auto dims = c.world.dimensions;
  const int maxX = std::max(0, dims.x - int(probe.width));
  const int maxY = std::max(0, dims.y - int(probe.width));
  const int cx = std::clamp(target.x, 0, maxX);
  const int cy = std::clamp(target.y, 0, maxY);
  const int cz = std::clamp(target.z, 1, std::max(1, dims.z - 2));

  auto tryCell = [&](int x, int y, bool allowFarZ) -> std::optional<cs::model::Cell> {
    if (x < 0 || x > maxX || y < 0 || y > maxY)
      return std::nullopt;
    // Try preferred Z first, then nearby ground layers (|dz| <= 3).
    for (int dz : {0, 1, -1, 2, -2, 3, -3}) {
      const int z = cz + dz;
      if (z < 1 || z >= dims.z - 1)
        continue;
      const cs::model::Cell q{x, y, z};
      if (geom.legal(probe, q) && (allowAir || geom.ground(probe, q)))
        return q;
    }
    if (allowFarZ) {
      for (int z = dims.z - 2; z >= 1; --z) {
        const cs::model::Cell q{x, y, z};
        if (geom.legal(probe, q) && (allowAir || geom.ground(probe, q)))
          return q;
      }
    }
    return std::nullopt;
  };

  // Exact Chaos.exe 0x004F5230 Map::FindNearestValidPlacement (used by both MPS
  // creature spawn 0x004f04db and EVT deployment): concentric rings r=0..5 with
  // local R250 seeded by linear cell index, dz in 0..3, flying/aquatic waterline
  // bypass, and downward gravity drop.
  {
    const std::uint32_t seedCell = std::uint32_t(
        (std::clamp(target.z, 0, std::max(0, dims.z - 1)) * dims.y +
         std::clamp(target.y, 0, std::max(0, dims.y - 1))) *
            dims.x +
        std::clamp(target.x, 0, std::max(0, dims.x - 1)));
    auto localRng = cs::model::seedRandom(seedCell);
    game::Pe32NearestPlacementInput pin{};
    pin.anchor = {target.x, target.y, target.z};
    pin.speciesId = int(probe.ai.type);
    pin.canFly = allowAir || probe.ai.flying != 0u;
    pin.movementKind = int(probe.movementKind);
    pin.waterLevel = int(profile_.waterLevel);
    pin.mapWidthTiles = dims.x;
    pin.mapHeightTiles = dims.y;
    pin.mapDepthTiles = dims.z;
    pin.wrapToroidal = profile_.navigationSeal.empty();
    auto mh = geom.movement();
    const reconstruction::CreatureAcceptanceState probeState{
        int(probe.ai.slot + 1u),
        int(probe.ai.type),
        int(probe.flag104),
        int(probe.ai.behavior),
        std::uint8_t(probe.block723),
        int(probe.width),
        int(probe.height),
        int(probe.movementKind)};
    const auto params = reconstruction::creature_movement_parameters(probeState);
    const auto placed = game::pe32FindNearestValidPlacement(
        pin,
        [&]() { return cs::model::nextRandom(localRng); },
        [&](game::Pe32IntVec3 q) {
          return mh.check(reconstruction::MovementCheck::check_46b0, {q.x, q.y, q.z}, params);
        },
        [&](game::Pe32IntVec3 q) {
          return mh.check(reconstruction::MovementCheck::check_41a0, {q.x, q.y, q.z}, params);
        },
        [&](game::Pe32IntVec3 q) { return geom.ground(probe, {q.x, q.y, q.z}); },
        [&](game::Pe32IntVec3 q) { return geom.cell(probe, {q.x, q.y, q.z}); },
        [&](game::Pe32IntVec3 from, game::Pe32IntVec3 to) {
          return geom.line(probe, {from.x, from.y, from.z}, {to.x, to.y, to.z});
        });
    if (placed.found)
      return cs::model::Cell{placed.cell.x, placed.cell.y, placed.cell.z};
  }

  // Wide fallback (r=0..16) when 0x004F5230's r=0..5 neighborhood has no valid stand.
  const int maxRadius = std::min(16, std::max(dims.x, dims.y));
  for (bool allowFarZ : {false, true}) {
    if (auto exact = tryCell(cx, cy, allowFarZ))
      return exact;
    for (int r = 1; r <= maxRadius; ++r) {
      const int cardinals[4][2] = {{r, 0}, {0, r}, {-r, 0}, {0, -r}};
      for (const auto &o : cardinals) {
        if (auto found = tryCell(cx + o[0], cy + o[1], allowFarZ))
          return found;
      }
      for (int dy = -r; dy <= r; ++dy) {
        for (int dx = -r; dx <= r; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != r)
            continue;
          if (dx == 0 || dy == 0)
            continue;
          if (auto found = tryCell(cx + dx, cy + dy, allowFarZ))
            return found;
        }
      }
    }
  }
  return std::nullopt;
}

game::ScenarioWorldView CampaignMissionSession::buildWorldView() const {
  game::ScenarioWorldView view;
  const auto &c = session_.continuation();
  view.completedRegions = config_.completedRegions;
  view.observedInterfaceCommands = observedInterfaceCommands_;
  view.observedTutorialCommands = observedTutorialCommands_;
  view.selectedTutorialSpell = selectedTutorialSpell_;
  view.selectedCreatureType = selectedCreatureType_;
  view.gainedItems = gainedItems_;
  view.usedArtefacts = usedArtefacts_;
  view.pickedUpArtefacts = pickedUpArtefacts_;

  // Player alignment from slot 0 spellbook if present.
  if (c.native.wizards && !c.native.wizards->controllers.empty()) {
    const int bal = c.native.wizards->controllers[0].spellbook.alignmentBalance;
    if (bal > 0) view.playerAlignment = "LAW";
    else if (bal < 0) view.playerAlignment = "CHAOS";
    else view.playerAlignment = "NEUTRAL";
  } else {
    view.playerAlignment = "NEUTRAL";
  }

  for (const auto &b : actors_) {
    game::ScenarioActorState st;
    st.name = b.name;
    st.army = b.army;
    st.speciesId = b.speciesId;
    st.isWizard = b.isWizard;
    st.weight = (b.speciesId >= 0 &&
                 static_cast<std::size_t>(b.speciesId) < profile_.native.types.size() &&
                 profile_.native.types[static_cast<std::size_t>(b.speciesId)].width > 1)
                    ? 4
                    : 1;
    st.artefacts = b.artefacts;
    st.discovered = b.discovered;
    st.selected = (!selectedActorLower_.empty() && asciiLower(b.name) == selectedActorLower_);

    if (b.exited) {
      st.status = game::ScenarioCharacterStatus::exitedFromBattle;
      st.position = b.lastScriptPosition;
      st.health = 0;
      st.maxHealth = 100;
    } else if (b.slot < c.world.creatures.size() &&
               (b.slot >= c.generations.size() || c.generations[b.slot] == b.generation)) {
      const auto &a = c.world.creatures[b.slot];
      st.position = (a.ai.position == b.lastArenaPosition)
                        ? b.lastScriptPosition
                        : config_.coordTransform.toScript(a.ai.position);
      st.health = static_cast<std::int32_t>(a.ai.health);
      st.maxHealth = static_cast<std::int32_t>(std::max(1u, a.ai.maximumHealth));
      // Exact Chaos.exe 0x0051ecce..0x0051ecd3 (Creature::ChangeOwner): Subversion
      // clears creature+0x68 (scriptCharacter = 0), detaching the creature from its
      // EVT character handle so ScenarioRunner sees DEAD_IN_BATTLE immediately.
      if (!b.isWizard && a.ai.owner != b.owner)
        b.subverted = true;
      st.status = (isLiving(a) && !b.subverted)
                      ? game::ScenarioCharacterStatus::aliveInBattle
                      : game::ScenarioCharacterStatus::deadInBattle;
      // Exact Chaos.exe 0x0056bea0 (CheckArmyHasArtefact): project live inventory items
      // of any living actor (including allied/rival wizards like Percival on Celtic R6)
      // into ScenarioActorState::artefacts so PossessingArmy + DependentArtefact matches.
      if (isLiving(a)) {
        for (const auto &inv : a.inventory) {
          if (inv.available && inv.count > 0u && inv.kind > 0u) {
            const auto id = static_cast<std::int32_t>(inv.kind);
            if (std::find(st.artefacts.begin(), st.artefacts.end(), id) == st.artefacts.end())
              st.artefacts.push_back(id);
          }
        }
      }
      if (b.isWizard && c.native.wizards) {
        if (b.slot < c.native.wizards->admission.resource.size())
          st.mana = static_cast<std::int32_t>(c.native.wizards->admission.resource[b.slot] / 256u);
        for (const auto &ctrl : c.native.wizards->controllers) {
          if (ctrl.actor == b.slot) {
            st.maxMana = static_cast<std::int32_t>(std::max(1u, ctrl.maximumMana));
            break;
          }
        }
      }
      // Project visibility into visibleTargets and discovered flag.
      if (isLiving(a)) {
        if (a.ai.visible[0] != 0)
          st.discovered = true;
        for (const auto &[armyKey, ownerIdx] : armyOwners_) {
          if (ownerIdx >= 0 && ownerIdx < 8 && a.ai.visible[static_cast<std::size_t>(ownerIdx)] != 0) {
            view.visibleTargets.insert(armyKey + ":" + asciiLower(b.name));
          }
        }
      }
    } else {
      st.status = game::ScenarioCharacterStatus::deadInBattle;
      st.position = b.lastScriptPosition;
      st.health = 0;
    }

    view.actors.push_back(std::move(st));
  }

  // Mirror Chaos.exe 0x005606f0 PostLoadInit roster: script roster characters not yet
  // spawned in battle exist with status ALIVE_IN_CAMPAIGN (3) — or DEAD_IN_CAMPAIGN (5)
  // if permanently killed in an earlier campaign mission (e.g. Lucan in Carbonek,
  // uncured Ariadne in Carleon, Twigkindle in Celtic) — so DependentCharacterStatus
  // = ALIVE_IN_CAMPAIGN / DEAD_IN_CAMPAIGN and deployment dead-guards evaluate faithfully.
  std::set<std::string> deadCampaignLower;
  for (const auto &name : config_.deadCampaignCharacters) {
    const std::string low = asciiLower(trim(name));
    if (!low.empty())
      deadCampaignLower.insert(low);
  }
  std::set<std::string> boundNamesLower;
  for (const auto &b : actors_)
    boundNamesLower.insert(asciiLower(trim(b.name)));
  for (const auto &entry : runner_.scriptRoster()) {
    const std::string low = asciiLower(trim(entry.name));
    if (low.empty() || boundNamesLower.count(low) != 0u)
      continue;
    game::ScenarioActorState st;
    st.name = entry.name;
    st.status = deadCampaignLower.count(low) != 0u
                    ? game::ScenarioCharacterStatus::deadInCampaign
                    : game::ScenarioCharacterStatus::aliveInCampaign;
    boundNamesLower.insert(low);
    view.actors.push_back(std::move(st));
  }
  for (const auto &deadLow : deadCampaignLower) {
    if (boundNamesLower.count(deadLow) != 0u)
      continue;
    game::ScenarioActorState st;
    st.name = deadLow;
    st.status = game::ScenarioCharacterStatus::deadInCampaign;
    boundNamesLower.insert(deadLow);
    view.actors.push_back(std::move(st));
  }

  // Project unbound creatures (player/AI summons and MPS wandering creatures)
  // so spatial EVT triggers (TriggerTarget = CREATURE_TYPE + TriggerArmy + TriggerLocation,
  // e.g. CelticScript1 EVENT_18 Bridge Collapse, EVENT_39 Tutorial PoP, EVENT_52, and
  // DeathActivate = True triggers) match summoned/wandering creatures just like Chaos.exe.
  std::set<unsigned> boundSlots;
  for (const auto &b : actors_) {
    if (!b.exited)
      boundSlots.insert(b.slot);
  }
  auto armyNameForOwner = [&](int owner) -> std::string {
    for (const auto &name : runner_.diplomacy().armyNames()) {
      if (ownerForArmy(name) == owner)
        return name;
    }
    for (const auto &[k, v] : armyOwners_) {
      if (v == owner)
        return k;
    }
    return owner == 0 ? (config_.playerArmy.empty() ? std::string("Player") : config_.playerArmy)
                      : std::string{};
  };
  for (unsigned slot = 0u; slot < c.world.creatures.size(); ++slot) {
    if (boundSlots.count(slot) != 0u)
      continue;
    const auto &a = c.world.creatures[slot];
    const bool living = isLiving(a);
    const bool diedInBattle =
        !living && a.ai.health == 0u &&
        (a.ai.position.x != 0 || a.ai.position.y != 0 || a.ai.position.z != 0) &&
        (a.ai.type != 0u || (slot < c.generations.size() && c.generations[slot] > 1u));
    if (!living && !diedInBattle)
      continue;
    game::ScenarioActorState st;
    st.name = "__slot_" + std::to_string(slot);
    st.army = armyNameForOwner(a.ai.owner);
    st.speciesId = static_cast<std::int32_t>(a.ai.type);
    st.isWizard = cs::model::isWizardKind(a.ai.kind);
    st.weight = (a.width > 1u) ? 4 : 1;
    st.position = config_.coordTransform.toScript(a.ai.position);
    st.health = static_cast<std::int32_t>(a.ai.health);
    st.maxHealth = static_cast<std::int32_t>(std::max(1u, a.ai.maximumHealth));
    st.status = living ? game::ScenarioCharacterStatus::aliveInBattle
                       : game::ScenarioCharacterStatus::deadInBattle;
    st.discovered = (a.ai.visible[0] != 0);
    view.actors.push_back(std::move(st));
  }

  // Project active world objects and collectible map items as ground artefacts.
  for (const auto &obj : c.native.worldObjects) {
    if (obj.active) {
      view.groundArtefacts.emplace_back(static_cast<std::int32_t>(obj.objectType),
                                        config_.coordTransform.toScript(obj.position));
    }
  }
  if (c.native.wizards) {
    for (const auto &item : c.native.wizards->strategic.items) {
      if (item.active && item.kind == cs::NativeMapItemKind::ingredient) {
        // Ingredient IDs 0..20 correspond to artefact IDs 97..117 in scripts.
        view.groundArtefacts.emplace_back(static_cast<std::int32_t>(97u + item.itemId),
                                          config_.coordTransform.toScript(item.position));
      }
    }
  }

  // Exact Chaos.exe 0x0056094c..0x00560b30 ChangedLocation detection:
  // report any snapshotted area whose live tile kind differs from its baseline tile ID.
  for (const auto &snap : changedLocationSnapshots_) {
    for (const auto &[idx, initialKind] : snap.baselineTiles) {
      if (idx < c.native.cells.size() && c.native.cells[idx].kind != initialKind) {
        view.changedLocations.insert(snap.locationName);
        break;
      }
    }
  }

  return view;
}

bool CampaignMissionSession::pausedForDialogue() const {
  return config_.pauseSimulationOnDialogue && runner_.pendingDialogueEventId().has_value();
}

std::optional<MissionDialogueRecord> CampaignMissionSession::pendingDialogue() const {
  const auto id = runner_.pendingDialogueEventId();
  if (!id)
    return std::nullopt;
  for (auto it = dialogues_.rbegin(); it != dialogues_.rend(); ++it) {
    if (it->eventId == *id && !it->acknowledged)
      return *it;
  }
  return std::nullopt;
}

bool CampaignMissionSession::acknowledgeDialogue(std::uint32_t eventId) {
  if (!runner_.acknowledgeDialogue(eventId))
    return false;
  for (auto it = dialogues_.rbegin(); it != dialogues_.rend(); ++it) {
    if (it->eventId == eventId && !it->acknowledged) {
      it->acknowledged = true;
      dispatchHermesDeparture(it->action);
      break;
    }
  }
  return true;
}

game::ScenarioDialogueChainResult CampaignMissionSession::acknowledgeDialogueAndChain(
    std::uint32_t eventId, bool skipDialogueChain) {
  game::ScenarioDialogueChainResult out{};
  if (!acknowledgeDialogue(eventId))
    return out;
  const auto worldView = buildWorldView();
  out = runner_.processDialogueChain(worldView, skipDialogueChain);
  // Exact 0x0056816e -> 0x00568290: skipped chained dialogues still trigger Hermes departure.
  for (std::uint32_t skippedId : out.skippedEventIds) {
    for (const auto &ev : runner_.script().events) {
      if (ev.id == skippedId && ev.type == assets::ScenarioEventType::dialogue) {
        game::ScenarioDialogueAction skippedDlg;
        skippedDlg.speakingCharacter = ev.dialogue.speakingCharacter.value_or(std::string{});
        skippedDlg.hermesWait = ev.dialogue.hermesWait.value_or(false);
        dispatchHermesDeparture(skippedDlg);
        break;
      }
    }
  }
  if (!out.chainedActions.empty()) {
    session_.batchMutate([&]() {
      for (const auto &act : out.chainedActions)
        applyAction(act);
    });
    syncItemsAndPortals();
    updateMissionOutcome();
  }
  return out;
}

bool CampaignMissionSession::isInterfaceCommandRestricted(
    std::string_view commandName,
    std::optional<std::int32_t> spellId,
    std::optional<std::int32_t> creatureType) const {
  return runner_.isInterfaceCommandRestricted(commandName, spellId, creatureType);
}

void CampaignMissionSession::command(const game::CreatureIntent &intent) {
  session_.command(intent);
}

bool CampaignMissionSession::spawnDeadCasterEt30Cast(
    unsigned spellId, unsigned srcSlot, unsigned tgtSlot,
    cs::model::Cell srcCell, cs::model::Cell dstCell) {
  bool spawned = false;
  session_.mutateWithCommands(
      [&](cs::Continuation &mut, cs::model::OwnedCreatureCommands &commands) {
        if (!mut.native.wizards || srcSlot >= mut.world.creatures.size() ||
            tgtSlot >= mut.world.creatures.size()) {
          return;
        }
        auto &ws = *mut.native.wizards;
        unsigned freeSlot = UINT32_MAX;
        for (unsigned j = 0u; j < ws.effects.size(); ++j) {
          if (!ws.effects[j].active) {
            freeSlot = j;
            break;
          }
        }
        if (freeSlot == UINT32_MAX)
          return;
        mnm::reconstruction::casting::CastEffectDescriptor desc{};
        desc[0] = unsigned(std::max(0, srcCell.x * 32 + 16));
        desc[1] = unsigned(std::max(0, srcCell.y * 32 + 16));
        desc[2] = unsigned(std::max(0, srcCell.z * 16 + 8));
        desc[3] = unsigned(std::max(0, dstCell.x * 32 + 16));
        desc[4] = unsigned(std::max(0, dstCell.y * 32 + 16));
        desc[5] = unsigned(std::max(0, dstCell.z * 16 + 8));
        desc[6] = srcSlot;
        desc[7] = tgtSlot;
        desc[8] = spellId;
        desc[9] = 0u;
        desc[10] = 1u;
        createExtendedSpellEffect(mut, profile_, commands, {}, freeSlot, 30u,
                                  desc);
        spawned = true;
      });
  return spawned;
}

bool CampaignMissionSession::activateInventoryArtifact(unsigned actorSlot, unsigned invIndex) {
  std::optional<std::int32_t> activatedType;
  std::string armyName;
  {
    const auto &c = session_.continuation();
    if (actorSlot < c.world.creatures.size()) {
      const auto &a = c.world.creatures[actorSlot];
      if (invIndex < a.inventory.size() && a.inventory[invIndex].available &&
          a.inventory[invIndex].count > 0u) {
        activatedType = static_cast<std::int32_t>(a.inventory[invIndex].kind);
      }
      for (const auto &name : runner_.diplomacy().armyNames()) {
        if (ownerForArmy(name) == a.ai.owner) {
          armyName = name;
          break;
        }
      }
      if (armyName.empty() && a.ai.owner == 0)
        armyName = config_.playerArmy;
    }
  }
  const bool ok = encounter::activateInventoryArtifact(session_, profile_, actorSlot, invIndex);
  if (ok && activatedType && *activatedType > 0) {
    usedArtefacts_.insert(*activatedType);
    // Exact Chaos.exe 0x00468bd9 -> 0x00564e90(class=7 ArtefactUsed):
    const auto actions = runner_.handleArtefactEvent(
        game::simulation::Pe32EvtTriggerClass::ArtefactUsed,
        *activatedType, armyName, buildWorldView());
    if (!actions.empty()) {
      session_.batchMutate([&]() {
        for (const auto &act : actions)
          applyAction(act);
      });
      updateMissionOutcome();
    }
  }
  return ok;
}

bool CampaignMissionSession::giveInventoryItem(unsigned actorSlot, unsigned objectId,
                                               bool notifyUi) {
  return encounter::giveInventoryItem(session_, profile_, actorSlot, objectId, notifyUi);
}

bool CampaignMissionSession::dropInventoryArtifact(unsigned actorSlot, unsigned invIndex) {
  if (outcome_ != MissionOutcome::inProgress || pausedForDialogue())
    return false;
  std::optional<std::int32_t> droppedType;
  bool dropped = false;
  session_.mutate([&](cs::Continuation &cont) {
    if (actorSlot >= cont.world.creatures.size())
      return;
    auto &ga = cont.world.creatures[actorSlot];
    if (!ga.ai.active || !ga.ai.health || invIndex >= ga.inventory.size())
      return;
    auto &slot = ga.inventory[invIndex];
    if (!slot.available || slot.count == 0u)
      return;
    const unsigned artId = slot.kind;
    droppedType = static_cast<std::int32_t>(artId);
    const auto origin = ga.ai.position;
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
      if (!dropPos || *dropPos == origin) {
        // Avoid dropping directly under the actor's own feet (dxy == 0 triggers immediate
        // passive re-pickup on the next tick in advanceWorldObjects).
        static constexpr int kDx[8] = {1, -1, 0, 0, 1, -1, 1, -1};
        static constexpr int kDy[8] = {0, 0, 1, -1, 1, 1, -1, -1};
        const auto dims = cont.world.dimensions;
        for (int dir = 0; dir < 8; ++dir) {
          const int nx = origin.x + kDx[dir];
          const int ny = origin.y + kDy[dir];
          if (nx < 0 || ny < 0 || nx >= dims.x || ny >= dims.y)
            continue;
          const cs::model::Cell cand{nx, ny, origin.z};
          if (auto adj = encounter::findArtifactDropCell(cont, profile_, cand);
              adj && !(*adj == origin)) {
            dropPos = *adj;
            break;
          }
        }
        if (!dropPos)
          dropPos = origin;
      }
    }
    --slot.count;
    if (slot.count == 0u) {
      slot = {};
      if (ga.inventoryCount > 0u)
        --ga.inventoryCount;
    }
    cs::NativeWorldObject obj;
    obj.active = true;
    obj.objectType = artId;
    obj.category = cs::NativeWorldObjectKind::manaArtifact;
    obj.position = *dropPos;
    obj.owner = -1;
    const auto spawned = encounter::spawnWorldObjectOrTriggerPedestal(
        cont, profile_, std::move(obj), /*checkPedestalFlag=*/onPedestal,
        /*charges=*/1u);
    if (spawned.spawned)
      knownActiveWorldObjects_.insert(spawned.objectId);
    dropped = true;
  });
  if (dropped && droppedType) {
    for (auto &actor : actors_) {
      if (actor.slot == actorSlot) {
        const auto it = std::find(actor.artefacts.begin(), actor.artefacts.end(), *droppedType);
        if (it != actor.artefacts.end())
          actor.artefacts.erase(it);
        break;
      }
    }
  }
  return dropped;
}

bool CampaignMissionSession::movePlayerGroup(std::vector<game::Handle> group, game::Point anchor,
                                             Formation formation, bool queued, bool patrol) {
  if (outcome_ != MissionOutcome::inProgress || pausedForDialogue())
    return false;
  return moveGroup(session_, runtime_, profile_.native, std::move(group), anchor, formation, queued,
                   patrol, true);
}

bool CampaignMissionSession::targetPlayerGroup(const std::vector<game::Handle> &group,
                                               game::Handle target, bool queued, bool guard) {
  if (outcome_ != MissionOutcome::inProgress || pausedForDialogue())
    return false;
  return targetGroup(session_, runtime_, group, target, queued, guard, true);
}

bool CampaignMissionSession::stopPlayerGroup(const std::vector<game::Handle> &group) {
  if (group.empty() || outcome_ != MissionOutcome::inProgress || pausedForDialogue())
    return false;
  const auto &c = session_.continuation();
  const auto &slots = session_.slots();
  for (auto h : group) {
    if (h.slot >= slots.size() || !slots[h.slot].entity ||
        slots[h.slot].generation != h.generation ||
        slots[h.slot].entity->family != game::Family::creature ||
        h.slot >= c.world.creatures.size())
      return false;
    const auto &a = c.world.creatures[h.slot].ai;
    if (!a.active || !a.health || a.owner != 0)
      return false;
  }
  auto candidate = cs::LiveSession::fromState(session_.exportState(), runtime_);
  for (auto h : group)
    candidate.command({h, game::CreatureOrderKind::clear, {}, {}});
  session_ = std::move(candidate);
  return true;
}

void CampaignMissionSession::reseedSimulationRandom(std::uint32_t seed) {
  session_.mutate([seed](cs::Continuation &c) {
    const auto seeded = cs::model::seedRandom(seed);
    c.native.random = seeded;
    if (c.native.wizards)
      c.native.wizards->random = seeded;
    if (c.native.ownerPlanner)
      c.native.ownerPlanner->random = seeded;
    if (c.native.ownerSources) {
      c.native.ownerSources->storage.sources.random = seeded;
      for (auto &row : c.native.ownerSources->planners) {
        if (row.planner)
          row.planner->random = seeded;
      }
      if (c.native.ownerSources->search)
        c.native.ownerSources->search->scratch.random = seeded;
    }
  });
}

void CampaignMissionSession::normalizeAnimationsForPe32Save() {
  const auto &nativeProfile = profile_.native;
  session_.mutate([&nativeProfile](cs::Continuation &c) {
    auto normalizeChannel = [&](cs::NativeAnimationChannel &ch) -> bool {
      if (!ch.bound || !ch.state.forward.active ||
          ch.asset >= nativeProfile.animation.size())
        return false;
      const auto &ani = nativeProfile.animation[ch.asset];
      const unsigned seq = ch.sequence;
      if (seq + 1u >= ani.starts.size())
        return false;
      const unsigned first = ani.starts[seq];
      const unsigned last = ani.starts[seq + 1u];
      if (first >= last || last > ani.records.size() ||
          ani.records[last - 1u].opcode != 6u)
        return false;
      std::vector<assets::AnimationRecord> recs(
          ani.records.begin() + first, ani.records.begin() + last);
      const std::size_t frameIndex = ch.state.forward.pc;
      const bool rev = ch.state.reverse;
      mnm::reconstruction::NoCdAnimationController player(recs);
      player.start(false);
      auto st = player.state();
      st.forward.breakFlag = 0u;
      if (frameIndex < recs.size()) {
        st.forward.active = true;
        st.forward.elapsed = 0u;
        st.forward.delay = 0u;
        st.forward.repeats = 0u;
        std::optional<std::size_t> disp;
        if (recs[0].opcode == 0u && recs[0].argument >= 0)
          disp = 0u;
        for (std::size_t k = 0u; k < frameIndex; ++k) {
          if (recs[k].opcode == 0u && recs[k].argument >= 0) {
            disp = k;
          } else if (recs[k].opcode == 1u) {
            st.forward.delay = static_cast<std::uint32_t>(
                std::max(0, recs[k].argument));
          } else if (recs[k].opcode == 2u) {
            st.forward.repeats = static_cast<std::uint32_t>(
                std::max(0, recs[k].argument));
          }
        }
        if (!disp) {
          for (std::size_t k = frameIndex; k < recs.size(); ++k) {
            if (recs[k].opcode == 0u && recs[k].argument >= 0) {
              disp = k;
              break;
            }
          }
        }
        st.forward.pc = frameIndex;
        st.forward.displayedRecord = disp;
      }
      if (rev) {
        const auto savedPc = st.forward.pc;
        const auto savedDisp = st.forward.displayedRecord;
        mnm::reconstruction::NoCdAnimationController scanner(recs);
        auto scanSt = st;
        scanSt.reverse = false;
        scanSt.reverseCursor = 0u;
        scanSt.reverseLength = 0u;
        scanner.restore(scanSt);
        unsigned steps = 0u;
        for (unsigned budget = 0u; budget < 65536u; ++budget) {
          const auto preSt = scanner.state().forward;
          const auto &rec = recs.at(preSt.pc);
          const auto ev = scanner.tick();
          ++steps;
          if (!scanner.state().forward.active || ev == 2 ||
              (rec.opcode == 4u && rec.argument < 0)) {
            break;
          }
        }
        st = scanner.state();
        st.forward.pc = savedPc;
        st.forward.displayedRecord = savedDisp;
        st.forward.active = true;
        st.reverse = true;
        st.reverseLength = steps;
        st.reverseCursor = steps > 0u ? (steps - 1u) : 0u;
      }
      ch.state = st;
      return true;
    };
    const std::size_t limit = std::min(c.world.creatures.size(), c.native.animation.size());
    for (std::size_t slot = 0u; slot < limit; ++slot) {
      if (!c.world.creatures[slot].ai.active)
        continue;
      auto &anim = c.native.animation[slot];
      if (normalizeChannel(anim.body) && slot < c.actions.callbacks.size()) {
        c.actions.callbacks[slot].sequence = anim.body.sequence;
        c.actions.callbacks[slot].animationBreak =
            (anim.body.state.forward.breakFlag != 0u);
      }
      normalizeChannel(anim.overlay);
      for (auto &aux : anim.auxiliary)
        normalizeChannel(aux);
    }
  });
}

void CampaignMissionSession::setSimulationTick(unsigned tick) {
  session_.mutate([tick](cs::Continuation &c) {
    c.native.tick = tick;
    if (c.native.wizards) {
      c.native.wizards->tick = tick;
      if (c.native.wizards->mixed && !c.native.ownerSources)
        c.native.wizards->mixed->driver.clock = static_cast<int>(tick);
    }
    if (c.native.ownerSources && c.native.ownerSources->driver)
      c.native.ownerSources->driver->clock = static_cast<int>(tick);
  });
}

game::ScenarioInterfaceCommandResult CampaignMissionSession::dispatchInterfaceCommand(
    std::string_view commandName,
    std::optional<std::int32_t> spellId,
    std::optional<std::int32_t> creatureType) {
  if (spellId.has_value()) {
    selectedTutorialSpell_ = spellId;
    if (highlightedTutorialSpell_ && *highlightedTutorialSpell_ == *spellId)
      highlightedTutorialSpell_.reset();
  }
  if (creatureType.has_value())
    selectedCreatureType_ = creatureType;
  const auto worldView = buildWorldView();
  auto res = runner_.handleInterfaceCommand(
      commandName, selectedTutorialSpell_, selectedCreatureType_, worldView);
  if (res.dismissedDialogueEventId) {
    for (auto it = dialogues_.rbegin(); it != dialogues_.rend(); ++it) {
      if (it->eventId == *res.dismissedDialogueEventId && !it->acknowledged) {
        it->acknowledged = true;
        dispatchHermesDeparture(it->action);
        break;
      }
    }
  }
  if (!res.triggeredActions.empty()) {
    const bool prevPreFow = recordingPreFowIllumination_;
    recordingPreFowIllumination_ = true;
    try {
      session_.batchMutate([&]() {
        for (const auto &act : res.triggeredActions)
          applyAction(act);
      });
    } catch (...) {
      recordingPreFowIllumination_ = prevPreFow;
      throw;
    }
    recordingPreFowIllumination_ = prevPreFow;
    syncItemsAndPortals();
    updateMissionOutcome();
  }
  return res;
}

void CampaignMissionSession::recordInterfaceCommand(std::string commandName) {
  (void)dispatchInterfaceCommand(commandName, selectedTutorialSpell_, selectedCreatureType_);
}

void CampaignMissionSession::recordTutorialCommand(std::string commandName) {
  observedTutorialCommands_.insert(std::move(commandName));
}

void CampaignMissionSession::setSelectedActor(std::string_view actorName) {
  selectedActorLower_ = asciiLower(trim(actorName));
}

void CampaignMissionSession::setSelectedTutorialSpell(std::optional<std::int32_t> spellId) {
  selectedTutorialSpell_ = spellId;
  if (highlightedTutorialSpell_ && spellId && *highlightedTutorialSpell_ == *spellId)
    highlightedTutorialSpell_.reset();
}

void CampaignMissionSession::setSelectedCreatureType(std::optional<std::int32_t> creatureType) {
  selectedCreatureType_ = creatureType;
}

void CampaignMissionSession::awardIngredient(std::uint32_t ingredientId) {
  need(ingredientId < 21u, "ingredient ID out of range (0..20)");
  const bool newlyAwarded = awardedIngredients_.insert(ingredientId).second;
  gainedItems_.insert(static_cast<std::int32_t>(ingredientId));
  if (newlyAwarded) {
    rewardHistory_.push_back(
        {runner_.elapsedTicks(), MissionRewardKind::ingredient,
         static_cast<std::int64_t>(ingredientId),
         std::string("Ingredient acquired: ") + missionIngredientName(ingredientId)});
  }
  session_.mutate([&](cs::Continuation &c) {
    if (c.native.wizards && !c.native.wizards->controllers.empty()) {
      auto &ctrl = c.native.wizards->controllers[0];
      ctrl.spellbook.ingredients[ingredientId] += 1u;
      if (ctrl.spellbook.enabled)
        cs::recomputeWizardSpellbook(ctrl, c.native.wizards->ingredientRecipes);
    }
  });
}

bool CampaignMissionSession::relocateActor(std::string_view actorName,
                                           const game::Point &scriptPosition) {
  auto *binding = findActorMutable(actorName);
  if (!binding || binding->exited)
    return false;
  bool moved = false;
  session_.mutateWithCommands([&](cs::Continuation &c, cs::model::OwnedCreatureCommands &commands) {
    if (binding->slot >= c.world.creatures.size())
      return;
    auto &a = c.world.creatures[binding->slot];
    if (!isLiving(a))
      return;
    const auto arenaTarget = config_.coordTransform.toArena(scriptPosition, c.world.dimensions.z);
    cs::NativeCreatureGeometry geom(c, profile_.native);
    const auto prevOccupiedCell = unreserveOwnedActorOccupancy(c, profile_, a);
    const auto stand = findLegalStandNear(c, a, arenaTarget, a.ai.flying != 0);
    if (!stand) {
      if (prevOccupiedCell)
        geom.reserve(a, *prevOccupiedCell, true);
      return;
    }
    a.ai.motion = false;
    a.ai.marker = 0u;
    a.ai.position = *stand;
    a.destination = *stand;
    a.chosenDestination = *stand;
    geom.snap(a, *stand);
    geom.reserve(a, *stand, true);
    if (binding->slot < c.actions.segments.size()) {
      c.actions.segments[binding->slot].cursor = 0u;
      c.actions.segments[binding->slot].count = 0u;
    }
    if (binding->slot < c.actions.motion.size()) {
      const unsigned dir = c.actions.motion[binding->slot].direction;
      c.actions.motion[binding->slot] = {};
      c.actions.motion[binding->slot].direction = dir;
    }
    commands.reset(a);
    moved = true;
  });
  if (moved) {
    binding->lastArenaPosition = session_.continuation().world.creatures[binding->slot].ai.position;
    binding->lastScriptPosition = scriptPosition;
  }
  return moved;
}

bool CampaignMissionSession::defeatActor(std::string_view actorName) {
  auto *binding = findActorMutable(actorName);
  if (!binding || binding->exited)
    return false;
  bool defeated = false;
  session_.mutate([&](cs::Continuation &c) {
    if (binding->slot >= c.world.creatures.size())
      return;
    auto &a = c.world.creatures[binding->slot];
    if (!isLiving(a))
      return;
    const bool wasKing =
        binding->slot < c.generations.size() &&
        ((binding->slot < c.execution.size() && c.execution[binding->slot].bonusMode124 == 2u) ||
         encounter::pe32CreatureRank(c, profile_, {binding->slot, c.generations[binding->slot]}) == 2u);
    const unsigned deadSpecies = a.ai.type;
    const bool wasWizard = cs::model::isWizardKind(a.ai.kind) && a.block7c == 0u;
    const int deadOwner = a.ai.owner;
    if (a.block7c == 0u)
      (void)encounter::dropActorInventoryOnDeath(c, profile_, a, config_.multiplayer);
    unreserveOwnedActorOccupancy(c, profile_, a);
    a.ai.motion = false;
    a.ai.health = 0;
    a.ai.active = false;
    if (binding->slot < c.execution.size())
      c.execution[binding->slot].bonusMode124 = 0u;
    syncMixedSummonSource(c, binding->slot);
    if (wasKing)
      (void)encounter::promoteNextKingForSpecies(c, profile_, deadSpecies, binding->slot);
    if (wasWizard && deadOwner >= 0)
      (void)encounter::teardownOwnerTotemEffects(c, profile_, unsigned(deadOwner));
    defeated = true;
  });
  if (defeated) {
    // Drop any carried artefacts that were spawned onto the ground out of binding->artefacts.
    const auto &c = session_.continuation();
    if (binding->slot < c.world.creatures.size()) {
      const auto &a = c.world.creatures[binding->slot];
      binding->artefacts.erase(
          std::remove_if(binding->artefacts.begin(), binding->artefacts.end(),
                         [&](std::int32_t artId) {
                           for (const auto &slot : a.inventory) {
                             if (slot.available && slot.count > 0u &&
                                 static_cast<std::int32_t>(slot.kind) == artId) {
                               return false;
                             }
                           }
                           return true;
                         }),
          binding->artefacts.end());
    }
    for (const auto &obj : c.native.worldObjects) {
      if (obj.active)
        knownActiveWorldObjects_.insert(obj.id);
    }
    updateMissionOutcome();
  }
  return defeated;
}

bool CampaignMissionSession::exitActorThroughPortal(std::string_view actorName) {
  auto *binding = findActorMutable(actorName);
  if (!binding || binding->exited)
    return false;
  binding->exited = true;
  session_.mutate([&](cs::Continuation &c) {
    if (binding->slot >= c.world.creatures.size())
      return;
    auto &a = c.world.creatures[binding->slot];
    if (a.ai.active) {
      unreserveOwnedActorOccupancy(c, profile_, a);
      a.ai.motion = false;
      a.ai.active = false;
      syncMixedSummonSource(c, binding->slot);
    }
  });
  if (eqIgnoreCase(binding->name, config_.playerName)) {
    // Exact Chaos.exe 0x004934f1 -> 0x0056c7a0 ScriptManager::CheckCorneliusExit():
    // evaluate idle exit-gate DIALOGUE events (DependentCharacter == playerName,
    // EXITED_FROM_BATTLE, SpeakingCharacter == playerName) BEFORE granting victory.
    const auto gate = runner_.evaluatePlayerExitGate(buildWorldView(), config_.playerName);
    if (!gate.canExit) {
      outcome_ = MissionOutcome::defeat;
      defeatReason_ = trim(gate.defeatReason);
    } else {
      outcome_ = MissionOutcome::victory;
      rewardHistory_.push_back(
          {runner_.elapsedTicks(), MissionRewardKind::portalExited, 0,
           binding->name + " exited through the mission portal"});
    }
  }
  return true;
}

unsigned CampaignMissionSession::addWorldObject(cs::NativeWorldObject object) {
  const bool wasActive = object.active;
  unsigned id = 0;
  session_.mutate([&](cs::Continuation &c) {
    id = encounter::addWorldObject(c, std::move(object));
  });
  if (wasActive)
    knownActiveWorldObjects_.insert(id);
  return id;
}

bool CampaignMissionSession::damageWorldObject(unsigned objectId, unsigned amount) {
  bool destroyed = false;
  session_.mutate([&](cs::Continuation &c) {
    destroyed = encounter::damageWorldObject(c, objectId, amount);
  });
  return destroyed;
}

void CampaignMissionSession::addPortal(MissionPortal portal) {
  ++stats_.portalsOpened;
  portals_.push_back(std::move(portal));
}

std::optional<MissionRewardNotice> CampaignMissionSession::latestReward() const {
  if (rewardHistory_.empty())
    return std::nullopt;
  return rewardHistory_.back();
}

bool CampaignMissionSession::playerExitedViaPortal() const {
  const auto *player = findActor(config_.playerName);
  return player != nullptr && player->exited;
}

const MissionPortal *CampaignMissionSession::findOpenPortalNear(cs::model::Cell arenaCell,
                                                                int maxChebyshevXY,
                                                                int maxDeltaZ) const {
  const auto dims = continuation().world.dimensions;
  auto wrappedAbs = [](int a, int b, int span) {
    int delta = std::abs(a - b);
    if (span > 0)
      delta = std::min(delta, span - delta);
    return delta;
  };
  for (const auto &portal : portals_) {
    if (!portal.open)
      continue;
    const int dxy = std::max(wrappedAbs(arenaCell.x, portal.arenaPosition.x, dims.x),
                             wrappedAbs(arenaCell.y, portal.arenaPosition.y, dims.y));
    const int dz = std::abs(arenaCell.z - portal.arenaPosition.z);
    if (dxy <= maxChebyshevXY && dz <= maxDeltaZ)
      return &portal;
  }
  return nullptr;
}

void CampaignMissionSession::grantItem(std::int32_t objectId) {
  if (objectId <= 0)
    return;
  gainedItems_.insert(objectId);
  if (auto *player = findActorMutable(config_.playerName)) {
    if (std::find(player->artefacts.begin(), player->artefacts.end(), objectId) ==
        player->artefacts.end()) {
      player->artefacts.push_back(objectId);
    }
  }
}

std::optional<cs::model::Cell>
CampaignMissionSession::resolvePortalEntryStand(const MissionPortal &portal) const {
  const auto &c = session_.continuation();
  if (c.world.creatures.empty())
    return std::nullopt;
  unsigned probeSlot = 0u;
  if (const auto *player = findActor(config_.playerName);
      player && player->slot < c.world.creatures.size()) {
    probeSlot = player->slot;
  }
  const auto &probe = c.world.creatures[probeSlot];
  return findLegalStandNear(c, probe, portal.arenaPosition, probe.ai.flying != 0);
}

void CampaignMissionSession::relocateCollectibleItemsOffOpenPortals() {
  if (portals_.empty())
    return;
  bool anyOverlap = false;
  {
    const auto &c = session_.continuation();
    for (const auto &portal : portals_) {
      if (!portal.open)
        continue;
      for (const auto &obj : c.native.worldObjects) {
        if (obj.active && obj.objectType != 61u &&
            obj.category != cs::NativeWorldObjectKind::destructible &&
            obj.category != cs::NativeWorldObjectKind::chest &&
            obj.position == portal.arenaPosition) {
          anyOverlap = true;
          break;
        }
      }
      if (anyOverlap)
        break;
      if (c.native.wizards) {
        for (const auto &item : c.native.wizards->strategic.items) {
          if (item.active && item.position == portal.arenaPosition) {
            anyOverlap = true;
            break;
          }
        }
      }
      if (anyOverlap)
        break;
    }
  }
  if (!anyOverlap)
    return;
  session_.mutate([&](cs::Continuation &c) {
    for (const auto &portal : portals_) {
      if (!portal.open)
        continue;
      for (auto &obj : c.native.worldObjects) {
        if (!obj.active || obj.objectType == 61u ||
            obj.category == cs::NativeWorldObjectKind::destructible ||
            obj.category == cs::NativeWorldObjectKind::chest ||
            !(obj.position == portal.arenaPosition)) {
          continue;
        }
        if (const auto alt = encounter::findArtifactDropCell(
                c, profile_, portal.arenaPosition, portal.arenaPosition)) {
          obj.position = *alt;
        }
      }
      if (c.native.wizards) {
        for (auto &item : c.native.wizards->strategic.items) {
          if (!item.active || !(item.position == portal.arenaPosition))
            continue;
          if (const auto alt = encounter::findArtifactDropCell(
                  c, profile_, portal.arenaPosition, portal.arenaPosition)) {
            item.position = *alt;
          }
        }
      }
    }
  });
}

void CampaignMissionSession::syncItemsAndPortals() {
  // Keep any dropped/spawned collectible pickups clear of open portal pedestals
  // so players can pick them up without stepping into the exit portal.
  relocateCollectibleItemsOffOpenPortals();

  const auto &c = session_.continuation();
  // Mirror collected player wizard ingredients into ScenarioRunner gainedItems.
  if (c.native.wizards && !c.native.wizards->controllers.empty()) {
    const auto &inv = c.native.wizards->controllers[0].spellbook.ingredients;
    for (std::uint32_t id = 0; id < 21u; ++id) {
      if (inv[id] > 0u) {
        if (awardedIngredients_.insert(id).second) {
          rewardHistory_.push_back(
              {runner_.elapsedTicks(), MissionRewardKind::ingredient,
               static_cast<std::int64_t>(id),
               std::string("Ingredient acquired: ") + missionIngredientName(id)});
        }
        gainedItems_.insert(static_cast<std::int32_t>(id));
      }
    }
  }

  // Mirror collected world objects (e.g. keys, quest artefacts, Mana Sprites, dropped ingredients)
  // onto the picking actor/army and fire Chaos.exe 0x004689de -> 0x00564e90(class=6 ArtefactPickedUp).
  // Under originalRules, wizard pickup of a ground Mana Sprite (19) transitions it in-place to
  // a 7-tick [ANI_37] dissipating visual (owner==2, maximumHealth==7) before obj.active clears;
  // treat that transition as immediate pickup matching Chaos.exe 0x004685da -> 0x004689de.
  std::vector<std::pair<std::int32_t, std::string>> newlyPickedUp;
  for (const auto &obj : c.native.worldObjects) {
    const bool isDissipatingManaSprite =
        obj.owner == 2 &&
        obj.category == cs::NativeWorldObjectKind::manaArtifact &&
        obj.objectType == 19u && obj.maximumHealth == 7u;
    if (obj.active && !isDissipatingManaSprite) {
      knownActiveWorldObjects_.insert(obj.id);
    } else if (knownActiveWorldObjects_.erase(obj.id) > 0u && obj.objectType > 0u &&
               obj.category != cs::NativeWorldObjectKind::destructible) {
      const bool isAuthoredChestPayload =
          (obj.category == cs::NativeWorldObjectKind::chest &&
           obj.magnitude >= 1000u && obj.magnitude <= 1122u);
      const auto keyId = isAuthoredChestPayload
                             ? static_cast<std::int32_t>(obj.magnitude - 1000u)
                             : static_cast<std::int32_t>(obj.objectType);
      // Identify which living actor picked up this world object (preferring an actor
      // nearest obj.position whose live inventory now holds keyId).
      MissionActorBinding *picker = nullptr;
      int bestDist = INT32_MAX;
      for (auto &b : actors_) {
        if (b.exited || b.slot >= c.world.creatures.size())
          continue;
        const auto &a = c.world.creatures[b.slot];
        if (!isLiving(a))
          continue;
        bool hasInInv = false;
        for (const auto &inv : a.inventory) {
          if (inv.available && inv.count > 0u && static_cast<std::int32_t>(inv.kind) == keyId) {
            hasInInv = true;
            break;
          }
        }
        const int d = std::max(std::abs(a.ai.position.x - obj.position.x),
                               std::abs(a.ai.position.y - obj.position.y));
        const int score = d - (hasInInv ? 1000 : 0);
        if (d <= 4 && score < bestDist) {
          bestDist = score;
          picker = &b;
        }
      }
      const bool pickedByPlayer = (!picker || picker->owner == 0);
      const std::string pickerArmy = picker ? picker->army : config_.playerArmy;
      if (pickedByPlayer) {
        gainedItems_.insert(keyId);
        pickedUpArtefacts_.insert(keyId);
        if (keyId >= 97 && keyId <= 117) {
          const auto ingId = static_cast<std::uint32_t>(keyId - 97);
          if (awardedIngredients_.insert(ingId).second) {
            rewardHistory_.push_back(
                {runner_.elapsedTicks(), MissionRewardKind::ingredient,
                 static_cast<std::int64_t>(ingId),
                 std::string("Ingredient acquired: ") + missionIngredientName(ingId)});
          }
          gainedItems_.insert(static_cast<std::int32_t>(ingId));
        }
      }
      MissionActorBinding *recipient =
          picker ? picker : findActorMutable(config_.playerName);
      if (recipient &&
          std::find(recipient->artefacts.begin(), recipient->artefacts.end(), keyId) ==
              recipient->artefacts.end()) {
        recipient->artefacts.push_back(keyId);
      }
      newlyPickedUp.push_back({keyId, pickerArmy});
    }
  }
  if (!newlyPickedUp.empty()) {
    const auto viewNow = buildWorldView();
    std::vector<game::ScenarioAction> pickupActions;
    for (const auto &[artId, armyName] : newlyPickedUp) {
      auto triggered = runner_.handleArtefactEvent(
          game::simulation::Pe32EvtTriggerClass::ArtefactPickedUp,
          artId, armyName, viewNow);
      pickupActions.insert(pickupActions.end(), triggered.begin(), triggered.end());
    }
    if (!pickupActions.empty()) {
      session_.batchMutate([&]() {
        for (const auto &act : pickupActions)
          applyAction(act);
      });
    }
  }

  // Update cached script positions, sync dropped artefacts for dead actors, and check portal entry.
  for (auto &b : actors_) {
    if (b.exited || b.slot >= c.world.creatures.size())
      continue;
    const auto &a = c.world.creatures[b.slot];
    if (isLiving(a)) {
      if (!(a.ai.position == b.lastArenaPosition)) {
        b.lastArenaPosition = a.ai.position;
        b.lastScriptPosition = config_.coordTransform.toScript(a.ai.position);
      }
      if (a.ai.visible[0] != 0)
        b.discovered = true;
    } else if (!b.artefacts.empty()) {
      b.artefacts.erase(
          std::remove_if(b.artefacts.begin(), b.artefacts.end(),
                         [&](std::int32_t artId) {
                           for (const auto &slot : a.inventory) {
                             if (slot.available && slot.count > 0u &&
                                 static_cast<std::int32_t>(slot.kind) == artId) {
                               return false;
                             }
                           }
                           return true;
                         }),
          b.artefacts.end());
    }
  }

  capturePlayerPortalEntry();
}

void CampaignMissionSession::capturePlayerPortalEntry() {
  // Authentic Chaos.exe 0x004933d0..0x00493529: when a living wizard (the player
  // wizard OR a key/commanded NPC wizard such as Lancelot/Ariadne in Medieval R8
  // or Lucan/Cadmus in Greek R7) steps onto an open portal pedestal, capture and
  // freeze them upright (Stun(-1, mode=3)) to run the golden PORTAL_RING +
  // Unsummon (PRINTFX_8) exit sequence.
  if (outcome_ != MissionOutcome::inProgress || portals_.empty())
    return;
  const auto dims = session_.continuation().world.dimensions;
  auto wrappedAbs = [](int u, int v, int span) {
    int delta = std::abs(u - v);
    if (span > 0)
      delta = std::min(delta, span - delta);
    return delta;
  };

  struct CaptureCandidate {
    std::string name;
    unsigned slot = 0u;
    bool isPlayer = false;
    std::size_t portalIndex = 0u;
  };
  std::vector<CaptureCandidate> captures;
  {
    const auto &c = session_.continuation();
    auto cellOccupiedByOther = [&](unsigned selfSlot, cs::model::Cell cell) -> bool {
      for (unsigned s = 0; s < c.world.creatures.size(); ++s) {
        if (s == selfSlot)
          continue;
        const auto &other = c.world.creatures[s];
        if (!isLiving(other))
          continue;
        if (other.ai.position.x == cell.x && other.ai.position.y == cell.y &&
            std::abs(other.ai.position.z - cell.z) <= 1) {
          return true;
        }
      }
      return false;
    };
    std::set<std::size_t> claimedPortals;
    for (const auto &actor : actors_) {
      if (actor.exited || actor.slot >= c.world.creatures.size())
        continue;
      const bool isPlayer = eqIgnoreCase(actor.name, config_.playerName);
      if (!isPlayer && !actor.isWizard && !actor.keyCharacter)
        continue;
      const bool alreadyEntering = std::any_of(
          portals_.begin(), portals_.end(), [&](const MissionPortal &p) {
            return p.entryStarted && eqIgnoreCase(p.exitCharacter, actor.name);
          });
      if (alreadyEntering)
        continue;
      const auto &a = c.world.creatures[actor.slot];
      if (!isLiving(a))
        continue;
      for (std::size_t pi = 0u; pi < portals_.size(); ++pi) {
        if (claimedPortals.count(pi))
          continue;
        const auto &portal = portals_[pi];
        if (!portal.open || portal.entryStarted || !portal.exitCharacter.empty())
          continue;
        const int dxy = std::max(wrappedAbs(a.ai.position.x, portal.arenaPosition.x, dims.x),
                                 wrappedAbs(a.ai.position.y, portal.arenaPosition.y, dims.y));
        const int dz = std::abs(a.ai.position.z - portal.arenaPosition.z);
        const bool onCenter = (dxy == 0 && dz <= 1);
        const auto entryStand = resolvePortalEntryStand(portal);
        const bool centerUnstandable =
            !entryStand.has_value() ||
            entryStand->x != portal.arenaPosition.x ||
            entryStand->y != portal.arenaPosition.y;
        const bool aimedAtPortalCenter =
            (a.destination.x == portal.arenaPosition.x &&
             a.destination.y == portal.arenaPosition.y);
        // Only capture non-player wizards if they are a KeyCharacter, allied, or explicitly
        // heading for the portal center (prevents random wandering hostile AI from fleeing).
        if (!isPlayer && !actor.keyCharacter && actor.owner != 0 && !aimedAtPortalCenter)
          continue;
        const bool aimedAtFallbackStand =
            centerUnstandable &&
            (a.destination.x == a.ai.position.x && a.destination.y == a.ai.position.y);
        const bool stoppedBesideBlockedCenter =
            (dxy == 1 && dz <= 2 && !a.ai.motion &&
             ((aimedAtPortalCenter &&
               (centerUnstandable || cellOccupiedByOther(actor.slot, portal.arenaPosition))) ||
              aimedAtFallbackStand));
        if (onCenter || stoppedBesideBlockedCenter) {
          claimedPortals.insert(pi);
          captures.push_back({actor.name, actor.slot, isPlayer, pi});
          break;
        }
        // Exact Chaos.exe 0x004933d3..0x00493524 (Effect::Update 0x3e/0x41):
        // As soon as the player wizard reserves the portal tile while stepping into
        // it (motion != 0 and active step target == portal.arenaPosition), Effect::Update
        // calls Creature::Stun(-1, mode=3) which sets pending = 8 so arrival transitions
        // directly into beh=8 / action=14 without invoking idleBehavior (0 PRNG draws).
        if (isPlayer && a.ai.motion && a.ai.behavior != 8u && a.ai.pending != 8u &&
            actor.slot < c.actions.segments.size()) {
          const auto &seg = c.actions.segments[actor.slot];
          if (seg.cursor < seg.count && seg.cursor < seg.route.size()) {
            const auto nextPos = seg.route[seg.cursor].position;
            if (nextPos.x == portal.arenaPosition.x &&
                nextPos.y == portal.arenaPosition.y &&
                std::abs(nextPos.z - portal.arenaPosition.z) <= 1) {
              const unsigned pSlot = actor.slot;
              session_.mutate([pSlot](cs::Continuation &mut) {
                if (pSlot < mut.world.creatures.size()) {
                  auto &wiz = mut.world.creatures[pSlot];
                  // Exact Chaos.exe 0x0050d1ac (Creature::Stun): clear routePresent (+0xb8b).
                  wiz.ai.marker = 0u;
                  wiz.ai.pending = 8u;
                  wiz.mode = 3u;
                }
              });
            }
          }
        }
      }
    }
  }
  if (captures.empty())
    return;
  const bool hasPedestal = 0x16eu < profile_.native.terrain.size();
  for (const auto &cap : captures) {
    auto &captured = portals_[cap.portalIndex];
    captured.entryStarted = true;
    captured.deathPortalDeferredAudio = false;
    captured.entryElapsedTicks = 0;
    captured.exitCharacter = cap.name;
    captured.exitingSlot = cap.slot;
    // Exact Chaos.exe 0x00493440 (+50 endTick) & 0x00493492 (endTick - 25 = +25):
    // Unsummon (0x51e820), EXITED_FROM_BATTLE (0x56c3b0), and CheckCorneliusExit -> victory
    // all execute at entryTick + 25.
    captured.exitDelayTicks = 25;
    const cs::model::Cell portalCell = captured.arenaPosition;
    const unsigned slot = cap.slot;
    session_.mutateWithCommands(
        [&](cs::Continuation &mut, cs::model::OwnedCreatureCommands &commands) {
          if (slot >= mut.world.creatures.size())
            return;
          auto &wiz = mut.world.creatures[slot];
          if (!isLiving(wiz))
            return;
          cs::NativeCreatureGeometry geom(mut, profile_.native);
          unreserveOwnedActorOccupancy(mut, profile_, wiz);
          if (wiz.ai.motion && slot < mut.actions.segments.size()) {
            mut.actions.segments[slot].cursor = 0u;
            mut.actions.segments[slot].count = 0u;
          }
          wiz.ai.position = portalCell;
          wiz.destination = portalCell;
          wiz.chosenDestination = portalCell;
          geom.snap(wiz, portalCell);
          if (hasPedestal)
            wiz.finePosition.z = portalCell.z * 16 + 8;
          bool portalFootprintFree = true;
          const auto d = mut.world.dimensions;
          for (unsigned y = 0; y < wiz.width && portalFootprintFree; ++y) {
            for (unsigned x = 0; x < wiz.width && portalFootprintFree; ++x) {
              for (unsigned z = 0; z < wiz.height && portalCell.z + int(z) < d.z; ++z) {
                const int qx = (portalCell.x + int(x)) % d.x;
                const int qy = (portalCell.y + int(y)) % d.y;
                const int qz = portalCell.z + int(z);
                const std::size_t idx =
                    (std::size_t(qz) * std::size_t(d.y) + std::size_t(qy)) * std::size_t(d.x) +
                    std::size_t(qx);
                if (idx >= mut.native.cells.size()) {
                  portalFootprintFree = false;
                  break;
                }
                const auto &cell = mut.native.cells[idx];
                if ((cell.flags & 3u) != 0u && cell.occupant != 0xffffu &&
                    cell.occupant != wiz.ai.slot + 1u) {
                  portalFootprintFree = false;
                  break;
                }
              }
            }
          }
          if (portalFootprintFree)
            geom.reserve(wiz, portalCell, true);
          if (slot < mut.actions.motion.size()) {
            const unsigned dir = mut.actions.motion[slot].direction;
            mut.actions.motion[slot] = {};
            mut.actions.motion[slot].direction = dir;
          }
          wiz.ai.motion = 0;
          wiz.ai.marker = 0u;
          wiz.ai.pending = 0u;
          wiz.ai.engaged = 0u;
          wiz.ai.readiness = 0u;
          wiz.ai.behavior = 8; // Chaos.exe 0x0050d060 Stun(-1, mode=3)
          wiz.mode = 3;
          wiz.ai.action = 14u;
          if (slot < mut.native.animation.size())
            mut.native.animation[slot].body.bound = false;
          if (slot < mut.execution.size())
            mut.execution[slot].actionCallback = 0u;
          (void)commands;
          // Exact Chaos.exe 0x00493433: PlaySound3D(0x410 = 1040) on portal entry start.
          recordSimulationCue(
              mut, {0u, mut.native.tick, SimulationCueKind::actionAudio, 1040u, slot, 0u, portalCell});
        });
  }
}

void CampaignMissionSession::updateMissionOutcome() {
  if (outcome_ != MissionOutcome::inProgress)
    return;
  const auto *player = findActor(config_.playerName);
  if (player && player->exited) {
    outcome_ = MissionOutcome::victory;
    return;
  }
  const bool playerExitingViaPortal = std::any_of(
      portals_.begin(), portals_.end(), [&](const MissionPortal &p) {
        return p.entryStarted && eqIgnoreCase(p.exitCharacter, config_.playerName);
      });
  const auto &c = session_.continuation();
  // Exact Chaos.exe 0x0056c290 ScriptManager::OnActorDeath(actor):
  // Any roster character with KeyCharacter=True (including the player wizard and
  // non-player allies like Lucan, Ariadne, Percival, Twigkindle, Lancelot, Theseus)
  // triggers mission defeat (0x006dbc27=1) upon death unless species 27 (Hermes),
  // already EXITED_FROM_BATTLE (4), or captured by an immediate Death Portal
  // (0x0056c31c runs CheckEvents(3, actor) before 0x0056c327 status==4 check, e.g.
  // GreekScript3 EVENT_1/33 Ariadne).
  for (const auto &actor : actors_) {
    const bool isPlayer = eqIgnoreCase(actor.name, config_.playerName);
    if (!isPlayer && !actor.keyCharacter)
      continue;
    if (isPlayer && playerExitingViaPortal)
      continue;
    if (actor.slot >= c.world.creatures.size())
      continue;
    if (actor.exited)
      continue;
    if (isLiving(c.world.creatures[actor.slot]))
      continue;
    if (!isPlayer) {
      const bool actorExitingViaPortal = std::any_of(
          portals_.begin(), portals_.end(), [&](const MissionPortal &p) {
            return p.entryStarted && eqIgnoreCase(p.exitCharacter, actor.name);
          });
      if (actorExitingViaPortal || runner_.hasPendingDeathPortalFor(actor.name))
        continue;
    }
    if (isPlayer && !actor.keyCharacter) {
      // Exact Chaos.exe 0x0046b133..0x0046b22e: local player wizard death without
      // an explicit script KeyCharacter=True entry starts a 120-tick (0x78)
      // defeat countdown once localPlayer becomes -1 (corpse deactivated,
      // !ai.active). 0x0046b191 tests old == 0 before decrementing, running
      // after World::Update (so 120 ticks after startTick, defeat becomes visible
      // on startTick + 121).
      if (c.world.creatures[actor.slot].ai.active)
        continue;
      if (!playerDefeatStartTick_)
        playerDefeatStartTick_ = c.native.tick;
      if (c.native.tick >= *playerDefeatStartTick_ + 121u) {
        outcome_ = MissionOutcome::defeat;
        defeatReason_ = "You were killed.";
        return;
      }
      continue;
    }
    const auto deathOutcome = game::simulation::pe32EvtEvaluateActorDeath(
        actor.speciesId,
        actor.exited ? game::simulation::Pe32EvtDependentCharStatus::ExitedFromBattle
                     : game::simulation::Pe32EvtDependentCharStatus::AliveInBattle,
        actor.keyCharacter);
    if (deathOutcome.triggerMissionDefeat) {
      outcome_ = MissionOutcome::defeat;
      defeatReason_ = isPlayer ? std::string("You were killed.")
                               : ("You let " + actor.name + " die.");
      return;
    }
  }
}

void CampaignMissionSession::advancePortalEntryAnimations() {
  // Advance active portal countdown timers and Chaos.exe 0x004933d0..0x00493529
  // portal-entry animations (both non-player PortalCharacter +25t EXITED_FROM_BATTLE
  // and player wizard 50-tick golden rings + Unsummon PRINTFX_8 vanish sequence).
  for (auto &portal : portals_) {
    if (portal.open && !portal.entryStarted && portal.countdown && *portal.countdown > 0) {
      --(*portal.countdown);
      if (*portal.countdown == 0) {
        portal.open = false;
        // Exact Chaos.exe 0x0049943b: PlaySound3D(0x412 = 1042) when portal closes.
        const cs::model::Cell portalCell = portal.arenaPosition;
        session_.mutate([&](cs::Continuation &c) {
          recordSimulationCue(
              c, {0u, c.native.tick, SimulationCueKind::actionAudio, 1042u, 0u, 0u, portalCell});
        });
      }
    }
    if (!portal.entryStarted)
      continue;
    ++portal.entryElapsedTicks;
    if (portal.deathPortalDeferredAudio && portal.entryElapsedTicks == 1u) {
      // Exact Chaos.exe 0x00493433: a Death Portal spawned during EVT evaluation
      // runs its first Effect::Tick on the next tick (t+1) and plays 0x410 (1040).
      const unsigned exitSlot = portal.exitingSlot.value_or(0u);
      const cs::model::Cell portalCell = portal.arenaPosition;
      session_.mutate([&](cs::Continuation &c) {
        recordSimulationCue(
            c, {0u, c.native.tick, SimulationCueKind::actionAudio, 1040u, exitSlot, 0u, portalCell});
      });
    }
    const std::uint32_t secondSoundTick = portal.deathPortalDeferredAudio ? 16u : 15u;
    if (portal.entryElapsedTicks == secondSoundTick) {
      // Exact Chaos.exe 0x00493481: PlaySound3D(0x411 = 1041) 15 ticks after 1040.
      const unsigned exitSlot = portal.exitingSlot.value_or(0u);
      const cs::model::Cell portalCell = portal.arenaPosition;
      session_.mutate([&](cs::Continuation &c) {
        recordSimulationCue(
            c, {0u, c.native.tick, SimulationCueKind::actionAudio, 1041u, exitSlot, 0u, portalCell});
      });
    }
    const bool isPlayerPortal =
        !portal.exitCharacter.empty() &&
        eqIgnoreCase(portal.exitCharacter, config_.playerName);
    if (isPlayerPortal && portal.exitingSlot) {
      const unsigned slot = *portal.exitingSlot;
      const cs::model::Cell portalCell = portal.arenaPosition;
      const bool hasPedestal = 0x16eu < profile_.native.terrain.size();
      if (portal.entryElapsedTicks < 34u) {
        // Hold wizard upright and centered on the stone portal pedestal while
        // the 4 golden PORTAL_RING quadrants rise and PRINTFX_8 dissolves them.
        session_.mutate([&](cs::Continuation &c) {
          if (slot >= c.world.creatures.size())
            return;
          auto &wiz = c.world.creatures[slot];
          if (!wiz.ai.active)
            return;
          wiz.ai.position = portalCell;
          wiz.destination = portalCell;
          wiz.chosenDestination = portalCell;
          wiz.finePosition = {portalCell.x * 32, portalCell.y * 32,
                              portalCell.z * 16 + (hasPedestal ? 8 : 0)};
          wiz.ai.motion = 0;
          wiz.ai.behavior = 8;
          wiz.mode = 3;
          wiz.ai.action = 14u;
          if (portal.entryElapsedTicks == 25u && slot < c.maintenance.size()) {
            // Exact Chaos.exe 0x0049345a -> 0x0051e820 Creature::Unsummon:
            // sets status8cd = -1 and triggers PRINTFX_8 water-ripple fade-out.
            c.maintenance[slot].status8cd = -1;
          }
        });
      } else if (portal.entryElapsedTicks == 34u) {
        // 9-tick PRINTFX_8 fade-out complete -> dematerialize wizard cleanly
        // (health stays > 0 so EncounterScene does not spawn WIZARD_DIE).
        session_.mutate([&](cs::Continuation &c) {
          if (slot >= c.world.creatures.size())
            return;
          auto &wiz = c.world.creatures[slot];
          if (!wiz.ai.active)
            return;
          unreserveOwnedActorOccupancy(c, profile_, wiz);
          wiz.ai.motion = false;
          wiz.ai.active = false;
          syncMixedSummonSource(c, slot);
        });
      }
    } else if (!isPlayerPortal && portal.exitingSlot &&
               !config_.strictPe32BossDeathPortal &&
               !portal.exitCharacter.empty() &&
               runner_.hasExitedEventFor(portal.exitCharacter)) {
      // INTENTIONAL NATIVE FIX (RBF-15, see docs/retail-bug-fixes.md):
      // Hold escaping boss upright on their Death Portal during the 25-tick exit
      // and run the 9-tick PRINTFX_8 water-ripple vanish starting at tick 16 so
      // they dematerialize cleanly (health >= 1, no WIZARD_DIE corpse) before
      // exitActorThroughPortal fires EXITED_FROM_BATTLE at tick 25.
      const unsigned slot = *portal.exitingSlot;
      const cs::model::Cell portalCell = portal.arenaPosition;
      const bool hasPedestal = 0x16eu < profile_.native.terrain.size();
      session_.mutate([&](cs::Continuation &c) {
        if (slot >= c.world.creatures.size())
          return;
        auto &wiz = c.world.creatures[slot];
        if (!wiz.ai.active)
          return;
        if (wiz.ai.health == 0u) {
          wiz.ai.health = 1u;
          syncMixedSummonSource(c, slot);
          if (c.native.ownerSources)
            cs::updateNativeWorldPlannerSources(c);
        }
        wiz.ai.position = portalCell;
        wiz.destination = portalCell;
        wiz.chosenDestination = portalCell;
        wiz.finePosition = {portalCell.x * 32, portalCell.y * 32,
                            portalCell.z * 16 + (hasPedestal ? 8 : 0)};
        wiz.ai.motion = 0;
        wiz.ai.behavior = 8;
        wiz.mode = 3;
        if (portal.entryElapsedTicks == 16u && slot < c.maintenance.size())
          c.maintenance[slot].status8cd = -1;
      });
    } else if (!isPlayerPortal && portal.exitingSlot && !portal.exitCharacter.empty()) {
      // Exact Chaos.exe 0x00493434..0x004934b0: a non-player character captured by
      // a direct Death Portal stays frozen (beh=8, mode=3, action=14) with pre-fatal
      // HP for 25 ticks, fires EXITED_FROM_BATTLE + Unsummon (status8cd=-1) at +25,
      // and dematerializes after the 9-tick PRINTFX_8 fade at +35.
      const unsigned slot = *portal.exitingSlot;
      if (portal.entryElapsedTicks < 35u) {
        session_.mutate([&](cs::Continuation &c) {
          if (slot >= c.world.creatures.size())
            return;
          auto &cr = c.world.creatures[slot];
          if (!cr.ai.active || cr.ai.health == 0u)
            return;
          cr.ai.motion = 0;
          cr.ai.behavior = 8;
          cr.mode = 3;
          cr.ai.action = 14u;
          // Exact Chaos.exe 0x0049345a (Effect::Update 0x41): portal created in
          // Phase 24 begins its 50-tick Effect::Update sequence on the following
          // tick, triggering Creature::Unsummon (status8cd = -1) at +26 (9 ticks
          // before dematerialization at +35).
          if (portal.entryElapsedTicks == 26u && slot < c.maintenance.size())
            c.maintenance[slot].status8cd = -1;
        });
      } else if (portal.entryElapsedTicks == 35u) {
        session_.mutate([&](cs::Continuation &c) {
          if (slot >= c.world.creatures.size())
            return;
          auto &cr = c.world.creatures[slot];
          if (!cr.ai.active)
            return;
          unreserveOwnedActorOccupancy(c, profile_, cr);
          cr.ai.motion = false;
          cr.ai.active = false;
          for (auto &peer : c.world.creatures) {
            if (!peer.ai.active || peer.ai.slot == slot)
              continue;
            if (peer.ai.target == int(slot)) {
              peer.ai.target = -1;
              if (peer.ai.engaged && peer.ai.action == 10u)
                peer.ai.engaged = 0u;
            }
            if (peer.alternateTarget == int(slot)) {
              peer.alternateTarget = -1;
              if (peer.ai.engaged && peer.ai.action == 20u)
                peer.ai.engaged = 0u;
            }
          }
          syncMixedSummonSource(c, slot);
        });
        portal.entryStarted = false;
        portal.entryElapsedTicks = 0;
        portal.exitCharacter.clear();
        portal.exitingSlot.reset();
        continue;
      }
    }
    if (portal.exitDelayTicks && *portal.exitDelayTicks > 0) {
      --(*portal.exitDelayTicks);
      if (*portal.exitDelayTicks == 0 && !portal.exitCharacter.empty()) {
        const bool wasPlayer = eqIgnoreCase(portal.exitCharacter, config_.playerName);
        const bool deferredPe32Fade =
            wasPlayer ||
            (!wasPlayer && portal.exitingSlot &&
             (config_.strictPe32BossDeathPortal ||
              !runner_.hasExitedEventFor(portal.exitCharacter)) &&
             *portal.exitingSlot < session_.continuation().world.creatures.size() &&
             isLiving(session_.continuation().world.creatures[*portal.exitingSlot]));
        if (deferredPe32Fade) {
          if (auto *binding = findActorMutable(portal.exitCharacter))
            binding->exited = true;
          if (wasPlayer) {
            const auto gate = runner_.evaluatePlayerExitGate(buildWorldView(), config_.playerName);
            if (!gate.canExit) {
              outcome_ = MissionOutcome::defeat;
              defeatReason_ = trim(gate.defeatReason);
            } else {
              outcome_ = MissionOutcome::victory;
              rewardHistory_.push_back(
                  {runner_.elapsedTicks(), MissionRewardKind::portalExited, 0,
                   config_.playerName + " exited through the mission portal"});
            }
          }
          portal.exitDelayTicks.reset();
        } else {
          (void)exitActorThroughPortal(portal.exitCharacter);
          portal.exitDelayTicks.reset();
          if (!wasPlayer) {
            // Non-player PortalCharacter finished exiting; release the portal lock
            // so the open portal remains enterable by the player wizard.
            portal.entryStarted = false;
            portal.entryElapsedTicks = 0;
            portal.exitCharacter.clear();
            portal.exitingSlot.reset();
          }
        }
      }
    } else if (!isPlayerPortal && !portal.exitDelayTicks &&
               !(portal.exitingSlot && portal.entryElapsedTicks < 35u &&
                 *portal.exitingSlot < session_.continuation().world.creatures.size() &&
                 isLiving(session_.continuation().world.creatures[*portal.exitingSlot]))) {
      portal.entryStarted = false;
      portal.entryElapsedTicks = 0;
      portal.exitCharacter.clear();
      portal.exitingSlot.reset();
    }
  }
}

void CampaignMissionSession::advancePreStepAutoDismissDialogues() {
  if (outcome_ != MissionOutcome::inProgress || pausedForDialogue() ||
      preStepAutoDismissConsumed_)
    return;
  if (session_.tick() < 1u && runner_.elapsedTicks() < 1u)
    return;
  if (runner_.config().autoDialogueDismissDelayTicks == 0u)
    return;
  preStepAutoDismissConsumed_ = true;
  const auto preWorld = buildWorldView();
  auto preDialogues = runner_.advanceAutoDismissDialogues(preWorld);
  if (!preDialogues.empty()) {
    const bool prevPreFow = recordingPreFowIllumination_;
    recordingPreFowIllumination_ = true;
    try {
      session_.batchMutate([&]() {
        for (const auto &act : preDialogues)
          applyAction(act);
      });
    } catch (...) {
      recordingPreFowIllumination_ = prevPreFow;
      throw;
    }
    recordingPreFowIllumination_ = prevPreFow;
    preStepAutoDismissActions_.insert(preStepAutoDismissActions_.end(),
                                      preDialogues.begin(), preDialogues.end());
  }
}

MissionStepReport CampaignMissionSession::step(game::TickInput input) {
  preFowPositionOverrides_.clear();
  MissionStepReport report;
  lastStepPostFowDeployedSlots_.clear();
  if (pausedForDialogue()) {
    if (!preStepAutoDismissActions_.empty()) {
      report.scenarioActions.insert(report.scenarioActions.end(),
                                    preStepAutoDismissActions_.begin(),
                                    preStepAutoDismissActions_.end());
      preStepAutoDismissActions_.clear();
    }
    preStepAutoDismissConsumed_ = false;
    report.simulationTick = session_.tick();
    report.scenarioTick = runner_.elapsedTicks();
    report.pausedForDialogue = true;
    report.pendingDialogueEventId = runner_.pendingDialogueEventId();
    report.outcome = outcome_;
    return report;
  }

  const std::int64_t expBefore = totalExperience_;
  const std::set<std::uint32_t> ingBefore = awardedIngredients_;
  const std::size_t portalsBefore = portals_.size();
  const bool exitedBefore = playerExitedViaPortal();
  const std::size_t rewardsBefore = rewardHistory_.size();
  const std::size_t doorEventsBefore = doorEventHistory_.size();

  activeStepTick_ = session_.continuation().native.tick + 1u;
  advancePortalEntryAnimations();

  // 0. Exact Chaos.exe 0x00440a50 (Brain 0 TaskKind 5, triggerClass = 4):
  //    Advance auto-dismiss SpeechBox dialogues first (matching oracle_observer.c
  //    running before World::Update), then poll ready COMMAND events before creature
  //    scheduling so scripted moves start on the exact tick (e.g. Celtic R4 EVENT_61,
  //    Celtic R6 EVENT_8, Greek R10 EVENT_2->3->4 at t=52).
  std::vector<game::ScenarioAction> preCommandActions;
  if (session_.tick() >= 1u || runner_.elapsedTicks() >= 1u) {
    if (!preStepAutoDismissConsumed_) {
      advancePreStepAutoDismissDialogues();
    }
    if (!preStepAutoDismissActions_.empty()) {
      preCommandActions.insert(preCommandActions.end(),
                               preStepAutoDismissActions_.begin(),
                               preStepAutoDismissActions_.end());
      preStepAutoDismissActions_.clear();
    }
    preStepAutoDismissConsumed_ = false;
    if (!profile_.pe32DualOwnerBrain) {
    const auto preWorld = buildWorldView();
    const auto &preCont = session_.continuation();
    const auto prePollSlots = runner_.snapshot().slots;
    auto brainCmds = runner_.pollBrainCommandEvents(
        preWorld,
        [&](std::string_view name) -> bool {
          const auto *rec = findActor(name);
          if (!rec || rec->exited || rec->slot >= preCont.world.creatures.size())
            return false;
          const auto &cr = preCont.world.creatures[rec->slot];
          return cr.ai.active && cr.ai.health > 0u && cr.ai.behavior != 3u &&
                 cr.ai.behavior != 5u && cr.ai.behavior != 8u &&
                 cr.ai.behavior != 9u && cr.ai.behavior != 11u;
        },
        [&](const assets::ScenarioEvent &ev) -> bool {
          if (!ev.command.commandCharacter || ev.command.commandCharacter->empty())
            return false;
          bool postPauseJustElapsed = false;
          if (const auto ppIt = commandPostPauseResumeTick_.find(ev.id);
              ppIt != commandPostPauseResumeTick_.end()) {
            if (activeStepTick_ < ppIt->second)
              return false;
            postPauseJustElapsed = true;
          }
          const auto *rec = findActor(*ev.command.commandCharacter);
          if (!rec || rec->exited || rec->slot >= preCont.world.creatures.size())
            return false;
          const auto &cr = preCont.world.creatures[rec->slot];
          // Exact Chaos.exe 0x004165de..0x004165f1 (BrainManager::AddCreatureToSquad):
          // creatures with Guard flag (+0x704 != 0) or Mana Sprites (species == 22)
          // are never added to Brain squads and therefore never execute TaskKind 5.
          if (cr.ai.flag704 != 0u || cr.ai.type == 22u)
            return false;
          // Exact Chaos.exe 0x0055d52e..0x0055d54f + 0x00440ac4..0x00440aeb (Brain TaskKind 5):
          // ScriptEvent::Parse sets [ev+0x2ec] = 1 when Interrupt != "True" (i.e. Interrupt = False).
          // When [ev+0x2ec] != 0 (Interrupt = False), skip if 0x0051e470
          // (engaged +0x664 || incoming +0x668 || rangedLatch +0x164) is nonzero
          // OR creature->recent80d (+0x80d != 0) is set.
          const bool interruptible = ev.dialogue.interrupt.value_or(true);
          if (!interruptible) {
            if (cr.ai.engaged != 0u || cr.ai.incoming != 0u ||
                cr.ai.readiness != 0u || cr.ai.recent > 0u) {
              return false;
            }
          }
          // Exact Chaos.exe 0x00440b01..0x004413dc (Brain TaskKind 5):
          // resolve destination, snap via FindNearestWalkable (0x004f5230),
          // and require a walkable regional path from actor->region to destRegion
          // (e.g. blocks Ungthur inside closed MV14 Door in Medieval R14 EVENT_32).
          const bool canFly =
              (cr.ai.type < profile_.native.types.size() &&
               profile_.native.types[cr.ai.type].canFly) ||
              cr.flag104 != 0u || cr.ai.flying != 0u;
          std::optional<cs::model::Cell> destCell;
          if (ev.command.destinationType) {
            const std::string dt = asciiLower(trim(*ev.command.destinationType));
            if (dt == "artefact" && ev.command.commandArtefact.has_value()) {
              const std::uint32_t wantType =
                  static_cast<std::uint32_t>(*ev.command.commandArtefact);
              for (const auto &obj : preCont.native.worldObjects) {
                if (obj.active && obj.objectType == wantType) {
                  destCell = obj.position;
                  break;
                }
              }
              if (!destCell)
                return false;
            } else if (dt == "location" && ev.command.destinationLocation &&
                       !ev.command.destinationLocation->empty()) {
              const auto center =
                  runner_.areas().centerOf(*ev.command.destinationLocation);
              if (!center)
                return false;
              const cs::model::Cell arenaGoal = config_.coordTransform.toArena(
                  *center, preCont.world.dimensions.z);
              const auto stand =
                  findLegalStandNear(preCont, cr, arenaGoal, canFly);
              if (!stand)
                return false;
              if (!ev.conditions.notAtLocation.value_or(false) &&
                  !postPauseJustElapsed) {
                if (*stand == cr.ai.position ||
                    runner_.areas().contains(
                        *ev.command.destinationLocation,
                        config_.coordTransform.toScript(cr.ai.position),
                        /*strictZ=*/false)) {
                  return false;
                }
              }
              destCell = *stand;
            } else if (dt == "character" && ev.command.destinationCharacter &&
                       !ev.command.destinationCharacter->empty()) {
              const auto *targetRec = findActor(*ev.command.destinationCharacter);
              if (!targetRec || targetRec->exited ||
                  targetRec->slot >= preCont.world.creatures.size() ||
                  !isLiving(preCont.world.creatures[targetRec->slot])) {
                return false;
              }
              const auto &tcr = preCont.world.creatures[targetRec->slot];
              const auto stand =
                  findLegalStandNear(preCont, cr, tcr.ai.position, canFly);
              destCell = stand ? *stand : tcr.ai.position;
            }
          }
          if (destCell && !(*destCell == cr.ai.position) && !canFly) {
            // Exact bounded ground-connectivity check (Chaos.exe 0x00440eb9..0x004413dc):
            // if a ground actor is sealed inside a small closed enclosure (e.g. Ungthur
            // behind closed MV14 Door in Medieval R14 EVENT_32), BFS exhausts the room
            // without reaching destCell; open-world actors hit the 64-tile cap immediately.
            cs::NativeCreatureGeometry geom(
                const_cast<cs::Continuation &>(preCont), profile_.native);
            const auto dims = preCont.world.dimensions;
            auto cellKey = [&](const cs::model::Cell &q) -> std::int64_t {
              return (std::int64_t(q.z) * std::int64_t(dims.y) + std::int64_t(q.y)) *
                         std::int64_t(dims.x) +
                     std::int64_t(q.x);
            };
            std::vector<cs::model::Cell> bfsQueue;
            bfsQueue.reserve(64u);
            std::set<std::int64_t> visited;
            bfsQueue.push_back(cr.ai.position);
            visited.insert(cellKey(cr.ai.position));
            bool reachedOrOpen = false;
            for (std::size_t qi = 0u; qi < bfsQueue.size(); ++qi) {
              const auto cur = bfsQueue[qi];
              const int cdx = std::min(std::abs(cur.x - destCell->x),
                                       dims.x - std::abs(cur.x - destCell->x));
              const int cdy = std::min(std::abs(cur.y - destCell->y),
                                       dims.y - std::abs(cur.y - destCell->y));
              if (std::max(cdx, cdy) <= 1 && std::abs(cur.z - destCell->z) <= 2) {
                reachedOrOpen = true;
                break;
              }
              if (visited.size() >= 64u) {
                reachedOrOpen = true;
                break;
              }
              for (int dy = -1; dy <= 1 && !reachedOrOpen; ++dy) {
                for (int dx = -1; dx <= 1 && !reachedOrOpen; ++dx) {
                  if (dx == 0 && dy == 0)
                    continue;
                  const int nx = (cur.x + dx + dims.x) % dims.x;
                  const int ny = (cur.y + dy + dims.y) % dims.y;
                  for (int dz : {0, 1, -1}) {
                    const int nz = cur.z + dz;
                    if (nz < 1 || nz >= dims.z - 1)
                      continue;
                    const cs::model::Cell nxt{nx, ny, nz};
                    const auto k = cellKey(nxt);
                    if (visited.count(k) != 0u)
                      continue;
                    if (geom.legal(cr, nxt) && geom.ground(cr, nxt)) {
                      visited.insert(k);
                      bfsQueue.push_back(nxt);
                      if (visited.size() >= 64u) {
                        reachedOrOpen = true;
                        break;
                      }
                      break;
                    }
                  }
                }
              }
            }
            if (!reachedOrOpen)
              return false;
          }
          return true;
        });
    // Exact Chaos.exe 0x00441702..0x00441719 (TaskKind5::Init): when a COMMAND
    // event with PrePause > 0 activates into PrePause, Chaos.exe unconditionally
    // calls Creature::Reset(CommandCharacter) (0x0050ab30), clearing even stun.
    {
      const auto postPollSlots = runner_.snapshot().slots;
      const auto &evList = runner_.script().events;
      for (std::size_t ei = 0u;
           ei < evList.size() && ei < prePollSlots.size() && ei < postPollSlots.size();
           ++ei) {
        if (evList[ei].type == assets::ScenarioEventType::command &&
            prePollSlots[ei].prePauseRemaining < 0 &&
            postPollSlots[ei].prePauseRemaining > 0 &&
            evList[ei].command.commandCharacter &&
            !evList[ei].command.commandCharacter->empty()) {
          if (const auto *cmdActor = findActor(*evList[ei].command.commandCharacter);
              cmdActor && !cmdActor->exited) {
            const unsigned resetSlot = cmdActor->slot;
            session_.mutateWithCommands(
                [resetSlot](cs::Continuation &mut,
                            cs::model::OwnedCreatureCommands &commands) {
                  if (resetSlot < mut.world.creatures.size() &&
                      isLiving(mut.world.creatures[resetSlot])) {
                    commands.reset(mut.world.creatures[resetSlot]);
                  }
                });
          }
        }
      }
    }
    if (!brainCmds.empty()) {
      session_.batchMutate([&]() {
        for (const auto &act : brainCmds)
          applyAction(act);
      });
      preCommandActions.insert(preCommandActions.end(), brainCmds.begin(),
                               brainCmds.end());
    }
    } // !profile_.pe32DualOwnerBrain
  }

  // Exact Chaos.exe Phase 11 (0x0046b5a2..0x0046b5e3 BrainManager::Update ->
  // TaskKind5::Update): runs strictly BEFORE Phase 18 Creature::Update so
  // arrival Creature::Reset starts its idle anim on this tick (e.g. Medieval_R12
  // Pellinore t=580 -> t=590), and BEFORE Phase 24 EVT Script VM so same-tick
  // Complete1 dialogue chains (e.g. Greek_R10 EVENT_4 -> EVENT_5 at t=125) arm
  // on the completion tick. Newly polled COMMANDs created on activeStepTick_
  // are skipped until the following tick.
  advancePendingInteractions(activeStepTick_);

  // Record pre-tick health for every living actor so synchronous Death Portals
  // (0x00514a9b -> 0x0056c290 -> 0x005699ba) preserve exact pre-fatal HP, and
  // sync strategyGuard (+0x8e5) for actors with an active (state == 1) COMMAND
  // event so StrategicCreatureWork (0x005234da) does not hijack them.
  {
    const auto &preStepC = session_.continuation();
    preStepCreatureTargets_.resize(preStepC.world.creatures.size());
    for (std::size_t si = 0u; si < preStepC.world.creatures.size(); ++si) {
      const auto &cr = preStepC.world.creatures[si];
      preStepCreatureTargets_[si] = isLiving(cr) ? cr.ai.target : -1;
    }
    bool anyGuardChanged = false;
    bool anyFlag8e5Changed = false;
    const bool trackFlag8e5 =
        preStepC.native.ownerSources && preStepC.native.ownerSources->expandedPool;
    for (auto &b : actors_) {
      if (!b.exited && b.slot < preStepC.world.creatures.size() &&
          isLiving(preStepC.world.creatures[b.slot])) {
        b.prevHealth = preStepC.world.creatures[b.slot].ai.health;
        b.prevTarget = preStepC.world.creatures[b.slot].ai.target;
        const std::uint8_t wantGuard =
            runner_.hasActiveCommandEventForCharacter(b.name) ? 1u : 0u;
        if (b.slot < preStepC.execution.size() &&
            preStepC.execution[b.slot].strategyGuard != wantGuard) {
          anyGuardChanged = true;
        }
        if (trackFlag8e5 &&
            b.slot < preStepC.native.ownerSources->storage.sources.actorFlag8e5.size()) {
          const unsigned want8e5 =
              runner_.hasPendingCommandForCharacter(b.name) ? 1u : 0u;
          if (preStepC.native.ownerSources->storage.sources.actorFlag8e5[b.slot] !=
              want8e5) {
            anyFlag8e5Changed = true;
          }
        }
      } else {
        b.prevHealth = 0u;
        b.prevTarget = -1;
      }
    }
    if (anyGuardChanged || anyFlag8e5Changed) {
      session_.mutate([&](cs::Continuation &mut) {
        for (const auto &b : actors_) {
          if (b.exited || b.slot >= mut.world.creatures.size() ||
              b.slot >= mut.execution.size() || !isLiving(mut.world.creatures[b.slot])) {
            continue;
          }
          if (anyGuardChanged) {
            mut.execution[b.slot].strategyGuard =
                runner_.hasActiveCommandEventForCharacter(b.name) ? 1u : 0u;
          }
          if (anyFlag8e5Changed && mut.native.ownerSources &&
              b.slot < mut.native.ownerSources->storage.sources.actorFlag8e5.size()) {
            mut.native.ownerSources->storage.sources.actorFlag8e5[b.slot] =
                runner_.hasPendingCommandForCharacter(b.name) ? 1u : 0u;
          }
        }
        if (anyFlag8e5Changed && mut.native.ownerSources)
          cs::updateNativeWorldPlannerSources(mut);
      });
    }
  }

  // 1. Advance live native simulation (Phases 1..19 & Phase 23 post-creature/spell FOW).
  //    Hook mid-tick TriggerLocation DIALOGUE events (Chaos.exe 0x005121c0 -> 0x00564e90(1))
  //    right after creature movement and before scheduleCreatures so Hermes departures
  //    (e.g. Celtic_R9 EVENT_31 at t=710) compute their route and start flying on the same tick.
  std::vector<game::ScenarioAction> midTickTriggerActions;
  if (session_.tick() >= 1u || runner_.elapsedTicks() >= 1u) {
    session_.setPostMaintainHook([&]() {
      const auto midWorld = buildWorldView();
      auto trigDlgs = runner_.pollTriggerLocationDialogues(midWorld);
      if (trigDlgs.empty())
        return;
      const auto *hermesBefore = findActor("Hermes");
      const bool hermesWasAlive =
          hermesBefore && !hermesBefore->exited &&
          hermesBefore->slot < session_.continuation().world.creatures.size() &&
          isLiving(session_.continuation().world.creatures[hermesBefore->slot]);
      const bool prevPreFow = recordingPreFowIllumination_;
      recordingPreFowIllumination_ = true;
      try {
        for (const auto &act : trigDlgs)
          applyAction(act);
      } catch (...) {
        recordingPreFowIllumination_ = prevPreFow;
        throw;
      }
      recordingPreFowIllumination_ = prevPreFow;
      if (!hermesWasAlive) {
        if (const auto *hermesAfter = findActor("Hermes");
            hermesAfter && !hermesAfter->exited) {
          session_.mutate([&](cs::Continuation &mut) {
            if (hermesAfter->slot < mut.maintenance.size() &&
                mut.maintenance[hermesAfter->slot].status8cd > 1) {
              --mut.maintenance[hermesAfter->slot].status8cd;
            }
          });
        }
      }
      midTickTriggerActions.insert(midTickTriggerActions.end(), trigDlgs.begin(),
                                   trigDlgs.end());
    });
  }
  Pe32DualBrainCommandBridge cmdBridge;
  Pe32DualBrainScriptCastBridge scriptCastBridge;
  std::vector<game::ScenarioAction> brainCommandActions;
  std::optional<game::ScenarioWorldView> preBrainWorld;
  auto actorNameForSlot = [&](unsigned slot) -> std::string {
    for (const auto &b : actors_) {
      if (!b.exited && b.slot == slot)
        return b.name;
    }
    return {};
  };
  if (profile_.pe32DualOwnerBrain) {
    preBrainWorld = buildWorldView();
    cmdBridge.canInteract = [&](unsigned actorSlot) -> bool {
      const std::string name = actorNameForSlot(actorSlot);
      if (name.empty())
        return false;
      const auto &curC = session_.continuation();
      if (actorSlot >= curC.world.creatures.size())
        return false;
      const auto &cr = curC.world.creatures[actorSlot];
      if (cr.ai.flag704 != 0u || cr.ai.type == 22u)
        return false;
      for (const auto &pi : pendingInteractions_) {
        if (eqIgnoreCase(pi.actorName, name))
          return false;
      }
      if (!runner_.hasPendingCommandForCharacter(name))
        return false;
      if (preBrainWorld &&
          (!commandPostPauseResumeTick_.empty() ||
           !preservedContinuousCommandEventIds_.empty())) {
        const auto ready = runner_.readyBrainCommandEventIndices(*preBrainWorld, name);
        bool anyUnblocked = false;
        for (const std::size_t evIdx : ready) {
          const auto &ev = runner_.script().events[evIdx];
          if (preservedContinuousCommandEventIds_.count(ev.id) != 0u)
            continue;
          if (const auto ppIt = commandPostPauseResumeTick_.find(ev.id);
              ppIt != commandPostPauseResumeTick_.end() &&
              curC.native.tick < ppIt->second) {
            continue;
          }
          anyUnblocked = true;
          break;
        }
        if (!anyUnblocked)
          return false;
      }
      return true;
    };
    cmdBridge.nextCandidate = [&](const cs::Continuation &curC,
                                  unsigned actorSlot, int, int &budget,
                                  const auto &search, std::size_t &cursor,
                                  cs::model::CampaignCandidateProbe &probe,
                                  int &cap)
        -> std::optional<Pe32DualBrainCommandCandidate> {
      const std::string name = actorNameForSlot(actorSlot);
      if (name.empty() || budget < 0 || !preBrainWorld)
        return std::nullopt;
      if (actorSlot >= curC.world.creatures.size())
        return std::nullopt;
      const auto &cr = curC.world.creatures[actorSlot];
      if (!isLiving(cr) || cr.region < 0 || cr.ai.flag704 != 0u || cr.ai.type == 22u)
        return std::nullopt;
      for (const auto &pi : pendingInteractions_) {
        if (eqIgnoreCase(pi.actorName, name))
          return std::nullopt;
      }
      const auto ready = runner_.readyBrainCommandEventIndices(*preBrainWorld, name);
      const bool canFly =
          (cr.ai.type < profile_.native.types.size() &&
           profile_.native.types[cr.ai.type].canFly) ||
          cr.flag104 != 0u || cr.ai.flying != 0u;
      const auto dims = curC.world.dimensions;
      auto nearestRegion = [&](const cs::model::Cell &pos) -> int {
        int best = -1;
        int bestDist = std::numeric_limits<int>::max();
        for (std::size_t r = 0u; r < curC.native.regions.size(); ++r) {
          int dx = std::abs(pos.x - curC.native.regions[r].position.x);
          int dy = std::abs(pos.y - curC.native.regions[r].position.y);
          if (dims.x > 0)
            dx = std::min(dx, dims.x - dx);
          if (dims.y > 0)
            dy = std::min(dy, dims.y - dy);
          const int dz = pos.z - curC.native.regions[r].position.z;
          const int d = dx * dx + dy * dy + dz * dz;
          if (d < bestDist) {
            bestDist = d;
            best = int(r);
          }
        }
        return best;
      };
      for (; cursor < ready.size(); ++cursor) {
        const std::size_t evIdx = ready[cursor];
        const auto &ev = runner_.script().events[evIdx];
        if (preservedContinuousCommandEventIds_.count(ev.id) != 0u)
          continue;
        if (const auto ppIt = commandPostPauseResumeTick_.find(ev.id);
            ppIt != commandPostPauseResumeTick_.end() &&
            curC.native.tick < ppIt->second) {
          continue;
        }
        const bool interruptible = ev.dialogue.interrupt.value_or(true);
        if (!interruptible) {
          if (cr.ai.engaged != 0u || cr.ai.incoming != 0u ||
              cr.ai.readiness != 0u || cr.ai.recent > 0u) {
            continue;
          }
        }
        std::optional<cs::model::Cell> goal;
        if (ev.command.destinationType) {
          const std::string dt = asciiLower(trim(*ev.command.destinationType));
          if (dt == "location" && ev.command.destinationLocation &&
              !ev.command.destinationLocation->empty()) {
            if (const auto center =
                    runner_.areas().centerOf(*ev.command.destinationLocation)) {
              const cs::model::Cell arenaGoal =
                  config_.coordTransform.toArena(*center, dims.z);
              cs::NativeCreatureGeometry geom(
                  const_cast<cs::Continuation &>(curC), profile_.native);
              if (arenaGoal.x >= 0 && arenaGoal.x < dims.x &&
                  arenaGoal.y >= 0 && arenaGoal.y < dims.y &&
                  arenaGoal.z >= 0 && arenaGoal.z < dims.z &&
                  geom.legal(cr, arenaGoal) &&
                  (canFly || geom.ground(cr, arenaGoal))) {
                goal = arenaGoal;
              } else {
                if (!canFly && arenaGoal.x >= 0 && arenaGoal.x < dims.x &&
                    arenaGoal.y >= 0 && arenaGoal.y < dims.y) {
                  for (int tz = std::min(arenaGoal.z - 1, dims.z - 1); tz >= 0; --tz) {
                    const cs::model::Cell dropCell{arenaGoal.x, arenaGoal.y, tz};
                    if (geom.legal(cr, dropCell) && geom.ground(cr, dropCell)) {
                      goal = dropCell;
                      break;
                    }
                  }
                }
                if (!goal) {
                  const auto stand =
                      findLegalStandNear(curC, cr, arenaGoal, canFly);
                  goal = stand ? *stand : arenaGoal;
                }
              }
            }
          } else if (dt == "character" && ev.command.destinationCharacter &&
                     !ev.command.destinationCharacter->empty()) {
            if (const auto *tgt = findActor(*ev.command.destinationCharacter);
                tgt && !tgt->exited && tgt->slot < curC.world.creatures.size() &&
                isLiving(curC.world.creatures[tgt->slot])) {
              // Exact Chaos.exe 0x00440d00 (owner_campaign_interaction.cpp:54..61):
              // offset target cell by +/-1 toward actor along X and Y, then snap to ground.
              const auto &tcr = curC.world.creatures[tgt->slot];
              auto towardActor = [](int targetCoord, int actorCoord, int extent) {
                if (extent <= 0)
                  return targetCoord;
                const bool ahead =
                    targetCoord < actorCoord
                        ? (std::uint32_t(actorCoord - targetCoord) < unsigned(extent))
                        : (std::uint32_t(targetCoord - actorCoord) >= unsigned(extent));
                int v = (targetCoord + (ahead ? 1 : -1)) % extent;
                return v < 0 ? v + extent : v;
              };
              const cs::model::Cell charGoal{
                  towardActor(tcr.ai.position.x, cr.ai.position.x, dims.x),
                  towardActor(tcr.ai.position.y, cr.ai.position.y, dims.y),
                  tcr.ai.position.z};
              cs::NativeCreatureGeometry geom(
                  const_cast<cs::Continuation &>(curC), profile_.native);
              if (charGoal.x >= 0 && charGoal.x < dims.x &&
                  charGoal.y >= 0 && charGoal.y < dims.y &&
                  charGoal.z >= 0 && charGoal.z < dims.z &&
                  geom.legal(cr, charGoal) &&
                  (canFly || geom.ground(cr, charGoal))) {
                goal = charGoal;
              } else {
                if (!canFly && charGoal.x >= 0 && charGoal.x < dims.x &&
                    charGoal.y >= 0 && charGoal.y < dims.y) {
                  for (int tz = std::min(charGoal.z - 1, dims.z - 1); tz >= 0; --tz) {
                    const cs::model::Cell dropCell{charGoal.x, charGoal.y, tz};
                    if (geom.legal(cr, dropCell) && geom.ground(cr, dropCell)) {
                      goal = dropCell;
                      break;
                    }
                  }
                }
                if (!goal) {
                  const auto stand =
                      findLegalStandNear(curC, cr, charGoal, canFly);
                  goal = stand ? *stand : charGoal;
                }
              }
            }
          } else if (dt == "artefact" && ev.command.commandArtefact.has_value()) {
            const std::uint32_t wantType =
                static_cast<std::uint32_t>(*ev.command.commandArtefact);
            for (const auto &obj : curC.native.worldObjects) {
              if (obj.active && obj.objectType == wantType) {
                goal = obj.position;
                break;
              }
            }
          }
        }
        if (!goal)
          continue;
        const int destReg = nearestRegion(*goal);
        if (destReg < 0)
          continue;
        const bool resetSearch = !probe.started;
        if (resetSearch)
          probe.remaining = cap;
        const int grant = std::min(budget, probe.remaining);
        constexpr double kScale = 0x1.99999ap-3;
        const int expansions = int(grant / kScale);
        const auto path =
            search(actorSlot, cr.region, destReg, expansions, resetSearch, probe.search);
        const int refund =
            path.unspent > 0 ? int(std::max(1.0, path.unspent * kScale))
                             : path.unspent;
        probe.remaining = probe.remaining - grant + refund;
        budget = budget - grant + refund;
        probe.started = true;
        if (budget <= 0)
          return std::nullopt;
        probe = {};
        if (!path.reached || path.unspent <= 0) {
          cap = 100;
          continue;
        }
        const int spd = std::max(
            1, cs::nativeOwnerPlannerActor(curC, profile_.native, actorSlot).speed);
        const int travel =
            int((((std::uint32_t(path.cost) >> 2) * 9u) << 7) / unsigned(spd));
        Pe32DualBrainCommandCandidate cand;
        cand.eventIndex = evIdx;
        cand.eventId = ev.id;
        cand.actorSlot = actorSlot;
        cand.destination = *goal;
        cand.duration = travel + 75;
        const int rating = ev.command.rating.value_or(100);
        cand.score = rating > 0 ? std::clamp(float(rating) / 100.0f, -1.0f, 1.0f) : 0.0f;
        cand.prePause = std::max(0, ev.prePause.value_or(0));
        cand.postPause = std::max(0, ev.postPause.value_or(0));
        ++cursor;
        cap = 150;
        return cand;
      }
      return std::nullopt;
    };
    cmdBridge.installCommand = [&](const Pe32DualBrainCommandCandidate &cand,
                                   int, cs::Continuation &mut,
                                   cs::model::OwnedCreatureCommands &commands) -> int {
      if (preBrainWorld) {
        if (auto act = runner_.activateBrainCommandEvent(cand.eventIndex, *preBrainWorld)) {
          brainCommandActions.push_back(std::move(*act));
        }
      }
      int motion = 0;
      if (cand.actorSlot < mut.world.creatures.size() &&
          isLiving(mut.world.creatures[cand.actorSlot])) {
        auto &a = mut.world.creatures[cand.actorSlot];
        if (cand.prePause > 0)
          commands.reset(a);
        else
          commands.move(a, cand.destination);
        // Exact Chaos.exe 0x0044166e..0x004416bb (owner_campaign_interaction.cpp:259):
        // update roamHome (+0xbcf..+0xbd7) when the actor belongs to a wizardless
        // army (0x0051e790) or has flag704 (+0x704) != 0.
        const bool hasOwnerWizard =
            a.ai.owner >= 0 && a.ai.owner < 8 &&
            std::any_of(mut.world.creatures.begin(), mut.world.creatures.end(),
                        [&](const auto &cr) {
                          return isLiving(cr) && cr.ai.owner == a.ai.owner &&
                                 cs::model::isWizardKind(cr.ai.kind) &&
                                 cr.block7c == 0u;
                        });
        if ((!hasOwnerWizard || a.ai.flag704 != 0u) &&
            cand.actorSlot < mut.execution.size()) {
          mut.execution[cand.actorSlot].roamHome = cand.destination;
        }
        // Exact Chaos.exe 0x00441748 (owner_campaign_interaction.cpp:274):
        // if actor is currently in action 2 (moving), add 0x1200 / motionSpeed.
        if (a.ai.action == 2u) {
          int motionSpeed = 0;
          if (const auto ovIt = mut.native.actorMotionOverrides.find(cand.actorSlot);
              ovIt != mut.native.actorMotionOverrides.end() &&
              ovIt->second.routeCostFactor > 0) {
            motionSpeed = ovIt->second.routeCostFactor;
          } else if (a.ai.type < profile_.native.types.size()) {
            motionSpeed = profile_.native.types[a.ai.type].routeCostFactor;
          }
          if (motionSpeed > 0)
            motion = 0x1200 / motionSpeed;
        }
      }
      int delay = cand.postPause;
      if (delay == 0 && cand.deferredCompletion)
        delay = 40;
      delay += cand.prePause;
      return std::max(1, cand.duration + motion + 50 + delay);
    };
    cmdBridge.executeCommand = [&](Pe32DualBrainCommandCandidate &cand,
                                   int tick, int &delay, int &lastTick,
                                   cs::Continuation &mut,
                                   cs::model::OwnedCreatureCommands &commands) -> bool {
      if (cand.actorSlot >= mut.world.creatures.size() ||
          !isLiving(mut.world.creatures[cand.actorSlot])) {
        return false;
      }
      auto &a = mut.world.creatures[cand.actorSlot];
      const int elapsed = (lastTick == -1) ? 1 : std::max(1, tick - lastTick);
      lastTick = tick;
      if (delay < 0) {
        delay += elapsed;
        if (delay >= 0) {
          delay = 0;
          commands.move(a, cand.destination);
        }
        return true;
      }
      if (delay > 0) {
        delay -= elapsed;
        if (delay <= 0) {
          delay = 0;
          (void)runner_.completeActiveCommand(cand.eventId, /*applyPostWait=*/false);
          return false;
        }
        return true;
      }
      const bool periodic = (tick % 20) == 0;
      const auto dims = mut.world.dimensions;
      bool arrived = (a.ai.position == cand.destination && a.ai.action != 2u);
      // Exact Chaos.exe 0x004418d0..0x004419e8 (owner_campaign_interaction.cpp:299..313):
      // on the 20-tick periodic cadence, Character-targeted COMMAND events re-snap
      // the moving target character via Map::FindNearestWalkable (0x004f5230),
      // complete when distance < 10, or update cand.destination + issue move when
      // the target moved >= 10 units from cand.destination.
      if (!arrived && periodic && cand.eventIndex < runner_.script().events.size()) {
        const auto &ev = runner_.script().events[cand.eventIndex];
        if (ev.command.destinationType &&
            asciiLower(trim(*ev.command.destinationType)) == "character" &&
            ev.command.destinationCharacter &&
            !ev.command.destinationCharacter->empty()) {
          if (const auto *tgt = findActor(*ev.command.destinationCharacter);
              tgt && !tgt->exited && tgt->slot < mut.world.creatures.size() &&
              isLiving(mut.world.creatures[tgt->slot])) {
            const auto &tcr = mut.world.creatures[tgt->slot];
            cs::model::Cell goalCell = tcr.ai.position;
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
            cs::NativeCreatureGeometry geom(mut, profile_.native);
            auto mh = geom.movement();
            const auto params =
                reconstruction::creature_movement_parameters(geom.actor(a.ai.slot));
            const auto placed = game::pe32FindNearestValidPlacement(
                pin,
                [&]() { return cs::model::nextRandom(localRng); },
                [&](game::Pe32IntVec3 q) {
                  return mh.check(reconstruction::MovementCheck::check_46b0,
                                  {q.x, q.y, q.z}, params);
                },
                [&](game::Pe32IntVec3 q) {
                  return mh.check(reconstruction::MovementCheck::check_41a0,
                                  {q.x, q.y, q.z}, params);
                },
                [&](game::Pe32IntVec3 q) { return geom.ground(a, {q.x, q.y, q.z}); },
                [&](game::Pe32IntVec3 q) { return geom.cell(a, {q.x, q.y, q.z}); });
            if (placed.found)
              goalCell = cs::model::Cell{placed.cell.x, placed.cell.y, placed.cell.z};
            if (cs::model::creatureDistance(a.ai.position, goalCell, dims) < 10) {
              arrived = true;
              if (a.ai.behavior != 8u)
                commands.reset(a);
            } else if (cs::model::creatureDistance(cand.destination, goalCell, dims) >= 10) {
              cand.destination = goalCell;
              if (a.block7c == 0u && a.block723 == 0u && a.ai.behavior != 11u)
                commands.move(a, cand.destination);
            }
          }
        } else if (a.ai.behavior == 1u && a.ai.action != 2u &&
                   cs::model::creatureDistance(a.ai.position, cand.destination, dims) < 6) {
          arrived = true;
        }
      }
      // Exact Chaos.exe 0x00441a8d..0x00441ce8 (Kind 5 Execute):
      // GiveArtefact COMMAND events bypass the arrival gate on execution,
      // locate CommandArtefact in the giver's inventory, spawn Effect 39
      // (objectTeleport) delivering it to DestinationCharacter, remove it
      // from the giver's inventory, and immediately complete the event.
      const bool giveArtefact =
          cand.eventIndex < runner_.script().events.size() &&
          runner_.script().events[cand.eventIndex].command.giveArtefact.value_or(false);
      if (arrived || giveArtefact) {
        if (giveArtefact && cand.eventIndex < runner_.script().events.size()) {
          const auto &ev = runner_.script().events[cand.eventIndex];
          const int requestedArt = ev.command.commandArtefact.value_or(-1);
          const bool destIsChar =
              ev.command.destinationType &&
              asciiLower(trim(*ev.command.destinationType)) == "character" &&
              ev.command.destinationCharacter &&
              !ev.command.destinationCharacter->empty();
          if (requestedArt >= 0 && destIsChar) {
            if (const auto *rec = findActor(*ev.command.destinationCharacter);
                rec && !rec->exited && rec->slot < mut.world.creatures.size() &&
                isLiving(mut.world.creatures[rec->slot])) {
              for (auto &invSlot : a.inventory) {
                if (invSlot.available &&
                    int(invSlot.kind) == requestedArt) {
                  const unsigned artType = invSlot.kind;
                  const unsigned artMag = invSlot.magnitude;
                  const unsigned artSpell = 0u;
                  const unsigned artCharges = std::max(1u, invSlot.count);
                  invSlot = {};
                  if (a.inventoryCount > 0u)
                    --a.inventoryCount;
                  if (auto *giver = findActorMutable(
                          ev.command.commandCharacter.value_or(""))) {
                    auto ait = std::find(giver->artefacts.begin(),
                                         giver->artefacts.end(), requestedArt);
                    if (ait != giver->artefacts.end())
                      giver->artefacts.erase(ait);
                  }
                  const int recOwner = mut.world.creatures[rec->slot].ai.owner;
                  std::vector<ActiveArtifactPickup> pickups;
                  std::uint64_t nextPickupId = 1u;
                  (void)combat_detail::loadPickupsFromBackend(mut, pickups, nextPickupId);
                  ActiveArtifactPickup pk;
                  pk.id = nextPickupId++;
                  pk.kind = ArtifactPickupKind::objectTeleport;
                  pk.phase = ArtifactPickupPhase::risingOnCarrier;
                  pk.objectType = artType;
                  pk.magnitude = artMag;
                  pk.spellGrant = artSpell;
                  pk.charges = artCharges;
                  pk.carrierSlot = a.ai.slot;
                  pk.wizardSlot = rec->slot;
                  pk.owner = std::clamp(recOwner, 0, 7);
                  if (pickups.size() >= 64u)
                    pickups.erase(pickups.begin());
                  pickups.push_back(pk);
                  combat_detail::savePickupsToBackend(mut, pickups, nextPickupId);
                  if (auto aux = combat_detail::getOrCreateAux(&mut)) {
                    std::lock_guard<std::mutex> lock(combat_detail::auxRegistryMutex());
                    aux->activePickups = pickups;
                    aux->nextPickupId = nextPickupId;
                  }
                  break;
                }
              }
            }
          }
        }
        // Exact Chaos.exe 0x004416b0 + 0x00441ce3 -> 0x00564d60:
        // Kind 5 install zeroes Event.remainingDelay (+0x18) so on arrival
        // CompleteEvent immediately transitions state 1->2 without PostPause.
        delay = cand.postPause + 1;
        (void)runner_.completeActiveCommand(cand.eventId, /*applyPostWait=*/false);
        return !runner_.isCompleted(cand.eventId);
      }
      // Exact owner_campaign_interaction.cpp:120..129 (continueMoving):
      // skip re-issuing move whenever queued destination already matches or actor
      // is movement-locked (transformed, block723, or autonomous retreat behavior 11).
      if (periodic && a.block7c == 0u && a.block723 == 0u && a.ai.behavior != 11u) {
        if (a.ai.behavior == 1u) {
          if (cs::model::creatureDistance(a.ai.position, cand.destination, dims) < 6)
            cand.destination = a.ai.position;
          commands.move(a, cand.destination);
        } else if (!(a.destination == cand.destination)) {
          commands.move(a, cand.destination);
        }
      }
      return true;
    };
    cmdBridge.expireCommand = [&](const Pe32DualBrainCommandCandidate &cand) {
      (void)runner_.abortActiveCommand(cand.eventId);
    };
    scriptCastBridge.candidates =
        [&](const cs::Continuation &curC, unsigned casterSlot)
        -> std::vector<Pe32DualBrainScriptCastCandidate> {
      std::vector<Pe32DualBrainScriptCastCandidate> out;
      if (!preBrainWorld || casterSlot >= curC.world.creatures.size())
        return out;
      const std::string name = actorNameForSlot(casterSlot);
      if (name.empty())
        return out;
      const auto &wiz = curC.world.creatures[casterSlot];
      if (!isLiving(wiz) || !cs::model::isWizardKind(wiz.ai.kind))
        return out;
      const auto dims = curC.world.dimensions;
      const auto ready = runner_.readyBrainCommandEventIndices(*preBrainWorld, name);
      for (const std::size_t evIdx : ready) {
        const auto &ev = runner_.script().events[evIdx];
        if (!ev.command.spellToCast || *ev.command.spellToCast <= 0 ||
            *ev.command.spellToCast >= 104)
          continue;
        if (preservedContinuousCommandEventIds_.count(ev.id) != 0u)
          continue;
        if (const auto ppIt = commandPostPauseResumeTick_.find(ev.id);
            ppIt != commandPostPauseResumeTick_.end() &&
            curC.native.tick < ppIt->second)
          continue;
        Pe32DualBrainScriptCastCandidate sc;
        sc.eventIndex = evIdx;
        sc.eventId = ev.id;
        sc.casterSlot = casterSlot;
        sc.spellId = unsigned(*ev.command.spellToCast);
        sc.stand = wiz.ai.position;
        sc.aim = wiz.ai.position;
        sc.fundCast = ev.deployment.manaBoost.value_or(false);
        const int rating = ev.command.rating.value_or(100);
        sc.priority = rating > 0 ? std::clamp(float(rating) / 100.0f, 0.0f, 1.0f) : 0.0f;
        const std::string spTarget =
            ev.command.spellTarget ? asciiLower(trim(*ev.command.spellTarget)) : "";
        if (ev.command.destinationLocation && !ev.command.destinationLocation->empty()) {
          if (const auto center =
                  runner_.areas().centerOf(*ev.command.destinationLocation)) {
            sc.aim = config_.coordTransform.toArena(*center, dims.z);
            sc.groundTarget = true;
          }
        }
        if (spTarget == "self" || spTarget == "wizard") {
          sc.targetSlot = casterSlot;
          sc.aim = wiz.ai.position;
        } else {
          const std::string tgtName =
              ev.command.targetCharacter && !ev.command.targetCharacter->empty()
                  ? *ev.command.targetCharacter
                  : (ev.command.destinationCharacter &&
                             !ev.command.destinationCharacter->empty()
                         ? *ev.command.destinationCharacter
                         : (spTarget != "character" && spTarget != "location" &&
                                    !spTarget.empty()
                                ? *ev.command.spellTarget
                                : ""));
          if (!tgtName.empty()) {
            if (const auto *tgt = findActor(tgtName);
                tgt && !tgt->exited && tgt->slot < curC.world.creatures.size() &&
                isLiving(curC.world.creatures[tgt->slot])) {
              sc.targetSlot = tgt->slot;
              sc.aim = curC.world.creatures[tgt->slot].ai.position;
            }
          }
        }
        out.push_back(std::move(sc));
      }
      return out;
    };
    scriptCastBridge.completeCast =
        [&](const Pe32DualBrainScriptCastCandidate &cand, cs::Continuation &) {
          if (preBrainWorld) {
            if (auto act = runner_.activateBrainCommandEvent(cand.eventIndex,
                                                             *preBrainWorld)) {
              brainCommandActions.push_back(std::move(*act));
            }
          }
          (void)runner_.completeActiveCommand(cand.eventId, /*applyPostWait=*/false);
        };
    profile_.pe32DualOwnerBrain->commandBridge = &cmdBridge;
    profile_.pe32DualOwnerBrain->scriptCastBridge = &scriptCastBridge;
  }
  try {
    report.simulationEvents = session_.step(input);
  } catch (...) {
    if (profile_.pe32DualOwnerBrain) {
      profile_.pe32DualOwnerBrain->commandBridge = nullptr;
      profile_.pe32DualOwnerBrain->scriptCastBridge = nullptr;
    }
    session_.setPostMaintainHook({});
    throw;
  }
  if (profile_.pe32DualOwnerBrain) {
    profile_.pe32DualOwnerBrain->commandBridge = nullptr;
    profile_.pe32DualOwnerBrain->scriptCastBridge = nullptr;
  }
  if (!brainCommandActions.empty()) {
    preCommandActions.insert(preCommandActions.end(),
                             brainCommandActions.begin(),
                             brainCommandActions.end());
  }
  session_.setPostMaintainHook({});
  syncItemsAndPortals();

  // 2. Phase 19 world-object doors & pre-script victory/defeat evaluation
  //    (0x0046b77f..0x0046b87f), strictly before Phase 24 EVT Script VM.
  if (!doors_.doors().empty()) {
    const auto doorStep = doors_.step(buildDoorActorProbes());
    applyDoorStepResult(doorStep);
  }
  updateMissionOutcome();

  // 3. Phase 24 EVT Script VM (0x0046b90b..0x0046b915): runs LAST in simulation core,
  //    immediately after creatures, spells, world objects/doors, victory check, and FOW.
  if (profile_.pe32DualOwnerBrain) {
    // Exact Chaos.exe 0x00564bbf..0x00564c77 (EventManager::Update): reset orphan
    // active COMMAND events AFTER Phase 11 BrainManager::Update so .sav-restored
    // state==1 COMMAND events (e.g. Celtic_R8 EVENT_163 at t=26) transition 1->0
    // on tick 26 instead of being re-polled during tick 26's Brain 0 pass.
    std::set<std::uint32_t> liveEventIds;
    for (std::uint32_t evId : profile_.pe32DualOwnerBrain->activeCommandEventIds())
      liveEventIds.insert(evId);
    for (std::uint32_t evId : preservedContinuousCommandEventIds_)
      liveEventIds.insert(evId);
    for (const auto &pi : pendingInteractions_) {
      if (pi.eventId != 0u)
        liveEventIds.insert(pi.eventId);
    }
    (void)runner_.resetOrphanActiveCommands(liveEventIds);
  }
  const auto worldView = buildWorldView();
  report.scenarioActions = runner_.step(worldView);
  if (!report.scenarioActions.empty()) {
    session_.batchMutate([&]() {
      for (const auto &act : report.scenarioActions)
        applyAction(act);
    });
  }
  if (!midTickTriggerActions.empty()) {
    report.scenarioActions.insert(report.scenarioActions.begin(),
                                  midTickTriggerActions.begin(),
                                  midTickTriggerActions.end());
  }
  if (!preCommandActions.empty()) {
    report.scenarioActions.insert(report.scenarioActions.begin(),
                                  preCommandActions.begin(),
                                  preCommandActions.end());
  }

  // 4. Chaos.exe 0x0046bb89 -> CreatureManager::UpdateVisibility (0x0052b540):
  //    12-phase staggered visibility scan runs once per tick after creatures,
  //    spells, and Phase 24 EVT Script VM.
  session_.mutate([&](cs::Continuation &cont) {
    if (profile_.pe32DualOwnerBrain)
      profile_.pe32DualOwnerBrain->syncAdmissions(cont);
    cs::updateNativeOwnerVisibility(cont, profile_.native);
    if (cont.native.ownerVisibility && cont.native.wizards &&
        cont.native.wizards->economy.originalRules) {
      for (const auto &cue : cont.native.ownerVisibility->spotterVoiceCues) {
        if (cue.spotterSlot >= 0 &&
            unsigned(cue.spotterSlot) < cont.world.creatures.size()) {
          const auto &spotter = cont.world.creatures[unsigned(cue.spotterSlot)];
          recordSimulationCue(
              cont, {0u, cont.native.tick, SimulationCueKind::effectCue,
                     cue.soundId, unsigned(cue.spotterSlot), 0u,
                     spotter.ai.position});
        }
      }
    }
  });

  syncItemsAndPortals();
  updateMissionOutcome();

  report.simulationTick = session_.tick();
  report.scenarioTick = runner_.elapsedTicks();
  report.pausedForDialogue = pausedForDialogue();
  report.pendingDialogueEventId = runner_.pendingDialogueEventId();
  report.experienceGained = totalExperience_ - expBefore;
  for (std::uint32_t id : awardedIngredients_) {
    if (ingBefore.count(id) == 0)
      report.newlyAwardedIngredients.push_back(id);
  }
  for (std::size_t i = portalsBefore; i < portals_.size(); ++i)
    report.newlyOpenedPortals.push_back(portals_[i].eventId);
  report.playerExitedPortal = !exitedBefore && playerExitedViaPortal();
  for (std::size_t i = rewardsBefore; i < rewardHistory_.size(); ++i)
    report.rewards.push_back(rewardHistory_[i]);
  for (std::size_t i = doorEventsBefore; i < doorEventHistory_.size(); ++i)
    report.doorEvents.push_back(doorEventHistory_[i]);
  report.outcome = outcome_;
  return report;
}

std::set<std::string> CampaignMissionSession::permanentlyDeadCharacters() const {
  std::set<std::string> out;
  for (const auto &name : config_.deadCampaignCharacters) {
    const std::string low = asciiLower(trim(name));
    if (!low.empty())
      out.insert(low);
  }
  const std::string playerLow = asciiLower(trim(config_.playerName));
  const auto &c = session_.continuation();
  for (const auto &b : actors_) {
    const std::string low = asciiLower(trim(b.name));
    if (low.empty() || low == playerLow || b.exited || b.temporary)
      continue;
    bool alive = false;
    if (b.slot < c.world.creatures.size() &&
        (b.slot >= c.generations.size() || c.generations[b.slot] == b.generation)) {
      alive = isLiving(c.world.creatures[b.slot]);
    }
    if (!alive)
      out.insert(low);
  }
  return out;
}

std::set<std::int32_t> CampaignMissionSession::activeScriptFlags() const {
  std::set<std::int32_t> out;
  for (std::int32_t f = 0; f < static_cast<std::int32_t>(game::simulation::kPe32EvtFlagArraySize);
       ++f) {
    if (runner_.hasFlag(f))
      out.insert(f);
  }
  return out;
}

void CampaignMissionSession::collectBattleObservations(
    std::vector<std::uint32_t> &observedSpecies,
    std::vector<std::uint32_t> &observedSpells,
    std::vector<std::uint32_t> &observedArtifacts) const {
  std::set<std::uint32_t> spSet(observedSpecies.begin(), observedSpecies.end());
  std::set<std::uint32_t> spellSet(observedSpells.begin(), observedSpells.end());
  std::set<std::uint32_t> artSet(observedArtifacts.begin(), observedArtifacts.end());

  const auto &c = session_.continuation();
  for (const auto &cr : c.world.creatures) {
    const bool present = cr.ai.active ||
                         (cr.ai.position.x != 0 || cr.ai.position.y != 0 || cr.ai.position.z != 0);
    if (present && cr.ai.type >= 1u && cr.ai.type <= 23u)
      spSet.insert(cr.ai.type);
    if (present) {
      for (const auto &inv : cr.inventory) {
        if (inv.available && inv.kind >= 21u && inv.kind < 97u)
          artSet.insert(inv.kind);
      }
    }
  }
  for (const auto &obj : c.native.worldObjects) {
    if (obj.objectType >= 21u && obj.objectType < 97u)
      artSet.insert(obj.objectType);
  }
  for (std::int32_t item : gainedItems_) {
    if (item >= 21 && item < 97)
      artSet.insert(static_cast<std::uint32_t>(item));
  }
  for (std::int32_t item : pickedUpArtefacts_) {
    if (item >= 21 && item < 97)
      artSet.insert(static_cast<std::uint32_t>(item));
  }
  for (std::int32_t item : usedArtefacts_) {
    if (item >= 21 && item < 97)
      artSet.insert(static_cast<std::uint32_t>(item));
  }
  if (c.native.wizards) {
    for (const auto &ef : c.native.wizards->effects) {
      if (ef.active && ef.spell > 0u && ef.spell <= 103u)
        spellSet.insert(ef.spell);
    }
  }
  for (const auto &ev : runner_.script().events) {
    if (!ev.valid || !runner_.isCompleted(ev.id))
      continue;
    if (ev.type == assets::ScenarioEventType::deployment && ev.deployment.creatureType &&
        *ev.deployment.creatureType >= 1 && *ev.deployment.creatureType <= 23) {
      spSet.insert(static_cast<std::uint32_t>(*ev.deployment.creatureType));
    }
    if (ev.type == assets::ScenarioEventType::trap && ev.trap.trapSpell &&
        *ev.trap.trapSpell > 0 && *ev.trap.trapSpell <= 103) {
      spellSet.insert(static_cast<std::uint32_t>(*ev.trap.trapSpell));
    }
    if (ev.type == assets::ScenarioEventType::command && ev.command.spellToCast &&
        *ev.command.spellToCast > 0 && *ev.command.spellToCast <= 103) {
      spellSet.insert(static_cast<std::uint32_t>(*ev.command.spellToCast));
    }
  }

  observedSpecies.assign(spSet.begin(), spSet.end());
  observedSpells.assign(spellSet.begin(), spellSet.end());
  observedArtifacts.assign(artSet.begin(), artSet.end());
}

} // namespace mnm::encounter
