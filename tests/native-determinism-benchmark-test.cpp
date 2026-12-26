#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../game/persistence/battle_replay.hpp"
#include "../game/persistence/snapshot.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm::encounter;
using namespace mnm::game;

void require(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

struct TickStats {
  std::string name;
  std::string boundary;
  unsigned mapWidth = 0;
  unsigned mapHeight = 0;
  unsigned wizards = 0;
  unsigned samples = 0;
  double medianUs = 0.0;
  double p95Us = 0.0;
  double maxUs = 0.0;
  double meanUs = 0.0;
  double headroomAt20Hz = 0.0;
  unsigned casts = 0;
  unsigned summons = 0;
  unsigned deaths = 0;
  std::uint64_t finalHash = 0;
  std::size_t snapshotBytes = 0;
};

TickStats summarizeSamples(std::string name,
                           std::string boundary,
                           unsigned mapWidth,
                           unsigned mapHeight,
                           unsigned wizards,
                           std::vector<double> samplesUs,
                           unsigned casts,
                           unsigned summons,
                           unsigned deaths,
                           std::uint64_t finalHash,
                           std::size_t snapshotBytes) {
  require(!samplesUs.empty(), "benchmark must record at least one advancing tick sample");
  TickStats out;
  out.name = std::move(name);
  out.boundary = std::move(boundary);
  out.mapWidth = mapWidth;
  out.mapHeight = mapHeight;
  out.wizards = wizards;
  out.samples = static_cast<unsigned>(samplesUs.size());
  out.casts = casts;
  out.summons = summons;
  out.deaths = deaths;
  out.finalHash = finalHash;
  out.snapshotBytes = snapshotBytes;

  double sum = 0.0;
  for (double v : samplesUs) {
    require(std::isfinite(v) && v >= 0.0, "tick sample must be finite and non-negative");
    sum += v;
  }
  std::sort(samplesUs.begin(), samplesUs.end());
  const std::size_t n = samplesUs.size();
  out.meanUs = sum / static_cast<double>(n);
  out.medianUs = (n % 2 == 1)
                     ? samplesUs[n / 2]
                     : 0.5 * (samplesUs[n / 2 - 1] + samplesUs[n / 2]);
  const std::size_t p95Idx = std::min(n - 1, (n * 95u) / 100u);
  out.p95Us = samplesUs[p95Idx];
  out.maxUs = samplesUs.back();
  out.headroomAt20Hz = out.p95Us > 0.0 ? (50000.0 / out.p95Us) : 0.0;
  return out;
}

Limits largeSnapshotLimits() {
  Limits lim;
  lim.bytes = 16u * 1024u * 1024u;
  return lim;
}

ReplayLimits largeReplayLimits() {
  ReplayLimits lim;
  lim.maxTotalBytes = 64u * 1024u * 1024u;
  lim.maxSnapshotBytes = 16u * 1024u * 1024u;
  return lim;
}

Bytes snapshotBytesOf(const cs::LiveSession &live) {
  return encodeSnapshot(live.exportState(), largeSnapshotLimits());
}

std::string hex64(std::uint64_t v) {
  std::ostringstream oss;
  oss << "0x" << std::hex << std::setw(16) << std::setfill('0') << v;
  return oss.str();
}

// Scenario A: 4-way FFA on stitched 80x80 Multiplayer REGION1.
// Verifies:
// 1. Long-horizon stepping & per-tick latency profiling (samples, p50, p95, max).
// 2. MNMREP01 recording + CRC32 binary round-trip + BattleReplayPlayer verification.
// 3. Bit-exact determinism against an independent fresh LiveSession run.
// 4. Cold keyframe seek & resume from mid-battle MNMREP01 checkpoint producing
//    byte-for-byte identical final CMD1 v33 snapshot.
// 5. Negative control: seed+1 divergence detected as ReplayDesync.
TickStats runFourWayFfaReplayDeterminism(const std::filesystem::path &installRoot,
                                         unsigned ticks) {
  const unsigned totalTicks = std::max(40u, ticks);
  const unsigned checkpointEvery = std::max(10u, totalTicks / 4u);
  constexpr std::uint32_t kSeed = 17u;

  RealmBattleRequest req;
  req.realm = "Multiplayer";
  req.regionId = 1u;
  req.regionSeed = 17u;
  req.summonRoster = {1u, 3u, 10u, 11u, 13u, 15u, 16u, 21u};
  req.poolCapacity = 24u;
  req.startingMana = 100u;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.wizards = {
      {"Wizards/_start.wzd", 0u, false, true},
      {"Wizards/Celtic11.wzd", 1u, false, true},
      {"Wizards/Greek11.wzd", 2u, false, true},
      {"Wizards/Medieval11.wzd", 3u, false, true},
  };

  const Bytes batBytes = loadRealmBattleInputs(installRoot, req);
  const Profile profile = decodeInputs(batBytes);
  const auto dims = profile.initial.world.dimensions;
  require(dims.x == 80 && dims.y == 80, "Scenario A expects stitched 80x80 REGION1");

  // Arm 1: Continuous run + MNMREP01 recorder + per-tick wall-clock profiling.
  const auto replayLim = largeReplayLimits();
  BattleReplayRecorder recorder(replayLim);
  ReplayHeader header;
  header.scenarioId = "Multiplayer/REGION1";
  header.mode = "multiplayer-ffa4";
  header.seed = kSeed;
  header.playerCount = 4u;
  header.tickRateHz = 20u;
  header.initialSnapshot = batBytes;
  header.metadata["map"] = "80x80";
  recorder.begin(std::move(header));

  auto arm1 = createLive(profile, kSeed);
  std::vector<double> samplesUs;
  samplesUs.reserve(totalTicks);
  for (unsigned t = 1u; t <= totalTicks; ++t) {
    const auto t0 = std::chrono::steady_clock::now();
    (void)arm1.step();
    const auto t1 = std::chrono::steady_clock::now();
    samplesUs.push_back(
        std::chrono::duration<double, std::micro>(t1 - t0).count());
    if (t % checkpointEvery == 0u && t < totalTicks) {
      const Bytes snap = snapshotBytesOf(arm1);
      recorder.recordCheckpoint(t, computeReplayDigest(snap), snap);
    }
  }
  const Bytes arm1FinalSnap = snapshotBytesOf(arm1);
  const std::uint64_t arm1FinalHash = computeReplayDigest(arm1FinalSnap);
  const auto outcome = evaluateBattleOutcome(arm1.continuation(), 0);
  const ReplayOutcome replayOutcome =
      outcome.result == BattleResult::victory ? ReplayOutcome::victory
      : outcome.result == BattleResult::defeat ? ReplayOutcome::defeat
      : outcome.result == BattleResult::draw   ? ReplayOutcome::draw
                                               : ReplayOutcome::inProgress;
  const BattleReplay recorded =
      recorder.finish(totalTicks, arm1FinalHash, replayOutcome);

  // Encode -> decode MNMREP01 binary container with IEEE CRC32 seal.
  const Bytes replayBytes = encodeBattleReplay(recorded, replayLim);
  const BattleReplay decodedReplay = decodeBattleReplay(replayBytes, replayLim);
  const BattleReplayPlayer player(decodedReplay, replayLim);
  require(!decodedReplay.checkpoints.empty(),
          "Scenario A recorded at least one MNMREP01 keyframe checkpoint");

  // Arm 2: Independent fresh LiveSession run verifying every checkpoint + final bytes.
  auto arm2 = createLive(profile, kSeed);
  for (unsigned t = 1u; t <= totalTicks; ++t) {
    (void)arm2.step();
    if (player.checkpointAt(t).has_value()) {
      const std::uint64_t h = computeReplayDigest(snapshotBytesOf(arm2));
      require(!player.verifyStateHash(t, h).has_value(),
              "Scenario A Arm 2 matched MNMREP01 checkpoint hash bit-for-bit");
    }
  }
  const Bytes arm2FinalSnap = snapshotBytesOf(arm2);
  const std::uint64_t arm2FinalHash = computeReplayDigest(arm2FinalSnap);
  require(!player.verifyStateHash(totalTicks, arm2FinalHash).has_value(),
          "Scenario A Arm 2 matched MNMREP01 final state hash");
  require(arm2FinalSnap == arm1FinalSnap,
          "Scenario A Arm 2 produced byte-for-byte identical CMD1 v33 snapshot");

  // Arm 3: Cold keyframe seek & resume from MNMREP01 checkpoint.
  const ReplaySeekPlan plan = player.planSeek(totalTicks);
  require(plan.useKeyframeCheckpoint && plan.startTick > 0u &&
              plan.startTick < totalTicks,
          "Scenario A MNMREP01 seek plan selected mid-battle keyframe");
  const auto &kf = decodedReplay.checkpoints.at(plan.checkpointIndex);
  require(!kf.worldSnapshot.empty(), "MNMREP01 keyframe contains CMD1 v33 snapshot");
  auto arm3 = cs::LiveSession::fromState(
      decodeSnapshot(kf.worldSnapshot, largeSnapshotLimits()), runtime(profile));
  require(arm3.tick() == kf.tick, "Scenario A Arm 3 restored exact keyframe tick");
  for (unsigned t = kf.tick + 1u; t <= totalTicks; ++t)
    (void)arm3.step();
  const Bytes arm3FinalSnap = snapshotBytesOf(arm3);
  require(arm3FinalSnap == arm1FinalSnap,
          "Scenario A cold keyframe resume matched continuous run byte-for-byte");

  // Arm 4: Negative control — different seed produces ReplayDesync.
  auto altSeed = createLive(profile, kSeed + 1u);
  for (unsigned t = 1u; t <= totalTicks; ++t)
    (void)altSeed.step();
  const std::uint64_t altHash = computeReplayDigest(snapshotBytesOf(altSeed));
  const auto desync = player.verifyStateHash(totalTicks, altHash);
  require(desync.has_value() && desync->isFinalHash &&
              desync->expectedHash == arm1FinalHash &&
              desync->actualHash == altHash,
          "Scenario A negative control detected divergent seed as ReplayDesync");

  const auto stats = statistics(arm1.continuation());
  const auto &ws = *arm1.continuation().native.wizards;
  return summarizeSamples(
      "ffa4-multiplayer-region1-80x80",
      "LiveSession::step() (pure-native sim only, no pacer/renderer)",
      unsigned(dims.x), unsigned(dims.y), 4u, std::move(samplesUs),
      ws.casts, ws.summons, stats.deaths, arm1FinalHash, arm1FinalSnap.size());
}

// Scenario B: 8-wizard FFA (engine maximum: 8 controllers + 8 auto-guards + strategic AI).
TickStats runEightWizardSoakDeterminism(const std::filesystem::path &installRoot,
                                        unsigned ticks) {
  const unsigned totalTicks = std::max(30u, ticks);
  const unsigned splitTick = totalTicks / 2u;
  constexpr std::uint32_t kSeed = 91u;

  RealmBattleRequest req;
  req.realm = "Celtic/Forest";
  req.section = "CFsec50";
  req.summonRoster = {1u, 3u, 10u, 11u, 15u, 16u};
  req.poolCapacity = 24u;
  req.startingMana = 100u;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.wizards = {
      {"Wizards/_start.wzd", 0u, false, true},
      {"Wizards/Celtic11.wzd", 1u, false, true},
      {"Wizards/Greek11.wzd", 2u, false, true},
      {"Wizards/Medieval11.wzd", 3u, false, true},
      {"Wizards/Celtic81.wzd", 4u, false, true},
      {"Wizards/Celtic82.wzd", 5u, false, true},
      {"Wizards/Celtic83.wzd", 6u, false, true},
      {"Wizards/Medieval165.wzd", 7u, false, true},
  };

  const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
  const auto dims = profile.initial.world.dimensions;
  require(profile.initial.native.wizards->controllers.size() == 8u,
          "Scenario B expects 8 wizard controllers");

  auto arm1 = createLive(profile, kSeed);
  std::vector<double> samplesUs;
  samplesUs.reserve(totalTicks);
  Bytes midSnap;
  for (unsigned t = 1u; t <= totalTicks; ++t) {
    const auto t0 = std::chrono::steady_clock::now();
    (void)arm1.step();
    const auto t1 = std::chrono::steady_clock::now();
    samplesUs.push_back(
        std::chrono::duration<double, std::micro>(t1 - t0).count());
    if (t == splitTick)
      midSnap = snapshotBytesOf(arm1);
  }
  const Bytes arm1Final = snapshotBytesOf(arm1);

  // Fresh rerun determinism check.
  auto arm2 = createLive(profile, kSeed);
  for (unsigned t = 1u; t <= totalTicks; ++t)
    (void)arm2.step();
  require(snapshotBytesOf(arm2) == arm1Final,
          "Scenario B 8-wizard FFA fresh rerun matched byte-for-byte");

  // Cold CMD1 v33 mid-battle resume determinism check.
  auto arm3 = cs::LiveSession::fromState(
      decodeSnapshot(midSnap, largeSnapshotLimits()), runtime(profile));
  for (unsigned t = splitTick + 1u; t <= totalTicks; ++t)
    (void)arm3.step();
  require(snapshotBytesOf(arm3) == arm1Final,
          "Scenario B 8-wizard FFA cold mid-battle resume matched byte-for-byte");

  const auto stats = statistics(arm1.continuation());
  const auto &ws = *arm1.continuation().native.wizards;
  return summarizeSamples(
      "ffa8-celtic-cfsec50-20x20",
      "LiveSession::step() (pure-native sim only, no pacer/renderer)",
      unsigned(dims.x), unsigned(dims.y), 8u, std::move(samplesUs),
      ws.casts, ws.summons, stats.deaths, computeReplayDigest(arm1Final),
      arm1Final.size());
}

// Scenario C: 7-wizard stitched 100x100 Medieval REGION16 (Dinas Emrys) campaign mission.
// Verifies full CampaignMissionSession determinism + MNMMIS01 cold mid-mission resume.
TickStats runSevenWizardCampaignDeterminism(const std::filesystem::path &installRoot,
                                            unsigned ticks) {
  const unsigned totalTicks = std::max(30u, ticks);
  const unsigned splitTick = totalTicks / 2u;
  constexpr unsigned kSeed = 17u;

  InstalledMissionLoadOptions opts;
  opts.realm = "Medieval";
  opts.regionId = 16;
  opts.poolCapacity = 24u;
  opts.stitchFullRegion = true;
  opts.startEnemyWizardDormant = false;
  opts.loadCampaignWizardProfiles = true;
  opts.autoCompleteDialogue = true;

  const auto loaded = loadInstalledCampaignMission(installRoot, opts);
  const auto dims = loaded.profile.initial.world.dimensions;
  require(dims.x == 100 && dims.y == 100 &&
              loaded.profile.initial.native.wizards->controllers.size() == 7u,
          "Scenario C expects 100x100 7-wizard Medieval REGION16");

  auto arm1 = loaded.start(kSeed);
  std::vector<double> samplesUs;
  samplesUs.reserve(totalTicks);
  Bytes midCheckpoint;
  for (unsigned t = 1u; t <= totalTicks; ++t) {
    const auto t0 = std::chrono::steady_clock::now();
    (void)arm1.step();
    const auto t1 = std::chrono::steady_clock::now();
    samplesUs.push_back(
        std::chrono::duration<double, std::micro>(t1 - t0).count());
    if (t == splitTick)
      midCheckpoint = arm1.exportCheckpointBytes();
  }
  const Bytes arm1FinalSim = snapshotBytesOf(arm1.session());
  const Bytes arm1FinalCp = arm1.exportCheckpointBytes();

  // Independent rerun check.
  auto arm2 = loaded.start(kSeed);
  for (unsigned t = 1u; t <= totalTicks; ++t)
    (void)arm2.step();
  require(snapshotBytesOf(arm2.session()) == arm1FinalSim,
          "Scenario C 7-wizard campaign rerun matched simulation state byte-for-byte");
  require(arm2.exportCheckpointBytes() == arm1FinalCp,
          "Scenario C 7-wizard campaign rerun matched MNMMIS01 checkpoint byte-for-byte");

  // Cold MNMMIS01 checkpoint resume check.
  auto arm3 = loaded.resume(midCheckpoint);
  for (unsigned t = splitTick + 1u; t <= totalTicks; ++t)
    (void)arm3.step();
  require(snapshotBytesOf(arm3.session()) == arm1FinalSim,
          "Scenario C cold MNMMIS01 resume matched simulation state byte-for-byte");
  require(arm3.exportCheckpointBytes() == arm1FinalCp,
          "Scenario C cold MNMMIS01 resume matched MNMMIS01 checkpoint byte-for-byte");

  const auto stats = statistics(arm1.continuation());
  const auto &ws = *arm1.continuation().native.wizards;
  return summarizeSamples(
      "campaign7-dinas-emrys-100x100",
      "CampaignMissionSession::step() (LiveSession + ScenarioRunner, no renderer)",
      unsigned(dims.x), unsigned(dims.y), 7u, std::move(samplesUs),
      ws.casts, ws.summons, stats.deaths, computeReplayDigest(arm1FinalSim),
      arm1FinalSim.size());
}

// Scenario D: 2v2 allied team battle on stitched 100x100 Multiplayer REGION2.
TickStats runTwoVsTwoLargeMapDeterminism(const std::filesystem::path &installRoot,
                                         unsigned ticks) {
  const unsigned totalTicks = std::max(30u, ticks);
  const unsigned splitTick = totalTicks / 2u;
  constexpr std::uint32_t kSeed = 42u;

  RealmBattleRequest req;
  req.realm = "Multiplayer";
  req.regionId = 2u;
  req.regionSeed = 29u;
  req.summonRoster = {1u, 3u, 10u, 11u, 13u, 15u, 16u, 21u};
  req.poolCapacity = 24u;
  req.startingMana = 100u;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.wizards = {
      {"Wizards/_start.wzd", 0u, false, true},
      {"Wizards/Greek11.wzd", 0u, false, true},
      {"Wizards/Celtic11.wzd", 1u, false, true},
      {"Wizards/Medieval11.wzd", 1u, false, true},
  };

  const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
  const auto dims = profile.initial.world.dimensions;
  require(dims.x == 100 && dims.y == 100, "Scenario D expects stitched 100x100 REGION2");

  auto arm1 = createLive(profile, kSeed);
  std::vector<double> samplesUs;
  samplesUs.reserve(totalTicks);
  Bytes midSnap;
  for (unsigned t = 1u; t <= totalTicks; ++t) {
    const auto t0 = std::chrono::steady_clock::now();
    (void)arm1.step();
    const auto t1 = std::chrono::steady_clock::now();
    samplesUs.push_back(
        std::chrono::duration<double, std::micro>(t1 - t0).count());
    if (t == splitTick)
      midSnap = snapshotBytesOf(arm1);
  }
  const Bytes arm1Final = snapshotBytesOf(arm1);
  require(arm1.continuation().world.relation[0][1] == 1 &&
              arm1.continuation().world.relation[2][3] == 1 &&
              arm1.continuation().native.ownerVisibility->sharing[0][1] == 1,
          "Scenario D 2v2 allied relations & vision sharing preserved across soak");

  auto arm2 = cs::LiveSession::fromState(
      decodeSnapshot(midSnap, largeSnapshotLimits()), runtime(profile));
  for (unsigned t = splitTick + 1u; t <= totalTicks; ++t)
    (void)arm2.step();
  require(snapshotBytesOf(arm2) == arm1Final,
          "Scenario D 2v2 100x100 cold resume matched continuous run byte-for-byte");

  const auto stats = statistics(arm1.continuation());
  const auto &ws = *arm1.continuation().native.wizards;
  return summarizeSamples(
      "team2v2-multiplayer-region2-100x100",
      "LiveSession::step() (pure-native sim only, no pacer/renderer)",
      unsigned(dims.x), unsigned(dims.y), 4u, std::move(samplesUs),
      ws.casts, ws.summons, stats.deaths, computeReplayDigest(arm1Final),
      arm1Final.size());
}

// Scenario E: SP1 4-wizard Quick Battle with handicaps, lives, GameTime, PoPs,
// Mana Sprites, Artefacts, and Brain 0/1 wizards + MNMREP01 keyframe seek.
TickStats runSp1QuickBattleReplayDeterminism(const std::filesystem::path &installRoot,
                                             unsigned ticks) {
  const unsigned totalTicks = std::max(40u, ticks);
  const unsigned checkpointEvery = std::max(10u, totalTicks / 4u);
  constexpr std::uint32_t kSeed = 73u;

  RealmBattleRequest req;
  req.realm = "Multiplayer";
  req.regionId = 3u;
  req.regionSeed = 31u;
  req.summonRoster = {1u, 3u, 10u, 11u, 13u, 15u, 16u, 21u};
  req.poolCapacity = 24u;
  req.startingMana = 100u;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.sp1Balance = true;
  req.difficulty = 3u;
  req.quickBattlePlacesOfPower = 4u;
  req.quickBattleManaSprites = 4u;
  req.quickBattleArtefacts = 6u;
  req.quickBattleHealth = 450u;
  req.quickBattleControlLimit = 12u;
  req.quickBattleLives = 2u;
  req.quickBattleGameTime = 15u;
  req.quickBattleMagicItems = 4u;
  req.quickBattleHandicaps = std::array<unsigned, 8>{0u, 15u, 25u, 35u, 0u, 0u, 0u, 0u};
  req.quickBattleNoInitialGuards = true;
  req.wizards = {
      {"Wizards/_start.wzd", 0u, false, true},
      {"Wizards/Greek31.wzd", 1u, false, true},
      {"Wizards/Celtic81.wzd", 2u, false, true},
      {"Wizards/Medieval11.wzd", 3u, false, true},
  };

  const Bytes batBytes = loadRealmBattleInputs(installRoot, req);
  const Profile profile = decodeInputs(batBytes);
  const auto dims = profile.initial.world.dimensions;

  const auto replayLim = largeReplayLimits();
  BattleReplayRecorder recorder(replayLim);
  ReplayHeader header;
  header.scenarioId = "Multiplayer/REGION3";
  header.mode = "quickbattle-sp1-ffa4";
  header.seed = kSeed;
  header.playerCount = 4u;
  header.tickRateHz = 20u;
  header.initialSnapshot = batBytes;
  header.metadata["sp1"] = "1";
  recorder.begin(std::move(header));

  auto arm1 = createLive(profile, kSeed);
  std::vector<double> samplesUs;
  samplesUs.reserve(totalTicks);
  for (unsigned t = 1u; t <= totalTicks; ++t) {
    const auto t0 = std::chrono::steady_clock::now();
    (void)arm1.step();
    const auto t1 = std::chrono::steady_clock::now();
    samplesUs.push_back(
        std::chrono::duration<double, std::micro>(t1 - t0).count());
    if (t % checkpointEvery == 0u && t < totalTicks) {
      const Bytes snap = snapshotBytesOf(arm1);
      recorder.recordCheckpoint(t, computeReplayDigest(snap), snap);
    }
  }
  const Bytes arm1Final = snapshotBytesOf(arm1);
  const std::uint64_t arm1FinalHash = computeReplayDigest(arm1Final);
  const BattleReplay recorded =
      recorder.finish(totalTicks, arm1FinalHash, ReplayOutcome::inProgress);
  const BattleReplay decoded = decodeBattleReplay(encodeBattleReplay(recorded, replayLim), replayLim);
  const BattleReplayPlayer player(decoded, replayLim);

  // Forward seek (latest keyframe) AND backward seek (earlier keyframe) -> byte-exact final snapshot.
  for (unsigned seekTarget : {totalTicks, totalTicks / 2u}) {
    const ReplaySeekPlan plan = player.planSeek(seekTarget);
    require(plan.useKeyframeCheckpoint, "Scenario E seek plan must select a keyframe checkpoint");
    const auto &kf = decoded.checkpoints.at(plan.checkpointIndex);
    auto resumed = cs::LiveSession::fromState(
        decodeSnapshot(kf.worldSnapshot, largeSnapshotLimits()), runtime(profile));
    for (unsigned t = kf.tick + 1u; t <= totalTicks; ++t) {
      (void)resumed.step();
      if (player.checkpointAt(t).has_value()) {
        const auto h = computeReplayDigest(snapshotBytesOf(resumed));
        require(!player.verifyStateHash(t, h).has_value(),
                "Scenario E SP1 quick-battle checkpoint hash matched bit-for-bit");
      }
    }
    require(snapshotBytesOf(resumed) == arm1Final,
            "Scenario E SP1 quick-battle keyframe seek matched continuous run byte-for-byte");
  }

  const auto stats = statistics(arm1.continuation());
  const auto &ws = *arm1.continuation().native.wizards;
  return summarizeSamples(
      "qb4-sp1-d3-region3",
      "LiveSession::step() (pure-native sim only, no pacer/renderer)",
      unsigned(dims.x), unsigned(dims.y), 4u, std::move(samplesUs),
      ws.casts, ws.summons, stats.deaths, arm1FinalHash, arm1Final.size());
}

void printJsonReport(const std::vector<TickStats> &results) {
  std::cout << "{\n  \"schema\": 1,\n  \"realtime_tick_budget_us\": 50000,\n  \"scenarios\": [\n";
  for (std::size_t i = 0; i < results.size(); ++i) {
    const auto &r = results[i];
    std::cout << std::fixed << std::setprecision(2)
              << "    {\n"
              << "      \"name\": \"" << r.name << "\",\n"
              << "      \"boundary\": \"" << r.boundary << "\",\n"
              << "      \"map\": \"" << r.mapWidth << "x" << r.mapHeight << "\",\n"
              << "      \"wizards\": " << r.wizards << ",\n"
              << "      \"samples\": " << r.samples << ",\n"
              << "      \"median_us\": " << r.medianUs << ",\n"
              << "      \"p95_us\": " << r.p95Us << ",\n"
              << "      \"max_us\": " << r.maxUs << ",\n"
              << "      \"mean_us\": " << r.meanUs << ",\n"
              << "      \"headroom_20hz_x\": " << r.headroomAt20Hz << ",\n"
              << "      \"casts\": " << r.casts << ",\n"
              << "      \"summons\": " << r.summons << ",\n"
              << "      \"deaths\": " << r.deaths << ",\n"
              << "      \"snapshot_bytes\": " << r.snapshotBytes << ",\n"
              << "      \"final_hash\": \"" << hex64(r.finalHash) << "\"\n"
              << "    }" << (i + 1 < results.size() ? "," : "") << "\n";
  }
  std::cout << "  ]\n}\n";
}

void printTableReport(const std::vector<TickStats> &results) {
  std::cout << std::fixed << std::setprecision(1);
  for (const auto &r : results) {
    std::cout << "[bench] " << r.name
              << " (" << r.mapWidth << "x" << r.mapHeight << ", " << r.wizards << "w)"
              << " n=" << r.samples
              << " median=" << r.medianUs << "us"
              << " p95=" << r.p95Us << "us"
              << " max=" << r.maxUs << "us"
              << " headroom=" << r.headroomAt20Hz << "x@20Hz"
              << " casts=" << r.casts
              << " summons=" << r.summons
              << " deaths=" << r.deaths
              << " snap=" << r.snapshotBytes << "B"
              << " hash=" << hex64(r.finalHash) << "\n";
  }
  std::cout << "native-determinism-benchmark-test: all checks passed\n";
}

} // namespace

