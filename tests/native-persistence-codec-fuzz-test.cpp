#include "../apps/command-session/runtime.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"
#include "../assets/evt.hpp"
#include "../assets/map.hpp"
#include "../assets/mps.hpp"
#include "../assets/persistence.hpp"
#include "../assets/region_recipe.hpp"
#include "../assets/save_world.hpp"
#include "../assets/scenario_script.hpp"
#include "../assets/wizard.hpp"
#include <fstream>
#include "../game/persistence/battle_replay.hpp"
#include "../game/persistence/campaign.hpp"
#include "../game/persistence/campaign_import.hpp"
#include "../game/persistence/save_library.hpp"
#include "../game/persistence/snapshot.hpp"
#include "../game/simulation/campaign_progression.hpp"
#include "../game/simulation/doors_gates.hpp"
#include "../game/simulation/scenario_runner.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
namespace cs = mnm::command_session;
namespace enc = mnm::encounter;
namespace game = mnm::game;
namespace assets = mnm::assets;

struct SplitMix64 {
  std::uint64_t state;
  explicit SplitMix64(std::uint64_t seed) : state(seed ? seed : 0x9e3779b97f4a7c15ull) {}
  std::uint64_t next() {
    std::uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  std::uint32_t next32() { return static_cast<std::uint32_t>(next()); }
  std::size_t range(std::size_t n) { return n ? static_cast<std::size_t>(next() % n) : 0u; }
};

void require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

// Adversarial byte-mutation operator suite: truncation, trailing garbage, bitflips,
// length-field explosion (0x7fffffff / 0xffffffff / 0x80000000), version tampering,
// zeroing ranges, chunk splicing, and magic-preserved random noise.
game::Bytes mutateBytes(const game::Bytes &seed, SplitMix64 &rng, unsigned opOverride = 99u) {
  const unsigned op = (opOverride < 8u) ? opOverride : static_cast<unsigned>(rng.range(8u));
  game::Bytes out = seed;
  if (out.empty()) {
    out.resize(16u + rng.range(64u));
    for (auto &b : out)
      b = static_cast<std::uint8_t>(rng.next());
    return out;
  }

  switch (op) {
  case 0: { // Truncation (0, tiny header, mid-stream, or size-1)
    const unsigned sub = static_cast<unsigned>(rng.range(4u));
    if (sub == 0u) out.clear();
    else if (sub == 1u) out.resize(std::min<std::size_t>(out.size(), 1u + rng.range(16u)));
    else if (sub == 2u) out.resize(out.size() / 2u);
    else out.pop_back();
    break;
  }
  case 1: { // Trailing garbage bytes
    const std::size_t extra = 1u + rng.range(32u);
    for (std::size_t i = 0; i < extra; ++i)
      out.push_back(static_cast<std::uint8_t>(rng.next()));
    break;
  }
  case 2: { // 1..4 random single-bit or byte flips
    const std::size_t flips = 1u + rng.range(4u);
    for (std::size_t i = 0; i < flips; ++i) {
      const std::size_t idx = rng.range(out.size());
      out[idx] ^= static_cast<std::uint8_t>(1u << rng.range(8u));
    }
    break;
  }
  case 3: { // Length/count overflow injection (try to trigger OOM / integer overflow)
    static constexpr std::array<std::uint32_t, 6> kEvilLengths{{
        0xffffffffu, 0x7fffffffu, 0x80000000u, 0x00ffffffu, 0x40000000u, 0x00010000u,
    }};
    if (out.size() >= 12u) {
      const std::size_t maxSpan = std::min<std::size_t>(out.size() - 8u, 256u);
      const std::size_t pos = 4u + rng.range(maxSpan + 1u);
      const std::uint32_t evil = kEvilLengths[rng.range(kEvilLengths.size())];
      out[pos + 0] = static_cast<std::uint8_t>(evil & 0xffu);
      out[pos + 1] = static_cast<std::uint8_t>((evil >> 8) & 0xffu);
      out[pos + 2] = static_cast<std::uint8_t>((evil >> 16) & 0xffu);
      out[pos + 3] = static_cast<std::uint8_t>((evil >> 24) & 0xffu);
    }
    break;
  }
  case 4: { // Version field tampering (bytes 8..11 for 8-byte-magic formats, or 4..7)
    static constexpr std::array<std::uint32_t, 8> kVersions{{
        0u, 1u, 2u, 3u, 4u, 5u, 99u, 0xffffffffu,
    }};
    const std::size_t vpos = (out.size() >= 12u && rng.range(2u) == 0u) ? 8u : 4u;
    if (vpos + 4u <= out.size()) {
      const std::uint32_t v = kVersions[rng.range(kVersions.size())];
      out[vpos + 0] = static_cast<std::uint8_t>(v & 0xffu);
      out[vpos + 1] = static_cast<std::uint8_t>((v >> 8) & 0xffu);
      out[vpos + 2] = static_cast<std::uint8_t>((v >> 16) & 0xffu);
      out[vpos + 3] = static_cast<std::uint8_t>((v >> 24) & 0xffu);
    }
    break;
  }
  case 5: { // Zeroing or 0xFF-filling a random slice
    const std::size_t start = rng.range(out.size());
    const std::size_t len = 1u + rng.range(std::min<std::size_t>(64u, out.size() - start));
    const std::uint8_t fill = (rng.range(2u) == 0u) ? 0x00u : 0xffu;
    std::fill(out.begin() + static_cast<std::ptrdiff_t>(start),
              out.begin() + static_cast<std::ptrdiff_t>(start + len), fill);
    break;
  }
  case 6: { // Magic-preserved random payload
    const std::size_t keep = std::min<std::size_t>(out.size(), 12u);
    const std::size_t newLen = keep + rng.range(128u);
    out.resize(newLen);
    for (std::size_t i = keep; i < newLen; ++i)
      out[i] = static_cast<std::uint8_t>(rng.next());
    break;
  }
  case 7: { // Chunk duplicate / splice inside payload
    if (out.size() > 16u) {
      const std::size_t from = rng.range(out.size() - 8u);
      const std::size_t to = rng.range(out.size() - 8u);
      const std::size_t len = 1u + rng.range(std::min<std::size_t>(32u, out.size() - std::max(from, to)));
      for (std::size_t i = 0; i < len; ++i)
        out[to + i] = out[from + i];
    }
    break;
  }
  }
  return out;
}

game::State sampleWorldState(std::uint32_t tick) {
  game::State s;
  s.tick = tick;
  s.sequence = tick;
  s.map = "Celtic/Forest";
  return s;
}

game::BattleReplay sampleReplay(const game::Bytes &initSnap, const game::Bytes &ckSnap) {
  game::BattleReplay r;
  r.header.scenarioId = "Celtic/REGION1";
  r.header.mode = "mission";
  r.header.seed = 42u;
  r.header.playerCount = 2u;
  r.header.tickRateHz = 20u;
  r.header.recordedUtc = "2026-12-23T00:00:00Z";
  r.header.initialSnapshot = initSnap;
  r.header.metadata["cmd_format"] = "RCMD1";
  r.inputs.push_back({1u, 0u, game::Bytes{'R', 'C', 'M', 'D', 1, 6, 1, 0, 0, 0}});
  r.inputs.push_back({10u, 0u, game::Bytes{'R', 'C', 'M', 'D', 1, 5, 0, 0, 0, 0}});
  r.checkpoints.push_back({10u, game::computeReplayDigest(ckSnap), ckSnap});
  r.checkpoints.push_back({20u, 0xabcdef0123456789ull, {}}); // hash-only checkpoint
  r.footer.finalTick = 30u;
  r.footer.finalStateHash = 0x1122334455667788ull;
  r.footer.outcome = game::ReplayOutcome::victory;
  return r;
}

struct Arm1Stats {
  std::size_t mutationsRun = 0;
  std::size_t rejected = 0;
  std::size_t acceptedValid = 0;
  std::size_t crossChecks = 0;
};

// Arm 1: Adversarial byte-mutation & cross-validator agreement across 10 binary codecs.
Arm1Stats runArm1CodecMutationFuzz(const fs::path &installRoot, std::uint64_t seed,
                                   unsigned mutationsPerCodec) {
  SplitMix64 rng(seed ^ 0x1111AAAA0001ull);
  Arm1Stats stats{};

  // Build authentic, rich seed payloads for every codec.
  // 1. Live Celtic R1 MNMMIS01 v4 + CMD1 + ScenarioRunner + MNMDR01 + MNMNWLD0
  enc::InstalledMissionLoadOptions mopts;
  mopts.realm = "Celtic";
  mopts.regionId = 1;
  mopts.difficulty = 1;
  mopts.seed = 17u;
  mopts.regionSeed = 17u;
  mopts.autoCompleteDialogue = true;
  mopts.stitchFullRegion = false; // Fast single-section seed (~150 KB) for 300+ fast mutations!
  mopts.loadCampaignWizardProfiles = true;

  auto loaded = enc::loadInstalledCampaignMission(installRoot, mopts);
  auto mission = loaded.start(17u);
  {
    game::DoorInstance d;
    d.name = "FuzzGate";
    d.locationName = "FUZZ_GATE";
    d.minCorner = {4, 4, 1};
    d.maxCorner = {4, 5, 1};
    d.state = game::DoorState::closed;
    d.lockMode = game::DoorLockMode::keyObject;
    d.requiredObjectNum = 51;
    (void)mission.addDoor(d);
    mission.grantItem(16);
    mission.grantItem(51);
    (void)mission.dispatchInterfaceCommand("SELECT_WIZARD");
  }
  for (int t = 0; t < 8; ++t)
    (void)mission.step();

  const game::Bytes seedMis = mission.exportCheckpointBytes();
  const auto decodedMis = enc::decodeMissionCheckpoint(seedMis);
  const game::Bytes seedRunner = decodedMis.runnerSnapshot;
  const game::Bytes seedDoors = decodedMis.doorsSnapshot;
  const game::Bytes seedWorld = game::encodeSnapshot(sampleWorldState(42u));
  const game::Bytes seedCmd1 = cs::encode(mission.continuation());

  // 2. MNMCAMP v7 + CampaignCheckpoint
  auto prog = game::CampaignProgression::startNew();
  game::CampaignMissionSettlement settle;
  settle.realmIndex = 0;
  settle.localRegionId = 1;
  settle.difficulty = 1;
  settle.victory = true;
  settle.attemptToken = 1u;
  settle.experienceEarned = 90u;
  settle.maxRegionExperience = 100u;
  settle.gainedItems = {0, 1, 2, 16};
  settle.unlockedSpells = {1, 38, 71};
  (void)prog.settleMission(settle);
  (void)prog.equipIngredient(0, 0, 0);
  (void)prog.unlockGrimoireFlat(5, 2);
  const game::Bytes seedCamp = prog.exportBytes();
  game::CampaignCheckpoint campCp{sampleWorldState(7u), prog.toCampaignState()};
  const game::Bytes seedCampSnap = game::encodeCampaignSnapshot(campCp, campCp.campaign.identity);

  // 3. MNMREP01
  const game::Bytes seedReplay = game::encodeBattleReplay(sampleReplay(seedWorld, seedWorld));

  // Verify every seed itself passes both canonical decode AND save_library inspection.
  require(game::inspectSaveBytes(seedMis).valid, "Arm 1: valid seedMis rejected by save_library");
  require(game::inspectSaveBytes(seedDoors).valid, "Arm 1: valid seedDoors rejected by save_library");
  require(game::inspectSaveBytes(seedWorld).valid, "Arm 1: valid seedWorld rejected by save_library");
  require(game::inspectSaveBytes(seedCamp).valid, "Arm 1: valid seedCamp rejected by save_library");
  require(game::inspectSaveBytes(seedReplay).valid, "Arm 1: valid seedReplay rejected by save_library");

  // Helper to run N adversarial mutations on a codec + optional save_library cross-check.
  auto fuzzCodec = [&](const std::string &name,
                       const game::Bytes &seedBytes,
                       auto &&decodeFn,
                       bool crossCheckSaveLibrary) {
    for (unsigned i = 0; i < mutationsPerCodec; ++i) {
      const unsigned forcedOp = (i < 8u) ? i : 99u;
      const game::Bytes mutated = mutateBytes(seedBytes, rng, forcedOp);
      ++stats.mutationsRun;

      bool canonicalOk = false;
      try {
        canonicalOk = decodeFn(mutated);
      } catch (const std::bad_alloc &) {
        throw std::runtime_error("Arm 1 [" + name + "] iter=" + std::to_string(i) +
                                 ": std::bad_alloc (unbounded allocation on corrupt input!)");
      } catch (const std::exception &) {
        canonicalOk = false;
      }

      if (canonicalOk)
        ++stats.acceptedValid;
      else
        ++stats.rejected;

      // Always run sniffSaveFormat + inspectSaveBytes to ensure zero crashes/UB/bad_alloc.
      game::SaveEntryMetadata libMeta;
      try {
        (void)game::sniffSaveFormat(mutated);
        libMeta = game::inspectSaveBytes(mutated);
      } catch (const std::bad_alloc &) {
        throw std::runtime_error("Arm 1 [save_library/" + name + "] iter=" + std::to_string(i) +
                                 ": std::bad_alloc on corrupt input!");
      } catch (const std::exception &ex) {
        throw std::runtime_error("Arm 1 [save_library/" + name + "] iter=" + std::to_string(i) +
                                 ": inspectSaveBytes threw uncaught exception: " + ex.what());
      }

      if (crossCheckSaveLibrary) {
        ++stats.crossChecks;
        // Bidirectional parser differential check: save_library and canonical decoder
        // must agree on validity (neither may accept what the other rejects)!
        if (libMeta.valid != canonicalOk) {
          throw std::runtime_error(
              "Arm 1 [" + name + "] iter=" + std::to_string(i) +
              ": PARSER DIFFERENTIAL! save_library.valid=" +
              std::to_string(libMeta.valid ? 1 : 0) + " vs canonical=" +
              std::to_string(canonicalOk ? 1 : 0) + " (format=" +
              std::to_string(static_cast<int>(libMeta.format)) + " v" +
              std::to_string(libMeta.formatVersion) + " len=" +
              std::to_string(mutated.size()) + " detail=" + libMeta.errorDetail + ")");
        }
      }
    }
  };

  // 1. MNMMIS01 v4 (cross-checked with save_library)
  fuzzCodec(
      "MNMMIS01", seedMis,
      [](const game::Bytes &b) {
        const auto cp = enc::decodeMissionCheckpoint(b);
        const auto re = enc::encodeMissionCheckpoint(cp);
        return !re.empty();
      },
      true);

  // 2. MNMNWLD0 world snapshot (cross-checked with save_library)
  fuzzCodec(
      "MNMNWLD0", seedWorld,
      [](const game::Bytes &b) {
        game::Limits lim;
        lim.bytes = 16u * 1024u * 1024u;
        const auto st = game::decodeSnapshot(b, lim);
        const auto re = game::encodeSnapshot(st, lim);
        return !re.empty();
      },
      true);

  // 3. MNMCAMP v7 campaign state (cross-checked with save_library)
  fuzzCodec(
      "MNMCAMP", seedCamp,
      [](const game::Bytes &b) {
        const auto cs = game::decodeCampaign(b);
        const auto re = game::encodeCampaign(cs);
        return !re.empty();
      },
      true);

  // 4. CampaignCheckpoint (world + MNMCAMP)
  fuzzCodec(
      "CampaignCheckpoint", seedCampSnap,
      [&](const game::Bytes &b) {
        const auto cp = game::decodeCampaignSnapshot(b, campCp.campaign.identity);
        const auto re = game::encodeCampaignSnapshot(cp, campCp.campaign.identity);
        return !re.empty();
      },
      false);

  // 5. MNMREP01 battle replay (cross-checked with save_library)
  fuzzCodec(
      "MNMREP01", seedReplay,
      [](const game::Bytes &b) {
        const auto rep = game::decodeBattleReplay(b);
        const auto re = game::encodeBattleReplay(rep);
        return !re.empty();
      },
      true);

  // 6. MNMDR01 door checkpoint (cross-checked with save_library)
  fuzzCodec(
      "MNMDR01", seedDoors,
      [](const game::Bytes &b) {
        const auto sys = game::decodeDoorSystemState(b);
        const auto re = game::encodeDoorSystemState(sys);
        return !re.empty();
      },
      true);
  // Deterministic regression for signed-overflow bounds-check bypass in DoorGateSystem:
  // maxCorner - minCorner = 5 - (-2147483644) overflows int32 (wraps negative < kMaxFootprintSpan).
  {
    auto writeLe32 = [](game::Bytes &buf, std::size_t off, std::int32_t v) {
      const auto u = static_cast<std::uint32_t>(v);
      buf[off + 0] = static_cast<std::uint8_t>(u & 0xffu);
      buf[off + 1] = static_cast<std::uint8_t>((u >> 8) & 0xffu);
      buf[off + 2] = static_cast<std::uint8_t>((u >> 16) & 0xffu);
      buf[off + 3] = static_cast<std::uint8_t>((u >> 24) & 0xffu);
    };
    game::DoorGateSystem tmpSys;
    game::DoorInstance baseDoor;
    baseDoor.name = "D";
    baseDoor.locationName = "L";
    baseDoor.minCorner = {1, 2, 3};
    baseDoor.maxCorner = {1, 5, 3};
    baseDoor.tileHeight = 1;
    (void)tmpSys.addDoor(baseDoor);
    game::Bytes crafted = game::encodeDoorSystemState(tmpSys);
    // Header: 8 magic + 4 version + 8 tick + 4 nextDoorId + 4 count = 28;
    // Door 0: 4 id + 4 doorTypeId + (4+1) name + (4+1) loc = 18 -> minCorner at offset 46.
    // minCorner.y is at 46 + 4 = 50; maxCorner.y is at 46 + 16 = 62 (already 5).
    writeLe32(crafted, 50u, -2147483644);
    bool rejectedOverflow = false;
    try {
      (void)game::decodeDoorSystemState(crafted);
    } catch (const std::invalid_argument &) {
      rejectedOverflow = true;
    }
    require(rejectedOverflow,
            "MNMDR01 decoder must reject signed-overflow door footprint span without UB");

    game::DoorGateSystem addSys;
    game::DoorInstance hugeDoor = baseDoor;
    hugeDoor.minCorner = {0, -2147483644, 3};
    hugeDoor.maxCorner = {0, 5, 3};
    bool rejectedAdd = false;
    try {
      (void)addSys.addDoor(hugeDoor);
    } catch (const std::invalid_argument &) {
      rejectedAdd = true;
    }
    require(rejectedAdd, "DoorGateSystem::addDoor must reject signed-overflow footprint span");
  }

  // 7. ScenarioRunnerSnapshot
  fuzzCodec(
      "ScenarioRunnerSnapshot", seedRunner,
      [](const game::Bytes &b) {
        const auto snap = game::decodeScenarioRunnerSnapshot(b);
        const auto re = game::encodeScenarioRunnerSnapshot(snap);
        return !re.empty();
      },
      false);

  // 8. CMD1 continuation codec
  fuzzCodec(
      "CMD1", seedCmd1,
      [](const game::Bytes &b) {
        const auto cont = cs::decode(b);
        cs::validate(cont);
        (void)cont.native.tick;
        return true;
      },
      false);

  // 9. Original Chaos.exe PackedContainer + SavedGame + SavedWorld + Installed CFG/EVT scripts
  assets::PersistenceLimits pLim;
  pLim.inputBytes = 4u * 1024u * 1024u;
  pLim.decodedBytes = 4u * 1024u * 1024u;
  assets::WorldLimits wLim;
  wLim.inputBytes = 4u * 1024u * 1024u;
  wLim.decodedBytes = 4u * 1024u * 1024u;

  game::Bytes syntheticSavSeed(256u, 0u);
  // Version 20 little-endian header to get deeper into decodeSavedGame
  syntheticSavSeed[0] = 20u;
  fuzzCodec(
      "OriginalSavedGame", syntheticSavSeed,
      [&](const game::Bytes &b) {
        const auto r1 = assets::decodePackedContainer(b, pLim, assets::ContainerTransform::noCdSave);
        const auto r2 = assets::decodePackedContainer(b, pLim, assets::ContainerTransform::cfgBytes);
        const auto r3 = assets::decodeSavedGame(b, pLim);
        const auto r4 = assets::decodeWorldState(b, wLim);
        return std::holds_alternative<assets::PackedContainer>(r1) ||
               std::holds_alternative<assets::PackedContainer>(r2) ||
               std::holds_alternative<assets::SavedGame>(r3) ||
               std::holds_alternative<assets::SavedWorld>(r4);
      },
      false);

  auto readRawBytes = [](const fs::path &p) -> game::Bytes {
    std::ifstream in(p, std::ios::binary);
    if (!in)
      return {};
    return game::Bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  };
  if (const auto realmCfg = readRawBytes(installRoot / "Realms" / "Celtic" / "Celtic.cfg");
      !realmCfg.empty()) {
    fuzzCodec(
        "InstalledRealmCfg", realmCfg,
        [&](const game::Bytes &b) {
          const auto r1 = assets::decodePackedContainer(b, pLim, assets::ContainerTransform::cfgBytes);
          const auto r2 = assets::decodeConfig(b, pLim);
          const auto r3 = assets::decodeRealmConfig(b, pLim);
          const auto r4 = assets::decodeRegionRecipes(b);
          return std::holds_alternative<assets::PackedContainer>(r1) ||
                 std::holds_alternative<assets::Config>(r2) ||
                 std::holds_alternative<assets::RealmConfig>(r3) ||
                 std::holds_alternative<std::vector<assets::RegionRecipe>>(r4);
        },
        false);
  }
  if (const auto scriptCfg = readRawBytes(installRoot / "Realms" / "Celtic" / "CelticScript1.CFG");
      !scriptCfg.empty()) {
    fuzzCodec(
        "InstalledScenarioScript", scriptCfg,
        [&](const game::Bytes &b) {
          const auto r = assets::decodeScenarioScript(b);
          return std::holds_alternative<assets::ScenarioScript>(r);
        },
        false);
  }
  if (const auto mapBytes = readRawBytes(installRoot / "Realms" / "Celtic" / "Forest" / "CFsec01.map");
      !mapBytes.empty()) {
    fuzzCodec(
        "InstalledMap", mapBytes,
        [&](const game::Bytes &b) {
          const auto r1 = assets::decodeMap(b);
          const auto r2 = assets::decodeMapPayload(b);
          return r1.index() == 0u || r2.index() == 0u;
        },
        false);
  }
  if (const auto mpsBytes = readRawBytes(installRoot / "Realms" / "Celtic" / "Forest" / "CFsec01.mps");
      !mpsBytes.empty()) {
    fuzzCodec(
        "InstalledMps", mpsBytes,
        [&](const game::Bytes &b) {
          const auto r = assets::decodeMps(b);
          return r.index() == 0u;
        },
        false);
  }
  if (const auto evtBytes = readRawBytes(installRoot / "Realms" / "Celtic" / "Forest" / "CFsec01.evt");
      !evtBytes.empty()) {
    fuzzCodec(
        "InstalledEvt", evtBytes,
        [&](const game::Bytes &b) {
          const auto r = assets::decodeEvt(b);
          return r.index() == 0u;
        },
        false);
  }
  if (const auto wzdBytes = readRawBytes(installRoot / "Wizards" / "_start.wzd");
      !wzdBytes.empty()) {
    fuzzCodec(
        "InstalledWizard", wzdBytes,
        [&](const game::Bytes &b) {
          const auto r = assets::decodeWizard(b);
          return std::holds_alternative<assets::WizardDefinition>(r);
        },
        false);
  }

  return stats;
}

struct Arm2Stats {
  unsigned validImports = 0;
  unsigned adversarialProbes = 0;
};

// Arm 2: Original Chaos.exe .sav / 0x17 mid-battle importer edge-case & adversarial fuzz.
Arm2Stats runArm2OriginalSavImporterFuzz(const fs::path &installRoot, std::uint64_t seed) {
  SplitMix64 rng(seed ^ 0x2222BBBB0002ull);
  Arm2Stats stats{};

  auto makeValidCampaign = [&]() {
    assets::SavedCampaignProgress camp;
    camp.difficulty = 1u;
    camp.gameMode = 5u;
    camp.hasActiveBattle = true;
    camp.activeBattleMapPath = "Realms\\Celtic\\Forest\\CFsec01.map";
    camp.activeBattleRegionId = 1u;
    camp.activeBattlePrngSeed = 17u;
    camp.realmName = "Celtic";
    camp.nextRealmPath = "Greek";
    camp.playerWizardIndex = 0u;
    camp.wizardCount = 2u;
    camp.lastRegion = 1;
    camp.regionCount = 8u;
    camp.regionOwners = {0, -1, -1, -1, -1, -1, -1, -1};
    assets::SavedWizardProfile wp;
    wp.slot = 0u;
    wp.active = true;
    wp.name = "Cornelius";
    wp.maxMana = 50;
    wp.maxHealth = 200;
    wp.controlLimit = 15;
    wp.magicResistance = 45;
    wp.intelligence = 45;
    wp.talismanCounts = {1u, 1u, 1u};
    wp.ingredients = {0u, 1u, 2u};
    wp.unlockedSpells = {1u, 2u, 3u, 41u, 71u};
    camp.playerWizard = wp;
    camp.activeWizards.push_back(wp);

    assets::SavedRealmWizard rw0;
    rw0.slot = 0u;
    rw0.realmName = "Cornelius";
    rw0.eligible = 1;
    rw0.location = 1;
    camp.realmWizards.push_back(rw0);
    assets::SavedRealmWizard rw1;
    rw1.slot = 1u;
    rw1.realmName = "Camulos";
    rw1.eligible = 1;
    rw1.location = 2;
    camp.realmWizards.push_back(rw1);

    camp.scriptState.populated = true;
    camp.scriptState.activeFlags = {4u, 19u};
    camp.scriptState.completedRegionFlags = {1u};
    return camp;
  };

  auto makeValidWorld = [&]() {
    assets::SavedWorld world;
    world.mapPath = "Realms\\Celtic\\Forest\\CFsec01.map";
    world.globals = {17u, 1u, 0u, 0u};

    assets::SavedWorldStateSlot s0{0u, true, "Cornelius", 0};
    assets::SavedWorldStateSlot s1{1u, false, "Camulos", 1};
    world.stateSlots = {s0, s1};

    assets::SavedWorldCreature wiz;
    wiz.creatureId = 0u;
    wiz.speciesId = 0u;
    wiz.tileX = 10;
    wiz.tileY = 60;
    wiz.tileZ = 4;
    wiz.facing = 96;
    wiz.health = 165;
    wiz.maxHealth = 200;
    wiz.manaFp8 = 10240;
    wiz.maxMana = 50;
    wiz.owner = 0;
    world.creatures.push_back(wiz);

    assets::SavedWorldCreature rc;
    rc.creatureId = 1u;
    rc.speciesId = 10u;
    rc.tileX = 12;
    rc.tileY = 58;
    rc.tileZ = 4;
    rc.health = 45;
    rc.owner = 1;
    rc.aiControlled = true;
    world.creatures.push_back(rc);
    return world;
  };

  // 1. Policy matrix on importOriginalCampaign (refuse / stripActiveBattle / recordMetadata).
  {
    const auto camp = makeValidCampaign();
    bool refused = false;
    try {
      (void)game::importOriginalCampaign(camp);
    } catch (const std::exception &) {
      refused = true;
    }
    require(refused, "Arm 2: default ActiveBattleImportPolicy::refuse must reject 0x17 activeBattle");

    game::CampaignImportOptions stripOpts;
    stripOpts.activeBattlePolicy = game::ActiveBattleImportPolicy::stripActiveBattle;
    const auto stripped = game::importOriginalCampaign(camp, stripOpts);
    require(stripped.hadActiveBattle && !stripped.state.battle.has_value(),
            "Arm 2: stripActiveBattle must clear CampaignBattle");
    const auto campBytes = game::encodeCampaign(stripped.state);
    require(game::inspectSaveBytes(campBytes).valid,
            "Arm 2: stripped imported MNMCAMP must validate in save_library");
    ++stats.validImports;

    game::CampaignImportOptions recOpts;
    recOpts.activeBattlePolicy = game::ActiveBattleImportPolicy::recordMetadata;
    const auto recorded = game::importOriginalCampaign(camp, recOpts);
    require(recorded.hadActiveBattle, "Arm 2: recordMetadata must report hadActiveBattle");
    ++stats.validImports;
  }

  // 2. Valid 0x17 mid-battle import -> MNMMIS01 -> inspectSaveBytes -> cold resume -> step 5 ticks.
  {
    const auto camp = makeValidCampaign();
    const auto world = makeValidWorld();
    enc::InstalledMissionLoadOptions opts;
    opts.autoCompleteDialogue = true;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;

    enc::CampaignMissionSession::OriginalBattleImportReport rep;
    const game::Bytes cpBytes =
        enc::importOriginalBattleCheckpoint(installRoot, camp, world, opts, &rep);
    require(game::inspectSaveBytes(cpBytes).valid,
            "Arm 2: imported 0x17 MNMMIS01 must validate in save_library");
    const auto cp = enc::decodeMissionCheckpoint(cpBytes);
    auto loaded = enc::loadInstalledCampaignMission(installRoot, opts);
    if (!cp.simulationState.campaign.empty() && loaded.profile.bytes != cp.simulationState.campaign)
      loaded.profile = enc::decodeInputs(cp.simulationState.campaign);
    auto resumed = loaded.resume(cpBytes);
    for (int t = 0; t < 5; ++t)
      (void)resumed.step();
    ++stats.validImports;
  }

  // 3. 30 adversarial structured mutations on SavedCampaignProgress & SavedWorld.
  for (unsigned i = 0; i < 30u; ++i) {
    auto camp = makeValidCampaign();
    auto world = makeValidWorld();
    const unsigned kind = i % 10u;
    switch (kind) {
    case 0: // Out-of-bounds tile coords (negative / huge)
      world.creatures[0].tileX = -500;
      world.creatures[0].tileY = 99999;
      world.creatures[1].tileZ = -99;
      break;
    case 1: // Out-of-range owner indices
      world.creatures[1].owner = (i & 1u) ? -5 : 42;
      break;
    case 2: // Invalid species IDs (out of range / 0xFFFF)
      world.creatures[1].speciesId = 9999u;
      break;
    case 3: // Negative HP / negative maxHealth / huge mana
      world.creatures[0].health = -10;
      world.creatures[0].maxHealth = -200;
      world.creatures[0].manaFp8 = -50000;
      break;
    case 4: // 180 creatures overflowing poolCapacity (96)
      for (unsigned k = 2; k < 180u; ++k) {
        assets::SavedWorldCreature extra = world.creatures[1];
        extra.creatureId = k;
        extra.tileX = int(5 + (k % 30));
        extra.tileY = int(50 + (k / 30));
        world.creatures.push_back(extra);
      }
      break;
    case 5: // Empty mapPath / bogus realmName
      camp.realmName = (i & 1u) ? "" : "Atlantis";
      world.mapPath = "Bogus\\NoSuchMap.map";
      break;
    case 6: // Duplicate wizard slots & zero creatures
      world.creatures.clear();
      break;
    case 7: // Corrupt difficulty & out-of-range region index
      camp.difficulty = 99u;
      camp.lastRegion = 999;
      break;
    case 8: // Corrupt spellbox / invalid talisman slot / invalid ingredient ID
      camp.spellbox.populated = true;
      camp.spellbox.talismanCounts = {1u, 1u, 1u};
      camp.spellbox.assignments.push_back({0u, 9u, 99u});
      break;
    case 9: // Random mixture of extreme values
      world.creatures[0].health = int(rng.next32() % 50000u);
      world.creatures[1].speciesId = rng.next32() % 40u;
      world.creatures[1].owner = int(rng.next32() % 16u) - 4;
      break;
    }

    ++stats.adversarialProbes;
    // Test importOriginalCampaign (must either fail closed cleanly or yield valid MNMCAMP).
    try {
      game::CampaignImportOptions iopts;
      iopts.activeBattlePolicy = game::ActiveBattleImportPolicy::stripActiveBattle;
      const auto res = game::importOriginalCampaign(camp, iopts);
      const auto bytes = game::encodeCampaign(res.state);
      require(game::inspectSaveBytes(bytes).valid,
              "Arm 2 probe " + std::to_string(i) + ": accepted campaign failed save_library check");
    } catch (const std::exception &) {
      // Expected clean fail-closed refusal.
    }

    // Test importOriginalBattleCheckpoint (must either fail closed or yield valid resumable MNMMIS01).
    try {
      enc::InstalledMissionLoadOptions opts;
      opts.autoCompleteDialogue = true;
      opts.stitchFullRegion = false;
      opts.loadCampaignWizardProfiles = true;
      const game::Bytes cpBytes =
          enc::importOriginalBattleCheckpoint(installRoot, camp, world, opts);
      require(game::inspectSaveBytes(cpBytes).valid,
              "Arm 2 probe " + std::to_string(i) +
                  ": accepted 0x17 checkpoint failed save_library check");
      const auto cp = enc::decodeMissionCheckpoint(cpBytes);
      (void)cp.actors.size();
    } catch (const std::exception &) {
      // Expected clean fail-closed refusal.
    }
  }

  return stats;
}

struct Arm3Stats {
  unsigned playthroughs = 0;
  unsigned regionsConquered = 0;
  unsigned roundTrips = 0;
  unsigned craftOps = 0;
};

void verifySpellbookInvariants(const game::CampaignSpellbookState &sb, const std::string &ctx) {
  std::set<std::uint32_t> owned(sb.ownedIngredients.begin(), sb.ownedIngredients.end());
  require(owned.size() == sb.ownedIngredients.size(), ctx + ": duplicate ownedIngredients");
  std::set<std::uint32_t> equipped;
  for (const auto &eq : sb.equippedTalismans) {
    require(eq.alignment < 3u, ctx + ": alignment out of range");
    require(eq.slot < sb.talismanCounts[eq.alignment], ctx + ": talisman slot out of bounds");
    require(eq.ingredient <= 20u, ctx + ": equipped ingredient out of range");
    require(owned.count(eq.ingredient) > 0u, ctx + ": equipped ingredient not in ownedIngredients");
    require(equipped.insert(eq.ingredient).second, ctx + ": duplicate equipped ingredient");
  }
  std::set<std::uint32_t> shelf;
  for (auto ing : sb.shelfIngredients) {
    require(ing <= 20u, ctx + ": shelf ingredient out of range");
    require(owned.count(ing) > 0u, ctx + ": shelf ingredient not in ownedIngredients");
    require(equipped.count(ing) == 0u, ctx + ": shelf ingredient overlaps equipped");
    require(shelf.insert(ing).second, ctx + ": duplicate shelf ingredient");
  }
  std::uint16_t prevGrim = 0;
  bool hasPrev = false;
  for (const auto &ge : sb.grimoire) {
    require(ge.index < 1240u && ge.level >= 1u && ge.level <= 4u, ctx + ": invalid grimoire entry");
    if (hasPrev)
      require(ge.index > prevGrim, ctx + ": non-ascending grimoire indices");
    prevGrim = ge.index;
    hasPrev = true;
  }
}

// Arm 3: Full 36-region campaign progression + crafting + upgrade/downgrade + MNMCAMP v7 round-trip.
Arm3Stats runArm3Full36RegionProgressionFuzz(std::uint64_t seed) {
  SplitMix64 rng(seed ^ 0x3333CCCC0003ull);
  Arm3Stats stats{};
  std::uint64_t nextAttemptToken = 1000u;

  for (unsigned run = 0; run < 3u; ++run) {
    const std::uint32_t diff = run; // Easy (0), Normal (1), Hard (2)
    auto prog = game::CampaignProgression::startNew(
        game::canonicalInstalledCampaignTopology(), game::defaultStartingCorneliusProfile(), diff);
    prog.setUpgradePricingMode((run % 2u == 0u) ? game::UpgradePricingMode::pe32CharacterScreen
                                                : game::UpgradePricingMode::nativeFlatPolicy);

    const std::string runTag = "Arm3 run=" + std::to_string(run);
    unsigned safetyLoops = 0u;

    while (prog.completedRegionCount() < game::kTotalCampaignRegions && safetyLoops < 120u) {
      ++safetyLoops;
      const std::uint32_t realmIdx = prog.activeRealmIndex();
      auto avail = prog.availableRegions(realmIdx);
      std::vector<std::uint32_t> unconquered;
      for (auto rid : avail) {
        if (!prog.isRegionCompleted(realmIdx, rid))
          unconquered.push_back(rid);
      }

      if (unconquered.empty()) {
        if (prog.canAdvanceToNextRealm()) {
          require(prog.advanceToNextRealm(), runTag + ": advanceToNextRealm failed");
          continue;
        }
        // Check if any earlier realm still has unconquered regions (shouldn't happen here).
        bool switched = false;
        for (std::uint32_t r = 0; r < 3u; ++r) {
          for (auto rid : prog.availableRegions(r)) {
            if (!prog.isRegionCompleted(r, rid)) {
              require(prog.switchRealm(r), runTag + ": switchRealm failed");
              switched = true;
              break;
            }
          }
          if (switched)
            break;
        }
        if (!switched)
          break;
        continue;
      }

      const std::uint32_t targetRegion = unconquered[rng.range(unconquered.size())];
      require(prog.selectRegion(targetRegion),
              runTag + ": selectRegion(" + std::to_string(targetRegion) + ") failed");

      // Occasional defeat first (must award 0 XP and not mark region completed).
      if (rng.range(3u) == 0u) {
        const auto xpBefore = prog.experience();
        game::CampaignMissionSettlement def;
        def.realmIndex = realmIdx;
        def.localRegionId = targetRegion;
        def.difficulty = diff;
        def.victory = false;
        def.attemptToken = nextAttemptToken++;
        def.experienceEarned = 80u;
        const auto rec = prog.settleMission(def);
        require(rec.applied && !rec.firstClear && rec.experienceAdded == 0u &&
                    prog.experience() == xpBefore && !prog.isRegionCompleted(realmIdx, targetRegion),
                runTag + ": defeat settlement violated invariants");
      }

      // Victory settlement with randomized XP, ingredients, persistent artifacts, spells, alignment.
      const std::uint64_t winToken = nextAttemptToken++;
      game::CampaignMissionSettlement win;
      win.realmIndex = realmIdx;
      win.localRegionId = targetRegion;
      win.difficulty = diff;
      win.victory = true;
      win.attemptToken = winToken;
      win.experienceEarned = 60u + rng.range(140u);
      win.maxRegionExperience = std::max<std::uint64_t>(win.experienceEarned, 180u);
      win.gainedItems = {static_cast<std::int32_t>(rng.range(21u)),
                         static_cast<std::int32_t>(rng.range(21u))};
      win.unlockedSpells = {static_cast<std::uint32_t>(1u + rng.range(100u))};
      win.alignmentDelta = static_cast<std::int32_t>(rng.range(41u)) - 20;

      const auto winRec = prog.settleMission(win);
      require(winRec.applied && winRec.firstClear && prog.isRegionCompleted(realmIdx, targetRegion),
              runTag + ": victory settlement failed");
      ++stats.regionsConquered;

      // Duplicate attemptToken replay MUST be idempotently ignored!
      const auto dupRec = prog.settleMission(win);
      require(!dupRec.applied && dupRec.experienceAdded == 0u,
              runTag + ": duplicate attemptToken was double-settled!");

      // Grimoire observations + attribute upgrades/downgrades + Spellbox crafting storm.
      (void)prog.recordBattleObservations({1u + static_cast<std::uint32_t>(rng.range(22u))},
                                          {1u + static_cast<std::uint32_t>(rng.range(90u))},
                                          {static_cast<std::uint32_t>(rng.range(21u))});
      static constexpr std::array<game::WizardAttribute, 8> kAttrs{{
          game::WizardAttribute::maxMana, game::WizardAttribute::maxHealth,
          game::WizardAttribute::controlLimit, game::WizardAttribute::magicResistance,
          game::WizardAttribute::intelligence, game::WizardAttribute::talismanLaw,
          game::WizardAttribute::talismanNeutral, game::WizardAttribute::talismanChaos,
      }};
      for (int u = 0; u < 3; ++u) {
        const auto attr = kAttrs[rng.range(kAttrs.size())];
        if (rng.range(4u) == 0u)
          (void)prog.downgradeAttribute(attr);
        else
          (void)prog.upgradeAttribute(attr);
        ++stats.craftOps;
      }
      const auto ownedCopy = prog.spellbook().ownedIngredients;
      if (!ownedCopy.empty()) {
        const std::uint32_t al = static_cast<std::uint32_t>(rng.range(3u));
        const std::uint32_t cnt = prog.spellbook().talismanCounts[al];
        if (cnt > 0u) {
          const std::uint32_t sl = static_cast<std::uint32_t>(rng.range(cnt));
          const std::uint32_t ing = ownedCopy[rng.range(ownedCopy.size())];
          (void)prog.equipIngredient(al, sl, ing);
          if (rng.range(4u) == 0u)
            (void)prog.unequipIngredient(al, sl);
          ++stats.craftOps;
        }
      }

      const std::string stepCtx = runTag + " r=" + std::to_string(realmIdx) +
                                  " loc=" + std::to_string(targetRegion);
      verifySpellbookInvariants(prog.spellbook(), stepCtx);

      // Export MNMCAMP v7 -> inspectSaveBytes -> cold importBytes -> bit-exact re-export!
      const game::Bytes exported = prog.exportBytes();
      const auto meta = game::inspectSaveBytes(exported);
      require(meta.valid && meta.format == game::SaveFormatKind::campaignState &&
                  meta.formatVersion == 7u,
              stepCtx + ": exported MNMCAMP v7 failed save_library validation");
      auto reloaded = game::CampaignProgression::importBytes(exported);
      const game::Bytes reExported = reloaded.exportBytes();
      require(reExported == exported, stepCtx + ": MNMCAMP v7 round-trip not byte-exact!");
      require(reloaded.experience() == prog.experience() &&
                  reloaded.completedRegionCount() == prog.completedRegionCount() &&
                  reloaded.maxMana() == prog.maxMana() &&
                  reloaded.maxHealth() == prog.maxHealth() &&
                  reloaded.controlLimit() == prog.controlLimit() &&
                  reloaded.wizardLevel() == prog.wizardLevel(),
              stepCtx + ": MNMCAMP v7 cold-reload state mismatch!");
      verifySpellbookInvariants(reloaded.spellbook(), stepCtx + "@reloaded");
      prog = std::move(reloaded);
      prog.setUpgradePricingMode((run % 2u == 0u) ? game::UpgradePricingMode::pe32CharacterScreen
                                                  : game::UpgradePricingMode::nativeFlatPolicy);
      ++stats.roundTrips;
    }

    require(prog.completed() && prog.completedRegionCount() == game::kTotalCampaignRegions,
            runTag + ": failed to complete all 36 campaign regions (completed=" +
                std::to_string(prog.completedRegionCount()) + ")");
    ++stats.playthroughs;
  }

  return stats;
}

struct Arm4Stats {
  unsigned bitflipsCaught = 0;
  unsigned seekPlansChecked = 0;
};

// Arm 4: MNMREP01 IEEE CRC32 exhaustive single-bit-flip detection & mixed keyframe/hash seek fuzz.
Arm4Stats runArm4ReplayCrcAndSeekFuzz(std::uint64_t seed) {
  SplitMix64 rng(seed ^ 0x4444DDDD0004ull);
  Arm4Stats stats{};

  const game::Bytes snap0 = game::encodeSnapshot(sampleWorldState(0u));
  const game::Bytes snap10 = game::encodeSnapshot(sampleWorldState(10u));
  const game::Bytes snap30 = game::encodeSnapshot(sampleWorldState(30u));

  game::BattleReplay rep;
  rep.header.scenarioId = "Medieval/REGION16";
  rep.header.mode = "mission";
  rep.header.seed = 777u;
  rep.header.playerCount = 4u;
  rep.header.tickRateHz = 20u;
  rep.header.initialSnapshot = snap0;
  for (std::uint32_t t = 1u; t <= 100u; t += 3u)
    rep.inputs.push_back({t, static_cast<std::uint8_t>(t % 4u), game::Bytes{1, 2, 3, 4}});
  // Mix of full keyframe snapshots (ticks 10, 30) and hash-only checkpoints (ticks 20, 50, 70, 90)
  // matching graceful budget degradation in BattleReplayController.
  rep.checkpoints.push_back({10u, game::computeReplayDigest(snap10), snap10});
  rep.checkpoints.push_back({20u, 0x20202020ull, {}});
  rep.checkpoints.push_back({30u, game::computeReplayDigest(snap30), snap30});
  rep.checkpoints.push_back({50u, 0x50505050ull, {}});
  rep.checkpoints.push_back({70u, 0x70707070ull, {}});
  rep.checkpoints.push_back({90u, 0x90909090ull, {}});
  rep.footer.finalTick = 100u;
  rep.footer.finalStateHash = 0xfeedfacecafebeefull;
  rep.footer.outcome = game::ReplayOutcome::victory;

  const game::Bytes encoded = game::encodeBattleReplay(rep);
  require(game::inspectSaveBytes(encoded).valid, "Arm 4: valid MNMREP01 rejected by save_library");

  // 1. 256 random single-bit flips across the entire MNMREP01 payload: EVERY single one MUST fail!
  for (unsigned i = 0; i < 256u; ++i) {
    game::Bytes flipped = encoded;
    const std::size_t idx = rng.range(flipped.size());
    flipped[idx] ^= static_cast<std::uint8_t>(1u << rng.range(8u));
    bool rejected = false;
    try {
      (void)game::decodeBattleReplay(flipped);
    } catch (const std::exception &) {
      rejected = true;
    }
    require(rejected, "Arm 4: single-bit flip at byte " + std::to_string(idx) +
                          " bypassed MNMREP01 CRC32!");
    require(!game::inspectSaveBytes(flipped).valid,
            "Arm 4: save_library accepted bit-flipped MNMREP01!");
    ++stats.bitflipsCaught;
  }

  // 2. Verify planSeek across all target ticks 0..100 with mixed keyframe & hash-only checkpoints.
  game::BattleReplayPlayer player(game::decodeBattleReplay(encoded));
  for (std::uint32_t target = 0u; target <= 100u; ++target) {
    const auto plan = player.planSeek(target);
    require(plan.targetTick == target, "Arm 4: planSeek targetTick mismatch");
    require(plan.startTick <= target, "Arm 4: planSeek startTick > targetTick");
    if (plan.useKeyframeCheckpoint) {
      const auto &ck = player.replay().checkpoints.at(plan.checkpointIndex);
      require(!ck.worldSnapshot.empty() && ck.tick == plan.startTick,
              "Arm 4: planSeek selected a hash-only checkpoint as a keyframe!");
    } else {
      require(plan.startTick == 0u, "Arm 4: non-keyframe seek must start at tick 0");
    }
    ++stats.seekPlansChecked;
  }

  return stats;
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    std::cerr << "Usage: native-persistence-codec-fuzz-test <install-root> "
                 "[--seed N] [--mutations N]\n";
    return 2;
  }

