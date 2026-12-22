#include "../../game/simulation/pe32_los_projectile.hpp"
#include "campaign_mission.hpp"
#include "spell_catalog.hpp"
#include "region_stitch.hpp"
#include "../../assets/evt.hpp"
#include "../../assets/region_recipe.hpp"
#include "../../assets/ui_config_catalog.hpp"
#include "../../game/persistence/snapshot.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include "../../reconstruction/rendering/effect_placement.hpp"
#include "../../reconstruction/rendering/effect_trajectory_initializer.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include "../command-session/native_regional_graph.hpp"
#include "species.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace mnm::encounter {
namespace {

void need(bool cond, const char *why) {
  if (!cond)
    throw std::invalid_argument(why);
}

std::string asciiLower(std::string_view sv) {
  std::string out(sv);
  for (char &c : out) {
    if (c >= 'A' && c <= 'Z')
      c = char(c - 'A' + 'a');
  }
  return out;
}

std::string trim(std::string_view sv) {
  std::size_t a = 0;
  while (a < sv.size() && (sv[a] == ' ' || sv[a] == '\t' || sv[a] == '\r' || sv[a] == '\n'))
    ++a;
  std::size_t b = sv.size();
  while (b > a && (sv[b - 1] == ' ' || sv[b - 1] == '\t' || sv[b - 1] == '\r' || sv[b - 1] == '\n'))
    --b;
  return std::string(sv.substr(a, b - a));
}

bool eqIgnoreCase(std::string_view a, std::string_view b) {
  return asciiLower(trim(a)) == asciiLower(trim(b));
}

game::Bytes readFileCaseInsensitive(const std::filesystem::path &requested) {
  auto path = requested;
  if (!std::filesystem::exists(path)) {
    const auto parent = path.parent_path();
    need(std::filesystem::exists(parent), "campaign mission asset directory missing");
    const std::string target = asciiLower(path.filename().string());
    unsigned matches = 0;
    for (const auto &entry : std::filesystem::directory_iterator(parent)) {
      if (asciiLower(entry.path().filename().string()) == target) {
        path = entry.path();
        ++matches;
      }
    }
    need(matches == 1, "campaign mission asset not found");
  }
  const auto len = std::filesystem::file_size(path);
  need(len <= 16u * 1024u * 1024u, "campaign mission asset exceeds limit");
  std::ifstream in(path, std::ios::binary);
  need(bool(in), "failed to open campaign mission asset");
  game::Bytes bytes(len);
  in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(len));
  need(bool(in), "failed to read campaign mission asset");
  return bytes;
}

std::string normalizePathSlashes(std::string path) {
  for (char &c : path) {
    if (c == '\\')
      c = '/';
  }
  return path;
}

bool isLiving(const cs::model::AutonomousCreature &a) {
  return a.ai.active && a.ai.health > 0;
}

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

void syncMixedSummonSource(cs::Continuation &c, unsigned slot) {
  if (!c.native.mixedSummonSources || !c.native.wizards ||
      slot >= c.world.creatures.size())
    return;
  auto &sources = *c.native.mixedSummonSources;
  auto &ws = *c.native.wizards;
  for (auto it = sources.begin(); it != sources.end();) {
    if (it->actor == slot) {
      if (it->activeSerial)
        ++ws.retirements;
      it = sources.erase(it);
    } else {
      ++it;
    }
  }
  if (ws.mixed) {
    auto &pending = ws.mixed->pendingRoots;
    pending.erase(std::remove(pending.begin(), pending.end(), slot), pending.end());
    if (ws.mixed->driver.current && *ws.mixed->driver.current == slot) {
      ws.mixed->driver.current.reset();
      ws.mixed->driver.phase = 0;
    }
  }
  if (c.native.ownerSources)
    return;
  const auto &creature = c.world.creatures[slot];
  const auto &a = creature.ai;
  const bool used = slot < ws.usedSummonSlots.size() && ws.usedSummonSlots[slot] != 0;
  const bool plannerEligible =
      (a.type == 0 && a.kind == 0) ||
      (cs::isOrdinaryCombatType(a.type) && a.kind == 1);
  if (!used || !a.active || a.health == 0 || a.owner < 0 || a.owner >= 8 ||
      c.world.human[static_cast<std::size_t>(a.owner)] || !plannerEligible)
    return;
  if (ws.mixed && c.native.ownerPlanner) {
    const auto &primary = *c.native.ownerPlanner;
    if (primary.actor == slot ||
        std::find(primary.members.begin(), primary.members.end(), slot) !=
            primary.members.end())
      return;
  }
  const auto at = std::lower_bound(
      sources.begin(), sources.end(), slot,
      [](const auto &s, unsigned id) { return s.actor < id; });
  sources.insert(at, cs::makeNativeOwnerSingleton(static_cast<unsigned>(a.owner),
                                                  slot, c.seed + slot));
}

// Binary codec for MNMMIS01 CampaignMissionCheckpoint.
constexpr std::array<std::uint8_t, 8> kMissionMagic{{'M', 'N', 'M', 'M', 'I', 'S', '0', '1'}};
constexpr std::uint32_t kMissionVersion = 2;
constexpr std::size_t kMaxMissionBytes = 32u * 1024u * 1024u;
constexpr std::uint32_t kMaxString = 8192;
constexpr std::uint32_t kMaxList = 4096;

struct MisWriter {
  game::Bytes out;
  void u8(std::uint8_t v) {
    need(out.size() < kMaxMissionBytes, "mission checkpoint byte limit");
    out.push_back(v);
  }
  void u32(std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i)
      u8(static_cast<std::uint8_t>((v >> (8 * i)) & 0xffu));
  }
  void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
  void u64(std::uint64_t v) {
    for (unsigned i = 0; i < 8; ++i)
      u8(static_cast<std::uint8_t>((v >> (8 * i)) & 0xffu));
  }
  void i64(std::int64_t v) { u64(static_cast<std::uint64_t>(v)); }
  void blob(const game::Bytes &b) {
    u32(static_cast<std::uint32_t>(b.size()));
    need(b.size() <= kMaxMissionBytes - out.size(), "mission checkpoint byte limit");
    out.insert(out.end(), b.begin(), b.end());
  }
  void str(const std::string &s) {
    need(s.size() <= kMaxString, "mission checkpoint string limit");
    u32(static_cast<std::uint32_t>(s.size()));
    need(s.size() <= kMaxMissionBytes - out.size(), "mission checkpoint byte limit");
    out.insert(out.end(), s.begin(), s.end());
  }
};

struct MisReader {
  const game::Bytes &in;
  std::size_t pos = 0;
  void require(std::size_t n) const { need(n <= in.size() - pos, "truncated mission checkpoint"); }
  std::uint8_t u8() { require(1); return in[pos++]; }
  bool flag() { const auto v = u8(); need(v <= 1, "invalid mission checkpoint flag"); return v != 0; }
  std::uint32_t u32() {
    require(4);
    std::uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i)
      v |= std::uint32_t(in[pos++]) << (8 * i);
    return v;
  }
  std::int32_t i32() {
    const auto raw = u32();
    return raw <= 0x7fffffffu ? static_cast<std::int32_t>(raw)
                              : static_cast<std::int32_t>(static_cast<std::int64_t>(raw) - 0x100000000LL);
  }
  std::uint64_t u64() {
    require(8);
    std::uint64_t v = 0;
    for (unsigned i = 0; i < 8; ++i)
      v |= std::uint64_t(in[pos++]) << (8 * i);
    return v;
  }
  std::int64_t i64() { return static_cast<std::int64_t>(u64()); }
  game::Bytes blob() {
    const auto n = u32();
    require(n);
    game::Bytes b(in.begin() + static_cast<std::ptrdiff_t>(pos),
                  in.begin() + static_cast<std::ptrdiff_t>(pos + n));
    pos += n;
    return b;
  }
  std::string str() {
    const auto n = u32();
    need(n <= kMaxString, "mission checkpoint string limit");
    require(n);
    std::string s(in.begin() + static_cast<std::ptrdiff_t>(pos),
                  in.begin() + static_cast<std::ptrdiff_t>(pos + n));
    pos += n;
    return s;
  }
};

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

