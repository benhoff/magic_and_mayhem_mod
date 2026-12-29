#pragma once

#include "../../game/simulation/pe32_ai_tactical.hpp"
#include "../../game/simulation/pe32_spell_ai_spatial.hpp"
#include "../../reconstruction/creature-ai/owner_brain_driver.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_defence.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_general_queue.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_kind11.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_mana.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_summon.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_tasks.hpp"
#include "../../reconstruction/creature-ai/owner_fallback_task.hpp"
#include "../../reconstruction/creature-ai/owner_planner.hpp"
#include "../../reconstruction/creature-ai/source_decision.hpp"
#include "../../reconstruction/creature-ai/source_lifecycle.hpp"
#include "../command-session/native_providers.hpp"
#include "../command-session/native_state.hpp"
#include "../command-session/runtime.hpp"
#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace mnm::encounter {
namespace cs = mnm::command_session;

struct Profile;

// Exact Chaos.exe 0x005d8474 54-entry ordered task-kind evaluator table
// shared by Brain 0 (0x690600) and Brain 1 (0x644550).
inline constexpr std::array<unsigned, 54> kPe32OwnerTaskOrder = {
    0u,  // [0]  Fallback (both brains)
    5u,  // [1]  EVT Command (Brain 0)
    6u,  // [2]  Aggressive Attack (Brain 0)
    8u,  // [3]  Occupy Power Point (Brain 0)
    9u,  // [4]  Collect Map Item (Brain 0)
    11u, // [5]  Scout (Brain 0)
    12u, // [6]  Retreat (Brain 0)
    13u, // [7]  Eat Food / Avoid Hazard (Brain 0)
    14u, // [8]  Guard / Protect Wizard (Brain 0)
    15u, // [9]  Summon (Brain 1, spells 1..21, 23)
    16u, // [10] Spying Eye (spell 22)
    17u, // [11] Gooey Blob (spell 33)
    18u, // [12] Meteor Shower (spell 34)
    19u, // [13] Tangle Vine (spell 35)
    20u, // [14] Bury (spell 38)
    21u, // [15] Cure (spell 41)
    52u, // [16] Blood Lust (spell 42)
    22u, // [17] Disenchant (spell 43)
    23u, // [18] Earthbind (spell 44)
    24u, // [19] Gorgon Stare (spell 46)
    25u, // [20] Lure (spell 50)
    26u, // [21] Raise Dead (spell 52)
    27u, // [22] Subversion (spell 54)
    28u, // [23] Teleport (spell 55)
    29u, // [24] Fire (spell 58)
    30u, // [25] Unsummon (spell 60)
    31u, // [26] Super Fireball (spell 62)
    32u, // [27] Pestilence (spell 65)
    33u, // [28] Sloth (spell 68)
    34u, // [29] Totem of Life (spell 69)
    35u, // [30] Guardian (spell 70)
    36u, // [31] Fireball (spell 71)
    37u, // [32] Lightning (spell 72)
    38u, // [33] Magic Sphere (spell 73)
    39u, // [34] Iron Skin (spell 74)
    40u, // [35] Tornado (spell 75)
    41u, // [36] Terror (spell 76)
    42u, // [37] Magic Mist (spell 77)
    43u, // [38] Scythian Bow (spell 78)
    44u, // [39] Lucifer's Farewell (spell 79)
    45u, // [40] Levitate (spell 80)
    46u, // [41] Judgement (spell 81)
    53u, // [42] Self Haste (spell 82)
    54u, // [43] Group Haste (spell 82)
    47u, // [44] Excalibur (spell 83)
    48u, // [45] Ornithopter (spell 84)
    51u, // [46] Invisibility (spell 85)
    57u, // [47] Illusion (spell 86)
    49u, // [48] Chain Lightning (spell 87)
    50u, // [49] Storm Lightning (spell 88)
    55u, // [50] Totem of Fear (spell 91)
    56u, // [51] Lorelei (spell 92)
    58u, // [52] Script Cast (EVT command spellToCast)
    59u, // [53] Mana Reserve (40-tick conservation hold)
};

