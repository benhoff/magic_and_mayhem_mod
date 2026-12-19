#include "../apps/command-session/native_geometry.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/commander.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/native-encounter/species.hpp"
#include "../apps/native-encounter/spell_catalog.hpp"
#include "../game/persistence/snapshot.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace cs = mnm::command_session;
namespace enc = mnm::encounter;
namespace game = mnm::game;

void require(bool ok, const std::string &msg) {
  if (!ok)
    throw std::runtime_error(msg);
}

struct SplitMix32 {
  std::uint32_t state = 0x12345678u;
  explicit SplitMix32(std::uint32_t seed) : state(seed ? seed : 0x9e3779b9u) {}
  std::uint32_t next() {
    state += 0x9e3779b9u;
    std::uint32_t z = state;
    z = (z ^ (z >> 16)) * 0x85ebca6bu;
    z = (z ^ (z >> 13)) * 0xc2b2ae35u;
    return z ^ (z >> 16);
  }
  unsigned range(unsigned n) { return n == 0u ? 0u : (next() % n); }
};

const cs::Continuation &liveContinuationOf(const game::CreatureRuleSession &session,
                                           std::optional<cs::Continuation> &storage) {
  if (auto shared = cs::sharedContinuation(session)) {
    storage = *shared;
    return *storage;
  }
  storage = cs::decode(session.world().state().systems);
  return *storage;
}

std::string fullStateDigest(const cs::Continuation &c) {
  std::ostringstream oss;
  oss << "tick=" << c.native.tick << "|seed=" << c.seed
      << "|dims=" << c.world.dimensions.x << "x" << c.world.dimensions.y << "x"
      << c.world.dimensions.z;

  if (c.native.wizards) {
    const auto &w = *c.native.wizards;
    oss << "|w:casts=" << w.casts << "|imp=" << w.impacts
        << "|int=" << w.interruptions << "|ter=" << w.terrainEdits
        << "|sub=" << w.subversions << "|tp=" << w.teleports
        << "|dis=" << w.dispels << "|ref=" << w.economy.manaRefundedFixed
        << "|ic=" << w.strategic.itemsCollected;
    for (std::size_t i = 0; i < w.admission.resource.size(); ++i)
      oss << "|r" << i << "=" << w.admission.resource[i];
    for (std::size_t i = 0; i < w.controllers.size(); ++i) {
      const auto &ctrl = w.controllers[i];
      oss << "|ctrl" << i << ":a=" << ctrl.actor << ",cur=" << ctrl.cursor
          << ",nt=" << ctrl.nextThink;
      if (ctrl.pendingCast) {
        oss << ",pc=" << ctrl.pendingCast->spell << ":" << ctrl.pendingCast->remainingTicks
            << ":" << ctrl.pendingCast->target;
      }
    }
    for (std::size_t i = 0; i < w.effects.size(); ++i) {
      const auto &e = w.effects[i];
      if (!e.active)
        continue;
      oss << "|ef" << i << ":g=" << e.generation << ",sp=" << e.spell
          << ",seq=" << e.animationSequence;
      if (e.extended) {
        oss << ",k=" << unsigned(e.extended->kind)
            << ",rem=" << e.extended->remainingTicks
            << ",app=" << e.extended->appliedCount
            << ",res=" << (e.extended->resolved ? 1 : 0);
      }
    }
  }

  for (std::size_t i = 0; i < c.world.creatures.size(); ++i) {
    const auto &a = c.world.creatures[i];
    const auto gen = i < c.generations.size() ? c.generations[i] : 0u;
    oss << "|u" << i << ":g=" << gen << ",act=" << (a.ai.active ? 1 : 0)
        << ",own=" << a.ai.owner << ",ty=" << a.ai.type << ",hp=" << a.ai.health
        << ",p=" << a.ai.position.x << "," << a.ai.position.y << "," << a.ai.position.z
        << ",f=" << a.finePosition.x << "," << a.finePosition.y << "," << a.finePosition.z
        << ",t=" << a.ai.target << ",b=" << a.ai.behavior << ",m=" << (a.ai.motion ? 1 : 0)
        << ",sv=" << a.specialVision << ",p8=" << a.protection8c9
        << ",inv=" << a.inventoryCount;
    if (i < c.maintenance.size()) {
      const auto &mt = c.maintenance[i];
      oss << ",mt=" << mt.lifespan << "/" << mt.status778 << "/" << mt.status77c << "/"
          << mt.status780 << "/" << mt.status78c << "/" << mt.status81d << "/" << mt.status821
          << "/" << mt.status8c5 << "/" << mt.status8cd << "/" << mt.status8d5;
    }
  }

  for (std::size_t i = 0; i < c.native.projectiles.size(); ++i) {
    const auto &pr = c.native.projectiles[i];
    if (!pr.active)
      continue;
    oss << "|pr" << i << ":sp=" << pr.spell << ",o=" << pr.owner
        << ",rem=" << pr.remaining << ",p=" << pr.placement.position[0] << ","
        << pr.placement.position[1] << "," << pr.placement.position[2];
  }

  for (const auto &wo : c.native.worldObjects) {
    oss << "|wo" << wo.id << ":" << (wo.active ? 1 : 0) << "," << wo.objectType << ","
        << wo.health;
  }

  std::uint64_t cellHash = 14695981039346656037ULL;
  for (const auto &cell : c.native.cells) {
    cellHash ^= std::uint64_t(cell.kind) ^ (std::uint64_t(cell.flags) << 16);
    cellHash *= 1099511628211ULL;
  }
  oss << "|ch=" << cellHash;
  return oss.str();
}

