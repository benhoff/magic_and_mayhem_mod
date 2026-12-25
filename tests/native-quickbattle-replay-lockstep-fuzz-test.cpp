#include "../apps/command-session/native_geometry.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/native-encounter/region_stitch.hpp"
#include "../apps/native-encounter/species.hpp"
#include "../apps/native-encounter/spell_catalog.hpp"
#include "../apps/qt-shell/pure_native_battle_replay.hpp"
#include "../apps/scene-session/encounter_scene.hpp"
#include "../game/persistence/battle_replay.hpp"
#include "../game/persistence/snapshot.hpp"
#include "../game/simulation/pe32_lockstep.hpp"
#include <QApplication>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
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
namespace scene = mnm::scene;
namespace shell = mnm::shell;

void require(bool ok, const std::string &msg) {
  if (!ok)
    throw std::runtime_error(msg);
}

struct SplitMix64 {
  std::uint64_t state;
  explicit SplitMix64(std::uint64_t seed) : state(seed ? seed : 0x9e3779b97f4a7c15ull) {}
  std::uint64_t next() {
    std::uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  unsigned range(unsigned n) { return n == 0u ? 0u : unsigned(next() % n); }
};

std::vector<unsigned> allPlayableSpells() {
  std::vector<unsigned> out;
  for (unsigned sid = 1u; sid <= 102u; ++sid) {
    if (cs::classifyWizardSpell(sid) != cs::NativeSpellCategory::none)
      out.push_back(sid);
  }
  return out;
}

double nonBlackFraction(const QImage &img) {
  if (img.isNull() || img.width() <= 0 || img.height() <= 0)
    return 0.0;
  const QImage rgb = img.convertToFormat(QImage::Format_RGBA8888);
  std::size_t lit = 0;
  const std::size_t total = std::size_t(rgb.width()) * std::size_t(rgb.height());
  for (int y = 0; y < rgb.height(); ++y) {
    const auto *row = rgb.constScanLine(y);
    for (int x = 0; x < rgb.width(); ++x) {
      if (row[x * 4 + 0] > 4 || row[x * 4 + 1] > 4 || row[x * 4 + 2] > 4)
        ++lit;
    }
  }
  return double(lit) / double(total);
}

void assertStrictGridInvariants(const cs::Continuation &c, const std::string &ctx) {
  const auto d = c.world.dimensions;
  require(d.x > 0 && d.y > 0 && d.z > 0, ctx + ": non-positive dimensions");
  const std::size_t vol = std::size_t(d.x) * std::size_t(d.y) * std::size_t(d.z);
  require(c.native.cells.size() == vol, ctx + ": cells size mismatch");

  auto wrap = [](int v, int span) {
    int r = v % span;
    return r < 0 ? r + span : r;
  };
  auto cellIdx = [&](int x, int y, int z) -> std::size_t {
    return (std::size_t(z) * std::size_t(d.y) + std::size_t(wrap(y, d.y))) * std::size_t(d.x) +
           std::size_t(wrap(x, d.x));
  };

  // Forward scan: every active living creature's position must be in-bounds & in occupancy.
  std::vector<std::uint8_t> livingSlot(c.world.creatures.size(), 0u);
  std::vector<game::Point> expectedOrigin(c.world.creatures.size());
  for (unsigned i = 0; i < c.world.creatures.size(); ++i) {
    const auto &cr = c.world.creatures[i];
    const auto &a = cr.ai;
    if (!a.active)
      continue;
    require(a.position.z >= 0 && a.position.z < d.z,
            ctx + ": active creature z OOB slot=" + std::to_string(i));
    if (a.health > 0) {
      livingSlot[i] = 1u;
      game::Point orig{a.position.x, a.position.y, a.position.z};
      if (a.motion && i < c.actions.segments.size()) {
        const auto &seg = c.actions.segments[i];
        if (seg.cursor < seg.count && seg.cursor < seg.route.size()) {
          const auto &p = seg.route[seg.cursor].position;
          orig = {p.x, p.y, p.z};
        }
      }
      expectedOrigin[i] = orig;
      if (orig.z >= 0 && orig.z < d.z) {
        const std::uint16_t occ = c.native.cells[cellIdx(orig.x, orig.y, orig.z)].occupant;
        require(occ == std::uint16_t(i + 1u),
                ctx + ": active living slot=" + std::to_string(i) + " missing from occupancy (got " +
                    std::to_string(occ) + ")");
      }
    }
  }

  // Reverse scan: every occupied cell must point to an active creature (living or dying/falling).
  const std::size_t layerStride = std::size_t(d.x) * std::size_t(d.y);
  for (std::size_t idx = 0; idx < vol; ++idx) {
    const std::uint16_t occ = c.native.cells[idx].occupant;
    if (occ == 0xffffu)
      continue;
    require(occ >= 1u && std::size_t(occ - 1u) < c.world.creatures.size(),
            ctx + ": occupancy OOB slot=" + std::to_string(occ));
    const std::size_t slot = std::size_t(occ - 1u);
    const auto &cr = c.world.creatures[slot];
    require(cr.ai.active, ctx + ": ghost occupancy for inactive slot=" + std::to_string(slot));
    if (livingSlot[slot]) {
      const int cz = int(idx / layerStride);
      const int rem = int(idx % layerStride);
      const int cy = rem / d.x;
      const int cx = rem % d.x;
      const auto &orig = expectedOrigin[slot];
      const int dx = (cx - orig.x + d.x) % d.x;
      const int dy = (cy - orig.y + d.y) % d.y;
      const int dz = cz - orig.z;
      require(dx >= 0 && dx < int(cr.width) && dy >= 0 && dy < int(cr.width) && dz >= 0 &&
                  dz < int(cr.height),
              ctx + ": ghost occupancy outside footprint for slot=" + std::to_string(slot));
    } else {
      const bool dyingOrFalling = cr.ai.behavior == 5u || cr.ai.pending == 5u ||
                                  cr.ai.behavior == 16u || cr.ai.pending == 16u;
      require(dyingOrFalling && cr.ai.corpseA == 0u && cr.ai.corpseB == 0u,
              ctx + ": ghost occupancy for DEAD/CORPSE slot=" + std::to_string(slot));
    }
  }

  // Wizard mana invariant (maximumMana is whole mana; admission.resource is fp8 = mana * 256).
  if (c.native.wizards) {
    const auto &w = *c.native.wizards;
    for (std::size_t wi = 0; wi < w.controllers.size(); ++wi) {
      const unsigned actor = w.controllers[wi].actor;
      if (actor < w.admission.resource.size()) {
        require(w.admission.resource[actor] <= w.controllers[wi].maximumMana * 256u,
                ctx + ": wizard mana exceeded maximumMana*256 for controller " +
                    std::to_string(wi));
      }
    }
  }
}

game::CreatureRuleSession restoreRuleSession(game::State state, const enc::Profile &profile) {
  game::World world(0);
  world.restore(std::move(state));
  return game::CreatureRuleSession(std::move(world), enc::runtime(profile));
}

const cs::Continuation &sessionContinuation(const game::CreatureRuleSession &session,
                                            std::optional<cs::Continuation> &storage) {
  if (auto shared = cs::sharedContinuation(session)) {
    storage = *shared;
    return *storage;
  }
  storage = cs::decode(session.world().state().systems);
  return *storage;
}

// ===========================================================================
// ARM 1: 8-Wizard FFA & 4v4 Quick-Battle Sweep Across Multiplayer Regions
// ===========================================================================
void arm1EightWizardQuickBattleSweep(const fs::path &install,
                                     std::uint64_t seed,
                                     bool fullCatalogSim) {
  const auto t0 = std::chrono::steady_clock::now();
  const auto mpRegions = enc::listMultiplayerRegions(install);
  require(!mpRegions.empty(), "Arm1: listMultiplayerRegions returned 0 regions");

  const auto spells = allPlayableSpells();
  struct MatchSpec {
    std::string label;
    std::string realm;
    std::string section;
    std::optional<unsigned> regionId;
    bool team4v4;
    bool sp1;
  };
  std::vector<MatchSpec> matches;
  // 1A. Sweep EVERY installed multiplayer region (all 45): load bundle (including SpritePath
  //     section fallback for Region 22 Greek City & Region 31 Medieval Plains I), decode all
  //     section assets, and stitch full multi-section terrain+MPS layout!
  unsigned catalogChecked = 0u;
  unsigned totalTicks = 0u;
  for (std::size_t i = 0; i < mpRegions.size(); ++i) {
    const auto &mr = mpRegions[i];
    auto bundle = enc::loadInstalledRegionBundle(install, "Multiplayer", mr.id, true);
    auto ttdRes = mnm::assets::decodeTerrainCatalog(bundle.ttdBytes);
    require(std::holds_alternative<mnm::assets::TerrainCatalog>(ttdRes),
            "Arm1Catalog/MP_" + std::to_string(mr.id) + ": Terrain.ttd decode failed");
    const auto &catalog = std::get<mnm::assets::TerrainCatalog>(ttdRes);
    auto sections = enc::decodeRegionSectionAssets(bundle.sectionMapBytes, bundle.sectionMpsBytes,
                                                   bundle.sectionEvtBytes, bundle.sectionNodBytes);
    auto stitched = enc::stitchCampaignRegion(bundle.recipe, sections, catalog,
                                              std::uint32_t((seed + i * 31u) & 0xffffu),
                                              bundle.waterLevel, 16u);
    require(stitched.map.width >= 16u && stitched.map.height >= 16u && stitched.map.layers >= 1u,
            "Arm1Catalog/MP_" + std::to_string(mr.id) + ": stitched map dimensions invalid");

    if (fullCatalogSim) {
      enc::RealmBattleRequest req;
      req.realm = "Multiplayer";
      req.regionId = mr.id;
      req.regionSeed = unsigned((seed + i * 31u) & 0xffffu);
      req.summonRoster = enc::allCreatureSpecies();
      req.extraSpells = spells;
      req.poolCapacity = 32u;
      req.startingMana = 600u;
      req.humanPlayer = false;
      req.enableFullSpellbook = true;
      req.enableStrategicAI = true;
      req.quickBattlePlacesOfPower = 4u;
      req.quickBattleManaSprites = 6u;
      req.quickBattleArtefacts = 8u;
      req.sp1Balance = (i % 2u) == 0u;
      for (unsigned w = 0; w < 8u; ++w) {
        enc::WizardSlotSpec ws;
        ws.team = ((i % 2u) == 1u) ? (w / 4u) : w;
        ws.human = false;
        ws.useAuthenticSpellbook = false;
        req.wizards.push_back(ws);
      }
      auto state = enc::newRealmBattle(install, req, unsigned((seed + i * 71u) & 0xffffu));
      auto profile = enc::decodeInputs(state.campaign);
      auto session = restoreRuleSession(std::move(state), profile);
      const std::string ctx = "Arm1Catalog/MP_" + std::to_string(mr.id) + "_" + mr.name;
      std::optional<cs::Continuation> curStorage;
      const auto &c0 = sessionContinuation(session, curStorage);
      require(c0.native.wizards && c0.native.wizards->controllers.size() == 8u,
              ctx + ": expected 8 wizard controllers");
      assertStrictGridInvariants(c0, ctx + "/t0");
      for (unsigned t = 0; t < 2u; ++t) {
        session.step();
        ++totalTicks;
        assertStrictGridInvariants(sessionContinuation(session, curStorage),
                                   ctx + "/t" + std::to_string(t + 1u));
      }
    }
    ++catalogChecked;
  }

  // 1B. Deep 8-wizard FFA & 4v4 full-spellbook combat soak + mid-battle cold-reload parity.
  //     Always cover Region 22 (Greek City) and Region 31 (Medieval Plains I) for SpritePath
  //     section-fallback regression protection, plus 2 seed-sampled MP regions and 2 arenas.
  SplitMix64 pickRng(seed ^ 0x11111111ull);
  auto pushMpById = [&](unsigned rid, bool team4v4, bool sp1) {
    for (const auto &mr : mpRegions) {
      if (mr.id == rid) {
        matches.push_back(
            {"MP_" + std::to_string(mr.id) + "_" + mr.name, "Multiplayer", "", mr.id, team4v4, sp1});
        return;
      }
    }
  };
  pushMpById(22u, false, true);
  pushMpById(31u, true, false);
  for (std::size_t i = 0; i < 2u && !mpRegions.empty(); ++i) {
    const std::size_t idx = (std::size_t(pickRng.next()) + i * 17u) % mpRegions.size();
    const auto &mr = mpRegions[idx];
    matches.push_back({"MP_" + std::to_string(mr.id) + "_" + mr.name, "Multiplayer", "", mr.id,
                       (i % 2u) == 1u, (i % 2u) == 0u});
  }
  matches.push_back({"Arena_GPsec01_FFA8", "Greek/Plains", "GPsec01", std::nullopt, false, false});
  matches.push_back({"Arena_MCsec00_4v4", "Medieval/Camelot", "MCsec00", std::nullopt, true, true});

  unsigned matchesPassed = 0u;
  unsigned coldParityChecks = 0u;

  for (std::size_t mi = 0; mi < matches.size(); ++mi) {
    const auto &ms = matches[mi];
    enc::RealmBattleRequest req;
    req.realm = ms.realm;
    req.section = ms.section;
    req.regionId = ms.regionId;
    req.regionSeed = unsigned((seed + mi * 13u) & 0xffffu);
    req.summonRoster = enc::allCreatureSpecies();
    req.extraSpells = spells;
    req.poolCapacity = 32u;
    req.startingMana = 600u;
    req.humanPlayer = false; // All 8 wizards AI-driven for maximum multi-faction chaos!
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.quickBattlePlacesOfPower = 4u;
    req.quickBattleManaSprites = 6u;
    req.quickBattleArtefacts = 8u;
    req.sp1Balance = ms.sp1;
    req.wizards.clear();
    for (unsigned w = 0; w < 8u; ++w) {
      enc::WizardSlotSpec ws;
      ws.team = ms.team4v4 ? (w / 4u) : w;
      ws.human = false;
      ws.useAuthenticSpellbook = false;
      req.wizards.push_back(ws);
    }

    auto state = enc::newRealmBattle(install, req, unsigned((seed + mi * 97u) & 0xffffu));
    auto profile = enc::decodeInputs(state.campaign);
    auto session = restoreRuleSession(std::move(state), profile);

    const std::string ctx = "Arm1/" + ms.label;
    std::optional<cs::Continuation> curStorage;
    const auto &c0 = sessionContinuation(session, curStorage);
    require(c0.native.wizards && c0.native.wizards->controllers.size() == 8u,
            ctx + ": expected 8 wizard controllers");
    assertStrictGridInvariants(c0, ctx + "/t0");

    constexpr unsigned kTicks = 75u;
    for (unsigned t = 0; t < kTicks; ++t) {
      session.step();
      ++totalTicks;
      const auto &cur = sessionContinuation(session, curStorage);
      assertStrictGridInvariants(cur, ctx + "/t" + std::to_string(t + 1u));
      (void)enc::evaluateBattleOutcome(cur, 0);

      // Mid-battle cold Snapshot + CMD1 reload lockstep determinism check!
      if (t == 55u) {
        const auto snapBytes = game::encodeSnapshot(session.world().state());
        auto decodedState = game::decodeSnapshot(snapBytes);
        auto clone = restoreRuleSession(std::move(decodedState), profile);
        std::optional<cs::Continuation> cloneStorage;
        for (int k = 0; k < 15; ++k) {
          session.step();
          clone.step();
          ++totalTicks;
          assertStrictGridInvariants(sessionContinuation(session, curStorage), ctx + "/livePostCkpt");
          assertStrictGridInvariants(sessionContinuation(clone, cloneStorage), ctx + "/clonePostCkpt");
        }
        const auto liveEnc = cs::encode(sessionContinuation(session, curStorage));
        const auto cloneEnc = cs::encode(sessionContinuation(clone, cloneStorage));
        require(liveEnc == cloneEnc,
                ctx + ": 8-wizard cold-reload diverged after 15 lockstep ticks!");
        ++coldParityChecks;
        break;
      }
    }
    ++matchesPassed;
  }

  const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t0)
                             .count();
  std::cout << "[PASS] Arm1_AllMultiplayerRegions_8Wizard_FFA_And_4v4 seed=" << seed
            << " mpCatalog=" << catalogChecked << "/" << mpRegions.size()
            << " deepMatches=" << matchesPassed << " ticks=" << totalTicks
            << " coldParity=" << coldParityChecks << " ms=" << elapsedMs << "\n";
}