struct Pe32DualBrainDrawRecord {
  unsigned tick = 0u;
  int brainId = 0;
  unsigned rootNode = 0u;
  unsigned taskKind = 0u;
  const char *tag = "";
  std::uint32_t value = 0u;
  int budgetAfter = 0;
};

struct Pe32DualBrainCommandCandidate {
  std::size_t eventIndex = 0u;
  std::uint32_t eventId = 0u;
  unsigned actorSlot = 0u;
  cs::model::Cell destination{};
  int duration = 75;
  float score = 1.0f;
  int prePause = 0;
  int postPause = 0;
  bool deferredCompletion = false;
};

struct Pe32DualBrainCommandBridge {
  std::function<bool(unsigned actorSlot)> canInteract;
  std::function<std::optional<Pe32DualBrainCommandCandidate>(
      const cs::Continuation &c, unsigned actorSlot, int tick, int &budget,
      const std::function<cs::model::CampaignCandidatePath(
          unsigned actorSlot, int from, int to, int left, bool reset,
          cs::model::RegionalSearchState &)> &search,
      std::size_t &cursor, cs::model::CampaignCandidateProbe &probe,
      int &cap)>
      nextCandidate;
  std::function<int(const Pe32DualBrainCommandCandidate &cand, int tick,
                    cs::Continuation &c,
                    cs::model::OwnedCreatureCommands &commands)>
      installCommand;
  std::function<bool(Pe32DualBrainCommandCandidate &cand, int tick,
                     int &delay, int &lastTick, cs::Continuation &c,
                     cs::model::OwnedCreatureCommands &commands)>
      executeCommand;
  std::function<void(const Pe32DualBrainCommandCandidate &cand)> expireCommand;
};

struct Pe32DualBrainScriptCastCandidate {
  std::size_t eventIndex = 0u;
  std::uint32_t eventId = 0u;
  unsigned casterSlot = 0u;
  unsigned spellId = 0u;
  std::optional<unsigned> targetSlot;
  cs::model::Cell aim{};
  cs::model::Cell stand{};
  int travelTicks = 0;
  float priority = 0.0f;
  bool fundCast = false;
  bool groundTarget = false;
};

struct Pe32DualBrainScriptCastBridge {
  std::function<std::vector<Pe32DualBrainScriptCastCandidate>(
      const cs::Continuation &c, unsigned casterSlot)>
      candidates;
  std::function<void(const Pe32DualBrainScriptCastCandidate &cand,
                     cs::Continuation &c)>
      completeCast;
};

struct Pe32DualBrainCastCallbacks {
  std::function<int(unsigned actor, unsigned spell, unsigned count)> wait;
  std::function<int(unsigned actor, unsigned spell, unsigned target)> prepare;
  std::function<void(unsigned actor)> useMana;
  std::function<bool(unsigned source, unsigned target)> clearShot;
  std::function<unsigned(unsigned spell)> spellCost;
  std::function<void(unsigned caster, unsigned spell, unsigned target,
                     cs::model::Cell aim,
                     std::optional<cs::model::Cell> fineAim)>
      castSpell;
  std::function<void(unsigned caster, std::uint32_t fixedPointMana)> fundCast;
};

struct Pe32DualOwnerBrain {
  struct Brain1SpellCandidate {
    unsigned kind = 0u;
    unsigned spellId = 0u;
    unsigned caster = 0u;
    unsigned target = 0u;
    cs::model::Cell aim{};
    cs::model::Cell stand{};
    int wait = 0;
    int travelTicks = 0;
    bool groundAim = false;
    bool usesStandSearch = false;
    bool isCorpseTarget = false;
    std::optional<unsigned> effectIndex;
    std::deque<unsigned> groupTargets;
    std::optional<Pe32DualBrainScriptCastCandidate> scriptCast;
  };