std::string firstDiffContext(const std::string &a, const std::string &b) {
  const std::size_t n = std::min(a.size(), b.size());
  std::size_t pos = 0;
  while (pos < n && a[pos] == b[pos])
    ++pos;
  const std::size_t start = pos > 40 ? pos - 40 : 0;
  return "at offset " + std::to_string(pos) + "\n  CTRL: " + a.substr(start, 140) +
         "\n  FUZZ: " + b.substr(start, 140);
}

game::CreatureRuleSession coldReloadSession(const game::CreatureRuleSession &src,
                                            const enc::Profile &profile) {
  const game::Bytes encoded = game::encodeSnapshot(src.world().state());
  game::State decoded = game::decodeSnapshot(encoded);
  game::World world(0);
  world.restore(std::move(decoded));
  return game::CreatureRuleSession(std::move(world), enc::runtime(profile));
}

// Deterministic chaotic action generator applied identically to both control and fuzz sessions.
void injectChaoticCommands(game::CreatureRuleSession &control,
                           game::CreatureRuleSession &fuzz,
                           const enc::Profile &profile,
                           SplitMix32 &rng,
                           unsigned tick) {
  std::optional<cs::Continuation> cStorage;
  const auto &c = liveContinuationOf(control, cStorage);
  if (c.world.creatures.empty())
    return;
  const auto &wiz = c.world.creatures[0];
  if (!wiz.ai.active || wiz.ai.health == 0)
    return;

  const game::Handle wizHandle{0u, c.generations.at(0)};
  std::vector<game::Handle> friendlies;
  std::vector<game::Handle> hostiles;
  for (unsigned i = 1u; i < c.world.creatures.size(); ++i) {
    const auto &a = c.world.creatures[i];
    if (!a.ai.active || a.ai.health == 0)
      continue;
    if (a.ai.owner == 0)
      friendlies.push_back({i, c.generations.at(i)});
    else
      hostiles.push_back({i, c.generations.at(i)});
  }

  auto issueBoth = [&](const game::CreatureIntent &intent) {
    try {
      control.command(intent);
      fuzz.command(intent);
    } catch (const std::exception &) {
      // Expected if a chaotic target became invalid or spell was rejected.
    }
  };

  // Every 6 ticks, pick a chaotic action stressing spells, terrain edits, subversions,
  // teleports, unsummons, group moves, and attacks.
  const unsigned action = rng.range(8u);
  if (action <= 4u) {
    // High-chaos spell pool: Summons + Bury + Subversion + Teleport + Unsummon +
    // Disenchant + Raise Dead + Illusion + AoE + Projectiles + Creature Explode
    static constexpr std::array<unsigned, 20> kChaosSpells = {{
        1u, 4u, 6u, 8u, 11u, 18u, 23u, 34u, 38u, 43u,
        52u, 54u, 55u, 58u, 60u, 71u, 75u, 86u, 87u, 90u,
    }};
    const unsigned spell = kChaosSpells[rng.range(unsigned(kChaosSpells.size()))];
    game::CreatureIntent intent{wizHandle, game::CreatureOrderKind::cast, {}, {}};
    intent.spell = spell;
    if (cs::isSummonSpell(spell)) {
      issueBoth(intent);
    } else if (cs::spellTargetsActor(spell)) {
      const auto cat = cs::classifyWizardSpell(spell);
      if ((cat == cs::NativeSpellCategory::allyBuff ||
           cat == cs::NativeSpellCategory::sacrifice || spell == 86u) &&
          !friendlies.empty()) {
        intent.target = friendlies[rng.range(unsigned(friendlies.size()))];
        issueBoth(intent);
      } else if (!hostiles.empty()) {
        intent.target = hostiles[rng.range(unsigned(hostiles.size()))];
        issueBoth(intent);
      }
    } else {
      // Ground-targeted spell (Bury 38, Teleport 55, Meteor 34, Fire 58, Tornado 75, Disenchant 43, Raise Dead 52)
      const auto dims = c.world.dimensions;
      const int tx = std::clamp(wiz.ai.position.x + int(rng.range(9u)) - 4, 2,
                                std::max(2, dims.x - 3));
      const int ty = std::clamp(wiz.ai.position.y + int(rng.range(9u)) - 4, 2,
                                std::max(2, dims.y - 3));
      intent.position = {tx, ty, wiz.ai.position.z};
      issueBoth(intent);
    }
  } else if (action == 5u && !friendlies.empty() && !hostiles.empty()) {
    const auto target = hostiles[rng.range(unsigned(hostiles.size()))];
    (void)enc::targetGroup(control, friendlies, target, false, false);
    (void)enc::targetGroup(fuzz, friendlies, target, false, false);
  } else if (action == 6u && !friendlies.empty()) {
    const auto dims = c.world.dimensions;
    const game::Point dest{
        std::clamp(wiz.ai.position.x + int(rng.range(11u)) - 5, 2, std::max(2, dims.x - 3)),
        std::clamp(wiz.ai.position.y + int(rng.range(11u)) - 5, 2, std::max(2, dims.y - 3)),
        wiz.ai.position.z};
    (void)enc::moveGroup(control, profile.native, friendlies, dest, enc::Formation::line, false,
                         false);
    (void)enc::moveGroup(fuzz, profile.native, friendlies, dest, enc::Formation::line, false,
                         false);
  } else if (action == 7u && !friendlies.empty() && (tick % 18u == 0u)) {
    const auto unit = friendlies[rng.range(unsigned(friendlies.size()))];
    game::CreatureIntent clearIntent{unit, game::CreatureOrderKind::clear, {}, {}};
    issueBoth(clearIntent);
  }
}

