#include "strategic_ai_internal.hpp"
#include "../../reconstruction/creature-ai/regional_danger.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

namespace mnm::encounter::strategic_detail {
namespace {

struct ConcealedEvadePlan {
  m::Cell destination{};
  cs::NativeCampaignTailMetrics metrics{};
  unsigned detectorSlot = 0u;
  bool brokeSight = false;
};

std::optional<ConcealedEvadePlan> findConcealedEvadeDestination(
    cs::Continuation &c, const Profile &profile,
    cs::NativeCreatureGeometry &geometry, unsigned owner,
    const std::vector<unsigned> &members,
    cs::NativeCampaignScoreCache *scoreCache) {
  if (members.empty() || owner >= 8u)
    return std::nullopt;
  const auto &lead = c.world.creatures.at(members.front());
  if (!living(lead))
    return std::nullopt;
  const auto dims = c.world.dimensions;

  const m::AutonomousCreature *detector = nullptr;
  unsigned detectorDist = UINT32_MAX;
  for (const auto &other : c.world.creatures) {
    if (!living(other) || isAllied(c, int(owner), other.ai.owner))
      continue;
    const unsigned d = cellChebyshev(lead.ai.position, other.ai.position);
    if (d < detectorDist) {
      detectorDist = d;
      detector = &other;
    }
  }
  if (!detector)
    return std::nullopt;

  auto probeMetrics = [&](m::Cell dest) {
    return cs::probeNativeCampaignTailMetrics(
        c, profile.native, owner, members, dest, true, 150, scoreCache);
  };

  std::optional<ConcealedEvadePlan> best;
  bool bestExposed = true;
  int bestDanger = std::numeric_limits<int>::max();
  unsigned bestSep = 0u;
  int bestTravel = std::numeric_limits<int>::max();

  auto considerCell = [&](m::Cell targetCell, int standRadius) {
    auto stand = findStandNear(geometry, lead, targetCell, dims, standRadius);
    if (!stand || *stand == lead.ai.position)
      return;
    const auto metrics = probeMetrics(*stand);
    if (!metrics.reachable)
      return;
    const bool exposed = cellObservedByAnyHostile(c, profile, owner, *stand);
    const unsigned rawSep = cellChebyshev(*stand, detector->ai.position);
    const unsigned sep = std::min(rawSep, 16u);
    const int danger = metrics.destDanger;
    const int travel = metrics.travel;
    bool better = !best.has_value();
    if (!better) {
      if (exposed != bestExposed)
        better = !exposed;
      else if (danger != bestDanger)
        better = danger < bestDanger;
      else if (sep != bestSep)
        better = sep > bestSep;
      else
        better = travel < bestTravel;
    }
    if (better) {
      bestExposed = exposed;
      bestDanger = danger;
      bestSep = sep;
      bestTravel = travel;
      best = ConcealedEvadePlan{*stand, metrics, detector->ai.slot, !exposed};
    }
  };

  // 1. Search connected and nearby navigation regions (Chaos.exe 0x437ce0..0x4387ef).
  if (lead.region >= 0 && unsigned(lead.region) < c.native.regions.size()) {
    const auto &leadType = profile.native.types.at(lead.ai.type);
    const reconstruction::CreatureAcceptanceState accState{
        int(lead.ai.slot + 1u), int(lead.ai.type), int(lead.flag104),
        int(lead.ai.behavior), std::uint8_t(lead.block723),
        std::clamp(leadType.width, 0, 2), leadType.height,
        leadType.movementKind};
    const auto movParams = reconstruction::creature_movement_parameters(accState);
    for (const auto &edge :
         c.native.regions[unsigned(lead.region)].connections) {
      if (!m::regionConnectionAdmitted(edge, movParams) ||
          edge.destination < 0 ||
          unsigned(edge.destination) >= c.native.regions.size())
        continue;
      considerCell(c.native.regions[unsigned(edge.destination)].position, 3);
    }
  }
  for (std::size_t ri = 0; ri < c.native.regions.size(); ++ri) {
    const auto &r = c.native.regions[ri];
    const unsigned dLead = cellChebyshev(lead.ai.position, r.position);
    if (dLead < 3u || dLead > 16u)
      continue;
    considerCell(r.position, 3);
  }

  // 2. Search local tactical cover offsets away from and perpendicular to detector.
  const int ax = (lead.ai.position.x >= detector->ai.position.x) ? 1 : -1;
  const int ay = (lead.ai.position.y >= detector->ai.position.y) ? 1 : -1;
  const std::array<std::pair<int, int>, 7> dirs{{
      {ax, ay}, {ax, 0}, {0, ay}, {ax, -ay}, {-ax, ay}, {-ax, 0}, {0, -ay},
  }};
  for (int radius : {5, 8, 12}) {
    for (const auto &[dx, dy] : dirs) {
      const m::Cell cand{
          std::clamp(lead.ai.position.x + dx * radius, 1,
                     std::max(1, dims.x - 2)),
          std::clamp(lead.ai.position.y + dy * radius, 1,
                     std::max(1, dims.y - 2)),
          lead.ai.position.z};
      considerCell(cand, 3);
    }
  }
  return best;
}

struct StrategicCandidateContext {
  cs::Continuation &c;
  const Profile &profile;
  unsigned owner;
  const std::vector<unsigned> &members;
  bool wizardOnly;
  cs::NativeWizardState &ws;
  const cs::NativeStrategicState &strat;
  const m::AutonomousCreature &lead;
  cs::NativeCreatureGeometry geometry;
  m::Extent dims;
  std::optional<unsigned> stationedPi;
  bool wizardStationedOnPoP = false;
  const cs::NativeWizardController *wizCtrl = nullptr;
  int pOccupy = 120;
  int pCollect = 120;
  int pFood = 90;
  int pScout = 90;
  int pRetreat = 100;
  int pProtect = 90;
  int pEvade = 0;
  int pCautious = 0;
  cs::NativeCampaignScoreCache scoreCache;
  std::vector<cs::NativeStrategicCandidate> out;