  struct InstalledTask {
    unsigned serial = 0u;
    unsigned root = 0u;
    unsigned owner = 0u;
    unsigned kind = 0u;
    int started = 0;
    int expires = 0;
    float score = -1.0f;
    float baseline = 0.0f;
    bool weighted = false;
    bool complete = false;
    // Task payload for execution (Kinds 5, 6, 8, 9, 11, 12, 13, 14, 15..59).
    std::optional<cs::model::CampaignCellTask> cellTask;
    std::optional<cs::model::CampaignEffectTask> effectTask;
    std::optional<cs::model::CampaignKind11Task> kind11Task;
    std::optional<cs::model::CampaignRetreatTask> retreatTask;
    std::optional<cs::model::CampaignGuardTask> guardTask;
    std::optional<cs::model::CampaignSummonTask> summonTask;
    cs::model::CampaignSummonExecutionState summonExec;
    struct Brain1SpellTask {
      Brain1SpellCandidate plan;
      bool issued = false;
      unsigned cooldown = 0u;
      bool hasSavedOrder = false;
      unsigned savedBehavior = 0u;
      cs::model::Cell savedDestination{};
      int savedTarget = -1;
    };
    std::optional<Brain1SpellTask> brain1Spell;
    std::optional<Pe32DualBrainCommandCandidate> commandCand;
    int commandDelay = 0;
    int commandLastTick = -1;
    std::optional<cs::model::Cell> targetCell;
    std::optional<unsigned> targetActor;
    std::vector<unsigned> kind6Enemies;
    int savedRisk = 0;
  };

  struct HostileGroupCandidate {
    std::vector<unsigned> enemies;
    cs::model::Cell position{};
    int region = -1;
    int travel = 0;
    int danger = 0;
    int startRisk = 0;
    int maxRisk = 0;
    int duration = 0;
  };

  struct Kind6ScanState {
    bool eligible = false;
    bool fresh = true;
    bool hasWizard = false;
    int deadline = 0;
    unsigned owner = 0u;
    std::vector<unsigned> members;
    std::vector<std::vector<unsigned>> enemyGroups;
    std::vector<int> groupRegions;
    std::vector<cs::model::Cell> groupCenters;
    std::vector<int> groupUncertainty;
    std::size_t groupIndex = 0u;
    std::size_t memberIndex = 0u;
    cs::model::CampaignCandidateProbe probe;
    int travel = 0;
    int danger = 0;
    int startRisk = 0;
    int maxRisk = 0;
    std::optional<HostileGroupCandidate> candidate;
    std::optional<HostileGroupCandidate> winner;
  };

  struct Kind5ScanState {
    bool eligible = false;
    bool fresh = true;
    std::vector<unsigned> members;
    std::size_t memberIndex = 0u;
    std::size_t eventCursor = 0u;
    int cap = 150;
    cs::model::CampaignCandidateProbe probe;
    std::optional<Pe32DualBrainCommandCandidate> candidate;
    std::optional<Pe32DualBrainCommandCandidate> winner;
  };

  struct Brain1SpellScanState {
    bool eligible = false;
    unsigned kind = 0u;
    unsigned spellId = 0u;
    unsigned caster = 0u;
    unsigned owner = 0u;
    int wait = 0;
    int deadline = 0;
    std::size_t phase = 0u;
    std::size_t cursor = 0u;
    std::vector<unsigned> targets;
    std::vector<cs::model::Cell> cells;
    std::vector<unsigned> effectIndices;
    std::vector<std::vector<unsigned>> groups;
    std::vector<game::Pe32AiUnitCluster> clusters;
    std::vector<Pe32DualBrainScriptCastCandidate> scriptRequests;
    game::Pe32AiStandSearchState standState;
    bool standActive = false;
    int standGrantRemaining = 0;
    int eyeProbes = 0;
    std::optional<Brain1SpellCandidate> candidate;
  };

  struct ObservationGroupEntry {
    std::vector<unsigned> actors;
    cs::model::Cell position{};
    int uncertaintySquared = 0;
  };

  struct EvaluatorBank {
    cs::model::OwnerFallbackCandidate kind0;
    Kind5ScanState kind5;
    Kind6ScanState kind6;
    cs::model::CampaignCellTask kind8;
    cs::model::CampaignCellScan kind8Scan;
    std::vector<ObservationGroupEntry> kind8Obs;
    cs::model::CampaignEffectTask kind9;
    cs::model::CampaignEffectScan kind9Scan;
    cs::model::CampaignKind11Task kind11;
    cs::model::CampaignRetreatTask kind12;
    cs::model::CampaignRetreatScan kind12Scan;
    cs::model::CampaignEffectTask kind13;
    cs::model::CampaignEffectScan kind13Scan;
    cs::model::CampaignGuardTask kind14;
    cs::model::CampaignDefenceScan kind14Scan;
    std::vector<ObservationGroupEntry> kind14Obs;
    cs::model::CampaignSummonTask kind15;
    cs::model::CampaignSummonCaster kind15Caster;
    std::optional<Brain1SpellCandidate> brain1Winner;
    cs::model::CampaignManaReserveEvaluator kind59;
    // Winning task kind recorded on save() inside OwnerTaskSelection.
    unsigned winningKind = 0u;
    std::vector<unsigned> winningMembers;
  };