void spawnChaosObjects(game::CreatureRuleSession &control,
                       game::CreatureRuleSession &fuzz,
                       const enc::Profile &profile) {
  std::optional<cs::Continuation> cStorage;
  const auto &c = liveContinuationOf(control, cStorage);
  const auto wizPos = c.world.creatures.at(0).ai.position;
  const auto dims = c.world.dimensions;

  struct ObjSeed {
    int dx, dy;
    unsigned type;
    cs::NativeWorldObjectKind kind;
    unsigned hp;
  };
  const std::array<ObjSeed, 6> seeds = {{
      {1, 0, 19u, cs::NativeWorldObjectKind::manaArtifact, 0u},
      {2, 0, 15u, cs::NativeWorldObjectKind::manaArtifact, 0u},  // Glasses of Vision
      {0, 2, 7u, cs::NativeWorldObjectKind::manaArtifact, 0u},   // Gauntlet of Might
      {-2, 0, 53u, cs::NativeWorldObjectKind::manaArtifact, 0u}, // Scroll #1
      {2, 2, 50u, cs::NativeWorldObjectKind::destructible, 40u}, // Destructible object
      {-2, 2, 24u, cs::NativeWorldObjectKind::manaArtifact, 0u}, // Salamander Skin
  }};
  for (const auto &s : seeds) {
    cs::NativeWorldObject obj{};
    obj.active = true;
    obj.objectType = s.type;
    obj.category = s.kind;
    obj.position = {std::clamp(wizPos.x + s.dx, 1, std::max(1, dims.x - 2)),
                    std::clamp(wizPos.y + s.dy, 1, std::max(1, dims.y - 2)), wizPos.z};
    obj.magnitude = 30u;
    obj.health = s.hp;
    obj.maximumHealth = s.hp;
    (void)enc::addWorldObject(control, profile, obj);
    (void)enc::addWorldObject(fuzz, profile, obj);
  }
}

