#include "campaign_mission.hpp"
#include "pe32_fow_driver.hpp"
#include "simulation/pe32_los_raycast.hpp"
#include "simulation/pe32_spell_parity.hpp"
#include "../../assets/persistence.hpp"
#include "../../assets/save_roundtrip.hpp"
#include "../../assets/save_world.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

namespace assets = mnm::assets;
namespace enc = mnm::encounter;
namespace cs = mnm::command_session;
namespace game = mnm::game;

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

bool readFileText(const std::string &path, std::string &out) {
  std::ifstream in(path);
  if (!in)
    return false;
  std::ostringstream ss;
  ss << in.rdbuf();
  out = ss.str();
  return true;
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

struct ScheduledCommand {
  std::string kind;
  unsigned tick = 0u;
  std::vector<int> args;
};

std::vector<ScheduledCommand> parseCommandFile(const std::string &path) {
  std::vector<ScheduledCommand> out;
  std::ifstream in(path);
  if (!in)
    return out;
  std::string line;
  while (std::getline(in, line)) {
    const auto hash = line.find('#');
    if (hash != std::string::npos)
      line.resize(hash);
    std::istringstream iss(line);
    std::string kind;
    unsigned tick = 0u;
    if (!(iss >> kind >> tick))
      continue;
    ScheduledCommand cmd;
    cmd.kind = std::move(kind);
    cmd.tick = tick;
    int v = 0;
    while (iss >> v)
      cmd.args.push_back(v);
    out.push_back(std::move(cmd));
  }
  return out;
}

std::uint32_t computeStatusMask(const cs::Continuation &c, unsigned slot) {
  std::uint32_t mask = 0u;
  if (slot >= c.world.creatures.size())
    return 0u;
  const auto &a = c.world.creatures[slot];
  const auto *exec = (slot < c.execution.size()) ? &c.execution[slot] : nullptr;
  const auto *m = (slot < c.maintenance.size()) ? &c.maintenance[slot] : nullptr;
  if (a.specialVision != 0u) mask |= (1u << 0);
  if (exec && exec->mitigation90 != 0u) mask |= (1u << 1);
  if ((m && m->timer94 > 0u) || a.ai.bloodLust) mask |= (1u << 2);
  if (m && m->flight110 != 0u) mask |= (1u << 3);
  if (m && m->status114 != 0u) mask |= (1u << 4);
  if (m && m->status744 != 0u) mask |= (1u << 5);
  if (m && m->status778 != 0u) mask |= (1u << 6);
  if (m && m->status77c != 0u) mask |= (1u << 7);
  if (m && m->status780 != 0u) mask |= (1u << 8);
  if (m && m->status78c != 0u) mask |= (1u << 9);
  if (m && m->status819 != 0u) mask |= (1u << 10);
  if (m && m->status8cd != 0) mask |= (1u << 11);
  if (m && m->status8d5 != 0u) mask |= (1u << 12);
  return mask;
}

bool isWizardSpecies(std::uint32_t sp) {
  return sp == 0u || sp == 24u || sp == 25u || sp == 26u;
}

std::string asciiLowerStr(std::string_view sv) {
  std::string out;
  out.reserve(sv.size());
  for (unsigned char ch : sv)
    out.push_back(static_cast<char>(std::tolower(ch)));
  return out;
}

std::uint32_t fnv1a32FowGrid(const std::vector<std::int8_t> &grid, std::uint32_t &outExplored) {
  outExplored = 0u;
  if (grid.empty())
    return 0u;
  std::uint32_t h = 2166136261u;
  for (std::int8_t sv : grid) {
    const std::uint8_t b = static_cast<std::uint8_t>(sv);
    h ^= static_cast<std::uint32_t>(b);
    h *= 16777619u;
    if (sv > -127)
      ++outExplored;
  }
  return h;
}

void putLe32(assets::Bytes &b, std::size_t off, std::uint32_t v) {
  b[off + 0u] = static_cast<std::uint8_t>(v & 0xffu);
  b[off + 1u] = static_cast<std::uint8_t>((v >> 8u) & 0xffu);
  b[off + 2u] = static_cast<std::uint8_t>((v >> 16u) & 0xffu);
  b[off + 3u] = static_cast<std::uint8_t>((v >> 24u) & 0xffu);
}

bool runnerSlotEqual(const game::ScenarioEventSlotSnapshot &a,
                     const game::ScenarioEventSlotSnapshot &b) {
  return a.actionsExecuted == b.actionsExecuted &&
         a.prePauseRemaining == b.prePauseRemaining &&
         a.postPauseRemaining == b.postPauseRemaining &&
         a.completed == b.completed &&
         a.activeCommand == b.activeCommand &&
         a.activeDialogue == b.activeDialogue &&
         a.artefactTriggerCount == b.artefactTriggerCount &&
         a.dialogueDismissRemaining == b.dialogueDismissRemaining;
}

} // namespace