game::Bytes encodeMissionCheckpoint(const CampaignMissionCheckpoint &cp) {
  MisWriter w;
  for (auto b : kMissionMagic) w.u8(b);
  w.u32(kMissionVersion);

  game::Limits worldLimits;
  worldLimits.bytes = 16u * 1024u * 1024u;
  w.blob(game::encodeSnapshot(cp.simulationState, worldLimits));
  w.blob(cp.runnerSnapshot);

  w.str(cp.config.playerName);
  w.str(cp.config.playerArmy);
  w.str(cp.config.rivalName);
  w.str(cp.config.rivalArmy);
  w.u8(cp.config.startEnemyWizardDormant ? 1 : 0);
  w.u8(cp.config.pauseSimulationOnDialogue ? 1 : 0);
  w.i32(cp.config.coordTransform.scriptWidth);
  w.i32(cp.config.coordTransform.scriptHeight);
  w.i32(cp.config.coordTransform.arenaWidth);
  w.i32(cp.config.coordTransform.arenaHeight);
  w.u32(static_cast<std::uint32_t>(cp.config.completedRegions.size()));
  for (auto r : cp.config.completedRegions) w.i32(r);

  need(cp.actors.size() <= kMaxList, "mission actors exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.actors.size()));
  for (const auto &a : cp.actors) {
    w.str(a.name);
    w.str(a.army);
    w.u32(a.slot);
    w.u32(a.generation);
    w.i32(a.owner);
    w.i32(a.speciesId);
    w.u8(a.isWizard ? 1 : 0);
    w.u8(a.keyCharacter ? 1 : 0);
    w.u8(a.guard ? 1 : 0);
    w.u8(a.exited ? 1 : 0);
    w.u8(a.discovered ? 1 : 0);
    w.u32(static_cast<std::uint32_t>(a.artefacts.size()));
    for (auto art : a.artefacts) w.i32(art);
    w.i32(a.lastScriptPosition.x);
    w.i32(a.lastScriptPosition.y);
    w.i32(a.lastScriptPosition.z);
    w.i32(a.lastArenaPosition.x);
    w.i32(a.lastArenaPosition.y);
    w.i32(a.lastArenaPosition.z);
  }

  need(cp.armyOwners.size() <= 64, "mission armyOwners exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.armyOwners.size()));
  for (const auto &[army, owner] : cp.armyOwners) {
    w.str(army);
    w.i32(owner);
  }

  need(cp.portals.size() <= kMaxList, "mission portals exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.portals.size()));
  for (const auto &p : cp.portals) {
    w.u32(p.eventId);
    w.str(p.locationName);
    w.i32(p.scriptPosition.x);
    w.i32(p.scriptPosition.y);
    w.i32(p.scriptPosition.z);
    w.i32(p.arenaPosition.x);
    w.i32(p.arenaPosition.y);
    w.i32(p.arenaPosition.z);
    w.u8(p.countdown.has_value() ? 1 : 0);
    if (p.countdown) w.i32(*p.countdown);
    w.u8(p.open ? 1 : 0);
  }

  need(cp.dialogues.size() <= kMaxList, "mission dialogues exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.dialogues.size()));
  for (const auto &d : cp.dialogues) {
    w.u32(d.eventId);
    w.u64(d.tick);
    w.str(d.action.speakingCharacter);
    w.str(d.action.speakerName);
    w.str(d.action.speech);
    w.str(d.action.portrait);
    w.u8(d.acknowledged ? 1 : 0);
  }

  w.u32(static_cast<std::uint32_t>(cp.gainedItems.size()));
  for (auto item : cp.gainedItems) w.i32(item);
  w.u32(static_cast<std::uint32_t>(cp.awardedIngredients.size()));
  for (auto ing : cp.awardedIngredients) w.u32(ing);
  w.i64(cp.totalExperience);
  w.u32(static_cast<std::uint32_t>(cp.outcome));

  w.u32(cp.stats.deploymentsExecuted);
  w.u32(cp.stats.trapsExecuted);
  w.u32(cp.stats.terrainEditsExecuted);
  w.u32(cp.stats.commandsIssued);
  w.u32(cp.stats.diplomacyUpdates);
  w.u32(cp.stats.experienceAwards);
  w.u32(cp.stats.portalsOpened);
  w.u32(cp.stats.dialoguesEmitted);
  w.u32(cp.stats.flagsSet);
  w.u32(cp.stats.doorsTriggered);
  w.blob(cp.doorsSnapshot);
  return w.out;
}

CampaignMissionCheckpoint decodeMissionCheckpoint(const game::Bytes &bytes) {
  need(bytes.size() <= kMaxMissionBytes, "mission checkpoint exceeds limit");
  MisReader r{bytes};
  for (auto b : kMissionMagic) need(r.u8() == b, "invalid mission checkpoint signature");
  const auto version = r.u32();
  need(version == 1u || version == kMissionVersion, "unsupported mission checkpoint version");

  CampaignMissionCheckpoint cp;
  game::Limits worldLimits;
  worldLimits.bytes = 16u * 1024u * 1024u;
  cp.simulationState = game::decodeSnapshot(r.blob(), worldLimits);
  cp.runnerSnapshot = r.blob();
  // Validate runner snapshot eagerly.
  (void)game::decodeScenarioRunnerSnapshot(cp.runnerSnapshot);

  cp.config.playerName = r.str();
  cp.config.playerArmy = r.str();
  cp.config.rivalName = r.str();
  cp.config.rivalArmy = r.str();
  cp.config.startEnemyWizardDormant = r.flag();
  cp.config.pauseSimulationOnDialogue = r.flag();
  cp.config.coordTransform.scriptWidth = r.i32();
  cp.config.coordTransform.scriptHeight = r.i32();
  cp.config.coordTransform.arenaWidth = r.i32();
  cp.config.coordTransform.arenaHeight = r.i32();
  const auto regCount = r.u32();
  need(regCount <= kMaxList, "mission completedRegions count exceeds limit");
  for (std::uint32_t i = 0; i < regCount; ++i)
    cp.config.completedRegions.insert(r.i32());

  const auto actorCount = r.u32();
  need(actorCount <= kMaxList, "mission actors count exceeds limit");
  cp.actors.reserve(actorCount);
  for (std::uint32_t i = 0; i < actorCount; ++i) {
    MissionActorBinding a;
    a.name = r.str();
    a.army = r.str();
    a.slot = r.u32();
    a.generation = r.u32();
    a.owner = r.i32();
    need(a.owner >= 0 && a.owner < 8, "mission actor owner out of range");
    a.speciesId = r.i32();
    a.isWizard = r.flag();
    a.keyCharacter = r.flag();
    a.guard = r.flag();
    a.exited = r.flag();
    a.discovered = r.flag();
    const auto artCount = r.u32();
    need(artCount <= 64, "mission actor artefact count exceeds limit");
    a.artefacts.reserve(artCount);
    for (std::uint32_t j = 0; j < artCount; ++j)
      a.artefacts.push_back(r.i32());
    a.lastScriptPosition = {r.i32(), r.i32(), r.i32()};
    a.lastArenaPosition = {r.i32(), r.i32(), r.i32()};
    cp.actors.push_back(std::move(a));
  }

  const auto armyCount = r.u32();
  need(armyCount <= 64, "mission armyOwners count exceeds limit");
  for (std::uint32_t i = 0; i < armyCount; ++i) {
    auto name = r.str();
    const auto owner = r.i32();
    need(owner >= 0 && owner < 8, "mission army owner out of range");
    cp.armyOwners[std::move(name)] = owner;
  }

  const auto portalCount = r.u32();
  need(portalCount <= kMaxList, "mission portals count exceeds limit");
  cp.portals.reserve(portalCount);
  for (std::uint32_t i = 0; i < portalCount; ++i) {
    MissionPortal p;
    p.eventId = r.u32();
    p.locationName = r.str();
    p.scriptPosition = {r.i32(), r.i32(), r.i32()};
    p.arenaPosition = {r.i32(), r.i32(), r.i32()};
    if (r.flag()) p.countdown = r.i32();
    p.open = r.flag();
    cp.portals.push_back(std::move(p));
  }

  const auto dlgCount = r.u32();
  need(dlgCount <= kMaxList, "mission dialogues count exceeds limit");
  cp.dialogues.reserve(dlgCount);
  for (std::uint32_t i = 0; i < dlgCount; ++i) {
    MissionDialogueRecord d;
    d.eventId = r.u32();
    d.tick = r.u64();
    d.action.speakingCharacter = r.str();
    d.action.speakerName = r.str();
    d.action.speech = r.str();
    d.action.portrait = r.str();
    d.acknowledged = r.flag();
    cp.dialogues.push_back(std::move(d));
  }

  const auto itemCount = r.u32();
  need(itemCount <= kMaxList, "mission gainedItems count exceeds limit");
  for (std::uint32_t i = 0; i < itemCount; ++i) cp.gainedItems.insert(r.i32());
  const auto ingCount = r.u32();
  need(ingCount <= 64, "mission awardedIngredients count exceeds limit");
  for (std::uint32_t i = 0; i < ingCount; ++i) cp.awardedIngredients.insert(r.u32());

  cp.totalExperience = r.i64();
  const auto outcomeRaw = r.u32();
  need(outcomeRaw <= static_cast<std::uint32_t>(MissionOutcome::defeat),
       "invalid mission outcome in checkpoint");
  cp.outcome = static_cast<MissionOutcome>(outcomeRaw);

  cp.stats.deploymentsExecuted = r.u32();
  cp.stats.trapsExecuted = r.u32();
  cp.stats.terrainEditsExecuted = r.u32();
  cp.stats.commandsIssued = r.u32();
  cp.stats.diplomacyUpdates = r.u32();
  cp.stats.experienceAwards = r.u32();
  cp.stats.portalsOpened = r.u32();
  cp.stats.dialoguesEmitted = r.u32();
  cp.stats.flagsSet = r.u32();
  if (version >= 2u) {
    cp.stats.doorsTriggered = r.u32();
    cp.doorsSnapshot = r.blob();
    if (!cp.doorsSnapshot.empty())
      (void)game::decodeDoorSystemState(cp.doorsSnapshot);
  }

  need(r.pos == bytes.size(), "unexpected trailing bytes in mission checkpoint");
  return cp;
}

CampaignMissionSession::CampaignMissionSession(Profile profile,
                                               std::shared_ptr<const cs::Runtime> runtime,
                                               cs::LiveSession session,
                                               game::ScenarioRunner runner,
                                               CampaignMissionConfig config)
    : profile_(std::move(profile)),
      runtime_(std::move(runtime)),
      session_(std::move(session)),
      runner_(std::move(runner)),
      config_(std::move(config)),
      doors_(config_.doorCatalog) {
  initializeBindings();
  syncDiplomacyToSession();
  for (const auto &obj : session_.continuation().native.worldObjects) {
    if (obj.active)
      knownActiveWorldObjects_.insert(obj.id);
  }
}

CampaignMissionSession::CampaignMissionSession(CheckpointRestoreTag,
                                               Profile profile,
                                               std::shared_ptr<const cs::Runtime> runtime,
                                               cs::LiveSession session,
                                               game::ScenarioRunner runner,
                                               CampaignMissionConfig config)
    : profile_(std::move(profile)),
      runtime_(std::move(runtime)),
      session_(std::move(session)),
      runner_(std::move(runner)),
      config_(std::move(config)),
      doors_(config_.doorCatalog) {}

CampaignMissionSession CampaignMissionSession::create(const Profile &profile,
                                                      unsigned seed,
                                                      game::ScenarioRunner runner,
                                                      CampaignMissionConfig config) {
  auto rt = runtime(profile);
  cs::LiveSession live(rt, seed);
  return CampaignMissionSession(profile, std::move(rt), std::move(live),
                                std::move(runner), std::move(config));
}

CampaignMissionSession CampaignMissionSession::fromCheckpoint(
    const Profile &profile,
    game::ScenarioRunner runner,
    const CampaignMissionCheckpoint &cp) {
  auto rt = runtime(profile);
  auto live = cs::LiveSession::fromState(cp.simulationState, rt);
  runner.importSnapshot(cp.runnerSnapshot);

  CampaignMissionSession session(CheckpointRestoreTag{}, profile, std::move(rt),
                                 std::move(live), std::move(runner), cp.config);
  session.actors_ = cp.actors;
  session.armyOwners_ = cp.armyOwners;
  session.portals_ = cp.portals;
  session.dialogues_ = cp.dialogues;
  session.gainedItems_ = cp.gainedItems;
  session.awardedIngredients_ = cp.awardedIngredients;
  session.totalExperience_ = cp.totalExperience;
  session.outcome_ = cp.outcome;
  session.stats_ = cp.stats;
  if (!cp.doorsSnapshot.empty())
    session.doors_ = game::decodeDoorSystemState(cp.doorsSnapshot, session.config_.doorCatalog);
  for (const auto &obj : session.session_.continuation().native.worldObjects) {
    if (obj.active)
      session.knownActiveWorldObjects_.insert(obj.id);
  }
  session.syncDiplomacyToSession();
  return session;
}

CampaignMissionSession CampaignMissionSession::fromCheckpointBytes(
    const Profile &profile,
    game::ScenarioRunner runner,
    const game::Bytes &bytes) {
  return fromCheckpoint(profile, std::move(runner), decodeMissionCheckpoint(bytes));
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

void CampaignMissionSession::initializeBindings() {
  // Bind armies from ScenarioDiplomacyState in deterministic order:
  // playerArmy -> 0; for multi-wizard profiles (>2 controllers), bind each
  // controller's .wzd name directly to its owner slot 1..wizardCount-1 so
  // scripted deployments activate the matching controller; otherwise rivalArmy -> 1;
  // remaining armies -> next unused slots up to 7.
  armyOwners_.clear();
  const std::string playerKey = asciiLower(trim(config_.playerArmy));
  if (!playerKey.empty())
    armyOwners_[playerKey] = 0;
  if (profile_.allWizardNames.size() > 2u) {
    for (std::size_t w = 1; w < profile_.allWizardNames.size() && w < 8u; ++w) {
      const std::string key = asciiLower(trim(profile_.allWizardNames[w]));
      if (!key.empty() && key != playerKey && !armyOwners_.count(key))
        armyOwners_[key] = static_cast<int>(w);
    }
  }
  const std::string rivalKey = asciiLower(trim(config_.rivalArmy));
  if (!rivalKey.empty() && !armyOwners_.count(rivalKey)) {
    bool slot1Taken = false;
    for (const auto &[k, v] : armyOwners_) {
      (void)k;
      if (v == 1)
        slot1Taken = true;
    }
    if (!slot1Taken)
      armyOwners_[rivalKey] = 1;
  }
  for (const auto &army : runner_.diplomacy().armyNames())
    (void)ensureArmyOwner(army);

  const auto &c = session_.continuation();
  if (c.world.creatures.empty())
    return;

  // Bind slot 0 to the player wizard.
  {
    const auto &a0 = c.world.creatures[0];
    MissionActorBinding b;
    b.name = config_.playerName.empty() ? "Player" : config_.playerName;
    b.army = config_.playerArmy.empty() ? b.name : config_.playerArmy;
    b.slot = 0;
    b.generation = c.generations.empty() ? 1u : c.generations[0];
    b.owner = a0.ai.owner;
    b.speciesId = static_cast<std::int32_t>(a0.ai.type);
    b.isWizard = (a0.ai.type == 0);
    b.keyCharacter = true;
    b.discovered = true;
    b.lastArenaPosition = a0.ai.position;
    b.lastScriptPosition = config_.coordTransform.toScript(a0.ai.position);
    actors_.push_back(std::move(b));
  }

  const std::size_t wizardCount =
      (c.native.wizards && !c.native.wizards->controllers.empty())
          ? std::min(c.native.wizards->controllers.size(), c.world.creatures.size())
          : std::min<std::size_t>(2u, c.world.creatures.size());

  // Optionally put all NPC wizard slots (1..wizardCount-1) dormant until script
  // DEPLOYMENT fires, or bind them immediately.
  if (wizardCount > 1u) {
    if (config_.startEnemyWizardDormant) {
      session_.mutate([&](cs::Continuation &cont) {
        cs::NativeCreatureGeometry geom(cont, profile_.native);
        for (std::size_t w = 1; w < wizardCount; ++w) {
          auto &wiz = cont.world.creatures[w];
          if (wiz.ai.active) {
            geom.reserve(wiz, wiz.ai.position, false);
            wiz.ai.active = false;
            wiz.ai.health = 0;
          }
        }
        // Deactivate default skirmish starter guards (e.g. Brownie / Champion of Chaos
        // injected by realm_battle.cpp when initialGuards is empty) so scripted campaign
        // missions only populate creatures deployed by the region script or summoned in play.
        for (std::size_t s = wizardCount; s < cont.world.creatures.size(); ++s) {
          auto &guard = cont.world.creatures[s];
          if (guard.ai.active) {
            geom.reserve(guard, guard.ai.position, false);
            guard.ai.active = false;
            guard.ai.health = 0;
          }
          if (cont.native.wizards && s < cont.native.wizards->usedSummonSlots.size())
            cont.native.wizards->usedSummonSlots[s] = 0u;
          syncMixedSummonSource(cont, static_cast<unsigned>(s));
        }
      });
    } else {
      for (std::size_t w = 1; w < wizardCount; ++w) {
        std::string wName;
        std::string wArmy;
        if (w == 1u && profile_.allWizardNames.size() <= 2u) {
          if (config_.rivalName.empty())
            continue;
          wName = config_.rivalName;
          wArmy = config_.rivalArmy.empty() ? config_.rivalName : config_.rivalArmy;
        } else {
          wName = w < profile_.allWizardNames.size() ? profile_.allWizardNames[w] : "";
          if (wName.empty())
            wName = (w == 1u && !config_.rivalName.empty()) ? config_.rivalName
                                                            : ("Wizard_" + std::to_string(w));
          wArmy = wName;
        }
        const auto &aw = c.world.creatures[w];
        MissionActorBinding b;
        b.name = std::move(wName);
        b.army = std::move(wArmy);
        b.slot = static_cast<unsigned>(w);
        b.generation = c.generations.size() > w ? c.generations[w] : 1u;
        b.owner = aw.ai.owner;
        b.speciesId = static_cast<std::int32_t>(aw.ai.type);
        b.isWizard = (aw.ai.type == 0);
        b.keyCharacter = true;
        b.lastArenaPosition = aw.ai.position;
        b.lastScriptPosition = config_.coordTransform.toScript(aw.ai.position);
        actors_.push_back(std::move(b));
      }
    }
  }
}

void CampaignMissionSession::syncDiplomacyToSession() {
  const auto &dip = runner_.diplomacy();
  const auto &names = dip.armyNames();
  if (names.empty())
    return;
  for (const auto &n : names)
    (void)ensureArmyOwner(n);

  session_.mutate([&](cs::Continuation &c) {
    for (unsigned i = 0; i < 8; ++i)
      c.world.relation[i][i] = 1;
    for (std::size_t i = 0; i < names.size(); ++i) {
      const int ownerA = ownerForArmy(names[i]);
      if (ownerA < 0 || ownerA >= 8)
        continue;
      for (std::size_t j = 0; j < names.size(); ++j) {
        const int ownerB = ownerForArmy(names[j]);
        if (ownerB < 0 || ownerB >= 8 || ownerA == ownerB)
          continue;
        const bool friendly = dip.areFriendly(names[i], names[j]);
        c.world.relation[static_cast<std::size_t>(ownerA)][static_cast<std::size_t>(ownerB)] =
            friendly ? 1u : 0u;
        if (c.native.ownerVisibility) {
          c.native.ownerVisibility->sharing[static_cast<std::size_t>(ownerA)]
                                           [static_cast<std::size_t>(ownerB)] = friendly;
        }
        if (c.native.regionalDanger) {
          c.native.regionalDanger->inputs.shared[static_cast<std::size_t>(ownerA)]
                                                [static_cast<std::size_t>(ownerB)] =
              friendly ? 1 : 0;
        }
      }
    }
  });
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
  const int maxX = std::max(1, dims.x - int(probe.width));
  const int maxY = std::max(1, dims.y - int(probe.width));
  const int cx = std::clamp(target.x, 1, maxX);
  const int cy = std::clamp(target.y, 1, maxY);
  const int cz = std::clamp(target.z, 1, std::max(1, dims.z - 2));

  auto tryCell = [&](int x, int y) -> std::optional<cs::model::Cell> {
    if (x < 1 || x > maxX || y < 1 || y > maxY)
      return std::nullopt;
    // Try preferred Z first, then scan downward/upward for supported ground.
    for (int dz : {0, 1, -1, 2, -2, 3, -3}) {
      const int z = cz + dz;
      if (z < 1 || z >= dims.z - 1)
        continue;
      const cs::model::Cell q{x, y, z};
      if (geom.legal(probe, q) && (allowAir || geom.ground(probe, q)))
        return q;
    }
    for (int z = dims.z - 2; z >= 1; --z) {
      const cs::model::Cell q{x, y, z};
      if (geom.legal(probe, q) && (allowAir || geom.ground(probe, q)))
        return q;
    }
    return std::nullopt;
  };

  if (auto exact = tryCell(cx, cy))
    return exact;
  const int maxRadius = std::min(16, std::max(dims.x, dims.y));
  for (int r = 1; r <= maxRadius; ++r) {
    for (int dy = -r; dy <= r; ++dy) {
      for (int dx = -r; dx <= r; ++dx) {
        if (std::max(std::abs(dx), std::abs(dy)) != r)
          continue;
        if (auto found = tryCell(cx + dx, cy + dy))
          return found;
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
      st.status = isLiving(a) ? game::ScenarioCharacterStatus::aliveInBattle
                              : game::ScenarioCharacterStatus::deadInBattle;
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
      break;
    }
  }
  return true;
}

void CampaignMissionSession::command(const game::CreatureIntent &intent) {
  session_.command(intent);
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
    c.native.random = cs::model::seedRandom(seed);
    if (c.native.wizards)
      c.native.wizards->random = cs::model::seedRandom(seed);
  });
}

void CampaignMissionSession::recordInterfaceCommand(std::string commandName) {
  observedInterfaceCommands_.insert(std::move(commandName));
}

void CampaignMissionSession::recordTutorialCommand(std::string commandName) {
  observedTutorialCommands_.insert(std::move(commandName));
}

void CampaignMissionSession::setSelectedActor(std::string_view actorName) {
  selectedActorLower_ = asciiLower(trim(actorName));
}

void CampaignMissionSession::setSelectedTutorialSpell(std::optional<std::int32_t> spellId) {
  selectedTutorialSpell_ = spellId;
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
    geom.reserve(a, a.ai.position, false);
    const auto stand = findLegalStandNear(c, a, arenaTarget, a.ai.flying != 0);
    if (!stand) {
      geom.reserve(a, a.ai.position, true);
      return;
    }
    a.ai.position = *stand;
    a.destination = *stand;
    a.chosenDestination = *stand;
    geom.snap(a, *stand);
    geom.reserve(a, *stand, true);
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
    cs::NativeCreatureGeometry geom(c, profile_.native);
    geom.reserve(a, a.ai.position, false);
    a.ai.health = 0;
    a.ai.active = false;
    syncMixedSummonSource(c, binding->slot);
    defeated = true;
  });
  if (defeated)
    updateMissionOutcome();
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
      cs::NativeCreatureGeometry geom(c, profile_.native);
      geom.reserve(a, a.ai.position, false);
      a.ai.active = false;
      syncMixedSummonSource(c, binding->slot);
    }
  });
  if (eqIgnoreCase(binding->name, config_.playerName)) {
    outcome_ = MissionOutcome::victory;
    rewardHistory_.push_back(
        {runner_.elapsedTicks(), MissionRewardKind::portalExited, 0,
         binding->name + " exited through the mission portal"});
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
  for (const auto &portal : portals_) {
    if (!portal.open)
      continue;
    const int dxy = std::max(std::abs(arenaCell.x - portal.arenaPosition.x),
                             std::abs(arenaCell.y - portal.arenaPosition.y));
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
      const auto *door = doors_.findDoor(delta.doorId);
      std::uint16_t targetKind = cell.kind;
      if (delta.tileKind > 0 &&
          static_cast<std::size_t>(delta.tileKind) < profile_.native.terrain.size()) {
        targetKind = static_cast<std::uint16_t>(delta.tileKind);
      } else if (delta.passable && door && door->closedTileKind > 0) {
        targetKind = 0u;
      }
      const std::uint16_t flagValue = delta.passable ? 0u : 0x4000u;
      edits.push_back({{x, y, z}, targetKind, 0x4000u, flagValue});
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
                      arenaMin.z};
    inst.maxCorner = {std::max(arenaMin.x, arenaMax.x), std::max(arenaMin.y, arenaMax.y),
                      arenaMin.z};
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

void CampaignMissionSession::applyDeployment(const game::ScenarioDeploymentAction &dep) {
  const int owner = ensureArmyOwner(dep.army.empty() ? dep.characterName : dep.army);
  const bool isWiz = dep.wizard || (dep.creatureType && *dep.creatureType == 0);
  const unsigned requestedSpecies =
      isWiz ? 0u : (dep.creatureType && *dep.creatureType > 0 ? unsigned(*dep.creatureType) : 10u);

  // Determine target script position.
  game::Point scriptPos{5, 5, 2};
  if (dep.resolvedLocation) {
    scriptPos = *dep.resolvedLocation;
  } else if (!dep.deployNextToCharacter.empty()) {
    if (const auto *other = findActor(dep.deployNextToCharacter))
      scriptPos = other->lastScriptPosition;
  }

  unsigned chosenSlot = UINT32_MAX;
  std::uint32_t chosenGen = 0;
  cs::model::Cell placedCell{};

  session_.mutateWithCommands([&](cs::Continuation &c,
                                  cs::model::OwnedCreatureCommands &commands) {
    // Handle standalone deployed artefact even if no creature is spawned.
    if (dep.deployedArtefact && *dep.deployedArtefact > 0) {
      const auto arenaPos = config_.coordTransform.toArena(scriptPos, c.world.dimensions.z);
      const auto artId = static_cast<unsigned>(*dep.deployedArtefact);
      if (artId >= 97u && artId <= 117u && c.native.wizards) {
        cs::NativeMapItem item;
        item.position = arenaPos;
        item.active = true;
        item.kind = cs::NativeMapItemKind::ingredient;
        item.itemId = artId - 97u;
        c.native.wizards->strategic.items.push_back(item);
      } else {
        cs::NativeWorldObject obj;
        obj.active = true;
        obj.objectType = artId;
        obj.category = cs::NativeWorldObjectKind::manaArtifact;
        obj.position = arenaPos;
        obj.owner = owner;
        encounter::addWorldObject(c, obj);
      }
    }

    if (dep.characterName.empty() && !dep.creatureType && !dep.wizard)
      return;

    const unsigned firstCreatureSlot =
        (c.native.wizards && !c.native.wizards->controllers.empty())
            ? unsigned(c.native.wizards->controllers.size())
            : 2u;
    // Pick slot:
    // - Player wizard re-deployment (e.g. GreekScript4 "Deploy Cornelius") reuses slot 0.
    // - Rival wizard deployment matches a dormant controller slot (1..firstCreatureSlot-1)
    //   already owned by this army, preserving the owner-planner commander invariant.
    // - Additional wizards (e.g. third-army NPC wizards without a controller slot) and all
    //   creatures use free slots >= firstCreatureSlot.
    if (isWiz && owner == 0 && !dep.characterName.empty() &&
        eqIgnoreCase(dep.characterName, config_.playerName)) {
      chosenSlot = 0u;
    } else if (isWiz && c.native.wizards) {
      for (const auto &ctrl : c.native.wizards->controllers) {
        if (ctrl.actor > 0 && ctrl.actor < c.world.creatures.size() &&
            c.world.creatures[ctrl.actor].ai.owner == owner &&
            !c.world.creatures[ctrl.actor].ai.active) {
          chosenSlot = ctrl.actor;
          break;
        }
      }
      if (chosenSlot == UINT32_MAX && !dep.characterName.empty()) {
        if (const auto *existing = findActor(dep.characterName);
            existing && existing->isWizard && existing->slot > 0 &&
            existing->slot < firstCreatureSlot &&
            existing->slot < c.world.creatures.size() &&
            c.world.creatures[existing->slot].ai.owner == owner) {
          chosenSlot = existing->slot;
        }
      }
    }
    if (chosenSlot == UINT32_MAX) {
      auto canUseCreatureSlot = [&](unsigned s) {
        if (c.native.ownerPlanner) {
          const auto &primary = *c.native.ownerPlanner;
          if (primary.actor == s ||
              std::find(primary.members.begin(), primary.members.end(), s) !=
                  primary.members.end()) {
            return false;
          }
        }
        if (!isWiz && c.native.worldSummonGenerations &&
            s < c.native.worldSummonGenerations->size() &&
            (*c.native.worldSummonGenerations)[s] == 0u) {
          return false;
        }
        return true;
      };
      // Reuse an existing active slot when a script re-deploys / difficulty-overrides
      // the same named non-wizard character (e.g. CelticScript1 EVENT_5 + EVENT_24 Redcap2_1).
      if (!isWiz && !dep.characterName.empty()) {
        if (const auto *existing = findActor(dep.characterName);
            existing && !existing->isWizard &&
            existing->slot >= firstCreatureSlot &&
            existing->slot < c.world.creatures.size() &&
            c.world.creatures[existing->slot].ai.active &&
            canUseCreatureSlot(existing->slot)) {
          chosenSlot = existing->slot;
        }
      }
      // Find dormant slot >= firstCreatureSlot first, else recycle a dead slot.
      if (chosenSlot == UINT32_MAX) {
        for (unsigned s = firstCreatureSlot; s < c.world.creatures.size(); ++s) {
          if (!c.world.creatures[s].ai.active && canUseCreatureSlot(s)) {
            chosenSlot = s;
            break;
          }
        }
      }
      if (chosenSlot == UINT32_MAX) {
        for (unsigned s = firstCreatureSlot; s < c.world.creatures.size(); ++s) {
          if (c.world.creatures[s].ai.health == 0 && canUseCreatureSlot(s)) {
            chosenSlot = s;
            break;
          }
        }
      }
    }
    if (chosenSlot == UINT32_MAX)
      return;

    auto &actor = c.world.creatures[chosenSlot];
    const bool reusingActiveActor = actor.ai.active;
    cs::NativeCreatureGeometry geom(c, profile_.native);
    if (actor.ai.active)
      geom.reserve(actor, actor.ai.position, false);

    unsigned effectiveSpecies = requestedSpecies;
    if (!isWiz) {
      if (!profile_.dynamicSpecies.count(effectiveSpecies)) {
        // Fallback to first loaded species in profile if a campaign script names
        // a species not bundled into a bounded test fixture.
        if (!profile_.dynamicSpecies.empty())
          effectiveSpecies = profile_.dynamicSpecies.begin()->first;
        else
          return;
      }
      if (!reusingActiveActor && cs::isOrdinaryCombatType(effectiveSpecies) &&
          chosenSlot < c.generations.size() && chosenSlot >= firstCreatureSlot) {
        ++c.generations[chosenSlot];
      }
      chosenGen = chosenSlot < c.generations.size() ? c.generations[chosenSlot] : 1u;
      const auto &sp = profile_.dynamicSpecies.at(effectiveSpecies);
      applyLoadedSpeciesToActor(c, chosenSlot, owner, sp);
      if (c.native.ownerVisibility &&
          chosenSlot < c.native.ownerVisibility->definitions.size()) {
        c.native.ownerVisibility->definitions[chosenSlot] = sp.sight;
        const auto &sharing = c.native.ownerVisibility->sharing;
        const unsigned actorOwner = static_cast<unsigned>(owner);
        for (unsigned observer = 0; observer < 8u; ++observer) {
          actor.ai.visible[observer] =
              (observer == actorOwner ||
               (c.world.relation[actorOwner][observer] &&
                sharing[actorOwner][observer]))
                  ? 30
                  : 0;
        }
      }
      resetCombatSlot(c, chosenSlot, sp.maximumHealth);
    } else {
      chosenGen = chosenSlot < c.generations.size() ? c.generations[chosenSlot] : 1u;
      const bool existingControllerSlot = chosenSlot < firstCreatureSlot;
      const unsigned preservedMaxHealth = actor.ai.maximumHealth;
      const auto preservedHth = actor.ai.hth;
      const auto &wizTemplate = c.world.creatures[0];
      const auto &wizDef = profile_.native.types.at(0);
      actor.ai.slot = chosenSlot;
      actor.ai.owner = owner;
      actor.ai.type = 0;
      actor.ai.kind = 0;
      actor.width = static_cast<unsigned>(wizDef.width);
      actor.height = static_cast<unsigned>(wizDef.height);
      actor.movementKind = static_cast<unsigned>(wizDef.movementKind);
      actor.aimXY = actor.width == 1 ? 16 : 32;
      actor.aimZ = int(actor.height) * 8;
      actor.flag104 = wizTemplate.flag104;
      actor.formCapability = wizTemplate.formCapability;
      actor.block723 = wizTemplate.block723;
      actor.rangedDistance = wizTemplate.rangedDistance;
      actor.specialVision = 0u;
      actor.ai.flying = 0;
      actor.ai.physical = 1;
      actor.ai.ranged = wizTemplate.ai.ranged;
      actor.ai.bravery = wizTemplate.ai.bravery;
      actor.ai.hth = existingControllerSlot ? preservedHth : wizTemplate.ai.hth;
      actor.ai.enemyRadius = wizTemplate.ai.enemyRadius;
      actor.ai.allyRadius = wizTemplate.ai.allyRadius;
      actor.ai.retaliateThreshold = wizTemplate.ai.retaliateThreshold;
      // Preserve immutable profile maximumHealth on wizard controller slots
      // (required by validateNativeWizardConfiguration on subsequent commands).
      if (existingControllerSlot && preservedMaxHealth > 0u) {
        actor.ai.maximumHealth = preservedMaxHealth;
      } else {
        actor.ai.maximumHealth = std::max(100u, actor.ai.maximumHealth);
      }
      if (existingControllerSlot && chosenSlot < c.execution.size() &&
          chosenSlot < c.maintenance.size() && c.maintenance[chosenSlot].status821 == 0u) {
        c.execution[chosenSlot].valueScale8ed = profile_.wizardBaseCombatRating(chosenSlot);
      }
      actor.ai.health = actor.ai.maximumHealth;
      if (c.native.ownerVisibility &&
          chosenSlot < c.native.ownerVisibility->definitions.size() &&
          !c.native.ownerVisibility->definitions.empty()) {
        c.native.ownerVisibility->definitions[chosenSlot] =
            c.native.ownerVisibility->definitions[0];
        const auto &sharing = c.native.ownerVisibility->sharing;
        const unsigned actorOwner = static_cast<unsigned>(owner);
        for (unsigned observer = 0; observer < 8u; ++observer) {
          actor.ai.visible[observer] =
              (observer == actorOwner ||
               (c.world.relation[actorOwner][observer] &&
                sharing[actorOwner][observer]))
                  ? 30
                  : 0;
        }
      }
      resetCombatSlot(c, chosenSlot, actor.ai.maximumHealth);
      if (chosenSlot >= firstCreatureSlot) {
        if (c.native.worldSummonGenerations &&
            chosenSlot < c.native.worldSummonGenerations->size()) {
          (*c.native.worldSummonGenerations)[chosenSlot] = 0u;
        }
        if (c.native.wizards && chosenSlot < c.native.wizards->usedSummonSlots.size()) {
          c.native.wizards->usedSummonSlots[chosenSlot] = 0u;
        }
        syncMixedSummonSource(c, chosenSlot);
      }
    }

    if (chosenSlot < c.native.animation.size())
      c.native.animation[chosenSlot] = {};
    if (chosenSlot < c.actions.motion.size()) {
      const unsigned dir = c.actions.motion[chosenSlot].direction;
      c.actions.motion[chosenSlot] = {};
      c.actions.motion[chosenSlot].direction = dir;
    }

    if (dep.initialHealth && *dep.initialHealth > 0) {
      // Exact Chaos.exe 0x005692d0..0x00569302: EVT DEPLOYMENT InitialHealth is
      // a percentage of GetMaxHealth() (including values > 100%, e.g. Giant 140% = 588).
      // Preserve actor.ai.maximumHealth so profile/rank invariants and selectEnemy
      // aggro-range scaling (health / maximumHealth) match PE32.
      const unsigned scaledHp = std::max(
          1u, static_cast<unsigned>(
                  (std::uint64_t(actor.ai.maximumHealth) *
                   std::uint64_t(*dep.initialHealth)) /
                  100u));
      actor.ai.health = scaledHp;
    }
    if (isWiz && dep.initialMana && *dep.initialMana >= 0 && c.native.wizards &&
        chosenSlot < c.native.wizards->admission.resource.size()) {
      unsigned maxMana = 0u;
      for (const auto &ctrl : c.native.wizards->controllers) {
        if (ctrl.actor == chosenSlot) {
          maxMana = ctrl.maximumMana;
          break;
        }
      }
      const unsigned requestedMana = static_cast<unsigned>(*dep.initialMana);
      const unsigned boundedMana =
          maxMana > 0u ? std::min(requestedMana, maxMana) : requestedMana;
      c.native.wizards->admission.resource[chosenSlot] = boundedMana * 256u;
    }
    if (dep.bloodlustTicks && *dep.bloodlustTicks > 0)
      actor.ai.bloodLust = true;
    if (dep.invisibilityTicks && *dep.invisibilityTicks > 0)
      actor.block7c |= 1u;
    if (dep.ironSkinTicks && *dep.ironSkinTicks > 0)
      actor.protection8c9 = 1u;
    if (dep.undead)
      actor.ai.physical = 0u;

    // Apply scripted deployment AI directives (guard, wander range/delay, aggression).
    if (chosenSlot < c.execution.size()) {
      auto &exec = c.execution[chosenSlot];
      if (dep.guard && !dep.wanderRange && !dep.wanderDistance) {
        exec.roamRange = 0;
      } else if (dep.wanderRange || dep.wanderDistance) {
        const int range = dep.wanderRange ? *dep.wanderRange : *dep.wanderDistance;
        exec.roamRange = std::clamp(range, 0, 64);
      }
      if (dep.wanderDelay) {
        exec.roamInterval = std::clamp(*dep.wanderDelay, 0, 1000);
      }
    }
    if (dep.aggression) {
      const int agg = *dep.aggression;
      if (agg <= 0) {
        actor.ai.enemyRadius.fill(0);
        actor.ai.bravery = std::min(actor.ai.bravery, 10);
      } else {
        const int pct = std::clamp(agg, 10, 200);
        actor.ai.bravery = std::clamp((actor.ai.bravery * pct) / 100, 1, 200);
        for (int &r : actor.ai.enemyRadius) {
          if (r > 0)
            r = std::clamp((r * pct) / 100, 1, 32);
        }
      }
    }

    const auto arenaTarget = config_.coordTransform.toArena(scriptPos, c.world.dimensions.z);
    const auto stand = findLegalStandNear(c, actor, arenaTarget, actor.ai.flying != 0);
    if (!stand) {
      actor.ai.active = false;
      actor.ai.health = 0;
      chosenSlot = UINT32_MAX;
      return;
    }
    actor.ai.active = true;
    actor.ai.position = *stand;
    actor.ai.home = *stand;
    actor.destination = *stand;
    actor.chosenDestination = *stand;
    if (!c.native.regions.empty()) {
      int bestReg = -1;
      int bestDist = INT32_MAX;
      for (std::size_t ri = 0; ri < c.native.regions.size(); ++ri) {
        const int d =
            cs::model::creatureDistance(*stand, c.native.regions[ri].position, c.world.dimensions);
        if (d < bestDist) {
          bestDist = d;
          bestReg = int(ri);
        }
      }
      actor.region = bestReg;
    }
    if (chosenSlot < c.execution.size())
      c.execution[chosenSlot].roamHome = *stand;
    geom.snap(actor, *stand);
    geom.reserve(actor, *stand, true);
    commands.reset(actor);
    placedCell = *stand;

    const bool plannerSummonEligible =
        !isWiz && cs::isOrdinaryCombatType(actor.ai.type) && actor.ai.kind == 1;
    if (plannerSummonEligible && chosenSlot >= firstCreatureSlot) {
      if (c.native.worldSummonGenerations && chosenSlot < c.native.worldSummonGenerations->size()) {
        (*c.native.worldSummonGenerations)[chosenSlot] = chosenGen;
      }
      if (c.native.wizards && chosenSlot < c.native.wizards->usedSummonSlots.size()) {
        c.native.wizards->usedSummonSlots[chosenSlot] = 1u;
      }
      syncMixedSummonSource(c, chosenSlot);
    } else if (chosenSlot >= firstCreatureSlot) {
      if (c.native.worldSummonGenerations && chosenSlot < c.native.worldSummonGenerations->size()) {
        (*c.native.worldSummonGenerations)[chosenSlot] = 0u;
      }
      if (c.native.wizards && chosenSlot < c.native.wizards->usedSummonSlots.size()) {
        c.native.wizards->usedSummonSlots[chosenSlot] = 0u;
      }
      syncMixedSummonSource(c, chosenSlot);
    }
  });

  if (chosenSlot != UINT32_MAX) {
    ++stats_.deploymentsExecuted;
    const std::string actorName =
        dep.characterName.empty() ? ("Unit_" + std::to_string(chosenSlot)) : dep.characterName;
    if (auto *existing = findActorMutable(actorName)) {
      existing->slot = chosenSlot;
      existing->generation = chosenGen;
      existing->owner = owner;
      existing->army = dep.army.empty() ? existing->army : dep.army;
      existing->speciesId = static_cast<std::int32_t>(requestedSpecies);
      existing->isWizard = isWiz;
      existing->keyCharacter = dep.keyCharacter;
      existing->guard = dep.guard;
      existing->exited = false;
      existing->artefacts = dep.artefacts;
      existing->lastArenaPosition = placedCell;
      existing->lastScriptPosition = scriptPos;
    } else {
      MissionActorBinding b;
      b.name = actorName;
      b.army = dep.army.empty() ? actorName : dep.army;
      b.slot = chosenSlot;
      b.generation = chosenGen;
      b.owner = owner;
      b.speciesId = static_cast<std::int32_t>(requestedSpecies);
      b.isWizard = isWiz;
      b.keyCharacter = dep.keyCharacter;
      b.guard = dep.guard;
      b.artefacts = dep.artefacts;
      b.lastArenaPosition = placedCell;
      b.lastScriptPosition = scriptPos;
      actors_.push_back(std::move(b));
    }
  }
}

void CampaignMissionSession::applyTrap(const game::ScenarioTrapAction &trap) {
  ++stats_.trapsExecuted;
  const auto terrainEventKind = trap.pe32TerrainEvent();
  const bool isTerrainTrap =
      terrainEventKind != game::Pe32TrapTerrainEvent::None || trap.createdTerrain.has_value();

  // Route DESTRUCTION / COLLAPSE / CREATION traps targeting registered doors/gates through
  // DoorGateSystem first so state transitions, events, and 3D terrain deltas stay synced.
  if (isTerrainTrap && !doors_.doors().empty()) {
    game::ScenarioTrapAction arenaTrap = trap;
    if (arenaTrap.resolvedTargetLocation) {
      const auto dims = session_.continuation().world.dimensions;
      const auto arenaCell =
          config_.coordTransform.toArena(*arenaTrap.resolvedTargetLocation, dims.z);
      arenaTrap.resolvedTargetLocation = {arenaCell.x, arenaCell.y, arenaCell.z};
    }
    game::DoorStepResult doorStep;
    if (doors_.applyScenarioTrap(arenaTrap, &doorStep) > 0u) {
      applyDoorStepResult(doorStep);
      return;
    }
  }

  bool terrainEdited = false;

  session_.mutate([&](cs::Continuation &c) {
    const auto dims = c.world.dimensions;
    const auto resolveTargetActorSlot = [&]() -> std::optional<unsigned> {
      if (!trap.trapTargetCharacter.empty()) {
        if (const auto *tgt = findActor(trap.trapTargetCharacter);
            tgt && tgt->slot < c.world.creatures.size()) {
          return tgt->slot;
        }
      }
      const auto targetKind = trap.pe32Target();
      if ((targetKind == game::Pe32TrapTarget::Active ||
           targetKind == game::Pe32TrapTarget::Triggering) &&
          !trap.triggeringCharacter.empty()) {
        if (const auto *trig = findActor(trap.triggeringCharacter);
            trig && trig->slot < c.world.creatures.size()) {
          return trig->slot;
        }
      }
      return std::nullopt;
    };

    const auto targetActorSlot = resolveTargetActorSlot();

    cs::model::Cell targetCell{dims.x / 2, dims.y / 2, std::min(2, std::max(1, dims.z - 2))};
    if (trap.resolvedTargetLocation) {
      targetCell = config_.coordTransform.toArena(*trap.resolvedTargetLocation, dims.z);
    } else if (targetActorSlot) {
      targetCell = c.world.creatures[*targetActorSlot].ai.position;
    }

    if (isTerrainTrap) {
      // Exact PE32 0x0056A32A terrain dispatch:
      //   DESTRUCTION (1) / COLLAPSE (2): clear tile + clear door bits (0xFE7F) + update nav
      //   CREATION (3): write createdTerrain + set blocking + clear door bits (0xFE7F) + update nav
      const bool creating = (terrainEventKind == game::Pe32TrapTerrainEvent::Creation) ||
                            (terrainEventKind == game::Pe32TrapTerrainEvent::None &&
                             trap.createdTerrain.has_value());
      std::vector<cs::NativeTerrainEdit> edits;
      for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
          const int x = targetCell.x + dx;
          const int y = targetCell.y + dy;
          if (x < 1 || x >= dims.x - 1 || y < 1 || y >= dims.y - 1)
            continue;
          const std::size_t idx =
              (static_cast<std::size_t>(targetCell.z) * static_cast<std::size_t>(dims.y) +
               static_cast<std::size_t>(y)) *
                  static_cast<std::size_t>(dims.x) +
              static_cast<std::size_t>(x);
          if (idx < c.native.cells.size()) {
            const auto cell = c.native.cells[idx];
            std::uint16_t targetKind = cell.kind;
            const std::uint16_t flagMask =
                static_cast<std::uint16_t>(0x4000u | game::kPe32DoorTileFlagUnlocked |
                                           game::kPe32DoorTileFlagLocked);
            std::uint16_t flagValue = 0u;
            if (creating) {
              if (trap.createdTerrain && *trap.createdTerrain >= 0 &&
                  static_cast<std::size_t>(*trap.createdTerrain) < profile_.native.terrain.size()) {
                targetKind = static_cast<std::uint16_t>(*trap.createdTerrain);
              }
              flagValue = 0x4000u;
            } else {
              // DESTRUCTION / COLLAPSE clears door/blocking bits; bridge/walkway collapse
              // in native 3D cells marks tile impassable only when no doorway is registered.
              if (terrainEventKind == game::Pe32TrapTerrainEvent::Collapse) {
                targetKind = 0u;
                flagValue = 0x4000u;
              } else {
                targetKind = 0u;
                flagValue = 0u;
              }
            }
            edits.push_back({{x, y, targetCell.z}, targetKind, flagMask, flagValue});
          }
        }
      }
      if (!edits.empty()) {
        cs::editNativeTerrain(c, profile_.native, edits);
        terrainEdited = true;
      }
      return;
    }

    // 1. Exact PE32 Spell Trap dispatch (0x00569EE0):
    //    Spell 55 = Teleport swap, Spell 60 = Direct Unsummon (sound 728), others = projectile cast.
    const auto spellDispatch = trap.pe32SpellDispatch();
    if (spellDispatch == game::Pe32TrapSpellDispatch::TeleportSwap) {
      if (targetActorSlot && trap.resolvedSourceLocation) {
        auto &actor = c.world.creatures[*targetActorSlot];
        if (isLiving(actor)) {
          cs::model::Cell dest =
              config_.coordTransform.toArena(*trap.resolvedSourceLocation, dims.z);
          dest.x = std::clamp(dest.x, 1, std::max(1, dims.x - 2));
          dest.y = std::clamp(dest.y, 1, std::max(1, dims.y - 2));
          dest.z = std::clamp(dest.z, 1, std::max(1, dims.z - 2));
          cs::NativeCreatureGeometry geom(c, profile_.native);
          geom.reserve(actor, actor.ai.position, false);
          actor.ai.motion = false;
          actor.ai.position = dest;
          actor.destination = dest;
          actor.ai.home = dest;
          c.execution.at(*targetActorSlot).roamHome = dest;
          geom.snap(actor, dest);
          geom.reserve(actor, dest, true);
          if (c.native.wizards)
            ++c.native.wizards->teleports;
        }
      }
    } else if (spellDispatch == game::Pe32TrapSpellDispatch::DirectUnsummon) {
      if (targetActorSlot) {
        auto &actor = c.world.creatures[*targetActorSlot];
        if (isLiving(actor) && !game::pe32DoorIsWizardSpecies(static_cast<std::int32_t>(actor.ai.type))) {
          cs::NativeCreatureGeometry geom(c, profile_.native);
          geom.reserve(actor, actor.ai.position, false);
          actor.ai.motion = false;
          actor.ai.health = 0;
          actor.ai.active = false;
        }
      }
    } else if (spellDispatch == game::Pe32TrapSpellDispatch::GenericSpellCast &&
               trap.trapSpell && *trap.trapSpell > 0) {
      const unsigned rawSpell = static_cast<unsigned>(*trap.trapSpell);
      // Spell 44 (Earthbind, e.g. Greek R10 Attica E62 arena boundary trap) is a non-damaging
      // anti-flight grounding spell — never turn it into a 25-damage projectile against grounded actors.
      if (rawSpell == 44u) {
        if (targetActorSlot && *targetActorSlot < c.world.creatures.size()) {
          auto &actor = c.world.creatures[*targetActorSlot];
          if (isLiving(actor) && actor.ai.flying != 0) {
            actor.ai.flying = 0;
            actor.block71c = 1u;
            if (*targetActorSlot < c.maintenance.size())
              c.maintenance[*targetActorSlot].flight110 = 0u;
          }
        }
        return;
      }
      cs::model::Cell srcCell = targetCell;
      if (trap.resolvedSourceLocation)
        srcCell = config_.coordTransform.toArena(*trap.resolvedSourceLocation, dims.z);
      srcCell.x = std::clamp(srcCell.x, 1, std::max(1, dims.x - 2));
      srcCell.y = std::clamp(srcCell.y, 1, std::max(1, dims.y - 2));
      srcCell.z = std::clamp(srcCell.z, 1, std::max(1, dims.z - 2));
      targetCell.x = std::clamp(targetCell.x, 1, std::max(1, dims.x - 2));
      targetCell.y = std::clamp(targetCell.y, 1, std::max(1, dims.y - 2));
      targetCell.z = std::clamp(targetCell.z, 1, std::max(1, dims.z - 2));
      const unsigned trapTarget = targetActorSlot ? *targetActorSlot : 0u;
      int targetOwner = 0;
      if (targetActorSlot && *targetActorSlot < c.world.creatures.size()) {
        targetOwner = c.world.creatures[*targetActorSlot].ai.owner;
      } else if (!trap.triggeringCharacter.empty()) {
        if (const auto *trig = findActor(trap.triggeringCharacter);
            trig && trig->slot < c.world.creatures.size()) {
          targetOwner = c.world.creatures[trig->slot].ai.owner;
        }
      }
      // Choose an environmental owner hostile to targetOwner so friendly-fire guards
      // never suppress scripted trap damage (e.g. CelticScript1 EVENT_2 fireball on
      // Redcap1_1, Medieval/REGION15).
      int trapOwner = -1;
      const int preferred = (targetOwner == 0) ? 2 : 0;
      if (targetOwner < 0 || targetOwner >= 8 ||
          c.world.relation[static_cast<std::size_t>(preferred)]
                          [static_cast<std::size_t>(targetOwner)] == 0) {
        trapOwner = preferred;
      } else {
        for (int candidate = 0; candidate < 8; ++candidate) {
          if (candidate != targetOwner &&
              c.world.relation[static_cast<std::size_t>(candidate)]
                              [static_cast<std::size_t>(targetOwner)] == 0) {
            trapOwner = candidate;
            break;
          }
        }
      }
      if (trapOwner < 0)
        trapOwner = (targetOwner == 0) ? 2 : 0;
      // Environmental map traps (e.g. CelticScript1 EVENT_2 Fireball from CF50 Fireball Source)
      // have no creature caster in Chaos.exe; passing UINT32_MAX avoids falsely crediting
      // slot 0 (Cornelius) as victim.ai.recent attacker and triggering premature retaliation/flee.
      unsigned trapAttacker = UINT32_MAX;
      if (!trap.resolvedSourceLocation) {
        trapAttacker =
            (trapOwner == 0) ? 0u : (1u < c.world.creatures.size() ? 1u : 0u);
        if (targetActorSlot && trapAttacker == *targetActorSlot && c.world.creatures.size() > 1u) {
          trapAttacker = (*targetActorSlot == 0u) ? 1u : 0u;
        }
      }
      const int spellDamage =
          (c.native.wizards && rawSpell < c.native.wizards->spellMeta.size() &&
           c.native.wizards->spellMeta[rawSpell].damage > 0)
              ? c.native.wizards->spellMeta[rawSpell].damage
              : 25;

      // Launch from mid-cell height toward creature chest height so projectiles
      // clear ground-layer props (such as the CF50 crashed wagon) cleanly.
      const bool isWizardFireball = (rawSpell == 71u || rawSpell == 62u || rawSpell == 89u);
      if (!isWizardFireball &&
          launchScriptedTrapSpell(c, profile_, rawSpell, srcCell, targetCell,
                                  targetActorSlot, trapAttacker, trapOwner)) {
        return;
      }
      auto srcPx = game::pe32TrapTileToPixelCenter(srcCell.x, srcCell.y, srcCell.z);
      const auto tgtPx = game::pe32TrapTileToPixelCenter(targetCell.x, targetCell.y, targetCell.z);
      const int maxFineZ = std::max(8, dims.z * 16 - 1);
      int launchZ = std::clamp(srcPx.z + 8, 0, maxFineZ);
      const int aimZ = std::clamp(tgtPx.z + (targetActorSlot ? 16 : 8), 0, maxFineZ);

      // Statue/wall-mounted TrapSpell emitters (e.g. Medieval/REGION15 MM03 Fire Gen 3)
      // can sit inside a solid terrain block or solid subcell bitmask, causing instant
      // step-1 terrain self-collision. Lift above or step out toward the target cell
      // until the initial tick trajectory clears solid terrain.
      {
        const unsigned w = static_cast<unsigned>(dims.x);
        const unsigned h = static_cast<unsigned>(dims.y);
        const unsigned l = static_cast<unsigned>(dims.z);
        const auto cellBlockedAt = [&](unsigned cx, unsigned cy, unsigned cz) -> bool {
          if (cx >= w || cy >= h || cz >= l)
            return true;
          const std::size_t idx = (std::size_t(cz) * h + cy) * w + cx;
          return idx >= c.native.cells.size() || (c.native.cells[idx].flags & 0x4000u) != 0u;
        };
        const auto subcellSolid = [&](unsigned terrainKind, unsigned fx, unsigned fy,
                                      unsigned fz) -> bool {
          if (terrainKind >= profile_.native.terrain.size())
            return true;
          const unsigned lx = (fx >> 2) & 7u;
          const unsigned ly = (fy >> 2) & 7u;
          const unsigned lz = (fz >> 2) & 3u;
          const auto byte = std::to_integer<std::uint8_t>(
              profile_.native.terrain[terrainKind].unknown_00[ly + lz * 8u]);
          return (byte & (0x80u >> lx)) != 0u;
        };
        const auto wrapCoord = [](std::uint32_t raw, unsigned period) -> unsigned {
          const std::int64_t s =
              raw <= 0x7fffffffu ? std::int64_t(raw) : std::int64_t(raw) - 0x100000000ll;
          const std::int64_t p = static_cast<std::int64_t>(period);
          std::int64_t m = s % p;
          if (m < 0)
            m += p;
          return static_cast<unsigned>(m);
        };
        const auto probeLaunchClear = [&](const cs::model::Cell &candCell, int candLaunchZ,
                                          unsigned stepCount) -> bool {
          if (candCell.x < 1 || candCell.x >= dims.x - 1 ||
              candCell.y < 1 || candCell.y >= dims.y - 1 ||
              candCell.z < 0 || candCell.z >= dims.z)
            return false;
          const auto candPx = game::pe32TrapTileToPixelCenter(candCell.x, candCell.y, candCell.z);
          const int clampedZ = std::clamp(candLaunchZ, 0, maxFineZ);
          const unsigned startCx = static_cast<unsigned>(candPx.x) >> 5;
          const unsigned startCy = static_cast<unsigned>(candPx.y) >> 5;
          const unsigned startCz = static_cast<unsigned>(clampedZ) >> 4;
          if (cellBlockedAt(startCx, startCy, startCz))
            return false;
          const std::size_t startIdx = (std::size_t(startCz) * h + startCy) * w + startCx;
          if (subcellSolid(c.native.cells[startIdx].kind, static_cast<unsigned>(candPx.x),
                           static_cast<unsigned>(candPx.y), static_cast<unsigned>(clampedZ)))
            return false;
          if (stepCount == 0u)
            return true;
          const std::array<std::uint32_t, 3> from{
              static_cast<std::uint32_t>(candPx.x),
              static_cast<std::uint32_t>(candPx.y),
              static_cast<std::uint32_t>(clampedZ)};
          const std::array<std::uint32_t, 3> to{
              static_cast<std::uint32_t>(tgtPx.x),
              static_cast<std::uint32_t>(tgtPx.y),
              static_cast<std::uint32_t>(aimZ)};
          reconstruction::EffectTrajectory traj{};
          std::uint32_t changes = 0u;
          reconstruction::initializeEffectTrajectory(traj, from, to, {w, h}, 32, changes);
          std::array<std::uint32_t, 3> u = from;
          for (unsigned st = 0u; st < stepCount; ++st) {
            traj.step(u, changes);
            if (u[2] >= l * 16u)
              return false;
            const unsigned ux = wrapCoord(u[0], w * 32u);
            const unsigned uy = wrapCoord(u[1], h * 32u);
            const unsigned cx = ux >> 5;
            const unsigned cy = uy >> 5;
            const unsigned cz = u[2] >> 4;
            if (cellBlockedAt(cx, cy, cz))
              return false;
            const std::size_t idx = (std::size_t(cz) * h + cy) * w + cx;
            if (subcellSolid(c.native.cells[idx].kind, ux, uy, u[2]))
              return false;
          }
          return true;
        };

        const int dx = targetCell.x - srcCell.x;
        const int dy = targetCell.y - srcCell.y;
        const int cheb = std::max(std::abs(dx), std::abs(dy));
        const unsigned probeSteps = cheb > 1 ? (isWizardFireball ? 24u : 28u) : 0u;
        if (!probeLaunchClear(srcCell, launchZ, probeSteps)) {
          std::vector<cs::model::Cell> candidates;
          candidates.reserve(40);
          // 1. Lift vertically above the emitter tile (e.g. brazier/pedestal/statue).
          for (int dz : {1, 2}) {
            candidates.push_back({srcCell.x, srcCell.y, srcCell.z + dz});
          }
          // 2. Step 1..3 cells toward the target (staying strictly short of targetCell).
          if (cheb > 1) {
            const int maxStep = std::min(3, cheb - 1);
            for (int dist = 1; dist <= maxStep; ++dist) {
              const int nx = srcCell.x + static_cast<int>(std::lround(double(dx) * dist / cheb));
              const int ny = srcCell.y + static_cast<int>(std::lround(double(dy) * dist / cheb));
              for (int dz : {0, 1, -1, 2}) {
                candidates.push_back({nx, ny, srcCell.z + dz});
              }
            }
          }
          // 3. Adjacent ring around srcCell sorted by closeness to targetCell.
          std::array<std::pair<int, int>, 8> ring{{
              {1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}}};
          std::sort(ring.begin(), ring.end(), [&](const auto &a, const auto &b) {
            const int da = (srcCell.x + a.first - targetCell.x) * (srcCell.x + a.first - targetCell.x) +
                           (srcCell.y + a.second - targetCell.y) * (srcCell.y + a.second - targetCell.y);
            const int db = (srcCell.x + b.first - targetCell.x) * (srcCell.x + b.first - targetCell.x) +
                           (srcCell.y + b.second - targetCell.y) * (srcCell.y + b.second - targetCell.y);
            return da < db;
          });
          for (const auto &[ox, oy] : ring) {
            for (int dz : {0, 1, 2}) {
              candidates.push_back({srcCell.x + ox, srcCell.y + oy, srcCell.z + dz});
            }
          }

          bool adjusted = false;
          for (const auto &cand : candidates) {
            const int candZ = std::clamp(cand.z * 16 + 8, 0, maxFineZ);
            if (probeLaunchClear(cand, candZ, probeSteps)) {
              srcCell = cand;
              srcPx = game::pe32TrapTileToPixelCenter(srcCell.x, srcCell.y, srcCell.z);
              launchZ = candZ;
              adjusted = true;
              break;
            }
          }
          if (!adjusted && probeSteps > 0u) {
            // Fallback: at least ensure the starting cell/subcell is clear so addSlot succeeds.
            for (const auto &cand : candidates) {
              const int candZ = std::clamp(cand.z * 16 + 8, 0, maxFineZ);
              if (probeLaunchClear(cand, candZ, 0u)) {
                srcCell = cand;
                srcPx = game::pe32TrapTileToPixelCenter(srcCell.x, srcCell.y, srcCell.z);
                launchZ = candZ;
                break;
              }
            }
          }
        }
      }

      std::array<std::uint32_t, 63> input{};
      input[0] = static_cast<std::uint32_t>(srcPx.x);
      input[1] = static_cast<std::uint32_t>(srcPx.y);
      input[2] = static_cast<std::uint32_t>(launchZ);
      input[3] = static_cast<std::uint32_t>(tgtPx.x);
      input[4] = static_cast<std::uint32_t>(tgtPx.y);
      input[5] = static_cast<std::uint32_t>(aimZ);
      input[6] = trapAttacker;
      input[7] = trapTarget;
      input[8] = 73u; // Type-3 projectile collision kind
      input[9] = 24u;

      bool spawnedWizardEffect = false;
      if (isWizardFireball && c.native.wizards) {
        auto &ws = *c.native.wizards;
        const std::size_t maxSlots = std::max<std::size_t>(ws.effectCapacity, ws.effects.size());
        std::size_t chosen = ws.effects.size();
        for (std::size_t slot = 0; slot < ws.effects.size(); ++slot) {
          if (!ws.effects[slot].active) {
            chosen = slot;
            break;
          }
        }
        if (chosen == ws.effects.size() && ws.effects.size() < maxSlots) {
          ws.effects.emplace_back();
        }
        if (chosen < ws.effects.size()) {
          auto &e = ws.effects[chosen];
          const unsigned prevGen = e.generation;
          e = {};
          e.generation = prevGen + 1u;
          if (e.generation == 0u)
            e.generation = 1u;
          e.active = true;
          e.spell = rawSpell;
          e.movement.candidate = reconstruction::NoCreature;

          cs::NativeExtendedEffect ex;
          ex.kind = cs::NativeExtendedEffectKind::areaProjectile;
          ex.source = trapAttacker;
          ex.target = trapTarget;
          ex.owner = static_cast<unsigned>(trapOwner);
          ex.origin = srcCell;
          ex.aim = targetCell;
          ex.radius = (rawSpell == 62u || rawSpell == 89u) ? 3u : 2u;
          ex.damage = spellDamage;
          ex.strength = spellDamage;
          ex.remainingTicks = 48u;
          ex.pulseInterval = 1u;
          initializeType3Projectile(c, input, e.placement, e.movement.movement);
          e.extended = std::move(ex);
          spawnedWizardEffect = true;
        }
      }

      if (!spawnedWizardEffect && c.native.projectiles.size() < 64) {
        // Fallback to creature projectile pool (99 = Fire Attack, 97 = magic bolt, 93..100).
        unsigned projSpell = 97u;
        unsigned dmgKind = 1u;
        if (rawSpell >= 93u && rawSpell <= 100u) {
          projSpell = rawSpell;
          dmgKind = (rawSpell == 99u || rawSpell == 100u) ? 2u : 1u;
        } else if (rawSpell == 71u || rawSpell == 62u || rawSpell == 58u || rawSpell == 89u) {
          projSpell = 99u;
          dmgKind = 2u;
        }
        cs::NativeCreatureProjectile pr{};
        pr.active = true;
        pr.generation = static_cast<unsigned>(c.native.projectiles.size() + 1u);
        pr.spell = projSpell;
        pr.attacker = trapAttacker;
        pr.owner = trapOwner;
        pr.target = trapTarget;
        pr.damage = spellDamage;
        pr.damageKind = dmgKind;
        pr.remaining = 36u;
        pr.movement.candidate = reconstruction::NoCreature;
        input[9] = projSpell == 94u ? 16u : 28u;
        const unsigned rangeTiles =
            unsigned(game::pe32DefaultCreatureProjectileRangeTiles(projSpell));
        initializeCreatureProjectile(c, profile_, projSpell, rangeTiles, input,
                                     pr.placement, pr.movement.movement);
        c.native.projectiles.push_back(pr);
      }
    }

    // 2. Exact PE32 PoisonCharacter & Promotion (0x0056A799..0x0056A85F).
    if (targetActorSlot && *targetActorSlot < c.world.creatures.size()) {
      const auto &actor = c.world.creatures[*targetActorSlot];
      if (isLiving(actor)) {
        if (trap.poisonCharacter && *trap.poisonCharacter > 0 &&
            *targetActorSlot < c.maintenance.size()) {
          const bool undead = actor.ai.type < profile_.native.types.size() &&
                              profile_.native.types[actor.ai.type].isUndead;
          if (!undead) {
            c.maintenance[*targetActorSlot].status8d5 =
                std::min(1000u, c.maintenance[*targetActorSlot].status8d5 +
                                    static_cast<unsigned>(*trap.poisonCharacter));
          }
        }
        const auto promo = trap.pe32Promotion();
        if (promo != game::Pe32TrapPromotion::Common &&
            *targetActorSlot < c.generations.size()) {
          (void)grantPe32TrapPromotion(
              c, profile_, {*targetActorSlot, c.generations[*targetActorSlot]}, promo);
        }
      }
    }
  });
  if (terrainEdited)
    ++stats_.terrainEditsExecuted;
}