void runBattleSoakArm(const std::string &armName,
                      const std::filesystem::path &installRoot,
                      const enc::RealmBattleRequest &req,
                      unsigned seed,
                      unsigned totalTicks,
                      unsigned reloadEveryTicks) {
  const auto t0 = std::chrono::steady_clock::now();
  const auto bytes = enc::loadRealmBattleInputs(installRoot, req);
  const auto profile = enc::decodeInputs(bytes);

  auto control = enc::create(profile, seed);
  auto fuzz = enc::create(profile, seed);
  spawnChaosObjects(control, fuzz, profile);

  SplitMix32 rng(seed * 2654435761u + 17u);
  double maxTickMs = 0.0;
  unsigned reloads = 0u;

  for (unsigned t = 1u; t <= totalTicks; ++t) {
    if (t % 6u == 0u)
      injectChaoticCommands(control, fuzz, profile, rng, t);

    const auto tickStart = std::chrono::steady_clock::now();
    control.step();
    fuzz.step();
    const double tickMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tickStart)
            .count();
    maxTickMs = std::max(maxTickMs, tickMs);
    require(tickMs < 2000.0,
            armName + ": tick " + std::to_string(t) + " exceeded livelock threshold (" +
                std::to_string(tickMs) + " ms)");

    if (t % reloadEveryTicks == 0u) {
      std::optional<cs::Continuation> csCtrl, csFuzz;
      const std::string dCtrl = fullStateDigest(liveContinuationOf(control, csCtrl));
      const std::string dFuzz = fullStateDigest(liveContinuationOf(fuzz, csFuzz));
      require(dCtrl == dFuzz, armName + " pre-reload mismatch at tick " + std::to_string(t) + " " +
                                  firstDiffContext(dCtrl, dFuzz));

      fuzz = coldReloadSession(fuzz, profile);
      ++reloads;

      std::optional<cs::Continuation> csReloaded;
      const std::string dReloaded = fullStateDigest(liveContinuationOf(fuzz, csReloaded));
      require(dCtrl == dReloaded, armName + " post-reload mismatch at tick " + std::to_string(t) +
                                      " " + firstDiffContext(dCtrl, dReloaded));
    }
  }

  std::optional<cs::Continuation> csFinalCtrl, csFinalFuzz;
  const auto &finalCtrl = liveContinuationOf(control, csFinalCtrl);
  const auto &finalFuzz = liveContinuationOf(fuzz, csFinalFuzz);
  const std::string dCtrl = fullStateDigest(finalCtrl);
  const std::string dFuzz = fullStateDigest(finalFuzz);
  require(dCtrl == dFuzz, armName + " final mismatch: " + firstDiffContext(dCtrl, dFuzz));

  const double wallMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::cout << "[SOAK PASS] " << armName << " ticks=" << totalTicks << " reloads=" << reloads
            << " casts=" << (finalCtrl.native.wizards ? finalCtrl.native.wizards->casts : 0u)
            << " terrainEdits="
            << (finalCtrl.native.wizards ? finalCtrl.native.wizards->terrainEdits : 0u)
            << " maxTickMs=" << std::fixed << std::setprecision(1) << maxTickMs
            << " wallMs=" << std::setprecision(0) << wallMs << "\n";
}