  struct BrainInstance {
    int brainId = 0;
    bool traceSearch = false;
    cs::model::OwnerBrainDriver driver;
    cs::model::OwnerSourceStorage storage;
    std::uint32_t nextSerial = 0u;
    std::map<unsigned, InstalledTask> tasks;
    std::unordered_map<unsigned, unsigned> sourceTasks; // root -> serial

    // Active paused 0x423590 OwnerSourceDecision state.
    bool hasDecision = false;
    unsigned decisionRoot = 0u;
    cs::model::OwnerSourceDecision decision;
    cs::model::OwnerTaskSelection selection;
    cs::model::OwnerSourceDecisionInputs decisionInputs;
    std::vector<unsigned> decisionNodesSnapshot; // Exact Chaos.exe 0x11de5 snapshot at decision start.
    bool hasOther = false;
    unsigned otherRoot = 0u;
    Brain1SpellScanState brain1Scan;
    EvaluatorBank evaluators;
    EvaluatorBank bestEvaluators;

    // General queue (0x421f70) paused state (Brain 0 only).
    bool generalRestart = true;
    unsigned generalPhase = 0u; // 0=primary(5/12), 1=secondary(14)
    Kind5ScanState generalKind5;
    cs::model::CampaignRetreatTask generalKind12;
    cs::model::CampaignRetreatScan generalKind12Scan;
    cs::model::CampaignGuardTask generalKind14;
    cs::model::CampaignDefenceScan generalKind14Scan;

    void clear(int id);
  };

  std::array<BrainInstance, 2> brains{};
  Pe32DualOwnerBrain() {
    brains[0].clear(0);
    brains[1].clear(1);
  }
  // Exact Chaos.exe 0x005064c5: track already-living creatures from Reset so
  // syncAdmissions only registers newly spawned creatures, owner conversions,
  // or creatures that newly gain strategyGuard (+0x8e5) — never retroactively
  // admitting pre-existing wizardless creatures when a wizard spawns later.
  std::vector<std::uint32_t> seenAliveGen;
  std::vector<std::int8_t> seenOwner;
  std::vector<std::uint8_t> seenFlag8e5;
  bool initialized = false;
  bool traceEnabled = false;
  bool continuousSavSegment = false;
  Pe32DualBrainCommandBridge *commandBridge = nullptr;
  Pe32DualBrainScriptCastBridge *scriptCastBridge = nullptr;
  std::vector<Pe32DualBrainDrawRecord> drawLog;

  static bool isBrain1SpellKind(unsigned kind) noexcept;
  static unsigned brain1SpellIdForKind(unsigned kind) noexcept;

  void reset();
  void resetFromContinuation(const cs::Continuation &c, bool isBootstrap = true);
  void syncAdmissions(cs::Continuation &c);
  std::vector<std::uint32_t> activeCommandEventIds() const;
  void step(cs::Continuation &c, const Profile &profile,
            cs::model::OwnedCreatureCommands &commands,
            const cs::NativeConsequences &fx,
            const Pe32DualBrainCastCallbacks *castCallbacks = nullptr);
};

// Versioned binary codec (MNMDOB01 v1) for lossless Pe32DualOwnerBrain
// checkpoint persistence (source graph, installed tasks, paused decision /
// general-queue state, driver clock/queues, nextSerial, admission tracking).
std::vector<std::uint8_t> encodePe32DualOwnerBrain(const Pe32DualOwnerBrain &brain);
void decodePe32DualOwnerBrain(const std::vector<std::uint8_t> &bytes,
                              Pe32DualOwnerBrain &out);

} // namespace mnm::encounter