void CampaignMissionSession::applyCommand(const game::ScenarioCommandAction &cmd) {
  auto *actor = findActorMutable(cmd.commandCharacter);
  if (!actor || actor->exited)
    return;
  const auto &c = session_.continuation();
  if (actor->slot >= c.world.creatures.size() || !isLiving(c.world.creatures[actor->slot]))
    return;

  // Handle artefact drop/give mutations first.
  if (cmd.dropArtefact && !actor->artefacts.empty()) {
    const auto artId = actor->artefacts.back();
    actor->artefacts.pop_back();
    session_.mutate([&](cs::Continuation &cont) {
      cs::NativeWorldObject obj;
      obj.active = true;
      obj.objectType = static_cast<unsigned>(std::max(0, artId));
      obj.category = cs::NativeWorldObjectKind::manaArtifact;
      obj.position = cont.world.creatures[actor->slot].ai.position;
      obj.owner = -1;
      encounter::addWorldObject(cont, obj);
    });
    ++stats_.commandsIssued;
  }

  game::CreatureIntent intent;
  intent.actor = {actor->slot, actor->generation};

  if (cmd.spellToCast && *cmd.spellToCast > 0 && actor->isWizard && actor->owner == 0) {
    intent.kind = game::CreatureOrderKind::cast;
    intent.spell = static_cast<unsigned>(*cmd.spellToCast);
    if (const auto *tgt = findActor(cmd.spellTarget))
      intent.target = game::Handle{tgt->slot, tgt->generation};
    if (cmd.resolvedDestination) {
      const auto cell = config_.coordTransform.toArena(*cmd.resolvedDestination, c.world.dimensions.z);
      intent.position = game::Point{cell.x, cell.y, cell.z};
    }
    try {
      session_.command(intent);
      ++stats_.commandsIssued;
    } catch (const std::invalid_argument &) {
      // Fail-closed if wizard lacks mana/LOS/learned spell at the instant of script command.
    }
    return;
  }

  if (!cmd.targetCharacter.empty()) {
    if (const auto *tgt = findActor(cmd.targetCharacter);
        tgt && !tgt->exited && tgt->slot < c.world.creatures.size() &&
        isLiving(c.world.creatures[tgt->slot])) {
      if (actor->owner == 0) {
        intent.kind = game::CreatureOrderKind::attack;
        intent.target = game::Handle{tgt->slot, tgt->generation};
        try {
          session_.command(intent);
          ++stats_.commandsIssued;
        } catch (const std::invalid_argument &) {
        }
      } else {
        bool issued = false;
        session_.mutateWithCommands([&](cs::Continuation &cont,
                                        cs::model::OwnedCreatureCommands &commands) {
          auto &a = cont.world.creatures.at(actor->slot);
          if (isLiving(a) && tgt->slot < cont.world.creatures.size() &&
              isLiving(cont.world.creatures[tgt->slot])) {
            commands.target(a, static_cast<std::int32_t>(tgt->slot));
            issued = true;
          }
        });
        if (issued)
          ++stats_.commandsIssued;
      }
      return;
    }
  }

  std::optional<game::Point> destScript = cmd.resolvedDestination;
  if (!destScript && !cmd.destinationCharacter.empty()) {
    if (const auto *destActor = findActor(cmd.destinationCharacter))
      destScript = destActor->lastScriptPosition;
  }
  if (destScript) {
    const auto arenaGoal = config_.coordTransform.toArena(*destScript, c.world.dimensions.z);
    const auto stand = findLegalStandNear(c, c.world.creatures[actor->slot], arenaGoal,
                                          c.world.creatures[actor->slot].ai.flying != 0);
    if (stand) {
      if (actor->owner == 0) {
        intent.kind = game::CreatureOrderKind::move;
        intent.position = game::Point{stand->x, stand->y, stand->z};
        try {
          session_.command(intent);
          ++stats_.commandsIssued;
        } catch (const std::invalid_argument &) {
        }
      } else {
        bool issued = false;
        session_.mutateWithCommands([&](cs::Continuation &cont,
                                        cs::model::OwnedCreatureCommands &commands) {
          auto &a = cont.world.creatures.at(actor->slot);
          if (isLiving(a)) {
            commands.move(a, *stand);
            issued = true;
          }
        });
        if (issued)
          ++stats_.commandsIssued;
      }
    }
  }
}