// ===========================================================================
// ARM 2: Live EncounterScene BattleReplayController Record + Chaos Scrubbing
// ===========================================================================
void arm2LiveReplayRecordAndScrubbing(const fs::path &install, std::uint64_t seed) {
  const auto t0 = std::chrono::steady_clock::now();
  SplitMix64 rng(seed ^ 0x20202020ull);

  enc::RealmBattleRequest req;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = enc::allCreatureSpecies();
  req.extraSpells = allPlayableSpells();
  req.poolCapacity = 20u;
  req.startingMana = 1200u;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.wizards = {
      {"", 0u, true, false},
      {"", 1u, false, false},
      {"", 2u, false, false},
      {"", 3u, false, false},
  };

  const unsigned battleSeed = unsigned(seed & 0xffffu);
  auto initialState = enc::newRealmBattle(install, req, battleSeed);
  scene::EncounterScene liveScene(install, std::move(initialState));
  // Stock Wizard 0 with an active artifact so activateArtifact replay commands fire cleanly.
  liveScene.mutateSandboxState([](cs::Continuation &c) {
    if (!c.world.creatures.empty()) {
      auto &a0 = c.world.creatures[0];
      a0.inventory[0] = {15u, 25u, 1u, 1u}; // Glasses of Vision
      a0.inventory[1] = {10u, 25u, 1u, 1u}; // Gauntlet of Might
      a0.inventoryCount = std::max(a0.inventoryCount, 2u);
    }
    if (c.native.wizards && !c.native.wizards->controllers.empty() &&
        !c.native.wizards->admission.resource.empty()) {
      c.native.wizards->controllers[0].maximumMana = 2000u;
      c.native.wizards->admission.resource[0] = 2000u * 256u;
    }
  });

  shell::BattleReplayController rec;
  rec.setKeyframeIntervalTicks(10u);
  rec.beginRecording(liveScene, "Celtic/Forest/CFsec01", "quickbattle-4wiz", battleSeed, 4u,
                     {{"fuzzer", "arm2"}});

  // Capture ground-truth state hash at every single tick during live recording!
  std::map<std::uint32_t, std::uint64_t> groundTruthHashes;
  groundTruthHashes[liveScene.tick()] = shell::captureReplaySnapshotAndHash(liveScene).second;

  const std::array<unsigned, 8> castCycle{1u, 2u, 71u, 42u, 58u, 72u, 41u, 16u};
  unsigned commandsRecorded = 0u;
  constexpr unsigned kRecordTicks = 40u;

  for (unsigned t = 0; t < kRecordTicks; ++t) {
    const auto status = liveScene.battle();
    if (!status || status->result != scene::BattleResult::playing)
      break;

    const auto tickNow = liveScene.tick();
    const auto &c = liveScene.committed();
    const auto p0 = c.world.creatures[0].ai.position;
    const auto d = c.world.dimensions;

    shell::BattleReplayCommand cmd;
    bool haveCmd = false;
    if (t == 2u) {
      cmd.kind = shell::BattleReplayCommandKind::activateArtifact;
      cmd.wizard = status->wizard;
      cmd.spellId = 0u;
      haveCmd = true;
    } else if (t == 6u) {
      cmd.kind = shell::BattleReplayCommandKind::castAtCell;
      cmd.wizard = status->wizard;
      cmd.spellId = 48u; // Wall of Stone / terrain edit for replay rollback stress
      cmd.cell = {std::clamp(p0.x + 2, 1, std::max(1, d.x - 2)),
                  std::clamp(p0.y + 2, 1, std::max(1, d.y - 2)), p0.z};
      haveCmd = true;
    } else if (t == 13u) {
      std::vector<scene::SceneIdentity> owned;
      std::optional<scene::SceneIdentity> enemy;
      for (unsigned s = 0; s < c.world.creatures.size(); ++s) {
        const auto &ai = c.world.creatures[s].ai;
        if (!ai.active || ai.health <= 0 || s >= c.generations.size())
          continue;
        if (ai.owner == 0 && owned.size() < 3u)
          owned.push_back({game::Family::creature, s, c.generations[s]});
        else if (ai.owner != 0 && !enemy)
          enemy = scene::SceneIdentity{game::Family::creature, s, c.generations[s]};
      }
      if (!owned.empty() && enemy) {
        cmd.kind = shell::BattleReplayCommandKind::targetGroup;
        cmd.members = owned;
        cmd.target = enemy;
        haveCmd = true;
      }
    } else if (t % 4u == 0u) {
      const unsigned sid = castCycle[(t / 4u) % castCycle.size()];
      const auto cat = cs::classifyWizardSpell(sid);
      cmd.wizard = status->wizard;
      cmd.spellId = sid;
      if (cat == cs::NativeSpellCategory::areaHazard || cat == cs::NativeSpellCategory::terrain) {
        cmd.kind = shell::BattleReplayCommandKind::castAtCell;
        cmd.cell = {std::clamp(p0.x + 2, 1, std::max(1, d.x - 2)),
                    std::clamp(p0.y + 1, 1, std::max(1, d.y - 2)), p0.z};
      } else {
        cmd.kind = shell::BattleReplayCommandKind::castSpell;
        if (cat == cs::NativeSpellCategory::allyBuff)
          cmd.target = status->wizard;
      }
      haveCmd = true;
    } else if (t % 7u == 3u) {
      std::vector<scene::SceneIdentity> owned;
      for (unsigned s = 0; s < c.world.creatures.size(); ++s) {
        const auto &ai = c.world.creatures[s].ai;
        if (ai.active && ai.health > 0 && ai.owner == 0 && s < c.generations.size()) {
          owned.push_back({game::Family::creature, s, c.generations[s]});
          if (owned.size() >= 3u)
            break;
        }
      }
      if (!owned.empty()) {
        cmd.kind = (t % 14u == 3u) ? shell::BattleReplayCommandKind::moveGroup
                                   : shell::BattleReplayCommandKind::stopGroup;
        cmd.members = owned;
        cmd.cell = {std::clamp(p0.x + int(rng.range(5u)) - 2, 1, std::max(1, d.x - 2)),
                    std::clamp(p0.y + int(rng.range(5u)) - 2, 1, std::max(1, d.y - 2)), p0.z};
        cmd.formation = enc::Formation::line;
        haveCmd = true;
      }
    }

    if (haveCmd && shell::applyReplayCommand(liveScene, cmd)) {
      rec.recordCommand(tickNow, cmd, 0u);
      ++commandsRecorded;
    }

    liveScene.step();
    rec.onRecordedTickAdvanced(liveScene);
    groundTruthHashes[liveScene.tick()] = shell::captureReplaySnapshotAndHash(liveScene).second;
  }

  const auto finalRecordedTick = liveScene.tick();
  require(finalRecordedTick >= 20u, "Arm2: battle ended too early to test scrubbing");
  require(rec.recordedCheckpointCount() >= 2u, "Arm2: expected >= 2 recorded keyframes");

  const fs::path tmpRep =
      fs::temp_directory_path() / ("mnm_qb_replay_arm2_" + std::to_string(seed) + ".mnmrep");
  const auto saved = rec.saveRecordingTo(tmpRep, liveScene, game::ReplayOutcome::inProgress, true);
  require(saved.durable, "Arm2: saveRecordingTo failed");

  // Load recording into fresh playback controller and verify full playback + chaos scrubbing!
  shell::BattleReplayController pb;
  pb.loadPlaybackFile(tmpRep);
  fs::remove(tmpRep);
  require(pb.isPlayback() && pb.finalTick() == finalRecordedTick,
          "Arm2: loaded replay finalTick mismatch");

  auto restoreFn = [&](const game::Bytes &snapBytes) -> std::unique_ptr<scene::EncounterScene> {
    return std::make_unique<scene::EncounterScene>(install, game::decodeSnapshot(snapBytes));
  };

  // Start at tick 0 and scrub forward, backward, to exact keyframes, between keyframes, and to end!
  std::unique_ptr<scene::EncounterScene> activeScene;
  const std::vector<std::uint32_t> scrubTargets{
      finalRecordedTick,
      0u,
      std::min<std::uint32_t>(33u, finalRecordedTick),
      10u,
      std::min<std::uint32_t>(25u, finalRecordedTick),
      0u,
      std::min<std::uint32_t>(17u, finalRecordedTick),
      std::min<std::uint32_t>(20u, finalRecordedTick),
      finalRecordedTick,
      5u,
      finalRecordedTick,
  };

  unsigned seeksVerified = 0u;
  for (std::uint32_t target : scrubTargets) {
    auto replaced = pb.seekToTick(target, activeScene.get(), restoreFn);
    if (replaced)
      activeScene = std::move(replaced);
    require(activeScene != nullptr, "Arm2: seekToTick yielded null scene");
    require(activeScene->tick() == target,
            "Arm2: seekToTick landed on tick " + std::to_string(activeScene->tick()) +
                " expected " + std::to_string(target));
    require(!pb.lastDesync().has_value(),
            "Arm2: replay desync detected during scrub to tick " + std::to_string(target));

    const auto hashNow = shell::captureReplaySnapshotAndHash(*activeScene).second;
    const auto gtIt = groundTruthHashes.find(target);
    require(gtIt != groundTruthHashes.end() && gtIt->second == hashNow,
            "Arm2: scrubbed state hash diverged from live recording at tick " +
                std::to_string(target));

    const QImage img = activeScene->present();
    require(!img.isNull() && nonBlackFraction(img) > 0.05,
            "Arm2: blank frame after replay scrub to tick " + std::to_string(target));
    ++seeksVerified;
  }
  require(pb.finalHashVerified(), "Arm2: finalHashVerified was false after seeking to end");

  const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t0)
                             .count();
  std::cout << "[PASS] Arm2_LiveEncounterScene_ReplayRecord_And_Scrubbing seed=" << seed
            << " ticks=" << finalRecordedTick << " cmds=" << commandsRecorded
            << " keyframes=" << rec.recordedCheckpointCount()
            << " seeksVerified=" << seeksVerified << " ms=" << elapsedMs << "\n";
}

