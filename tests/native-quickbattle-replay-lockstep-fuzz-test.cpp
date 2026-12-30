#include "../apps/command-session/native_geometry.hpp"
#include "../apps/command-session/native_owner_sources.hpp"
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

// ===========================================================================
// ARM 5: Quick Battle Respawn Save/Reload & Real-Sim Multi-Peer Lockstep Fuzz
// ===========================================================================
void arm5QuickBattleRespawnSaveReloadAndLockstepFuzz(const fs::path &install, std::uint64_t seed) {
  const auto t0 = std::chrono::steady_clock::now();
  SplitMix64 rng(seed ^ 0x50505050ull);
  const auto spells = allPlayableSpells();

  auto buildQbRequest = [&](unsigned regionId, unsigned numWizards, bool teamMode,
                            unsigned lives, bool sp1, unsigned regionSeed) {
    enc::RealmBattleRequest req;
    req.realm = "Multiplayer";
    req.regionId = regionId;
    req.regionSeed = regionSeed;
    req.summonRoster = enc::allCreatureSpecies();
    req.extraSpells = spells;
    req.poolCapacity = 48u;
    req.startingMana = 300u;
    req.difficulty = 0u;
    req.humanPlayer = false;
    req.powerPointsOnly = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.talismans = {3u, 3u, 3u};
    req.quickBattlePlacesOfPower = 2u;
    req.quickBattleManaSprites = 4u;
    req.quickBattleArtefacts = 4u;
    req.quickBattleHealth = 200u;
    req.quickBattleControlLimit = 15u;
    req.quickBattleLives = lives;
    req.quickBattleMagicItems = 15u;
    req.quickBattleNoInitialGuards = true;
    req.sp1Balance = sp1;
    req.wizards.clear();
    for (unsigned w = 0u; w < numWizards; ++w) {
      enc::WizardSlotSpec ws;
      ws.team = teamMode ? (w / (numWizards / 2u)) : w;
      ws.human = false;
      ws.useAuthenticSpellbook = false;
      req.wizards.push_back(ws);
    }
    return req;
  };

  auto applyWizardDamage = [](cs::LiveSession &live, const enc::Profile &prof,
                              unsigned victimSlot, int amount, int killerOwner) {
    live.mutateWithCommands([&](cs::Continuation &c, cs::model::OwnedCreatureCommands &cmds) {
      if (victimSlot >= c.world.creatures.size())
        return;
      auto &victim = c.world.creatures[victimSlot];
      if (!victim.ai.active || victim.ai.health == 0u)
        return;
      auto fx = enc::consequences(prof)(c);
      if (fx.bindCommands)
        fx.bindCommands(cmds);
      fx.damage(victim, amount, killerOwner, killerOwner >= 0 ? unsigned(killerOwner) : 0u);
      cs::updateNativeWorldPlannerSources(c);
    });
  };

  auto restoreLiveFromSnapshot = [](const game::Bytes &snapBytes, const enc::Profile &prof) {
    game::State st = game::decodeSnapshot(snapBytes);
    return cs::LiveSession::fromState(st, enc::runtime(prof));
  };

  auto verifyColdReloadLockstep = [&](cs::LiveSession &live, const enc::Profile &prof,
                                      unsigned lockstepTicks, const std::string &ctx) {
    const auto encBefore = cs::encode(live.continuation());
    const auto snapBytes = game::encodeSnapshot(live.exportState());
    auto clone = restoreLiveFromSnapshot(snapBytes, prof);
    require(cs::encode(clone.continuation()) == encBefore,
            ctx + ": immediate post-decode continuation mismatch");
    for (unsigned k = 0u; k < lockstepTicks; ++k) {
      (void)live.step();
      (void)clone.step();
      assertStrictGridInvariants(live.continuation(), ctx + "/live_k" + std::to_string(k));
      assertStrictGridInvariants(clone.continuation(), ctx + "/clone_k" + std::to_string(k));
    }
    require(cs::encode(live.continuation()) == cs::encode(clone.continuation()),
            ctx + ": cold-reload diverged after " + std::to_string(lockstepTicks) + " ticks");
  };

  auto countCatchupSprites = [](const cs::model::AutonomousCreature &w) {
    unsigned total = 0u;
    for (const auto &it : w.inventory) {
      if (it.available != 0u && it.kind == 19u)
        total += (it.count > 0u ? it.count : 1u);
    }
    return total;
  };

  // -------------------------------------------------------------------------
  // 5A. Quick Battle Mid-Death / Staggered Mid-Respawn / Respawn-1 / Post-Respawn
  //     Cold Snapshot Save/Reload Parity (FFA + 2v2 Teams, v1.0 & SP1)
  // -------------------------------------------------------------------------
  unsigned reloadCheckpointsVerified = 0u;
  unsigned totalRespawnsVerified = 0u;
  struct ArenaCase {
    std::string label;
    unsigned regionId;
    bool teamMode;
    bool sp1;
  };
  const std::vector<ArenaCase> arenaCases{
      {"QB_MP4_4wFFA_v10", 4u, false, false},
      {"QB_MP22_4w2v2_SP1", 22u, true, true},
  };
  for (std::size_t ai = 0u; ai < arenaCases.size(); ++ai) {
    const auto &ac = arenaCases[ai];
    const auto req = buildQbRequest(ac.regionId, 4u, ac.teamMode, 3u, ac.sp1,
                                    unsigned((seed + ai * 29u) & 0xffffu));
    const auto prof = enc::decodeInputs(enc::loadRealmBattleInputs(install, req));
    auto live = enc::createLive(prof, unsigned((seed + ai * 53u) & 0xffffu));
    const std::string ctx = "Arm5A/" + ac.label;

    for (unsigned t = 0u; t < 12u; ++t) {
      (void)live.step();
      assertStrictGridInvariants(live.continuation(), ctx + "/open");
    }

    // Checkpoint 1: Exact death tick (Wizard 1 killed by Wizard 0 -> respawnTimerTicks == 50).
    applyWizardDamage(live, prof, 1u, 9999, 0);
    {
      const auto &c = live.continuation();
      const auto &qb = c.native.wizards->quickBattleRuntimes;
      require(c.world.creatures[1].ai.health == 0u && qb[1].deaths == 1u &&
                  qb[1].remainingLives == 2u && qb[1].respawnTimerTicks == 50u &&
                  qb[0].kills == 1u,
              ctx + ": Wizard 1 death/lives/respawn state mismatch");
      require(countCatchupSprites(c.world.creatures[1]) >= 1u,
              ctx + ": Wizard 1 missing catch-up Mana Sprites queued on death");
    }
    // Cold reload at exact death tick, step 25 ticks to mid-respawn (timer == 25).
    verifyColdReloadLockstep(live, prof, 25u, ctx + "/ck1_death_to_mid");
    ++reloadCheckpointsVerified;

    // Checkpoint 2: Staggered dual-wizard mid-respawn! Kill Wizard 2 while Wizard 1 is at 25t.
    require(live.continuation().native.wizards->quickBattleRuntimes[1].respawnTimerTicks == 25u,
            ctx + ": expected Wizard 1 respawnTimerTicks == 25 at mid-countdown");
    applyWizardDamage(live, prof, 2u, 9999, 3);
    require(live.continuation().native.wizards->quickBattleRuntimes[2].respawnTimerTicks == 50u &&
                live.continuation().native.wizards->quickBattleRuntimes[2].remainingLives == 2u,
            ctx + ": staggered Wizard 2 death did not schedule 50-tick respawn");
    // Cold reload while BOTH Wizard 1 (25t) and Wizard 2 (50t) are dead/respawning,
    // stepping 24 ticks right up to respawn-1 for Wizard 1!
    verifyColdReloadLockstep(live, prof, 24u, ctx + "/ck2_dual_mid_respawn");
    ++reloadCheckpointsVerified;

    // Checkpoint 3: Exact respawn-1 boundary (Wizard 1 timer == 1) -> step 27 ticks across BOTH
    // Wizard 1 respawn (t+1) AND Wizard 2 respawn (t+26) + Mana Sprite periodic regen!
    require(live.continuation().native.wizards->quickBattleRuntimes[1].respawnTimerTicks == 1u &&
                live.continuation().native.wizards->quickBattleRuntimes[2].respawnTimerTicks == 26u,
            ctx + ": expected staggered respawn timers (1, 26) before ck3");
    verifyColdReloadLockstep(live, prof, 27u, ctx + "/ck3_across_both_respawns");
    ++reloadCheckpointsVerified;

    {
      const auto &c = live.continuation();
      const auto &w1 = c.world.creatures[1];
      const auto &w2 = c.world.creatures[2];
      require(w1.ai.active && w1.ai.health > 0u && w2.ai.active && w2.ai.health > 0u,
              ctx + ": Wizard 1 and Wizard 2 must both be alive after respawn");
      require(c.native.wizards->quickBattleRuntimes[1].respawnTimerTicks == 0u &&
                  c.native.wizards->quickBattleRuntimes[2].respawnTimerTicks == 0u,
              ctx + ": respawn timers must clear after respawn");
      totalRespawnsVerified += 2u;
    }

    // Checkpoint 4: Partial non-lethal damage score (+/-50) + post-respawn cold reload.
    const std::int32_t score0Before = live.continuation().native.wizards->quickBattleRuntimes[0].score;
    const unsigned w1HpBefore = live.continuation().world.creatures[1].ai.health;
    if (w1HpBefore > 60u) {
      applyWizardDamage(live, prof, 1u, 50, 0);
      require(live.continuation().native.wizards->quickBattleRuntimes[0].score > score0Before,
              ctx + ": post-respawn partial damage did not update Quick Battle score");
    }
    verifyColdReloadLockstep(live, prof, 15u, ctx + "/ck4_post_respawn");
    ++reloadCheckpointsVerified;
  }

  // -------------------------------------------------------------------------
  // 5B. Live EncounterScene MNMREP01 Recording & Scrubbing Across Death + 50-Tick Respawn
  // -------------------------------------------------------------------------
  unsigned replayScrubsAcrossRespawn = 0u;
  {
    auto req = buildQbRequest(4u, 3u, false, 2u, false, unsigned((seed + 77u) & 0xffffu));
    req.humanPlayer = true;
    req.wizards[0].human = true;
    auto initState = enc::newRealmBattle(install, req, unsigned((seed + 77u) & 0xffffu));
    scene::EncounterScene liveScene(install, std::move(initState));
    // Place Wizard 1 within Lightning (72) range with 10 HP so a recorded castSpell kills it
    // cleanly inside the replay stream and drives a full 50-tick Quick Battle respawn!
    liveScene.mutateSandboxState([](cs::Continuation &c) {
      if (c.world.creatures.size() >= 2u) {
        c.world.creatures[1].ai.health = 10u;
      }
      if (c.native.wizards && !c.native.wizards->controllers.empty() &&
          !c.native.wizards->admission.resource.empty()) {
        c.native.wizards->controllers[0].maximumMana = 2000u;
        c.native.wizards->admission.resource[0] = 2000u * 256u;
        if (72u < c.native.wizards->controllers[0].learned.size())
          c.native.wizards->controllers[0].learned[72u] = 1u;
        // Zero Wizard 1's opening mana so Pe32DualOwnerBrain Tick-1 bootstrap
        // cannot immediately self-Cure above Lightning's lethal threshold before t=2.
        if (c.native.wizards->admission.resource.size() > 1u)
          c.native.wizards->admission.resource[1] = 0u;
      }
    });

    shell::BattleReplayController rec;
    rec.setKeyframeIntervalTicks(12u);
    rec.beginRecording(liveScene, "MP4/quickbattle-respawn", "quickbattle-3wiz-respawn",
                       unsigned((seed + 77u) & 0xffffu), 3u, {{"fuzzer", "arm5b"}});

    std::map<std::uint32_t, std::uint64_t> gtHashes;
    gtHashes[liveScene.tick()] = shell::captureReplaySnapshotAndHash(liveScene).second;
    std::uint32_t deathTick = 0u;
    std::uint32_t respawnTick = 0u;

    for (unsigned t = 0u; t < 150u && (respawnTick == 0u || liveScene.tick() < respawnTick + 12u);
         ++t) {
      const auto &cNow = liveScene.committed();
      if (t == 2u || (deathTick == 0u && t > 2u && t < 35u && (t % 5u == 0u))) {
        const auto status = liveScene.battle();
        if (status && cNow.world.creatures.size() > 1u && cNow.world.creatures[1].ai.health > 0u) {
          shell::BattleReplayCommand cmd;
          cmd.kind = shell::BattleReplayCommandKind::castSpell;
          cmd.wizard = status->wizard;
          cmd.spellId = 72u; // Lightning
          cmd.target = scene::SceneIdentity{game::Family::creature, 1u, cNow.generations[1]};
          if (shell::applyReplayCommand(liveScene, cmd))
            rec.recordCommand(liveScene.tick(), cmd, 0u);
        }
      }
      liveScene.step();
      rec.onRecordedTickAdvanced(liveScene);
      const auto tk = liveScene.tick();
      gtHashes[tk] = shell::captureReplaySnapshotAndHash(liveScene).second;
      const auto &cAfter = liveScene.committed();
      if (cAfter.native.wizards && cAfter.native.wizards->quickBattleRuntimes.size() > 1u) {
        const auto &rt1 = cAfter.native.wizards->quickBattleRuntimes[1];
        if (deathTick == 0u && rt1.deaths >= 1u && rt1.respawnTimerTicks > 0u)
          deathTick = tk;
        if (deathTick != 0u && respawnTick == 0u && rt1.respawnTimerTicks == 0u &&
            cAfter.world.creatures[1].ai.health > 0u) {
          respawnTick = tk;
        }
      }
    }
    const auto endTick = liveScene.tick();
    require(deathTick > 0u && respawnTick > deathTick,
            "Arm5B: expected recorded Quick Battle wizard death (" + std::to_string(deathTick) +
                ") and respawn (" + std::to_string(respawnTick) + ") inside replay");
    ++totalRespawnsVerified;

    const fs::path tmpRep =
        fs::temp_directory_path() / ("mnm_qb_respawn_arm5_" + std::to_string(seed) + ".mnmrep");
    const auto saved = rec.saveRecordingTo(tmpRep, liveScene, game::ReplayOutcome::inProgress, true);
    require(saved.durable, "Arm5B: saveRecordingTo failed");

    shell::BattleReplayController pb;
    pb.loadPlaybackFile(tmpRep);
    fs::remove(tmpRep);
    auto restoreFn = [&](const game::Bytes &snapBytes) -> std::unique_ptr<scene::EncounterScene> {
      return std::make_unique<scene::EncounterScene>(install, game::decodeSnapshot(snapBytes));
    };

    const std::uint32_t midRespawn = (deathTick + respawnTick) / 2u;
    const std::vector<std::uint32_t> scrubTicks{
        endTick, deathTick, respawnTick, 0u, midRespawn, respawnTick - 1u, respawnTick,
        std::min(endTick, respawnTick + 10u), deathTick, endTick,
    };
    std::unique_ptr<scene::EncounterScene> pbScene;
    for (std::uint32_t target : scrubTicks) {
      auto rep = pb.seekToTick(target, pbScene.get(), restoreFn);
      if (rep)
        pbScene = std::move(rep);
      require(pbScene && pbScene->tick() == target && !pb.lastDesync().has_value(),
              "Arm5B: replay scrub failed or desynced at tick " + std::to_string(target));
      const auto h = shell::captureReplaySnapshotAndHash(*pbScene).second;
      require(gtHashes.at(target) == h,
              "Arm5B: scrubbed replay hash diverged across respawn at tick " +
                  std::to_string(target));
      ++replayScrubsAcrossRespawn;
    }
    require(pb.finalHashVerified(), "Arm5B: finalHashVerified false after respawn scrub");
  }

  // -------------------------------------------------------------------------
  // 5C. Real-Simulation Multi-Peer Lockstep Fuzzing (4-Peer FFA & 6-Peer 3v3)
  //     Every peer runs a full Quick Battle LiveSession coupled to Pe32LockstepHost/Client
  //     with real PRNG validation words, packet drops/resends, duplicates, mid-match
  //     peer disconnect, wizard deaths, 50-tick respawns, and exact bit-for-bit equality!
  // -------------------------------------------------------------------------
  unsigned lockstepPeersVerified = 0u;
  unsigned lockstepFramesTotal = 0u;
  unsigned lockstepResendsTotal = 0u;
  struct LockstepCase {
    std::string label;
    unsigned regionId;
    unsigned peers;
    bool teamMode;
    bool sp1;
  };
  const std::vector<LockstepCase> lockstepCases{
      {"4Peer_MP4_FFA_Respawn", 4u, 4u, false, false},
      {"6Peer_MP31_3v3_SP1_Respawn", 31u, 6u, true, true},
  };

  for (std::size_t li = 0u; li < lockstepCases.size(); ++li) {
    const auto &lc = lockstepCases[li];
    const std::string ctx = "Arm5C/" + lc.label;
    const unsigned matchSeed = unsigned((seed + 300u + li * 41u) & 0xffffu);
    const auto req = buildQbRequest(lc.regionId, lc.peers, lc.teamMode, 3u, lc.sp1, matchSeed);
    const auto prof = enc::decodeInputs(enc::loadRealmBattleInputs(install, req));

    game::Pe32LockstepHost host;
    game::Pe32NetworkConfig netCfg;
    netCfg.messageDelayFramesLan = 2;
    netCfg.messageResendDelayMs = 250;
    netCfg.validationMessages = true;

    std::vector<game::Pe32LockstepClient> clients;
    std::vector<cs::LiveSession> sims;
    clients.reserve(lc.peers);
    sims.reserve(lc.peers);

    for (unsigned pIdx = 0u; pIdx < lc.peers; ++pIdx) {
      const std::uint8_t slot = static_cast<std::uint8_t>(pIdx + 1u);
      require(host.registerPeer(slot, "PeerWiz" + std::to_string(slot)),
              ctx + ": registerPeer failed");
      clients.emplace_back(slot, game::Pe32LockstepTransport::IpxLan, netCfg);
      clients.back().primeInitialLookahead();
      sims.push_back(enc::createLive(prof, matchSeed));
    }

    // Lobby ready handshake -> start session.
    for (unsigned pIdx = 0u; pIdx < lc.peers; ++pIdx) {
      game::Pe32LockstepPacket ready;
      ready.opcode = static_cast<std::uint8_t>(game::Pe32LockstepOpcode::HostLobbyReady);
      ready.senderSlot = static_cast<std::uint8_t>(pIdx + 1u);
      std::vector<game::Pe32LockstepPacket> out;
      require(host.ingestClientPacket(ready, out), ctx + ": HostLobbyReady ignored");
      for (const auto &pkt : out) {
        for (auto &cl : clients)
          (void)cl.ingestHostPacket(pkt);
      }
    }
    require(host.sessionStarted(), ctx + ": lockstep host session failed to start");

    auto computeSimPrngWord = [](const cs::LiveSession &sim) -> std::uint32_t {
      const auto &c = sim.continuation();
      const std::uint32_t mainWord =
          c.native.random.words[c.native.random.left % 250u] ^ (c.native.random.left << 16);
      const std::uint32_t wizWord =
          c.native.wizards
              ? (c.native.wizards->random.words[c.native.wizards->random.left % 250u] ^
                 (c.native.wizards->random.left << 16))
              : 0u;
      return game::pe32PrngValidationWord(mainWord, wizWord);
    };

    std::set<std::uint8_t> activePeers;
    for (unsigned pIdx = 0u; pIdx < lc.peers; ++pIdx)
      activePeers.insert(static_cast<std::uint8_t>(pIdx + 1u));

    bool sawDeath = false;
    bool sawRespawn = false;
    constexpr std::uint32_t kLockstepSimFrames = 90u;

    for (std::uint32_t frame = 0u; frame < kLockstepSimFrames; ++frame) {
      // Mid-match disconnect of last peer at frame 55 (during active respawn cycle!).
      if (frame == 55u && activePeers.size() > 2u) {
        const std::uint8_t dropSlot = *activePeers.rbegin();
        game::Pe32LockstepPacket dc;
        dc.opcode = static_cast<std::uint8_t>(game::Pe32LockstepOpcode::HostClientDisconnect);
        dc.senderSlot = dropSlot;
        dc.targetFrame = frame + std::uint32_t(netCfg.messageDelayFramesLan);
        std::vector<game::Pe32LockstepPacket> dcOut;
        (void)host.ingestClientPacket(dc, dcOut);
        for (const auto &pkt : dcOut) {
          for (std::uint8_t ps : activePeers)
            (void)clients[ps - 1u].ingestHostPacket(pkt);
        }
        activePeers.erase(dropSlot);
      }

      std::vector<game::Pe32LockstepPacket> broadcasts;
      for (std::uint8_t ps : activePeers) {
        auto &cl = clients[ps - 1u];
        const std::uint32_t prngWord = computeSimPrngWord(sims[ps - 1u]);
        cl.recordLocalPrngWord(frame, prngWord);

        // Queue deterministic gameplay commands through the lockstep wire protocol:
        // - opcode 11 (custom deterministic lethal QB damage): triggers wizard deaths at frames 10 & 34
        // - opcode 5 (move): nudges living wizards to walk across terrain
        // - opcode 4 (cast): fires Lightning / Summon spells
        if (ps == 1u && (frame == 10u || frame == 34u)) {
          const int victimSlot = (frame == 10u) ? 1 : 2;
          const int killerOwner = (frame == 10u) ? 0 : 3;
          (void)cl.queueLocalEvent({11u, ps, 9999u, victimSlot, killerOwner, 0});
        } else if (rng.range(4u) == 0u) {
          const unsigned wizSlot = unsigned(ps - 1u);
          const auto &c = sims[ps - 1u].continuation();
          if (wizSlot < c.world.creatures.size() && c.world.creatures[wizSlot].ai.active &&
              c.world.creatures[wizSlot].ai.health > 0u) {
            const auto pos = c.world.creatures[wizSlot].ai.position;
            const int dx = int(rng.range(5u)) - 2;
            const int dy = int(rng.range(5u)) - 2;
            (void)cl.queueLocalEvent(
                {5u, ps, wizSlot, std::clamp(pos.x + dx, 1, std::max(1, c.world.dimensions.x - 2)),
                 std::clamp(pos.y + dy, 1, std::max(1, c.world.dimensions.y - 2)), pos.z});
          }
        }
        if (ps == 1u && frame == 20u) {
          (void)cl.queueLocalEvent(
              {static_cast<std::uint8_t>(game::Pe32LockstepOpcode::LockstepPause), ps, 0u, 0, 0,
               0});
        }
        if (ps == 1u && frame == 22u) {
          (void)cl.queueLocalEvent(
              {static_cast<std::uint8_t>(game::Pe32LockstepOpcode::LockstepResume), ps, 0u, 0, 0,
               0});
        }

        const auto pkt = cl.buildClientFramePacket(frame, prngWord);
        std::vector<std::uint8_t> wire;
        std::string err;
        require(game::encodeLockstepPacket(pkt, wire, &err),
                ctx + ": encodeLockstepPacket failed: " + err);
        game::Pe32LockstepPacket decoded;
        require(game::decodeLockstepPacket(wire, decoded, &err) && decoded == pkt,
                ctx + ": decodeLockstepPacket round-trip mismatch: " + err);

        std::vector<game::Pe32LockstepPacket> out;
        (void)host.ingestClientPacket(decoded, out);
        for (auto &b : out)
          broadcasts.push_back(std::move(b));
      }

      // Deliver host broadcasts with simulated packet drops + duplicate delivery!
      for (const auto &b : broadcasts) {
        for (std::uint8_t ps : activePeers) {
          // Drop packet for peer 2 around death/respawn frames (14, 48, 66) -> force resend!
          if (ps == 2u && (frame == 14u || frame == 48u || frame == 66u) &&
              b.opcode == static_cast<std::uint8_t>(game::Pe32LockstepOpcode::LockstepFrame)) {
            continue;
          }
          (void)clients[ps - 1u].ingestHostPacket(b);
          if (rng.range(5u) == 0u)
            (void)clients[ps - 1u].ingestHostPacket(b);
        }
      }

      // Execute lockstep frame on EVERY active peer's real Quick Battle simulation!
      game::Bytes referenceState;
      for (std::uint8_t ps : activePeers) {
        auto &cl = clients[ps - 1u];
        auto &sim = sims[ps - 1u];
        if (!cl.canAdvanceFrame(frame)) {
          const auto reqPkt = cl.pollResendRequest(frame, 300u);
          require(reqPkt.has_value(), ctx + ": stalled peer failed to emit resend request");
          std::vector<game::Pe32LockstepPacket> reply;
          require(host.ingestClientPacket(*reqPkt, reply) && !reply.empty(),
                  ctx + ": host failed resend for frame " + std::to_string(frame));
          for (const auto &rp : reply)
            (void)cl.ingestHostPacket(rp);
          ++lockstepResendsTotal;
        }
        require(cl.canAdvanceFrame(frame),
                ctx + ": peer " + std::to_string(ps) + " stalled at frame " + std::to_string(frame));

        const auto rep = cl.executeFrame(frame, [&](const game::Pe32LockstepEvent &ev) {
          if (ev.opcode == 11u) {
            applyWizardDamage(sim, prof, unsigned(ev.arg1), int(ev.arg0), ev.arg2);
          } else if (ev.opcode == 5u) {
            const auto &c = sim.continuation();
            const unsigned slot = ev.arg0;
            if (slot < c.world.creatures.size() && slot < c.generations.size() &&
                c.world.creatures[slot].ai.active && c.world.creatures[slot].ai.health > 0u) {
              game::CreatureIntent intent;
              intent.actor = {slot, c.generations[slot]};
              intent.kind = game::CreatureOrderKind::move;
              intent.position = {ev.arg1, ev.arg2, ev.arg3};
              (void)sim.command(intent);
            }
          }
        });
        require(rep.status == game::Pe32FrameExecuteStatus::Executed,
                ctx + ": executeFrame failed on peer " + std::to_string(ps) + " frame " +
                    std::to_string(frame) + ": " + rep.diagnostic);

        (void)sim.step();
        const auto &cAfter = sim.continuation();
        assertStrictGridInvariants(cAfter, ctx + "/p" + std::to_string(ps) + "_f" +
                                               std::to_string(frame));

        if (cAfter.native.wizards && cAfter.native.wizards->quickBattleRuntimes.size() > 1u) {
          const auto &rt1 = cAfter.native.wizards->quickBattleRuntimes[1];
          if (rt1.deaths >= 1u && rt1.respawnTimerTicks > 0u)
            sawDeath = true;
          if (sawDeath && rt1.respawnTimerTicks == 0u && cAfter.world.creatures[1].ai.active &&
              cAfter.world.creatures[1].ai.health > 0u) {
            sawRespawn = true;
          }
        }

        const auto encoded = cs::encode(cAfter);
        if (referenceState.empty()) {
          referenceState = encoded;
        } else {
          require(encoded == referenceState,
                  ctx + ": REAL-SIM BIT-FOR-BIT DESYNC on peer " + std::to_string(ps) +
                      " at frame " + std::to_string(frame));
        }
      }
      ++lockstepFramesTotal;
    }

    require(sawDeath && sawRespawn,
            ctx + ": expected >= 1 wizard death AND full 50-tick respawn across lockstep peers");
    ++totalRespawnsVerified;
    lockstepPeersVerified += lc.peers;
  }

  require(lockstepResendsTotal >= 4u,
          "Arm5C: expected >= 4 drop/resend recoveries across real-sim lockstep runs");

  // Negative control: 1-bit PRNG perturbation mid-respawn triggers immediate PrngDesync!
  {
    const auto req = buildQbRequest(4u, 2u, false, 3u, false, unsigned(seed & 0xffffu));
    const auto prof = enc::decodeInputs(enc::loadRealmBattleInputs(install, req));
    auto simA = enc::createLive(prof, unsigned(seed & 0xffffu));
    auto simB = enc::createLive(prof, unsigned(seed & 0xffffu));
    (void)simA.step();
    (void)simB.step();
    simB.mutate([](cs::Continuation &c) { c.native.random.words[c.native.random.left % 250u] ^= 1u; });
    const auto wordA = game::pe32PrngValidationWord(
        simA.continuation().native.random.words[simA.continuation().native.random.left % 250u], 0u);
    const auto wordB = game::pe32PrngValidationWord(
        simB.continuation().native.random.words[simB.continuation().native.random.left % 250u], 0u);
    require(wordA != wordB, "Arm5C neg-ctrl: perturbed PRNG produced identical validation word");
    game::Pe32NetworkConfig netCfg;
    netCfg.messageDelayFramesLan = 2;
    netCfg.validationMessages = true;
    game::Pe32LockstepClient cl(1u, game::Pe32LockstepTransport::IpxLan, netCfg);
    cl.primeInitialLookahead();
    cl.recordLocalPrngWord(0u, wordA);
    game::Pe32LockstepPacket pkt;
    pkt.opcode = static_cast<std::uint8_t>(game::Pe32LockstepOpcode::LockstepFrame);
    pkt.senderSlot = 0u;
    pkt.targetFrame = 2u;
    pkt.events.push_back(
        {static_cast<std::uint8_t>(game::Pe32LockstepOpcode::PrngValidation), 2u, wordB, 0, 0, 0});
    (void)cl.ingestHostPacket(pkt);
    const auto rep = cl.executeFrame(2u);
    require(rep.status == game::Pe32FrameExecuteStatus::PrngDesync && cl.desynced(),
            "Arm5C neg-ctrl: 1-bit PRNG perturbation was not caught as PrngDesync");
  }

  const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t0)
                             .count();
  std::cout << "[PASS] Arm5_QuickBattle_RespawnSaveReload_And_MultiPeerLockstep seed=" << seed
            << " coldReloads=" << reloadCheckpointsVerified
            << " replayScrubs=" << replayScrubsAcrossRespawn
            << " respawns=" << totalRespawnsVerified
            << " lockstepPeers=" << lockstepPeersVerified
            << " lockstepFrames=" << lockstepFramesTotal
            << " resends=" << lockstepResendsTotal << " ms=" << elapsedMs << "\n";
}

} // namespace

int main(int argc, char **argv) try {
  std::cout << std::unitbuf;
  std::cerr << std::unitbuf;
  QApplication app(argc, argv);

  if (argc < 2) {
    std::cerr << "Usage: native-quickbattle-replay-lockstep-fuzz-test INSTALL_ROOT "
                 "[--seed N] [--arm 1..5]\n";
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
  if (onlyArm == 0u || onlyArm == 5u)
    arm5QuickBattleRespawnSaveReloadAndLockstepFuzz(install, seed);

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