std::string missionDigest(const enc::CampaignMissionSession &m) {
  std::ostringstream oss;
  oss << "mTick=" << m.runner().elapsedTicks() << "|out=" << unsigned(m.outcome())
      << "|xp=" << m.totalExperience() << "|exit=" << (m.playerExitedViaPortal() ? 1 : 0)
      << "|doors=" << m.doors().doors().size() << "|portals=" << m.portals().size()
      << "|items=" << m.gainedItems().size() << "|sim=" << fullStateDigest(m.continuation());
  for (const auto &d : m.doors().doors())
    oss << "|d" << d.id << ":" << unsigned(d.state) << "," << unsigned(d.lockMode);
  return oss.str();
}

void runMissionSoakArm(const std::filesystem::path &installRoot,
                       unsigned totalTicks,
                       unsigned reloadEveryTicks) {
  const auto t0 = std::chrono::steady_clock::now();
  enc::InstalledMissionLoadOptions opts;
  opts.realm = "Celtic";
  opts.regionId = 2; // Active rival wizard + campaign script events
  opts.difficulty = 1;
  opts.seed = 29u;
  opts.regionSeed = 29u;
  opts.autoCompleteDialogue = true;
  opts.startEnemyWizardDormant = false;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.poolCapacity = 32u;
  opts.defaultCastWindup = 3u;
  opts.extraSpells = {34u, 38u, 43u, 52u, 54u, 55u, 58u, 60u, 71u, 75u, 86u, 87u, 90u};

  const auto loaded = enc::loadInstalledCampaignMission(installRoot, opts);
  auto control = loaded.start(opts.seed);
  auto fuzz = loaded.start(opts.seed);

  // Add a locked door + key + destructible into both missions to stress MNMMIS01 + MNMDR01
  const auto wizPos = control.continuation().world.creatures.at(0).ai.position;
  game::DoorInstance doorSpec{};
  doorSpec.doorTypeId = 0u;
  doorSpec.name = "SoakKeyDoor";
  doorSpec.minCorner = {wizPos.x + 1, wizPos.y, wizPos.z};
  doorSpec.maxCorner = {wizPos.x + 1, wizPos.y, wizPos.z};
  doorSpec.tileHeight = 3;
  doorSpec.state = game::DoorState::closed;
  doorSpec.lockMode = game::DoorLockMode::keyObject;
  doorSpec.requiredObjectNum = 51;
  (void)control.addDoor(doorSpec);
  (void)fuzz.addDoor(doorSpec);

  cs::NativeWorldObject keyObj{};
  keyObj.active = true;
  keyObj.objectType = 51u;
  keyObj.category = cs::NativeWorldObjectKind::manaArtifact;
  keyObj.position = wizPos;
  (void)control.addWorldObject(keyObj);
  (void)fuzz.addWorldObject(keyObj);

  unsigned reloads = 0u;
  for (unsigned t = 1u; t <= totalTicks; ++t) {
    if (const auto dlg = control.pendingDialogue())
      control.acknowledgeDialogue(dlg->eventId);
    if (const auto dlg = fuzz.pendingDialogue())
      fuzz.acknowledgeDialogue(dlg->eventId);

    (void)control.step();
    (void)fuzz.step();

    if (t % reloadEveryTicks == 0u) {
      const std::string dCtrl = missionDigest(control);
      const std::string dFuzz = missionDigest(fuzz);
      require(dCtrl == dFuzz, "MissionSoak pre-reload mismatch at tick " + std::to_string(t) +
                                  " " + firstDiffContext(dCtrl, dFuzz));

      const game::Bytes cpBytes = fuzz.exportCheckpointBytes();
      fuzz = loaded.resume(cpBytes);
      ++reloads;

      const std::string dReloaded = missionDigest(fuzz);
      require(dCtrl == dReloaded, "MissionSoak post-reload mismatch at tick " + std::to_string(t) +
                                      " " + firstDiffContext(dCtrl, dReloaded));
    }
  }

  const std::string dCtrl = missionDigest(control);
  const std::string dFuzz = missionDigest(fuzz);
  require(dCtrl == dFuzz, "MissionSoak final mismatch: " + firstDiffContext(dCtrl, dFuzz));

  const double wallMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::cout << "[SOAK PASS] CampaignMission_CelticR2 ticks=" << totalTicks << " reloads=" << reloads
            << " wallMs=" << std::fixed << std::setprecision(0) << wallMs << "\n";
}

} // namespace