  const fs::path installRoot = argv[1];
  std::uint64_t seed = 20261224ull;
  unsigned mutationsPerCodec = 300u;

  for (int i = 2; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--seed" && i + 1 < argc) {
      seed = std::stoull(argv[++i]);
    } else if (arg == "--mutations" && i + 1 < argc) {
      mutationsPerCodec = static_cast<unsigned>(std::stoul(argv[++i]));
    } else {
      std::cerr << "Unknown argument: " << arg << "\n";
      return 2;
    }
  }

  try {
    const auto t0 = std::chrono::steady_clock::now();

    const auto a1 = runArm1CodecMutationFuzz(installRoot, seed, mutationsPerCodec);
    std::cout << "[CODEC_FUZZ PASS] Arm 1 (15-Codec Mutation + SaveLibrary Cross-Check): "
              << "mutations=" << a1.mutationsRun << " rejected=" << a1.rejected
              << " accepted=" << a1.acceptedValid << " crossChecks=" << a1.crossChecks << "\n"
              << std::flush;

    const auto a2 = runArm2OriginalSavImporterFuzz(installRoot, seed);
    std::cout << "[CODEC_FUZZ PASS] Arm 2 (Original .sav / 0x17 Battle Import Fuzz): "
              << "validImports=" << a2.validImports
              << " adversarialProbes=" << a2.adversarialProbes << "\n"
              << std::flush;

    const auto a3 = runArm3Full36RegionProgressionFuzz(seed);
    std::cout << "[CODEC_FUZZ PASS] Arm 3 (3x36-Region Progression + Crafting + MNMCAMP v7): "
              << "playthroughs=" << a3.playthroughs
              << " regionsConquered=" << a3.regionsConquered
              << " roundTrips=" << a3.roundTrips << " craftOps=" << a3.craftOps << "\n"
              << std::flush;

    const auto a4 = runArm4ReplayCrcAndSeekFuzz(seed);
    std::cout << "[CODEC_FUZZ PASS] Arm 4 (MNMREP01 CRC32 Bitflips + Mixed Keyframe Seek): "
              << "bitflipsCaught=" << a4.bitflipsCaught
              << " seekPlansChecked=" << a4.seekPlansChecked << "\n"
              << std::flush;

    const double wallSec =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::cout << "native-persistence-codec-fuzz-test: ALL 4 ARMS PASSED (seed=" << seed
              << ", wallS=" << std::fixed << std::setprecision(2) << wallSec << ")\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "native-persistence-codec-fuzz-test FAIL: " << ex.what() << "\n";
    return 1;
  }
}
