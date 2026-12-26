// Headless Pure Native OpenGL visual parity capture tool.
//
// Runs an installed Magic & Mayhem campaign mission inside EncounterScene with
// the exact same PRNG seed, command script, and Chaos.exe 15-field TerrainCamera
// parameters (viewLeft/Top/Right/Bottom, view, column, row, tileZ, offX/Y/Z,
// cutLevel, cutMode), saving lossless PNG frames + actor/VFX metadata JSON for
// camera-locked side-by-side comparison against live Wine Chaos.exe screenshots.
#include "../../assets/persistence.hpp"
#include "../../assets/save_world.hpp"
#include "../../game/simulation/pe32_creature_status_fsm.hpp"
#include "../native-encounter/campaign_mission.hpp"
#include "../scene-session/encounter_scene.hpp"
#include "../../reconstruction/rendering/terrain_camera.hpp"
#include "pure_native_battle_audio.hpp"
#include <QApplication>
#include <QImage>
#include <QPointF>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace assets = mnm::assets;
namespace cs = mnm::command_session;
namespace enc = mnm::encounter;
namespace game = mnm::game;
namespace scene = mnm::scene;
namespace recon = mnm::reconstruction;

namespace {

struct ScriptCmd {
  std::string kind;
  unsigned tick = 0;
  std::vector<int> args;
};

struct CaptureSpec {
  int tag = 0;
  unsigned renderedTick = 1;
  int viewLeft = 0;
  int viewTop = 0;
  int viewRight = 640;
  int viewBottom = 480;
  int view = 0;
  int column = 0;
  int row = 0;
  int tileZ = 0;
  int offX = 0;
  int offY = 0;
  int offZ = 0;
  int viewW = 640;
  int viewH = 480;
  int cutLevel = 16;
  int cutMode = 0;
  int detailLevel = 0;
  bool captured = false;
};

std::string readTextFile(const fs::path &p) {
  std::ifstream f(p);
  if (!f)
    throw std::runtime_error("Cannot open file: " + p.string());
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

game::Bytes readWholeFile(const fs::path &p) {
  std::ifstream f(p, std::ios::binary | std::ios::ate);
  if (!f)
    throw std::runtime_error("Cannot open binary file: " + p.string());
  const auto sz = f.tellg();
  if (sz < 0)
    throw std::runtime_error("Cannot size binary file: " + p.string());
  f.seekg(0, std::ios::beg);
  game::Bytes out(static_cast<std::size_t>(sz));
  if (sz > 0)
    f.read(reinterpret_cast<char *>(out.data()), sz);
  return out;
}

std::vector<ScriptCmd> loadCommandFile(const fs::path &path) {
  std::vector<ScriptCmd> out;
  std::ifstream f(path);
  if (!f)
    throw std::runtime_error("Cannot open commands file: " + path.string());
  std::string line;
  while (std::getline(f, line)) {
    const auto hash = line.find('#');
    if (hash != std::string::npos)
      line.resize(hash);
    std::istringstream iss(line);
    std::string word;
    if (!(iss >> word))
      continue;
    unsigned tick = 0;
    if (!(iss >> tick))
      continue;
    ScriptCmd cmd;
    cmd.kind = word;
    cmd.tick = tick;
    int v = 0;
    while (iss >> v)
      cmd.args.push_back(v);
    out.push_back(std::move(cmd));
  }
  return out;
}

std::vector<CaptureSpec> loadCapturesFile(const fs::path &path) {
  std::vector<CaptureSpec> out;
  std::ifstream f(path);
  if (!f)
    throw std::runtime_error("Cannot open captures file: " + path.string());
  std::string line;
  while (std::getline(f, line)) {
    const auto hash = line.find('#');
    if (hash != std::string::npos)
      line.resize(hash);
    std::istringstream iss(line);
    CaptureSpec sp;
    if (!(iss >> sp.tag >> sp.renderedTick >> sp.viewLeft >> sp.viewTop >>
          sp.viewRight >> sp.viewBottom >> sp.view >> sp.column >> sp.row >>
          sp.tileZ >> sp.offX >> sp.offY >> sp.offZ >> sp.viewW >> sp.viewH >>
          sp.cutLevel >> sp.cutMode)) {
      continue;
    }
    int det = 0;
    if (iss >> det)
      sp.detailLevel = det;
    out.push_back(sp);
  }
  return out;
}

const char *ifaceCmdName(int id) {
  switch (id) {
  case 1: return "SPELL_SELECTED";
  case 2: return "SPELL_CAST";
  case 3: return "CREATURE_SELECTED";
  case 4: return "MOVEMENT_ORDER";
  case 5: return "FLYING_ORDER";
  case 6: return "ATTACK_ORDER";
  case 7: return "DRAG_SELECTION";
  case 8: return "ROOF_REMOVAL";
  case 9: return "MAP_ROTATED";
  default: return "";
  }
}

std::optional<unsigned> resolveActiveSlotIn(const cs::Continuation &c,
                                            int logicalSlot,
                                            bool directSavSlots,
                                            std::optional<unsigned> &cachedDormantPrefix) {
  if (logicalSlot < 0)
    return std::nullopt;
  const unsigned u = static_cast<unsigned>(logicalSlot);
  if (!c.native.pe32PhaseSlots.empty()) {
    for (unsigned s = 0u; s < c.world.creatures.size() && s < c.native.pe32PhaseSlots.size(); ++s) {
      if (c.native.pe32PhaseSlots[s] == u && c.world.creatures[s].ai.active &&
          s < c.generations.size() && c.generations[s] != 0u) {
        return s;
      }
    }
  }
  if (directSavSlots) {
    if (u < c.world.creatures.size() && c.world.creatures[u].ai.active &&
        u < c.generations.size() && c.generations[u] != 0u) {
      return u;
    }
    return std::nullopt;
  }
  unsigned dormantPrefix = 0u;
  if (u > 0u) {
    if (cachedDormantPrefix.has_value()) {
      dormantPrefix = *cachedDormantPrefix;
    } else {
      for (unsigned s = 1u; s < c.world.creatures.size(); ++s) {
        const auto &r = c.world.creatures[s].ai;
        if (!r.active && r.health == 0u && !r.corpseA && !r.corpseB &&
            !r.history && !r.recent) {
          ++dormantPrefix;
        } else {
          cachedDormantPrefix = dormantPrefix;
          break;
        }
      }
    }
  }
  const unsigned mapped = u + dormantPrefix;
  if (mapped < c.world.creatures.size() && c.world.creatures[mapped].ai.active &&
      mapped < c.generations.size() && c.generations[mapped] != 0u) {
    return mapped;
  }
  if (cachedDormantPrefix.has_value())
    return std::nullopt;
  if (u < c.world.creatures.size() && c.world.creatures[u].ai.active &&
      u < c.generations.size() && c.generations[u] != 0u) {
    return u;
  }
  unsigned activeSeen = 0u;
  for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
    if (!c.world.creatures[s].ai.active)
      continue;
    if (int(activeSeen) == logicalSlot) {
      if (s < c.generations.size() && c.generations[s] != 0u)
        return s;
      return std::nullopt;
    }
    ++activeSeen;
  }
  return std::nullopt;
}

const char *audioChannelName(mnm::audio::AudioChannel ch) {
  switch (ch) {
  case mnm::audio::AudioChannel::ui: return "ui";
  case mnm::audio::AudioChannel::spells: return "spells";
  case mnm::audio::AudioChannel::creatures: return "creatures";
  case mnm::audio::AudioChannel::ambient: return "ambient";
  }
  return "spells";
}

void writeCaptureMetadata(
    const fs::path &jsonPath,
    const CaptureSpec &sp,
    const scene::EncounterScene &sc,
    unsigned autoCutLevel,
    const std::string &pngPath,
    const std::optional<enc::CampaignMissionSession::OriginalBattleImportReport> &savReport) {
  const auto &c = sc.committed();
  const auto &cam = sc.scene().camera();
  const auto &stats = sc.lastVfxStats();
  const auto *mission = sc.missionSession();
  unsigned livingCount = 0u;
  unsigned activeWorldObjects = 0u;
  for (const auto &cr : c.world.creatures)
    if (cr.ai.active && cr.ai.health > 0u)
      ++livingCount;
  for (const auto &obj : c.native.worldObjects)
    if (obj.active)
      ++activeWorldObjects;
  unsigned openPortals = 0u;
  unsigned openDoors = 0u;
  if (mission) {
    for (const auto &p : mission->portals())
      if (p.open)
        ++openPortals;
    for (const auto &d : mission->doors().doors())
      if (d.state == game::DoorState::open || d.state == game::DoorState::opening)
        ++openDoors;
  }
  bool playerActive = !c.world.creatures.empty() && c.world.creatures[0].ai.active;
  unsigned playerHp = playerActive ? c.world.creatures[0].ai.health : 0u;
  unsigned playerMaxHp = savReport ? static_cast<unsigned>(std::max(0, savReport->playerMaxHealth)) : playerHp;
  unsigned playerManaFp8 = 0u;
  unsigned playerMaxMana = 0u;
  if (c.native.wizards && !c.native.wizards->controllers.empty() &&
      !c.native.wizards->admission.resource.empty()) {
    playerManaFp8 = c.native.wizards->admission.resource[0];
    playerMaxMana = c.native.wizards->controllers[0].maximumMana;
  }
  std::ofstream out(jsonPath);
  out << "{\n"
      << "  \"tag\": " << sp.tag << ",\n"
      << "  \"renderedTick\": " << c.native.tick << ",\n"
      << "  \"expectedTick\": " << sp.renderedTick << ",\n"
      << "  \"viewportPng\": \"" << pngPath << "\",\n"
      << "  \"autoCutLevel\": " << autoCutLevel << ",\n"
      << "  \"appliedCutLevel\": " << cam.cutLevel << ",\n"
      << "  \"worldState\": {\n"
      << "    \"livingCount\": " << livingCount << ",\n"
      << "    \"openDoors\": " << openDoors << ",\n"
      << "    \"openPortals\": " << openPortals << ",\n"
      << "    \"activeWorldObjects\": " << activeWorldObjects << ",\n"
      << "    \"playerActive\": " << (playerActive ? "true" : "false") << ",\n"
      << "    \"playerHp\": " << playerHp << ",\n"
      << "    \"playerMaxHp\": " << playerMaxHp << ",\n"
      << "    \"playerManaFp8\": " << playerManaFp8 << ",\n"
      << "    \"playerMaxMana\": " << playerMaxMana << "\n"
      << "  },\n";
  if (savReport) {
    out << "  \"savImport\": {\n"
        << "    \"restoredWizards\": " << savReport->restoredWizards << ",\n"
        << "    \"restoredCreatures\": " << savReport->restoredCreatures << ",\n"
        << "    \"skippedUnplacedCreatures\": " << savReport->skippedUnplacedCreatures << ",\n"
        << "    \"restoredWorldObjects\": " << savReport->restoredWorldObjects << ",\n"
        << "    \"restoredOpenDoors\": " << savReport->restoredOpenDoors << ",\n"
        << "    \"restoredPortals\": " << savReport->restoredPortals << ",\n"
        << "    \"restoredDiplomacyPairs\": " << savReport->restoredDiplomacyPairs << ",\n"
        << "    \"restoredCompletedEvents\": " << savReport->restoredCompletedEvents << ",\n"
        << "    \"playerHealth\": " << savReport->playerHealth << ",\n"
        << "    \"playerMaxHealth\": " << savReport->playerMaxHealth << "\n"
        << "  },\n";
  }
  out << "  \"appliedCamera\": {\n"
      << "    \"viewLeft\": " << cam.f11 << ", \"viewTop\": " << cam.f15 << ",\n"
      << "    \"viewW\": " << cam.f51 << ", \"viewH\": " << cam.f55 << ",\n"
      << "    \"view\": " << cam.view << ", \"column\": " << cam.column << ", \"row\": " << cam.row << ",\n"
      << "    \"tileZ\": " << cam.f41 << ", \"offX\": " << cam.f45 << ", \"offY\": " << cam.f49 << ", \"offZ\": " << cam.f4d << ",\n"
      << "    \"cutLevel\": " << cam.cutLevel << ", \"cutMode\": " << cam.mode << "\n"
      << "  },\n"
      << "  \"vfxStats\": {\n"
      << "    \"activeParticles\": " << sc.activePe32ParticleCount() << ",\n"
      << "    \"activeLightning\": " << sc.activePe32LightningSegmentCount() << ",\n"
      << "    \"activePrintFx\": " << sc.activePrintFxCount() << ",\n"
      << "    \"fowShadedTiles\": " << stats.fowShadedTiles << ",\n"
      << "    \"fowDraws\": " << stats.fowDraws << ",\n"
      << "    \"dynamicLightDraws\": " << stats.dynamicLightDraws << ",\n"
      << "    \"vfxDraws\": " << stats.vfxDraws << ",\n"
      << "    \"waterDraws\": " << stats.waterDraws << ",\n"
      << "    \"weatherDraws\": " << stats.weatherDraws << "\n"
      << "  },\n"
      << "  \"creatures\": [\n";
  bool first = true;
  for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
    const auto &cr = c.world.creatures[s];
    if (!cr.ai.active)
      continue;
    const auto proj = sc.projectCellToScreen(
        game::Point{cr.ai.position.x, cr.ai.position.y, cr.ai.position.z});
    if (!first)
      out << ",\n";
    first = false;
    out << "    {\"slot\":" << s
        << ",\"species\":" << cr.ai.type
        << ",\"owner\":" << cr.ai.owner
        << ",\"hp\":" << cr.ai.health
        << ",\"airborne\":" << (cr.ai.flying != 0u ? "true" : "false")
        << ",\"cell\":[" << cr.ai.position.x << "," << cr.ai.position.y << "," << cr.ai.position.z << "]"
        << ",\"screen\":";
    if (proj) {
      out << "[" << int(proj->x()) - sp.viewLeft << "," << int(proj->y()) - sp.viewTop << "]";
    } else {
      out << "null";
    }
    out << "}";
  }
  out << "\n  ]\n}\n";
}

} // namespace