void CampaignMissionSession::applyDiplomacy(const game::ScenarioDiplomacyAction &dip) {
  ++stats_.diplomacyUpdates;
  syncDiplomacyToSession();

  if (!dip.diplomacyCharacter.empty() && !dip.newArmy.empty()) {
    if (auto *actor = findActorMutable(dip.diplomacyCharacter)) {
      const int newOwner = ensureArmyOwner(dip.newArmy);
      actor->army = dip.newArmy;
      actor->owner = newOwner;
      session_.mutate([&](cs::Continuation &c) {
        if (actor->slot < c.world.creatures.size()) {
          // Never reassign the owner of an active owner-planner commander slot
          // (slot 0 player wizard or slot 1 rival planner), which would violate
          // regionalDanger->inputs.commander[owner] owner parity.
          const bool pinnedCommander =
              actor->slot == 0u ||
              (c.native.ownerPlanner && actor->slot == c.native.ownerPlanner->actor);
          if (!pinnedCommander) {
            const int prevOwner = c.world.creatures[actor->slot].ai.owner;
            c.world.creatures[actor->slot].ai.owner = newOwner;
            if (c.native.regionalDanger && prevOwner >= 0 && prevOwner < 8 &&
                prevOwner != newOwner &&
                c.native.regionalDanger->inputs.commander[static_cast<std::size_t>(prevOwner)] ==
                    int(actor->slot)) {
              c.native.regionalDanger->inputs.commander[static_cast<std::size_t>(prevOwner)] = -1;
            }
            syncMixedSummonSource(c, actor->slot);
          }
        }
      });
    }
  }
}