int main(int argc, char **argv) try {
  if (argc < 2)
    throw std::invalid_argument(
        "usage: native-determinism-benchmark-test <install-root> [--ticks N] [--json]");
  const std::filesystem::path installRoot(argv[1]);
  unsigned baseTicks = 0u;
  bool jsonOut = false;
  for (int i = 2; i < argc; ++i) {
    const std::string arg(argv[i]);
    if (arg == "--json") {
      jsonOut = true;
    } else if (arg == "--ticks" && i + 1 < argc) {
      const long v = std::stol(argv[++i]);
      require(v >= 20 && v <= 5000, "--ticks must be in [20, 5000]");
      baseTicks = static_cast<unsigned>(v);
    } else {
      throw std::invalid_argument("unknown argument: " + arg);
    }
  }

  const unsigned ticksA = baseTicks ? baseTicks : 160u;
  const unsigned ticksB = baseTicks ? baseTicks : 120u;
  const unsigned ticksC = baseTicks ? baseTicks : 100u;
  const unsigned ticksD = baseTicks ? baseTicks : 100u;

  std::vector<TickStats> results;
  auto run = [&](const char *label, auto fn) {
    try {
      results.push_back(fn());
    } catch (const std::exception &e) {
      throw std::runtime_error(std::string(label) + ": " + e.what());
    }
  };

  run("ffa4-region1", [&] { return runFourWayFfaReplayDeterminism(installRoot, ticksA); });
  run("ffa8-soak", [&] { return runEightWizardSoakDeterminism(installRoot, ticksB); });
  run("campaign7-dinas", [&] { return runSevenWizardCampaignDeterminism(installRoot, ticksC); });
  run("team2v2-region2", [&] { return runTwoVsTwoLargeMapDeterminism(installRoot, ticksD); });
  run("qb4-sp1-region3", [&] { return runSp1QuickBattleReplayDeterminism(installRoot, ticksD); });

  if (jsonOut)
    printJsonReport(results);
  else
    printTableReport(results);
  return 0;
} catch (const std::exception &error) {
  std::cerr << "native-determinism-benchmark-test failed: " << error.what() << '\n';
  return 1;
}
