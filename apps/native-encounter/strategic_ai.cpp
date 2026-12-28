#include "strategic_ai_internal.hpp"
#include "../../reconstruction/creature-ai/owner_task_lifecycle.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace mnm::encounter {
using namespace strategic_detail;

unsigned campaignStrategicTaskDuration(unsigned kind, int travel,
                                       cs::model::RandomState &rng) {
  const int safeTravel = std::max(0, travel);
  auto drawExp100 = [&]() -> int {
    for (int tries = 0; tries < 4; ++tries) {
      try {
        return std::max(0, m::ownerTaskDuration(rng));
      } catch (const std::invalid_argument &) {
        // Degenerate zero 31-bit draw (2^-31); advance rng and retry.
      }
    }
    return 100;
  };
  const int exp100 = drawExp100();
  int dur = exp100 + safeTravel + 50;
  switch (kind) {
  case 7u:
    // Exact Chaos.exe 0x0043390E: truncate(exponential(100) + travel + 100).
    dur = exp100 + safeTravel + 100;
    break;
  case 8u:
    // Exact Chaos.exe owner_campaign_candidates.cpp:259:
    // max(travel, truncate(exponential(100)) + 400).
    dur = std::max(safeTravel, exp100 + 400);
    break;
  case 10u:
    // Exact Chaos.exe 0x00438828: truncate(exponential(100) + travel + 100).
    dur = exp100 + safeTravel + 100;
    break;
  case 9u:
  case 11u:
  case 13u:
    // Exact Chaos.exe owner_campaign_candidates.cpp:159 & owner_campaign_kind11.cpp:130:
    // truncate(exponential(100) + travel + 50).
    dur = exp100 + safeTravel + 50;
    break;
  case 12u:
    // Exact Chaos.exe owner_campaign_candidates.cpp:466:
    // truncate(exponential(20) + travel).
    dur = std::max(1, exp100 / 5 + safeTravel);
    break;
  case 14u:
    // Exact Chaos.exe owner_campaign_candidates.cpp:498:
    // truncate(exponential(100) + travel + 600).
    dur = exp100 + safeTravel + 600;
    break;
  default:
    dur = exp100 + safeTravel + 50;
    break;
  }
  return static_cast<unsigned>(std::clamp(dur, 1, 100000));
}

std::uint32_t deterministicAiRollSeed(std::uint32_t worldSeed,
                                      std::uint64_t tick,
                                      unsigned actorSlot) {
  std::uint64_t x = (static_cast<std::uint64_t>(worldSeed) << 32u) ^
                    (tick * 0x9e3779b97f4a7c15ull) ^
                    (static_cast<std::uint64_t>(actorSlot) * 0xbf58476d1ce4e5b9ull);
  x ^= x >> 30u;
  x *= 0xbf58476d1ce4e5b9ull;
  x ^= x >> 27u;
  x *= 0x94d049bb133111ebull;
  x ^= x >> 31u;
  return static_cast<std::uint32_t>(x & 0xffffffffu);
}

bool wizardNeedsEmergencyHazardEscape(const cs::Continuation &c, unsigned actor) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled ||
      actor >= c.world.creatures.size())
    return false;
  const auto &w = c.world.creatures[actor];
  if (!living(w))
    return false;
  return isActorInsideHostileHazard(c, actor, w.ai.position);
}

