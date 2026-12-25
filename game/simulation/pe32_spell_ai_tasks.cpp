#include "pe32_spell_ai_tasks.hpp"
#include "pe32_spell_ai_spatial.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace mnm::game {
namespace {

std::int64_t torusSignedDeltaAi(std::int32_t from, std::int32_t to,
                                std::int32_t span, bool wrapToroidal) noexcept {
    std::int64_t d = static_cast<std::int64_t>(to) - static_cast<std::int64_t>(from);
    if (wrapToroidal && span > 0) {
        const std::int64_t s = static_cast<std::int64_t>(span);
        d %= s;
        if (d > s / 2)
            d -= s;
        else if (d < -(s / 2))
            d += s;
    }
    return d;
}

std::int32_t clampI32Task(std::int64_t v) noexcept {
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(
        v, std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()));
}

std::int64_t abs64Task(std::int64_t v) noexcept {
    return v < 0 ? -v : v;
}

std::int32_t wrapAxisTask(std::int64_t v, std::int32_t span) noexcept {
    if (span <= 0)
        return clampI32Task(v);
    std::int64_t r = v % static_cast<std::int64_t>(span);
    return static_cast<std::int32_t>(r < 0 ? r + span : r);
}

} // namespace

bool pe32AiSpyingEyeAdmits(std::int32_t usedCap,
                           std::int32_t limitCap,
                           std::int32_t existingEyes,
                           std::int32_t otherOwnedUnits) noexcept {
    // Exact owner_campaign_scout_raise.cpp:114-131 (prepareCampaignSpyingEyeTask):
    // requires at least 5 free capacity slots, <= 4 existing eyes, >= 3 other units,
    // and at least a 3:1 ratio of other owned units per existing Spying Eye.
    if (static_cast<std::int64_t>(limitCap) <= static_cast<std::int64_t>(usedCap) + 4)
        return false;
    if (existingEyes < 0 || existingEyes > 4 || otherOwnedUnits < 3)
        return false;
    if (existingEyes != 0 && (otherOwnedUnits / existingEyes) < 3)
        return false;
    return true;
}