std::int64_t CampaignMissionSession::scaledTotalExperience() const {
  if (totalExperience_ <= 0)
    return totalExperience_;
  return static_cast<std::int64_t>(game::scaleExperienceReward(
      static_cast<std::uint64_t>(totalExperience_), profile_.difficulty));
}

std::int64_t CampaignMissionSession::maxRegionExperience() const {
  const auto diff = static_cast<std::uint32_t>(profile_.difficulty);
  std::int64_t total = 0;
  for (const auto &ev : runner_.script().events) {
    if (!ev.valid || ev.type != assets::ScenarioEventType::experience)
      continue;
    if (!game::pe32ScenarioDifficultyAllows(
            diff, ev.minimumDifficulty.value_or(-1),
            ev.maximumDifficulty.value_or(-1))) {
      continue;
    }
    const std::int32_t pts = ev.experience.experiencePoints.value_or(0);
    if (pts > 0)
      total += static_cast<std::int64_t>(pts);
  }
  return total;
}

game::Pe32CampaignRating CampaignMissionSession::pe32MissionRating() const {
  game::Pe32CampaignRating rating;
  if (outcome_ != MissionOutcome::victory)
    return rating;
  const auto clampI32 = [](std::int64_t v) -> std::int32_t {
    if (v <= 0)
      return 0;
    if (v > static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max()))
      return std::numeric_limits<std::int32_t>::max();
    return static_cast<std::int32_t>(v);
  };
  rating.recordVictory(clampI32(maxRegionExperience()),
                       clampI32(totalExperience_),
                       static_cast<std::uint32_t>(profile_.difficulty));
  return rating;
}