std::optional<cs::NativeStrategicCandidate> evaluateBestWizardStrategicDefense(
    cs::Continuation &c, const Profile &profile, unsigned actor,
    bool allowPassive, bool useBrainRng) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled ||
      actor >= c.world.creatures.size())
    return std::nullopt;
  const auto &w = c.world.creatures[actor];
  if (!living(w) || w.ai.owner < 0 || w.ai.owner >= 8 ||
      c.world.human.at(unsigned(w.ai.owner)) ||
      c.environment.ownerController.at(unsigned(w.ai.owner)) < 0)
    return std::nullopt;
  auto cands = evaluateStrategicCandidatesForMembers(
      c, profile, unsigned(w.ai.owner), {actor}, true, allowPassive);
  // Exact Chaos.exe Brain 0 (0x0051ed96 -> 0x0042888a ConsiderCandidate):
  // Every Brain 0 wizard planning sweep considers TaskKind 0 Fallback (-1.0f)
  // plus any emitted strategic candidates on shared 0x006a29d8 PRNG.
  if (useBrainRng && c.native.ownerSources && c.native.ownerSources->expandedPool &&
      c.native.wizards->economy.originalRules) {
    auto &brainRng = c.native.ownerSources->storage.sources.random;
    float bestVal = -2.0f;
    unsigned ties = 0u;
    std::optional<cs::NativeStrategicCandidate> chosen;
    auto considerVal = [&](float val,
                           const cs::NativeStrategicCandidate *cand) {
      if (bestVal <= val) {
        if (bestVal < val)
          ties = 0u;
        ++ties;
        if ((m::nextRandom(brainRng) & 0x7fffffffu) % ties == 0u) {
          bestVal = val;
          if (cand)
            chosen = *cand;
          else
            chosen.reset();
        }
      }
    };
    considerVal(-1.0f, nullptr);
    const bool anyEmergency = std::any_of(
        cands.begin(), cands.end(),
        [](const auto &cand) { return cand.emergency; });
    for (const auto &cand : cands) {
      if (anyEmergency && !cand.emergency)
        continue;
      considerVal(std::clamp(cand.score, -1.0f, 1.0f), &cand);
    }
    return chosen;
  }
  if (cands.empty())
    return std::nullopt;
  return *std::max_element(cands.begin(), cands.end(),
                           [](const auto &a, const auto &b) {
                             if (a.emergency != b.emergency)
                               return !a.emergency && b.emergency;
                             return a.score < b.score;
                           });
}

namespace {

// NativeStrategicOrder::score is transient (not serialized in CMD1 v32).
// Derive a deterministic per-kind baseline from persisted ord.kind everywhere
// strategic order replacement / priority checks run so CMD1 cold-reloads stay
// bit-exact with uninterrupted runs.
float strategicOrderBaselineScore(unsigned kind) {
  if (kind == 13u)
    return 0.85f;
  if (kind == 12u)
    return 0.75f;
  if (kind == 10u)
    return 0.70f;
  return 0.50f;
}

} // namespace

bool hasActiveWizardStrategicDefense(const cs::Continuation &c, unsigned actor,
                                     unsigned *outKind, float *outScore) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled)
    return false;
  const auto &ws = *c.native.wizards;
  const unsigned wizSrc = 0x8000u + actor;
  for (const auto &ord : ws.strategic.orders) {
    if (!ord.complete && ws.tick < ord.expires && ord.source == wizSrc) {
      if (outKind)
        *outKind = ord.kind;
      if (outScore) {
        *outScore = strategicOrderBaselineScore(ord.kind);
      }
      return true;
    }
  }
  return false;
}

bool installWizardStrategicDefense(cs::Continuation &c, const Profile &profile,
                                   m::OwnedCreatureCommands &commands,
                                   unsigned actor,
                                   const cs::NativeStrategicCandidate &cand) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled ||
      actor >= c.world.creatures.size())
    return false;
  auto &ws = *c.native.wizards;
  auto &strat = ws.strategic;
  const auto &w = c.world.creatures[actor];
  if (!living(w) || w.ai.owner < 0 || w.ai.owner >= 8 ||
      c.world.human.at(unsigned(w.ai.owner)) ||
      c.environment.ownerController.at(unsigned(w.ai.owner)) < 0)
    return false;
  const unsigned owner = unsigned(w.ai.owner);
  const unsigned wizSrc = 0x8000u + actor;
  auto existingIt = std::find_if(
      strat.orders.begin(), strat.orders.end(), [&](const auto &o) {
        return !o.complete && ws.tick < o.expires && o.source == wizSrc;
      });
  if (existingIt != strat.orders.end()) {
    if (existingIt->kind == cand.kind)
      return true;
    if (!cand.emergency) {
      m::OwnerPreviousTask prev;
      prev.started = int(existingIt->started);
      prev.expires =
          std::max(int(existingIt->started) + 1, int(existingIt->expires));
      prev.value = strategicOrderBaselineScore(existingIt->kind);
      prev.completed = existingIt->complete;
      m::OwnerReplacementPolicy policy;
      if (c.native.regionalDanger && owner < 8u) {
        policy.ownerAvailable = true;
        policy.ownerNumerator = std::clamp(
            int(c.native.regionalDanger->state.dangerTotals.at(owner)), 0,
            1000000);
        policy.ownerDenominator = std::max(
            0, int(c.native.regionalDanger->state.deductionTotals.at(owner)));
      }
      if (!m::replaceOwnerTask(cand.score, &prev,
                               std::max(int(ws.tick), prev.started), policy))
        return false;
    }
  }
  const unsigned serial = 0x80000000u + ws.tick * 16u + actor + 1u;
  installStrategicOrderRecord(c, profile, commands, wizSrc, owner, {actor},
                              serial, cand);
  return true;
}