int main(int argc, char **argv) try {
  if (argc < 2) {
    std::cerr << "Usage: native-chaos-soak-fuzz-test <install-root> [--ticks N]\n";
    return 2;
  }
  const std::filesystem::path installRoot(argv[1]);
  unsigned baseTicks = 125u;
  for (int i = 2; i < argc; ++i) {
    if (std::string(argv[i]) == "--ticks" && i + 1 < argc)
      baseTicks = static_cast<unsigned>(std::stoul(argv[++i]));
  }

  std::vector<unsigned> allExtendedSpells;
  for (unsigned sid = 1u; sid <= 92u; ++sid) {
    if (cs::classifyWizardSpell(sid) != cs::NativeSpellCategory::none)
      allExtendedSpells.push_back(sid);
  }

  // Arm A: 4-Wizard Multiplayer 80x80 FFA (all 23 species + full spellbook + windup=3)
  {
    enc::RealmBattleRequest req;
    req.realm = "Multiplayer";
    req.regionId = 1u;
    req.regionSeed = 17u;
    req.summonRoster = enc::allCreatureSpecies();
    req.poolCapacity = 32u;
    req.startingMana = 800u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.defaultCastWindup = 3u;
    req.extraSpells = allExtendedSpells;
    req.wizards = {
        {"Wizards/_start.wzd", 0u, true, false},
        {"Wizards/Celtic11.wzd", 1u, false, false},
        {"Wizards/Greek11.wzd", 2u, false, false},
        {"Wizards/Medieval11.wzd", 3u, false, false},
    };
    runBattleSoakArm("4Wiz_FFA_All23Species_80x80", installRoot, req, 101u, baseTicks, 25u);
  }

  // Arm B: 8-Wizard FFA on CPsec01 (max wizard count + full spellbook + rolling reload)
  {
    enc::RealmBattleRequest req;
    req.realm = "Celtic/Plains";
    req.section = "CPsec01";
    req.summonRoster = enc::allCreatureSpecies();
    req.poolCapacity = 32u;
    req.startingMana = 800u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.defaultCastWindup = 2u;
    req.extraSpells = allExtendedSpells;
    req.wizards = {
        {"Wizards/_start.wzd", 0u, true, false},
        {"Wizards/Celtic11.wzd", 1u, false, false},
        {"Wizards/Greek11.wzd", 2u, false, false},
        {"Wizards/Medieval11.wzd", 3u, false, false},
        {"Wizards/Celtic21.wzd", 4u, false, false},
        {"Wizards/Greek21.wzd", 5u, false, false},
        {"Wizards/Medieval21.wzd", 6u, false, false},
        {"Wizards/Celtic31.wzd", 7u, false, false},
    };
    runBattleSoakArm("8Wiz_FFA_All23Species_CPsec01", installRoot, req, 202u, baseTicks, 25u);
  }

  // Arm C: Mid-Cast / Mid-Projectile Target-Death & Dangling-Handle Chaos (windup=4, high mana)
  {
    enc::RealmBattleRequest req;
    req.realm = "Celtic/Plains";
    req.section = "CPsec01";
    req.summonRoster = enc::allCreatureSpecies();
    req.initialGuards = {{1u, 0}, {5u, 0}, {11u, 1}, {21u, 1}};
    req.poolCapacity = 24u;
    req.startingMana = 2000u;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.defaultCastWindup = 4u;
    req.extraSpells = allExtendedSpells;
    runBattleSoakArm("MidCast_MidProj_TargetDeath_Stress", installRoot, req, 303u, 100u, 25u);
  }

  // Arm D: Scripted Campaign Mission Chaos Soak + Rolling MNMMIS01 Checkpoint Reload
  runMissionSoakArm(installRoot, 100u, 25u);

  std::cout << "native-chaos-soak-fuzz-test: ALL ARMS PASSED\n";
  return 0;
} catch (const std::exception &ex) {
  std::cerr << "native-chaos-soak-fuzz-test FAILED: " << ex.what() << "\n";
  return 1;
}
