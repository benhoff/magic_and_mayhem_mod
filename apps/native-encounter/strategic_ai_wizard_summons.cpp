#include "strategic_ai_internal.hpp"
#include "encounter_projectiles.hpp"
#include "../../game/simulation/pe32_los_raycast.hpp"
#include "../../game/simulation/pe32_spell_ai_offense.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_summon_score.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace mnm::encounter::strategic_detail {
namespace {

game::Pe32AiCreatureMetrics
buildSpeciesCandidateMetrics(const LoadedSpecies &sp, bool forceUndead = false) {
  game::Pe32AiCreatureMetrics out;
  out.species = sp.type;
  out.health = int(sp.maximumHealth);
  out.maxSpeed = std::max(
      0, sp.nativeType.scalar.type_3c > 0
             ? int(sp.nativeType.scalar.type_3c)
             : std::max(0, sp.nativeType.routeCostFactor));
  out.magicResist = int(sp.magicResist);
  out.intelligence = int(sp.intelligence);
  out.bravery = sp.bravery;
  out.isUndead = forceUndead || sp.isUndead;
  out.canFly = sp.canFly;
  out.isWizard = false;
  out.hthRow = sp.hth;
  out.lrcRow = sp.lrc;
  return out;
}

} // namespace

// 6. Summoning (all 23 dynamic species, 52 Raise Dead, 86 Illusion)
void evaluateWizardSummonSpells(WizardTacticalContext &ctx) {
  const auto &c = ctx.c;
  const auto &s = ctx.s;
  const auto &v = ctx.v;
  const auto &wizard = ctx.wizard;

  // Exact Chaos.exe brain1 Kind-15 (0x4420d0 / 0x4422a0 / 0x4426d0):
  //  - Does NOT require visible enemies; proactively builds army up to capacity - 2
  //    when unthreatened, unlocking the remaining 2 slots under danger (ratio >= 0.2
  //    or nearby enemy within 10 tiles).
  const unsigned summonCap = v.spellbook.enabled ? v.spellbook.controlLimit : 4u;
  double dangerRatio = 0.0;
  if (c.native.regionalDanger && ctx.owner >= 0 && ctx.owner < 8) {
    const auto &st = c.native.regionalDanger->state;
    dangerRatio = double(st.dangerTotals.at(unsigned(ctx.owner))) /
                  double(st.deductionTotals.at(unsigned(ctx.owner)) + 1);
  }
  bool nearbyEnemyThreat = false;
  for (unsigned eid : ctx.enemies) {
    if (cellChebyshev(wizard.ai.position, c.world.creatures[eid].ai.position) <= 10u) {
      nearbyEnemyThreat = true;
      break;
    }
  }
  const bool capacityAdmitted =
      ctx.ownedCombatCount < summonCap &&
      (ctx.ownedCombatCount + 2u < summonCap || dangerRatio >= 0.2 ||
       wizard.ai.health < wizard.ai.maximumHealth ||
       (ctx.profile.difficulty == game::CampaignDifficulty::initiate &&
        summonCap <= 3u && nearbyEnemyThreat) ||
       (!s.economy.originalRules &&
        (nearbyEnemyThreat || (summonCap <= 2u && !ctx.enemies.empty()))));
  if (!capacityAdmitted || ctx.profile.dynamicSpecies.empty())
    return;

  unsigned freeSlots = 0;
  for (const auto &member : c.world.creatures)
    if (cs::nativeWorldSummonAvailable(c, member.ai.slot))
      ++freeSlots;
  if (freeSlots == 0)
    return;

  std::vector<unsigned> learnedSpecies;
  for (unsigned sp : allCreatureSpecies())
    // Exact Chaos.exe 0x004420d0 (prepareCampaignSummonTask): Kind 15
    // restricts combat summons to species 1..21 and 23 (skipping 22 Spying Eye,
    // which is evaluated by Kind 16 below).
    if (sp != 22u && v.learned[sp] && ctx.profile.dynamicSpecies.count(sp) != 0)
      learnedSpecies.push_back(sp);
  if (!learnedSpecies.empty()) {
    std::vector<unsigned> friendlySpecies;
    for (unsigned aid : ctx.allies) {
      const auto &a = c.world.creatures[aid];
      if (a.ai.owner == ctx.owner && isCombatCreature(a.ai.type))
        friendlySpecies.push_back(a.ai.type);
    }
    constexpr double capacityWeight = 0x1.999999999999ap-3; // 0.2 (0x5c5b90)
    const double capBonus =
        capacityWeight -
        m::campaign_summon::scoreProduct(double(ctx.ownedCombatCount),
                                         capacityWeight) /
            double(std::max(1u, summonCap));
    // Exact PE32 Kind-15 PrepareSummon (0x0044220F) + AiScoreCreatureProfile (0x0040F1B0)
    // + Kind-15 capacity/diversity/hostile-mirror + AiScoreSpellCast (0x0040EC70, w=55).
    const double summonBaseScore = game::pe32AiComputeSummonBaseScore(
        ctx.friendlyMetrics, ctx.enemyMetrics, ctx.undeadMask, ctx.aiSlots,
        ctx.strengthMods);
    const unsigned start = (s.summons + v.actor) % unsigned(learnedSpecies.size());
    unsigned bestSp = 0u;
    int bestSpWait = 0;
    float bestSpScore = -2.0f;
    for (unsigned k = 0; k < learnedSpecies.size(); ++k) {
      const unsigned cand = learnedSpecies[(start + k) % learnedSpecies.size()];
      const int w = ctx.spellWaitOf(cand);
      if (w < 0 || w > WizardTacticalContext::kMaxManaWaitTicks)
        continue;
      // Exact Chaos.exe Kind-15 Summon planning cost (owner_campaign_summon.cpp:146).
      ctx.brainCostUnits += 2;
      const auto &candSpecies = ctx.profile.dynamicSpecies.at(cand);
      const auto prof = ctx.scoreCreatureProfile(
          buildSpeciesCandidateMetrics(candSpecies), summonBaseScore,
          ctx.threatMetrics);
      const std::size_t matching = std::size_t(
          std::count(friendlySpecies.begin(), friendlySpecies.end(), cand));
      float spScore = m::campaign_summon::clampScore(prof.finalScore + capBonus);
      spScore = m::campaign_summon::groupScore(
          spScore, friendlySpecies.size(), matching, learnedSpecies.size());
      // Exact Chaos.exe 0x0044256f (owner_campaign_summon.cpp:20):
      // apply the -0.25 hostile mirror penalty ONLY when a visible hostile of
      // the candidate species is a King (rank == 2).
      const bool seenHostileKingSame = std::any_of(
          ctx.enemies.begin(), ctx.enemies.end(), [&](unsigned eid) {
            return c.world.creatures[eid].ai.type == cand &&
                   ctx.metricsOf(eid).rank == 2;
          });
      if (seenHostileKingSame)
        spScore = m::campaign_summon::enemyPenalty(spScore);
      const float finalCandScore = float(
          ctx.applySpellCastCostAndPrior(double(spScore), 55.0, cand, unsigned(w)));
      if (finalCandScore > bestSpScore) {
        bestSpScore = finalCandScore;
        bestSp = cand;
        bestSpWait = w;
      }
    }
    if (bestSp != 0u) {
      // Exact Chaos.exe Kind 15 (0x004426d0 -> 0x00442827 / 0x00442adf / 0x00442db0 ->
      // 0x00417350 StepOneCellTowardCreature): step from nearest visible hostile (or
      // midpoint) toward the wizard along unoccupied air cells to place the summon
      // between the threat and wizard within summon range.
      m::Cell summonAim = wizard.ai.position;
      const auto dims = c.world.dimensions;
      auto isStandableAir = [&](m::Cell q) -> bool {
        if (q.x < 0 || q.x >= dims.x || q.y < 0 || q.y >= dims.y ||
            q.z < 1 || q.z >= dims.z)
          return false;
        const std::size_t curIdx =
            (std::size_t(q.z) * std::size_t(dims.y) + std::size_t(q.y)) *
                std::size_t(dims.x) +
            std::size_t(q.x);
        const std::size_t belowIdx =
            (std::size_t(q.z - 1) * std::size_t(dims.y) + std::size_t(q.y)) *
                std::size_t(dims.x) +
            std::size_t(q.x);
        if (curIdx >= c.native.cells.size() || belowIdx >= c.native.cells.size())
          return false;
        const auto &curCell = c.native.cells[curIdx];
        if (curCell.kind != 0u || (curCell.flags & 0x4000u) != 0u ||
            curCell.occupant != 0xffffu)
          return false;
        const auto bk = c.native.cells[belowIdx].kind;
        return bk != 0u && bk < ctx.profile.native.terrain.size() &&
               ctx.profile.native.terrain[bk].classification_94 == 0x10 &&
               (ctx.profile.native.terrain[bk].flags_b0 & 0x08u) != 0u;
      };
      auto canThrowSummonTo = [&](m::Cell q) -> bool {
        if (!s.economy.originalRules)
          return true;
        // Exact Chaos.exe THROWCAST (0x004883f0): 3D parabolic path length accDist/2
        // must stay <= spellRange*32 + 32 before touching ground, so stepping to the
        // exact extreme edge tile (Chebyshev == Range) on high-arc throws expires
        // mid-air 1 tick short of landing (e.g. Medieval_R3 Ariadne Unicorn at dx=7).
        const unsigned maxArcTiles =
            ctx.spellRangeOf(bestSp) >= 3u ? (ctx.spellRangeOf(bestSp) - 1u) : ctx.spellRangeOf(bestSp);
        if (cellChebyshev(wizard.ai.position, q) > maxArcTiles)
          return false;
        return hasClearBallisticThrowArc(c, ctx.profile, v.actor, q, bestSp);
      };
      if (!ctx.enemies.empty()) {
        auto trySteppedAim = [&](m::Cell start) -> std::optional<m::Cell> {
          m::Cell cur = start;
          for (int step = 0; step < 6; ++step) {
            const auto next =
                stepOneCellTowardCreature(c, ctx.profile, cur, wizard.ai.position);
            if (!next)
              break;
            cur = *next;
            if (cur == wizard.ai.position)
              break;
            if (ctx.inRangeCell(bestSp, cur) && isStandableAir(cur) &&
                canThrowSummonTo(cur))
              return cur;
          }
          return std::nullopt;
        };
        if (const auto fromEnemy = trySteppedAim(ctx.closestEnemyPos)) {
          summonAim = *fromEnemy;
        } else {
          const m::Cell mid{(ctx.closestEnemyPos.x + wizard.ai.position.x) / 2,
                            (ctx.closestEnemyPos.y + wizard.ai.position.y) / 2,
                            (ctx.closestEnemyPos.z + wizard.ai.position.z) / 2};
          if (const auto fromMid = trySteppedAim(mid))
            summonAim = *fromMid;
        }
      }
      // Exact Chaos.exe Kind 15 fallback (0x004426d0 -> 0x00442e65):
      // self-centered AI summon passes wizard.finePosition (x*32, y*32, fineZ)
      // to CastSpell; only displace to an adjacent cell within 1..2 tiles when
      // the self-centered throw arc itself is obstructed.
      if (summonAim == wizard.ai.position && s.economy.originalRules &&
          !hasClearBallisticThrowArc(c, ctx.profile, v.actor, wizard.ai.position,
                                     bestSp, std::nullopt, 0, wizard.finePosition)) {
        int bestDistSq = std::numeric_limits<int>::max();
        const m::Cell biasTarget =
            ctx.enemies.empty() ? wizard.ai.position : ctx.closestEnemyPos;
        for (int r = 1; r <= 2 && summonAim == wizard.ai.position; ++r) {
          for (int dy = -r; dy <= r; ++dy) {
            for (int dx = -r; dx <= r; ++dx) {
              if (std::max(std::abs(dx), std::abs(dy)) != r)
                continue;
              for (int dz : {0, 1, -1}) {
                const m::Cell q{wizard.ai.position.x + dx,
                                wizard.ai.position.y + dy,
                                wizard.ai.position.z + dz};
                if (!ctx.inRangeCell(bestSp, q) || !isStandableAir(q) ||
                    !canThrowSummonTo(q))
                  continue;
                const int ddx = q.x - biasTarget.x;
                const int ddy = q.y - biasTarget.y;
                const int dSq = ddx * ddx + ddy * ddy;
                if (dSq < bestDistSq) {
                  bestDistSq = dSq;
                  summonAim = q;
                }
              }
            }
          }
        }
      }
      ctx.consider(bestSp, v.actor, summonAim, bestSpScore, bestSpWait);
    }
  }

  // Exact Chaos.exe 0x00449020 (TaskKind26::PrepareRaiseDead, owner_campaign_scout_raise.cpp):
  // - Requires control-limit headroom (used < limit).
  // - Requires either an active registered corpse OR a graveyard tile within
  //   SPELL[52].Range / 2 (shr ebx, 1 at 0x004491f6); never falls back to wizard.position.
  if (ctx.readyNow(52) && ctx.ownedCombatCount < summonCap) {
    const unsigned rdRange = unsigned(std::max(1, s.spells.at(52).range));
    std::optional<m::Cell> rdTarget =
        findNearestRegisteredCorpse(c, wizard.ai.position, rdRange);
    if (!rdTarget) {
      const auto dims = c.world.dimensions;
      const bool wrapToroidal = ctx.profile.navigationSeal.empty();
      auto isGraveyardTile = [&](std::int32_t x, std::int32_t y, std::int32_t z) -> bool {
        const auto info = ctx.probeCellForAi(x, y, z);
        return info.tileId != 0u &&
               (info.flagsB0 & game::kPe32TerrainFlagGraveyard) != 0u;
      };
      const auto buildGraveCacheDirect = [&]() -> std::vector<game::Pe32AiGridCell> {
        std::vector<game::Pe32AiGridCell> out;
        const auto &terrain = ctx.profile.native.terrain;
        const std::size_t tCount = terrain.size();
        bool anyGraveDef = false;
        for (std::size_t k = 1u; k < tCount; ++k) {
          if ((terrain[k].flags_b0 & game::kPe32TerrainFlagGraveyard) != 0u) {
            anyGraveDef = true;
            break;
          }
        }
        if (!anyGraveDef || dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
          return out;
        const auto *cells = c.native.cells.data();
        const std::size_t nCells = c.native.cells.size();
        const std::size_t plane = std::size_t(dims.x) * std::size_t(dims.y);
        for (int z = 0; z < dims.z; ++z) {
          const std::size_t zBase = std::size_t(z) * plane;
          for (int y = 0; y < dims.y; ++y) {
            const std::size_t rowBase = zBase + std::size_t(y) * std::size_t(dims.x);
            if (rowBase + std::size_t(dims.x) > nCells)
              break;
            for (int x = 0; x < dims.x; ++x) {
              const std::uint16_t k = cells[rowBase + std::size_t(x)].kind;
              if (k != 0u && k < tCount &&
                  (terrain[k].flags_b0 & game::kPe32TerrainFlagGraveyard) != 0u) {
                out.push_back({x, y, z});
              }
            }
          }
        }
        return out;
      };
      std::vector<game::Pe32AiGridCell> localGraveCache;
      const std::vector<game::Pe32AiGridCell> *graveCachePtr = nullptr;
      if (c.native.cells.size() > 4096u) {
        struct GraveCacheSlot {
          const void *cellsData = nullptr;
          std::size_t cellsSize = 0u;
          int dx = 0, dy = 0, dz = 0;
          std::uint64_t cellEpoch = 0u;
          const void *terrainData = nullptr;
          std::size_t terrainSize = 0u;
          std::uint64_t age = 0u;
          std::vector<game::Pe32AiGridCell> cells;
        };
        thread_local std::array<GraveCacheSlot, 2> graveSlots{};
        thread_local std::uint64_t graveClock = 0u;
        const void *cellsData = c.native.cells.data();
        const std::size_t cellsSize = c.native.cells.size();
        const void *terrainData = ctx.profile.native.terrain.data();
        const std::size_t terrainSize = ctx.profile.native.terrain.size();
        std::size_t victim = 0u;
        std::uint64_t oldest = std::numeric_limits<std::uint64_t>::max();
        for (std::size_t gi = 0u; gi < graveSlots.size(); ++gi) {
          auto &gs = graveSlots[gi];
          if (gs.cellsData == cellsData && gs.cellsSize == cellsSize &&
              gs.dx == dims.x && gs.dy == dims.y && gs.dz == dims.z &&
              gs.cellEpoch == c.native.cellEpoch &&
              gs.terrainData == terrainData && gs.terrainSize == terrainSize) {
            gs.age = ++graveClock;
            graveCachePtr = &gs.cells;
            break;
          }
          if (gs.age < oldest) {
            oldest = gs.age;
            victim = gi;
          }
        }
        if (!graveCachePtr) {
          auto &gs = graveSlots[victim];
          gs.cellsData = cellsData;
          gs.cellsSize = cellsSize;
          gs.dx = dims.x;
          gs.dy = dims.y;
          gs.dz = dims.z;
          gs.cellEpoch = c.native.cellEpoch;
          gs.terrainData = terrainData;
          gs.terrainSize = terrainSize;
          gs.age = ++graveClock;
          gs.cells = buildGraveCacheDirect();
          graveCachePtr = &gs.cells;
        }
      } else {
        localGraveCache = buildGraveCacheDirect();
        graveCachePtr = &localGraveCache;
      }
      game::Pe32AiGridCell nearestGrave{};
      const int graveSearchRange = std::max(1, int(rdRange / 2u));
      if (game::pe32AiHasGraveyardInRange(
              *graveCachePtr,
              {wizard.ai.position.x, wizard.ai.position.y, wizard.ai.position.z},
              graveSearchRange, {dims.x, dims.y, dims.z}, wrapToroidal,
              isGraveyardTile, &nearestGrave)) {
        rdTarget = m::Cell{nearestGrave.x, nearestGrave.y, nearestGrave.z};
      }
    }
    if (rdTarget) {
      const m::Cell rdAim = *rdTarget;
      const auto st = ctx.resolveSpellStand(52u, v.actor, rdAim, false, true, 0u, 50);
      const LoadedSpecies *rdSp = nullptr;
      for (unsigned undeadId : {11u, 14u, 13u}) { // Skeleton, Zombie, Wraith
        if (const auto it = ctx.profile.dynamicSpecies.find(undeadId);
            it != ctx.profile.dynamicSpecies.end()) {
          rdSp = &it->second;
          break;
        }
      }
      if (!rdSp && !ctx.profile.dynamicSpecies.empty())
        rdSp = &ctx.profile.dynamicSpecies.begin()->second;
      if (st.found && rdSp) {
        // Exact Chaos.exe Kind-26 Raise Dead planning cost (owner_campaign_scout_raise.cpp:265).
        ctx.brainCostUnits += 1;
        const double summonBase = game::pe32AiComputeSummonBaseScore(
            ctx.friendlyMetrics, ctx.enemyMetrics, ctx.undeadMask, ctx.aiSlots,
            ctx.strengthMods);
        const auto prof = ctx.scoreCreatureProfile(
            buildSpeciesCandidateMetrics(*rdSp, true), summonBase, ctx.threatMetrics);
        const int rdDelay = std::max(st.travelTicks, std::max(0, ctx.spellWaitOf(52u)));
        const double castVal = ctx.applySpellCastCostAndPrior(
            prof.finalScore, 55.0, 52u, unsigned(std::max(0, rdDelay)));
        ctx.consider(52u, v.actor, rdAim, float(castVal), rdDelay, st.stand);
      }
    }
  }

  // Exact Chaos.exe 0x0045DC90..0x0045E3A9 (TaskKind57::PrepareIllusion / NextCandidate,
  // owner_campaign_actor_utility.cpp):
  // - Requires 3-slot capacity headroom (used + 2 < limit).
  // - Scans strict-owned allies (0x00410EF1) and visible hostiles within SPELL[86].Range
  //   (0x0045DD4E / 0x0045E124) and visible to caster->owner (0x0045E092).
  // - Allows cloning wizards when fewer than 2 allied wizard illusions currently exist (0x0045DEED).
  // - Subtracts 0.33 per hostile active wizard observed with SPELL_43 Disenchant (0x0045E363).
  if (ctx.readyNow(86) && ctx.ownedCombatCount + 2u < summonCap) {
    unsigned existingWizardIllusions = 0u;
    for (unsigned aid : ctx.allies) {
      const auto &a = c.world.creatures[aid];
      if (a.ai.owner != ctx.owner || !m::isWizardKind(a.ai.kind))
        continue;
      const auto &am = c.maintenance.at(aid);
      const bool isIllusion = (a.block7c != 0u) || (am.lifespan > 0 && a.block723 == 0u);
      if (isIllusion)
        ++existingWizardIllusions;
    }
    const bool includeWizards = existingWizardIllusions < 2u;
    std::int32_t disenchantHostileCount = 0;
    if (ctx.owner >= 0 && ctx.owner < 8 && 43u < s.admission.spells.size()) {
      for (unsigned eo = 0u; eo < 8u; ++eo) {
        if (isAllied(c, ctx.owner, int(eo)) || !findOwnerWizardConst(c, int(eo)))
          continue;
        if (s.admission.spells[43u].observed[unsigned(ctx.owner)][eo] != 0u)
          ++disenchantHostileCount;
      }
    }
    const unsigned illRange = ctx.spellRangeOf(86u);
    const auto dims = c.world.dimensions;
    const double summonBase = game::pe32AiComputeSummonBaseScore(
        ctx.friendlyMetrics, ctx.enemyMetrics, ctx.undeadMask, ctx.aiSlots,
        ctx.strengthMods);
    const auto &illThreats =
        ctx.threatMetrics.empty() ? ctx.enemyMetrics : ctx.threatMetrics;
    std::vector<unsigned> illCandidates;
    illCandidates.reserve(ctx.allies.size() + ctx.enemies.size());
    for (unsigned aid : ctx.allies) {
      const auto &a = c.world.creatures[aid];
      if (a.ai.owner != ctx.owner)
        continue;
      if (unsigned(m::creatureDistance(wizard.ai.position, a.ai.position, dims)) >
          illRange * 2u)
        continue;
      if (aid != v.actor && ctx.owner >= 0 && ctx.owner < 8 &&
          a.ai.visible[unsigned(ctx.owner)] == 0u)
        continue;
      illCandidates.push_back(aid);
    }
    for (unsigned eid : ctx.enemies) {
      const auto &e = c.world.creatures[eid];
      if (unsigned(m::creatureDistance(wizard.ai.position, e.ai.position, dims)) >
          illRange * 2u)
        continue;
      illCandidates.push_back(eid);
    }
    for (unsigned cid : illCandidates) {
      const auto &cand = c.world.creatures[cid];
      if (cand.block7c != 0u)
        continue;
      if (!includeWizards && m::isWizardKind(cand.ai.kind))
        continue;
      const auto st = ctx.resolveSpellStand(86u, cid, cand.ai.position, false, true, 0u, 50);
      if (!st.found)
        continue;
      // Exact Chaos.exe 0x0045E2AD (owner_campaign_actor_utility.cpp:179): -1 budget per candidate.
      ctx.brainCostUnits += 1;
      const unsigned castDist = cellChebyshev(st.stand, cand.ai.position);
      const auto prof =
          ctx.scoreCreatureProfile(ctx.metricsOf(cid), summonBase, illThreats);
      game::Pe32AiIllusionInput ii;
      ii.creatureProfileScore = prof.finalScore;
      ii.disenchantHostileCount = disenchantHostileCount;
      ii.ownedGroup = ctx.friendlyMetrics;
      ii.enemyGroup = ctx.enemyMetrics;
      ii.ctx = ctx.groupCtx;
      ii.cast = ctx.makeCastCommon(86u, castDist, st.travelTicks);
      const auto ev = game::pe32AiScoreIllusion(ii, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(86u, cid, cand.ai.position, float(ev.finalScore),
                     st.travelTicks, st.stand);
    }
  }
}

// 7. Exact PE32 Kind-16 Spying Eye (spell 22, owner_campaign_scout_raise.cpp / 0x00442860)
void evaluateWizardSpyingEye(WizardTacticalContext &ctx) {
  const auto &c = ctx.c;
  const auto &s = ctx.s;
  const auto &v = ctx.v;
  const auto &wizard = ctx.wizard;
  if (!v.learned[22u] || ctx.profile.dynamicSpecies.count(22u) == 0 ||
      !ctx.readyNow(22u))
    return;

  const unsigned summonCap = v.spellbook.enabled ? v.spellbook.controlLimit : 4u;
  std::int32_t existingEyes = 0;
  std::int32_t otherOwned = 0;
  std::vector<m::Cell> existingEyePositions;
  for (unsigned aid : ctx.allies) {
    const auto &a = c.world.creatures[aid];
    if (a.ai.owner != ctx.owner)
      continue;
    if (a.ai.type == 22u) {
      ++existingEyes;
      existingEyePositions.push_back(a.ai.position);
    } else {
      ++otherOwned;
    }
  }
  unsigned freeSlotsEye = 0u;
  for (const auto &member : c.world.creatures)
    if (cs::nativeWorldSummonAvailable(c, member.ai.slot))
      ++freeSlotsEye;
  if (freeSlotsEye == 0u ||
      !game::pe32AiSpyingEyeAdmits(std::int32_t(ctx.ownedCombatCount),
                                   std::int32_t(summonCap),
                                   existingEyes, otherOwned))
    return;

  const auto dims = c.world.dimensions;
  const bool wrapToroidal = ctx.profile.navigationSeal.empty();
  auto wrapAxis = [&](int vCoord, int span) -> int {
    if (!wrapToroidal || span <= 0)
      return vCoord;
    int r = vCoord % span;
    return r < 0 ? r + span : r;
  };
  auto isSolidCell = [&](int x, int y, int z) -> bool {
    const int wx = wrapAxis(x, dims.x);
    const int wy = wrapAxis(y, dims.y);
    if (wx < 0 || wx >= dims.x || wy < 0 || wy >= dims.y || z < 0 || z >= dims.z)
      return true;
    const std::size_t idx = std::size_t((z * dims.y + wy) * dims.x + wx);
    if (idx >= c.native.cells.size())
      return true;
    const unsigned t = c.native.cells[idx].kind;
    if (t == 0u || t >= ctx.profile.native.terrain.size())
      return false;
    return ctx.profile.native.terrain[t].classification_94 != 0;
  };
  auto isVoxelSolidEye = [&](std::int32_t tx, std::int32_t ty, std::int32_t tz,
                             std::int32_t vx, std::int32_t vy, std::int32_t vz) -> bool {
    const int wx = wrapAxis(tx, dims.x);
    const int wy = wrapAxis(ty, dims.y);
    if (tz < 0 || tz >= dims.z || wx < 0 || wx >= dims.x || wy < 0 || wy >= dims.y)
      return true;
    const std::size_t idx =
        (std::size_t(tz) * std::size_t(dims.y) + std::size_t(wy)) * std::size_t(dims.x) +
        std::size_t(wx);
    if (idx >= c.native.cells.size())
      return true;
    const unsigned kind = c.native.cells[idx].kind;
    if (kind == 0u || kind >= ctx.profile.native.terrain.size())
      return false;
    const auto byteVal = std::to_integer<std::uint8_t>(
        ctx.profile.native.terrain[kind].unknown_00[std::size_t(vy + vz * 8)]);
    return (byteVal & static_cast<std::uint8_t>(1u << vx)) != 0u;
  };
  auto clearSightLine = [&](m::Cell a, m::Cell b, std::int32_t maxSubRange) -> bool {
    const game::Pe32IntVec3 subStart{a.x * 32 + 16, a.y * 32 + 16, a.z * 16 + 8};
    const game::Pe32IntVec3 subEnd{b.x * 32 + 16, b.y * 32 + 16, b.z * 16 + 8};
    return game::pe32TraceLineOfSightQuarterSub(
        subStart, subEnd, maxSubRange, dims.x, dims.y, isVoxelSolidEye, {}, wrapToroidal);
  };
  // Exact Chaos.exe 0x004536ad (owner_campaign_scout_raise.cpp:132-133):
  // skip if any hostile already stands in unobstructed sight within caster VIEW_RANGE << 5.
  const std::int32_t casterSightTiles =
      pe32SpeciesViewRange(c, ctx.profile, wizard.ai.type, 12);
  const std::int32_t casterSightSub = std::max<std::int32_t>(32, casterSightTiles * 32);
  const std::int32_t eyeSightTiles =
      pe32SpeciesViewRange(c, ctx.profile, 22u, 12);
  const std::int32_t eyeSightSub = std::max<std::int32_t>(32, eyeSightTiles * 32);
  const m::Cell wizTop{wizard.ai.position.x, wizard.ai.position.y,
                       std::min(dims.z - 1, wizard.ai.position.z +
                                                std::max(1, int(wizard.height)) - 1)};
  for (unsigned eid : ctx.enemies) {
    const auto &e = c.world.creatures[eid];
    const m::Cell eTop{e.ai.position.x, e.ai.position.y,
                       std::min(dims.z - 1, e.ai.position.z +
                                                std::max(1, int(e.height)) - 1)};
    if (clearSightLine(wizTop, eTop, casterSightSub))
      return;
  }

  const int eyeRange = std::max(1, int(s.spells.at(22u).range));
  const int stride = std::max(1, (eyeRange * 2) / 5);
  int probes = 0;
  double bestEyeScore = -2.0;
  m::Cell bestEyeAim = wizard.ai.position;
  bool hasEyeCandidate = false;
  constexpr int kSampleDirs[8][2] = {
      {0, -1}, {1, -1}, {1, 0}, {1, 1},
      {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}};
  for (int ox = -eyeRange; ox <= eyeRange && probes < 30; ox += stride) {
    for (int oy = -eyeRange; oy <= eyeRange && probes < 30; oy += stride) {
      if (ox == 0 && oy == 0)
        continue;
      // Exact Chaos.exe 0x004536f0 / 0x00453708: toroidal X/Y wrap on open realms.
      const int cx = wrapToroidal ? wrapAxis(wizard.ai.position.x + ox, dims.x)
                                  : (wizard.ai.position.x + ox);
      const int cy = wrapToroidal ? wrapAxis(wizard.ai.position.y + oy, dims.y)
                                  : (wizard.ai.position.y + oy);
      if (!wrapToroidal &&
          (cx < 1 || cx >= dims.x - 1 || cy < 1 || cy >= dims.y - 1))
        continue;
      int groundZ = -1;
      for (int z = 1; z < dims.z - 1; ++z) {
        if (!isSolidCell(cx, cy, z) && isSolidCell(cx, cy, z - 1)) {
          groundZ = z;
          break;
        }
      }
      if (groundZ < 0)
        continue;
      m::Cell aim{cx, cy, groundZ};
      if (unsigned(m::creatureDistance(wizard.ai.position, aim, dims)) >
          unsigned(eyeRange) * 2u)
        continue;
      // Exact upperEyeAim (owner_campaign_scout_raise.cpp:34-49): prefer
      // elevated open perch above a solid run when present.
      bool elevated = false;
      for (int uz = aim.z + 1; uz < dims.z - 1; ++uz) {
        if (!isSolidCell(cx, cy, uz))
          continue;
        while (uz < dims.z - 1 && isSolidCell(cx, cy, uz))
          ++uz;
        if (uz < dims.z - 1 && !isSolidCell(cx, cy, uz)) {
          aim.z = uz;
          elevated = true;
        }
        break;
      }
      bool coveredByExistingEye = false;
      for (const auto &ep : existingEyePositions) {
        if (clearSightLine(ep, aim, eyeSightSub)) {
          coveredByExistingEye = true;
          break;
        }
      }
      if (coveredByExistingEye)
        continue;
      ++probes;
      std::int32_t visibleSamples = 0;
      const m::Cell eyeTop{aim.x, aim.y, std::min(dims.z - 1, aim.z + 1)};
      for (const int rad : {4, 8}) {
        for (const auto &d : kSampleDirs) {
          const int sx = wrapToroidal
                             ? wrapAxis(aim.x + d[0] * rad, dims.x)
                             : std::clamp(aim.x + d[0] * rad, 1, std::max(1, dims.x - 2));
          const int sy = wrapToroidal
                             ? wrapAxis(aim.y + d[1] * rad, dims.y)
                             : std::clamp(aim.y + d[1] * rad, 1, std::max(1, dims.y - 2));
          const int sz = std::clamp(aim.z + 1, 1, std::max(1, dims.z - 2));
          if (clearSightLine({sx, sy, sz}, eyeTop, eyeSightSub))
            ++visibleSamples;
        }
      }
      std::int32_t restrictedDirs = 0;
      if (!elevated) {
        for (const auto &d : kSampleDirs) {
          if (isSolidCell(aim.x + d[0], aim.y + d[1], aim.z))
            ++restrictedDirs;
        }
      }
      game::Pe32AiSpyingEyeInput sei;
      sei.aimZ = aim.z;
      sei.elevated = elevated;
      sei.visibleSightSamples = visibleSamples;
      sei.restrictedDirs = restrictedDirs;
      sei.ownedGroup = ctx.friendlyMetrics;
      sei.enemyGroup = ctx.enemyMetrics;
      sei.ctx = ctx.groupCtx;
      sei.cast = ctx.makeCastCommon(22u, cellChebyshev(wizard.ai.position, aim), 0);
      const auto ev = game::pe32AiScoreSpyingEye(sei, ctx.aiSlots);
      if (ev.admissible && (!hasEyeCandidate || ev.finalScore > bestEyeScore)) {
        hasEyeCandidate = true;
        bestEyeScore = ev.finalScore;
        bestEyeAim = aim;
      }
    }
  }
  if (hasEyeCandidate) {
    const int w22 = std::max(0, ctx.spellWaitOf(22u));
    ctx.consider(22u, v.actor, bestEyeAim, float(bestEyeScore),
                 w22, wizard.ai.position);
  }
}

} // namespace mnm::encounter::strategic_detail
