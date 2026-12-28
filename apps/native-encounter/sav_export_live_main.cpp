#include "campaign_mission.hpp"
#include "../../assets/persistence.hpp"
#include "../../assets/save_roundtrip.hpp"
#include "../../assets/save_world.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

namespace assets = mnm::assets;
namespace enc = mnm::encounter;
namespace cs = mnm::command_session;

bool readFileBytes(const std::string &path, assets::Bytes &out) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return false;
  in.seekg(0, std::ios::end);
  const auto sz = in.tellg();
  if (sz < 0)
    return false;
  in.seekg(0, std::ios::beg);
  out.resize(static_cast<std::size_t>(sz));
  if (sz > 0)
    in.read(reinterpret_cast<char *>(out.data()), sz);
  return bool(in);
}

bool writeFileBytes(const std::string &path, const assets::Bytes &data) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out)
    return false;
  if (!data.empty())
    out.write(reinterpret_cast<const char *>(data.data()),
              static_cast<std::streamsize>(data.size()));
  return bool(out);
}

} // namespace

int main(int argc, char **argv) {
  std::string installDir;
  std::string realm = "Celtic";
  int regionId = 1;
  int difficulty = 1;
  std::string loadSavPath;
  std::string outSavPath;
  unsigned seed = 42001u;
  unsigned ticks = 20u;
  std::optional<std::array<int, 3>> movePlayerCell;
  unsigned moveAtTick = 2u;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--install" && i + 1 < argc) {
      installDir = argv[++i];
    } else if (arg == "--realm" && i + 1 < argc) {
      realm = argv[++i];
    } else if (arg == "--region" && i + 1 < argc) {
      regionId = std::atoi(argv[++i]);
    } else if (arg == "--difficulty" && i + 1 < argc) {
      difficulty = std::atoi(argv[++i]);
    } else if (arg == "--load-sav" && i + 1 < argc) {
      loadSavPath = argv[++i];
    } else if (arg == "--out" && i + 1 < argc) {
      outSavPath = argv[++i];
    } else if (arg == "--seed" && i + 1 < argc) {
      seed = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
    } else if (arg == "--ticks" && i + 1 < argc) {
      ticks = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
    } else if (arg == "--move-player" && i + 3 < argc) {
      movePlayerCell = {std::atoi(argv[++i]), std::atoi(argv[++i]), std::atoi(argv[++i])};
    } else if (arg == "--move-tick" && i + 1 < argc) {
      moveAtTick = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
    } else {
      std::cerr << "Unknown argument: " << arg << "\n";
      return 2;
    }
  }

  if (installDir.empty() || loadSavPath.empty() || outSavPath.empty()) {
    std::cerr << "Usage: native-sav-export-live --install <dir> --realm R --region N "
                 "--load-sav <in.sav> --out <out.sav> [--difficulty D] [--seed S] "
                 "[--ticks K] [--move-player x y z] [--move-tick T]\n";
    return 2;
  }

  assets::Bytes packedIn;
  if (!readFileBytes(loadSavPath, packedIn)) {
    std::cerr << "Failed to read .sav: " << loadSavPath << "\n";
    return 1;
  }
  auto unpacked = assets::decodePackedContainer(packedIn, {}, assets::ContainerTransform::noCdSave);
  if (const auto *e = std::get_if<assets::PersistenceError>(&unpacked)) {
    std::cerr << "decodePackedContainer failed: " << e->detail << "\n";
    return 1;
  }
  const auto &container = std::get<assets::PackedContainer>(unpacked);
  auto decodedSave = assets::decodeSavedGame(container.decoded);
  if (const auto *e = std::get_if<assets::PersistenceError>(&decodedSave)) {
    std::cerr << "decodeSavedGame failed: " << e->detail << "\n";
    return 1;
  }
  assets::SavedGame save = std::get<assets::SavedGame>(decodedSave);
  auto decodedWorld = assets::decodeSavedWorld(save);
  if (const auto *e = std::get_if<assets::PersistenceError>(&decodedWorld)) {
    std::cerr << "decodeSavedWorld failed: " << e->detail << "\n";
    return 1;
  }
  auto savedWorld = std::get<assets::SavedWorld>(decodedWorld);
  auto decodedCampaign = assets::decodeSavedCampaign(save);
  if (const auto *e = std::get_if<assets::PersistenceError>(&decodedCampaign)) {
    std::cerr << "decodeSavedCampaign failed: " << e->detail << "\n";
    return 1;
  }
  const auto &savedCampaign = std::get<assets::SavedCampaignProgress>(decodedCampaign);

  enc::InstalledMissionLoadOptions opts;
  opts.realm = realm;
  opts.regionId = regionId;
  opts.difficulty = difficulty;
  opts.seed = seed;
  opts.regionSeed = seed;
  opts.autoCompleteDialogue = true;
  opts.autoDialogueDismissDelayTicks = 2u;
  opts.startEnemyWizardDormant = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.poolCapacity = 96u;
  enc::populateLoadOptionsFromSavedBattle(opts, savedCampaign, savedWorld);

  auto loaded = enc::loadInstalledCampaignMission(installDir, opts);
  loaded.profile.pe32StatusTick.strictPe32PestilenceQuirks = true;
  loaded.profile.strictPe32Effigy84SlotLeak = true;
  loaded.profile.strictPe32KingDeathSuccession = true;
  loaded.profile.strictPe32EmptyCourierPickupAni = true;
  if (loaded.profile.pe32StatusTick.mrRecoveryDelay >
      mnm::game::simulation::kPe32MrRecoveryDelayMax) {
    loaded.profile.pe32StatusTick.mrRecoveryDelay =
        mnm::game::simulation::kPe32MrRecoveryDelayMax;
  }

  auto mission = loaded.start(seed);
  (void)mission.applyOriginalSavedWorld(savedWorld, savedCampaign);
  const unsigned startTick = savedWorld.counter;
  mission.setSimulationTick(startTick);

  // Step Native simulation forward `ticks` ticks.
  for (unsigned stepIdx = 0u; stepIdx < ticks; ++stepIdx) {
    if (movePlayerCell && stepIdx == moveAtTick) {
      const auto &c = mission.continuation();
      if (!c.world.creatures.empty() && c.world.creatures[0].ai.active) {
        mnm::game::CreatureIntent intent{};
        intent.actor = {0u, c.generations[0]};
        intent.kind = mnm::game::CreatureOrderKind::move;
        intent.position = {(*movePlayerCell)[0], (*movePlayerCell)[1], (*movePlayerCell)[2]};
        mission.command(intent);
      }
    }
    (void)mission.step({});
  }

  // Export Native's live state back into SavedWorld creatures, tick, map cells, and EVTs.
  const auto &c = mission.continuation();
  std::unordered_map<std::uint32_t, assets::SavedWorldCreature> exportedById;
  for (const auto &origCr : savedWorld.creatures)
    exportedById[origCr.creatureId] = origCr;

  for (std::size_t slot = 0u; slot < c.world.creatures.size(); ++slot) {
    const auto &a = c.world.creatures[slot];
    if (!a.ai.active)
      continue;
    if (slot >= c.native.pe32PhaseSlots.size())
      continue;
    const std::uint32_t pe32Id = c.native.pe32PhaseSlots[slot];
    auto it = exportedById.find(pe32Id);
    if (it == exportedById.end())
      continue;
    auto &sc = it->second;
    const std::int32_t origCrTileX = sc.tileX;
    const std::int32_t origCrTileY = sc.tileY;
    const std::int32_t origCrTileZ = sc.tileZ;
    sc.active = true;
    sc.tileX = a.ai.position.x;
    sc.tileY = a.ai.position.y;
    sc.tileZ = a.ai.position.z;
    sc.worldX = a.finePosition.x;
    sc.worldY = a.finePosition.y;
    sc.worldZ = a.finePosition.z;
    const unsigned dir8 =
        (slot < c.actions.motion.size()) ? (c.actions.motion[slot].direction & 7u) : 0u;
    sc.facing = static_cast<std::int32_t>(dir8 * 45u);
    sc.direction608 = dir8;
    sc.health = static_cast<std::int32_t>(a.ai.health);
    if (a.ai.health == 0u) {
      sc.corpseState[0] = a.ai.corpseA;
      sc.corpseState[1] = a.ai.corpseB;
    }
    sc.flying108 = a.ai.flying ? 1u : 0u;
    sc.flag104 = a.flag104;
    sc.isUndeadF8 = a.ai.physical;
    sc.flag815 = a.ai.flag815;
    sc.invisibility8c = a.specialVision;
    sc.protection8c9 = a.protection8c9;
    sc.behavior = a.ai.behavior;
    sc.prevBehavior = a.ai.pending;
    sc.action = a.ai.action;
    for (std::size_t oi = 0u; oi < 8u; ++oi)
      sc.visible[oi] = a.ai.visible[oi];
    if (c.native.wizards && slot < c.native.wizards->admission.resource.size()) {
      const bool isWiz = (sc.speciesId == 0u || sc.speciesId == 24u ||
                          sc.speciesId == 25u || sc.speciesId == 26u);
      if (isWiz)
        sc.manaFp8 = static_cast<std::int32_t>(c.native.wizards->admission.resource[slot]);
    }
    if (slot < c.actions.segments.size())
      sc.onPoPFc = c.actions.segments[slot].scorePendingFc ? 1u : 0u;
    if (slot < c.execution.size()) {
      const auto &ex = c.execution[slot];
      sc.magicResist84 = ex.power84;
      sc.mitigation90 = ex.mitigation90;
      sc.suspension9c = static_cast<std::int32_t>(ex.absorptionTimer);
      sc.mode10c = ex.mode10c;
      sc.rangedDeadline160 = ex.rangedDeadline;
      sc.rangedLatch670 = ex.rangedLatch;
      sc.previousMove16c = ex.previousMove;
      sc.previousMoveVariant170 = ex.previousMoveVariant;
      sc.block722 = ex.block722;
      sc.block962 = ex.block962;
      sc.block963 = ex.block963;
      sc.strategyGuard8e5 = ex.strategyGuard;
      sc.valueScale8ed = ex.valueScale8ed;
      sc.rank124 = ex.bonusMode124;
      sc.animFacing60c = ex.animationFacing;
    }
    if (slot < c.maintenance.size()) {
      const auto &mt = c.maintenance[slot];
      sc.mrRecoveryDeadline8e1 = mt.powerDeadline;
      sc.bloodLust94 = mt.timer94;
      sc.timer660 = mt.timer660;
      sc.lifespan98 = mt.lifespan;
      sc.suspensionDdf = mt.suspension;
      sc.earthbind110 = mt.flight110;
      sc.pestilence114 = (mt.status114 > 0u) ? 1u : 0u;
      sc.upkeepDeadline118 = mt.status118;
      sc.stone8cd = mt.status8cd;
      sc.poison8d5 = mt.status8d5;
      sc.poisonTick8d9 = mt.status8d9;
      sc.poisonSource8dd = mt.status8dd;
    }
    // Reset transient mid-step route/motion pointers so Chaos.exe doesn't resume a stale
    // pre-step RouteSnapshot from the base .sav at a different tile coordinate.
    if (sc.tileX != origCrTileX || sc.tileY != origCrTileY || sc.tileZ != origCrTileZ ||
        a.ai.action != 2u) {
      if (a.ai.health > 0u) {
        sc.behavior = 1u;
        sc.prevBehavior = 1u;
        sc.action = 1u;
        sc.worldX = sc.tileX * 32;
        sc.worldY = sc.tileY * 32;
        sc.worldZ = sc.tileZ * 16;
      }
      sc.motion618 = 0u;
      sc.motionActiveB77 = 0u;
      sc.motionResidualX = 0;
      sc.motionResidualY = 0;
      sc.motionInitialResidualX = 0;
      sc.motionInitialResidualY = 0;
      sc.routePresentB8b = 0u;
      sc.sampleCursorB8f = -1;
      sc.initialSampleCursorB93 = -1;
      sc.hasRouteSnapshot = true;
      sc.routeSnapshot.fill(0u);
      sc.commands.clear();
      sc.activeCommandIndex = 0;
    }
  }

  std::vector<assets::SavedWorldCreature> exportedCreatures;
  exportedCreatures.reserve(exportedById.size());
  for (auto &[id, cr] : exportedById)
    exportedCreatures.push_back(std::move(cr));

  // Sync map cells if dimensions match.
  std::vector<assets::SavedWorldMapCell> exportedCells;
  if (c.native.cells.size() == savedWorld.mapCells.size() && !savedWorld.mapCells.empty()) {
    exportedCells = savedWorld.mapCells;
    for (std::size_t i = 0u; i < exportedCells.size(); ++i) {
      exportedCells[i].tileKind = static_cast<std::uint16_t>(c.native.cells[i].kind);
      exportedCells[i].flags = static_cast<std::uint16_t>(c.native.cells[i].flags);
    }
  }

  assets::SavedWorldLivePatch patch{};
  patch.worldTick = c.native.tick;
  if (!exportedCells.empty())
    patch.mapCells = &exportedCells;
  patch.creatures = &exportedCreatures;

  auto reenc = assets::applySavedWorldLivePatch(savedWorld, patch);
  if (const auto *e = std::get_if<assets::PersistenceError>(&reenc)) {
    std::cerr << "applySavedWorldLivePatch failed: " << e->detail << "\n";
    return 1;
  }
  save.worldTail = std::move(std::get<assets::WorldReencodeResult>(reenc).worldTail);

  auto encodedSave = assets::encodeSavedGame(save);
  if (const auto *e = std::get_if<assets::PersistenceError>(&encodedSave)) {
    std::cerr << "encodeSavedGame failed: " << e->detail << "\n";
    return 1;
  }
  const assets::Bytes packedOut = assets::encodePackedContainer(
      std::get<assets::Bytes>(encodedSave), seed ^ 0x5a5a2468u,
      assets::ContainerTransform::noCdSave);
  if (!writeFileBytes(outSavPath, packedOut)) {
    std::cerr << "Failed to write output .sav: " << outSavPath << "\n";
    return 1;
  }

  const auto &wiz0 = c.world.creatures[0];
  const auto *expWiz0 = [&]() -> const assets::SavedWorldCreature * {
    for (const auto &cr : exportedCreatures) {
      if (cr.creatureId == 0u)
        return &cr;
    }
    return nullptr;
  }();
  std::cout << "{\"startTick\": " << startTick
            << ", \"exportTick\": " << c.native.tick
            << ", \"playerCell\": [" << (expWiz0 ? expWiz0->tileX : wiz0.ai.position.x) << ", "
            << (expWiz0 ? expWiz0->tileY : wiz0.ai.position.y) << ", "
            << (expWiz0 ? expWiz0->tileZ : wiz0.ai.position.z) << "]"
            << ", \"playerFine\": [" << (expWiz0 ? expWiz0->worldX : wiz0.finePosition.x) << ", "
            << (expWiz0 ? expWiz0->worldY : wiz0.finePosition.y) << ", "
            << (expWiz0 ? expWiz0->worldZ : wiz0.finePosition.z) << "]"
            << ", \"playerHp\": " << (expWiz0 ? expWiz0->health : int(wiz0.ai.health))
            << ", \"playerManaFp8\": "
            << (expWiz0 ? expWiz0->manaFp8 : int(c.native.wizards ? c.native.wizards->admission.resource[0] : 0u))
            << "}\n";
  return 0;
}