// ===========================================================================
// ARM 3: RCMD Codec + BattleReplay Adversarial Mutation & Desync Fuzz
// ===========================================================================
void arm3ReplayCommandAndDesyncFuzz(std::uint64_t seed) {
  const auto t0 = std::chrono::steady_clock::now();
  SplitMix64 rng(seed ^ 0x30303030ull);

  // Build valid seeds for all 8 BattleReplayCommandKind variants and round-trip them.
  std::vector<game::Bytes> cmdSeeds;
  for (int k = 1; k <= 8; ++k) {
    shell::BattleReplayCommand cmd;
    cmd.kind = static_cast<shell::BattleReplayCommandKind>(k);
    cmd.wizard = {game::Family::creature, 0u, 1u};
    cmd.spellId = 71u;
    cmd.target = scene::SceneIdentity{game::Family::creature, 1u, 2u};
    cmd.cell = {12, 14, 1};
    cmd.members = {{game::Family::creature, 0u, 1u}, {game::Family::creature, 2u, 3u}};
    cmd.formation = enc::Formation::column;
    cmd.queued = true;
    cmd.patrol = true;
    cmd.guard = true;
    cmd.dialogueEventId = 42u;
    cmd.skipDialogueChain = true;
    cmd.updateSelection = true;
    cmd.selectedActorName = "Cornelius";
    cmd.selectedCreatureType = 5;
    cmd.tutorialSpellId = 1;
    cmd.interfaceCommand = "SPELL_CAST";

    const auto encoded = shell::encodeReplayCommand(cmd);
    const auto decoded = shell::decodeReplayCommand(encoded);
    require(decoded.kind == cmd.kind, "Arm3: RCMD round-trip kind mismatch");
    cmdSeeds.push_back(encoded);
  }

  // Mutate RCMD byte streams 600 times under ASan + UBSan.
  unsigned cmdOk = 0u, cmdErr = 0u;
  for (unsigned i = 0; i < 600u; ++i) {
    auto buf = cmdSeeds[i % cmdSeeds.size()];
    const unsigned ops = 1u + rng.range(4u);
    for (unsigned op = 0; op < ops; ++op) {
      const unsigned m = rng.range(4u);
      if (m == 0u && !buf.empty())
        buf.resize(rng.range(unsigned(buf.size())));
      else if (m == 1u && !buf.empty())
        buf[rng.range(unsigned(buf.size()))] ^= static_cast<std::uint8_t>(1u << rng.range(8u));
      else if (m == 2u && buf.size() >= 4u) {
        const std::size_t off = rng.range(unsigned(buf.size() - 3u));
        buf[off] = 0xffu;
        buf[off + 1] = 0xffu;
        buf[off + 2] = 0xffu;
        buf[off + 3] = 0x7fu;
      } else if (buf.size() < 2048u) {
        buf.push_back(static_cast<std::uint8_t>(rng.next() & 0xffu));
      }
    }
    try {
      (void)shell::decodeReplayCommand(buf);
      ++cmdOk;
    } catch (const std::exception &) {
      ++cmdErr;
    }
  }

  // Verify BattleReplayPlayer explicit desync detection & malformed replay refusals.
  game::BattleReplay rep;
  rep.header.scenarioId = "test";
  rep.header.mode = "realm";
  rep.header.playerCount = 2u;
  rep.header.initialSnapshot = {1u, 2u, 3u, 4u};
  rep.inputs.push_back({5u, 0u, cmdSeeds.front()});
  rep.checkpoints.push_back({10u, 0x1111222233334444ull, {5u, 6u}});
  rep.footer.finalTick = 20u;
  rep.footer.finalStateHash = 0xaaaabbbbccccddddull;
  rep.footer.outcome = game::ReplayOutcome::victory;

  const auto repBytes = game::encodeBattleReplay(rep);
  const auto repDec = game::decodeBattleReplay(repBytes);
  game::BattleReplayPlayer player(repDec);
  require(!player.verifyStateHash(10u, 0x1111222233334444ull).has_value(),
          "Arm3: matching checkpoint hash reported desync");
  const auto ckDesync = player.verifyStateHash(10u, 0xdeadbeefull);
  require(ckDesync.has_value() && ckDesync->tick == 10u && !ckDesync->isFinalHash,
          "Arm3: mismatched checkpoint hash failed to report desync");
  const auto finDesync = player.verifyStateHash(20u, 0xbadc0ffeeull);
  require(finDesync.has_value() && finDesync->tick == 20u && finDesync->isFinalHash,
          "Arm3: mismatched final hash failed to report desync");

  // Negative control: corrupted CRC32 must be rejected.
  auto badCrc = repBytes;
  badCrc[badCrc.size() / 2u] ^= 0x01u;
  bool threwCrc = false;
  try {
    (void)game::decodeBattleReplay(badCrc);
  } catch (const std::exception &) {
    threwCrc = true;
  }
  require(threwCrc, "Arm3: corrupted CRC32 replay was accepted");

  const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t0)
                             .count();
  std::cout << "[PASS] Arm3_ReplayCommandCodec_And_DesyncFuzz seed=" << seed
            << " cmdOk=" << cmdOk << " cmdErr=" << cmdErr << " ms=" << elapsedMs << "\n";
}