  StrategicCandidateContext(cs::Continuation &cIn, const Profile &profileIn,
                            unsigned ownerIn,
                            const std::vector<unsigned> &membersIn,
                            bool wizardOnlyIn)
      : c(cIn), profile(profileIn), owner(ownerIn), members(membersIn),
        wizardOnly(wizardOnlyIn), ws(*cIn.native.wizards), strat(ws.strategic),
        lead(cIn.world.creatures.at(membersIn.front())),
        geometry(cIn, profileIn.native), dims(cIn.world.dimensions),
        stationedPi(findStationedPoP(cIn, ws.strategic, membersIn)),
        wizardStationedOnPoP(
            wizardOnlyIn &&
            std::any_of(ws.strategic.powerPoints.begin(),
                        ws.strategic.powerPoints.end(),
                        [&](const m::Cell &pt) {
                          return isOnExactPowerPoint(lead.ai.position, pt);
                        })),
        wizCtrl(findOwnerWizardConst(cIn, int(ownerIn))) {
    const bool hasSb = wizCtrl && wizCtrl->spellbook.enabled;
    const auto armySnap = buildAiArmySnapshot(c, int(owner), wizCtrl);
    const auto aiPrio =
        game::evaluateStrategicPriorities(profile.aiDecisionProfile, armySnap);
    auto modulateWeight = [](int base, double curve) -> int {
      if (base <= 0)
        return 0;
      const double factor = std::clamp(0.85 + 0.30 * curve, 0.70, 1.35);
      return std::max(1, int(std::lround(double(base) * factor)));
    };
    pOccupy = modulateWeight(
        hasSb ? std::max(0, wizCtrl->spellbook.occupyPowerPoint) : 120,
        aiPrio.capturePowerPointPriority);
    pCollect = modulateWeight(
        hasSb ? std::max(0, wizCtrl->spellbook.collectMana) : 120,
        aiPrio.collectManaItemsPriority);
    pFood = hasSb ? std::max(0, wizCtrl->spellbook.collectFood) : 90;
    pScout = modulateWeight(hasSb ? std::max(0, wizCtrl->spellbook.scout) : 90,
                            aiPrio.scoutPriority);
    pRetreat = modulateWeight(
        hasSb ? std::max(0, wizCtrl->spellbook.retreat) : 100,
        aiPrio.retreatWizardPriority);
    pProtect = modulateWeight(
        hasSb ? std::max(0, wizCtrl->spellbook.protectWizard) : 90,
        aiPrio.defendWizardPriority);
    pEvade = hasSb ? std::max(0, wizCtrl->spellbook.evadeDetection) : 0;
    pCautious = hasSb ? std::max(0, wizCtrl->spellbook.cautiousAttack) : 0;
  }

  cs::NativeCampaignTailMetrics probeMetrics(m::Cell dest, bool dangerPenalty,
                                             int expansionCap) {
    return cs::probeNativeCampaignTailMetrics(
        c, profile.native, owner, members, dest, dangerPenalty, expansionCap,
        &scoreCache);
  }

  bool powerPointClaimedByOther(unsigned ptIdx) const {
    return std::any_of(strat.orders.begin(), strat.orders.end(), [&](const auto &o) {
      return !o.complete && ws.tick < o.expires && o.owner == owner &&
             o.kind == 8 && o.targetIndex == ptIdx &&
             !membersOverlap(o.members, members);
    });
  }

  bool itemClaimedByOther(unsigned itemIdx) const {
    return std::any_of(strat.orders.begin(), strat.orders.end(), [&](const auto &o) {
      return !o.complete && ws.tick < o.expires && o.owner == owner &&
             o.kind == 9 && o.targetIndex == itemIdx &&
             !membersOverlap(o.members, members);
    });
  }