void cancelWizardStrategicDefense(cs::Continuation &c, unsigned actor) {
  if (!c.native.wizards)
    return;
  auto &orders = c.native.wizards->strategic.orders;
  const unsigned wizSrc = 0x8000u + actor;
  orders.erase(std::remove_if(orders.begin(), orders.end(),
                              [wizSrc](const cs::NativeStrategicOrder &o) {
                                return o.source == wizSrc;
                              }),
               orders.end());
}

void cleanupAndExecuteWizardStrategicDefense(
    cs::Continuation &c, const Profile &profile,
    m::OwnedCreatureCommands &commands, unsigned actor,
    bool pauseMovementForCast) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled)
    return;
  auto &ws = *c.native.wizards;
  auto &strat = ws.strategic;
  const unsigned wizSrc = 0x8000u + actor;
  for (auto it = strat.orders.begin(); it != strat.orders.end();) {
    if (it->source != wizSrc) {
      ++it;
      continue;
    }
    if (isStrategicOrderInvalidOrDone(c, profile, ws, *it)) {
      it = strat.orders.erase(it);
      continue;
    }
    if (!pauseMovementForCast)
      (void)executeStrategicOrderTick(c, profile, commands, *it);
    ++it;
  }
}

void advanceStrategicWorldAndWizards(cs::Continuation &c, const Profile &profile,
                                     m::OwnedCreatureCommands &commands,
                                     const cs::NativeConsequences &fx) {
  if (!c.native.wizards)
    return;
  auto &ws = *c.native.wizards;
  auto &strat = ws.strategic;

  // 1. Always process map item pickup first (for both human & AI actors),
  //    even when strategic AI planning is disabled (e.g. script-deployed items).
  collectMapItems(c, fx);
  if (!strat.enabled)
    return;

  // 2. Track power-point ownership transitions for telemetry.
  for (const auto &pt : strat.powerPoints) {
    int ownerPresent = -1;
    bool contested = false;
    for (const auto &a : c.world.creatures) {
      if (!living(a))
        continue;
      if (cellChebyshev(a.ai.position, pt) <= 1 &&
          std::abs(a.ai.position.z - pt.z) <= 1) {
        if (ownerPresent < 0)
          ownerPresent = a.ai.owner;
        else if (ownerPresent != a.ai.owner)
          contested = true;
      }
    }
    if (!contested && ownerPresent >= 0 && ws.tick % 20 == 0)
      ++strat.powerPointsCaptured;
  }

  // 3. When unified ownerSources + mixed scheduling is active, ownerSources owns
  //    non-wizard squad orders (source < 0x8000u) and WizardFrame owns AI wizard
  //    defensive/evasion orders (source >= 0x8000u) in coordination with brain1.
  const bool unifiedOwnerSources =
      ws.mixed.has_value() && c.native.ownerSources.has_value();
  if (unifiedOwnerSources)
    return;

  // 4. Fallback non-ownerSources squad order maintenance and scheduling
  //    (reuses the single shared evaluateStrategicCandidatesForMembers evaluator).
  for (auto it = strat.orders.begin(); it != strat.orders.end();) {
    if (it->source >= 0x8000u) {
      ++it;
      continue;
    }
    if (isStrategicOrderInvalidOrDone(c, profile, ws, *it)) {
      it = strat.orders.erase(it);
      continue;
    }
    (void)executeStrategicOrderTick(c, profile, commands, *it);
    ++it;
  }

  const unsigned cadence =
      std::max(1u, unsigned(profile.aiDecisionProfile.effectiveCadenceTicks(4u)));
  if (ws.tick % cadence != (1u % cadence))
    return;

  auto evaluateAndInstallFallbackSource =
      [&](unsigned sourceId, unsigned owner, const std::vector<unsigned> &members,
          unsigned serial) {
        auto cands = evaluateStrategicCandidatesForMembers(
            c, profile, owner, members, false);
        if (cands.empty())
          return;
        std::stable_sort(
            cands.begin(), cands.end(), [](const auto &a, const auto &b) {
              if (a.emergency != b.emergency)
                return a.emergency && !b.emergency;
              return a.score > b.score;
            });
        std::size_t picked = 0u;
        const std::uint32_t rollWord =
            deterministicAiRollSeed(c.seed, ws.tick, sourceId);
        if (!cands[0].emergency && cands.size() > 1u &&
            hasActiveHostileHumanArmy(c, int(owner)) &&
            game::pe32ShouldUseRandomAiDecision(
                rollWord, static_cast<std::uint32_t>(profile.difficulty),
                profile.pe32DifficultyTable)) {
          picked = 1u + (static_cast<std::size_t>(rollWord >> 8u) %
                         (cands.size() - 1u));
        }
        const auto &chosen = cands[picked];
        auto existingIt = std::find_if(
            strat.orders.begin(), strat.orders.end(), [&](const auto &o) {
              return !o.complete && ws.tick < o.expires &&
                     (o.source == sourceId || membersOverlap(o.members, members));
            });
        if (existingIt != strat.orders.end()) {
          if (existingIt->kind == chosen.kind)
            return;
          if (existingIt->kind == 8u &&
              (chosen.kind == 9u || chosen.kind == 11u))
            return;
          if (!chosen.emergency) {
            m::OwnerPreviousTask prev;
            prev.started = int(existingIt->started);
            prev.expires = std::max(int(existingIt->started) + 1,
                                    int(existingIt->expires));
            prev.value = strategicOrderBaselineScore(existingIt->kind);
            prev.completed = existingIt->complete;
            m::OwnerReplacementPolicy policy;
            if (c.native.regionalDanger && owner < 8u) {
              policy.ownerAvailable = true;
              policy.ownerNumerator = std::clamp(
                  int(c.native.regionalDanger->state.dangerTotals.at(owner)), 0,
                  1000000);
              policy.ownerDenominator = std::max(
                  0, int(c.native.regionalDanger->state.deductionTotals.at(
                         owner)));
            }
            if (!m::replaceOwnerTask(chosen.score, &prev,
                                     std::max(int(ws.tick), prev.started),
                                     policy))
              return;
          }
        }
        installStrategicOrderRecord(c, profile, commands, sourceId, owner,
                                    members, serial, chosen);
      };

  for (const auto &a : c.world.creatures) {
    if (!living(a) || !isCombatCreature(a.ai.type) || a.ai.owner < 0 ||
        a.ai.owner >= 8 || c.world.human.at(unsigned(a.ai.owner)) ||
        c.environment.ownerController.at(unsigned(a.ai.owner)) < 0)
      continue;
    const unsigned serial = ws.tick * 16u + unsigned(strat.orders.size()) + 1u;
    evaluateAndInstallFallbackSource(a.ai.slot, unsigned(a.ai.owner),
                                     {a.ai.slot}, serial);
  }
}