void CampaignMissionSession::applyExperience(const game::ScenarioExperienceAction &xp) {
  ++stats_.experienceAwards;
  totalExperience_ += xp.points;
  if (xp.points != 0) {
    rewardHistory_.push_back(
        {runner_.elapsedTicks(), MissionRewardKind::experience, xp.points,
         (xp.points > 0 ? "+" : "") + std::to_string(xp.points) + " XP"});
  }
}

void CampaignMissionSession::applyPortal(std::uint32_t eventId,
                                         const game::ScenarioPortalAction &portal) {
  ++stats_.portalsOpened;
  MissionPortal mp;
  mp.eventId = eventId;
  mp.locationName = portal.portalLocation;
  mp.countdown = portal.countdown;
  mp.open = true;
  if (portal.resolvedLocation) {
    mp.scriptPosition = *portal.resolvedLocation;
  } else if (!portal.portalCharacter.empty()) {
    if (const auto *a = findActor(portal.portalCharacter))
      mp.scriptPosition = a->lastScriptPosition;
  }
  const auto &cont = session_.continuation();
  mp.arenaPosition = config_.coordTransform.toArena(
      mp.scriptPosition, cont.world.dimensions.z);
  // Snap portal elevation to walkable ground when a legal stand exists at or
  // immediately beside the projected column so visuals and auto-exit align.
  if (!cont.world.creatures.empty()) {
    if (const auto stand = findLegalStandNear(cont, cont.world.creatures[0], mp.arenaPosition, false)) {
      const int dxy = std::max(std::abs(stand->x - mp.arenaPosition.x),
                               std::abs(stand->y - mp.arenaPosition.y));
      if (dxy <= 1)
        mp.arenaPosition = *stand;
    }
  }
  portals_.push_back(mp);
  rewardHistory_.push_back(
      {runner_.elapsedTicks(), MissionRewardKind::portalOpened,
       static_cast<std::int64_t>(eventId),
       mp.locationName.empty()
           ? std::string("Exit portal opened")
           : ("Exit portal opened at " + mp.locationName)});

  // Add an observation point at the portal so the player can see the exit portal.
  session_.mutate([&](cs::Continuation &c) {
    cs::NativeObservationPoint op;
    op.position = mp.arenaPosition;
    op.owner = 0;
    op.range = 6;
    op.permanent = true;
    op.trueSight = false;
    addObservationPoint(c, op);
  });
}

void CampaignMissionSession::applyDialogue(const game::ScenarioAction &action,
                                           const game::ScenarioDialogueAction &dlg) {
  ++stats_.dialoguesEmitted;
  const bool autoAck = !runner_.pendingDialogueEventId().has_value() ||
                       *runner_.pendingDialogueEventId() != action.eventId;
  dialogues_.push_back({action.eventId, action.tick, dlg, autoAck});
}

void CampaignMissionSession::applyAction(const game::ScenarioAction &action) {
  switch (action.type) {
  case assets::ScenarioEventType::deployment:
    applyDeployment(std::get<game::ScenarioDeploymentAction>(action.payload));
    break;
  case assets::ScenarioEventType::trap:
    applyTrap(std::get<game::ScenarioTrapAction>(action.payload));
    break;
  case assets::ScenarioEventType::command:
    applyCommand(std::get<game::ScenarioCommandAction>(action.payload));
    break;
  case assets::ScenarioEventType::diplomacy:
    applyDiplomacy(std::get<game::ScenarioDiplomacyAction>(action.payload));
    break;
  case assets::ScenarioEventType::experience:
    applyExperience(std::get<game::ScenarioExperienceAction>(action.payload));
    break;
  case assets::ScenarioEventType::portal:
    applyPortal(action.eventId, std::get<game::ScenarioPortalAction>(action.payload));
    break;
  case assets::ScenarioEventType::dialogue:
    applyDialogue(action, std::get<game::ScenarioDialogueAction>(action.payload));
    break;
  case assets::ScenarioEventType::flag:
    ++stats_.flagsSet;
    break;
  case assets::ScenarioEventType::none:
  case assets::ScenarioEventType::unknown:
    break;
  }
}

void CampaignMissionSession::syncItemsAndPortals() {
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

  // Mirror collected player world objects (e.g. keys, quest artefacts) into gainedItems_.
  for (const auto &obj : c.native.worldObjects) {
    if (obj.active) {
      knownActiveWorldObjects_.insert(obj.id);
    } else if (knownActiveWorldObjects_.erase(obj.id) > 0u && obj.objectType > 0u &&
               obj.category != cs::NativeWorldObjectKind::destructible) {
      gainedItems_.insert(static_cast<std::int32_t>(obj.objectType));
      if (auto *player = findActorMutable(config_.playerName)) {
        const auto keyId = static_cast<std::int32_t>(obj.objectType);
        if (std::find(player->artefacts.begin(), player->artefacts.end(), keyId) ==
            player->artefacts.end()) {
          player->artefacts.push_back(keyId);
        }
      }
    }
  }

  // Update cached script positions and check wizard portal entry.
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
    }
  }

  // Automatically complete portal exit when the living player wizard walks onto
  // (or immediately beside) an open MissionPortal cell.
  if (outcome_ == MissionOutcome::inProgress && !portals_.empty()) {
    const auto *player = findActor(config_.playerName);
    if (player && !player->exited && player->slot < c.world.creatures.size()) {
      const auto &a = c.world.creatures[player->slot];
      if (isLiving(a) && findOpenPortalNear(a.ai.position, 1, 2) != nullptr)
        exitActorThroughPortal(config_.playerName);
    }
  }
}

void CampaignMissionSession::updateMissionOutcome() {
  if (outcome_ != MissionOutcome::inProgress)
    return;
  const auto *player = findActor(config_.playerName);
  if (!player)
    return;
  if (player->exited) {
    outcome_ = MissionOutcome::victory;
    return;
  }
  const auto &c = session_.continuation();
  if (player->slot < c.world.creatures.size() && !isLiving(c.world.creatures[player->slot]))
    outcome_ = MissionOutcome::defeat;
}

MissionStepReport CampaignMissionSession::step(game::TickInput input) {
  MissionStepReport report;
  if (pausedForDialogue()) {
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

  // Advance active portal countdown timers once per non-paused simulation tick.
  for (auto &portal : portals_) {
    if (portal.open && portal.countdown && *portal.countdown > 0) {
      --(*portal.countdown);
      if (*portal.countdown == 0)
        portal.open = false;
    }
  }

  // 1. Advance live native simulation (Phases 1..19 & Phase 23 post-creature/spell FOW).
  report.simulationEvents = session_.step(input);
  syncItemsAndPortals();

  // 2. Phase 19 world-object doors & pre-script victory/defeat evaluation (0x0046b86d..0x0046b87f),
  //    strictly before Phase 24 EVT Script VM so same-tick state is visible to ScenarioRunner.
  if (!doors_.doors().empty()) {
    const auto doorStep = doors_.step(buildDoorActorProbes());
    applyDoorStepResult(doorStep);
  }
  updateMissionOutcome();

  // 3. Phase 24 EVT Script VM (0x0046b90b..0x0046b915): runs LAST in simulation core,
  //    immediately after creatures, spells, world objects/doors, victory check, and FOW.
  const auto worldView = buildWorldView();
  report.scenarioActions = runner_.step(worldView);
  if (!report.scenarioActions.empty()) {
    session_.batchMutate([&]() {
      for (const auto &act : report.scenarioActions)
        applyAction(act);
    });
  }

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

CampaignMissionCheckpoint CampaignMissionSession::exportCheckpoint() const {
  CampaignMissionCheckpoint cp;
  cp.simulationState = session_.exportState();
  cp.runnerSnapshot = runner_.exportSnapshot();
  cp.doorsSnapshot = game::encodeDoorSystemState(doors_);
  cp.config = config_;
  cp.actors = actors_;
  cp.armyOwners = armyOwners_;
  cp.portals = portals_;
  cp.dialogues = dialogues_;
  cp.gainedItems = gainedItems_;
  cp.awardedIngredients = awardedIngredients_;
  cp.totalExperience = totalExperience_;
  cp.outcome = outcome_;
  cp.stats = stats_;
  return cp;
}

game::Bytes CampaignMissionSession::exportCheckpointBytes() const {
  return encodeMissionCheckpoint(exportCheckpoint());
}

bool isMissionCheckpointFile(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return false;
  char magic[8]{};
  in.read(magic, 8);
  return in.gcount() == 8 && std::string_view(magic, 8) == "MNMMIS01";
}

game::CommitResult writeMissionCheckpointFile(const std::filesystem::path &path,
                                              const game::Bytes &bytes) {
  need(bytes.size() >= 8 && std::string_view(reinterpret_cast<const char *>(bytes.data()), 8) == "MNMMIS01",
       "mission checkpoint payload missing MNMMIS01 header");
  if (const auto parent = path.parent_path(); !parent.empty()) {
    std::error_code ec;
    std::filesystem::create_directories(parent, ec);
  }
  const auto tmp = path.parent_path() / (path.filename().string() + ".tmp");
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out)
      throw std::runtime_error("Failed to open mission checkpoint temp file for writing");
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.flush();
    if (!out)
      throw std::runtime_error("Failed to write mission checkpoint payload");
  }
  std::error_code ec;
  std::filesystem::rename(tmp, path, ec);
  if (ec) {
    std::filesystem::remove(tmp, ec);
    throw std::runtime_error("Failed to commit mission checkpoint file");
  }
  game::CommitResult result;
  result.durable = true;
  return result;
}

game::Bytes readMissionCheckpointFile(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  need(bool(in), "failed to open mission checkpoint file");
  in.seekg(0, std::ios::end);
  const auto size = in.tellg();
  need(size >= 8 && size <= 32 * 1024 * 1024, "mission checkpoint file size out of range");
  in.seekg(0, std::ios::beg);
  game::Bytes bytes(static_cast<std::size_t>(size));
  in.read(reinterpret_cast<char *>(bytes.data()), size);
  need(bool(in), "failed to read mission checkpoint file");
  return bytes;
}

CampaignMissionSession LoadedCampaignMission::start(unsigned seed) const {
  game::ScenarioRunner runner(script, areas, diplomacy, runnerConfig);
  auto session = CampaignMissionSession::create(profile, seed, std::move(runner), missionConfig);
  (void)session.registerScriptDoors(script, areas);
  return session;
}

CampaignMissionSession LoadedCampaignMission::resume(const game::Bytes &checkpointBytes) const {
  game::ScenarioRunner runner(script, areas, diplomacy, runnerConfig);
  return CampaignMissionSession::fromCheckpointBytes(profile, std::move(runner), checkpointBytes);
}