int main(int argc, char **argv) {
  std::string installDir;
  std::string realm = "Celtic";
  int regionId = 1;
  int difficulty = 1;
  std::string loadSavPath;
  std::string outSavPath;
  std::string commandsPath;
  std::string scriptPath;
  std::string playerWzd;
  unsigned seed = 42001u;
  unsigned ticks = 20u;
  std::optional<unsigned> untilTick;
  std::optional<unsigned> commandDelayOpt;
  std::optional<std::array<int, 3>> movePlayerCell;
  unsigned moveAtTick = 2u;
  bool exportEffects = true;
  bool exportObjects = true;
  bool exportEvents = true;
  bool exportShroud = true;
  bool exportDiplomacy = true;
  bool exportMist = true;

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
    } else if (arg == "--commands" && i + 1 < argc) {
      commandsPath = argv[++i];
    } else if (arg == "--command-delay" && i + 1 < argc) {
      commandDelayOpt = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
    } else if (arg == "--script" && i + 1 < argc) {
      scriptPath = argv[++i];
    } else if (arg == "--player-wzd" && i + 1 < argc) {
      playerWzd = argv[++i];
    } else if (arg == "--seed" && i + 1 < argc) {
      seed = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
    } else if (arg == "--ticks" && i + 1 < argc) {
      ticks = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
    } else if (arg == "--until-tick" && i + 1 < argc) {
      untilTick = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
    } else if (arg == "--move-player" && i + 3 < argc) {
      movePlayerCell = {std::atoi(argv[++i]), std::atoi(argv[++i]), std::atoi(argv[++i])};
    } else if (arg == "--move-tick" && i + 1 < argc) {
      moveAtTick = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
    } else if (arg == "--no-export-effects") {
      exportEffects = false;
    } else if (arg == "--no-export-objects") {
      exportObjects = false;
    } else if (arg == "--no-export-events") {
      exportEvents = false;
    } else if (arg == "--no-export-shroud") {
      exportShroud = false;
    } else if (arg == "--no-export-diplomacy") {
      exportDiplomacy = false;
    } else if (arg == "--no-export-mist") {
      exportMist = false;
    } else {
      std::cerr << "Unknown argument: " << arg << "\n";
      return 2;
    }
  }

  if (installDir.empty() || outSavPath.empty()) {
    std::cerr << "Usage: native-sav-export-live --install <dir> --realm R --region N "
                 "[--load-sav <in.sav>] --out <out.sav> [--difficulty D] [--seed S] "
                 "[--ticks K | --until-tick T] [--commands <file>] [--command-delay N] "
                 "[--script <cfg>] [--player-wzd <wzd>] [--move-player x y z] [--move-tick T]\n";
    return 2;
  }

  const bool hasTemplate = !loadSavPath.empty();
  assets::SavedGame save{};
  assets::SavedWorld savedWorld{};
  assets::SavedCampaignProgress savedCampaign{};
  if (hasTemplate) {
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
    save = std::get<assets::SavedGame>(decodedSave);
    auto decodedWorld = assets::decodeSavedWorld(save);
    if (const auto *e = std::get_if<assets::PersistenceError>(&decodedWorld)) {
      std::cerr << "decodeSavedWorld failed: " << e->detail << "\n";
      return 1;
    }
    savedWorld = std::get<assets::SavedWorld>(decodedWorld);
    assets::SavedCampaignOptions campOpts;
    campOpts.requireSpellboxConsistency = false;
    auto decodedCampaign = assets::decodeSavedCampaign(save, campOpts);
    if (const auto *e = std::get_if<assets::PersistenceError>(&decodedCampaign)) {
      std::cerr << "decodeSavedCampaign failed: " << e->detail << "\n";
      return 1;
    }
    savedCampaign = std::get<assets::SavedCampaignProgress>(decodedCampaign);
  }

  std::vector<ScheduledCommand> cmds;
  if (!commandsPath.empty())
    cmds = parseCommandFile(commandsPath);
  const unsigned commandDelayTicks = commandDelayOpt.value_or(commandsPath.empty() ? 0u : 2u);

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
  if (!scriptPath.empty()) {
    std::string scriptText;
    if (!readFileText(scriptPath, scriptText)) {
      std::cerr << "Failed to read custom script: " << scriptPath << "\n";
      return 1;
    }
    opts.scriptOverrideText = std::move(scriptText);
  }
  if (!playerWzd.empty())
    opts.playerWizardPathOverride = playerWzd;
  if (hasTemplate && scriptPath.empty() && playerWzd.empty())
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
    for (auto &mt : loaded.profile.initial.maintenance) {
      if (mt.powerDeadline > 0u) {
        mt.powerDeadline = unsigned(std::max<std::int32_t>(
            1, loaded.profile.pe32StatusTick.mrRecoveryDelay));
      }
    }
  }
  // Unlock any spell explicitly cast by the command stream (matching Chaos.exe NetClient opcode 4).
  if (loaded.profile.initial.native.wizards) {
    for (const auto &cmd : cmds) {
      if ((cmd.kind == "cast" || cmd.kind == "cast_owner") && !cmd.args.empty()) {
        const unsigned spellId = unsigned(cmd.args[0]);
        const int srcSlot = cmd.args.size() >= 2 ? cmd.args[1] : 0;
        for (std::size_t ci = 0;
             ci < loaded.profile.initial.native.wizards->controllers.size(); ++ci) {
          if (srcSlot == 0 && ci != 0u)
            continue;
          auto &ctrl = loaded.profile.initial.native.wizards->controllers[ci];
          if (spellId < ctrl.learned.size())
            ctrl.learned[spellId] = true;
        }
      }
    }
  }

  auto mission = loaded.start(seed);
  unsigned startTick = 0u;
  if (hasTemplate) {
    (void)mission.applyOriginalSavedWorld(savedWorld, savedCampaign);
    startTick = savedWorld.counter;
    mission.setSimulationTick(startTick);
  }

  const auto initRunnerSnap = mission.runner().snapshot();

  // Exact PE32 5-buffer 3D toroidal FOW compositor (0x004f27a0) driven via the shared
  // Pe32FowDriver so exported Map+0x7dc persistent shroud tracks all exploration,
  // summons, teleports, and Illuminate=True dialogue reveals executed pre-export.
  std::optional<mnm::render::Pe32LightFowGrid> fowGrid;
  enc::Pe32FowDriver fowDriver;
  {
    const auto &initC = mission.continuation();
    const auto dims = initC.world.dimensions;
    const int localOwner =
        (initC.world.localOwner >= 0 && initC.world.localOwner < 8) ? initC.world.localOwner : 0;
    if (dims.x > 0 && dims.y > 0 && dims.z > 0) {
      fowGrid.emplace(dims.x, dims.y, dims.z, mnm::render::Pe32LightConfig::retailDefaults());
      const auto &savedShroud = mission.savedFowShroudGrid();
      const std::size_t expectedShroud =
          std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(fowGrid->halfDepth());
      if (savedShroud.size() == expectedShroud) {
        fowGrid->loadShroudGrid(savedShroud);
        if (mission.savedWorldCounter() > 0u) {
          fowGrid->setFowSubTick(int(
              (mission.savedWorldCounter() + startTick) %
              std::uint32_t(mnm::render::kPe32FowAmortizedTicks)));
        }
      }
    }
    fowDriver.seed(initC, localOwner, /*spectatorPostDeath=*/false);
  }
  std::size_t consumedFowStamps = mission.illuminationStamps().size();
  std::size_t prevDialogueCount = mission.dialogueHistory().size();
  auto stepFowGridFor = [&](const cs::Continuation &snapC, bool detectSpawns,
                            bool suppressHermesFallback = false) {
    if (!fowGrid)
      return;
    const int localOwner =
        (snapC.world.localOwner >= 0 && snapC.world.localOwner < 8) ? snapC.world.localOwner : 0;
    enc::Pe32FowDriver::StepOptions fowOpts{};
    fowOpts.localOwner = localOwner;
    fowOpts.detectSpawnsAndTeleports = detectSpawns;
    fowOpts.suppressHermesFallback = suppressHermesFallback;
    fowOpts.strictPe32ImmediateReveal = true;
    fowOpts.preFowPositionOverrides = &mission.preFowPositionOverrides();
    (void)fowDriver.step(*fowGrid, snapC, fowOpts,
                         &mission.illuminationStamps(),
                         &mission.illuminationStampPreFow(),
                         &consumedFowStamps);
  };
  if (fowGrid && fowGrid->forceRefreshPending()) {
    // Mirror Chaos.exe Map::Load force-refresh immediately at startTick.
    stepFowGridFor(mission.continuation(), /*detectSpawns=*/false);
  }

  const unsigned targetSteps = untilTick
                                   ? (*untilTick > startTick ? (*untilTick - startTick) : 0u)
                                   : ticks;

  unsigned commandsExecuted = 0u;
  auto resolvePe32Slot = [](const cs::Continuation &c, int req) -> std::optional<unsigned> {
    if (req < 0)
      return std::nullopt;
    const unsigned u = static_cast<unsigned>(req);
    for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
      if (!c.world.creatures[s].ai.active)
        continue;
      if (s < c.native.pe32PhaseSlots.size() && c.native.pe32PhaseSlots[s] == u)
        return s;
    }
    if (u < c.world.creatures.size() && c.world.creatures[u].ai.active)
      return u;
    return std::nullopt;
  };

  for (unsigned stepIdx = 0u; stepIdx < targetSteps; ++stepIdx) {
    const unsigned simTick = startTick + stepIdx + 1u;
    if (movePlayerCell && stepIdx == moveAtTick) {
      const auto &c = mission.continuation();
      if (!c.world.creatures.empty() && c.world.creatures[0].ai.active) {
        game::CreatureIntent intent{};
        intent.actor = {0u, c.generations[0]};
        intent.kind = game::CreatureOrderKind::move;
        intent.position = {(*movePlayerCell)[0], (*movePlayerCell)[1], (*movePlayerCell)[2]};
        mission.command(intent);
        ++commandsExecuted;
      }
    }
    for (const auto &cmd : cmds) {
      if (cmd.kind == "save" || cmd.kind == "iface" || cmd.kind == "iface_evt")
        continue;
      const unsigned effectiveTick =
          (cmd.kind == "reseed" || cmd.kind == "give_item")
              ? cmd.tick
              : (cmd.tick + commandDelayTicks);
      if (effectiveTick != simTick)
        continue;
      const auto &c = mission.continuation();
      auto makeHandle = [&](int slot) -> std::optional<game::Handle> {
        auto resolved = resolvePe32Slot(c, slot);
        if (!resolved || *resolved >= c.generations.size() || c.generations[*resolved] == 0u)
          return std::nullopt;
        return game::Handle{*resolved, c.generations[*resolved]};
      };
      try {
      if (cmd.kind == "reseed" && !cmd.args.empty()) {
        mission.reseedSimulationRandom(static_cast<std::uint32_t>(cmd.args[0]));
        ++commandsExecuted;
      } else if (cmd.kind == "move" && cmd.args.size() >= 4u) {
        if (auto h = makeHandle(cmd.args[0])) {
          game::CreatureIntent intent{};
          intent.actor = *h;
          intent.kind = game::CreatureOrderKind::move;
          intent.position = {cmd.args[1], cmd.args[2], cmd.args[3]};
          mission.command(intent);
          ++commandsExecuted;
        }
      } else if (cmd.kind == "stop" && !cmd.args.empty()) {
        if (auto h = makeHandle(cmd.args[0])) {
          if (mission.stopPlayerGroup({*h}))
            ++commandsExecuted;
        }
      } else if (cmd.kind == "attack" && cmd.args.size() >= 2u) {
        auto ah = makeHandle(cmd.args[0]);
        auto th = makeHandle(cmd.args[1]);
        if (ah && th) {
          game::CreatureIntent intent{};
          intent.actor = *ah;
          intent.kind = game::CreatureOrderKind::attack;
          intent.target = *th;
          mission.command(intent);
          ++commandsExecuted;
        }
      } else if (cmd.kind == "cast" && cmd.args.size() >= 9u) {
        if (auto ah = makeHandle(cmd.args[1])) {
          const auto &caster = c.world.creatures[ah->slot];
          game::Point effDst{cmd.args[6], cmd.args[7], cmd.args[8]};
          std::optional<game::Handle> tgtHandle;
          int effTgt = cmd.args[2];
          if (effTgt == -2) {
            const int casterPeOwner = mission.pe32OwnerForNativeOwner(caster.ai.owner);
            int bestDist = 0x7fffffff;
            for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
              const auto &cand = c.world.creatures[s];
              if (!cand.ai.active || cand.ai.health == 0u || cand.ai.type == 27u)
                continue;
              if (mission.pe32OwnerForNativeOwner(cand.ai.owner) == casterPeOwner)
                continue;
              const int d = std::max(std::abs(cand.ai.position.x - caster.ai.position.x),
                                     std::abs(cand.ai.position.y - caster.ai.position.y));
              if (d < bestDist && s < c.generations.size() && c.generations[s] != 0u) {
                bestDist = d;
                tgtHandle = game::Handle{s, c.generations[s]};
                effDst = {cand.ai.position.x, cand.ai.position.y, cand.ai.position.z};
              }
            }
          } else if (effTgt >= 0) {
            tgtHandle = makeHandle(effTgt);
            if (tgtHandle && cmd.args[6] < 0) {
              const auto &tp = c.world.creatures[tgtHandle->slot].ai.position;
              effDst = {tp.x, tp.y, tp.z};
            }
          } else if (cmd.args[6] < 0) {
            const int rx = caster.ai.position.x + cmd.args[7];
            const int ry = caster.ai.position.y + cmd.args[8];
            effDst = {rx > 0 ? rx : 1, ry > 0 ? ry : 1, caster.ai.position.z};
          }
          game::CreatureIntent intent{};
          intent.actor = *ah;
          intent.kind = game::CreatureOrderKind::cast;
          intent.spell = static_cast<unsigned>(cmd.args[0]);
          intent.position = effDst;
          if (tgtHandle)
            intent.target = *tgtHandle;
          mission.command(intent);
          ++commandsExecuted;
        }
      } else if (cmd.kind == "give_item" && cmd.args.size() >= 2u) {
        if (auto ah = makeHandle(cmd.args[0])) {
          if (mission.giveInventoryItem(ah->slot, static_cast<unsigned>(std::max(0, cmd.args[1])),
                                        true)) {
            ++commandsExecuted;
          }
        }
      } else if (cmd.kind == "use_item" && cmd.args.size() >= 2u) {
        if (auto ah = makeHandle(cmd.args[0])) {
          if (mission.activateInventoryArtifact(
                  ah->slot, static_cast<unsigned>(std::max(0, cmd.args[1])))) {
            ++commandsExecuted;
          }
        }
      } else if ((cmd.kind == "move_item" || cmd.kind == "move_nearest_item") &&
                 cmd.args.size() >= 2u) {
        if (auto ah = makeHandle(cmd.args[0])) {
          const auto &ap = c.world.creatures[ah->slot].ai.position;
          const int mw = std::max(1, c.world.dimensions.x);
          const int mh = std::max(1, c.world.dimensions.y);
          int bestDist = 0x7fffffff;
          std::optional<game::Point> bestPos;
          for (const auto &obj : c.native.worldObjects) {
            if (!obj.active || int(obj.objectType) != cmd.args[1])
              continue;
            int dx = std::abs(obj.position.x - ap.x);
            if (mw - dx < dx) dx = mw - dx;
            int dy = std::abs(obj.position.y - ap.y);
            if (mh - dy < dy) dy = mh - dy;
            const int dist = dx + dy;
            if (!bestPos || dist < bestDist) {
              bestDist = dist;
              bestPos = {obj.position.x, obj.position.y, obj.position.z};
              if (cmd.kind == "move_item")
                break;
            }
          }
          if (bestPos) {
            game::CreatureIntent intent{};
            intent.actor = *ah;
            intent.kind = game::CreatureOrderKind::move;
            intent.position = *bestPos;
            mission.command(intent);
            ++commandsExecuted;
          }
        }
      }
      } catch (const std::exception &) {
      }
    }
    (void)mission.step({});
    const auto &afterC = mission.continuation();
    const bool dialogueFiredThisTick = (mission.dialogueHistory().size() > prevDialogueCount);
    if (dialogueFiredThisTick)
      prevDialogueCount = mission.dialogueHistory().size();
    bool hadPreFowIllum = false;
    if (fowGrid) {
      hadPreFowIllum = enc::Pe32FowDriver::applyPreFowIlluminationStamps(
          *fowGrid, mission.illuminationStamps(), mission.illuminationStampPreFow(),
          consumedFowStamps, /*strictPe32ImmediateReveal=*/true);
      stepFowGridFor(afterC, /*detectSpawns=*/true,
                     /*suppressHermesFallback=*/hadPreFowIllum || dialogueFiredThisTick);
    }
  }

  // Export Native's live state back into SavedWorld (creatures, effects, objects, cells, tick).
  const auto &c = mission.continuation();
  std::unordered_map<std::uint32_t, assets::SavedWorldCreature> origById;
  for (const auto &origCr : savedWorld.creatures)
    origById[origCr.creatureId] = origCr;

  // Map every active Native creature slot to a unique PE32 pool ID (0..124).
  std::unordered_set<std::uint32_t> usedPe32Ids;
  std::unordered_map<unsigned, std::uint32_t> nativeSlotToPe32Id;
  for (unsigned slot = 0u; slot < c.world.creatures.size(); ++slot) {
    if (!c.world.creatures[slot].ai.active)
      continue;
    if (slot < c.native.pe32PhaseSlots.size() && c.native.pe32PhaseSlots[slot] < 125u &&
        usedPe32Ids.insert(c.native.pe32PhaseSlots[slot]).second) {
      nativeSlotToPe32Id[slot] = c.native.pe32PhaseSlots[slot];
    }
  }
  auto allocFreePe32Id = [&]() -> std::optional<std::uint32_t> {
    for (std::uint32_t cid = 0u; cid < 125u; ++cid) {
      if (usedPe32Ids.insert(cid).second)
        return cid;
    }
    return std::nullopt;
  };
  for (unsigned slot = 0u; slot < c.world.creatures.size(); ++slot) {
    if (!c.world.creatures[slot].ai.active)
      continue;
    if (nativeSlotToPe32Id.count(slot))
      continue;
    if (auto cid = allocFreePe32Id())
      nativeSlotToPe32Id[slot] = *cid;
  }

  std::unordered_map<std::uint32_t, assets::SavedWorldCreature> exportedById;
  for (unsigned slot = 0u; slot < c.world.creatures.size(); ++slot) {
    const auto &a = c.world.creatures[slot];
    if (!a.ai.active)
      continue;
    const auto pidIt = nativeSlotToPe32Id.find(slot);
    if (pidIt == nativeSlotToPe32Id.end())
      continue;
    const std::uint32_t pe32Id = pidIt->second;
    const auto origIt = origById.find(pe32Id);
    const bool existedInTemplate = (origIt != origById.end());
    assets::SavedWorldCreature sc = existedInTemplate ? origIt->second : assets::SavedWorldCreature{};
    const std::int32_t origCrTileX = existedInTemplate ? sc.tileX : -1;
    const std::int32_t origCrTileY = existedInTemplate ? sc.tileY : -1;
    const std::int32_t origCrTileZ = existedInTemplate ? sc.tileZ : -1;

    const unsigned dir8 =
        (slot < c.actions.motion.size()) ? (c.actions.motion[slot].direction & 7u) : 0u;
    sc.creatureId = pe32Id;
    sc.active = true;
    if (!existedInTemplate) {
      sc.speciesId = a.ai.type;
      sc.field8e9 = 0xffffffffu;
      sc.footprintWidth = std::max<std::uint32_t>(1u, a.width);
      sc.footprintHeight = std::max<std::uint32_t>(1u, a.height);
      sc.primaryAnim = {dir8, 0u, 0u, 0u};
      sc.secondaryAnim = {0xffffffffu, 0u, 0u, 0u};
      // Exact Chaos.exe Creature::Init (0x00506392..0x00506435 + 0x004e1200):
      // populate 40-byte CreatureHitbox (+0xb97) so projectiles collide with
      // newly summoned creatures, and populate creature spell list (+0x56c/+0x570/+0x5e8)
      // so ranged-casting summons (e.g. Champion of Chaos SPELL_102, Redcap SPELL_94)
      // fire their innate spell instead of SPELL_0.
      const auto hb = mnm::game::Pe32CreatureHitbox::init(
          std::max(1, int(a.height)), a.width == 2u);
      sc.hasHitbox = true;
      sc.hitboxRows = hb.rows;
      sc.hitboxHeight = hb.heightTiles;
      sc.hitboxExtra = 0u;
      if (!isWizardSpecies(sc.speciesId)) {
        sc.hasSpellList = true;
        sc.currentSpellIdx5e8 = -1;
        sc.spellCount56c = 0u;
        sc.selectedSpell570 = 0u;
        sc.castSpell61c = 0u;
        const unsigned innateSpell =
            (a.selectedSpell > 0u)
                ? a.selectedSpell
                : ((sc.speciesId < loaded.profile.native.types.size())
                       ? loaded.profile.native.types[sc.speciesId].rangedSpell
                       : 0u);
        if (innateSpell > 0u) {
          sc.spellCount56c = 1u;
          sc.selectedSpell570 = innateSpell;
          sc.castSpell61c = (a.castSpell > 0u) ? a.castSpell : innateSpell;
        }
      }
      sc.hasHome = true;
      sc.homeX = a.ai.home.x;
      sc.homeY = a.ai.home.y;
      sc.homeZ = a.ai.home.z;
      sc.hasRoamState = true;
      sc.roamHomeX = a.ai.home.x;
      sc.roamHomeY = a.ai.home.y;
      sc.roamHomeZ = a.ai.home.z;
      sc.linkedCreatureIds.fill(-1);
      sc.summonerId = -1;
      if (!isWizardSpecies(sc.speciesId) && a.ai.owner == 0) {
        sc.summonerId = 0;
        sc.field44 = 1u;
        sc.linkedCreatureIds[0] = 0;
      }
      if (isWizardSpecies(sc.speciesId)) {
        std::size_t wizCtrlIdx = 0u;
        bool foundCtrl = false;
        if (c.native.wizards) {
          for (std::size_t ci = 0u; ci < c.native.wizards->controllers.size(); ++ci) {
            if (c.native.wizards->controllers[ci].actor == slot) {
              wizCtrlIdx = ci;
              foundCtrl = true;
              break;
            }
          }
        }
        std::string animFile;
        if (wizCtrlIdx < loaded.profile.allWizardAnimFiles.size() &&
            !loaded.profile.allWizardAnimFiles[wizCtrlIdx].empty()) {
          animFile = loaded.profile.allWizardAnimFiles[wizCtrlIdx];
        } else if (wizCtrlIdx < loaded.profile.wizardAnimFiles.size() &&
                   !loaded.profile.wizardAnimFiles[wizCtrlIdx].empty()) {
          animFile = loaded.profile.wizardAnimFiles[wizCtrlIdx];
        }
        for (char &ch : animFile) {
          if (ch == '/')
            ch = '\\';
        }
        if (animFile.empty() || asciiLowerStr(animFile) == "noname") {
          animFile = "creatures\\wizard1.ani";
        } else if (animFile.find('\\') == std::string::npos) {
          animFile = "creatures\\" + animFile;
        }
        if (asciiLowerStr(animFile).size() < 4u ||
            asciiLowerStr(animFile).substr(animFile.size() - 4u) != ".ani") {
          animFile += ".ani";
        }
        sc.animationFile = std::move(animFile);
        if (foundCtrl && c.native.wizards) {
          const auto &ctrl = c.native.wizards->controllers[wizCtrlIdx];
          sc.maxMana = static_cast<std::int32_t>(ctrl.maximumMana);
          for (std::uint32_t spId = 0u; spId < ctrl.learned.size() && sc.knownSpells.size() < 30u;
               ++spId) {
            if (ctrl.learned[spId])
              sc.knownSpells.push_back(spId);
          }
        }
        if (wizCtrlIdx < loaded.profile.wizardPe32ScaledStats.size()) {
          sc.field8f1 = static_cast<std::uint32_t>(
              std::max<std::int32_t>(0, loaded.profile.wizardPe32ScaledStats[wizCtrlIdx].controlLimit));
        } else {
          sc.field8f1 = 15u;
        }
      } else if (const auto spIt = loaded.profile.dynamicSpecies.find(sc.speciesId);
                 spIt != loaded.profile.dynamicSpecies.end() &&
                 spIt->second.rangedSpell > 0u) {
        sc.knownSpells.push_back(spIt->second.rangedSpell);
      }
      sc.printFxStack = {0u};
      sc.colorLutStack = {0u};
    }
    sc.owner = mission.pe32OwnerForNativeOwner(a.ai.owner);
    sc.tileX = a.ai.position.x;
    sc.tileY = a.ai.position.y;
    sc.tileZ = a.ai.position.z;
    sc.worldX = a.finePosition.x;
    sc.worldY = a.finePosition.y;
    sc.worldZ = a.finePosition.z;
    sc.facing = static_cast<std::int32_t>(dir8 * 45u);
    sc.direction608 = dir8;
    sc.health = static_cast<std::int32_t>(a.ai.health);
    if (isWizardSpecies(sc.speciesId) || !existedInTemplate)
      sc.maxHealth = static_cast<std::int32_t>(a.ai.maximumHealth);
    if (a.intelligence > 0)
      sc.intelligence = a.intelligence;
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
    sc.modeA0 = a.mode;
    sc.block7c = a.block7c;
    sc.status784 = a.block784;
    sc.block71c = static_cast<std::uint8_t>(a.block71c & 0xffu);
    sc.block723 = static_cast<std::uint8_t>(a.block723 & 0xffu);
    sc.blockDE3 = a.blockDE3;
    sc.flag704 = a.ai.flag704;
    sc.dirty932 = a.ai.dirty932;
    sc.rangedLatch164 = a.ai.readiness;
    sc.cooldown66c = a.cooldown;
    sc.behavior = a.ai.behavior;
    sc.prevBehavior = a.ai.pending;
    sc.action = a.ai.action;
    sc.hasVisible = true;
    sc.visible.fill(0);
    for (int natObs = 0; natObs < 8; ++natObs) {
      const int peObs = mission.pe32OwnerForNativeOwner(natObs);
      if (peObs >= 0 && peObs < 8)
        sc.visible[static_cast<std::size_t>(peObs)] = a.ai.visible[static_cast<std::size_t>(natObs)];
    }
    if (c.native.wizards && slot < c.native.wizards->admission.resource.size() &&
        isWizardSpecies(sc.speciesId)) {
      sc.manaFp8 = static_cast<std::int32_t>(c.native.wizards->admission.resource[slot]);
    }
    if (slot < c.actions.segments.size())
      sc.onPoPFc = c.actions.segments[slot].scorePendingFc ? 1u : 0u;
    if (slot < c.movement.size())
      sc.fallStartZA4 = c.movement[slot].landingKind;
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
      sc.block722 = static_cast<std::uint8_t>(ex.block722 & 0xffu);
      sc.block962 = static_cast<std::uint8_t>(ex.block962 & 0xffu);
      sc.block963 = ex.block963;
      sc.strategyGuard8e5 = ex.strategyGuard;
      sc.valueScale8ed = ex.valueScale8ed;
      sc.rank124 = ex.bonusMode124;
      sc.animFacing60c = ex.animationFacing & 7u;
    }
    if (slot < c.maintenance.size()) {
      const auto &mt = c.maintenance[slot];
      sc.mrRecoveryDeadline8e1 = mt.powerDeadline;
      sc.bloodLust94 = mt.timer94;
      sc.timer660 = mt.timer660;
      sc.lifespan98 = static_cast<std::int32_t>(mt.random98);
      sc.printFxWordCff = mt.lifespan;
      sc.marker750 = mt.marker750;
      sc.suspensionDdf = mt.suspension;
      sc.earthbind110 = mt.flight110;
      sc.pestilence114 = (mt.status114 > 0u) ? 1u : 0u;
      // Exact Chaos.exe Creature::Load (0x00527c61 -> ApplyPestilence 0x00515f70):
      // loading any Pestilence-infected creature resets +0x118 to g_gameTick + 50.
      sc.upkeepDeadline118 =
          (mt.status114 > 0u)
              ? (c.native.tick + game::simulation::kPe32PestilenceTickInterval)
              : mt.status118;
      sc.popNextTick100 = mt.upkeepDeadline;
      sc.block71d = static_cast<std::uint8_t>(mt.block71d & 0xffu);
      sc.status744 = mt.status744;
      sc.status748 = mt.status748;
      sc.status74c = mt.status74c;
      sc.status778 = mt.status778;
      sc.status77c = mt.status77c;
      sc.status780 = mt.status780;
      sc.status78c = mt.status78c;
      sc.status790 = mt.status790;
      sc.levitate798 = mt.status819;
      sc.status819 = mt.status819;
      sc.flight809 = mt.flight809;
      sc.status821 = mt.status821;
      sc.status8c5 = mt.status8c5;
      sc.stone8cd = mt.status8cd;
      sc.poison8d5 = mt.status8d5;
      sc.poisonTick8d9 = mt.status8d9;
      sc.poisonSource8dd = mt.status8dd;
    }

    // Export complete live carried inventory (clearing stale template rawInventory).
    sc.rawInventory.reset();
    sc.inventory.clear();
    for (std::uint32_t invIdx = 0u; invIdx < a.inventory.size(); ++invIdx) {
      const auto &item = a.inventory[invIdx];
      if (item.available == 0u || item.count == 0u)
        continue;
      assets::SavedWorldInventoryItem si{};
      si.slotIndex = invIdx;
      si.objectType = item.kind;
      si.magnitude = item.magnitude;
      si.charges = item.count;
      si.available = 1u;
      sc.inventory.push_back(si);
    }
    sc.field178 = static_cast<std::uint32_t>(sc.inventory.size());

    // When Native stepped forward (targetSteps > 0) or the creature is newly created,
    // NEVER leave stale pre-step template RouteSnapshots/commands from the base .sav
    // (which would cause Chaos.exe to resume an outdated route or jump tiles on tick+1).
    const bool resetRouteState = (!existedInTemplate || targetSteps > 0u ||
                                  sc.tileX != origCrTileX || sc.tileY != origCrTileY ||
                                  sc.tileZ != origCrTileZ || a.ai.health == 0u);
    if (resetRouteState) {
      if (a.ai.health > 0u) {
        sc.behavior = 1u;
        sc.prevBehavior = 1u;
        sc.action = 1u;
        sc.worldX = sc.tileX * 32;
        sc.worldY = sc.tileY * 32;
        sc.worldZ = sc.tileZ * 16;
        sc.primaryAnim = {dir8, 0u, 0u, 0u};
        sc.targetCreatureId = -1;
        sc.alternateTarget6a8 = -1;
        sc.engaged664 = 0u;
        sc.incoming668 = 0u;
        sc.routePhase688 = 0u;
        sc.substate684 = 0u;
      } else {
        sc.behavior = 5u;
        sc.prevBehavior = 5u;
        sc.action = 3u;
        sc.targetCreatureId = -1;
        sc.alternateTarget6a8 = -1;
        sc.engaged664 = 0u;
        sc.incoming668 = 0u;
      }
      // Clear stale template movement/routing/displacement/targeting leftovers so
      // Chaos.exe does not resume an outdated destination or provoker on tick+1.
      sc.chosenDestX650 = sc.tileX;
      sc.chosenDestY654 = sc.tileY;
      sc.chosenDestZ658 = sc.tileZ;
      sc.targetMovingAttacker680 = 0u;
      sc.targetMovingAttacker6a4 = 0u;
      sc.routeMode698 = 0u;
      sc.marker6a0 = 0u;
      sc.routeRenewal6ac = 0u;
      sc.recent6b0 = 0u;
      sc.recent80d = 0u;
      sc.displacementOwner6ec = -1;
      sc.displacementPause6f0 = 0u;
      sc.displacementActive6f4 = 0u;
      sc.displacementDestX6f8 = 0;
      sc.displacementDestY6fc = 0;
      sc.displacementDestZ700 = 0;
      sc.specialRate73c = 0u;
      sc.regionDestX = 0;
      sc.regionDestY = 0;
      sc.regionDestZ = 0;
      sc.regionDe7 = -1;
      sc.hasHome = true;
      sc.homeX = a.ai.home.x;
      sc.homeY = a.ai.home.y;
      sc.homeZ = a.ai.home.z;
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
      sc.tailExtension.reset();
    }
    exportedById[pe32Id] = std::move(sc);
  }

  std::vector<assets::SavedWorldCreature> exportedCreatures;
  exportedCreatures.reserve(exportedById.size());
  for (auto &[id, cr] : exportedById)
    exportedCreatures.push_back(std::move(cr));

  // Export live WorldObjects: remove picked-up objects, reflect opened chests, and add new ones.
  std::vector<assets::SavedWorldObject> exportedObjects;
  std::size_t removedWorldObjectsCount = 0u;
  if (exportObjects) {
    // Match live Native world objects against savedWorld.worldObjects.
    std::vector<bool> nativeObjMatched(c.native.worldObjects.size(), false);
    std::unordered_set<std::uint32_t> usedObjectIds;
    for (const auto &origObj : savedWorld.worldObjects) {
      int matchedIdx = -1;
      for (std::size_t ni = 0u; ni < c.native.worldObjects.size(); ++ni) {
        if (nativeObjMatched[ni])
          continue;
        const auto &no = c.native.worldObjects[ni];
        if (!no.active)
          continue;
        if (no.objectType == origObj.objectType &&
            no.position.x == origObj.tileX &&
            no.position.y == origObj.tileY &&
            no.position.z == origObj.tileZ) {
          matchedIdx = static_cast<int>(ni);
          break;
        }
      }
      if (matchedIdx < 0) {
        ++removedWorldObjectsCount;
        continue; // Picked up / consumed -> deactivated in .sav!
      }
      nativeObjMatched[static_cast<std::size_t>(matchedIdx)] = true;
      const auto &no = c.native.worldObjects[static_cast<std::size_t>(matchedIdx)];
      auto outObj = origObj;
      outObj.active = true;
      if (outObj.objectType == 50u && no.owner == 2 && no.health == 0u) {
        outObj.dataA = -1;
        outObj.dataB = -1;
      }
      usedObjectIds.insert(outObj.objectId);
      exportedObjects.push_back(std::move(outObj));
    }
    // Emit any newly spawned/dropped world objects into free pool IDs.
    std::uint32_t nextFreeObjId = 0u;
    for (std::size_t ni = 0u; ni < c.native.worldObjects.size(); ++ni) {
      if (nativeObjMatched[ni])
        continue;
      const auto &no = c.native.worldObjects[ni];
      if (!no.active)
        continue;
      while (usedObjectIds.count(nextFreeObjId))
        ++nextFreeObjId;
      if (nextFreeObjId >= 500u)
        break;
      assets::SavedWorldObject outObj{};
      outObj.objectId = nextFreeObjId;
      outObj.active = true;
      outObj.objectType = no.objectType;
      outObj.tileX = no.position.x;
      outObj.tileY = no.position.y;
      outObj.tileZ = no.position.z;
      outObj.worldX = no.position.x * 32 + 16;
      outObj.worldY = no.position.y * 32 + 16;
      outObj.worldZ = no.position.z * 16;
      outObj.field28 = 0xffffu;
      outObj.linkedEffect = -1;
      outObj.dataA = static_cast<std::int32_t>(no.magnitude);
      outObj.dataB = -1;
      outObj.charges = 1;
      outObj.anim = {0xffffffffu, 0u, 0u, 0u};
      usedObjectIds.insert(nextFreeObjId);
      exportedObjects.push_back(std::move(outObj));
    }
  }

  // Export live persistent spell effects (ET 14 Fire, ET 25/26 Gooey Blob, ET 33 Totems,
  // ET 56 Tangle Vine, ET 62/65 Portals, etc.) into the EffectManager (`missiles`) pool.
  std::vector<assets::SavedWorldEffect> exportedEffects;
  if (exportEffects) {
    // Preserve static/portal/ambient template effects (ET 60, 62, 65, 63, 78, 79) that
    // aren't managed by wiz.effects, and allocate free IDs for live combat effects.
    std::unordered_set<std::uint32_t> usedEffectIds;
    for (const auto &origEff : savedWorld.effects) {
      if (origEff.effectType == 60u || origEff.effectType == 62u ||
          origEff.effectType == 63u || origEff.effectType == 65u ||
          origEff.effectType == 78u || origEff.effectType == 79u) {
        usedEffectIds.insert(origEff.effectId);
        exportedEffects.push_back(origEff);
      }
    }
    std::vector<std::uint32_t> poolEffectIds;
    if (hasTemplate) {
      std::optional<std::uint32_t> missilesParentIdx;
      for (std::uint32_t i = 0u; i < savedWorld.blocks.size(); ++i) {
        if (savedWorld.blocks[i].name == "missiles") {
          missilesParentIdx = i;
          break;
        }
      }
      if (missilesParentIdx) {
        for (const auto &blk : savedWorld.blocks) {
          if (blk.name == "missile" && blk.parent == missilesParentIdx &&
              blk.offset + 4u <= savedWorld.raw.size()) {
            const std::uint32_t eid =
                std::uint32_t(savedWorld.raw[blk.offset + 0u]) |
                (std::uint32_t(savedWorld.raw[blk.offset + 1u]) << 8u) |
                (std::uint32_t(savedWorld.raw[blk.offset + 2u]) << 16u) |
                (std::uint32_t(savedWorld.raw[blk.offset + 3u]) << 24u);
            poolEffectIds.push_back(eid);
          }
        }
      }
    } else {
      // Exact Chaos.exe EffectManager::Alloc: dynamic effect slots start at 125
      // (slots 0..124 are reserved for creature-bound effects).
      poolEffectIds.reserve(1875u);
      for (std::uint32_t eid = 125u; eid < 2000u; ++eid)
        poolEffectIds.push_back(eid);
    }
    auto allocEffectId = [&]() -> std::optional<std::uint32_t> {
      // Exact Chaos.exe EffectManager::Alloc: dynamic combat effects occupy slots >= 125.
      for (std::uint32_t eid : poolEffectIds) {
        if (eid >= 125u && usedEffectIds.insert(eid).second)
          return eid;
      }
      for (std::uint32_t eid : poolEffectIds) {
        if (usedEffectIds.insert(eid).second)
          return eid;
      }
      return std::nullopt;
    };
    const int mapW = std::max(1, c.world.dimensions.x);
    const int mapH = std::max(1, c.world.dimensions.y);
    const int mapD = std::max(1, c.world.dimensions.z);
    auto cellOrdinal = [&](int x, int y, int z) -> std::int32_t {
      if (x < 0 || x >= mapW || y < 0 || y >= mapH || z < 0 || z >= mapD)
        return -1;
      return (z * mapH + y) * mapW + x;
    };
    const auto &profile = loaded.profile;
    auto fireAnimVariantForTile = [&](std::uint16_t tileKind) -> unsigned {
      if (tileKind == 0u || tileKind >= profile.native.terrain.size())
        return 0u;
      const auto &td = profile.native.terrain[tileKind];
      unsigned maxBits = 0u;
      for (unsigned s = 0u; s < 4u; ++s) {
        unsigned bits = 0u;
        for (unsigned bi = 0u; bi < 8u && s * 8u + bi < td.unknown_00.size(); ++bi) {
          std::uint8_t v = std::to_integer<std::uint8_t>(td.unknown_00[s * 8u + bi]);
          while (v != 0u) {
            v &= std::uint8_t(v - 1u);
            ++bits;
          }
        }
        maxBits = std::max(maxBits, bits);
      }
      if (maxBits < 5u)
        return 3u;
      if (maxBits < 20u)
        return 2u;
      if (maxBits < 48u)
        return 1u;
      return 0u;
    };
    auto terrainBurnC4 = [&](std::uint16_t tileKind) -> unsigned {
      if (tileKind == 0u || tileKind >= profile.native.terrain.size())
        return 1u;
      const auto &b1 = profile.native.terrain[tileKind].unknown_b1;
      const std::uint32_t rawBurn =
          static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b1[0x13])) |
          (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b1[0x14])) << 8u) |
          (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b1[0x15])) << 16u) |
          (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b1[0x16])) << 24u);
      return rawBurn > 0u ? rawBurn : 1u;
    };
    if (c.native.wizards) {
      const auto &wiz = *c.native.wizards;
      const unsigned spreadPeriod =
          (58u < wiz.spellMeta.size() && wiz.spellMeta[58u].strength > 0)
              ? static_cast<unsigned>(wiz.spellMeta[58u].strength)
              : 25u;
      const unsigned fireData1 =
          static_cast<unsigned>(std::max<std::int32_t>(1, profile.pe32StatusTick.spell58FireData1));
      for (unsigned efIdx = 0u; efIdx < wiz.effects.size(); ++efIdx) {
        const auto &ef = wiz.effects[efIdx];
        if (!ef.active || !ef.extended)
          continue;
        const auto &ex = *ef.extended;
        std::uint32_t pe32Et = 0u;
        if (ex.kind == cs::NativeExtendedEffectKind::persistentZone) {
          if (ef.spell == 33u)
            pe32Et = (ex.appliedCount == 0u) ? 25u : 26u; // Gooey Blob
          else if (ef.spell == 58u)
            pe32Et = 14u; // Fire
          else if (ef.spell == 65u)
            pe32Et = 33u; // Pestilence totem
          else if (ef.spell == 35u)
            pe32Et = 56u; // Tangle Vine
        } else if (ex.kind == cs::NativeExtendedEffectKind::totem &&
                   (ef.spell == 69u || ef.spell == 70u || ef.spell == 91u || ef.spell == 92u)) {
          pe32Et = 33u; // Totem (Guardian / Fear / Life / Lorelei)
        }
        if (pe32Et == 0u)
          continue;
        if (pe32Et == 14u) {
          // Exact Chaos.exe ET 14 (SPELL_58 Fire active ground tiles, 0x004951f8 + 0x00497e89):
          // Export every live, non-cancelled tile in ex.trailCells (skipping un-landed BlastWave
          // placeholders whose trailCells are empty) with exact TileDef (+0x190), remainingTicks
          // (+0x1d2), aux1d6 (+0x1d6), aux1da (+0x1da), and attached Effects3.ani sequence/frame.
          if (ex.hopsRemaining == 64u) {
            for (std::size_t k = 0u; k < ex.trailCells.size(); ++k) {
              const unsigned packedMeta =
                  (k < ef.placement.parameters.size())
                      ? ef.placement.parameters[k]
                      : ((k - ef.placement.parameters.size() < ex.fireTileMeta.size())
                             ? ex.fireTileMeta[k - ef.placement.parameters.size()]
                             : 0u);
              const unsigned birthTick =
                  (k < ex.fireTileBirthTicks.size())
                      ? ex.fireTileBirthTicks[k]
                      : (((packedMeta & 0x7ffu) == 0x7ffu) ? UINT32_MAX : (packedMeta & 0x7ffu));
              if (birthTick == UINT32_MAX)
                continue;
              const auto fc = ex.trailCells[k];
              if (fc.x < 0 || fc.x >= mapW || fc.y < 0 || fc.y >= mapH ||
                  fc.z < 0 || fc.z >= mapD)
                continue;
              const std::uint64_t fk =
                  (std::uint64_t(efIdx & 0xffu) << 40u) |
                  (std::uint64_t(ef.generation & 0xffffu) << 24u) |
                  (std::uint64_t(fc.x & 0xff) << 16u) |
                  (std::uint64_t(fc.y & 0xff) << 8u) |
                  std::uint64_t(fc.z & 0xff);
              std::uint16_t spawnKind = 0u;
              if (const auto skIt = wiz.fireTileSpawnKinds.find(fk);
                  skIt != wiz.fireTileSpawnKinds.end()) {
                spawnKind = skIt->second;
              } else {
                const std::size_t cIdx = static_cast<std::size_t>(cellOrdinal(fc.x, fc.y, fc.z));
                if (cIdx < c.native.cells.size())
                  spawnKind = c.native.cells[cIdx].kind;
              }
              const unsigned savedBurnC4 = (packedMeta >> 11u) & 0x7ffu;
              const unsigned burnC4 = savedBurnC4 != 0u ? savedBurnC4 : terrainBurnC4(spawnKind);
              const unsigned age = (c.native.tick >= birthTick) ? (c.native.tick - birthTick) : 0u;
              const unsigned animVar = fireAnimVariantForTile(spawnKind);
              static constexpr std::array<unsigned, 4> kOutroFrames{7u, 5u, 7u, 6u};
              const unsigned firstChk = (animVar == 2u) ? 27u : 28u;
              const unsigned loopOp = (animVar == 2u) ? 28u : 29u;
              const unsigned loopStartPc = (animVar == 2u) ? 8u : 9u;
              const unsigned effTarget = burnC4 + 1u;
              const unsigned breakAtEff =
                  (effTarget <= firstChk)
                      ? firstChk
                      : (firstChk + ((effTarget - firstChk + 20u) / 21u) * 21u);
              const unsigned expiryAge = breakAtEff + kOutroFrames[animVar] + 1u;
              if (age >= expiryAge)
                continue;
              auto eidOpt = allocEffectId();
              if (!eidOpt)
                break;
              const unsigned effAge = (age >= burnC4 + 1u) ? (age - 1u) : age;
              unsigned pc = 2u;
              if (effAge < firstChk) {
                pc = 2u + effAge;
              } else if (age <= burnC4 || effAge < breakAtEff) {
                pc = loopStartPc + ((effAge - firstChk) % 21u);
              } else {
                pc = (loopOp + 2u) + (effAge - breakAtEff);
              }
              std::int32_t remTicks =
                  static_cast<std::int32_t>(burnC4) - static_cast<std::int32_t>(age);
              // Exact Chaos.exe Anim::Load (0x46538d) clears breakFlag=0; if this tile
              // already triggered breakFlag=1 (age >= burnC4 + 1) while still inside the
              // 21-tick animation loop (pc <= loopOp), re-arm remainingTicks=0 so Wine
              // sets breakFlag=1 cleanly on exportTick + 1 instead of looping forever.
              if (remTicks < 0 && pc <= loopOp)
                remTicks = 0;

              assets::SavedWorldEffect se{};
              se.effectId = *eidOpt;
              se.active = true;
              se.effectType = 14u;
              se.tileX = fc.x;
              se.tileY = fc.y;
              se.tileZ = fc.z;
              se.worldX = fc.x * 32 + 16;
              se.worldY = fc.y * 32 + 16;
              se.worldZ = fc.z * 16;
              se.fineX = se.worldX;
              se.fineY = se.worldY;
              se.fineZ = se.worldZ;
              se.dstFineX = se.fineX;
              se.dstFineY = se.fineY;
              se.dstFineZ = se.fineZ;
              if (auto sit = nativeSlotToPe32Id.find(ex.source); sit != nativeSlotToPe32Id.end())
                se.sourceCreatureId = static_cast<std::int32_t>(sit->second);
              if (auto tit = nativeSlotToPe32Id.find(ex.target); tit != nativeSlotToPe32Id.end())
                se.targetCreatureId = static_cast<std::int32_t>(tit->second);
              se.spellId = 58;
              const int peOwner = mission.pe32OwnerForNativeOwner(static_cast<int>(ex.owner));
              se.owner = peOwner;
              se.armyOwner212 = peOwner;
              se.attached = 1u;
              se.aniResourceIdx = 3; // Effects3.ani
              se.anim = {animVar, 0u, 0u, pc};
              se.effectTableIdx190 =
                  spawnKind != 0u ? static_cast<std::int32_t>(spawnKind) : -1;
              se.mapCellOrdinal194 = cellOrdinal(fc.x, fc.y, fc.z);
              se.linkedObjId198 = -1;
              se.remainingTicks = remTicks;
              se.aux1d6 = static_cast<std::int32_t>(spreadPeriod) -
                          static_cast<std::int32_t>(effAge % (spreadPeriod + 1u));
              se.aux1da = static_cast<std::int32_t>(fireData1) -
                          static_cast<std::int32_t>(effAge % (fireData1 + 1u));
              exportedEffects.push_back(std::move(se));
            }
            continue;
          }
          if (ef.placement.type != 14u && ex.radius > 1u)
            continue;
        }
        auto eidOpt = allocEffectId();
        if (!eidOpt)
          break;
        assets::SavedWorldEffect se{};
        se.effectId = *eidOpt;
        se.active = true;
        se.effectType = pe32Et;
        // Exact Native semantics: ex.aim is the effect's world landing cell (ex.origin is caster cell).
        // For ET 33 Totems (0x00490110), saved tileZ rests at baseZ + (pillarHeight - 1).
        int effZ = ex.aim.z;
        if (pe32Et == 33u) {
          const auto pillarSpec = game::pe32TotemPillarSpec(ef.spell);
          if (pillarSpec.valid && pillarSpec.pillarHeight > 1)
            effZ += (pillarSpec.pillarHeight - 1);
        }
        se.tileX = ex.aim.x;
        se.tileY = ex.aim.y;
        se.tileZ = effZ;
        se.worldX = se.tileX * 32 + 16;
        se.worldY = se.tileY * 32 + 16;
        se.worldZ = se.tileZ * 16;
        se.fineX = se.worldX;
        se.fineY = se.worldY;
        se.fineZ = se.worldZ;
        se.dstFineX = se.fineX;
        se.dstFineY = se.fineY;
        se.dstFineZ = se.fineZ;
        if (auto sit = nativeSlotToPe32Id.find(ex.source); sit != nativeSlotToPe32Id.end())
          se.sourceCreatureId = static_cast<std::int32_t>(sit->second);
        if (auto tit = nativeSlotToPe32Id.find(ex.target); tit != nativeSlotToPe32Id.end())
          se.targetCreatureId = static_cast<std::int32_t>(tit->second);
        se.spellId = static_cast<std::int32_t>(ef.spell);
        const int peOwner = mission.pe32OwnerForNativeOwner(static_cast<int>(ex.owner));
        se.owner = (pe32Et == 25u || pe32Et == 26u)
                       ? static_cast<std::int32_t>(
                             ef.placement.parameters[4] > 0u ? ef.placement.parameters[4]
                                                             : ex.remainingTicks)
                       : peOwner;
        se.armyOwner212 = peOwner;
        se.attached = 0u;
        se.aniResourceIdx = -1;
        se.anim = {0xffffffffu, 0u, 0u, 0u};
        se.effectTableIdx190 = static_cast<std::int32_t>(ef.spell);
        se.mapCellOrdinal194 = cellOrdinal(se.tileX, se.tileY, se.tileZ);
        se.linkedObjId198 = -1;
        se.remainingTicks = static_cast<std::int32_t>(std::max<unsigned>(1u, ex.remainingTicks));
        se.aux1d6 = static_cast<std::int32_t>(ex.pulseCounter);
        if (pe32Et == 14u) {
          const std::size_t cIdx = static_cast<std::size_t>(
              std::max(0, cellOrdinal(se.tileX, se.tileY, se.tileZ)));
          const std::uint16_t spawnKind =
              cIdx < c.native.cells.size() ? c.native.cells[cIdx].kind : 0u;
          const unsigned animVar = fireAnimVariantForTile(spawnKind);
          se.attached = 1u;
          se.aniResourceIdx = 3;
          se.anim = {animVar, 0u, 0u, 2u};
          se.effectTableIdx190 =
              spawnKind != 0u ? static_cast<std::int32_t>(spawnKind) : -1;
          se.aux1d6 = static_cast<std::int32_t>(ex.hopsRemaining);
          se.aux1da = static_cast<std::int32_t>(fireData1);
        } else if (pe32Et == 25u) {
          // Exact Chaos.exe 0x00495659 (ET 25 GOOEY_BLOBSTART, ANI_41 = EFFECTS0 seq 0):
          // Wine advances GOOEY_BLOBSTART warmup via its attached 14-frame animation and
          // initializes aux1d6 (+0x1d6) to SPELL_33.Data1 (18).
          se.attached = 1u;
          se.aniResourceIdx = 0; // EFFECTS0.ani
          const std::uint32_t frameIdx =
              (ex.pulseCounter < 13u) ? static_cast<std::uint32_t>(13u - ex.pulseCounter) : 0u;
          se.anim = {0u, 0u, 0u, frameIdx};
          se.aux1d6 = static_cast<std::int32_t>(ex.pulseInterval > 0u ? ex.pulseInterval : 18u);
        } else if (pe32Et == 26u) {
          // Exact Chaos.exe 0x0049566a (ET 26 GOOEY_BLOBNORM, ANI_42 = EFFECTS0 seq 1..3).
          se.attached = 1u;
          se.aniResourceIdx = 0; // EFFECTS0.ani
          se.anim = {1u, 0u, 0u, 0u};
        }
        exportedEffects.push_back(std::move(se));
      }
    }
  }

  // Sync map cells if dimensions match: preserve terrain edits (craters, collapsed
  // bridges, opened doors, Gooey Blob flags) while restoring solid-terrain bit 0x0001,
  // clearing stale spatial links (+0x02/+0x04/+0x06), and re-stamping exact living
  // creature footprints (origin 0x0001, non-origin 0x0002, creatureId) and objects.
  std::vector<assets::SavedWorldMapCell> exportedCells;
  std::size_t modifiedCellsCount = 0u;
  if ((!hasTemplate && !c.native.cells.empty()) ||
      (c.native.cells.size() == savedWorld.mapCells.size() && !savedWorld.mapCells.empty())) {
    if (hasTemplate) {
      exportedCells = savedWorld.mapCells;
    } else {
      exportedCells.resize(c.native.cells.size());
    }
    std::unordered_set<std::uint16_t> liveEffectIds;
    if (exportEffects) {
      for (const auto &se : exportedEffects)
        liveEffectIds.insert(static_cast<std::uint16_t>(se.effectId));
    }
    for (std::size_t i = 0u; i < exportedCells.size(); ++i) {
      const std::uint16_t nk = static_cast<std::uint16_t>(c.native.cells[i].kind);
      const std::uint16_t nl = static_cast<std::uint16_t>(c.native.cells[i].links);
      std::uint16_t nf = static_cast<std::uint16_t>(c.native.cells[i].flags & ~0x0003u);
      // Exact Chaos.exe MapCell+0x0a: solid terrain tiles (classification_94 == 16)
      // carry 0x0001u alongside creature occupancy bits.
      if (nk != 0u && nk < loaded.profile.native.terrain.size() &&
          loaded.profile.native.terrain[nk].classification_94 == 16) {
        nf |= 0x0001u;
      }
      if (hasTemplate && (exportedCells[i].tileKind != nk ||
                          (exportedCells[i].flags & ~0x0003u) != (nf & ~0x0003u)))
        ++modifiedCellsCount;
      exportedCells[i].tileKind = nk;
      exportedCells[i].links = nl;
      exportedCells[i].flags = nf;
      exportedCells[i].creatureId = 0xffffu;
      if (exportObjects)
        exportedCells[i].objectId = 0xffffu;
      if (exportEffects && exportedCells[i].effectHead != 0xffffu &&
          liveEffectIds.find(exportedCells[i].effectHead) == liveEffectIds.end()) {
        exportedCells[i].effectHead = 0xffffu;
      }
    }
    if (!hasTemplate && exportEffects) {
      for (auto &se : exportedEffects) {
        if (!se.active || se.mapCellOrdinal194 < 0)
          continue;
        const std::size_t ord = static_cast<std::size_t>(se.mapCellOrdinal194);
        if (ord >= exportedCells.size())
          continue;
        se.field1a0 = exportedCells[ord].effectHead;
        exportedCells[ord].effectHead = static_cast<std::uint16_t>(se.effectId);
      }
    }
    const int mapW = std::max(1, c.world.dimensions.x);
    const int mapH = std::max(1, c.world.dimensions.y);
    const int mapD = std::max(1, c.world.dimensions.z);
    auto wrapCellIdx = [&](int x, int y, int z) -> std::optional<std::size_t> {
      if (z < 0 || z >= mapD)
        return std::nullopt;
      const int wx = ((x % mapW) + mapW) % mapW;
      const int wy = ((y % mapH) + mapH) % mapH;
      const std::size_t idx =
          (static_cast<std::size_t>(z) * static_cast<std::size_t>(mapH) +
           static_cast<std::size_t>(wy)) *
              static_cast<std::size_t>(mapW) +
          static_cast<std::size_t>(wx);
      if (idx >= exportedCells.size())
        return std::nullopt;
      return idx;
    };
    // Stamp living creature footprints: creatureId = pe32Id, flags |= 0x0001 (origin) or 0x0002 (non-origin).
    for (unsigned slot = 0u; slot < c.world.creatures.size(); ++slot) {
      const auto &a = c.world.creatures[slot];
      if (!a.ai.active || a.ai.health == 0u)
        continue;
      const auto peIt = nativeSlotToPe32Id.find(slot);
      if (peIt == nativeSlotToPe32Id.end())
        continue;
      const std::uint16_t pe32Cid = static_cast<std::uint16_t>(peIt->second);
      const int span = std::max(1, int(a.width));
      const int h = std::max(1, int(a.height));
      for (int dz = 0; dz < h; ++dz) {
        for (int dy = 0; dy < span; ++dy) {
          for (int dx = 0; dx < span; ++dx) {
            if (auto idx = wrapCellIdx(a.ai.position.x + dx, a.ai.position.y + dy,
                                       a.ai.position.z + dz)) {
              exportedCells[*idx].creatureId = pe32Cid;
              exportedCells[*idx].flags |=
                  (dx == 0 && dy == 0 && dz == 0) ? 0x0001u : 0x0002u;
            }
          }
        }
      }
    }
    if (exportObjects) {
      for (auto &obj : exportedObjects) {
        if (!obj.active)
          continue;
        obj.field28 = 0xffffu;
        if (obj.tileX < 0 || obj.tileX >= mapW || obj.tileY < 0 || obj.tileY >= mapH ||
            obj.tileZ < 0 || obj.tileZ >= mapD)
          continue;
        const std::size_t idx =
            (static_cast<std::size_t>(obj.tileZ) * static_cast<std::size_t>(mapH) +
             static_cast<std::size_t>(obj.tileY)) *
                static_cast<std::size_t>(mapW) +
            static_cast<std::size_t>(obj.tileX);
        if (idx < exportedCells.size()) {
          obj.field28 = exportedCells[idx].objectId;
          exportedCells[idx].objectId = static_cast<std::uint16_t>(obj.objectId);
        }
      }
    }
  }

  // Export live persistent 3D FOW explored shroud grid (Map+0x7dc, map-byte-state).
  std::vector<std::int8_t> exportedShroud;
  std::uint32_t exportedShroudHash = 0u;
  std::uint32_t exportedShroudExplored = 0u;
  std::uint32_t postLoadShroudHash = 0u;
  std::uint32_t postLoadShroudExplored = 0u;
  std::size_t modifiedShroudCellsCount = 0u;
  if (exportShroud && fowGrid &&
      ((!hasTemplate && !fowGrid->shroudGrid().empty()) ||
       (!savedWorld.mapShroudGrid.empty() &&
        fowGrid->shroudGrid().size() == savedWorld.mapShroudGrid.size()))) {
    exportedShroud = fowGrid->shroudGrid();
    if (hasTemplate) {
      for (std::size_t i = 0u; i < exportedShroud.size(); ++i) {
        if (exportedShroud[i] != savedWorld.mapShroudGrid[i])
          ++modifiedShroudCellsCount;
      }
    } else {
      for (std::int8_t sv : exportedShroud) {
        if (sv > -127)
          ++modifiedShroudCellsCount;
      }
    }
    exportedShroudHash = fnv1a32FowGrid(exportedShroud, exportedShroudExplored);
    // Exact Chaos.exe LoadGame -> Map::Load (0x00501e00): loading a .sav restores
    // Map+0x7dc from map-byte-state and immediately runs a full force-refresh FOW
    // sweep on all living allied creatures at exportTick before emitting FOW_HASH.
    auto postLoadGrid = *fowGrid;
    postLoadGrid.requestForceRefresh();
    enc::Pe32FowDriver postLoadDriver;
    enc::Pe32FowDriver::StepOptions plOpts{};
    plOpts.localOwner =
        (c.world.localOwner >= 0 && c.world.localOwner < 8) ? c.world.localOwner : 0;
    plOpts.detectSpawnsAndTeleports = false;
    plOpts.suppressHermesFallback = true;
    plOpts.strictPe32ImmediateReveal = true;
    (void)postLoadDriver.step(postLoadGrid, c, plOpts);
    postLoadShroudHash = fnv1a32FowGrid(postLoadGrid.shroudGrid(), postLoadShroudExplored);
  } else if (!savedWorld.mapShroudGrid.empty()) {
    exportedShroudHash = fnv1a32FowGrid(savedWorld.mapShroudGrid, exportedShroudExplored);
    postLoadShroudHash = exportedShroudHash;
    postLoadShroudExplored = exportedShroudExplored;
  }

  // Export live EVT script states (EventManager::Save records-1148), campaign EVT
  // boolean flags (0x006f3808 at save.scriptState[0x3200..0x323b]), and ScriptState
  // character roster statuses/creatureIds (0x006f37f8 at save.scriptState[0..0x31ff]).
  const auto afterRunnerSnap = mission.runner().snapshot();
  std::vector<assets::SavedWorldEvent> exportedEvents;
  std::vector<assets::SavedWorldEvent> modifiedEventsList;
  std::size_t modifiedEventsCount = 0u;
  if (exportEvents && !savedWorld.events.empty()) {
    exportedEvents = savedWorld.events;
    std::unordered_map<std::uint32_t, std::size_t> evIdxById;
    evIdxById.reserve(exportedEvents.size());
    for (std::size_t i = 0u; i < exportedEvents.size(); ++i)
      evIdxById[exportedEvents[i].eventId] = i;

    const auto &scriptEvents = mission.runner().script().events;
    for (std::size_t i = 0u;
         i < scriptEvents.size() && i < afterRunnerSnap.slots.size() &&
         i < initRunnerSnap.slots.size();
         ++i) {
      const auto &ev = scriptEvents[i];
      const auto it = evIdxById.find(ev.id);
      if (it == evIdxById.end())
        continue;
      const auto &initSlot = initRunnerSnap.slots[i];
      const auto &curSlot = afterRunnerSnap.slots[i];
      if (runnerSlotEqual(initSlot, curSlot))
        continue; // Preserve untouched original .sav event bytes verbatim.

      auto &se = exportedEvents[it->second];
      const auto origSe = se;
      const std::int32_t limit = ev.numberOfActions.value_or(1);
      se.valid = ev.valid;
      se.artefactTriggerCount = curSlot.artefactTriggerCount;

      if (curSlot.completed) {
        se.state = 2u;
        se.remainingActions = 0;
        se.prePause = 0;
        se.postPause = 0;
      } else if (curSlot.prePauseRemaining >= 0) {
        se.state = 1u;
        se.prePause = curSlot.prePauseRemaining;
        se.postPause = 0;
        se.remainingActions =
            (limit <= 0) ? -1
                         : std::max<std::int32_t>(0, limit - int(curSlot.actionsExecuted));
      } else if (curSlot.postPauseRemaining > 0) {
        se.state = 1u;
        se.prePause = 0;
        se.postPause = curSlot.postPauseRemaining;
        se.remainingActions =
            (limit <= 0) ? -1
                         : std::clamp<std::int32_t>(limit - int(curSlot.actionsExecuted) + 1, 1,
                                                    limit);
      } else if (curSlot.activeCommand) {
        se.state = 1u;
        se.prePause = 0;
        se.postPause = 0;
        se.remainingActions =
            (limit <= 0) ? -1
                         : std::clamp<std::int32_t>(limit - int(curSlot.actionsExecuted) + 1, 1,
                                                    limit);
      } else if (curSlot.activeDialogue || curSlot.dialogueDismissRemaining > 0) {
        se.state = 1u;
        se.prePause = 0;
        se.postPause = 0;
        se.remainingActions =
            (limit <= 0) ? -1
                         : std::max<std::int32_t>(0, limit - int(curSlot.actionsExecuted));
      } else {
        se.state = 0u;
        se.remainingActions =
            (limit <= 0) ? -1
                         : std::max<std::int32_t>(0, limit - int(curSlot.actionsExecuted));
        se.prePause = (origSe.state == 0u) ? origSe.prePause : 0;
        se.postPause = (origSe.state == 0u) ? origSe.postPause : 0;
      }

      if (se.valid != origSe.valid || se.state != origSe.state ||
          se.remainingActions != origSe.remainingActions || se.prePause != origSe.prePause ||
          se.postPause != origSe.postPause ||
          se.artefactTriggerCount != origSe.artefactTriggerCount) {
        ++modifiedEventsCount;
        modifiedEventsList.push_back(se);
      }
    }
  }

  // Sync live campaign EVT boolean flags (0x006f3808) & ScriptState character roster
  // (0x006f37f8) into save.scriptState (size 0x3268 = 200*0x40 + 60 flags + 44 region flags).
  if (exportEvents && save.scriptState.size() == 0x3268u) {
    constexpr std::size_t kScriptCharCount = 200u;
    constexpr std::size_t kScriptCharStride = 0x40u;
    constexpr std::size_t kScriptFlagsOff = kScriptCharCount * kScriptCharStride; // 0x3200
    constexpr std::size_t kScriptFlagsLen = 60u;
    std::fill(save.scriptState.begin() + static_cast<std::ptrdiff_t>(kScriptFlagsOff),
              save.scriptState.begin() + static_cast<std::ptrdiff_t>(kScriptFlagsOff + kScriptFlagsLen),
              std::uint8_t(0u));
    for (std::int32_t flagId : afterRunnerSnap.activeFlags) {
      if (flagId >= 0 && static_cast<std::size_t>(flagId) < kScriptFlagsLen)
        save.scriptState[kScriptFlagsOff + static_cast<std::size_t>(flagId)] = 1u;
    }

    // Update ScriptState roster entries for named actors deployed/killed/exited pre-export.
    std::unordered_map<std::string, std::pair<std::int32_t, std::int32_t>> actorStatusByLower;
    for (const auto &b : mission.actors()) {
      if (b.name.empty())
        continue;
      std::int32_t peId = -1;
      if (auto it = nativeSlotToPe32Id.find(b.slot); it != nativeSlotToPe32Id.end())
        peId = static_cast<std::int32_t>(it->second);
      std::int32_t status = 1; // 1 = ALIVE_IN_BATTLE
      if (b.exited) {
        status = 4; // 4 = EXITED_FROM_BATTLE
        peId = -1;
      } else if (b.slot < c.world.creatures.size()) {
        const auto &cr = c.world.creatures[b.slot];
        if (!cr.ai.active || cr.ai.health == 0u)
          status = 2; // 2 = DEAD_IN_BATTLE
      }
      actorStatusByLower[asciiLowerStr(b.name)] = {status, peId};
    }
    for (std::size_t s = 0u; s < kScriptCharCount; ++s) {
      const std::size_t off = s * kScriptCharStride;
      const std::uint32_t valid =
          std::uint32_t(save.scriptState[off + 0u]) |
          (std::uint32_t(save.scriptState[off + 1u]) << 8u) |
          (std::uint32_t(save.scriptState[off + 2u]) << 16u) |
          (std::uint32_t(save.scriptState[off + 3u]) << 24u);
      if (valid == 0u)
        continue;
      std::size_t len = 0u;
      while (len < 32u && save.scriptState[off + 0x04u + len] != 0u)
        ++len;
      const std::string name(reinterpret_cast<const char *>(save.scriptState.data() + off + 0x04u),
                             len);
      if (const auto it = actorStatusByLower.find(asciiLowerStr(name));
          it != actorStatusByLower.end()) {
        putLe32(save.scriptState, off + 0x24u, static_cast<std::uint32_t>(it->second.first));
        putLe32(save.scriptState, off + 0x28u, static_cast<std::uint32_t>(it->second.second));
      }
    }
  }

  // Export live diplomacy state slots (eight-state-slots: friendly, canView, allianceLocked).
  std::vector<assets::SavedWorldStateSlot> exportedStateSlots;
  std::size_t modifiedDiplomacyCount = 0u;
  if (exportDiplomacy && !savedWorld.stateSlots.empty()) {
    exportedStateSlots = savedWorld.stateSlots;
    std::array<int, 8> peToNativeOwner{};
    peToNativeOwner.fill(-1);
    for (int nat = 0; nat < 8; ++nat) {
      const int pe = mission.pe32OwnerForNativeOwner(nat);
      if (pe >= 0 && pe < 8 && peToNativeOwner[static_cast<std::size_t>(pe)] < 0)
        peToNativeOwner[static_cast<std::size_t>(pe)] = nat;
    }
    const auto &dip = afterRunnerSnap.diplomacy;
    auto findDipIdx = [&](const std::string &name) -> int {
      const std::string low = asciiLowerStr(name);
      for (std::size_t i = 0u; i < dip.armyNames.size(); ++i) {
        if (asciiLowerStr(dip.armyNames[i]) == low)
          return static_cast<int>(i);
      }
      return -1;
    };
    std::array<int, 8> peToDipIdx{};
    peToDipIdx.fill(-1);
    for (const auto &ss : exportedStateSlots) {
      if (ss.slot < 8u && !ss.name.empty())
        peToDipIdx[ss.slot] = findDipIdx(ss.name);
    }
    for (auto &ss : exportedStateSlots) {
      if (!ss.hasDiplomacy || ss.slot >= 8u)
        continue;
      const int natA = peToNativeOwner[ss.slot];
      const int dipA = peToDipIdx[ss.slot];
      for (std::size_t peB = 0u; peB < 8u; ++peB) {
        const int natB = peToNativeOwner[peB];
        if (natA >= 0 && natB >= 0) {
          const std::uint8_t newFriendly =
              c.world.relation[static_cast<std::size_t>(natA)][static_cast<std::size_t>(natB)] != 0
                  ? 1u
                  : 0u;
          if (ss.friendly[peB] != newFriendly) {
            ss.friendly[peB] = newFriendly;
            ++modifiedDiplomacyCount;
          }
          if (c.native.ownerVisibility) {
            const std::uint8_t newView =
                c.native.ownerVisibility->sharing[static_cast<std::size_t>(natA)]
                                                 [static_cast<std::size_t>(natB)] != 0
                    ? 1u
                    : 0u;
            if (ss.canView[peB] != newView) {
              ss.canView[peB] = newView;
              ++modifiedDiplomacyCount;
            }
          }
        }
        const int dipB = peToDipIdx[peB];
        if (dipA >= 0 && dipB >= 0 &&
            static_cast<std::size_t>(dipA) < dip.allianceLockMatrix.size() &&
            static_cast<std::size_t>(dipB) <
                dip.allianceLockMatrix[static_cast<std::size_t>(dipA)].size()) {
          const std::uint8_t newLock =
              dip.allianceLockMatrix[static_cast<std::size_t>(dipA)]
                                    [static_cast<std::size_t>(dipB)] != 0u
                  ? 1u
                  : 0u;
          if (ss.allianceLocked[peB] != newLock) {
            ss.allianceLocked[peB] = newLock;
            ++modifiedDiplomacyCount;
          }
        }
      }
    }
  }

  // Export live Magic Mist columns (optional-records-6, SPELL_77).
  std::vector<assets::SavedWorldMagicMistColumn> exportedMistColumns;
  bool shouldPatchMist = false;
  const std::uint32_t effMapW =
      hasTemplate ? savedWorld.mapWidth : static_cast<std::uint32_t>(std::max(0, c.world.dimensions.x));
  const std::uint32_t effMapH =
      hasTemplate ? savedWorld.mapHeight : static_cast<std::uint32_t>(std::max(0, c.world.dimensions.y));
  if (exportMist && effMapW > 0u && effMapH > 0u && c.native.wizards) {
    const bool hadMistBlock = !hasTemplate || std::any_of(
        savedWorld.blocks.begin(), savedWorld.blocks.end(),
        [](const auto &blk) { return blk.name == "optional-records-6"; });
    if (hadMistBlock) {
      for (std::size_t ei = 0u; ei < c.native.wizards->effects.size(); ++ei) {
        const auto &ef = c.native.wizards->effects[ei];
        if (!ef.active || ef.spell != 77u || !ef.extended)
          continue;
        const auto &ex = *ef.extended;
        const std::uint64_t mistKey =
            (static_cast<std::uint64_t>(ei) << 32u) | static_cast<std::uint64_t>(ef.generation);
        const auto mit = c.native.wizards->magicMistColumns.find(mistKey);
        if (mit == c.native.wizards->magicMistColumns.end())
          continue;
        const std::uint16_t life =
            static_cast<std::uint16_t>(std::clamp<unsigned>(ex.remainingTicks, 1u, 65535u));
        for (const auto &[colKey, zRange] : mit->second) {
          const std::uint32_t cx = colKey & 0xffffu;
          const std::uint32_t cy = (colKey >> 16u) & 0xffffu;
          if (cx >= effMapW || cy >= effMapH)
            continue;
          assets::SavedWorldMagicMistColumn col{};
          col.x = cx;
          col.y = cy;
          col.zMin = static_cast<std::int8_t>(std::clamp(zRange.first, -128, 127));
          col.zMax = static_cast<std::int8_t>(std::clamp(zRange.second, -128, 127));
          col.life = life;
          exportedMistColumns.push_back(col);
        }
      }
      if (!exportedMistColumns.empty() || (hasTemplate && !savedWorld.magicMistColumns.empty()))
        shouldPatchMist = true;
    }
  }

  const assets::SavedWorldCreatureSchedulerPatch schedPatch{
      static_cast<std::uint32_t>(std::max(0, c.scheduler.cursor)),
      static_cast<std::uint32_t>(std::max(0, c.scheduler.phase20)) % 20u,
      c.native.ownerVisibility ? (c.native.ownerVisibility->scan.phase % 30u) : 0u,
      static_cast<std::uint32_t>(std::max(0, c.scheduler.phase90)) % 90u,
      /*clearPendingRoute=*/true,
  };

  if (hasTemplate) {
    assets::SavedWorldLivePatch patch{};
    patch.worldTick = c.native.tick;
    if (!exportedCells.empty())
      patch.mapCells = &exportedCells;
    if (!exportedShroud.empty())
      patch.mapShroudGrid = &exportedShroud;
    if (modifiedDiplomacyCount > 0u)
      patch.stateSlots = &exportedStateSlots;
    if (shouldPatchMist)
      patch.magicMistColumns = &exportedMistColumns;
    if (!exportedEvents.empty())
      patch.events = &exportedEvents;
    patch.creatures = &exportedCreatures;
    if (exportEffects)
      patch.effects = &exportedEffects;
    if (exportObjects)
      patch.worldObjects = &exportedObjects;
    patch.creatureScheduler = schedPatch;

    auto reenc = assets::applySavedWorldLivePatch(savedWorld, patch);
    if (const auto *e = std::get_if<assets::PersistenceError>(&reenc)) {
      std::cerr << "applySavedWorldLivePatch failed: " << e->detail << "\n";
      return 1;
    }
    save.worldTail = std::move(std::get<assets::WorldReencodeResult>(reenc).worldTail);
  } else {
    // Template-free synthesis: construct a complete retail Version-20 SavedGame
    // + SavedWorld purely from live Native simulation state with zero seed .sav!
    assets::SavedGameSynthesisInput synth{};
    synth.realmName = realm;
    synth.difficulty = static_cast<std::uint32_t>(std::clamp(difficulty, 0, 3));
    synth.battleRegionId = static_cast<std::uint32_t>(std::max(1, regionId));
    synth.battlePrngSeed = seed;
    synth.playerName = loaded.missionConfig.playerName.empty() ? "Cornelius"
                                                               : loaded.missionConfig.playerName;
    if (c.native.wizards && !c.native.wizards->controllers.empty()) {
      const auto &pctrl = c.native.wizards->controllers[0];
      synth.playerMaxMana = static_cast<std::int32_t>(pctrl.maximumMana);
      for (std::uint32_t spId = 0u; spId < pctrl.learned.size(); ++spId) {
        if (pctrl.learned[spId])
          synth.playerUnlockedSpells.push_back(spId);
      }
      for (std::size_t ti = 0u; ti < 3u; ++ti)
        synth.playerTalismans[ti] = pctrl.spellbook.talismanCounts[ti];
      for (std::uint32_t ing = 0u; ing < pctrl.spellbook.ingredients.size(); ++ing) {
        if (pctrl.spellbook.ingredients[ing] > 0u)
          synth.playerIngredients.push_back(ing);
      }
    }
    if (!c.world.creatures.empty()) {
      synth.playerMaxHealth = static_cast<std::int32_t>(c.world.creatures[0].ai.maximumHealth);
      if (c.world.creatures[0].intelligence > 0)
        synth.playerIntelligence = c.world.creatures[0].intelligence;
    }
    if (!loaded.profile.wizardPe32ScaledStats.empty()) {
      const auto &pws = loaded.profile.wizardPe32ScaledStats[0];
      if (pws.controlLimit > 0)
        synth.playerControlLimit = pws.controlLimit;
      if (pws.magicResist > 0)
        synth.playerMagicResistance = pws.magicResist;
    }
    // Load RealmView.cfg when present in the game install so realm wizard/region tables are authentic.
    {
      assets::Bytes realmCfgBytes;
      const auto rpath = std::filesystem::path(installDir) / "Realms" / realm / "RealmView.cfg";
      if (readFileBytes(rpath.string(), realmCfgBytes)) {
        auto decRc = assets::decodeRealmConfig(realmCfgBytes);
        if (const auto *rc = std::get_if<assets::RealmConfig>(&decRc))
          synth.realmConfig = *rc;
      }
    }
    // ScriptState character roster + active EVT flags.
    std::uint32_t nextCharSlot = 0u;
    for (const auto &b : mission.actors()) {
      if (b.name.empty() || nextCharSlot >= 200u)
        continue;
      assets::SavedScriptCharacter sc{};
      sc.slot = nextCharSlot++;
      sc.name = b.name;
      sc.creatureId = -1;
      if (auto it = nativeSlotToPe32Id.find(b.slot); it != nativeSlotToPe32Id.end())
        sc.creatureId = static_cast<std::int32_t>(it->second);
      sc.campaignStatus = 1;
      if (b.exited) {
        sc.campaignStatus = 4;
        sc.creatureId = -1;
      } else if (b.slot < c.world.creatures.size()) {
        const auto &cr = c.world.creatures[b.slot];
        if (!cr.ai.active || cr.ai.health == 0u)
          sc.campaignStatus = 2;
      }
      synth.scriptCharacters.push_back(std::move(sc));
    }
    for (std::int32_t fl : afterRunnerSnap.activeFlags) {
      if (fl >= 0 && fl < 60)
        synth.activeFlags.push_back(static_cast<std::uint32_t>(fl));
    }

    // World synthesis input.
    auto &sw = synth.world;
    sw.mapPath = loaded.terrainSpriteDir.empty() ? ("Realms\\" + realm + "\\Forest")
                                                 : loaded.terrainSpriteDir;
    for (char &ch : sw.mapPath) {
      if (ch == '/')
        ch = '\\';
    }
    sw.worldTick = c.native.tick;
    sw.mapWidth = static_cast<std::uint32_t>(std::max(0, c.world.dimensions.x));
    sw.mapHeight = static_cast<std::uint32_t>(std::max(0, c.world.dimensions.y));
    sw.mapDepth = static_cast<std::uint32_t>(std::max(0, c.world.dimensions.z));
    sw.waterLevel = loaded.profile.waterLevel;
    sw.mapCells = exportedCells;
    sw.mapShroudGrid = exportedShroud;
    if (loaded.profile.mps) {
      for (const auto &pt : loaded.profile.mps->powerPoints) {
        if (sw.placesOfPower.size() >= 15u)
          break;
        sw.placesOfPower.push_back({pt.x, pt.y, pt.z, 0, 100});
      }
    }
    for (const auto &ab : loaded.areas.allAreas()) {
      assets::SavedWorldEventArea ea{};
      ea.x1 = ab.minPoint.x;
      ea.y1 = ab.minPoint.y;
      ea.z1 = ab.minPoint.z;
      ea.x2 = ab.maxPoint.x;
      ea.y2 = ab.maxPoint.y;
      ea.z2 = ab.maxPoint.z;
      ea.name = ab.name;
      sw.mapEventAreas.push_back(std::move(ea));
    }
    // Synthesize eight-state-slots from live army owners + relation/visibility matrices.
    std::array<int, 8> peToNat{};
    peToNat.fill(-1);
    std::array<std::string, 8> peName{};
    for (int nat = 0; nat < 8; ++nat) {
      const int pe = mission.pe32OwnerForNativeOwner(nat);
      if (pe >= 0 && pe < 8 && peToNat[static_cast<std::size_t>(pe)] < 0)
        peToNat[static_cast<std::size_t>(pe)] = nat;
    }
    // Export live Map+0x1b0 (PoP lastSeenHolderOwner[15][8]) and Map+0x390
    // (ticksSinceSeen[15][8]) matching Chaos.exe Map::Save (0x00501b55..0x00501b79).
    sw.hasMapObservationIntel = true;
    for (std::size_t p = 0u; p < 15u; ++p) {
      for (std::size_t peO = 0u; peO < 8u; ++peO) {
        const int natO = peToNat[peO];
        if (natO >= 0 && natO < 8) {
          const int natHolder =
              c.native.mapObservationIntel.lastSeenHolderOwner[p][static_cast<std::size_t>(natO)];
          const std::uint32_t rawAge =
              c.native.mapObservationIntel.ticksSinceSeen[p][static_cast<std::size_t>(natO)];
          int peHolder = -1;
          if (natHolder >= 0 && natHolder < 8) {
            const int mapped = mission.pe32OwnerForNativeOwner(natHolder);
            if (mapped >= 0 && mapped < 8)
              peHolder = mapped;
          }
          sw.mapPopHolders1b0[p][peO] = peHolder;
          sw.mapPopTimers390[p][peO] =
              (rawAge >= game::kPe32ObservationPointUnseenAge) ? sw.worldTick : rawAge;
        } else {
          sw.mapPopHolders1b0[p][peO] = -1;
          sw.mapPopTimers390[p][peO] = sw.worldTick;
        }
      }
    }
    for (const auto &[armyLow, peIdx] : loaded.missionConfig.pe32ArmyIndices) {
      if (peIdx >= 0 && peIdx < 8 && peName[static_cast<std::size_t>(peIdx)].empty())
        peName[static_cast<std::size_t>(peIdx)] = armyLow;
    }
    for (const auto &b : mission.actors()) {
      const int pe = mission.pe32OwnerForNativeOwner(b.owner);
      if (pe >= 0 && pe < 8 && peName[static_cast<std::size_t>(pe)].empty() && !b.army.empty())
        peName[static_cast<std::size_t>(pe)] = b.army;
    }
    // Ensure every army/owner present in the region config, relation matrix, or
    // any active creature (plus the human player's PE32 army slot) has a state
    // slot so Chaos.exe reloads the full diplomacy matrix even for armies with
    // zero currently-living creatures.
    const int humanPe = mission.pe32OwnerForNativeOwner(0);
    std::set<int> neededPeOwners;
    if (humanPe >= 0 && humanPe < 8)
      neededPeOwners.insert(humanPe);
    else
      neededPeOwners.insert(0);
    for (const auto &[armyLow, peIdx] : loaded.missionConfig.pe32ArmyIndices) {
      (void)armyLow;
      if (peIdx >= 0 && peIdx < 8)
        neededPeOwners.insert(peIdx);
    }
    for (const auto &cr : exportedCreatures) {
      if (cr.owner >= 0 && cr.owner < 8)
        neededPeOwners.insert(cr.owner);
    }
    int nextAiWizIdx = 1;
    for (int pe : neededPeOwners) {
      assets::SavedWorldStateSlot ss{};
      ss.slot = static_cast<std::uint32_t>(pe);
      const bool isHumanPe = (pe == humanPe);
      ss.isHuman = isHumanPe;
      ss.hasDiplomacy = true;
      ss.wizardIndex = isHumanPe ? 0 : nextAiWizIdx++;
      if (isHumanPe)
        ss.name = synth.playerName;
      else if (!peName[static_cast<std::size_t>(pe)].empty())
        ss.name = peName[static_cast<std::size_t>(pe)];
      else
        ss.name = "Wandering";
      const int natA = peToNat[static_cast<std::size_t>(pe)];
      for (std::size_t peB = 0u; peB < 8u; ++peB) {
        const int natB = peToNat[peB];
        if (natA >= 0 && natB >= 0) {
          ss.friendly[peB] =
              c.world.relation[static_cast<std::size_t>(natA)][static_cast<std::size_t>(natB)] != 0
                  ? 1u
                  : 0u;
          if (c.native.ownerVisibility) {
            ss.canView[peB] =
                c.native.ownerVisibility->sharing[static_cast<std::size_t>(natA)]
                                                 [static_cast<std::size_t>(natB)] != 0
                    ? 1u
                    : 0u;
          }
        } else {
          ss.friendly[peB] = (static_cast<int>(peB) == pe) ? 1u : 0u;
        }
      }
      sw.stateSlots.push_back(std::move(ss));
    }
    sw.creatures = exportedCreatures;
    sw.creatureScheduler = schedPatch;
    if (exportEffects)
      sw.effects = exportedEffects;
    if (exportObjects)
      sw.worldObjects = exportedObjects;
    // Synthesize exact RegionManager navigation graph from c.native.regions.
    if (!c.native.regions.empty() && c.native.regions.size() <= 1345u) {
      sw.navigationRegions.reserve(c.native.regions.size());
      for (const auto &nr : c.native.regions) {
        assets::SavedWorldNavigationRegion sr{};
        sr.state = 1;
        sr.x = nr.position.x;
        sr.y = nr.position.y;
        sr.z = nr.position.z;
        sr.parameter = nr.parameter;
        sr.traffic = nr.traffic;
        for (std::size_t ci = 0u; ci < 18u; ++ci) {
          sr.connections[ci].cost = nr.connections[ci].cost;
          sr.connections[ci].destination = nr.connections[ci].destination;
          sr.connections[ci].clearance = nr.connections[ci].clearance;
        }
        sw.navigationRegions.push_back(sr);
      }
    }
    // Synthesize exact RegionManager stitched map section table (0x006eaf08+0x40bd)
    // so CollapseManager (0x0046f880) gets collapseBudget = 512 and EVT trap rotation works.
    if (loaded.profile.regionPlan && loaded.profile.regionPlan->side > 0u &&
        !loaded.profile.regionPlan->blocks.empty() &&
        loaded.profile.regionPlan->blocks.size() <= 36u) {
      const auto &plan = *loaded.profile.regionPlan;
      sw.mapSections.reserve(plan.blocks.size());
      for (const auto &blk : plan.blocks) {
        assets::SavedWorldMapSection sec{};
        sec.x0 = static_cast<std::int32_t>(blk.column * plan.side);
        sec.y0 = static_cast<std::int32_t>(blk.row * plan.side);
        sec.x1 = static_cast<std::int32_t>((blk.column + 1u) * plan.side);
        sec.y1 = static_cast<std::int32_t>((blk.row + 1u) * plan.side);
        sec.rotation = static_cast<std::int32_t>(blk.rotation % 4u);
        sec.sectionId = static_cast<std::int32_t>(blk.source);
        sec.collapseBudget = 512;
        sec.field11c = -1;
        sec.field120 = -1;
        sw.mapSections.push_back(std::move(sec));
      }
    }
    if (shouldPatchMist)
      sw.magicMistColumns = exportedMistColumns;
    sw.savedMaxManaSprites = loaded.profile.maxManaSprites;
    sw.savedManaSpriteRegenRate =
        loaded.profile.manaSpriteRegenRate > 0u ? loaded.profile.manaSpriteRegenRate : 5000u;
    sw.nextManaSpriteRegenTick = sw.savedManaSpriteRegenRate;

    auto synthRes = assets::synthesizeSavedGame(synth);
    if (const auto *e = std::get_if<assets::PersistenceError>(&synthRes)) {
      std::cerr << "synthesizeSavedGame failed: " << e->detail << "\n";
      return 1;
    }
    save = std::move(std::get<assets::SavedGame>(synthRes));
  }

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

  // Emit structured JSON metadata summarizing exported live creatures, statuses,
  // inventories, active effects, and world objects for bidirectional Wine assertions.
  std::sort(exportedCreatures.begin(), exportedCreatures.end(),
            [](const auto &a, const auto &b) { return a.creatureId < b.creatureId; });
  const auto &wiz0 = c.world.creatures[0];
  const auto *expWiz0 = [&]() -> const assets::SavedWorldCreature * {
    for (const auto &cr : exportedCreatures) {
      if (cr.creatureId == 0u)
        return &cr;
    }
    return nullptr;
  }();

  char shroudHashBuf[16];
  std::snprintf(shroudHashBuf, sizeof(shroudHashBuf), "0x%08x", exportedShroudHash);
  char postLoadShroudHashBuf[16];
  std::snprintf(postLoadShroudHashBuf, sizeof(postLoadShroudHashBuf), "0x%08x", postLoadShroudHash);

  std::cout << "{\"templateFree\": " << (hasTemplate ? "false" : "true")
            << ", \"startTick\": " << startTick
            << ", \"exportTick\": " << c.native.tick
            << ", \"commandsExecuted\": " << commandsExecuted
            << ", \"playerCell\": [" << (expWiz0 ? expWiz0->tileX : wiz0.ai.position.x) << ", "
            << (expWiz0 ? expWiz0->tileY : wiz0.ai.position.y) << ", "
            << (expWiz0 ? expWiz0->tileZ : wiz0.ai.position.z) << "]"
            << ", \"playerFine\": [" << (expWiz0 ? expWiz0->worldX : wiz0.finePosition.x) << ", "
            << (expWiz0 ? expWiz0->worldY : wiz0.finePosition.y) << ", "
            << (expWiz0 ? expWiz0->worldZ : wiz0.finePosition.z) << "]"
            << ", \"playerHp\": " << (expWiz0 ? expWiz0->health : int(wiz0.ai.health))
            << ", \"playerManaFp8\": "
            << (expWiz0 ? expWiz0->manaFp8 : int(c.native.wizards ? c.native.wizards->admission.resource[0] : 0u))
            << ", \"activeCreaturesCount\": " << exportedCreatures.size()
            << ", \"activeEffectsCount\": " << exportedEffects.size()
            << ", \"activeWorldObjectsCount\": " << exportedObjects.size()
            << ", \"removedWorldObjectsCount\": " << removedWorldObjectsCount
            << ", \"modifiedCellsCount\": " << modifiedCellsCount
            << ", \"shroudHash\": \"" << shroudHashBuf << "\""
            << ", \"shroudExplored\": " << exportedShroudExplored
            << ", \"postLoadShroudHash\": \"" << postLoadShroudHashBuf << "\""
            << ", \"postLoadShroudExplored\": " << postLoadShroudExplored
            << ", \"modifiedShroudCellsCount\": " << modifiedShroudCellsCount
            << ", \"modifiedDiplomacyCount\": " << modifiedDiplomacyCount
            << ", \"exportedMistColumnsCount\": " << exportedMistColumns.size()
            << ", \"exportedEventsCount\": " << exportedEvents.size()
            << ", \"modifiedEventsCount\": " << modifiedEventsCount
            << ", \"activeFlags\": [";
  for (std::size_t fi = 0u; fi < afterRunnerSnap.activeFlags.size(); ++fi) {
    if (fi > 0u)
      std::cout << ", ";
    std::cout << afterRunnerSnap.activeFlags[fi];
  }
  std::cout << "], \"modifiedEvents\": [";
  for (std::size_t ei = 0u; ei < modifiedEventsList.size(); ++ei) {
    const auto &me = modifiedEventsList[ei];
    if (ei > 0u)
      std::cout << ", ";
    std::cout << "{\"eventId\": " << me.eventId
              << ", \"state\": " << me.state
              << ", \"remainingActions\": " << me.remainingActions
              << ", \"prePause\": " << me.prePause
              << ", \"postPause\": " << me.postPause
              << ", \"artefactTriggerCount\": " << me.artefactTriggerCount << "}";
  }
  std::cout << "], \"creatures\": [";
  for (std::size_t i = 0u; i < exportedCreatures.size(); ++i) {
    const auto &cr = exportedCreatures[i];
    std::uint32_t smask = 0u;
    for (const auto &[ns, pid] : nativeSlotToPe32Id) {
      if (pid == cr.creatureId) {
        smask = computeStatusMask(c, ns);
        break;
      }
    }
    if (i > 0u)
      std::cout << ", ";
    std::cout << "{\"slot\": " << cr.creatureId
              << ", \"species\": " << cr.speciesId
              << ", \"owner\": " << cr.owner
              << ", \"hp\": " << cr.health
              << ", \"manaFp8\": " << cr.manaFp8
              << ", \"cell\": [" << cr.tileX << ", " << cr.tileY << ", " << cr.tileZ << "]"
              << ", \"fine\": [" << cr.worldX << ", " << cr.worldY << ", " << cr.worldZ << "]"
              << ", \"statusMask\": " << smask
              << ", \"invisibility\": " << cr.invisibility8c
              << ", \"mitigation\": " << cr.mitigation90
              << ", \"bloodLust\": " << cr.bloodLust94
              << ", \"earthbind\": " << cr.earthbind110
              << ", \"pestilence\": " << cr.pestilence114
              << ", \"onFire\": " << cr.status744
              << ", \"haste\": " << cr.status778
              << ", \"sloth\": " << cr.status77c
              << ", \"stone\": " << cr.stone8cd
              << ", \"poison\": " << cr.poison8d5
              << ", \"mr\": " << cr.magicResist84
              << ", \"inventory\": [";
    for (std::size_t ii = 0u; ii < cr.inventory.size(); ++ii) {
      const auto &it = cr.inventory[ii];
      if (ii > 0u)
        std::cout << ", ";
      std::cout << "{\"slot\": " << it.slotIndex
                << ", \"objectType\": " << it.objectType
                << ", \"charges\": " << it.charges << "}";
    }
    std::cout << "]}";
  }
  std::cout << "], \"effects\": [";
  for (std::size_t i = 0u; i < exportedEffects.size(); ++i) {
    const auto &ef = exportedEffects[i];
    if (i > 0u)
      std::cout << ", ";
    std::cout << "{\"effectId\": " << ef.effectId
              << ", \"effectType\": " << ef.effectType
              << ", \"spellId\": " << ef.spellId
              << ", \"cell\": [" << ef.tileX << ", " << ef.tileY << ", " << ef.tileZ << "]"
              << ", \"remainingTicks\": " << ef.remainingTicks << "}";
  }
  std::cout << "]}\n";
  return 0;
}
