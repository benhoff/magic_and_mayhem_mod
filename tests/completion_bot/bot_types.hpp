#pragma once

#include "../../apps/command-session/native_geometry.hpp"
#include "../../apps/native-encounter/campaign_mission.hpp"
#include "../../apps/native-encounter/encounter.hpp"
#include "../../assets/persistence.hpp"
#include "../../assets/save_world.hpp"
#include "../oracle_tape_recorder.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mnm::completion_bot {

namespace cs = mnm::command_session;
namespace enc = mnm::encounter;
namespace fs = std::filesystem;
namespace game = mnm::game;

inline std::string toLower(std::string_view sv) {
  std::string out(sv);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

inline bool iequals(std::string_view a, std::string_view b) {
  return toLower(a) == toLower(b);
}

struct RegionSpec {
  std::string realm;
  std::int32_t regionId = 1;
  std::int32_t globalId = 1;
};

inline std::vector<RegionSpec> all37Regions() {
  std::vector<RegionSpec> out;
  std::int32_t gid = 1;
  for (std::int32_t r = 1; r <= 9; ++r)
    out.push_back({"Celtic", r, gid++});
  for (std::int32_t r = 1; r <= 12; ++r)
    out.push_back({"Greek", r, gid++});
  for (std::int32_t r = 1; r <= 16; ++r)
    out.push_back({"Medieval", r, gid++});
  return out;
}

inline bool isDifficultyAllowed(const assets::ScenarioEvent &ev, std::int32_t difficulty) {
  if (ev.minimumDifficulty && difficulty < *ev.minimumDifficulty)
    return false;
  if (ev.maximumDifficulty && difficulty > *ev.maximumDifficulty)
    return false;
  return true;
}

inline bool isLiving(const cs::model::AutonomousCreature &a) {
  return a.ai.active && a.ai.health > 0u;
}

inline int chebDistXY(cs::model::Cell a, cs::model::Cell b, cs::model::Extent dims) {
  int dx = std::abs(a.x - b.x);
  int dy = std::abs(a.y - b.y);
  if (dims.x > 0)
    dx = std::min(dx, dims.x - dx);
  if (dims.y > 0)
    dy = std::min(dy, dims.y - dy);
  return std::max(dx, dy);
}

inline int dist3D(cs::model::Cell a, cs::model::Cell b, cs::model::Extent dims) {
  return std::max(chebDistXY(a, b, dims), std::abs(a.z - b.z));
}

enum class BotEra : std::uint8_t {
  Fresh = 0,
  SavCeltic = 1,
  SavGreek = 2,
  SavMedieval = 3,
};

inline const char *botEraName(BotEra era) {
  switch (era) {
  case BotEra::Fresh: return "Fresh";
  case BotEra::SavCeltic: return "SavCeltic";
  case BotEra::SavGreek: return "SavGreek";
  case BotEra::SavMedieval: return "SavMedieval";
  }
  return "Unknown";
}

// Explicit era/archetype policy knobs (replaces coupled global heuristic constants
// and powers orthogonal Checkpoint-and-Branch Search tactical arms).
struct BotPolicy {
  std::string armName = "baseline";
  BotEra era = BotEra::Fresh;

  // PoP selection & recharge economy
  unsigned popPreferenceRank = 0u;       // 0 = best-scored PoP, 1 = 2nd-best, 2 = farthest safe
  bool preferFarthestSafePoP = false;
  int extraCliffPenalty = 0;             // Penalize PoPs with |pp.z - wiz.z| >= 2
  unsigned rechargeLowOverride = 0u;     // 0 = default era curve
  unsigned rechargeHighPct = 0u;         // 0 = default era curve, else % of maxMana
  bool proactivePoPHarasserClear = false;
  bool conserveManaForOpenPortal = false;

  // Survival, bodyguard & kiting invariants
  bool emergencyBodyguard = false;       // Summon cheap blocker / Subversion when combatSummons empty
  int emergencyBodyguardDist = 5;
  bool kiteBehindSummons = false;        // Keep summons between fragile Cornelius and melee threats
  int kiteStandOffDist = 5;
  bool preferCheapBodyguardSpell = false;// Prefer Hellhound(8)/Goblin(19)/Zombie(14) first
  bool aggressiveSiegePush = false;      // Suspend passive siege earlier to press spells/summons
  bool disableCommanderSiege = false;    // Fight directly / kite instead of camping PoP siege
  unsigned selfCureUrgentPct = 0u;       // 0 = default, else self-cure threshold %

  // Escort & ally survival invariants
  unsigned escortCureManaReserve = 0u;   // Reserve mana for Cure(41) when allied KeyCharacters exist
  bool prioritizeEscortHealing = false;  // Tighter ally heal threshold & intercept priority
  bool breakPoPBlockerDeadlock = true;   // Clear weak PoP blocker even when ally is hurt

  // Structural capabilities
  bool enableTerrainUnlockGraph = false;  // Pull DESTRUCTION/COLLAPSE traps when goal unreachable
  bool enableStaticTerrainBfsFallback = false; // Ignore transient creature occupancy in chokepoints
  bool enableRoofAwareFlight = false;     // Walk to open sky before Ornithopter takeoff
  unsigned ledgeSwitchControlReserve = 0u; // Reserve controlLimit headroom for elevated ledge switches
  bool prioritizeSwitchesOverCombat = false;
  bool forceSkipOptionalTraps = false;

  // Era-tuned tactical invariants (strictly opt-in on search arms so Arm 0 stays 100% pure baseline)
  bool savSlowPoPPatience = false;        // 220t chargeLimit + +1 mp proof (prevents false ms_0.sav PoP blacklisting)
  bool clearLocalThreatsBeforeSiege = false; // Clear hostiles within d<=14 before sending summons to distant boss
  bool safeFarWizardAllyThreshold = false;// Don't hike >16 tiles off PoP for >48%-HP self-healing wizard ally
  bool popSniperClearHarasser = false;    // Snipe PoP harassers (d<=10) from the PoP + allow summon when summons==0
  bool overlordFlyKite = false;           // Reserve flight/teleport mana & kite 18+ tiles from >=5000-HP Overlord
  bool celticZombieDiscipline = false;    // Never walk solo into melee; summon Zombie(14) if empty else retreat + Food<85%
  unsigned savSurvivalManaReserve = 0u;   // Reserve mana for Cure/Ornithopter on glass-cannon ms_0.sav wizards
  unsigned maxRechargeTicks = 0u;         // Exit slow-PoP recharge once >= maxRechargeTicks & banked floor mana
  bool skipImmuneBossCasts = false;       // Hold direct damage casts while enemy wizard has Magic Immunity (mitigation90 > 0)
  bool flyToRechargePoP = false;          // Cast Ornithopter(84) to fly over walls/harassers straight to recharge PoP
  bool conserveManaUntilBoss = false;     // On 0-PoP sav maps, cap to 1 cheap bodyguard until boss killActor begins
  unsigned overlordManaReserve = 0u;      // Strict survival mana reserve when >=5000-HP Overlord is active

  // Composable tactical controller flags (opt-in on search arms; Arm 0 baseline keeps all false)
  bool enableSquadRallyBurst = false;     // Rally army + synchronized focus-fire burst to break curing bosses
  bool enableEscortTether = false;        // Proactive escort tether + path-ahead threat clear + hard Cure floor
  bool enableFriendlyFireGuard = false;   // Geometry + AoE splash exclusion around allied armies/escorts
  bool enableGoalDagPlanner = false;      // Explicit mission DAG subgoal ordering + reachability-driven unlock/flight
  bool enableStuckCellBlacklist = false;  // Per-actor stuck history + failed-cell/ledge cooldown blacklist

  // Playguide tactical capabilities (opt-in on search arms; Arm 0 baseline keeps all false)
  bool enableBossHoardBurst = false;         // Hoard mana >= 70% then unload zero-delay burst + sprites on curing bosses
  bool strictBossHoardFloor = false;         // Enforce true >= 500-mp hoard gate before marching on high-HP Medieval bosses
  bool enablePlayguideControlSpells = false; // Use Disenchant(43)/Tangle(35)/Unsummon(60)/Wraith(13)/Totems(69,91)
  bool enablePreAggroStaging = false;        // Stage mana & squad before triggering hostility-flipping artifacts/bosses
  bool enableTacticalArtifacts = false;      // Activate usable combat/summon/CC mission artifacts in inventory
};

enum class FailureCategory : std::uint8_t {
  None = 0,
  Victory = 1,
  WizardDied = 2,
  EscortDied = 3,
  BossRegenStall = 4,
  NavStuck = 5,
  PortalUnreachable = 6,
  ManaStarved = 7,
  BudgetExhausted = 8,
  Exception = 9,
};

inline const char *failureCategoryName(FailureCategory cat) {
  switch (cat) {
  case FailureCategory::None: return "none";
  case FailureCategory::Victory: return "victory";
  case FailureCategory::WizardDied: return "wizard_died";
  case FailureCategory::EscortDied: return "escort_died";
  case FailureCategory::BossRegenStall: return "boss_regen_stall";
  case FailureCategory::NavStuck: return "nav_stuck";
  case FailureCategory::PortalUnreachable: return "portal_unreachable";
  case FailureCategory::ManaStarved: return "mana_starved";
  case FailureCategory::BudgetExhausted: return "budget_exhausted";
  case FailureCategory::Exception: return "exception";
  }
  return "unknown";
}

struct BotTelemetry {
  std::uint32_t manaStarvedTicks = 0u;
  std::uint32_t stagnantTotalTicks = 0u;
  std::map<std::uint32_t, unsigned> bossMinHp;
  std::map<std::uint32_t, unsigned> bossMaxHp;
  std::map<std::uint32_t, std::string> bossName;
  std::set<std::uint32_t> visitedCellKeys;
  std::vector<cs::model::Cell> topStuckCells;
  std::vector<std::pair<std::uint32_t, std::string>> armTimeline;
  std::string lastDefeatReason;

  // Per-actor failed/stuck cell cooldown blacklist (packedCellKey -> expireTick)
  std::map<std::uint32_t, std::uint32_t> blacklistedMoveCells;
};

struct RegionRunResult {
  RegionSpec spec;
  std::string regionName;
  bool victory = false;
  bool defeat = false;
  bool checkpointOk = false;
  std::uint32_t ticks = 0;
  std::size_t eventsDone = 0;
  std::size_t eventsTotal = 0;
  std::size_t criticalDone = 0;
  std::size_t criticalTotal = 0;
  std::size_t doorsOpened = 0;
  std::size_t enemiesKilled = 0;
  std::size_t castsIssued = 0;
  std::size_t movesIssued = 0;
  std::size_t branchesExplored = 1;
  std::string winningArm = "baseline";
  FailureCategory failureCategory = FailureCategory::None;
  unsigned bossMinHpPct = 100u;
  std::string bossMinHpName;
  std::size_t uniqueVisitedCells = 0u;
  unsigned manaStarvedPct = 0u;
  std::uint32_t stagnantTicks = 0u;
  std::optional<cs::model::Cell> stuckSampleCell;
  std::vector<std::pair<std::uint32_t, std::string>> armTimeline;
  double wallMs = 0.0;
  std::string failureReason;
};

struct BotOracleOptions {
  fs::path loadSavPath;
  std::optional<std::uint32_t> reseed;
  bool strictPe32 = false;
  bool pe32DualOwnerBrain = false;
  fs::path dumpOracleScriptPath;
  bool enableSearch = true;
  bool enableMilestoneBeam = true;
  std::uint64_t searchBudgetTicks = 55000u; // Deterministic tick budget across search branches
  std::uint64_t searchBudgetMs = 240000u;   // Authoritative wall-clock search cap
  bool verifyTapeReplay = false;
  std::string forceArmName;
  std::string hintArmName;                  // Optional fast-path winning arm hint (falls back to full search)
};

// All mutable per-run bot decision state packaged in one copyable struct for
// byte-exact deterministic checkpoint save/restore during branch search.
struct BotRuntimeState {
  std::uint32_t tick = 0u;
  std::size_t lastCompletedCountForCrit = 0u;
  std::set<std::uint32_t> criticalEvents;
  std::set<std::uint32_t> exitGateEvents;
  std::set<std::uint32_t> dynamicTerrainUnlockEvents;
  std::set<std::string> deadRequiredForPortal;

  std::map<std::uint32_t, std::uint32_t> triggerCooldownUntil;
  std::set<std::uint32_t> openedDoorIds;
  std::set<std::size_t> blacklistedPoPs;
  std::set<std::size_t> provenWorkingPoPs;
  std::set<std::size_t> blacklistedSprites;
  std::map<unsigned, std::pair<unsigned, std::uint32_t>> allyLastDamaged;
  cs::model::Cell lastWizPos{};
  std::optional<cs::model::Cell> lastSurfacePos;
  std::optional<cs::model::Cell> dungeonExitRampPos;
  std::optional<cs::model::Cell> dungeonRampBottomPos;
  std::vector<cs::model::Cell> dungeonFloorBreadcrumbs;
  bool backtrackingDungeon = false;
  std::uint32_t surfaceTicks = 0u;
  std::uint32_t stagnantMoveTicks = 0u;
  std::uint32_t lastGoalMoveTick = 0u;
  std::uint32_t lastUnstickTick = 0u;
  bool hostileWizardAtStart = false;
  std::uint32_t lastCombatCastTick = 0u;
  std::uint32_t lastSuperFireballTick = 0u;
  std::deque<std::uint32_t> recentSuperFireballs;
  std::uint32_t lastSummonTick = 0u;
  std::uint32_t lastTeleportTick = 0u;
  std::uint32_t lastIronSkinTick = 0u;
  std::uint32_t lastCureTick = 0u;
  std::uint32_t lastOrnithopterTick = 0u;
  std::uint32_t lastGorgonTick = 0u;
  std::uint32_t lastBombardTick = 0u;
  std::uint32_t lastMeteorTick = 0u;
  std::uint32_t lastAllyIronSkinTick = 0u;
  std::uint32_t portalBypassUntilTick = 0u;
  std::uint32_t followerRescueUntilTick = 0u;
  unsigned followerRescueSlot = UINT32_MAX;
  std::set<std::uint32_t> sameFloorStalledCritEvents;
  std::uint32_t portalStallTicks = 0u;
  int bestPortalDist = INT32_MAX;
  std::uint32_t lastGoalId = 0u;
  std::uint32_t goalStallTicks = 0u;
  int bestGoalDist = INT32_MAX;
  bool rechargingMana = false;
  std::uint32_t rechargeStartTick = 0u;
  std::uint32_t rechargePoPIdx = UINT32_MAX;
  std::uint32_t rechargePoPWalkTicks = 0u;
  std::uint32_t rechargePoPChargeTicks = 0u;
  unsigned rechargePoPStartMana = 0u;
  unsigned rechargePoPStartHp = 0u;
  std::size_t rechargePoPStartCasts = 0u;
  int bestRechargePoPDist = INT32_MAX;
  std::uint32_t rechargeSpriteIdx = UINT32_MAX;
  std::uint32_t rechargeSpriteWalkTicks = 0u;
  std::map<unsigned, std::uint32_t> savSummonMarchUntil;
  unsigned savSiegeLastTarget = UINT32_MAX;
  unsigned savSiegeLastHp = UINT32_MAX;
  std::uint32_t savSiegeStallTicks = 0u;
  std::uint32_t savSiegeSuspendUntilTick = 0u;
  std::vector<cs::model::Cell> bfsPortalPath;
  cs::model::Cell bfsPortalGoal{-1, -1, -1};
  std::uint32_t bfsPortalRecomputeTick = 0u;
  bool bfsPortalReached = false;
  bool didCheckpoint = false;
  bool startedZeroManaArmy = false;
  bool marchingToFreshHugeBoss = false;
  std::set<unsigned> prevLivingHostiles;

  // Counters mirrored into RegionRunResult
  bool checkpointOk = false;
  std::size_t doorsOpened = 0u;
  std::size_t enemiesKilled = 0u;
  std::size_t castsIssued = 0u;
  std::size_t movesIssued = 0u;
  std::string failureReason;

  // Structured diagnostics, progress tracking & stuck-cell blacklist
  BotTelemetry telemetry;

  // Squad rally-and-burst state
  bool squadBurstActive = false;
  std::uint32_t squadBurstUntilTick = 0u;
  std::uint32_t squadLastRallyTick = 0u;
  unsigned squadFocusTargetSlot = UINT32_MAX;
  unsigned squadPrevFocusHp = UINT32_MAX;
  std::uint32_t squadFocusRegenCount = 0u;

  // Playguide tactics state (deterministic checkpointed fields)
  bool bossHoardActive = false;
  std::uint32_t lastDisenchantTick = 0u;
  std::uint32_t lastTangleTick = 0u;
  std::uint32_t lastUnsummonTick = 0u;
  std::uint32_t lastTotemTick = 0u;
  std::uint32_t lastTacticalArtifactTick = 0u;
  std::uint32_t preAggroStagingStartTick = 0u;
};

struct BotCheckpoint {
  std::uint32_t tick = 0u;
  std::int64_t score = 0;
  std::size_t criticalDone = 0u;
  unsigned bossMinHpPct = 100u;
  std::size_t portalsOpen = 0u;
  bool milestonePinned = false;
  std::string label;
  enc::CampaignMissionCheckpoint missionCheckpoint;
  mnm::test_oracle::OracleTapeRecorder tape;
  BotRuntimeState botState;
};

} // namespace mnm::completion_bot