LoadedCampaignMission loadInstalledCampaignMission(const std::filesystem::path &installRoot,
                                                   const InstalledMissionLoadOptions &options) {
  const std::filesystem::path realmDir = installRoot / "Realms" / options.realm;
  const auto realmBytes = readFileCaseInsensitive(realmDir / (options.realm + ".cfg"));
  const auto catalogRes = assets::decodeRealmScenarioCatalog(realmBytes);
  need(std::holds_alternative<assets::RealmScenarioCatalog>(catalogRes),
       "failed to decode realm scenario catalog");
  const auto &catalog = std::get<assets::RealmScenarioCatalog>(catalogRes);

  need(options.regionId >= 0, "requested campaign region ID must be non-negative");
  const auto wantedRegionId = static_cast<std::uint32_t>(options.regionId);
  const assets::RealmScenarioRegion *region = nullptr;
  for (const auto &r : catalog.regions) {
    if (r.id == wantedRegionId) {
      region = &r;
      break;
    }
  }
  need(region != nullptr, "requested campaign region ID not found in realm catalog");

  const auto recipesRes = assets::decodeRegionRecipes(realmBytes);
  need(std::holds_alternative<std::vector<assets::RegionRecipe>>(recipesRes),
       "failed to decode realm region recipes");
  const auto &recipes = std::get<std::vector<assets::RegionRecipe>>(recipesRes);
  const assets::RegionRecipe *recipe = nullptr;
  for (const auto &rec : recipes) {
    if (rec.id == wantedRegionId) {
      recipe = &rec;
      break;
    }
  }
  need(recipe != nullptr, "requested campaign region ID not found in region recipes");

  // Resolve script file Realms/<Realm>/<Realm>Script<regionId>.CFG (case-insensitive),
  // or decode caller-provided raw EVT scriptOverrideText verbatim.
  const std::string scriptRel = options.realm + "Script" + std::to_string(options.regionId) + ".CFG";
  std::vector<std::uint8_t> scriptBytes;
  if (options.scriptOverrideText) {
    scriptBytes.reserve(options.scriptOverrideText->size());
    for (char ch : *options.scriptOverrideText)
      scriptBytes.push_back(static_cast<std::uint8_t>(static_cast<unsigned char>(ch)));
  } else {
    scriptBytes = readFileCaseInsensitive(realmDir / scriptRel);
  }
  const auto scriptRes = assets::decodeScenarioScript(scriptBytes);
  need(std::holds_alternative<assets::ScenarioScript>(scriptRes),
       "failed to decode campaign scenario script");
  const auto &script = std::get<assets::ScenarioScript>(scriptRes);

  // Build full-roster MNMBAT01 profile so any script-deployed species can spawn cleanly.
  RealmBattleRequest req;
  req.summonRoster = allCreatureSpecies();
  req.initialGuards = {}; // Campaign script deploys guards dynamically!
  req.poolCapacity = std::max(12u, std::min(32u, options.poolCapacity));
  req.startingMana = options.startingMana;
  req.difficulty = static_cast<std::uint32_t>(std::clamp(options.difficulty, 0, 3));
  req.humanPlayer = true;
  req.powerPointsOnly = true; // Authentic Chaos.exe: mana regenerates only via Places of Power, Mana Sprites & refunds.
  req.enableFullSpellbook = true;
  req.enableStrategicAI = false;
  if (options.loadCampaignWizardProfiles) {
    const auto wizRoster = resolveCampaignWizardRoster(installRoot, options.realm, wantedRegionId);
    if (wizRoster.npcWizardPaths.size() >= 2u) {
      req.wizards.push_back({wizRoster.playerWizardPath, 0u, true, true});
      for (std::size_t i = 0; i < wizRoster.npcWizardPaths.size() && req.wizards.size() < 8u; ++i) {
        req.wizards.push_back(
            {wizRoster.npcWizardPaths[i], static_cast<unsigned>(i + 1u), false, true});
      }
      // Single minimal AI guard keeps the owner planner valid while preserving
      // maximum dynamic creature/summon pool headroom for campaign scripts.
      req.initialGuards = {{10u, 1u}};
      req.poolCapacity = std::max(
          req.poolCapacity,
          std::min(32u, static_cast<unsigned>(req.wizards.size()) + 12u));
    } else {
      req.playerWizardPath = wizRoster.playerWizardPath;
      req.enemyWizardPath = wizRoster.npcWizardPaths.front();
      req.useAuthenticEnemySpellbook = true;
      req.useAuthenticPlayerSpellbook = true;
    }
  }
  req.defaultCastWindup = options.defaultCastWindup;
  if (options.talismans)
    req.talismans = *options.talismans;
  req.grantIngredients = options.grantIngredients;
  req.extraSpells = options.extraSpells;
  req.playerTalismanAssignments = options.playerTalismanAssignments;
  req.playerControlLimit = options.playerControlLimit;
  req.playerMaxHealth = options.playerMaxHealth;

  game::ScenarioAreaIndex areas;
  int scriptW = 0;
  int scriptH = 0;
  Profile profile;
  std::string terrainSpriteDir;

  if (options.stitchFullRegion) {
    req.realm = options.realm;
    req.regionId = wantedRegionId;
    req.regionSeed = options.regionSeed;
    const auto battleBytes = loadRealmBattleInputs(installRoot, req);
    profile = decodeInputs(battleBytes);
    need(profile.regionPlan.has_value(), "stitched campaign mission missing region plan");

    // Index all placed section .evt files using exact solved (column, row, rotation).
    const auto bundle = loadInstalledRegionBundle(installRoot, options.realm, wantedRegionId, true);
    terrainSpriteDir = bundle.spriteDirRel;
    const auto sectionAssets = decodeRegionSectionAssets(
        bundle.sectionMapBytes, bundle.sectionMpsBytes, bundle.sectionEvtBytes);
    areas = buildStitchedEvtAreas(*profile.regionPlan, *recipe, sectionAssets);
    scriptW = profile.initial.world.dimensions.x;
    scriptH = profile.initial.world.dimensions.y;
  } else {
    // Legacy single-section fallback with proportional EVT coordinate projection.
    std::string sectionDirName = "Forest";
    std::string sectionPrefix = recipe->prefix.empty() ? "CFsec" : recipe->prefix;
    const std::string mapPathNorm = normalizePathSlashes(recipe->path);
    if (!mapPathNorm.empty()) {
      const auto slash = mapPathNorm.rfind('/');
      sectionDirName = slash == std::string::npos ? mapPathNorm : mapPathNorm.substr(slash + 1);
    }
    terrainSpriteDir = normalizePathSlashes(
        recipe->spritePath.empty() ? ("Realms/" + options.realm + "/" + sectionDirName)
                                   : recipe->spritePath);
    std::string battleSection = sectionPrefix + "01";
    const std::filesystem::path sectionDir = realmDir / sectionDirName;
    if (!std::filesystem::exists(sectionDir / (battleSection + ".map"))) {
      battleSection = sectionPrefix + "00";
    }

    int maxCol = std::max(0, static_cast<int>(recipe->columns) - 1);
    int maxRow = std::max(0, static_cast<int>(recipe->rows) - 1);
    for (const auto &spec : recipe->specific) {
      if (spec.column < 0 || spec.row < 0)
        continue;
      maxCol = std::max(maxCol, spec.column);
      maxRow = std::max(maxRow, spec.row);
      const std::string secStr =
          (spec.section < 10 ? "0" : "") + std::to_string(spec.section);
      const std::filesystem::path evtPath = sectionDir / (sectionPrefix + secStr + ".evt");
      if (std::filesystem::exists(evtPath)) {
        const auto evtBytes = readFileCaseInsensitive(evtPath);
        const auto evtRes = assets::decodeEvt(evtBytes);
        if (std::holds_alternative<assets::EvtAsset>(evtRes)) {
          areas.addEvtAsset(std::get<assets::EvtAsset>(evtRes),
                            {spec.column * 20, spec.row * 20, 0},
                            spec.rotation < 0 ? 0 : spec.rotation, 20, 20);
        }
      }
    }

    req.realm = options.realm + "/" + sectionDirName;
    req.section = battleSection;
    const auto battleBytes = loadRealmBattleInputs(installRoot, req);
    profile = decodeInputs(battleBytes);
    scriptW = (maxCol + 1) * 20;
    scriptH = (maxRow + 1) * 20;
  }

  // Ensure the player wizard's visual ANI name matches the ANI actually decoded
  // into profile.native.animation[0] (e.g. Greek Wizard3.ani / Medieval Wizard5.ani)
  // so SceneSession continuations never mismatch against Wizard1.ani.
  if (!profile.native.animation.empty()) {
    const auto &rawSprite = profile.native.animation[0].spriteName;
    std::string sprName;
    for (char ch : rawSprite) {
      if (ch == '\0')
        break;
      sprName.push_back(ch);
    }
    const std::string sprLow = asciiLower(trim(sprName));
    std::string simAnimBase;
    if (sprLow == "wizard3.spr")
      simAnimBase = "Wizard3";
    else if (sprLow == "wizard5.spr")
      simAnimBase = "Wizard5";
    if (!simAnimBase.empty() && eqIgnoreCase(profile.wizardAnimFiles[0], "Wizard1")) {
      profile.wizardAnimFiles[0] = simAnimBase;
      if (!profile.allWizardAnimFiles.empty() &&
          eqIgnoreCase(profile.allWizardAnimFiles[0], "Wizard1")) {
        profile.allWizardAnimFiles[0] = simAnimBase;
      }
    }
  }

  LoadedCampaignMission loaded;
  loaded.profile = std::move(profile);
  loaded.script = script;
  loaded.areas = std::move(areas);
  loaded.diplomacy = game::ScenarioDiplomacyState::fromRegion(*region);
  loaded.runnerConfig.difficulty = options.difficulty;
  loaded.runnerConfig.autoCompleteDialogue = options.autoCompleteDialogue;
  loaded.realm = options.realm;
  loaded.regionId = options.regionId;
  loaded.difficulty = options.difficulty;
  loaded.regionName = region->name.empty() ? ("Region " + std::to_string(region->id)) : region->name;
  loaded.scriptPath = scriptRel;
  loaded.terrainSpriteDir = std::move(terrainSpriteDir);

  loaded.missionConfig.startEnemyWizardDormant = options.startEnemyWizardDormant;
  loaded.missionConfig.pauseSimulationOnDialogue = !options.autoCompleteDialogue;
  {
    const std::filesystem::path doorsCfgPath = installRoot / "CFG" / "doors.cfg";
    if (std::filesystem::exists(doorsCfgPath)) {
      try {
        const auto doorBytes = readFileCaseInsensitive(doorsCfgPath);
        const auto doorRes = assets::decodeDoorConfigCatalog(doorBytes);
        if (std::holds_alternative<assets::DoorConfigCatalog>(doorRes)) {
          loaded.missionConfig.doorCatalog =
              game::buildDoorCatalog(std::get<assets::DoorConfigCatalog>(doorRes));
        }
      } catch (...) {
        // Fall back to canonical installed door catalog.
      }
    }
  }
  if (!region->armies.empty()) {
    // Prefer "Cornelius", then first non-NULL controlCode==0 army, else Army_0.
    const assets::RealmArmy *playerArmy = nullptr;
    for (const auto &a : region->armies) {
      if (eqIgnoreCase(a.name, "Cornelius")) {
        playerArmy = &a;
        break;
      }
    }
    if (!playerArmy) {
      for (const auto &a : region->armies) {
        if (a.controlCode == 0 && !eqIgnoreCase(a.name, "NULL")) {
          playerArmy = &a;
          break;
        }
      }
    }
    if (!playerArmy)
      playerArmy = &region->armies[0];
    loaded.missionConfig.playerName = playerArmy->name;
    loaded.missionConfig.playerArmy = playerArmy->name;

    // Pick slot 1 rival army: prefer the decoded slot-1 WZD name when present in
    // region->armies, else the first non-player/non-Wandering/non-NULL army.
    std::string chosenRival;
    if (loaded.profile.allWizardNames.size() > 1u) {
      const auto &w1Name = loaded.profile.allWizardNames[1];
      for (const auto &a : region->armies) {
        if (eqIgnoreCase(a.name, w1Name)) {
          chosenRival = a.name;
          break;
        }
      }
    }
    if (chosenRival.empty()) {
      for (const auto &a : region->armies) {
        if (!eqIgnoreCase(a.name, playerArmy->name) &&
            !eqIgnoreCase(a.name, "Wandering") &&
            !eqIgnoreCase(a.name, "NULL")) {
          chosenRival = a.name;
          break;
        }
      }
    }
    if (!chosenRival.empty()) {
      loaded.missionConfig.rivalName = chosenRival;
      loaded.missionConfig.rivalArmy = chosenRival;
    }
  }
  if (options.stitchFullRegion) {
    // Exact 1:1 stitched region coordinates (identity transform).
    loaded.missionConfig.coordTransform = {};
  } else {
    loaded.missionConfig.coordTransform.scriptWidth = scriptW;
    loaded.missionConfig.coordTransform.scriptHeight = scriptH;
    loaded.missionConfig.coordTransform.arenaWidth = loaded.profile.initial.world.dimensions.x;
    loaded.missionConfig.coordTransform.arenaHeight = loaded.profile.initial.world.dimensions.y;
  }

  return loaded;
}