// ===========================================================================
// ARM 4: 8-Peer PE32 Lockstep Host/Client + Fault Injection + Packet Fuzz
// ===========================================================================
void arm4Pe32LockstepEightPeerChaosFuzz(std::uint64_t seed) {
  const auto t0 = std::chrono::steady_clock::now();
  SplitMix64 rng(seed ^ 0x40404040ull);

  // 4A. Full 8-peer lockstep simulation with packet drop/resend, duplicates, pause/resume,
  //     mid-game disconnects, PRNG desync injection, and BattleLog playback verification.
  game::Pe32LockstepHost host;
  game::Pe32NetworkConfig netCfg;
  netCfg.messageDelayFramesLan = 3;
  netCfg.messageResendDelayMs = 500;
  netCfg.validationMessages = true;

  std::vector<game::Pe32LockstepClient> clients;
  for (std::uint8_t slot = 1u; slot <= 8u; ++slot) {
    require(host.registerPeer(slot, "Wizard" + std::to_string(slot)),
            "Arm4A: registerPeer failed");
    clients.emplace_back(slot, game::Pe32LockstepTransport::IpxLan, netCfg);
    clients.back().primeInitialLookahead();
  }

  // Send HostLobbyReady (opcode 20) from all 8 peers -> host starts session.
  for (std::uint8_t slot = 1u; slot <= 8u; ++slot) {
    game::Pe32LockstepPacket ready;
    ready.opcode = static_cast<std::uint8_t>(game::Pe32LockstepOpcode::HostLobbyReady);
    ready.senderSlot = slot;
    std::vector<game::Pe32LockstepPacket> out;
    require(host.ingestClientPacket(ready, out), "Arm4A: HostLobbyReady ignored");
    for (const auto &pkt : out) {
      for (auto &cl : clients)
        (void)cl.ingestHostPacket(pkt);
    }
  }
  require(host.sessionStarted(), "Arm4A: host session did not start after 8 peers ready");

  // Exercise control helpers & cast-command packing round-trip.
  game::Pe32LockstepControlState ctrlState{};
  const auto pauseHdr = game::pe32RequestLockstepPause(ctrlState, 1);
  require(pauseHdr == game::pe32MakePauseHeader0x1a() && ctrlState.pauseShowDialogFlag == 1,
          "Arm4A: pause header mismatch");
  require(game::pe32RequestLockstepResume() == game::pe32MakeResumeHeader0x1b(),
          "Arm4A: resume header mismatch");
  game::pe32ArmHostTimerFlag(ctrlState);
  require(ctrlState.hostTimerArmed, "Arm4A: hostTimerArmed not set");

  game::Pe32CastDescriptor desc{};
  for (std::size_t i = 0; i < desc.size(); ++i)
    desc[i] = static_cast<std::uint32_t>(rng.next());
  const auto packedCast = game::pe32BuildPackedCastCommand(desc);
  game::Pe32CastDescriptor unpacked{};
  unpacked[9] = 0xdeadbeefu;
  game::pe32UnpackCastCommandPayload(packedCast, unpacked);
  require(unpacked[0] == (desc[0] & 0xffu) && unpacked[1] == (desc[1] & 0xffffu) &&
              unpacked[2] == (desc[2] & 0xffffu) && unpacked[3] == (desc[3] & 0xffffu) &&
              unpacked[4] == (desc[4] & 0xffffu) && unpacked[5] == (desc[5] & 0xffffu) &&
              unpacked[6] == (desc[6] & 0xffffu) &&
              unpacked[7] == ((desc[7] & 0xffu) == 0xffu ? 0xffffffffu : (desc[7] & 0xffu)) &&
              unpacked[8] == ((desc[8] & 0xffu) == 0xffu ? 0xffffffffu : (desc[8] & 0xffu)) &&
              unpacked[9] == 0xdeadbeefu && unpacked[10] == desc[10] &&
              unpacked[11] == (desc[11] & 0xffu),
          "Arm4A: packed cast command round-trip mismatch");

  std::vector<std::uint8_t> battleLogStream;
  std::set<std::uint8_t> activePeers{1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
  unsigned framesExecuted = 0u;
  unsigned totalEventsExecuted = 0u;
  unsigned resendsTriggered = 0u;

  constexpr std::uint32_t kLockstepFrames = 60u;
  for (std::uint32_t frame = 0u; frame < kLockstepFrames; ++frame) {
    // Shared deterministic PRNG word for this frame.
    const std::uint32_t rngA = static_cast<std::uint32_t>(frame * 2654435761u + 17u);
    const std::uint32_t rngB = static_cast<std::uint32_t>(frame * 2246822519u + 99u);
    const std::uint32_t prngWord = game::pe32PrngValidationWord(rngA, rngB);

    // Mid-game peer disconnects at frame 25 (peer 8) and frame 40 (peer 7).
    if (frame == 25u || frame == 40u) {
      const std::uint8_t dropPeer = (frame == 25u) ? 8u : 7u;
      game::Pe32LockstepPacket dc;
      dc.opcode = static_cast<std::uint8_t>(game::Pe32LockstepOpcode::HostClientDisconnect);
      dc.senderSlot = dropPeer;
      dc.targetFrame = frame + std::uint32_t(netCfg.messageDelayFramesLan);
      std::vector<game::Pe32LockstepPacket> dcOut;
      (void)host.ingestClientPacket(dc, dcOut);
      for (const auto &pkt : dcOut) {
        for (std::uint8_t ps : activePeers)
          (void)clients[ps - 1u].ingestHostPacket(pkt);
      }
      activePeers.erase(dropPeer);
    }

    // Queue random legal battle events + pause/resume + adversarial invalid opcodes on peers.
    std::vector<game::Pe32LockstepPacket> broadcasts;
    for (std::uint8_t ps : activePeers) {
      auto &cl = clients[ps - 1u];
      cl.recordLocalPrngWord(frame, prngWord);
      if (rng.range(2u) == 0u) {
        game::Pe32LockstepEvent ev;
        ev.opcode = static_cast<std::uint8_t>(4u + rng.range(11u)); // 4..14
        ev.peerSlot = ps;
        ev.arg0 = rng.range(103u);
        ev.arg1 = int(rng.range(64u));
        ev.arg2 = int(rng.range(64u));
        ev.arg3 = int(rng.range(8u));
        (void)cl.queueLocalEvent(ev);
      }
      if (frame == 15u && ps == 1u) {
        (void)cl.queueLocalEvent(
            {static_cast<std::uint8_t>(game::Pe32LockstepOpcode::LockstepPause), ps, 0u, 0, 0, 0});
      }
      if (frame == 18u && ps == 1u) {
        (void)cl.queueLocalEvent(
            {static_cast<std::uint8_t>(game::Pe32LockstepOpcode::LockstepResume), ps, 0u, 0, 0, 0});
      }

      const auto pkt = cl.buildClientFramePacket(frame, prngWord);
      // Round-trip packet through binary wire codec!
      std::vector<std::uint8_t> wire;
      std::string encErr;
      require(game::encodeLockstepPacket(pkt, wire, &encErr),
              "Arm4A: encodeLockstepPacket failed: " + encErr);
      game::Pe32LockstepPacket wireDec;
      require(game::decodeLockstepPacket(wire, wireDec, &encErr) && wireDec == pkt,
              "Arm4A: decodeLockstepPacket round-trip mismatch: " + encErr);

      std::vector<game::Pe32LockstepPacket> out;
      (void)host.ingestClientPacket(wireDec, out);
      for (auto &b : out)
        broadcasts.push_back(std::move(b));
    }

    // Deliver broadcasts with fault injection: duplicate delivery + simulated drop & resend!
    for (const auto &b : broadcasts) {
      // Append authoritative frame to battle log stream.
      if (b.opcode == static_cast<std::uint8_t>(game::Pe32LockstepOpcode::LockstepFrame)) {
        game::Pe32BattleLogRecord rec;
        rec.recordedFrame = b.targetFrame;
        rec.prngWord = prngWord;
        rec.flags = 0u;
        rec.framePacket = b;
        std::vector<std::uint8_t> logBytes;
        require(game::encodeBattleLogRecord(rec, logBytes),
                "Arm4A: encodeBattleLogRecord failed");
        battleLogStream.insert(battleLogStream.end(), logBytes.begin(), logBytes.end());
      }

      for (std::uint8_t ps : activePeers) {
        auto &cl = clients[ps - 1u];
        // Simulate dropped packet on peer 2 at frame 10 -> recover via opcode 19 resend!
        if (ps == 2u && b.targetFrame == 13u && frame == 10u)
          continue;
        (void)cl.ingestHostPacket(b);
        // Duplicate delivery must remain idempotent!
        if (rng.range(4u) == 0u)
          (void)cl.ingestHostPacket(b);
      }
    }

    // Execute current frame on all active peers (recovering any simulated drop via resend).
    std::vector<std::vector<game::Pe32LockstepEvent>> frameLogByPeer;
    for (std::uint8_t ps : activePeers) {
      auto &cl = clients[ps - 1u];
      if (!cl.canAdvanceFrame(frame)) {
        const auto reqPkt = cl.pollResendRequest(frame, 600u);
        require(reqPkt.has_value(), "Arm4A: stalled client failed to emit resend request");
        std::vector<game::Pe32LockstepPacket> reply;
        require(host.ingestClientPacket(*reqPkt, reply) && !reply.empty(),
                "Arm4A: host failed to answer resend request for frame " + std::to_string(frame));
        for (const auto &rp : reply)
          (void)cl.ingestHostPacket(rp);
        ++resendsTriggered;
      }
      require(cl.canAdvanceFrame(frame),
              "Arm4A: client " + std::to_string(ps) + " still stalled at frame " +
                  std::to_string(frame));
      std::vector<game::Pe32LockstepEvent> executed;
      const auto rep = cl.executeFrame(frame, [&](const game::Pe32LockstepEvent &ev) {
        executed.push_back(ev);
      });
      require(rep.status == game::Pe32FrameExecuteStatus::Executed,
              "Arm4A: executeFrame failed on peer " + std::to_string(ps) + " frame " +
                  std::to_string(frame) + ": " + rep.diagnostic);
      totalEventsExecuted += rep.executedEvents;
      frameLogByPeer.push_back(std::move(executed));
    }
    // Every active peer MUST execute the exact same event sequence in lockstep!
    for (std::size_t i = 1u; i < frameLogByPeer.size(); ++i) {
      require(frameLogByPeer[i] == frameLogByPeer[0],
              "Arm4A: peer lockstep event divergence at frame " + std::to_string(frame));
    }
    ++framesExecuted;
  }

  require(resendsTriggered >= 1u, "Arm4A: expected >= 1 simulated drop/resend recovery");

  // Verify PRNG desync detection on a dedicated client.
  {
    game::Pe32LockstepClient desyncClient(1u, game::Pe32LockstepTransport::IpxLan, netCfg);
    desyncClient.primeInitialLookahead();
    desyncClient.recordLocalPrngWord(0u, 0x12345678u);
    game::Pe32LockstepPacket badFrame;
    badFrame.opcode = static_cast<std::uint8_t>(game::Pe32LockstepOpcode::LockstepFrame);
    badFrame.senderSlot = 0u;
    badFrame.targetFrame = 3u;
    badFrame.events.push_back(
        {static_cast<std::uint8_t>(game::Pe32LockstepOpcode::PrngValidation), 2u, 0x12345679u, 0, 0,
         0});
    (void)desyncClient.ingestHostPacket(badFrame);
    const auto rep = desyncClient.executeFrame(3u);
    require(rep.status == game::Pe32FrameExecuteStatus::PrngDesync && desyncClient.desynced() &&
                desyncClient.quitPosted() && !desyncClient.canAdvanceFrame(4u),
            "Arm4A: PRNG mismatch failed to trigger PrngDesync abort");
  }

  // Verify BattleLog stream load & sequential playback + out-of-synch detection.
  {
    game::Pe32BattleLogPlayer logPlayer;
    std::string logErr;
    require(logPlayer.loadStream(battleLogStream, &logErr),
            "Arm4A: BattleLogPlayer::loadStream failed: " + logErr);
    std::uint32_t expectedFrame = 3u;
    while (!logPlayer.empty()) {
      game::Pe32BattleLogRecord rec;
      const auto st = logPlayer.stepPlayback(expectedFrame, &rec);
      require(st == game::Pe32PlaybackFrameState::ExecuteNow && rec.recordedFrame == expectedFrame,
              "Arm4A: BattleLog playback out of order at frame " + std::to_string(expectedFrame));
      ++expectedFrame;
    }
    // Negative control: past-frame record must flag OutOfSynch.
    game::Pe32BattleLogPlayer desyncLog;
    game::Pe32BattleLogRecord pastRec;
    pastRec.recordedFrame = 2u;
    desyncLog.appendRecord(pastRec);
    std::string diag;
    require(desyncLog.stepPlayback(5u, nullptr, &diag) == game::Pe32PlaybackFrameState::OutOfSynch &&
                desyncLog.desynced() && desyncLog.quitPosted(),
            "Arm4A: BattleLog failed to detect OutOfSynch");
  }

  // 4B. Wire packet, header, BattleLog & network-config mutation fuzzing (1,000 iterations).
  game::Pe32LockstepPacket samplePkt;
  samplePkt.opcode = static_cast<std::uint8_t>(game::Pe32LockstepOpcode::LockstepFrame);
  samplePkt.senderSlot = 1u;
  samplePkt.targetFrame = 10u;
  samplePkt.sequence = 7u;
  samplePkt.events.push_back({4u, 1u, 71u, 10, 12, 1});
  samplePkt.text = "hello";
  std::vector<std::uint8_t> pktSeed;
  require(game::encodeLockstepPacket(samplePkt, pktSeed), "Arm4B: encode seed packet failed");

  unsigned wireOk = 0u, wireErr = 0u;
  for (unsigned i = 0; i < 1000u; ++i) {
    auto buf = (i % 2u == 0u) ? pktSeed : battleLogStream;
    if (buf.size() > 256u)
      buf.resize(256u);
    const unsigned ops = 1u + rng.range(5u);
    for (unsigned op = 0; op < ops; ++op) {
      const unsigned m = rng.range(4u);
      if (m == 0u && !buf.empty())
        buf.resize(rng.range(unsigned(buf.size())));
      else if (m == 1u && !buf.empty())
        buf[rng.range(unsigned(buf.size()))] = static_cast<std::uint8_t>(rng.next() & 0xffu);
      else if (m == 2u && buf.size() < 1500u)
        buf.resize(buf.size() + 1u + rng.range(64u), static_cast<std::uint8_t>(rng.next() & 0xffu));
      else if (!buf.empty())
        buf[rng.range(unsigned(buf.size()))] ^= 0xffu;
    }

    game::Pe32LockstepPacket outPkt;
    if (game::decodeLockstepPacket(buf, outPkt))
      ++wireOk;
    else
      ++wireErr;

    game::Pe32BattleLogRecord outRec;
    std::size_t consumed = 0u;
    (void)game::decodeBattleLogRecord(buf.data(), buf.size(), outRec, &consumed);

    game::Pe32BattleLogPlayer tmpLog;
    (void)tmpLog.loadStream(buf);

    game::Pe32NetPacketHeader hdr;
    (void)game::pe32DecodeNetPacketHeader(buf.data(), buf.size(), hdr);

    if (i < 100u) {
      std::string cfgStr(reinterpret_cast<const char *>(buf.data()), buf.size());
      (void)game::parsePe32NetworkConfig(cfgStr);
    }
  }

  const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t0)
                             .count();
  std::cout << "[PASS] Arm4_Pe32Lockstep_8Peer_HostClient_PacketFuzz seed=" << seed
            << " frames=" << framesExecuted << " events=" << totalEventsExecuted
            << " resends=" << resendsTriggered << " wireOk=" << wireOk << " wireErr=" << wireErr
            << " ms=" << elapsedMs << "\n";
}

} // namespace