  void emit(unsigned kind, unsigned targetIndex, m::Cell dest, int travel,
            float score, bool emergency = false) {
    if (!std::isfinite(score))
      return;
    if (!emergency && score <= -1.0f)
      return;
    cs::NativeStrategicCandidate cand;
    cand.kind = kind;
    cand.targetIndex = targetIndex;
    cand.destination = dest;
    // Exact Chaos.exe 0x0040b3fb (exponentialRandom): the 9 strategic Brain 0
    // NextCandidate evaluators (0x432540..0x43d02d) draw task duration when
    // emitting each candidate, before ConsiderCandidate (0x4287ec/0x42888a).
    if (c.native.ownerSources && ws.economy.originalRules &&
        !profile.navigationSeal.empty()) {
      cand.duration = int(campaignStrategicTaskDuration(
          kind, travel, c.native.ownerSources->storage.sources.random));
    } else {
      const std::uint32_t durSeed =
          c.seed ^ (owner * 2654435761u) ^ (kind * 40503u) ^
          (lead.ai.slot * 12289u) ^ (targetIndex * 65537u) ^
          (static_cast<std::uint32_t>(dest.x & 0xFFFF) << 16) ^
          static_cast<std::uint32_t>(dest.y & 0xFFFF) ^
          static_cast<std::uint32_t>(travel);
      auto localRng = m::seedRandom(durSeed);
      cand.duration = int(campaignStrategicTaskDuration(kind, travel, localRng));
    }
    cand.score = std::clamp(score, -1.0f, 1.0f);
    cand.emergency = emergency;
    out.push_back(cand);
  }
};

bool evaluateHazardEscape(StrategicCandidateContext &ctx) {
  if (!isActorInsideHostileHazard(ctx.c, ctx.lead.ai.slot, ctx.lead.ai.position))
    return false;
  m::Cell escape = ctx.lead.ai.position;
  for (int dx : {-5, 5, 0}) {
    for (int dy : {-5, 5, 0}) {
      if (dx == 0 && dy == 0)
        continue;
      const m::Cell cand{
          std::clamp(ctx.lead.ai.position.x + dx, 1, std::max(1, ctx.dims.x - 2)),
          std::clamp(ctx.lead.ai.position.y + dy, 1, std::max(1, ctx.dims.y - 2)),
          ctx.lead.ai.position.z};
      if (!isActorInsideHostileHazard(ctx.c, ctx.lead.ai.slot, cand)) {
        if (auto stand = findStandNear(ctx.geometry, ctx.lead, cand, ctx.dims, 3)) {
          escape = *stand;
          break;
        }
      }
    }
  }
  if (escape == ctx.lead.ai.position)
    return false;
  const auto metrics = ctx.probeMetrics(escape, ctx.wizardOnly, 100);
  const auto brainScore = cs::scoreNativeCampaignTask(
      ctx.c, ctx.profile.native, 13u, ctx.owner, ctx.members, escape,
      {int(ctx.lead.ai.health), int(ctx.lead.ai.maximumHealth), metrics.travel,
       metrics.destDanger, metrics.startRisk, 0},
      100, {}, &ctx.scoreCache);
  ctx.emit(13u, 0u, escape, metrics.travel,
           std::max(brainScore.value_or(0.90f), 0.85f), true);
  return true;
}

void evaluateTotemOfLife(StrategicCandidateContext &ctx) {
  // Exact 0x0040eed0 case 13: Kind 13 tasks are gated on [wizard+0x952] (CollectFood) > 0.
  if (ctx.pFood <= 0 || ctx.wizardOnly ||
      ctx.lead.ai.health * 4u >= ctx.lead.ai.maximumHealth * 3u)
    return;
  std::optional<unsigned> bestTotem;
  unsigned bestDist = 20u;
  for (unsigned ei = 0; ei < ctx.ws.effects.size(); ++ei) {
    const auto &e = ctx.ws.effects[ei];
    if (!e.active || e.spell != 69 || !e.extended ||
        !isAllied(ctx.c, int(ctx.owner), int(e.extended->owner)))
      continue;
    const unsigned d = cellChebyshev(ctx.lead.ai.position, e.extended->aim);
    if (d > 2u && d < bestDist) {
      bestDist = d;
      bestTotem = ei;
    }
  }
  if (!bestTotem)
    return;
  const m::Cell totemPos = ctx.ws.effects[*bestTotem].extended->aim;
  const auto metrics = ctx.probeMetrics(totemPos, false, 100);
  if (!metrics.reachable)
    return;
  const auto brainScore = cs::scoreNativeCampaignTask(
      ctx.c, ctx.profile.native, 13u, ctx.owner, ctx.members, totemPos,
      {int(ctx.lead.ai.health), int(ctx.lead.ai.maximumHealth), metrics.travel,
       metrics.destDanger, metrics.startRisk, 0},
      100, {}, &ctx.scoreCache);
  ctx.emit(13u, *bestTotem, totemPos, metrics.travel,
           brainScore.value_or(0.70f), false);
}

void evaluateEvadeDetection(StrategicCandidateContext &ctx,
                            bool wizardLockedInMelee) {
  // Exact PE32 Kind 10 EvadeDetection (0x4378d0 / 0x437ce0 / 0x438828 / 0x438a00):
  // Standalone sight-breaking / concealment task for evasive wizards and squads
  // (works even at 100% HP when detected by a hostile or within enemy sight range;
  // defers to Retreat/Teleport when owner wizard hits 0x52a3a0 critical low-HP+danger).
  bool wizardCriticalLowHpDanger = false;
  if (ctx.wizardOnly) {
    const int dNum = ctx.c.native.regionalDanger
        ? int(ctx.c.native.regionalDanger->state.dangerTotals.at(ctx.owner))
        : 0;
    const int dDen = ctx.c.native.regionalDanger
        ? int(ctx.c.native.regionalDanger->state.deductionTotals.at(ctx.owner))
        : 0;
    wizardCriticalLowHpDanger = game::pe32AiWizardIsCriticalLowHealthAndDanger(
        true, ctx.lead.block7c != 0u, int(ctx.lead.ai.health),
        int(std::max(1u, ctx.lead.ai.maximumHealth)), dNum, dDen);
  }
  if (ctx.pEvade <= 0 || ctx.stationedPi || wizardLockedInMelee ||
      wizardCriticalLowHpDanger)
    return;
  const bool anyDetected = std::any_of(
      ctx.members.begin(), ctx.members.end(), [&](unsigned slot) {
        return isActorDetectedByHostile(ctx.c, ctx.profile, slot, ctx.owner);
      });
  bool hostileClosing = false;
  if (!anyDetected && ctx.lead.specialVision == 0u) {
    for (const auto &other : ctx.c.world.creatures) {
      if (!living(other) || isAllied(ctx.c, int(ctx.owner), other.ai.owner))
        continue;
      if (cellChebyshev(ctx.lead.ai.position, other.ai.position) <= 12u) {
        hostileClosing = true;
        break;
      }
    }
  }
  if (!anyDetected && !hostileClosing)
    return;
  if (auto evadePlan = findConcealedEvadeDestination(
          ctx.c, ctx.profile, ctx.geometry, ctx.owner, ctx.members,
          &ctx.scoreCache)) {
    const auto brainScore = cs::scoreNativeCampaignTask(
        ctx.c, ctx.profile.native, 10u, ctx.owner, ctx.members,
        evadePlan->destination,
        {evadePlan->metrics.travel, evadePlan->metrics.destDanger,
         evadePlan->metrics.startRisk, 0},
        ctx.pEvade, {evadePlan->detectorSlot}, &ctx.scoreCache);
    float score = brainScore.value_or(evadePlan->brokeSight ? 0.86f : 0.72f);
    if (evadePlan->brokeSight)
      score = std::clamp(score + 0.15f, -0.99f, 0.99f);
    const bool urgentEvade =
        anyDetected && (ctx.wizardOnly || ctx.pEvade >= 100);
    ctx.emit(10u, evadePlan->detectorSlot, evadePlan->destination,
             evadePlan->metrics.travel, score, urgentEvade);
  }
}

void evaluateRetreat(StrategicCandidateContext &ctx, bool wizardLockedInMelee) {
  const unsigned retreatPct =
      ctx.pRetreat <= 0
          ? 0u
          : static_cast<unsigned>(std::clamp(18 + ctx.pRetreat / 6, 20, 60));
  if (wizardLockedInMelee || retreatPct == 0u ||
      ctx.lead.ai.health * 100u >= ctx.lead.ai.maximumHealth * retreatPct)
    return;

  const m::AutonomousCreature *threat = nullptr;
  unsigned nearDist = 9u;
  for (const auto &other : ctx.c.world.creatures) {
    if (!living(other) || isAllied(ctx.c, int(ctx.owner), other.ai.owner))
      continue;
    const unsigned d = cellChebyshev(ctx.lead.ai.position, other.ai.position);
    if (d < nearDist) {
      nearDist = d;
      threat = &other;
    }
  }
  if (!threat)
    return;

  const int rx = ctx.lead.ai.position.x +
                 (ctx.lead.ai.position.x >= threat->ai.position.x ? 7 : -7);
  const int ry = ctx.lead.ai.position.y +
                 (ctx.lead.ai.position.y >= threat->ai.position.y ? 7 : -7);
  const m::Cell safe{std::clamp(rx, 1, std::max(1, ctx.dims.x - 2)),
                     std::clamp(ry, 1, std::max(1, ctx.dims.y - 2)),
                     ctx.lead.ai.position.z};
  std::optional<m::Cell> retreatStand =
      findStandNear(ctx.geometry, ctx.lead, safe, ctx.dims, 4);
  cs::NativeCampaignTailMetrics retreatMetrics;
  if (retreatStand) {
    retreatMetrics = ctx.probeMetrics(*retreatStand, true, 150);
    if (!retreatMetrics.reachable)
      retreatStand.reset();
  }
  if (!retreatStand && ctx.lead.region >= 0 &&
      unsigned(ctx.lead.region) < ctx.c.native.regions.size()) {
    const auto &leadType = ctx.profile.native.types.at(ctx.lead.ai.type);
    const reconstruction::CreatureAcceptanceState accState{
        int(ctx.lead.ai.slot + 1u), int(ctx.lead.ai.type), int(ctx.lead.flag104),
        int(ctx.lead.ai.behavior), std::uint8_t(ctx.lead.block723),
        std::clamp(leadType.width, 0, 2), leadType.height,
        leadType.movementKind};
    const auto movParams = reconstruction::creature_movement_parameters(accState);
    int bestRisk = std::numeric_limits<int>::max();
    unsigned bestThreatDist = 0u;
    for (const auto &edge :
         ctx.c.native.regions[unsigned(ctx.lead.region)].connections) {
      if (!m::regionConnectionAdmitted(edge, movParams) ||
          edge.destination < 0 ||
          unsigned(edge.destination) >= ctx.c.native.regions.size())
        continue;
      const auto &nr = ctx.c.native.regions[unsigned(edge.destination)];
      // Exact Chaos.exe 0x0043a647 -> 0x00414eb0: skip retreat regions that
      // contain a Place of Power occupied by an allied other owner.
      bool blockedByAlliedPoP = false;
      for (unsigned pi = 0; pi < ctx.strat.powerPoints.size(); ++pi) {
        const auto &pt = ctx.strat.powerPoints[pi];
        if (cellChebyshev(nr.position, pt) <= 6u &&
            powerPointOccupiedByAlly(ctx.c, ctx.profile, ctx.owner, pi)) {
          blockedByAlliedPoP = true;
          break;
        }
      }
      if (blockedByAlliedPoP)
        continue;
      const int rRisk = ctx.c.native.regionalDanger
                            ? m::regionDanger(ctx.lead, nr,
                                              ctx.c.native.regionalRiskPowers)
                            : 0;
      const unsigned dThreat = cellChebyshev(nr.position, threat->ai.position);
      if (rRisk < bestRisk || (rRisk == bestRisk && dThreat > bestThreatDist)) {
        if (auto candStand =
                findStandNear(ctx.geometry, ctx.lead, nr.position, ctx.dims, 3)) {
          const auto candMetrics = ctx.probeMetrics(*candStand, true, 150);
          if (candMetrics.reachable) {
            bestRisk = rRisk;
            bestThreatDist = dThreat;
            retreatStand = *candStand;
            retreatMetrics = candMetrics;
          }
        }
      }
    }
  }
  if (retreatStand && retreatMetrics.reachable) {
    const auto brainScore = cs::scoreNativeCampaignTask(
        ctx.c, ctx.profile.native, 12u, ctx.owner, ctx.members, *retreatStand,
        {retreatMetrics.travel, retreatMetrics.destDanger,
         retreatMetrics.startRisk, 0},
        ctx.pRetreat, {threat->ai.slot}, &ctx.scoreCache);
    const bool critical =
        ctx.lead.ai.health * 100u < ctx.lead.ai.maximumHealth * 35u;
    ctx.emit(12u, threat->ai.slot, *retreatStand, retreatMetrics.travel,
             brainScore.value_or(0.85f), critical);
  }
}

void evaluateGuardWizard(StrategicCandidateContext &ctx) {
  if (ctx.pProtect <= 0 || !ctx.wizCtrl)
    return;
  // Exact Chaos.exe 0x0043c66c -> 0x0040a860: Protect Wizard (Kind 14) rejects
  // observation groups consisting solely of a single wizard ({0, 24, 25, 26}).
  std::vector<std::uint32_t> memberSpecies;
  memberSpecies.reserve(ctx.members.size());
  for (unsigned slot : ctx.members) {
    if (slot < ctx.c.world.creatures.size())
      memberSpecies.push_back(ctx.c.world.creatures[slot].ai.type);
  }
  if (game::pe32AiGroupIsSoleWizard(memberSpecies))
    return;
  const auto &wiz = ctx.c.world.creatures.at(ctx.wizCtrl->actor);
  if (!living(wiz))
    return;
  std::optional<unsigned> attacker;
  unsigned bestDist =
      5u + static_cast<unsigned>(std::clamp(ctx.pProtect / 30, 1, 7));
  for (const auto &other : ctx.c.world.creatures) {
    if (!living(other) || isAllied(ctx.c, int(ctx.owner), other.ai.owner))
      continue;
    const unsigned d = cellChebyshev(wiz.ai.position, other.ai.position);
    if (d < bestDist && other.ai.visible[ctx.owner]) {
      bestDist = d;
      attacker = other.ai.slot;
    }
  }
  if (!attacker)
    return;
  const auto metrics = ctx.probeMetrics(wiz.ai.position, false, 120);
  if (!metrics.reachable)
    return;
  const auto brainScore = cs::scoreNativeCampaignTask(
      ctx.c, ctx.profile.native, 14u, ctx.owner, ctx.members, wiz.ai.position,
      {metrics.nearestObsRadius, metrics.obsRadius, metrics.travel,
       metrics.destDanger, metrics.startRisk, 0},
      ctx.pProtect, {*attacker}, &ctx.scoreCache);
  ctx.emit(14u, *attacker, wiz.ai.position, metrics.travel,
           brainScore.value_or(0.80f), false);
}

void evaluateOccupyPowerPoint(StrategicCandidateContext &ctx) {
  if (ctx.pOccupy <= 0 || ctx.strat.powerPoints.empty())
    return;
  for (unsigned pi = 0; pi < ctx.strat.powerPoints.size(); ++pi) {
    if (ctx.stationedPi && pi != *ctx.stationedPi)
      continue;
    if (ctx.powerPointClaimedByOther(pi))
      continue;
    // Exact Chaos.exe 0x0043480e -> 0x00414eb0: skip PoPs occupied by another
    // allied owner's stationed creature within 3D toroidal radius 3.
    if (powerPointOccupiedByAlly(ctx.c, ctx.profile, ctx.owner, pi))
      continue;
    const auto &pt = ctx.strat.powerPoints[pi];
    const bool friendlyHeldByOther =
        powerPointHeldByOtherFriendly(ctx.c, ctx.owner, ctx.members, pt);
    bool enemyHeld = false;
    if (const auto obsHolder =
            cs::nativeObservedPowerPointHolder(ctx.c, pi, int(ctx.owner));
        obsHolder.has_value()) {
      // Exact Chaos.exe 0x0052B8A0 / 0x0040E6CA..0x0040E6E8: prefer observed
      // Place-of-Power holder intel over omniscient fog-of-war peeking.
      enemyHeld = (*obsHolder >= 0 && !isAllied(ctx.c, int(ctx.owner), *obsHolder));
    } else {
      for (const auto &a : ctx.c.world.creatures) {
        if (!living(a) || isAllied(ctx.c, int(ctx.owner), a.ai.owner))
          continue;
        if (ctx.c.native.ownerVisibility && a.ai.visible.at(ctx.owner) == 0u)
          continue;
        if (cellChebyshev(a.ai.position, pt) <= 1 &&
            std::abs(a.ai.position.z - pt.z) <= 1) {
          enemyHeld = true;
          break;
        }
      }
    }
    if (friendlyHeldByOther && !enemyHeld)
      continue;
    const unsigned d = cellChebyshev(ctx.lead.ai.position, pt);
    if (d >= 28u)
      continue;
    const auto metrics = ctx.probeMetrics(pt, false, 250);
    if (!metrics.reachable)
      continue;
    const auto brainScore = cs::scoreNativeCampaignTask(
        ctx.c, ctx.profile.native, 8u, ctx.owner, ctx.members, pt,
        {metrics.nearestObsRadius, metrics.obsRadius, metrics.travel,
         metrics.destDanger, metrics.startRisk, 0},
        ctx.pOccupy, {}, &ctx.scoreCache);
    const float contestBonus = enemyHeld ? 1.15f : 1.0f;
    const float fallbackScore = std::clamp(
        ((float(ctx.pOccupy) * contestBonus) / (1.0f + 0.10f * float(d))) / 150.0f,
        0.01f, 0.99f);
    ctx.emit(8u, pi, pt, metrics.travel, brainScore.value_or(fallbackScore),
             false);
  }
}

void evaluateCollectItems(StrategicCandidateContext &ctx) {
  if (ctx.stationedPi || ctx.wizardStationedOnPoP ||
      (ctx.pCollect <= 0 && ctx.pFood <= 0) ||
      (ctx.strat.items.empty() && ctx.c.native.worldObjects.empty()))
    return;
  const bool injured = ctx.lead.ai.health * 5u < ctx.lead.ai.maximumHealth * 4u;
  auto considerItem = [&](unsigned targetIdx, m::Cell pos, bool isFood) {
    // Exact Chaos.exe Kind 9 CollectItem (owner_campaign_tasks.cpp:30,
    // owner_campaign_candidates.cpp:71): non-food items (mana sprites /
    // artifacts, effect.kind == 19) are strictly wizard-only; ordinary
    // combat creatures may only collect Food (Kind 13).
    if (!isFood && ctx.ws.economy.originalRules && !ctx.wizardOnly)
      return;
    if (ctx.itemClaimedByOther(targetIdx))
      return;
    const int weight = isFood ? ctx.pFood : ctx.pCollect;
    if (weight <= 0)
      return;
    if (isFood && ctx.lead.ai.health >= ctx.lead.ai.maximumHealth)
      return;
    const unsigned d = cellChebyshev(ctx.lead.ai.position, pos);
    if (d >= 24u)
      return;
    const auto metrics = ctx.probeMetrics(pos, !isFood, 250);
    if (!metrics.reachable)
      return;
    const std::vector<unsigned> itemScorerMembers =
        (!isFood && ctx.wizCtrl &&
         living(ctx.c.world.creatures.at(ctx.wizCtrl->actor)))
            ? std::vector<unsigned>{ctx.wizCtrl->actor}
            : ctx.members;
    const auto brainScore = !isFood
        ? cs::scoreNativeCampaignTask(
              ctx.c, ctx.profile.native, 9u, ctx.owner, itemScorerMembers,
              pos, {metrics.travel, metrics.destDanger, metrics.startRisk, 0},
              weight, {}, &ctx.scoreCache)
        : cs::scoreNativeCampaignTask(
              ctx.c, ctx.profile.native, 13u, ctx.owner, ctx.members, pos,
              {int(ctx.lead.ai.health), int(ctx.lead.ai.maximumHealth),
               metrics.travel, metrics.destDanger, metrics.startRisk, 0},
              weight, {}, &ctx.scoreCache);
    const float needBoost = (isFood && injured) ? 1.35f : 1.0f;
    const float fallbackScore = std::clamp(
        ((float(weight) * needBoost) / (1.0f + 0.10f * float(d))) / 150.0f,
        0.01f, 0.99f);
    ctx.emit(9u, targetIdx, pos, metrics.travel,
             brainScore.value_or(fallbackScore), false);
  };
  for (unsigned ii = 0; ii < ctx.strat.items.size(); ++ii) {
    const auto &item = ctx.strat.items[ii];
    if (!item.active)
      continue;
    considerItem(ii, item.position, item.kind == cs::NativeMapItemKind::food);
  }
  for (unsigned wi = 0; wi < ctx.c.native.worldObjects.size(); ++wi) {
    const auto &obj = ctx.c.native.worldObjects[wi];
    if (!obj.active)
      continue;
    if (obj.owner == 2 &&
        obj.category == cs::NativeWorldObjectKind::manaArtifact &&
        obj.objectType == 19u && obj.maximumHealth == 7u)
      continue;
    const bool isFood = obj.category == cs::NativeWorldObjectKind::food;
    const bool isManaSprite =
        obj.category == cs::NativeWorldObjectKind::manaArtifact &&
        obj.objectType == 19u;
    if (!isFood && !isManaSprite)
      continue;
    considerItem(kWorldObjectItemTag | wi, obj.position, isFood);
  }
}

void evaluateScout(StrategicCandidateContext &ctx) {
  if (ctx.stationedPi || ctx.wizardStationedOnPoP || ctx.pScout <= 0 ||
      ctx.c.native.regions.empty())
    return;
  for (const auto &other : ctx.c.world.creatures) {
    if (living(other) && !isAllied(ctx.c, int(ctx.owner), other.ai.owner) &&
        other.ai.visible[ctx.owner])
      return;
  }
  std::vector<unsigned> localRegions;
  for (unsigned ri = 0; ri < ctx.c.native.regions.size(); ++ri) {
    const unsigned d =
        cellChebyshev(ctx.lead.ai.position, ctx.c.native.regions[ri].position);
    if (d >= 3u && d <= 16u)
      localRegions.push_back(ri);
  }
  std::uint32_t rval = 0u;
  if (ctx.c.native.ownerSources && ctx.ws.economy.originalRules &&
      !ctx.profile.navigationSeal.empty()) {
    // Exact Chaos.exe 0x00438d6c (Scout region pick) on shared 0x006a29d8.
    rval = m::nextRandom(ctx.c.native.ownerSources->storage.sources.random) &
           0x7fffffffu;
  } else {
    auto scoutRng = ctx.ws.random;
    rval = m::nextRandom(scoutRng) & 0x7fffffffu;
  }
  const unsigned regionIdx =
      !localRegions.empty()
          ? localRegions[rval % localRegions.size()]
          : (rval % unsigned(ctx.c.native.regions.size()));
  const m::Cell goal = ctx.c.native.regions[regionIdx].position;
  if (auto stand = findStandNear(ctx.geometry, ctx.lead, goal, ctx.dims, 4)) {
    const auto metrics = ctx.probeMetrics(*stand, false, 120);
    if (metrics.reachable) {
      const auto brainScore = cs::scoreNativeCampaignTask(
          ctx.c, ctx.profile.native, 11u, ctx.owner, ctx.members, *stand,
          {metrics.travel, metrics.destDanger, metrics.startRisk, 0}, ctx.pScout,
          {}, &ctx.scoreCache);
      const float fallbackScore =
          std::clamp((float(ctx.pScout) * 0.40f) / 150.0f, 0.01f, 0.99f);
      ctx.emit(11u, regionIdx, *stand, metrics.travel,
               brainScore.value_or(fallbackScore), false);
    }
  }
}

void evaluateCautiousAttack(StrategicCandidateContext &ctx) {
  if (ctx.stationedPi || ctx.pCautious <= 0)
    return;
  // Exact Chaos.exe 0x00423a18 -> 0x00466980 (ArmyManager::HasActiveHostileArmy):
  // skip cautious-attack evaluation when no active hostile army exists for owner.
  std::array<game::Pe32ArmyHostilityEntry, game::kPe32ArmySlotCount> armies{};
  for (std::size_t a = 0; a < game::kPe32ArmySlotCount; ++a) {
    bool hasLivingUnit = false;
    for (const auto &cr : ctx.c.world.creatures) {
      if (living(cr) && cr.ai.owner == int(a)) {
        hasLivingUnit = true;
        break;
      }
    }
    armies[a].active = hasLivingUnit;
    armies[a].initialized4 = hasLivingUnit;
    for (std::size_t b = 0; b < game::kPe32ArmySlotCount; ++b)
      armies[a].alliedWith[b] = isAllied(ctx.c, int(a), int(b));
  }
  if (!game::pe32ArmyManagerHasActiveHostileArmy(int(ctx.owner), armies))
    return;
  std::vector<game::Pe32AiClusterUnit> visibleEnemyUnits;
  for (const auto &other : ctx.c.world.creatures) {
    if (!living(other) || isAllied(ctx.c, int(ctx.owner), other.ai.owner) ||
        !other.ai.visible[ctx.owner])
      continue;
    const bool flier = other.flag104 != 0u || other.ai.flying != 0u ||
                       (other.ai.type < ctx.profile.native.types.size() &&
                        ctx.profile.native.types[other.ai.type].canFly);
    const int reg =
        (other.region >= 0 &&
         std::size_t(other.region) < ctx.c.native.regions.size())
            ? other.region
            : -1;
    visibleEnemyUnits.push_back({other.ai.slot, other.ai.position.x,
                                 other.ai.position.y, other.ai.position.z,
                                 flier, int(std::max(1u, other.ai.health)),
                                 reg});
  }
  if (visibleEnemyUnits.empty())
    return;
  const auto enemyClusters =
      clusterOwnerUnitsLive(ctx.c, ctx.profile, visibleEnemyUnits);
  for (const auto &cl : enemyClusters) {
    const m::Cell clCenter{cl.centroid.x, cl.centroid.y, cl.centroid.z};
    const unsigned d = cellChebyshev(ctx.lead.ai.position, clCenter);
    if (d > 36u)
      continue;
    const auto metrics = ctx.probeMetrics(clCenter, false, 120);
    if (!metrics.reachable)
      continue;
    const int spreadSqrt =
        cl.spread > 0 ? int(std::sqrt(double(cl.spread))) : 0;
    const auto brainScore = cs::scoreNativeCampaignTask(
        ctx.c, ctx.profile.native, 7u, ctx.owner, ctx.members, clCenter,
        {spreadSqrt, metrics.travel, metrics.destDanger, metrics.startRisk, 0},
        ctx.pCautious, cl.members, &ctx.scoreCache);
    const float fallbackScore = std::clamp(
        (float(ctx.pCautious) / (1.0f + 0.08f * float(d))) / 140.0f, 0.01f, 0.99f);
    ctx.emit(7u, cl.members.front(), clCenter, metrics.travel,
             brainScore.value_or(fallbackScore), false);
  }
}

} // namespace

std::vector<cs::NativeStrategicCandidate> evaluateStrategicCandidatesForMembers(
    cs::Continuation &c, const Profile &profile, unsigned owner,
    const std::vector<unsigned> &members, bool wizardOnly,
    bool allowPassive) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled ||
      members.empty() || owner >= 8u || c.world.human.at(owner) ||
      c.environment.ownerController.at(owner) < 0)
    return {};
  if (!living(c.world.creatures.at(members.front())))
    return {};

  StrategicCandidateContext ctx(c, profile, owner, members, wizardOnly);

  // Kind 13: Emergency AoE Hazard Escape (short-circuits on emergency escape).
  if (evaluateHazardEscape(ctx))
    return ctx.out;
  // Kind 13: Friendly Totem of Life.
  evaluateTotemOfLife(ctx);

  const bool wizardLockedInMelee =
      ctx.wizardOnly &&
      (ctx.lead.ai.engaged || ctx.lead.ai.behavior == 3 ||
       ctx.lead.ai.behavior == 8 || ctx.lead.ai.behavior == 9);
  // Kind 10: Evade Detection (Chaos.exe 0x437ce0 / 0x438828 / 0x438a00 / 0x40ee06).
  evaluateEvadeDetection(ctx, wizardLockedInMelee);
  // Kind 12: Retreat when injured/threatened.
  evaluateRetreat(ctx, wizardLockedInMelee);
  if (ctx.wizardOnly && !allowPassive) {
    // Exact Chaos.exe Kind 9 CollectItem (owner_campaign_tasks.cpp:30,
    // owner_campaign_candidates.cpp:71): Mana Sprite / map artifact pickup
    // (effect.kind == 19) is strictly wizard-only and runs on the wizard's
    // Brain 0 cadence whenever not stationed on a PoP or engaged in melee,
    // even when the wizard has an owned squad and is not mana-starved.
    if (ctx.ws.economy.originalRules && ctx.ws.tick > 2u &&
        !ctx.lead.ai.engaged && ctx.lead.ai.behavior != 9)
      evaluateCollectItems(ctx);
    return ctx.out;
  }

  // Kind 14: Guard Wizard when commander is threatened.
  if (!ctx.wizardOnly)
    evaluateGuardWizard(ctx);
  // Don't interrupt a squad actively engaged in melee for passive tasks;
  // long-range approach walking (behavior == 3, !engaged) remains replannable
  // for higher-priority objectives like Kind 8 PoP relief (Chaos.exe sight_pop T35).
  if (ctx.lead.ai.engaged || ctx.lead.ai.behavior == 9)
    return ctx.out;

  // Kind 8: Occupy Power Point.
  evaluateOccupyPowerPoint(ctx);
  // Kind 9: Collect active Map Item.
  evaluateCollectItems(ctx);
  // Kind 11: Scout unexplored regions when no enemies are sighted.
  evaluateScout(ctx);
  // Kind 7: Cautious Attack (Chaos.exe 0x004330c0 / 0x00433cd0).
  if (!ctx.wizardOnly)
    evaluateCautiousAttack(ctx);

  return ctx.out;
}

} // namespace mnm::encounter::strategic_detail