int main(int argc, char **argv) try {
  QApplication app(argc, argv);

  fs::path install = "working/game-clean";
  std::string realm = "Celtic";
  int regionId = 1;
  int difficulty = 1;
  unsigned seed = 18u;
  unsigned commandDelayTicks = 2u;
  fs::path commandsPath;
  fs::path capturesPath;
  fs::path outDir;
  fs::path savPath;
  fs::path audioTracePath;
  unsigned savBaseTick = 0u;
  std::optional<unsigned> maxTicksOpt;
  bool explicitRealm = false;
  bool explicitRegion = false;
  bool explicitDifficulty = false;
  bool explicitSeed = false;
  std::optional<std::string> scriptOverridePath;
  std::optional<std::string> playerWzdPath;
  bool autoCutLevel = false;
  bool disableWeather = false;
  bool disableFow = false;
  bool respectTutorialDialogue = false;
  bool strictPe32 = false;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    auto needVal = [&](const char *flag) -> std::string {
      if (i + 1 >= argc)
        throw std::runtime_error(std::string("Missing value for ") + flag);
      return argv[++i];
    };
    if (arg == "--install") install = needVal("--install");
    else if (arg == "--realm") { realm = needVal("--realm"); explicitRealm = true; }
    else if (arg == "--region") { regionId = std::stoi(needVal("--region")); explicitRegion = true; }
    else if (arg == "--difficulty") { difficulty = std::stoi(needVal("--difficulty")); explicitDifficulty = true; }
    else if (arg == "--seed") { seed = static_cast<unsigned>(std::stoul(needVal("--seed"))); explicitSeed = true; }
    else if (arg == "--command-delay") commandDelayTicks = static_cast<unsigned>(std::stoul(needVal("--command-delay")));
    else if (arg == "--commands") commandsPath = needVal("--commands");
    else if (arg == "--captures-file") capturesPath = needVal("--captures-file");
    else if (arg == "--out-dir") outDir = needVal("--out-dir");
    else if (arg == "--sav") savPath = needVal("--sav");
    else if (arg == "--sav-base-tick") savBaseTick = static_cast<unsigned>(std::stoul(needVal("--sav-base-tick")));
    else if (arg == "--max-ticks") maxTicksOpt = static_cast<unsigned>(std::stoul(needVal("--max-ticks")));
    else if (arg == "--audio-trace") audioTracePath = needVal("--audio-trace");
    else if (arg == "--script-override") scriptOverridePath = needVal("--script-override");
    else if (arg == "--player-wzd") playerWzdPath = needVal("--player-wzd");
    else if (arg == "--auto-cut-level") autoCutLevel = true;
    else if (arg == "--disable-weather") disableWeather = true;
    else if (arg == "--disable-fow") disableFow = true;
    else if (arg == "--respect-tutorial-dialogue") respectTutorialDialogue = true;
    else if (arg == "--strict-pe32") strictPe32 = true;
    else throw std::runtime_error("Unknown argument: " + arg);
  }

  if (capturesPath.empty() || outDir.empty())
    throw std::runtime_error("Both --captures-file and --out-dir are required");

  fs::create_directories(outDir);
  auto captures = loadCapturesFile(capturesPath);
  if (captures.empty())
    throw std::runtime_error("No capture entries found in " + capturesPath.string());

  std::vector<ScriptCmd> cmds;
  if (!commandsPath.empty())
    cmds = loadCommandFile(commandsPath);

  unsigned maxTick = savBaseTick;
  for (const auto &sp : captures)
    maxTick = std::max(maxTick, sp.renderedTick);
  if (maxTicksOpt)
    maxTick = std::max(maxTick, *maxTicksOpt);

  enc::InstalledMissionLoadOptions opts;
  opts.realm = realm;
  opts.regionId = regionId;
  opts.difficulty = difficulty;
  opts.seed = seed;
  opts.regionSeed = seed;
  opts.autoCompleteDialogue = !respectTutorialDialogue;
  opts.startEnemyWizardDormant = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.poolCapacity = 96u;
  if (scriptOverridePath)
    opts.scriptOverrideText = readTextFile(*scriptOverridePath);
  if (playerWzdPath)
    opts.playerWizardPathOverride = *playerWzdPath;
  for (const auto &cmd : cmds) {
    if ((cmd.kind == "cast" || cmd.kind == "cast_owner") && !cmd.args.empty()) {
      const unsigned spId = static_cast<unsigned>(cmd.args[0]);
      if (std::find(opts.extraSpells.begin(), opts.extraSpells.end(), spId) == opts.extraSpells.end())
        opts.extraSpells.push_back(spId);
    }
  }

  const recon::TerrainViewport vpOverride{
      captures.front().viewLeft,
      captures.front().viewTop,
      captures.front().viewRight,
      captures.front().viewBottom,
  };

  std::optional<enc::CampaignMissionSession::OriginalBattleImportReport> savImportReport;
  std::unique_ptr<scene::EncounterScene> scenePtr;
  if (!savPath.empty()) {
    const auto rawSav = readWholeFile(savPath);
    game::Bytes plainSav;
    auto packedNoCd = assets::decodePackedContainer(
        rawSav, assets::PersistenceLimits{}, assets::ContainerTransform::noCdSave);
    if (std::holds_alternative<assets::PackedContainer>(packedNoCd)) {
      plainSav = std::move(std::get<assets::PackedContainer>(packedNoCd).decoded);
    } else {
      auto packedCfg = assets::decodePackedContainer(
          rawSav, assets::PersistenceLimits{}, assets::ContainerTransform::cfgBytes);
      if (std::holds_alternative<assets::PackedContainer>(packedCfg)) {
        plainSav = std::move(std::get<assets::PackedContainer>(packedCfg).decoded);
      } else {
        plainSav = rawSav;
      }
    }
    auto savedGameRes = assets::decodeSavedGame(plainSav);
    if (const auto *err = std::get_if<assets::PersistenceError>(&savedGameRes))
      throw std::runtime_error("decodeSavedGame failed: " + err->detail);
    const auto &savedGame = std::get<assets::SavedGame>(savedGameRes);

    assets::SavedCampaignOptions campOpts;
    campOpts.requireSpellboxConsistency = false;
    auto campRes = assets::decodeSavedCampaign(savedGame, campOpts);
    if (const auto *err = std::get_if<assets::PersistenceError>(&campRes))
      throw std::runtime_error("decodeSavedCampaign failed: " + err->detail);
    auto savedCampaign = std::get<assets::SavedCampaignProgress>(campRes);

    auto worldRes = assets::decodeSavedWorld(savedGame);
    if (const auto *err = std::get_if<assets::PersistenceError>(&worldRes))
      throw std::runtime_error("decodeSavedWorld failed: " + err->detail);
    const auto &savedWorld = std::get<assets::SavedWorld>(worldRes);

    if (explicitRealm)
      savedCampaign.realmName = realm;
    if (explicitRegion)
      savedCampaign.activeBattleRegionId = static_cast<std::uint32_t>(regionId);
    if (explicitDifficulty)
      savedCampaign.difficulty = static_cast<std::uint32_t>(std::clamp(difficulty, 0, 3));
    if (explicitSeed)
      savedCampaign.activeBattlePrngSeed = seed;

    enc::CampaignMissionSession::OriginalBattleImportReport report;
    const auto cpBytes = enc::importOriginalBattleCheckpoint(
        install, savedCampaign, savedWorld, opts, &report);
    opts.realm = report.realm;
    opts.regionId = report.regionId;
    opts.difficulty = static_cast<std::int32_t>(std::clamp(savedCampaign.difficulty, 0u, 3u));
    opts.seed = report.prngSeed ? report.prngSeed : 17u;
    opts.regionSeed = opts.seed;
    savImportReport = report;
    scenePtr = scene::EncounterScene::openMissionFromBytes(
        install, opts, cpBytes, nullptr, nullptr, vpOverride);
  } else {
    scenePtr = scene::EncounterScene::createMissionUnique(
        install, opts, nullptr, nullptr, vpOverride);
  }
  auto &sc = *scenePtr;
  auto *mission = sc.missionSession();
  if (!mission)
    throw std::runtime_error("EncounterScene did not initialize CampaignMissionSession");
  if (strictPe32) {
    // Enable oracle parity opt-in flags (docs/retail-bug-fixes.md) when replaying
    // an oracle tape against retail Chaos.exe.
    auto &prof = const_cast<enc::Profile &>(mission->profile());
    prof.pe32StatusTick.strictPe32PestilenceQuirks = true;
    prof.strictPe32Effigy84SlotLeak = true;
    if (prof.pe32StatusTick.mrRecoveryDelay >
        mnm::game::simulation::kPe32MrRecoveryDelayMax) {
      prof.pe32StatusTick.mrRecoveryDelay =
          mnm::game::simulation::kPe32MrRecoveryDelayMax;
    }
  }
  if (disableWeather)
    sc.setInWorldAmbientEnvironment(false);
  if (disableFow)
    sc.setInWorldFogOfWar(false);

  // Live PureNativeBattleAudio -> SoundCatalogPlayer/Device trace + PCM health check.
  struct AudioTraceEntry {
    unsigned tick = 0;
    std::int32_t soundId = 0;
    std::int32_t concreteSoundId = 0;
    bool is3D = false;
    bool isLoop = false;
    std::int32_t volume = 0;
    std::int32_t pan = 0;
    mnm::audio::AudioChannel channel = mnm::audio::AudioChannel::spells;
  };
  const bool traceAudio = !audioTracePath.empty();
  std::unique_ptr<mnm::shell::PureNativeBattleAudio> battleAudio;
  std::vector<AudioTraceEntry> audioEvents;
  unsigned currentAudioTick = savBaseTick;
  mnm::shell::BattleAudioSnapshot prevAudioSnap;
  std::size_t lastPowerSitePulses = 0u;
  std::size_t lastPowerSiteCharges = 0u;
  constexpr std::uint32_t kAudioSampleRate = 48000u;
  constexpr std::size_t kFramesPerTick = kAudioSampleRate / 20u; // 50 ms per 20 Hz game tick
  std::vector<std::int16_t> pcmTickBuf;
  std::uint64_t pcmTicksMixed = 0u;
  std::uint64_t pcmTotalFrames = 0u;
  std::uint64_t pcmNonZeroSamples = 0u;
  std::uint64_t pcmNanCount = 0u;
  std::uint64_t pcmClippedSamples = 0u;
  double pcmPeakAbs = 0.0;
  std::int32_t pcmPeakInt16 = 0;
  std::size_t audioMaxActiveVoices = 0u;
  std::size_t audioMaxActiveLoops = 0u;

  auto syncAudioListenerFromScene = [&]() {
    if (!battleAudio)
      return;
    const auto &cam = sc.scene().camera();
    const auto dims = sc.committed().world.dimensions;
    mnm::audio::SpatialListener2D listener;
    listener.x = float(cam.column);
    listener.y = float(cam.row);
    listener.orientation = std::uint8_t(cam.view & 3u);
    listener.isometric = true;
    listener.pe32SpatialModel = true;
    listener.mapWidth = float(dims.x);
    listener.mapHeight = float(dims.y);
    battleAudio->setListener(listener);
  };

  if (traceAudio) {
    battleAudio = std::make_unique<mnm::shell::PureNativeBattleAudio>();
    if (!battleAudio->startHeadlessOffline(install, kAudioSampleRate)) {
      throw std::runtime_error("PureNativeBattleAudio::startHeadlessOffline failed: " +
                               battleAudio->lastError().toStdString());
    }
    battleAudio->player()->setPlayTraceCallback(
        [&](const mnm::audio::SoundCatalogPlayer::PlayTraceRecord &rec) {
          audioEvents.push_back(AudioTraceEntry{
              currentAudioTick,
              rec.soundId,
              rec.concreteSoundId,
              rec.is3D,
              rec.isLoop,
              rec.volume,
              rec.pan,
              rec.channel,
          });
        });
    syncAudioListenerFromScene();
    const auto vis = sc.minimapVisibility();
    const auto prof = sc.encounterProfile();
    prevAudioSnap = mnm::shell::captureBattleAudioSnapshot(
        sc.committed(), sc.battle(), &vis,
        prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
    lastPowerSitePulses = sc.totalPowerSiteAmbientPulses();
    lastPowerSiteCharges = sc.totalPowerSiteChargeActivations();
  }

  std::vector<std::optional<game::Point>> capturedStopCells(cmds.size());
  const bool directSavSlots = !savPath.empty();
  std::optional<unsigned> cachedDormantPrefix;

  auto doCaptureIfDue = [&](unsigned currentTick) {
    for (auto &sp : captures) {
      if (sp.captured || sp.renderedTick != currentTick)
        continue;
      sp.captured = true;
      const unsigned autoCut = sc.scene().camera().cutLevel;
      const auto dims = sc.committed().world.dimensions;
      recon::TerrainCamera cam = sc.scene().camera();
      cam.f11 = sp.viewLeft;
      cam.f15 = sp.viewTop;
      cam.f51 = sp.viewW;
      cam.f55 = sp.viewH;
      cam.view = static_cast<std::uint32_t>(sp.view & 3);
      cam.column = sp.column;
      cam.row = sp.row;
      cam.f41 = sp.tileZ;
      cam.f45 = sp.offX;
      cam.f49 = sp.offY;
      cam.f4d = sp.offZ;
      if (!autoCutLevel) {
        cam.cutLevel = static_cast<std::uint32_t>(
            std::clamp(sp.cutLevel, 1, std::max(1, dims.z)));
        cam.mode = static_cast<std::uint32_t>(std::clamp(sp.cutMode, 0, 1));
        if (sp.detailLevel > 0)
          sc.setTerrainDetailLevel(static_cast<std::uint32_t>(sp.detailLevel));
      }
      recon::expandTerrainCameraWindow(
          cam,
          static_cast<std::uint32_t>(dims.x),
          static_cast<std::uint32_t>(dims.y),
          static_cast<std::uint32_t>(dims.z),
          vpOverride);
      sc.setLockRoofCutLevel(!autoCutLevel);
      sc.setCamera(cam);
      const QImage full = sc.present();
      const QImage cropped = full.copy(sp.viewLeft, sp.viewTop, sp.viewW, sp.viewH);
      const fs::path pngPath = outDir / ("native_" + std::to_string(sp.tag) + ".png");
      const fs::path jsonPath = outDir / ("native_" + std::to_string(sp.tag) + ".json");
      if (!cropped.save(QString::fromStdString(pngPath.string())))
        throw std::runtime_error("Failed to save " + pngPath.string());
      writeCaptureMetadata(jsonPath, sp, sc, autoCut, pngPath.string(), savImportReport);
      sc.setLockRoofCutLevel(false);
    }
  };

  if (!savPath.empty()) {
    for (const auto &cmd : cmds) {
      if (cmd.kind == "reseed" && cmd.tick == savBaseTick && !cmd.args.empty()) {
        mission->reseedSimulationRandom(std::uint32_t(cmd.args[0]));
      }
    }
    doCaptureIfDue(savBaseTick);
  }

  const unsigned startLoopTick = savPath.empty() ? 1u : (savBaseTick + 1u);
  for (unsigned t = startLoopTick; t <= maxTick; ++t) {
    // Capture live actor positions on original stop tick for command-delay alignment.
    for (std::size_t ci = 0; ci < cmds.size(); ++ci) {
      if (cmds[ci].kind == "stop" && cmds[ci].tick == t && !cmds[ci].args.empty()) {
        const auto &c = mission->continuation();
        if (auto slot = resolveActiveSlotIn(c, cmds[ci].args[0], directSavSlots, cachedDormantPrefix)) {
          const auto &p = c.world.creatures[*slot].ai.position;
          capturedStopCells[ci] = game::Point{p.x, p.y, p.z};
        }
      }
    }

    for (std::size_t ci = 0; ci < cmds.size(); ++ci) {
      const auto &cmd = cmds[ci];
      if (cmd.kind == "cam" || cmd.kind == "capture" || cmd.kind == "save" || cmd.kind == "iface_evt")
        continue;
      const unsigned effectiveTick =
          (cmd.kind == "reseed" || cmd.kind == "iface") ? cmd.tick : (cmd.tick + commandDelayTicks);
      if (effectiveTick != t)
        continue;
      const auto &c = mission->continuation();
      auto makeHandle = [&](int slot) -> std::optional<game::Handle> {
        auto resolved = resolveActiveSlotIn(c, slot, directSavSlots, cachedDormantPrefix);
        if (!resolved)
          return std::nullopt;
        return game::Handle{*resolved, c.generations[*resolved]};
      };
      auto findLivingOwnerHandle = [&](int targetPe32Owner) -> std::optional<game::Handle> {
        std::optional<unsigned> fallback;
        int bestDist2 = 0x7fffffff;
        int refX = 0, refY = 0;
        if (!c.world.creatures.empty() && c.world.creatures[0].ai.active) {
          refX = c.world.creatures[0].ai.position.x;
          refY = c.world.creatures[0].ai.position.y;
        }
        for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
          const auto &cr = c.world.creatures[s];
          if (!cr.ai.active || cr.ai.health == 0u || cr.ai.type == 27u)
            continue;
          if (mission->pe32OwnerForNativeOwner(cr.ai.owner) != targetPe32Owner)
            continue;
          if (s >= c.generations.size() || c.generations[s] == 0u)
            continue;
          if (cs::model::isWizardKind(cr.ai.kind))
            return game::Handle{s, c.generations[s]};
          const int dx = cr.ai.position.x - refX;
          const int dy = cr.ai.position.y - refY;
          const int d2 = dx * dx + dy * dy;
          if (!fallback || d2 < bestDist2) {
            bestDist2 = d2;
            fallback = s;
          }
        }
        if (fallback)
          return game::Handle{*fallback, c.generations[*fallback]};
        return std::nullopt;
      };

      try {
        if (cmd.kind == "reseed" && cmd.args.size() >= 1) {
          mission->reseedSimulationRandom(std::uint32_t(cmd.args[0]));
        } else if (cmd.kind == "iface" && cmd.args.size() >= 3) {
          const char *cname = ifaceCmdName(cmd.args[0]);
          if (cname && *cname) {
            std::optional<std::int32_t> spArg;
            std::optional<std::int32_t> crArg;
            if (cmd.args[1] >= 0) spArg = cmd.args[1];
            if (cmd.args[2] >= 0) crArg = cmd.args[2];
            mission->dispatchInterfaceCommand(cname, spArg, crArg);
          }
        } else if (cmd.kind == "move" && cmd.args.size() >= 4) {
          if (auto h = makeHandle(cmd.args[0])) {
            game::CreatureIntent intent;
            intent.actor = *h;
            intent.kind = game::CreatureOrderKind::move;
            intent.position = {cmd.args[1], cmd.args[2], cmd.args[3]};
            mission->command(intent);
          }
        } else if (cmd.kind == "move_portal" && cmd.args.size() >= 1) {
          if (auto h = makeHandle(cmd.args[0])) {
            for (const auto &portal : mission->portals()) {
              if (!portal.open)
                continue;
              auto stand = mission->resolvePortalEntryStand(portal);
              const auto dst = stand ? *stand : portal.arenaPosition;
              game::CreatureIntent intent;
              intent.actor = *h;
              intent.kind = game::CreatureOrderKind::move;
              intent.position = {dst.x, dst.y, dst.z};
              mission->command(intent);
              break;
            }
          }
        } else if (cmd.kind == "move_owner" && cmd.args.size() >= 2) {
          auto ah = makeHandle(cmd.args[0]);
          auto th = findLivingOwnerHandle(cmd.args[1]);
          if (ah && th) {
            const auto &ap = c.world.creatures[ah->slot].ai.position;
            auto tp = c.world.creatures[th->slot].ai.position;
            const int dx = tp.x - ap.x;
            const int dy = tp.y - ap.y;
            const int adx = dx < 0 ? -dx : dx;
            const int ady = dy < 0 ? -dy : dy;
            if (dx * dx + dy * dy > 36) {
              if (adx <= 40 && ady <= 40) {
                const int cheb = adx > ady ? adx : ady;
                if (cheb > 5) {
                  const int nx = tp.x - (dx * 5) / cheb;
                  const int ny = tp.y - (dy * 5) / cheb;
                  if (nx >= 0 && ny >= 0) {
                    tp.x = nx;
                    tp.y = ny;
                  }
                }
              }
              game::CreatureIntent intent;
              intent.actor = *ah;
              intent.kind = game::CreatureOrderKind::move;
              intent.position = {tp.x, tp.y, tp.z};
              mission->command(intent);
            }
          }
        } else if (cmd.kind == "move_item" && cmd.args.size() >= 2) {
          if (auto ah = makeHandle(cmd.args[0])) {
            for (const auto &obj : c.native.worldObjects) {
              if (!obj.active || int(obj.objectType) != cmd.args[1])
                continue;
              game::CreatureIntent intent;
              intent.actor = *ah;
              intent.kind = game::CreatureOrderKind::move;
              intent.position = {obj.position.x, obj.position.y, obj.position.z};
              mission->command(intent);
              break;
            }
          }
        } else if (cmd.kind == "stop" && cmd.args.size() >= 1) {
          if (auto h = makeHandle(cmd.args[0])) {
            if (capturedStopCells[ci]) {
              game::CreatureIntent intent;
              intent.actor = *h;
              intent.kind = game::CreatureOrderKind::move;
              intent.position = *capturedStopCells[ci];
              mission->command(intent);
            } else {
              (void)mission->stopPlayerGroup({*h});
            }
          }
        } else if (cmd.kind == "attack" && cmd.args.size() >= 2) {
          auto ah = makeHandle(cmd.args[0]);
          auto th = makeHandle(cmd.args[1]);
          if (ah && th) {
            game::CreatureIntent intent;
            intent.actor = *ah;
            intent.kind = game::CreatureOrderKind::attack;
            intent.target = *th;
            mission->command(intent);
          }
        } else if (cmd.kind == "attack_owner" && cmd.args.size() >= 2) {
          auto th = findLivingOwnerHandle(cmd.args[1]);
          if (th) {
            if (cmd.args[0] < 0) {
              for (unsigned s = 1u; s < c.world.creatures.size(); ++s) {
                const auto &cr = c.world.creatures[s];
                if (!cr.ai.active || cr.ai.health == 0u || cr.ai.owner != 0)
                  continue;
                if (cs::model::isWizardKind(cr.ai.kind) || cr.ai.type == 27u)
                  continue;
                if (s >= c.generations.size() || c.generations[s] == 0u)
                  continue;
                game::CreatureIntent intent;
                intent.actor = game::Handle{s, c.generations[s]};
                intent.kind = game::CreatureOrderKind::attack;
                intent.target = *th;
                mission->command(intent);
              }
            } else if (auto ah = makeHandle(cmd.args[0])) {
              game::CreatureIntent intent;
              intent.actor = *ah;
              intent.kind = game::CreatureOrderKind::attack;
              intent.target = *th;
              mission->command(intent);
            }
          }
        } else if (cmd.kind == "cast" && cmd.args.size() >= 9) {
          if (auto ah = makeHandle(cmd.args[1])) {
            game::CreatureIntent intent;
            intent.actor = *ah;
            intent.kind = game::CreatureOrderKind::cast;
            intent.spell = static_cast<unsigned>(cmd.args[0]);
            const auto &srcPos = c.world.creatures[ah->slot].ai.position;
            if (cmd.args[6] < 0) {
              intent.position = {
                  std::max(1, srcPos.x + cmd.args[7]),
                  std::max(1, srcPos.y + cmd.args[8]),
                  srcPos.z};
            } else {
              intent.position = {cmd.args[6], cmd.args[7], cmd.args[8]};
            }
            if (cmd.args[2] == -2) {
              // Exact match to oracle_observer.c tgt_slot == -2: dynamically resolve
              // nearest living non-Hermes enemy to caster.
              const int casterOwner = c.world.creatures[ah->slot].ai.owner;
              int bestDist = 0x7fffffff;
              std::optional<unsigned> bestSlot;
              for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
                const auto &cr = c.world.creatures[s];
                if (!cr.ai.active || cr.ai.health == 0u || cr.ai.type == 27u)
                  continue;
                if (cr.ai.owner == casterOwner)
                  continue;
                if (s >= c.generations.size() || c.generations[s] == 0u)
                  continue;
                const int dx = std::abs(cr.ai.position.x - srcPos.x);
                const int dy = std::abs(cr.ai.position.y - srcPos.y);
                const int d = std::max(dx, dy);
                if (d < bestDist) {
                  bestDist = d;
                  bestSlot = s;
                }
              }
              if (bestSlot) {
                intent.target = game::Handle{*bestSlot, c.generations[*bestSlot]};
                const auto &tp = c.world.creatures[*bestSlot].ai.position;
                intent.position = {tp.x, tp.y, tp.z};
              } else {
                intent.position = {srcPos.x + 2, srcPos.y, srcPos.z};
              }
            } else if (cmd.args[2] >= 0) {
              intent.target = makeHandle(cmd.args[2]);
            } else if (cmd.args[2] == -2) {
              // Nearest living hostile creature to caster (mirrors MnmOracle -2 shorthand).
              int bestD2 = 0x7fffffff;
              std::optional<unsigned> bestSlot;
              for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
                const auto &cr = c.world.creatures[s];
                if (!cr.ai.active || cr.ai.health == 0u || cr.ai.owner == 0 || cr.ai.type == 27u)
                  continue;
                if (s >= c.generations.size() || c.generations[s] == 0u)
                  continue;
                const int dx = cr.ai.position.x - srcPos.x;
                const int dy = cr.ai.position.y - srcPos.y;
                const int d2 = dx * dx + dy * dy;
                if (d2 < bestD2) {
                  bestD2 = d2;
                  bestSlot = s;
                }
              }
              if (bestSlot) {
                intent.target = game::Handle{*bestSlot, c.generations[*bestSlot]};
                const auto &tp = c.world.creatures[*bestSlot].ai.position;
                intent.position = {tp.x, tp.y, tp.z};
              }
            }
            mission->command(intent);
          }
        } else if (cmd.kind == "cast_owner" && cmd.args.size() >= 3) {
          auto ah = makeHandle(cmd.args[1]);
          auto th = findLivingOwnerHandle(cmd.args[2]);
          if (ah && th) {
            const auto &tp = c.world.creatures[th->slot].ai.position;
            game::CreatureIntent intent;
            intent.actor = *ah;
            intent.kind = game::CreatureOrderKind::cast;
            intent.spell = static_cast<unsigned>(cmd.args[0]);
            intent.target = *th;
            intent.position = {tp.x, tp.y, tp.z};
            mission->command(intent);
          }
        } else if (cmd.kind == "use_item" && cmd.args.size() >= 2) {
          if (auto ah = makeHandle(cmd.args[0])) {
            (void)mission->activateInventoryArtifact(
                ah->slot, static_cast<unsigned>(std::max(0, cmd.args[1])));
          }
        }
      } catch (const std::exception &) {
        // Refused cast/order mirrors Chaos.exe refusal without aborting capture.
      }
    }

    sc.step();
    const unsigned steppedTick = savPath.empty() ? sc.committed().native.tick : t;
    if (battleAudio) {
      currentAudioTick = steppedTick;
      syncAudioListenerFromScene();
      battleAudio->updateTerrainAmbient(mnm::shell::sampleTerrainAmbient(sc));
      const auto vis = sc.minimapVisibility();
      const auto prof = sc.encounterProfile();
      const auto afterSnap = mnm::shell::captureBattleAudioSnapshot(
          sc.committed(), sc.battle(), &vis,
          prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
      battleAudio->observeTransition(prevAudioSnap, afterSnap);
      prevAudioSnap = afterSnap;
      const auto pulses = sc.totalPowerSiteAmbientPulses();
      if (pulses > lastPowerSitePulses) {
        lastPowerSitePulses = pulses;
        if (const auto cell = sc.lastPowerSiteAmbientCell()) {
          mnm::audio::SpatialEmitter2D em;
          em.x = float(cell->x);
          em.y = float(cell->y);
          em.baseAttenuation = -600;
          battleAudio->playSoundIdAt(1029, em, mnm::audio::AudioChannel::spells, 0u);
        }
      }
      const auto charges = sc.totalPowerSiteChargeActivations();
      if (charges > lastPowerSiteCharges) {
        lastPowerSiteCharges = charges;
        if (const auto cell = sc.lastPowerSiteChargeCell()) {
          mnm::audio::SpatialEmitter2D em;
          em.x = float(cell->x);
          em.y = float(cell->y);
          em.baseAttenuation = -300;
          battleAudio->playSoundIdAt(1029, em, mnm::audio::AudioChannel::spells, 250u);
        }
      }
      battleAudio->advanceClockForTests(50u);
      audioMaxActiveVoices =
          std::max(audioMaxActiveVoices, battleAudio->player()->activeVoiceCount());
      audioMaxActiveLoops =
          std::max(audioMaxActiveLoops, battleAudio->activeLoopCount());
      if (battleAudio->player()->mixStereo(kFramesPerTick, pcmTickBuf) == mnm::audio::Error::ok) {
        ++pcmTicksMixed;
        pcmTotalFrames += kFramesPerTick;
        for (const std::int16_t s : pcmTickBuf) {
          if (s != 0)
            ++pcmNonZeroSamples;
          const std::int32_t absInt = std::abs(static_cast<std::int32_t>(s));
          if (absInt > pcmPeakInt16)
            pcmPeakInt16 = absInt;
          const double norm = static_cast<double>(absInt) / 32768.0;
          if (!std::isfinite(norm)) {
            ++pcmNanCount;
          } else {
            if (norm > pcmPeakAbs)
              pcmPeakAbs = norm;
            if (norm > 0.99)
              ++pcmClippedSamples;
          }
        }
      }
    }
    doCaptureIfDue(steppedTick);
  }

  for (const auto &sp : captures) {
    if (!sp.captured)
      throw std::runtime_error("Never reached capture tick " + std::to_string(sp.renderedTick));
  }

  if (battleAudio) {
    const std::size_t loopsBeforeTeardown = battleAudio->activeLoopCount();
    const std::uint64_t playedTotal = battleAudio->playedCount();
    const std::uint64_t culledTotal = battleAudio->culledDistanceCount();
    // Mission teardown: clear all managed & ambient loops and verify zero lingering loops.
    battleAudio->clearLoops();
    battleAudio->setCountdownAlarmActive(false);
    const std::size_t lingeringLoops =
        battleAudio->activeLoopCount() + battleAudio->audibleLoopCount() +
        battleAudio->ambientLoopCount();
    battleAudio->stop();

    if (audioTracePath.has_parent_path())
      fs::create_directories(audioTracePath.parent_path());
    std::ofstream aout(audioTracePath);
    if (!aout)
      throw std::runtime_error("Cannot open audio trace output: " + audioTracePath.string());
    aout << "{\n"
         << "  \"playedCount\": " << playedTotal << ",\n"
         << "  \"culledDistanceCount\": " << culledTotal << ",\n"
         << "  \"pcmHealth\": {\n"
         << "    \"sampleRate\": " << kAudioSampleRate << ",\n"
         << "    \"ticksMixed\": " << pcmTicksMixed << ",\n"
         << "    \"totalFramesMixed\": " << pcmTotalFrames << ",\n"
         << "    \"nonZeroSamples\": " << pcmNonZeroSamples << ",\n"
         << "    \"nanCount\": " << pcmNanCount << ",\n"
         << "    \"peakAbs\": " << std::fixed << std::setprecision(6) << pcmPeakAbs << ",\n"
         << "    \"peakInt16\": " << pcmPeakInt16 << ",\n"
         << "    \"clippedSamples\": " << pcmClippedSamples << ",\n"
         << "    \"clippingFlagged\": " << (pcmPeakAbs > 0.99 ? "true" : "false") << ",\n"
         << "    \"maxActiveVoices\": " << audioMaxActiveVoices << ",\n"
         << "    \"maxActiveLoops\": " << audioMaxActiveLoops << ",\n"
         << "    \"activeLoopsBeforeTeardown\": " << loopsBeforeTeardown << ",\n"
         << "    \"lingeringLoopVoicesAfterEnd\": " << lingeringLoops << "\n"
         << "  },\n"
         << "  \"events\": [\n";
    for (std::size_t i = 0; i < audioEvents.size(); ++i) {
      const auto &ev = audioEvents[i];
      if (i)
        aout << ",\n";
      aout << "    {\"tick\":" << ev.tick
           << ",\"soundId\":" << ev.soundId
           << ",\"concreteSoundId\":" << ev.concreteSoundId
           << ",\"is3D\":" << (ev.is3D ? "true" : "false")
           << ",\"isLoop\":" << (ev.isLoop ? "true" : "false")
           << ",\"volume\":" << ev.volume
           << ",\"pan\":" << ev.pan
           << ",\"channel\":\"" << audioChannelName(ev.channel) << "\"}";
    }
    aout << "\n  ]\n}\n";
  }
  return 0;
} catch (const std::exception &ex) {
  std::cerr << "native-visual-parity-capture FAIL: " << ex.what() << "\n";
  return 1;
}