CampaignMissionSession::OriginalBattleImportReport
CampaignMissionSession::applyOriginalSavedWorld(
    const assets::SavedWorld &savedWorld,
    const assets::SavedCampaignProgress &savedCampaign) {
  OriginalBattleImportReport report;
  report.realm = savedCampaign.realmName;
  report.regionId = savedCampaign.activeBattleRegionId
                        ? static_cast<std::int32_t>(*savedCampaign.activeBattleRegionId)
                        : 1;
  report.mapPath = savedWorld.mapPath.empty()
                       ? savedCampaign.activeBattleMapPath.value_or(std::string{})
                       : savedWorld.mapPath;
  report.prngSeed = savedCampaign.activeBattlePrngSeed.value_or(17u);

  // 1. Hydrate ScenarioRunner campaign flags (0..59) and completed regions (1..36).
  if (savedCampaign.scriptState.populated) {
    for (std::uint32_t flagId : savedCampaign.scriptState.activeFlags) {
      if (flagId < 60u) {
        runner_.setFlag(static_cast<std::int32_t>(flagId), true);
        ++report.restoredFlags;
      }
    }
    for (std::uint32_t regFlag : savedCampaign.scriptState.completedRegionFlags) {
      if (regFlag < 44u) {
        config_.completedRegions.insert(static_cast<std::int32_t>(regFlag + 1u));
        ++report.restoredCompletedRegions;
      }
    }
  }

  // 2. Build PE32 army slot -> native owner (0..7) and army name mappings.
  std::map<std::int32_t, int> pe32OwnerToNative;
  std::map<std::int32_t, std::string> pe32OwnerName;
  for (const auto &slot : savedWorld.stateSlots) {
    const std::int32_t peOwner = static_cast<std::int32_t>(slot.slot);
    std::string armyName = slot.name;
    if (armyName.empty())
      armyName = (slot.isHuman || slot.slot == 0u) ? config_.playerArmy
                                                   : ("Army_" + std::to_string(slot.slot));
    pe32OwnerName[peOwner] = armyName;
    if (slot.isHuman || slot.slot == 0u || eqIgnoreCase(armyName, config_.playerArmy) ||
        eqIgnoreCase(armyName, config_.playerName)) {
      pe32OwnerToNative[peOwner] = 0;
    } else {
      pe32OwnerToNative[peOwner] = ensureArmyOwner(armyName);
    }
  }
  auto resolveNativeOwner = [&](std::int32_t peOwner, std::string &armyOut) -> int {
    if (const auto nameIt = pe32OwnerName.find(peOwner); nameIt != pe32OwnerName.end())
      armyOut = nameIt->second;
    else if (peOwner == 0)
      armyOut = config_.playerArmy;
    else
      armyOut = "Wandering";
    if (const auto it = pe32OwnerToNative.find(peOwner); it != pe32OwnerToNative.end())
      return it->second;
    if (peOwner == 0)
      return 0;
    return ensureArmyOwner(armyOut);
  };

  // 3. Correlate ScriptState character roster entries by PE32 creatureId.
  std::map<std::int32_t, const assets::SavedScriptCharacter *> scriptCharById;
  if (savedCampaign.scriptState.populated) {
    for (const auto &ch : savedCampaign.scriptState.characters) {
      if (ch.creatureId >= 0 && !ch.name.empty())
        scriptCharById[ch.creatureId] = &ch;
    }
  }

  auto isWizardSpecies = [](std::uint32_t sp) {
    return sp == 0u || sp == 24u || sp == 25u || sp == 26u;
  };
  auto facingToDir8 = [](std::int32_t deg) -> unsigned {
    const int norm = ((deg % 360) + 360) % 360;
    return static_cast<unsigned>((norm + 22) / 45) & 7u;
  };

  std::vector<MissionActorBinding> newBindings;

  session_.mutateWithCommands([&](cs::Continuation &c,
                                  cs::model::OwnedCreatureCommands &commands) {
    const unsigned firstCreatureSlot =
        (c.native.wizards && !c.native.wizards->controllers.empty())
            ? unsigned(c.native.wizards->controllers.size())
            : 2u;
    cs::NativeCreatureGeometry geom(c, profile_.native);

    // Clear any initially spawned creatures (>= firstCreatureSlot) and make non-player
    // wizard controllers dormant so only living PE32 actors appear on the map.
    auto isReservedOwnerPlannerSlot = [&](unsigned s) {
      if (!c.native.ownerPlanner)
        return false;
      const auto &primary = *c.native.ownerPlanner;
      if (primary.actor == s)
        return true;
      return std::find(primary.members.begin(), primary.members.end(), s) !=
             primary.members.end();
    };
    for (unsigned s = 1u; s < c.world.creatures.size(); ++s) {
      auto &actor = c.world.creatures[s];
      if (actor.ai.active)
        geom.reserve(actor, actor.ai.position, false);
      actor.ai.active = false;
      actor.ai.health = 0;
      if (s >= firstCreatureSlot) {
        if (c.native.wizards && s < c.native.wizards->usedSummonSlots.size())
          c.native.wizards->usedSummonSlots[s] = 0u;
        syncMixedSummonSource(c, s);
      }
    }

    const auto dims = c.world.dimensions;
    auto toArenaTarget = [&](const assets::SavedWorldCreature &sc) -> cs::model::Cell {
      const game::Point scriptPos{
          std::clamp(sc.tileX, 0, std::max(0, dims.x - 1)),
          std::clamp(sc.tileY, 0, std::max(0, dims.y - 1)),
          std::clamp(sc.tileZ, 0, std::max(0, dims.z - 1)),
      };
      return config_.coordTransform.toArena(scriptPos, dims.z);
    };

    bool playerWizardPlaced = false;
    std::set<unsigned> usedWizardSlots;

    // First pass: place living wizards (ensuring player wizard lands in slot 0).
    for (const auto &sc : savedWorld.creatures) {
      if (!isWizardSpecies(sc.speciesId))
        continue;
      if (sc.health <= 0) {
        ++report.skippedDeadCreatures;
        continue;
      }
      std::string armyName;
      const int nativeOwner = resolveNativeOwner(sc.owner, armyName);
      unsigned chosenSlot = UINT32_MAX;
      if (!playerWizardPlaced && nativeOwner == 0) {
        chosenSlot = 0u;
        playerWizardPlaced = true;
      } else if (c.native.wizards) {
        for (const auto &ctrl : c.native.wizards->controllers) {
          if (ctrl.actor > 0u && ctrl.actor < c.world.creatures.size() &&
              !usedWizardSlots.count(ctrl.actor) &&
              c.world.creatures[ctrl.actor].ai.owner == nativeOwner) {
            chosenSlot = ctrl.actor;
            break;
          }
        }
        if (chosenSlot == UINT32_MAX) {
          for (unsigned s = firstCreatureSlot; s < c.world.creatures.size(); ++s) {
            if (!c.world.creatures[s].ai.active) {
              chosenSlot = s;
              break;
            }
          }
        }
      }
      if (chosenSlot == UINT32_MAX || chosenSlot >= c.world.creatures.size()) {
        ++report.skippedUnplacedCreatures;
        continue;
      }
      usedWizardSlots.insert(chosenSlot);

      auto &actor = c.world.creatures[chosenSlot];
      if (actor.ai.active)
        geom.reserve(actor, actor.ai.position, false);

      if (chosenSlot > 0u) {
        const auto &wizTemplate = c.world.creatures[0];
        const auto &wizDef = profile_.native.types.at(0);
        actor.ai.slot = chosenSlot;
        actor.ai.owner = nativeOwner;
        actor.ai.type = 0;
        actor.ai.kind = 0;
        actor.width = static_cast<unsigned>(wizDef.width);
        actor.height = static_cast<unsigned>(wizDef.height);
        actor.movementKind = static_cast<unsigned>(wizDef.movementKind);
        actor.aimXY = actor.width == 1 ? 16 : 32;
        actor.aimZ = int(actor.height) * 8;
        actor.flag104 = wizTemplate.flag104;
        actor.formCapability = wizTemplate.formCapability;
        actor.block723 = wizTemplate.block723;
        actor.rangedDistance = wizTemplate.rangedDistance;
        actor.specialVision = 0u;
        actor.ai.flying = 0;
        actor.ai.physical = 1;
        actor.ai.ranged = wizTemplate.ai.ranged;
        actor.ai.bravery = wizTemplate.ai.bravery;
        actor.ai.hth = wizTemplate.ai.hth;
        actor.ai.enemyRadius = wizTemplate.ai.enemyRadius;
        actor.ai.allyRadius = wizTemplate.ai.allyRadius;
        actor.ai.retaliateThreshold = wizTemplate.ai.retaliateThreshold;
      } else {
        actor.ai.owner = 0;
      }

      // Preserve immutable profile maximumHealth on wizard controller slots (validateNativeWizardConfiguration).
      const unsigned maxHp = std::max(1u, actor.ai.maximumHealth);
      resetCombatSlot(c, chosenSlot, maxHp);
      actor.ai.health = std::clamp(static_cast<unsigned>(sc.health), 1u, maxHp);

      if (c.native.wizards && chosenSlot < c.native.wizards->admission.resource.size()) {
        unsigned maxMana = 0u;
        for (const auto &ctrl : c.native.wizards->controllers) {
          if (ctrl.actor == chosenSlot) {
            maxMana = ctrl.maximumMana;
            break;
          }
        }
        const unsigned capFp8 =
            maxMana > 0u ? (maxMana * 256u) : static_cast<unsigned>(std::max(0, sc.manaFp8));
        const unsigned manaFp8 =
            std::min(static_cast<unsigned>(std::max(0, sc.manaFp8)), capFp8);
        c.native.wizards->admission.resource[chosenSlot] = manaFp8;
        if (chosenSlot == 0u) {
          report.playerManaFp8 = static_cast<std::int32_t>(manaFp8);
          report.playerMaxMana = static_cast<std::int32_t>(
              sc.maxMana > 0 ? sc.maxMana : static_cast<std::int32_t>(maxMana));
        }
      }

      const auto targetCell = toArenaTarget(sc);
      const auto stand = findLegalStandNear(c, actor, targetCell, false);
      if (!stand) {
        actor.ai.active = false;
        actor.ai.health = 0;
        ++report.skippedUnplacedCreatures;
        continue;
      }
      actor.ai.active = true;
      actor.ai.position = *stand;
      actor.ai.home = *stand;
      actor.destination = *stand;
      actor.chosenDestination = *stand;
      if (chosenSlot < c.execution.size())
        c.execution[chosenSlot].roamHome = *stand;
      geom.snap(actor, *stand);
      geom.reserve(actor, *stand, true);
      if (chosenSlot < c.native.animation.size())
        c.native.animation[chosenSlot] = {};
      commands.reset(actor);

      const unsigned dir8 = facingToDir8(sc.facing);
      if (chosenSlot < c.actions.motion.size())
        c.actions.motion[chosenSlot].direction = dir8;
      if (c.native.wizards && chosenSlot < c.native.wizards->admission.direction.size())
        c.native.wizards->admission.direction[chosenSlot] = dir8;

      if (chosenSlot == 0u) {
        report.playerHealth = static_cast<std::int32_t>(actor.ai.health);
        report.playerMaxHealth = static_cast<std::int32_t>(actor.ai.maximumHealth);
      }
      ++report.restoredWizards;

      std::string actorName;
      if (const auto it = scriptCharById.find(static_cast<std::int32_t>(sc.creatureId));
          it != scriptCharById.end()) {
        actorName = it->second->name;
      } else if (chosenSlot == 0u) {
        actorName = savedCampaign.playerWizard.name.empty() ? config_.playerName
                                                            : savedCampaign.playerWizard.name;
      } else {
        actorName = armyName.empty() ? ("SavedWizard_" + std::to_string(sc.creatureId)) : armyName;
      }

      MissionActorBinding b;
      b.name = std::move(actorName);
      b.army = armyName.empty() ? config_.playerArmy : armyName;
      b.slot = chosenSlot;
      b.generation = chosenSlot < c.generations.size() ? c.generations[chosenSlot] : 1u;
      b.owner = nativeOwner;
      b.speciesId = 0;
      b.isWizard = true;
      b.keyCharacter = (chosenSlot == 0u);
      b.lastArenaPosition = *stand;
      b.lastScriptPosition = {sc.tileX, sc.tileY, sc.tileZ};
      newBindings.push_back(std::move(b));
    }

    // Second pass: place all living non-wizard creatures (species 1..23).
    for (const auto &sc : savedWorld.creatures) {
      if (isWizardSpecies(sc.speciesId))
        continue;
      if (sc.health <= 0) {
        ++report.skippedDeadCreatures;
        continue;
      }
      const auto spIt = profile_.dynamicSpecies.find(sc.speciesId);
      if (spIt == profile_.dynamicSpecies.end()) {
        ++report.skippedUnplacedCreatures;
        continue;
      }
      unsigned chosenSlot = UINT32_MAX;
      for (unsigned s = firstCreatureSlot; s < c.world.creatures.size(); ++s) {
        const bool isDynamicSummonSlot =
            !c.native.worldSummonGenerations ||
            (s < c.native.worldSummonGenerations->size() &&
             (*c.native.worldSummonGenerations)[s] != 0u);
        if (isDynamicSummonSlot && !c.world.creatures[s].ai.active &&
            !isReservedOwnerPlannerSlot(s)) {
          chosenSlot = s;
          break;
        }
      }
      if (chosenSlot == UINT32_MAX) {
        ++report.skippedUnplacedCreatures;
        continue;
      }

      std::string armyName;
      const int nativeOwner = resolveNativeOwner(sc.owner, armyName);
      const auto &sp = spIt->second;
      auto &actor = c.world.creatures[chosenSlot];
      if (chosenSlot < c.generations.size())
        ++c.generations[chosenSlot];
      const std::uint32_t chosenGen =
          chosenSlot < c.generations.size() ? c.generations[chosenSlot] : 1u;

      applyLoadedSpeciesToActor(c, chosenSlot, nativeOwner, sp);
      if (c.native.ownerVisibility &&
          chosenSlot < c.native.ownerVisibility->definitions.size()) {
        c.native.ownerVisibility->definitions[chosenSlot] = sp.sight;
        const auto &sharing = c.native.ownerVisibility->sharing;
        const unsigned actorOwner = static_cast<unsigned>(nativeOwner);
        for (unsigned observer = 0; observer < 8u; ++observer) {
          actor.ai.visible[observer] =
              (observer == actorOwner ||
               (c.world.relation[actorOwner][observer] &&
                sharing[actorOwner][observer]))
                  ? 30
                  : 0;
        }
      }
      resetCombatSlot(c, chosenSlot, sp.maximumHealth);
      // Dynamic summon slots preserve a.ai.maximumHealth == sp.maximumHealth.
      actor.ai.health = std::clamp(static_cast<unsigned>(sc.health), 1u, actor.ai.maximumHealth);

      const auto targetCell = toArenaTarget(sc);
      const auto stand = findLegalStandNear(c, actor, targetCell, actor.ai.flying != 0);
      if (!stand) {
        actor.ai.active = false;
        actor.ai.health = 0;
        ++report.skippedUnplacedCreatures;
        continue;
      }
      actor.ai.active = true;
      actor.ai.position = *stand;
      actor.ai.home = *stand;
      actor.destination = *stand;
      actor.chosenDestination = *stand;
      if (chosenSlot < c.execution.size())
        c.execution[chosenSlot].roamHome = *stand;
      geom.snap(actor, *stand);
      geom.reserve(actor, *stand, true);
      if (chosenSlot < c.native.animation.size())
        c.native.animation[chosenSlot] = {};
      commands.reset(actor);

      const unsigned dir8 = facingToDir8(sc.facing);
      if (chosenSlot < c.actions.motion.size())
        c.actions.motion[chosenSlot].direction = dir8;
      if (c.native.wizards && chosenSlot < c.native.wizards->admission.direction.size())
        c.native.wizards->admission.direction[chosenSlot] = dir8;

      const bool plannerSummonEligible =
          cs::isOrdinaryCombatType(actor.ai.type) && actor.ai.kind == 1;
      if (plannerSummonEligible) {
        if (c.native.worldSummonGenerations && chosenSlot < c.native.worldSummonGenerations->size())
          (*c.native.worldSummonGenerations)[chosenSlot] = chosenGen;
        if (c.native.wizards && chosenSlot < c.native.wizards->usedSummonSlots.size())
          c.native.wizards->usedSummonSlots[chosenSlot] = 1u;
        syncMixedSummonSource(c, chosenSlot);
      } else {
        if (c.native.worldSummonGenerations && chosenSlot < c.native.worldSummonGenerations->size())
          (*c.native.worldSummonGenerations)[chosenSlot] = 0u;
        if (c.native.wizards && chosenSlot < c.native.wizards->usedSummonSlots.size())
          c.native.wizards->usedSummonSlots[chosenSlot] = 0u;
        syncMixedSummonSource(c, chosenSlot);
      }
      ++report.restoredCreatures;

      std::string actorName;
      if (const auto it = scriptCharById.find(static_cast<std::int32_t>(sc.creatureId));
          it != scriptCharById.end()) {
        actorName = it->second->name;
      } else {
        actorName = "SavedCreature_" + std::to_string(sc.creatureId);
      }

      MissionActorBinding b;
      b.name = std::move(actorName);
      b.army = armyName.empty() ? "Wandering" : armyName;
      b.slot = chosenSlot;
      b.generation = chosenGen;
      b.owner = nativeOwner;
      b.speciesId = static_cast<std::int32_t>(sc.speciesId);
      b.isWizard = false;
      b.lastArenaPosition = *stand;
      b.lastScriptPosition = {sc.tileX, sc.tileY, sc.tileZ};
      newBindings.push_back(std::move(b));
    }
  });

  if (!newBindings.empty())
    actors_ = std::move(newBindings);
  syncDiplomacyToSession();
  updateMissionOutcome();
  return report;
}

game::Bytes importOriginalBattleCheckpoint(
    const std::filesystem::path &installRoot,
    const assets::SavedCampaignProgress &savedCampaign,
    const assets::SavedWorld &savedWorld,
    const InstalledMissionLoadOptions &baseOptions,
    CampaignMissionSession::OriginalBattleImportReport *report) {
  InstalledMissionLoadOptions opts = baseOptions;
  if (!savedCampaign.realmName.empty())
    opts.realm = savedCampaign.realmName;
  if (savedCampaign.activeBattleRegionId && *savedCampaign.activeBattleRegionId >= 1u &&
      *savedCampaign.activeBattleRegionId <= 16u) {
    opts.regionId = static_cast<std::int32_t>(*savedCampaign.activeBattleRegionId);
  }
  opts.difficulty = static_cast<std::int32_t>(std::clamp(savedCampaign.difficulty, 0u, 3u));
  const unsigned prngSeed = savedCampaign.activeBattlePrngSeed.value_or(opts.seed ? opts.seed : 17u);
  opts.seed = prngSeed ? prngSeed : 17u;

  unsigned livingCount = 0u;
  for (const auto &sc : savedWorld.creatures) {
    if (sc.health > 0)
      ++livingCount;
  }
  opts.poolCapacity = std::clamp(std::max({opts.poolCapacity, 24u, livingCount + 8u}), 24u, 128u);

  if (savedCampaign.playerWizard.maxMana > 0) {
    opts.startingMana =
        static_cast<unsigned>(std::clamp(savedCampaign.playerWizard.maxMana, 1, 200));
  }
  if (!opts.talismans.has_value()) {
    opts.talismans = {
        std::clamp(savedCampaign.playerWizard.talismanCounts[0], 1u, 7u),
        std::clamp(savedCampaign.playerWizard.talismanCounts[1], 1u, 7u),
        std::clamp(savedCampaign.playerWizard.talismanCounts[2], 1u, 7u),
    };
  }
  if (opts.grantIngredients.empty()) {
    for (std::uint32_t ing : savedCampaign.playerWizard.ingredients) {
      if (ing < 21u)
        opts.grantIngredients.push_back(ing);
    }
  }
  if (opts.extraSpells.empty()) {
    for (std::uint32_t sp : savedCampaign.playerWizard.unlockedSpells) {
      if (sp > 23u && sp <= 103u)
        opts.extraSpells.push_back(sp);
    }
  }
  if (!opts.playerTalismanAssignments.has_value() && savedCampaign.spellbox.populated) {
    std::array<int, 63> slots{};
    slots.fill(-1);
    for (const auto &a : savedCampaign.spellbox.assignments) {
      if (a.alignment < 3u && a.slot < 21u && a.ingredientId < 21u)
        slots[a.alignment * 21u + a.slot] = static_cast<int>(a.ingredientId);
    }
    opts.playerTalismanAssignments = slots;
  }
  if (opts.playerControlLimit == 0u && savedCampaign.playerWizard.controlLimit > 0) {
    opts.playerControlLimit =
        static_cast<unsigned>(std::clamp(savedCampaign.playerWizard.controlLimit, 1, 40));
  }
  if (opts.playerMaxHealth == 0u && savedCampaign.playerWizard.maxHealth > 0) {
    opts.playerMaxHealth =
        static_cast<unsigned>(std::clamp(savedCampaign.playerWizard.maxHealth, 1, 800));
  }

  auto loaded = loadInstalledCampaignMission(installRoot, opts);
  auto session = loaded.start(opts.seed);
  auto rep = session.applyOriginalSavedWorld(savedWorld, savedCampaign);
  rep.realm = loaded.realm;
  rep.regionId = loaded.regionId;
  if (report)
    *report = std::move(rep);
  return session.exportCheckpointBytes();
}

} // namespace mnm::encounter