Pe32AiSpellEvalResult pe32AiScoreSpyingEye(
    const Pe32AiSpyingEyeInput& in, const Pe32AiSlotTable& table) noexcept {
    // Exact owner_campaign_scout_raise.cpp:52-68 (eyeScore) + 173-175:
    double base = static_cast<double>(std::max<std::int32_t>(0, in.visibleSightSamples)) * 0.05;
    if (!in.elevated) {
        const std::int32_t clampedRestricted =
            std::clamp<std::int32_t>(in.restrictedDirs, 0, 18);
        base -= static_cast<double>(clampedRestricted) * 0.08;
    }
    const double heightTerm =
        in.aimZ < 20 ? static_cast<double>(20ll - static_cast<std::int64_t>(in.aimZ)) * 0.02 : 0.0;
    double acc = std::clamp(base + (in.elevated ? 0.3 : -0.15) - heightTerm, -1.0, 1.0);
    double w = 4.0;
    pe32AiCombineGroupFactors(
        in.ownedGroup, in.enemyGroup,
        {{1, 1.5}, {-59, 1.0}},
        w, acc, table, in.ctx);
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreGroupHaste(
    const Pe32AiGroupHasteInput& in, const Pe32AiSlotTable& table) noexcept {
    // Exact owner_campaign_group_haste.cpp:25-60 (scoreGroup):
    if (in.unhurriedCount <= 0 || (in.includesCaster && in.unhurriedCount == 1))
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    const std::int64_t denom = static_cast<std::int64_t>(in.unhurriedCount) * 4;
    const std::int64_t measurement64 =
        (static_cast<std::int64_t>(in.totalTravelMetric) - std::max<std::int64_t>(0, in.maxRange)) / denom;
    if (measurement64 <= 0)
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    const std::int32_t measurement = clampI32Task(measurement64);
    const std::int64_t hurried = std::max<std::int64_t>(0, in.alreadyHurried);
    double acc = static_cast<double>(hurried) /
                     static_cast<double>(hurried + static_cast<std::int64_t>(in.unhurriedCount)) -
                 0.5;
    double w = 2.0;
    pe32AiCombineFactor(kPe32AiSlotScRangeUsed, measurement, 4.0, w, acc, table);
    pe32AiCombineGroupFactors(
        in.groupMembers, in.enemyGroup,
        {{2, 2.5}, {4, 2.0}, {5, 2.0}, {8, 1.0}, {13, 1.0}, {61, 2.0}},
        w, acc, table, in.ctx);
    Pe32AiSpellCastCommon cast = in.cast;
    cast.castCount = static_cast<std::uint32_t>(in.unhurriedCount);
    return pe32AiFinalizeSpellEval(true, false, acc, w, cast, table);
}

std::vector<Pe32AiGridCell> pe32AiBuildGraveyardCache(
    Pe32AiGridCell mapDims,
    const Pe32AiGraveyardTilePredicate& isGraveyardTile) {
    std::vector<Pe32AiGridCell> cache;
    if (!isGraveyardTile || mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 0)
        return cache;
    for (std::int32_t y = 0; y < mapDims.y; ++y) {
        for (std::int32_t x = 0; x < mapDims.x; ++x) {
            for (std::int32_t z = 0; z < mapDims.z; ++z) {
                if (isGraveyardTile(x, y, z)) {
                    if (cache.size() < kPe32GraveyardCacheCapacity) {
                        cache.push_back({x, y, z});
                        break; // Exact 0x00448F2E -> 0x00448F32: advance to next x column
                    }
                }
            }
        }
    }
    return cache;
}

bool pe32AiHasGraveyardInRange(
    const std::vector<Pe32AiGridCell>& cache,
    Pe32AiGridCell origin,
    std::int32_t rangeTiles,
    Pe32AiGridCell mapDims,
    bool wrapToroidal,
    const Pe32AiGraveyardTilePredicate& isGraveyardTile,
    Pe32AiGridCell* outNearest) {
    if (rangeTiles < 0 || !isGraveyardTile)
        return false;
    const std::int64_t maxOct = static_cast<std::int64_t>(rangeTiles) * 2;
    bool found = false;
    std::int64_t bestOct = std::numeric_limits<std::int64_t>::max();
    Pe32AiGridCell bestCell{};
    const std::size_t limit = std::min(cache.size(), kPe32GraveyardCacheCapacity);
    for (std::size_t i = 0; i < limit; ++i) {
        const auto& cell = cache[i];
        const std::int64_t dx =
            abs64Task(torusSignedDeltaAi(origin.x, cell.x, mapDims.x, wrapToroidal));
        const std::int64_t dy =
            abs64Task(torusSignedDeltaAi(origin.y, cell.y, mapDims.y, wrapToroidal));
        const std::int64_t dz =
            abs64Task(static_cast<std::int64_t>(origin.z) - static_cast<std::int64_t>(cell.z));
        const std::int64_t dMax = std::max(dx, dy);
        const std::int64_t dMin = std::min(dx, dy);
        // Exact 0x004F4B30 3D octile distance (2*max + min + dz).
        const std::int64_t oct = dMax * 2 + dMin + dz;
        if (oct > maxOct)
            continue;
        if (!isGraveyardTile(cell.x, cell.y, cell.z))
            continue;
        found = true;
        if (oct < bestOct) {
            bestOct = oct;
            bestCell = cell;
        }
    }
    if (found && outNearest)
        *outNearest = bestCell;
    return found;
}

std::int32_t pe32AiCountTotemsInRange(
    const std::vector<Pe32AiTotemEffectEntry>& effects,
    Pe32AiGridCell aimCell,
    std::int32_t rangeTiles,
    bool wantHostile,
    Pe32AiGridCell mapDims,
    bool wrapToroidal) noexcept {
    std::int32_t count = 0;
    for (const auto& ef : effects) {
        if (ef.spellId != 69u && ef.spellId != 70u)
            continue;
        if (wantHostile == ef.alliedToQueryOwner)
            continue;
        if (pe32AiWithinTileDistance3D(ef.position, aimCell, rangeTiles, mapDims.x, mapDims.y,
                                       wrapToroidal)) {
            ++count;
        }
    }
    return count;
}

bool pe32AiCasterWillEnterEffect(
    const Pe32AiCasterRouteState& caster,
    Pe32AiGridCell effectCenter,
    std::int32_t effectRadius,
    Pe32AiGridCell mapDims,
    bool wrapToroidal) noexcept {
    if (pe32AiWithinTileDistance3D(caster.position, effectCenter, effectRadius, mapDims.x,
                                   mapDims.y, wrapToroidal)) {
        return true;
    }
    if (caster.behavior == 1u)
        return false;
    if (caster.destination.x == caster.position.x &&
        caster.destination.y == caster.position.y &&
        caster.destination.z == caster.position.z) {
        return false;
    }
    bool hit = false;
    if (caster.hasRegionalRoute) {
        const std::size_t maxWaypoints = std::min<std::size_t>(caster.routeWaypoints.size(), 50u);
        for (std::size_t i = caster.routeCursor; i < maxWaypoints; ++i) {
            if (pe32AiWithinTileDistance3D(caster.routeWaypoints[i], effectCenter, effectRadius,
                                           mapDims.x, mapDims.y, wrapToroidal)) {
                hit = true;
                break;
            }
        }
    }
    if (pe32AiWithinTileDistance3D(caster.destination, effectCenter, effectRadius, mapDims.x,
                                   mapDims.y, wrapToroidal)) {
        return true;
    }
    return hit;
}

std::int32_t pe32AiTaskEvaluationDeadline(
    std::uint32_t taskKind,
    std::int32_t baseTick,
    std::int32_t groupMemberCount) noexcept {
    const std::int64_t b = baseTick;
    const std::int64_t n = std::max<std::int64_t>(0, groupMemberCount);
    switch (taskKind) {
    case 6u:  return clampI32Task(b + 20 + 2 * n); // 0x40f00a: 0x14 + 2*N
    case 7u:  return clampI32Task(b + 20 + 2 * n); // 0x40f040: 0x14 + 2*N
    case 8u:  return clampI32Task(b + 40 + 2 * n); // 0x40f076: 0x28 + 2*N
    case 9u:  return clampI32Task(b + 15);         // 0x40f0ac: 0x0f
    case 10u: return clampI32Task(b + 10);         // 0x40f0b9: 0x0a
    case 11u: return clampI32Task(b + 5 + 2 * n);  // 0x40f0c6: 0x05 + 2*N
    case 12u: return clampI32Task(b + 15 + 2 * n); // 0x40f0fc: 0x0f + 2*N
    case 13u: return clampI32Task(b + 5);          // 0x40f132: 0x05
    case 14u: return clampI32Task(b + 10 + 2 * n); // 0x40f13f: 0x0a + 2*N
    default:  return clampI32Task(b + 30);         // 0x40f175: 0x1e
    }
}

bool pe32AiWizardIsCriticalLowHealthAndDanger(
    bool isWizard,
    bool blocked7c,
    std::int32_t health,
    std::int32_t maxHealth,
    std::int32_t dangerNumerator,
    std::int32_t dangerDenominator) noexcept {
    if (!isWizard || blocked7c)
        return false;
    if (health > maxHealth / 2)
        return false;
    const double denom = static_cast<double>(std::max<std::int64_t>(0, dangerDenominator) + 1);
    return (static_cast<double>(dangerNumerator) / denom) > 0.5;
}

Pe32AiKind10PrepareResult pe32AiCanPrepareKind10EvadeDetection(
    const Pe32AiKind10PrepareInput& in) noexcept {
    Pe32AiKind10PrepareResult out;
    if (in.evadeDetectionWeight <= 0)
        return out;
    if (in.groupInvalid || in.groupFlag39)
        return out;
    if (!in.allMembersHaveValidRegion)
        return out;
    if (!in.allMembersOffSpecialCells && !in.singleUnblockedWizardWithMana)
        return out;
    if (!in.groupHasUnblockedWizard)
        return out;
    if (!in.ownerHasLivingWizard || in.ownerWizardCritical)
        return out;
    if (in.visibleHostileCount <= 0)
        return out;
    out.admitted = true;
    out.deadlineTick = pe32AiTaskEvaluationDeadline(10u, in.currentTick, in.groupMemberCount);
    return out;
}

bool pe32AiRoamCellSupported(
    Pe32AiGridCell candidate,
    Pe32AiGridCell anchor,
    Pe32AiGridCell avoidOrigin,
    std::int32_t maxRadius,
    std::int32_t ownerRange,
    std::uint32_t roamMode,
    std::int32_t waterLevel,
    std::int32_t creatureHeight,
    Pe32AiGridCell mapDims,
    bool wrapToroidal,
    const std::function<bool(Pe32AiGridCell)>& canStandFn) {
    if (!pe32AiWithinTileDistance3D(candidate, anchor, maxRadius, mapDims.x, mapDims.y,
                                    wrapToroidal)) {
        return false;
    }
    const std::int32_t innerRadius = clampI32Task(
        static_cast<std::int64_t>(std::min(ownerRange, maxRadius)) - 1);
    if (pe32AiWithinTileDistance3D(candidate, avoidOrigin, innerRadius, mapDims.x, mapDims.y,
                                   wrapToroidal)) {
        return false;
    }
    if (roamMode > 3u)
        return false;
    if (roamMode == 0u)
        return true;
    const bool standable = canStandFn ? canStandFn(candidate) : false;
    if (roamMode == 1u)
        return standable;
    if (standable)
        return false;
    if (roamMode == 2u)
        return candidate.z >= waterLevel;
    // mode 3: unsigned compare (cand.z >= waterLevel - height && cand.z < waterLevel)
    const std::int64_t minSwimZ =
        static_cast<std::int64_t>(waterLevel) - std::max<std::int64_t>(0, creatureHeight);
    return static_cast<std::int64_t>(candidate.z) >= minSwimZ && candidate.z < waterLevel;
}

std::int32_t pe32AiTeleportDestinationDanger(
    std::int32_t regionIdx,
    std::int32_t regionCount,
    const std::function<std::int32_t(std::int32_t)>& evalRegionDanger) {
    if (regionIdx < 0)
        return kPe32TeleportNoRegionDangerSentinel;
    if (regionIdx >= regionCount || !evalRegionDanger)
        return 0;
    return evalRegionDanger(regionIdx);
}

bool pe32AiPlaceOfPowerOccupiedByAlly(
    std::int32_t ownerIdx,
    std::int32_t popIdx,
    const std::vector<Pe32AiGridCell>& powerPoints,
    const std::vector<Pe32AiPopAllyProbeCreature>& creatures,
    const std::function<bool(std::int32_t ownerA, std::int32_t ownerB)>& isAlliedFn,
    Pe32AiGridCell mapDims,
    bool wrapToroidal) {
    if (ownerIdx < 0 || popIdx < 0 ||
        static_cast<std::size_t>(popIdx) >= powerPoints.size() || !isAlliedFn) {
        return false;
    }
    Pe32AiGridCell popPos = powerPoints[static_cast<std::size_t>(popIdx)];
    if (wrapToroidal) {
        popPos.x = wrapAxisTask(popPos.x, mapDims.x);
        popPos.y = wrapAxisTask(popPos.y, mapDims.y);
    }
    for (const auto& cr : creatures) {
        if (!cr.alive || !cr.stationedOnPlaceOfPower)
            continue;
        if (cr.owner == ownerIdx)
            continue;
        if (!isAlliedFn(ownerIdx, cr.owner))
            continue;
        if (pe32AiWithinTileDistance3D(popPos, cr.position, kPe32AiPlaceOfPowerAllyRadius,
                                       mapDims.x, mapDims.y, wrapToroidal)) {
            return true;
        }
    }
    return false;
}

bool pe32AiStepOneCellTowardTarget(
    Pe32AiGridCell& pos,
    Pe32AiGridCell target,
    Pe32AiGridCell mapDims,
    const std::function<Pe32AiStepCellProbe(std::int32_t x, std::int32_t y, std::int32_t z)>&
        probeCell,
    bool wrapToroidal) {
    if (!probeCell || mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 1)
        return false;
    // Exact 0x00417363..0x004173af: dx = target.x - pos.x, dy = target.y - pos.y;
    // negate if |d| > span / 2 (shortest toroidal step).
    std::int64_t dx = static_cast<std::int64_t>(target.x) - static_cast<std::int64_t>(pos.x);
    std::int64_t dy = static_cast<std::int64_t>(target.y) - static_cast<std::int64_t>(pos.y);
    if (wrapToroidal) {
        if (abs64Task(dx) > mapDims.x / 2)
            dx = -dx;
        if (abs64Task(dy) > mapDims.y / 2)
            dy = -dy;
    }
    // Exact 0x004173b1..0x004173e6: step pos.x and pos.y by +/-1 with toroidal wrap.
    if (dx > 0) {
        pos.x = wrapToroidal ? wrapAxisTask(static_cast<std::int64_t>(pos.x) + 1, mapDims.x)
                             : clampI32Task(std::clamp<std::int64_t>(static_cast<std::int64_t>(pos.x) + 1, 0, mapDims.x - 1));
    } else if (dx < 0) {
        pos.x = wrapToroidal ? wrapAxisTask(static_cast<std::int64_t>(pos.x) - 1, mapDims.x)
                             : clampI32Task(std::clamp<std::int64_t>(static_cast<std::int64_t>(pos.x) - 1, 0, mapDims.x - 1));
    }
    if (dy > 0) {
        pos.y = wrapToroidal ? wrapAxisTask(static_cast<std::int64_t>(pos.y) + 1, mapDims.y)
                             : clampI32Task(std::clamp<std::int64_t>(static_cast<std::int64_t>(pos.y) + 1, 0, mapDims.y - 1));
    } else if (dy < 0) {
        pos.y = wrapToroidal ? wrapAxisTask(static_cast<std::int64_t>(pos.y) - 1, mapDims.y)
                             : clampI32Task(std::clamp<std::int64_t>(static_cast<std::int64_t>(pos.y) - 1, 0, mapDims.y - 1));
    }
    // Exact 0x004173ea..0x0041748e: scan z-1, z, z+1 for non-void, non-full-block,
    // unoccupied air cell (1 <= curZ < mapDims.z).
    std::int64_t z64 = static_cast<std::int64_t>(pos.z) - 1;
    pos.z = clampI32Task(z64);
    for (int i = 0; i < 3; ++i) {
        if (z64 > 0 && z64 < mapDims.z) {
            const auto curZ = static_cast<std::int32_t>(z64);
            pos.z = curZ;
            const auto cell = probeCell(pos.x, pos.y, curZ);
            if (!cell.isVoid && cell.classification94 != 0x10 && cell.unoccupied &&
                cell.terrainId == 0u) {
                return true;
            }
            if (curZ >= mapDims.z - 1)
                return false;
        }
        ++z64;
        pos.z = clampI32Task(z64);
    }
    return false;
}

// ---------------------------------------------------------------------------
// 21. AI Task Queue & Execution Micro-Rules (100-249 B Band)
// ---------------------------------------------------------------------------

double pe32AiTaskAbandonProbability(const Pe32AiTaskAbandonInput& in) noexcept {
    if (in.endTick == in.startTick || in.taskAttempts == -1 ||
        (in.hasOwnerWizard && in.wizardDenominator == -1)) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    const double wizRatio = in.hasOwnerWizard
        ? static_cast<double>(in.wizardNumerator) /
              static_cast<double>(static_cast<std::int64_t>(in.wizardDenominator) + 1)
        : 0.0;
    const double taskSuccessRatio =
        static_cast<double>(static_cast<std::int64_t>(in.taskSuccesses) + 1) /
        static_cast<double>(static_cast<std::int64_t>(in.taskAttempts) + 1);
    const double numer =
        taskSuccessRatio * (static_cast<double>(in.taskBaseline) + kPe32AiAbandonEpsilon);
    const double denom = wizRatio + kPe32AiAbandonEpsilon;
    const double base = numer / denom;
    const double elapsed =
        static_cast<double>(static_cast<std::int64_t>(in.nowTick) - in.startTick) /
        static_cast<double>(static_cast<std::int64_t>(in.endTick) - in.startTick);
    return std::pow(base, elapsed);
}

bool pe32AiTaskShouldAbandon(const Pe32AiTaskAbandonInput& in) noexcept {
    if (in.endTick == in.startTick || in.taskAttempts == -1 ||
        (in.hasOwnerWizard && in.wizardDenominator == -1)) {
        return false;
    }
    const double prob = pe32AiTaskAbandonProbability(in);
    if (!std::isfinite(prob))
        return std::isnan(prob) ? false : (prob < static_cast<double>(kPe32AiAbandonThreshold));
    return prob < static_cast<double>(kPe32AiAbandonThreshold);
}

Pe32AiAttackTaskExecResult pe32AiExecuteAttackTask(
    const Pe32AiAttackTaskExecInput& in) noexcept {
    Pe32AiAttackTaskExecResult out;
    // Exact 0x0043ef37..0x0043ef77: creature present, 0x0051e4a0 hostile check,
    // owner in [0, 7], target visible to owner ([target+owner*4+0x24] != 0),
    // and target alive ([target+0xe4] != 0).
    if (in.hasCreature && !in.sameActor && !in.ownersAllied &&
        in.attackerOwner >= 0 && in.attackerOwner < 8 &&
        in.targetVisibleToOwner && in.targetHealth != 0) {
        out.issuedAttackOrder = true;
    }
    // Exact 0x0043ef7c..0x0043ef9a: always draws from AI PRNG 0x006a29d8.
    out.nextDelayTicks = kPe32AiAttackExecDelayBase +
                         static_cast<std::int32_t>((in.aiRngRaw & 0x7fffffffu) %
                                                   static_cast<std::uint32_t>(kPe32AiAttackExecDelaySpan));
    return out;
}

double pe32AiExponentialDelay(float mean, std::uint32_t aiRngRaw) noexcept {
    const std::uint32_t masked = aiRngRaw & 0x7fffffffu;
    if (masked == 0u)
        return 0.0;
    const double u = static_cast<double>(masked) * static_cast<double>(kPe32AiExpUniformScale);
    return -static_cast<double>(mean) * std::log(u);
}

Pe32AiMoveTaskExecResult pe32AiExecuteMoveTask(
    const Pe32AiMoveTaskExecInput& in,
    const std::function<std::uint32_t()>& aiRngNext) {
    Pe32AiMoveTaskExecResult out;
    out.destination = in.destination;
    out.nextDelayTicks = in.baseDelay;
    // Exact 0x0043fee7..0x0043fef4 & 0x0043ff3f: null creature or busy (0x0051e470 != 0)
    // skips move order and returns [task + 0x16b] without consuming AI PRNG.
    if (!in.hasCreature || in.creatureBusy)
        return out;

    out.issuedMoveOrder = true;
    out.consumedAiRng = true;
    const std::uint32_t raw = aiRngNext ? aiRngNext() : 0u;
    const double delay = pe32AiExponentialDelay(
        static_cast<float>(in.speciesWanderDelay), raw);
    const double total = static_cast<double>(in.baseDelay) + delay;
    if (!std::isfinite(total) ||
        total >= static_cast<double>(std::numeric_limits<std::int32_t>::max())) {
        out.nextDelayTicks = std::numeric_limits<std::int32_t>::max();
    } else if (total <= static_cast<double>(std::numeric_limits<std::int32_t>::min())) {
        out.nextDelayTicks = std::numeric_limits<std::int32_t>::min();
    } else {
        // Exact 0x0043ff37 -> 0x0059bee0 (_ftol): truncate toward zero.
        out.nextDelayTicks = static_cast<std::int32_t>(std::trunc(total));
    }
    return out;
}

bool pe32AiGroupIsSoleWizard(const std::vector<std::uint32_t>& memberSpecies) noexcept {
    if (memberSpecies.size() != 1u)
        return false;
    const std::uint32_t sp = memberSpecies.front();
    return sp == 0u || sp == 24u || sp == 25u || sp == 26u;
}

Pe32AiSimpleMoveTaskResult pe32AiExecuteSimpleMoveTask(
    const Pe32AiSimpleMoveTaskInput& in) noexcept {
    Pe32AiSimpleMoveTaskResult out;
    out.issuedMoveOrder = in.hasCreature;
    out.destination = in.destination;
    // Exact 0x0043f1b4..0x0043f1d1: always draws AI PRNG (0x006a29d8) and
    // returns 50 + ((raw & 0x7fffffff) % 100).
    out.nextDelayTicks =
        kPe32AiAttackExecDelayBase +
        static_cast<std::int32_t>((in.aiRngRaw & 0x7fffffffu) %
                                  static_cast<std::uint32_t>(kPe32AiAttackExecDelaySpan));
    return out;
}

std::int32_t pe32MapCountHostileOccupiedPoPs(
    std::int32_t ownerIdx,
    const std::array<bool, kPe32ArmySlotCount>& armyActive,
    const std::vector<std::array<std::int32_t, kPe32ArmySlotCount>>& popOccupancy) noexcept {
    std::int32_t count = 0;
    // Exact 0x004f3930..0x004f398c: for each PoP, count once if any active army
    // (esi != ownerIdx) holds a non-(-1) occupancy slot at [map + 0x1b0 + p*32 + esi*4].
    for (const auto& popSlots : popOccupancy) {
        for (std::size_t army = 0u; army < kPe32ArmySlotCount; ++army) {
            if (static_cast<std::int32_t>(army) == ownerIdx)
                continue;
            if (!armyActive[army])
                continue;
            if (popSlots[army] != -1) {
                ++count;
                break;
            }
        }
    }
    return count;
}

float pe32AiComputeSupportDeltaRatioVsWizard(
    bool hasOwnerWizard,
    bool isOwnerWizard,
    std::int32_t supportScore,
    std::int32_t baselineSupport92a,
    std::int32_t denominator922) noexcept {
    // Exact 0x0052a104..0x0052a10a -> 0x0052a142: return 0.0f ([0x005c5bb0]).
    if (!hasOwnerWizard || isOwnerWizard)
        return 0.0f;
    // Exact 0x0052a11f..0x0052a13f: fild(supportScore - [+0x92a]) / fidiv([+0x922] + 1).
    const std::int64_t diff =
        static_cast<std::int64_t>(supportScore) - static_cast<std::int64_t>(baselineSupport92a);
    const std::int64_t denom = static_cast<std::int64_t>(denominator922) + 1;
    if (denom == 0)
        return 0.0f;
    return static_cast<float>(static_cast<double>(diff) / static_cast<double>(denom));
}

bool pe32AiCreatureHasMeleePowerAndNotDragon(
    std::int32_t meleePower90e,
    std::uint32_t speciesId) noexcept {
    // Exact 0x0052a410..0x0052a42b: [+0x90e] > 0 && species (+0xa8) != 18 (0x12).
    return meleePower90e > 0 && speciesId != kPe32SpeciesDragon;
}

bool pe32ArmyManagerHasActiveHostileArmy(
    std::int32_t ownerIdx,
    const std::array<Pe32ArmyHostilityEntry, kPe32ArmySlotCount>& armies) noexcept {
    if (ownerIdx < 0 || ownerIdx >= static_cast<std::int32_t>(kPe32ArmySlotCount))
        return false;
    const auto idx = static_cast<std::size_t>(ownerIdx);
    // Exact 0x00466980..0x004669bb: scan Army[0..7] (stride 0x154); return true iff
    // [+0] != 0 && [+4] != 0 && byte[+0x18 + ownerIdx] == 0 (hostile).
    for (const auto& army : armies) {
        if (army.active && army.initialized4 && !army.alliedWith[idx])
            return true;
    }
    return false;
}

} // namespace mnm::game