int main(int argc, char **argv) try {
  std::cout << std::unitbuf;
  std::cerr << std::unitbuf;
  QApplication app(argc, argv);

  if (argc < 2) {
    std::cerr << "Usage: native-quickbattle-replay-lockstep-fuzz-test INSTALL_ROOT "
                 "[--seed N] [--arm 1..4]\n";
    return 2;
  }
  const fs::path install(argv[1]);
  std::uint64_t seed = 20261225ull;
  unsigned onlyArm = 0u;
  bool fullCatalogSim = false;
  for (int i = 2; i < argc; ++i) {
    const std::string arg(argv[i]);
    if (arg == "--seed" && i + 1 < argc)
      seed = std::stoull(argv[++i]);
    else if (arg == "--arm" && i + 1 < argc)
      onlyArm = static_cast<unsigned>(std::stoul(argv[++i]));
    else if (arg == "--full-catalog")
      fullCatalogSim = true;
  }

  const auto tStart = std::chrono::steady_clock::now();
  if (onlyArm == 0u || onlyArm == 1u)
    arm1EightWizardQuickBattleSweep(install, seed, fullCatalogSim);
  if (onlyArm == 0u || onlyArm == 2u)
    arm2LiveReplayRecordAndScrubbing(install, seed);
  if (onlyArm == 0u || onlyArm == 3u)
    arm3ReplayCommandAndDesyncFuzz(seed);
  if (onlyArm == 0u || onlyArm == 4u)
    arm4Pe32LockstepEightPeerChaosFuzz(seed);

  const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - tStart)
                           .count();
  std::cout << "native-quickbattle-replay-lockstep-fuzz-test: ALL ARMS PASSED (seed=" << seed
            << ", total_ms=" << totalMs << ")\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << "native-quickbattle-replay-lockstep-fuzz-test FAILED: " << e.what() << "\n";
  return 1;
}