cs::NativeStrategicSourceServices buildNativeStrategicSourceServices(
    cs::Continuation &c, const Profile &profile,
    m::OwnedCreatureCommands &commands, const cs::NativeConsequences &) {
  cs::NativeStrategicSourceServices services;

  services.evaluateCandidates = [&c, &profile](unsigned owner,
                                               const std::vector<unsigned> &members,
                                               bool) {
    return evaluateStrategicCandidatesForMembers(c, profile, owner, members,
                                                 false);
  };

  services.blocksHostileKind6 = [&c](unsigned,
                                     const std::vector<unsigned> &members) {
    if (!c.native.wizards || !c.native.wizards->strategic.enabled)
      return false;
    return findStationedPoP(c, c.native.wizards->strategic, members).has_value();
  };

  services.blocksMergePartner = [&c](unsigned source, unsigned,
                                     const std::vector<unsigned> &members) {
    if (!c.native.wizards || !c.native.wizards->strategic.enabled)
      return false;
    const auto &ws = *c.native.wizards;
    const auto &strat = ws.strategic;
    if (findStationedPoP(c, strat, members).has_value())
      return true;
    for (const auto &ord : strat.orders) {
      if (ord.complete || ws.tick >= ord.expires || ord.source >= 0x8000u)
        continue;
      if ((ord.source == source || membersOverlap(ord.members, members)) &&
          (ord.kind == 8u || ord.kind == 10u || ord.kind == 12u ||
           ord.kind == 13u))
        return true;
    }
    return false;
  };

  services.prefersSplit = [&c](unsigned, unsigned owner,
                               const std::vector<unsigned> &members) {
    return strategicSquadPrefersSplit(c, owner, members);
  };

  services.cleanup = [&c, &profile](std::vector<unsigned> &completedSerials,
                                    std::vector<unsigned> &urgentRoots) {
    cleanupStrategicOrdersAndUrgentRoots(c, profile, completedSerials,
                                         urgentRoots);
  };

  services.installTask = [&c, &profile, &commands](
                             unsigned source, unsigned owner,
                             const std::vector<unsigned> &members,
                             unsigned serial,
                             const cs::NativeStrategicCandidate &cand) {
    installStrategicOrderRecord(c, profile, commands, source, owner, members,
                                serial, cand);
  };

  services.executeTask = [&c, &profile, &commands](unsigned serial,
                                                   int &budget) -> bool {
    if (!c.native.wizards)
      return false;
    auto &strat = c.native.wizards->strategic;
    for (auto &ord : strat.orders) {
      if (ord.serial == serial) {
        --budget;
        return executeStrategicOrderTick(c, profile, commands, ord);
      }
    }
    return false;
  };

  services.hasTask = [&c](unsigned serial) -> bool {
    if (!c.native.wizards)
      return false;
    const auto &orders = c.native.wizards->strategic.orders;
    return std::any_of(orders.begin(), orders.end(),
                       [serial](const auto &o) { return o.serial == serial; });
  };

  services.retireTask = [&c](unsigned serial) {
    if (!c.native.wizards)
      return;
    auto &orders = c.native.wizards->strategic.orders;
    orders.erase(std::remove_if(orders.begin(), orders.end(),
                                [serial](const auto &o) {
                                  return o.serial == serial;
                                }),
                 orders.end());
  };

  services.injectedOrderTask =
      [&c](unsigned source) -> std::optional<m::OwnerPreviousTask> {
    if (!c.native.wizards)
      return std::nullopt;
    const auto &ws = *c.native.wizards;
    for (const auto &ord : ws.strategic.orders) {
      if (ord.complete || ws.tick >= ord.expires || ord.source != source)
        continue;
      bool boundToPlanner = false;
      if (c.native.ownerSources) {
        for (const auto &row : c.native.ownerSources->planners) {
          if (row.planner && row.planner->activeSerial == ord.serial) {
            boundToPlanner = true;
            break;
          }
        }
      }
      if (!boundToPlanner) {
        m::OwnerPreviousTask prev;
        prev.started = int(ord.started);
        prev.expires = std::max(int(ord.started) + 1, int(ord.expires));
        prev.value = strategicOrderBaselineScore(ord.kind);
        prev.completed = ord.complete;
        return prev;
      }
    }
    return std::nullopt;
  };

  services.rollWeighted = [&c, &profile](unsigned owner,
                                         m::RandomState &rng) -> bool {
    // Exact Chaos.exe 0x004239ff..0x00423a5c: AIRandomness only rolls in
    // Campaign (gameMode == 0, non-empty navigationSeal), never in Quick Battle / MP.
    if (!c.native.wizards || !c.native.wizards->economy.originalRules ||
        profile.navigationSeal.empty() ||
        !hasActiveHostileHumanArmy(c, int(owner)))
      return false;
    const std::uint32_t word = m::nextRandom(rng);
    return game::pe32ShouldUseRandomAiDecision(
        word, static_cast<std::uint32_t>(profile.difficulty),
        profile.pe32DifficultyTable);
  };

  return services;
}

} // namespace mnm::encounter
