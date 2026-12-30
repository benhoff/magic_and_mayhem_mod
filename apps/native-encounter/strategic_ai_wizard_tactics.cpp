#include "strategic_ai_internal.hpp"
#include "encounter_projectiles.hpp"
#include "../../game/simulation/pe32_ballistic_solver.hpp"
#include "../../game/simulation/pe32_blast_wave.hpp"
#include "../../game/simulation/pe32_los_raycast.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_summon_score.hpp"
#include "../../reconstruction/creature-ai/regional_danger.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>

namespace mnm::encounter::strategic_detail {
namespace {

struct CachedBlastTerrainTables {
  const void *terrainData = nullptr;
  std::size_t terrainSize = 0u;
  std::uint64_t fingerprint = 0u;
  std::uint64_t age = 0u;
  std::vector<game::Pe32BlastTerrainAtten> atten;
  std::vector<game::Pe32BlastTerrainRecord> rec;
};

template <class TerrainVec>
std::uint64_t blastTerrainFingerprint(const TerrainVec &terrain) noexcept {
  std::uint64_t h = 14695981039346656037ull;
  auto mix = [&](std::uint64_t v) noexcept {
    h ^= v;
    h *= 1099511628211ull;
  };
  const std::size_t n = terrain.size();
  mix(n);
  mix(reinterpret_cast<std::uintptr_t>(terrain.data()));
  if (n == 0u)
    return h;
  auto mixRecord = [&](std::size_t idx) noexcept {
    const auto &t = terrain[idx];
    for (std::size_t w = 0u; w < 4u; ++w) {
      std::uint64_t word = 0u;
      std::memcpy(&word, t.unknown_00.data() + w * 8u, sizeof(word));
      mix(word);
    }
    const auto rec = game::pe32DecodeBlastTerrainRecord(&t);
    mix(rec.blastResistance);
    mix(rec.destroyedMorphKind);
  };
  if (n <= 64u) {
    for (std::size_t i = 0u; i < n; ++i)
      mixRecord(i);
  } else {
    const std::size_t stride = std::max<std::size_t>(1u, n / 64u);
    for (std::size_t i = 0u; i < n; i += stride)
      mixRecord(i);
    mixRecord(n - 1u);
  }
  return h;
}

const CachedBlastTerrainTables &cachedBlastTerrainTables(const Profile &profile) {
  constexpr std::size_t kSlots = 4u;
  thread_local std::array<CachedBlastTerrainTables, kSlots> cache{};
  thread_local std::uint64_t clock = 0u;

  const auto &terrain = profile.native.terrain;
  const void *data = terrain.data();
  const std::size_t count = terrain.size();
  const std::uint64_t fp = blastTerrainFingerprint(terrain);

  std::size_t victim = 0u;
  std::uint64_t oldest = std::numeric_limits<std::uint64_t>::max();
  for (std::size_t i = 0u; i < kSlots; ++i) {
    if (cache[i].terrainData == data && cache[i].terrainSize == count &&
        cache[i].fingerprint == fp) {
      cache[i].age = ++clock;
      return cache[i];
    }
    if (cache[i].age < oldest) {
      oldest = cache[i].age;
      victim = i;
    }
  }

  auto &slot = cache[victim];
  slot.terrainData = data;
  slot.terrainSize = count;
  slot.fingerprint = fp;
  slot.age = ++clock;
  slot.atten.resize(count);
  slot.rec.resize(count);
  for (std::size_t i = 0u; i < count; ++i) {
    slot.atten[i] =
        game::pe32ComputeBlastTerrainAtten(terrain[i].unknown_00.data());
    slot.rec[i] = game::pe32DecodeBlastTerrainRecord(&terrain[i]);
  }
  return slot;
}

std::uint32_t buildUndeadSpeciesMask(const Profile &profile) {
  std::uint32_t mask = 0u;
  for (unsigned sp = 0; sp < 28u; ++sp) {
    bool undead = profile.native.types[sp].isUndead;
    if (!undead) {
      if (const auto it = profile.dynamicSpecies.find(sp);
          it != profile.dynamicSpecies.end())
        undead = it->second.isUndead;
    }
    if (undead)
      mask |= (1u << sp);
  }
  return mask;
}

game::Pe32AiStrengthModifiers
buildStrengthModifiers(const cs::NativeWizardState &s, const Profile &profile) {
  game::Pe32AiStrengthModifiers mods;
  mods.lordBonusPct = profile.pe32ManaSystemRules.lordBooster;
  mods.kingBonusPct = profile.pe32ManaSystemRules.kingBooster;
  if (s.spellMeta.size() > 74u && s.spellMeta[74u].strength > 0)
    mods.ironSkinPct = s.spellMeta[74u].strength;
  else
    mods.ironSkinPct = 66;
  if (s.spellMeta.size() > 83u && s.spellMeta[83u].damage > 0)
    mods.excaliburBonus = s.spellMeta[83u].damage;
  if (s.spellMeta.size() > 78u && s.spellMeta[78u].damage > 0)
    mods.scythianBowBonus = s.spellMeta[78u].damage;
  return mods;
}

game::Pe32AiCreatureMetrics
buildLiveCreatureMetrics(const cs::Continuation &c, const Profile &profile,
                         unsigned slot) {
  game::Pe32AiCreatureMetrics out;
  const auto &a = c.world.creatures.at(slot);
  const unsigned sp = a.ai.type < 28u ? a.ai.type : 0u;
  const auto &nt = profile.native.types.at(sp);
  out.species = sp;
  out.health = int(a.ai.health);
  out.maxSpeed = std::max(
      0, nt.scalar.type_3c > 0 ? int(nt.scalar.type_3c)
                               : std::max(0, nt.routeCostFactor));
  out.magicResist = int(nt.magicResist);
  out.bravery = a.ai.bravery;
  out.isUndead = nt.isUndead || a.ai.physical != 0u;
  out.canFly = nt.canFly || a.flag104 != 0u || a.ai.flying != 0u;
  out.isWizard = m::isWizardKind(a.ai.kind);
  out.isIllusion = (a.block7c != 0u);
  out.stunnedOrBlocked = out.isIllusion;
  if (c.native.wizards) {
    for (const auto &pt : c.native.wizards->strategic.powerPoints) {
      if (isOnExactPowerPoint(a.ai.position, pt)) {
        out.onPowerPoint = true;
        break;
      }
    }
  }
  if (const auto it = profile.dynamicSpecies.find(sp);
      it != profile.dynamicSpecies.end()) {
    out.intelligence = int(it->second.intelligence);
    out.hthRow = it->second.hth;
    out.lrcRow = it->second.lrc;
    if (out.bravery == 0)
      out.bravery = it->second.bravery;
  } else {
    out.intelligence = 50;
    out.hthRow = a.ai.hth;
    out.lrcRow = nt.lrc;
  }
  if (out.isWizard) {
    if (const auto *wizCtrl = findOwnerWizardConst(c, a.ai.owner)) {
      if (wizCtrl->spellbook.enabled) {
        out.magicResist = int(wizCtrl->spellbook.magicResistance);
        out.intelligence = int(wizCtrl->spellbook.intelligence);
      }
    }
  }
  if (slot < c.execution.size()) {
    const auto &exec = c.execution[slot];
    out.ironSkin = (exec.mitigation90 > 0u);
  }
  if (slot < c.maintenance.size()) {
    const auto &maint = c.maintenance[slot];
    // Exact Chaos.exe +0x7C illusion flag (0x0040B570/0x40B594/0x40B6C5/0x40B8B2/0x40C6C6):
    // native Illusion sets maint.lifespan > 0 without block723 (Bury sets block723 = 1).
    out.isIllusion = (a.block7c != 0u) || (maint.lifespan > 0 && a.block723 == 0u);
    out.stunnedOrBlocked = out.isIllusion;
    out.bloodlust = (a.ai.bloodLust || maint.timer94 > 0u);
    // Exact Chaos.exe 0x0051fb10 / 0x0051fb30 / 0x0052a150 / 0x00520620:
    // Haste is +0x778 (status778), Sloth is +0x77c (status77c).
    out.hasted = (maint.status778 > 0u);
    out.slowed = (maint.status77c > 0u);
    out.hasExcalibur = (maint.status821 > 0u);
    out.hasScythianBow = (maint.status8c5 > 0u);
  } else {
    out.bloodlust = a.ai.bloodLust;
  }
  if (slot < c.generations.size()) {
    out.rank = int(pe32CreatureRank(c, profile, game::Handle{slot, c.generations[slot]}));
  }
  return out;
}

std::vector<game::Pe32AiEnemySpellCounters>
buildHostileEnemySpells(const cs::Continuation &c,
                        const cs::NativeWizardState &s, int owner) {
  std::vector<game::Pe32AiEnemySpellCounters> out;
  if (owner < 0 || owner >= 8)
    return out;
  const unsigned uOwner = unsigned(owner);
  auto observed = [&](unsigned spellId, unsigned enemyOwner) -> bool {
    return spellId < s.admission.spells.size() &&
           s.admission.spells[spellId].observed[uOwner][enemyOwner] != 0u;
  };
  for (unsigned eo = 0; eo < 8u; ++eo) {
    if (isAllied(c, owner, int(eo)))
      continue;
    if (!findOwnerWizardConst(c, int(eo)))
      continue;
    game::Pe32AiEnemySpellCounters ec;
    ec.gooeyBlob = observed(33u, eo);
    ec.tangleVine = observed(35u, eo);
    ec.bury = observed(38u, eo);
    ec.earthbind = observed(44u, eo);
    ec.gorgonStare = observed(46u, eo);
    ec.subversion = observed(54u, eo);
    ec.judgement = observed(81u, eo);
    ec.lure = observed(50u, eo);
    ec.terror = observed(76u, eo);
    ec.magicMist = observed(77u, eo);
    ec.totemOfFear = observed(91u, eo);
    ec.lorelei = observed(92u, eo);
    ec.pestilence = observed(65u, eo);
    out.push_back(ec);
  }
  return out;
}

std::uint32_t drawBrainRngCallback(void *ctx) noexcept {
  return m::nextRandom(*static_cast<m::RandomState *>(ctx));
}

} // namespace

game::Pe32BlastWaveGrid propagateNativeBlastWaveCached(
    const cs::Continuation &c, const Profile &profile, m::Cell center,
    int initialPower, int falloffPerTile, bool ignoreResistance) {
  const auto dims = c.world.dimensions;
  const auto &tables = cachedBlastTerrainTables(profile);
  using CellT = std::decay_t<decltype(c.native.cells[0])>;
  game::Pe32BlastDirectGridView view;
  view.cellsData = c.native.cells.data();
  view.cellCount = c.native.cells.size();
  view.cellStride = sizeof(CellT);
  view.kindOffset = offsetof(CellT, kind);
  view.flagsOffset = offsetof(CellT, flags);
  view.atten = tables.atten.data();
  view.rec = tables.rec.data();
  view.terrainCount = tables.atten.size();
  return game::pe32PropagateBlastWaveDirect(
      {center.x, center.y, center.z}, initialPower, falloffPerTile,
      ignoreResistance, dims.x, dims.y, dims.z, view);
}

WizardTacticalContext::WizardTacticalContext(
    const cs::Continuation &cIn, const Profile &profileIn,
    const cs::NativeWizardController &vIn,
    const std::function<int(unsigned actor, unsigned spell, unsigned count)> &waitFnIn,
    const std::function<bool(unsigned source, unsigned target)> &clearShotFnIn,
    m::RandomState *brainRngIn, int maxStandSearchExpansions)
    : c(cIn), profile(profileIn), v(vIn), s(*cIn.native.wizards),
      wizard(cIn.world.creatures.at(vIn.actor)), owner(wizard.ai.owner),
      waitFn(waitFnIn), clearShotFn(clearShotFnIn),
      brainRng(brainRngIn),
      aiSlots(profileIn.aiDecisionProfile.pe32Slots),
      metricsCache(cIn.world.creatures.size()) {
  if (maxStandSearchExpansions >= 0) {
    standSearchBudget = maxStandSearchExpansions;
  } else if (brainRng) {
    // Exact Chaos.exe 0x0046b5d3 (AI_timelimit/2 = 15) -> 0x00415c9d (15/2 = 7
    // planning units/tick) -> 0x0040b1e7 / 0x004ec76a (1 unit per expanded node):
    // cap stand-search expansions to 7 (down from 40) so Brain 1 stand probes
    // match Chaos.exe's ~30-50 R250 draws/tick instead of 150-230 draw bursts.
    standSearchBudget = 7;
  }
  cachedSpellWait.fill(-2);
  std::vector<game::Pe32ManaInventorySlot> manaInv;
  manaInv.reserve(wizard.inventory.size());
  for (const auto &item : wizard.inventory) {
    manaInv.push_back({item.kind, item.magnitude * item.count,
                       item.available != 0 && item.count != 0});
  }
  effectiveManaFp8 = game::pe32EffectiveManaWithSpritesFp8(
      s.admission.resource.at(v.actor), manaInv);

  wizardCanStepToStand =
      !wizard.block7c && !wizard.block71c && !wizard.block723 &&
      !wizard.blockDE3 && !wizard.ai.engaged && wizard.ai.behavior != 3u &&
      wizard.ai.behavior != 8u && wizard.ai.behavior != 9u;
  wizardMotionSpeed =
      wizard.ai.type < profile.native.types.size() &&
              profile.native.types[wizard.ai.type].scalar.type_3c > 0
          ? int(profile.native.types[wizard.ai.type].scalar.type_3c)
          : 720;

  // Gather living allies & visible enemies.
  for (const auto &a : c.world.creatures) {
    if (!living(a))
      continue;
    if (isAllied(c, owner, a.ai.owner)) {
      // Exact Chaos.exe 0x0040f9e0 (AlliedObservations, 0x40fa36..0x40fa49):
      // non-owned allied targets must be visible[owner] and non-Hermes (type != 27).
      if (a.ai.owner == owner || !s.economy.originalRules ||
          (a.ai.visible[unsigned(owner)] && a.ai.type != 27u)) {
        allies.push_back(a.ai.slot);
      }
      if (a.ai.owner == owner && isCombatCreature(a.ai.type))
        ++ownedCombatCount;
    } else if (a.ai.visible[unsigned(owner)] && a.ai.type != 27u) {
      // Exact PE32 0x0040F9E0: exclude Hermes (species 0x1b = 27) from hostile AI targets;
      // invisibility (+0x8c specialVision) is already gated by visible[owner] (0x00508ca0),
      // so detected invisible units and attacking Wraiths remain targetable (incl. Subversion +0x8c).
      enemies.push_back(a.ai.slot);
    }
  }

  // Exact PE32 0x0040B420 / 0x0040EBA0 / 0x0040EC70 / 0x0040F1B0 shared context.
  undeadMask = buildUndeadSpeciesMask(profile);
  strengthMods = buildStrengthModifiers(s, profile);
  hostileEnemySpells = buildHostileEnemySpells(c, s, owner);

  (void)metricsOf(v.actor);
  friendlyMetrics.reserve(allies.size());
  ownedManaGain = 0;
  for (unsigned aid : allies) {
    if (c.world.creatures[aid].ai.owner == owner) {
      const auto &fm = metricsOf(aid);
      friendlyMetrics.push_back(fm);
      if (fm.onPowerPoint)
        ownedManaGain += 33;
    }
  }
  // Exact Chaos.exe 0x0040fc40 (OwnerBrain::CollectAttackersOf(friendlyGroup)):
  // iterates ALL living creatures (0x52a710 with 0x412aa0, no visible[owner] gate)
  // whose active order is Attack (kind == 3) or combat behavior (3, 9, 10, 11)
  // and whose target matches any living strict-owned friendly creature.
  auto isActivelyAttackingSlot = [&](const m::AutonomousCreature &e,
                                     unsigned targetSlot) -> bool {
    const auto &ex = c.execution.at(e.ai.slot);
    const m::CreatureOrder *curOrder = nullptr;
    if (ex.orderCursor) {
      for (const auto &ord : ex.orders) {
        if (ord.serial == *ex.orderCursor) {
          curOrder = &ord;
          break;
        }
      }
    }
    const bool orderAttack = curOrder && curOrder->kind == 3u;
    const bool behAttack =
        (e.ai.behavior == 3u || e.ai.behavior == 9u || e.ai.behavior == 10u ||
         e.ai.behavior == 11u);
    if (!orderAttack && !behAttack)
      return false;
    return (orderAttack && curOrder->target == int(targetSlot)) ||
           e.ai.target == int(targetSlot);
  };
  enemyMetrics.reserve(enemies.size());
  for (unsigned eid : enemies) {
    enemyMetrics.push_back(metricsOf(eid));
  }
  if (s.economy.originalRules) {
    for (const auto &e : c.world.creatures) {
      if (!living(e))
        continue;
      bool hitsOwned = false;
      for (unsigned aid : allies) {
        if (c.world.creatures[aid].ai.owner == owner &&
            isActivelyAttackingSlot(e, aid)) {
          hitsOwned = true;
          break;
        }
      }
      if (hitsOwned)
        threatMetrics.push_back(metricsOf(e.ai.slot));
    }
  } else {
    for (unsigned eid : enemies) {
      const auto &e = c.world.creatures[eid];
      const auto &em = metricsOf(eid);
      const bool targetingFriendly =
          e.ai.target >= 0 &&
          std::size_t(e.ai.target) < c.world.creatures.size() &&
          living(c.world.creatures[std::size_t(e.ai.target)]) &&
          c.world.creatures[std::size_t(e.ai.target)].ai.owner == owner;
      if (targetingFriendly ||
          ((e.ai.behavior == 3u || e.ai.engaged != 0u) &&
           std::any_of(allies.begin(), allies.end(), [&](unsigned aid) {
             return c.world.creatures[aid].ai.owner == owner &&
                    withinRadius(e.ai.position, c.world.creatures[aid].ai.position,
                                 4u);
           }))) {
        threatMetrics.push_back(em);
      }
    }
  }

  casterDanger = dangerForActor(wizard);

  groupCtx.undeadSpeciesMask = undeadMask;
  groupCtx.waCreatureCount = std::int32_t(ownedCombatCount);
  groupCtx.waMana = std::int32_t(s.admission.resource.at(v.actor) >> 8);
  groupCtx.waMaxMana = std::int32_t(v.maximumMana);
  groupCtx.waManaGain = ownedManaGain;
  groupCtx.waWizardDanger = casterDanger;
  groupCtx.waWizardHealth = std::int32_t(wizard.ai.health);
  groupCtx.waWizardMaxHealth = std::int32_t(wizard.ai.maximumHealth);
  groupCtx.manaGainPerPop = 33;
  groupCtx.mods = strengthMods;

  // Exact PE32 personality preference weights (0x0040EE3C) from WZD AI weights;
  // synthetic CampaignDifficulty aggression offset only applies outside originalRules.
  const bool enemyAi = !isAllied(c, 0, owner);
  const int aggOffset =
      (!s.economy.originalRules && enemyAi)
          ? profile.aiDecisionProfile.difficulty.aiAggressionOffset
          : 0;
  const int wAgg = std::max(
      0, (v.spellbook.enabled ? std::max(0, v.spellbook.aggressiveAttack) : 100) +
             aggOffset);
  const int wCaut = v.spellbook.enabled ? std::max(0, v.spellbook.cautiousAttack) : 0;
  wEvade = v.spellbook.enabled ? std::max(0, v.spellbook.evadeDetection) : 0;
  const int wRetreat = v.spellbook.enabled ? std::max(0, v.spellbook.retreat) : 100;
  const int wProtect = v.spellbook.enabled ? std::max(0, v.spellbook.protectWizard) : 90;
  offPref = std::clamp(wAgg, 0, 200);
  defPref = std::clamp(std::max(wProtect, wCaut), 0, 200);
  evadePref = std::clamp(std::max(wEvade, wRetreat), 0, 200);

  closestEnemyPos = wizard.ai.position;
  const auto dims = c.world.dimensions;
  const bool wrapToroidal = profile.navigationSeal.empty() && dims.x > 0 && dims.y > 0;
  for (unsigned eid : enemies) {
    const auto epos = c.world.creatures[eid].ai.position;
    const unsigned d =
        wrapToroidal ? cellChebyshevWrapped(wizard.ai.position, epos, dims)
                     : cellChebyshev(wizard.ai.position, epos);
    if (d < closestEnemyDist) {
      closestEnemyDist = d;
      closestEnemyPos = epos;
    }
  }
  wizardPressured = closestEnemyDist <= 6u || wizard.ai.engaged != 0u;
  wizardThreats = threatsForAlly(v.actor, 6u);
  wizardAreaAllies = collectMetricsNear(allies, wizard.ai.position, 8u);
  wizardAreaEnemies = collectMetricsNear(enemies, wizard.ai.position, 8u);
  spellIronSkinPct =
      (74u < s.spellMeta.size() && s.spellMeta[74u].strength > 0)
          ? s.spellMeta[74u].strength
          : 50;

  // Active Totem of Life (69) / Guardian (70) catalog for 0x00414BC0 fallback targeting.
  for (const auto &ef : s.effects) {
    if (!ef.active || !ef.extended || (ef.spell != 69u && ef.spell != 70u))
      continue;
    activeTotemEntries.push_back({
        ef.spell,
        isAllied(c, owner, int(ef.extended->owner)),
        {ef.extended->aim.x, ef.extended->aim.y, ef.extended->aim.z},
    });
  }
  // Route-aware caster state for 0x00414CC0 caster-in-effect hazard guard.
  casterRouteState = {
      {wizard.ai.position.x, wizard.ai.position.y, wizard.ai.position.z},
      {wizard.destination.x, wizard.destination.y, wizard.destination.z},
      wizard.ai.behavior,
      false,
      0u,
      {}};
  if (v.actor < c.execution.size()) {
    const auto &ex = c.execution[v.actor];
    for (const auto &ord : ex.orders) {
      if (ord.kind == 2u) {
        casterRouteState.hasRegionalRoute = true;
        casterRouteState.routeWaypoints.push_back(
            {ord.destination.x, ord.destination.y, ord.destination.z});
      }
    }
  }
}

int WizardTacticalContext::spellWaitOf(unsigned spell) const {
  if (spell >= 104u || !v.learned[spell])
    return INT_MAX;
  int &entry = cachedSpellWait[spell];
  if (entry == -2)
    entry = waitFn(v.actor, spell, 1);
  return entry;
}

void WizardTacticalContext::considerBaseline(float score) {
  if (!brainRng)
    return;
  const float clamped = std::clamp(score, -1.0f, 1.0f);
  if (!weightedDecision || clamped == 1.0f || bestScore == 1.0f) {
    if (bestScore <= clamped) {
      if (bestScore < clamped)
        tieCount = 0u;
      ++tieCount;
      if ((m::nextRandom(*brainRng) & 0x7fffffffu) % tieCount == 0u) {
        bestScore = clamped;
        best.reset();
      }
    }
  } else {
    const float w = clamped > -1.0f ? 1.0f : 0.0f;
    weightSum += w;
    if (weightSum == 0.0f ||
        static_cast<long double>(m::nextRandom(*brainRng) & 0x7fffffffu) *
                0x1p-31L <
            static_cast<long double>(w) / weightSum) {
      best.reset();
      if (bestScore < clamped)
        bestScore = clamped;
    }
  }
}

void WizardTacticalContext::consider(unsigned spell, unsigned target,
                                     m::Cell aim, float score, int summonWait,
                                     std::optional<m::Cell> customStand) {
  const float clamped = std::clamp(score, -1.0f, 1.0f);
  // Exact Chaos.exe Brain 1 per-evaluated-candidate notional planning cost
  // (Summon/RaiseDead/Illusion/SpyingEye account for their own exact costs at evaluation time).
  if (spell == 73u) {
    brainCostUnits += 2; // owner_campaign_wizard.cpp:86
  } else if (spell == 33u || spell == 34u || spell == 35u || spell == 38u ||
             spell == 44u || spell == 46u || spell == 50u || spell == 54u ||
             spell == 58u || spell == 60u || spell == 62u || spell == 65u ||
             spell == 69u || spell == 70u || spell == 71u || spell == 72u ||
             spell == 75u || spell == 76u || spell == 77u || spell == 78u ||
             spell == 80u || spell == 81u || spell == 87u || spell == 88u ||
             spell == 89u || spell == 91u || spell == 92u) {
    brainCostUnits += 1;
  }
  const int manaW = spell < 104u ? std::max(0, spellWaitOf(spell)) : 0;
  cs::NativeWizardPlan p;
  p.spell = spell;
  p.target = target;
  p.stand = customStand.value_or(wizard.ai.position);
  p.aim = aim;
  p.score = clamped;
  p.summonWait = std::max(std::max(0, summonWait), manaW < INT_MAX ? manaW : 0);
  if (brainRng) {
    // Exact Chaos.exe 0x004287c0..0x004288a0 (ConsiderCandidate reservoir sampling)
    // drawing directly from the shared OwnerBrain PRNG (0x006a29d8).
    if (!weightedDecision || clamped == 1.0f || bestScore == 1.0f) {
      if (bestScore <= clamped) {
        if (bestScore < clamped)
          tieCount = 0u;
        ++tieCount;
        if ((m::nextRandom(*brainRng) & 0x7fffffffu) % tieCount == 0u) {
          if (best)
            runnerUp = best;
          bestScore = clamped;
          best = p;
        }
      } else if (!runnerUp || clamped > runnerUp->score) {
        runnerUp = p;
      }
    } else {
      const float w = clamped > -1.0f ? 1.0f : 0.0f;
      weightSum += w;
      if (weightSum == 0.0f ||
          static_cast<long double>(m::nextRandom(*brainRng) & 0x7fffffffu) *
                  0x1p-31L <
              static_cast<long double>(w) / weightSum) {
        if (best)
          runnerUp = best;
        best = p;
        if (bestScore < clamped)
          bestScore = clamped;
      } else if (!runnerUp || clamped > runnerUp->score) {
        runnerUp = p;
      }
    }
    return;
  }
  if (!best || clamped > best->score) {
    if (best)
      runnerUp = best;
    best = p;
  } else if (!runnerUp || clamped > runnerUp->score) {
    runnerUp = p;
  }
}

bool WizardTacticalContext::readyNow(unsigned spell) const {
  const int w = spellWaitOf(spell);
  return w >= 0 && w <= kMaxManaWaitTicks;
}

unsigned WizardTacticalContext::spellRangeOf(unsigned spell) const {
  return unsigned(std::max(1, s.spells.at(spell).range));
}

bool WizardTacticalContext::inRangeCell(unsigned spell, m::Cell targetPos) const {
  const auto dims = c.world.dimensions;
  const unsigned rng = spellRangeOf(spell);
  if (s.economy.originalRules && profile.navigationSeal.empty() && dims.x > 0 && dims.y > 0) {
    // Exact Chaos.exe 0x004e1400 (canCast range check): 3D sub-tile Euclidean
    // distance with toroidal XY wrap (< Range * 32).
    const game::Pe32IntVec3 src{wizard.ai.position.x * 32 + 16,
                                wizard.ai.position.y * 32 + 16,
                                wizard.ai.position.z * 16 + 8};
    const game::Pe32IntVec3 dst{targetPos.x * 32 + 16,
                                targetPos.y * 32 + 16,
                                targetPos.z * 16 + 8};
    return game::pe32IsWithinSubTileRange3D(src, dst, int(rng) * 32, dims.x, dims.y);
  }
  if (profile.navigationSeal.empty() && dims.x > 0 && dims.y > 0)
    return cellChebyshevWrapped(wizard.ai.position, targetPos, dims) <= rng;
  return cellChebyshev(wizard.ai.position, targetPos) <= rng;
}

ResolvedStand WizardTacticalContext::resolveSpellStand(
    unsigned spell, unsigned targetSlot, m::Cell aimCell, bool requireClearShot,
    bool currentClearShot, unsigned minSelfSafetyRadius, int grant) {
  const auto dims = c.world.dimensions;
  const unsigned rng = spellRangeOf(spell);
  const unsigned curOctDist =
      unsigned(m::creatureDistance(wizard.ai.position, aimCell, dims));
  const bool curSafe =
      minSelfSafetyRadius == 0u ||
      !withinRadius(wizard.ai.position, aimCell, minSelfSafetyRadius);
  const bool requireThrowArc =
      s.economy.originalRules && !requireClearShot &&
      spell < profile.spellCfg.size() && profile.spellCfg[spell].loaded &&
      profile.spellCfg[spell].lofType == 6u &&
      targetSlot != v.actor;
  auto hasClearThrowFrom = [&](m::Cell cell) -> bool {
    if (!requireThrowArc)
      return true;
    // Exact Chaos.exe 0x00415100 -> 0x0040af00 -> 0x0057ca40 (LOF_THROWCAST):
    // ground-targeted spells (cs::spellTargetsGround) pass target=nullptr and aim
    // at aimCell center; creature-targeted spells pass targetSlot and aim at
    // target.finePosition + target.aim (matching wizards_casting.cpp:122).
    const std::optional<unsigned> tgtOpt =
        (!cs::spellTargetsGround(spell) && targetSlot < c.world.creatures.size())
            ? std::optional<unsigned>(targetSlot)
            : std::nullopt;
    return hasClearBallisticThrowArc(c, profile, v.actor, aimCell, spell,
                                     tgtOpt, 0, std::nullopt, cell);
  };
  // Exact Chaos.exe 0x0040ad00 -> 0x0057c730 (checkPe32CastAdmissible):
  // Spells that never call 0x40b130 stand search (grant <= 0) validate exact
  // current-tile range, LOF/LOS, and AllowedTargets bitmask (e.g. Excalibur/
  // ScythianBow/Ornithopter rawMask 0x02 admits own wizard only, never allies).
  if (grant <= 0 && s.economy.originalRules) {
    const std::optional<unsigned> tgtOpt =
        (!cs::spellTargetsGround(spell) && targetSlot < c.world.creatures.size())
            ? std::optional<unsigned>(targetSlot)
            : std::nullopt;
    if (checkPe32CastAdmissible(c, profile, v.actor, spell, tgtOpt, aimCell,
                                std::nullopt) == 0) {
      return {true, wizard.ai.position, 0};
    }
    return {};
  }
  if (curOctDist <= rng * 2u && curSafe &&
      (!requireClearShot || currentClearShot) &&
      hasClearThrowFrom(wizard.ai.position))
    return {true, wizard.ai.position, 0};

  constexpr unsigned kMaxStandRadius = 5u;
  if (grant <= 0 || !wizardCanStepToStand || standSearchBudget <= 0 ||
      curOctDist > (rng + kMaxStandRadius) * 2u + kMaxStandRadius) {
    return {};
  }
  if (!standGeom)
    standGeom.emplace(const_cast<cs::Continuation &>(c), profile.native);

  const bool ballistic = game::pe32IsBallisticCreatureSpell(spell);
  const int cappedGrant = std::min(grant, standSearchBudget);
  game::Pe32AiStandSearchInput sin;
  sin.start = {wizard.ai.position.x, wizard.ai.position.y, wizard.ai.position.z};
  sin.mapWidth = dims.x;
  sin.mapHeight = dims.y;
  sin.mapDepth = dims.z;
  sin.maxExpansions = cappedGrant;
  sin.maxRadiusTiles = int(kMaxStandRadius);
  sin.motionSpeed = wizardMotionSpeed;
  sin.wrapXY = false;

  auto canCastFrom = [&](game::Pe32AiGridCell cand) -> bool {
    const m::Cell cell{cand.x, cand.y, cand.z};
    if (unsigned(m::creatureDistance(cell, aimCell, dims)) > rng * 2u)
      return false;
    if (minSelfSafetyRadius > 0u && withinRadius(cell, aimCell, minSelfSafetyRadius))
      return false;
    if (!requireClearShot)
      return hasClearThrowFrom(cell);
    if (cell == wizard.ai.position)
      return currentClearShot;
    const int dir =
        game::pe32AiCompassDirection8(aimCell.x - cell.x, aimCell.y - cell.y);
    m::Cell muzzleOff{};
    if (spell == 73u)
      muzzleOff = s.admission.muzzle.at(wizard.ai.type).at(unsigned(dir & 7));
    else
      muzzleOff = profile.native.types.at(wizard.ai.type).muzzleOffsets.at(unsigned(dir & 7));
    const std::array<std::int32_t, 3> originSub{
        cell.x * 32 + wizard.aimXY + muzzleOff.x,
        cell.y * 32 + wizard.aimXY + muzzleOff.y,
        cell.z * 16 + wizard.aimZ + muzzleOff.z};
    return hasClearProjectileShotFrom(c, profile, v.actor, targetSlot, spell,
                                      originSub, ballistic);
  };
  auto expandNeighbors = [&](game::Pe32AiGridCell from,
                             std::vector<game::Pe32AiStandNeighbor> &out) {
    const std::uint64_t key =
        (std::uint64_t(std::uint16_t(from.z)) << 32) |
        (std::uint64_t(std::uint16_t(from.y)) << 16) |
        std::uint64_t(std::uint16_t(from.x));
    if (const auto it = standNeighborCache.find(key);
        it != standNeighborCache.end()) {
      out = it->second;
      return;
    }
    constexpr int kDirs[8][3] = {
        {0, -1, 10}, {1, 0, 10}, {0, 1, 10}, {-1, 0, 10},
        {1, -1, 14}, {1, 1, 14}, {-1, 1, 14}, {-1, -1, 14}};
    const m::Cell fromCell{from.x, from.y, from.z};
    for (const auto &d : kDirs) {
      const int nx = from.x + d[0];
      const int ny = from.y + d[1];
      if (nx < 1 || nx >= dims.x - 1 || ny < 1 || ny >= dims.y - 1)
        continue;
      for (int dz : {0, 1, -1}) {
        const int nz = from.z + dz;
        if (nz < 1 || nz >= dims.z - 1)
          continue;
        const m::Cell q{nx, ny, nz};
        unsigned cat = 0u;
        if (standGeom->move(wizard, fromCell, q, cat)) {
          out.push_back({{nx, ny, nz}, d[2]});
          break;
        }
      }
    }
    standNeighborCache.emplace(key, out);
  };

  // Exact Chaos.exe 0x0042ed60 (1-2KB #43 G01/G03/G04/G05/G07):
  // Stand search with R250 swap-pop neighbor shuffle, relaxation-time canCastFrom,
  // open-top optimality bound, and predecessor path reconstruction. Keep search
  // state strictly local to this call (never thread_local) so interleaved live
  // sessions and CMD1 cold-reloads remain 100% deterministic.
  game::Pe32AiStandSearchState state;
  std::optional<m::RandomState> localStandRng;
  if (!brainRng) {
    const std::uint32_t seed =
        (v.actor * 2654435761u) ^ (spell * 40503u) ^ (targetSlot * 1140071481u) ^
        std::uint32_t((wizard.ai.position.z * dims.y + wizard.ai.position.y) * dims.x +
                      wizard.ai.position.x);
    localStandRng = m::seedRandom(seed);
  }
  m::RandomState &standRngRef = brainRng ? *brainRng : *localStandRng;
  std::int32_t sliceBudget = cappedGrant;
  const auto res = game::pe32AiAdvanceSpellCastStand(
      state, sin, sliceBudget, canCastFrom, expandNeighbors,
      [&]() { return m::nextRandom(standRngRef); });
  standSearchBudget = std::max(0, standSearchBudget - res.expanded);
  if (res.expanded > 0)
    brainCostUnits += (res.expanded + 5) / 6;
  if (res.paused || !res.found)
    return {};
  return {true, m::Cell{res.stand.x, res.stand.y, res.stand.z}, res.travelTicks};
}

const game::Pe32AiCreatureMetrics &
WizardTacticalContext::metricsOf(unsigned slot) {
  auto &entry = metricsCache.at(slot);
  if (!entry)
    entry = buildLiveCreatureMetrics(c, profile, slot);
  return *entry;
}

std::int32_t WizardTacticalContext::localEnemyDangerAt(m::Cell cell) const {
  std::int32_t local = 0;
  for (unsigned eid : enemies) {
    const auto &e = c.world.creatures[eid];
    const unsigned d = cellChebyshev(cell, e.ai.position);
    if (d <= 4u) {
      const std::int32_t proximity = std::int32_t(5u - d);
      local += proximity * std::max<std::int32_t>(50, std::int32_t(e.ai.health));
    }
  }
  return local;
}

std::int32_t
WizardTacticalContext::dangerForActor(const m::AutonomousCreature &actor) const {
  std::int32_t reg = 0;
  if (c.native.regionalDanger && actor.region >= 0 &&
      unsigned(actor.region) < c.native.regions.size()) {
    reg = m::regionDanger(actor, c.native.regions[unsigned(actor.region)],
                          c.native.regionalRiskPowers);
  }
  return std::max(reg, localEnemyDangerAt(actor.ai.position));
}

std::int32_t WizardTacticalContext::dangerNearCell(m::Cell cell) const {
  std::int32_t reg = 0;
  if (c.native.regionalDanger && !c.native.regions.empty()) {
    std::int32_t bestIdx = -1;
    unsigned bestD = 16u;
    for (std::size_t i = 0u; i < c.native.regions.size(); ++i) {
      const unsigned d = cellChebyshev(c.native.regions[i].position, cell);
      if (d < bestD) {
        bestD = d;
        bestIdx = static_cast<std::int32_t>(i);
      }
    }
    // Exact PE32 0x00523360: returns sentinel 50 (0x32) when no region covers cell.
    reg = game::pe32AiTeleportDestinationDanger(
        bestIdx, static_cast<std::int32_t>(c.native.regions.size()),
        [&](std::int32_t idx) -> std::int32_t {
          return m::regionDanger(wizard, c.native.regions[std::size_t(idx)],
                                 c.native.regionalRiskPowers);
        });
  }
  return std::max(reg, localEnemyDangerAt(cell));
}

std::vector<game::Pe32AiCreatureMetrics>
WizardTacticalContext::collectMetricsNear(const std::vector<unsigned> &slots,
                                          m::Cell center, unsigned radius,
                                          std::optional<unsigned> excludeSlot) {
  std::vector<game::Pe32AiCreatureMetrics> out;
  for (unsigned sid : slots) {
    if (excludeSlot && sid == *excludeSlot)
      continue;
    if (withinRadius(c.world.creatures[sid].ai.position, center, radius))
      out.push_back(metricsOf(sid));
  }
  return out;
}

game::Pe32AiTotemCellInfo
WizardTacticalContext::probeCellForAi(std::int32_t x, std::int32_t y,
                                      std::int32_t z) const {
  const auto dims = c.world.dimensions;
  game::Pe32AiTotemCellInfo info;
  if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
    return info;
  const std::size_t idx =
      (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) * std::size_t(dims.x) +
      std::size_t(x);
  if (idx >= c.native.cells.size())
    return info;
  const auto &cell = c.native.cells[idx];
  info.tileId = cell.kind;
  info.creatureOccupant = cell.occupant;
  info.itemOccupant = 0xffffu;
  if (cell.kind < profile.native.terrain.size()) {
    info.flagsB0 = profile.native.terrain[cell.kind].flags_b0;
    info.classification94 = profile.native.terrain[cell.kind].classification_94;
  }
  return info;
}

std::vector<game::Pe32AiCreatureMetrics>
WizardTacticalContext::collectPe32ObsGroup(
    const std::vector<unsigned> &slots, m::Cell center, unsigned radius,
    const game::Pe32AiObsGroupFilter &filter,
    std::optional<unsigned> excludeSlot) {
  // Exact PE32 Section B + Group 4 observation-group collectors (0x00419920 +
  // 0x0040f9e0..0x00412cc0, 0x00522610 open-sky) with 3D squared distance,
  // strict-owner, undead/non-undead, Hermes, status/behavior, and 0x004e14a0 voxel LOS.
  std::vector<game::Pe32AiCreatureMetrics> out;
  const auto dims = c.world.dimensions;
  const bool wrapToroidal = profile.navigationSeal.empty();
  const game::Pe32AiGridCell mapDims{dims.x, dims.y, dims.z};
  const game::Pe32AiGridCell aimCell{center.x, center.y, center.z};
  auto isVoxelSolid = [&](std::int32_t tx, std::int32_t ty, std::int32_t tz,
                          std::int32_t vx, std::int32_t vy, std::int32_t vz) -> bool {
    if (tz < 0 || tz >= dims.z || tx < 0 || tx >= dims.x || ty < 0 || ty >= dims.y)
      return true;
    const std::size_t idx =
        (std::size_t(tz) * std::size_t(dims.y) + std::size_t(ty)) * std::size_t(dims.x) +
        std::size_t(tx);
    if (idx >= c.native.cells.size())
      return true;
    const unsigned kind = c.native.cells[idx].kind;
    if (kind == 0u || kind >= profile.native.terrain.size())
      return false;
    const auto byteVal = std::to_integer<std::uint8_t>(
        profile.native.terrain[kind].unknown_00[std::size_t(vy + vz * 8)]);
    return (byteVal & static_cast<std::uint8_t>(1u << vx)) != 0u;
  };
  // Exact Chaos.exe 0x00410500/0x00411e70 (Lure) vs 0x00410860/0x004121c0/0x00411790/0x00412cc0:
  // Lure traces LOS up to CreatureDef[cand.species].VIEW_RANGE << 5;
  // Magic Mist & Totem trace LOS up to radius << 5 (no +32 subcell slack).
  const std::int32_t defaultSubRange = std::max<std::int32_t>(32, int(radius) * 32);
  auto probeFn = [this](std::int32_t x, std::int32_t y, std::int32_t z) {
    return probeCellForAi(x, y, z);
  };
  for (unsigned sid : slots) {
    const auto &cr = c.world.creatures[sid];
    const auto &cm = c.maintenance.at(sid);
    std::int32_t maxSubRange = defaultSubRange;
    if (filter.useCandidateViewRangeLos) {
      const std::int32_t viewTiles = pe32SpeciesViewRange(
          c, profile, cr.ai.type, std::max<std::int32_t>(1, int(radius)));
      maxSubRange = std::max<std::int32_t>(32, viewTiles * 32);
    }
    auto hasClearLos = [&](game::Pe32AiGridCell fromCell,
                           game::Pe32AiGridCell toCell) -> bool {
      const game::Pe32IntVec3 subStart{fromCell.x * 32 + 16, fromCell.y * 32 + 16,
                                       fromCell.z * 16 + 8};
      const game::Pe32IntVec3 subEnd{toCell.x * 32 + 16, toCell.y * 32 + 16,
                                     toCell.z * 16 + 8};
      return game::pe32TraceLineOfSightQuarterSub(
          subStart, subEnd, maxSubRange, dims.x, dims.y, isVoxelSolid, {},
          wrapToroidal);
    };
    game::Pe32AiObsCandidateState csState;
    csState.alive = living(cr);
    csState.visibleToOwner =
        owner >= 0 && owner < 8 && cr.ai.visible[unsigned(owner)] > 0;
    csState.isAlliedToOwner = isAllied(c, owner, cr.ai.owner);
    csState.isStrictOwnedByOwner = (cr.ai.owner == owner);
    csState.isSameAsTarget = excludeSlot && sid == *excludeSlot;
    csState.isWizard = m::isWizardKind(cr.ai.kind);
    csState.isHermes = (cr.ai.type == 27u);
    csState.isUndead =
        (cr.ai.physical != 0u) ||
        (cr.ai.type < profile.native.types.size() &&
         profile.native.types[cr.ai.type].isUndead);
    csState.hasBehavior6 = cr.ai.behavior == 6u;
    csState.hasFlag784 = cm.status780 != 0u;
    csState.hasFlag798 = cm.status819 != 0u;
    csState.hasFlagDE3 = cr.blockDE3 != 0u;
    csState.creatureHeight = std::max<std::int32_t>(1, int(cr.height));
    csState.position = {cr.ai.position.x, cr.ai.position.y, cr.ai.position.z};
    if (filter.requireOpenSky) {
      csState.hasOpenSky = game::pe32AiHasOpenSky(
          csState.position, csState.creatureHeight, dims.z, probeFn);
    }
    if (game::pe32AiMatchesObsGroupFilter(filter, csState, aimCell, int(radius),
                                          mapDims, wrapToroidal, hasClearLos)) {
      out.push_back(metricsOf(sid));
    }
  }
  return out;
}

std::optional<m::Cell>
WizardTacticalContext::tryFindTotemHazardCell(m::Cell targetPos,
                                              unsigned spellId) const {
  // Exact PE32 0x00412fc0 27-offset 3D totem/hazard cell finder (headroom 6 or 7).
  const auto dims = c.world.dimensions;
  const bool wrapToroidal = profile.navigationSeal.empty();
  auto probeFn = [this](std::int32_t x, std::int32_t y, std::int32_t z) {
    return probeCellForAi(x, y, z);
  };
  const auto found = game::pe32AiFindTotemHazardCell(
      {wizard.ai.position.x, wizard.ai.position.y, wizard.ai.position.z},
      {targetPos.x, targetPos.y, targetPos.z}, spellId,
      {dims.x, dims.y, dims.z}, wrapToroidal, probeFn);
  if (found.found)
    return m::Cell{found.baseCell.x, found.baseCell.y, found.baseCell.z};
  return std::nullopt;
}

m::Cell WizardTacticalContext::findTotemHazardCell(m::Cell targetPos,
                                                   unsigned spellId) const {
  if (const auto found = tryFindTotemHazardCell(targetPos, spellId))
    return *found;
  return targetPos;
}

std::vector<game::Pe32AiCreatureMetrics>
WizardTacticalContext::collectBlastExposedMetrics(
    const std::vector<unsigned> &slots, m::Cell center, unsigned radius,
    const game::Pe32BlastWaveGrid &wave, std::optional<unsigned> excludeSlot) {
  std::vector<game::Pe32AiCreatureMetrics> out;
  const auto dims = c.world.dimensions;
  for (unsigned sid : slots) {
    if (excludeSlot && sid == *excludeSlot)
      continue;
    const auto pos = c.world.creatures[sid].ai.position;
    if (!withinRadius(pos, center, radius))
      continue;
    const int dx = game::pe32TorusSignedDelta(pos.x, center.x, dims.x);
    const int dy = game::pe32TorusSignedDelta(pos.y, center.y, dims.y);
    const int dz = pos.z - center.z;
    if (std::abs(dx) <= 9 && std::abs(dy) <= 9 && std::abs(dz) <= 9 &&
        wave.atOffset(dx, dy, dz) <= 0) {
      continue;
    }
    out.push_back(metricsOf(sid));
  }
  return out;
}

std::vector<game::Pe32AiCreatureMetrics>
WizardTacticalContext::threatsForAlly(unsigned aid, unsigned radius) {
  std::vector<game::Pe32AiCreatureMetrics> out;
  const auto &a = c.world.creatures[aid];
  if (s.economy.originalRules) {
    // Exact Chaos.exe 0x0040fc40 (OwnerBrain::CollectAttackersOf(subject)):
    // iterates ALL living creatures (0x52a710 with 0x412aa0, no visible[owner]
    // or distance filter) with active order.kind == 3 or behavior in {9,10,11}
    // targeting `aid` via order.target or Creature+0x64c targetId.
    for (const auto &e : c.world.creatures) {
      if (!living(e))
        continue;
      const auto &ex = c.execution.at(e.ai.slot);
      const m::CreatureOrder *curOrder = nullptr;
      if (ex.orderCursor) {
        for (const auto &ord : ex.orders) {
          if (ord.serial == *ex.orderCursor) {
            curOrder = &ord;
            break;
          }
        }
      }
      const bool orderAttack = curOrder && curOrder->kind == 3u;
      const bool behAttack =
          (e.ai.behavior == 3u || e.ai.behavior == 9u ||
           e.ai.behavior == 10u || e.ai.behavior == 11u);
      if (!orderAttack && !behAttack)
        continue;
      if ((orderAttack && curOrder->target == int(aid)) ||
          e.ai.target == int(aid)) {
        out.push_back(metricsOf(e.ai.slot));
      }
    }
    return out;
  }
  for (unsigned eid : enemies) {
    const auto &e = c.world.creatures[eid];
    const bool targetingA = (e.ai.target == int(aid));
    if (targetingA || withinRadius(e.ai.position, a.ai.position, radius))
      out.push_back(metricsOf(eid));
  }
  return out;
}

game::Pe32AiSpellCastCommon
WizardTacticalContext::makeCastCommon(unsigned spellId, unsigned /*spatialDist*/,
                                      int delayTicks) const {
  game::Pe32AiSpellCastCommon cc;
  cc.manaFp8 = effectiveManaFp8;
  // Exact 0x0040EC70 (-126 SC_MANA_DELAY): max(mana wait ticks, stand travel ticks).
  const int manaW = spellId < 104u ? spellWaitOf(spellId) : 0;
  const int effManaW = (manaW >= 0 && manaW < INT_MAX) ? manaW : 0;
  cc.castRange = std::max(effManaW, std::max(0, delayTicks));
  cc.spellManaCost = spellId < s.admission.spells.size()
                         ? std::int32_t(s.admission.spells[spellId].cost)
                         : 0;
  cc.castCount = 1;
  cc.spellPriorP = spellAiAdjustment(profile, spellId);
  if (brainRng) {
    cc.rngNext = &drawBrainRngCallback;
    cc.rngCtx = brainRng;
  }
  return cc;
}

game::Pe32AiCreatureProfileBreakdown
WizardTacticalContext::scoreCreatureProfile(
    const game::Pe32AiCreatureMetrics &cand, double baseScore,
    const std::vector<game::Pe32AiCreatureMetrics> &threats) const {
  game::Pe32AiCreatureProfileInput pin;
  pin.candidate = cand;
  pin.friendlyGroup = friendlyMetrics;
  pin.enemyGroup = enemyMetrics;
  pin.threatGroup = threats;
  pin.casterDanger = casterDanger;
  pin.baseScore = baseScore;
  pin.undeadSpeciesMask = undeadMask;
  pin.hostileEnemySpells = hostileEnemySpells;
  pin.mods = strengthMods;
  return game::pe32AiScoreCreatureProfile(pin, aiSlots);
}

double WizardTacticalContext::applySpellCastCostAndPrior(
    double initialScore, double initialWeight, unsigned spellId,
    unsigned castRange) const {
  // Exact Chaos.exe 0x0040ec88..0x0040ec9d: wait > 200 returns -1.0f
  // immediately before applying cost terms or drawing jitter (0x0040ed48).
  if (static_cast<std::int64_t>(castRange) > game::kPe32AiSpellCastMaxRange)
    return -1.0;
  game::Pe32AiSpellCastInput cin;
  cin.initialScore = initialScore;
  cin.initialTotalWeight = initialWeight;
  cin.manaFp8 = effectiveManaFp8;
  cin.castRange = std::int32_t(castRange);
  cin.spellManaCost = spellId < s.admission.spells.size()
                          ? std::int32_t(s.admission.spells[spellId].cost)
                          : 0;
  cin.castCount = 1;
  cin.spellPriorP = spellAiAdjustment(profile, spellId);
  if (brainRng) {
    cin.applyJitter = true;
    cin.rngRaw = m::nextRandom(*brainRng);
  } else {
    cin.applyJitter = false;
  }
  return game::pe32AiScoreSpellCast(cin, aiSlots);
}

} // namespace mnm::encounter::strategic_detail

namespace mnm::encounter {

std::optional<cs::NativeWizardPlan> selectFullWizardTacticalPlan(
    const cs::Continuation &c, const Profile &profile,
    const cs::NativeWizardController &v,
    const std::function<int(unsigned actor, unsigned spell, unsigned count)> &waitFn,
    const std::function<bool(unsigned source, unsigned target)> &clearShotFn,
    int *outBrainCostUnits, cs::model::RandomState *brainRng,
    int maxStandSearchExpansions) {
  using namespace strategic_detail;
  const auto &wizard = c.world.creatures.at(v.actor);
  if (!living(wizard)) {
    if (outBrainCostUnits)
      *outBrainCostUnits = 0;
    return std::nullopt;
  }

  WizardTacticalContext ctx(c, profile, v, waitFn, clearShotFn, brainRng,
                            maxStandSearchExpansions);
  if (ctx.brainRng) {
    // Exact Chaos.exe 0x004239ff..0x00423a5c (AIRandomness) at Brain 1 start:
    // roll once against 0x006a29d8 in Campaign (gameMode == 0) when an active
    // hostile human army exists, then consider the -1.0f fallback evaluator.
    if (!profile.navigationSeal.empty() &&
        hasActiveHostileHumanArmy(c, ctx.owner)) {
      const std::uint32_t rollWord = m::nextRandom(*ctx.brainRng);
      ctx.weightedDecision = game::pe32ShouldUseRandomAiDecision(
          rollWord, static_cast<std::uint32_t>(profile.difficulty),
          profile.pe32DifficultyTable);
    }
    ctx.considerBaseline(-1.0f);
  }
  const unsigned cureMag =
      41u < ctx.s.spells.size() ? unsigned(std::max(1, ctx.s.spells[41].magnitude)) : 100u;

  evaluateWizardSurvivalSpells(ctx, cureMag);
  evaluateWizardHealingAndDisenchant(ctx, cureMag);
  evaluateWizardAllyBuffs(ctx);
  evaluateWizardOffenseAndSpatialSpells(ctx);
  // Exact Chaos.exe Kind-35 Guardian / Kind-55 Totem of Fear (owner_campaign_summon_effects.cpp:254):
  // when enemies are absent, Prepare still probes the wizard's ownedObservations cluster.
  if (ctx.enemies.empty()) {
    if (ctx.readyNow(70))
      ctx.brainCostUnits += 1;
    if (ctx.readyNow(91))
      ctx.brainCostUnits += 1;
  }
  evaluateWizardSacrificeSpells(ctx);
  evaluateWizardSummonSpells(ctx);
  evaluateWizardSpyingEye(ctx);

  // Exact Chaos.exe Kind-59 Mana Reserve planning cost (owner_campaign_mana.cpp:192).
  if (v.maximumMana > 0u)
    ctx.brainCostUnits += 1;
  if (outBrainCostUnits)
    *outBrainCostUnits = ctx.brainCostUnits;

  // Exact PE32 Kind-59 Mana Reserve (owner_campaign_mana.cpp / 0x0044B6D0):
  // Competes as a "conserve mana" baseline against non-emergency spell candidates
  // so low-mana wizards hold mana rather than dumping it on low-value casts.
  if (v.maximumMana > 0u) {
    std::int32_t spriteReserve = 0;
    for (const auto &item : wizard.inventory) {
      if (item.available != 0 && item.count != 0 && item.kind == 19)
        spriteReserve += std::int32_t(item.magnitude * item.count);
    }
    const unsigned summonCap =
        v.spellbook.enabled ? v.spellbook.controlLimit : 4u;
    game::Pe32AiManaReserveInput mri;
    mri.manaFp8 = std::int32_t(ctx.s.admission.resource.at(v.actor));
    mri.manaSpritesReserve = spriteReserve;
    mri.maximumMana = std::int32_t(v.maximumMana);
    mri.activeProducers = ctx.ownedManaGain / 33;
    mri.producerRate = ctx.s.economy.originalRules
                           ? 1
                           : std::clamp<std::int32_t>(int(ctx.s.regenerationRate), 1, 4);
    mri.pressured = ctx.wizardPressured;
    mri.summonCount = std::int32_t(ctx.ownedCombatCount);
    mri.summonLimit = std::int32_t(summonCap);
    if (c.native.regionalDanger && ctx.owner >= 0 && ctx.owner < 8) {
      const auto &st = c.native.regionalDanger->state;
      mri.dangerTotal = std::int32_t(st.dangerTotals.at(unsigned(ctx.owner)));
      mri.deductionTotal = std::int32_t(st.deductionTotals.at(unsigned(ctx.owner)));
    }
    const float reserveScore = float(game::pe32AiScoreManaReserve(mri));
    if (ctx.brainRng) {
      const bool isEmergencySelfSave =
          ctx.best && ctx.best->target == v.actor &&
          (ctx.best->spell == 41u || ctx.best->spell == 55u || ctx.best->spell == 85u) &&
          wizard.ai.health * 2u < wizard.ai.maximumHealth;
      if (!isEmergencySelfSave) {
        const auto prevBest = ctx.best;
        ctx.considerBaseline(reserveScore);
        if (!ctx.best)
          return std::nullopt;
        // Preserve strict mana-conservation floor when weighted selection didn't clear best.
        if (prevBest && ctx.best->score <= reserveScore)
          return std::nullopt;
      }
    } else if (ctx.best) {
      const bool isEmergencySelfSave =
          ctx.best->target == v.actor &&
          (ctx.best->spell == 41u || ctx.best->spell == 55u || ctx.best->spell == 85u) &&
          wizard.ai.health * 2u < wizard.ai.maximumHealth;
      if (!isEmergencySelfSave) {
        if (ctx.best->score <= reserveScore)
          return std::nullopt;
        if (ctx.runnerUp && ctx.runnerUp->score <= reserveScore)
          ctx.runnerUp.reset();
      }
    }
  }

  if (!ctx.brainRng && ctx.best && ctx.runnerUp) {
    // Exact PE32 AIRandomness (0x00423a18..0x00423a5c): only rolls when
    // ArmyManager::HasActiveHostileArmy(owner) (0x00466980) finds an active
    // hostile human army; allied AI wizards stay 100% optimal even on
    // Initiate (60%) / Apprentice (15%).
    const bool isEmergencySelfSave =
        ctx.best->target == v.actor &&
        (ctx.best->spell == 41u || ctx.best->spell == 55u || ctx.best->spell == 85u) &&
        wizard.ai.health * 2u < wizard.ai.maximumHealth;
    const std::uint32_t rollWord =
        deterministicAiRollSeed(c.seed, ctx.s.tick, v.actor ^ 0x55aau);
    if (!isEmergencySelfSave && hasActiveHostileHumanArmy(c, ctx.owner) &&
        game::pe32ShouldUseRandomAiDecision(
            rollWord, static_cast<std::uint32_t>(profile.difficulty),
            profile.pe32DifficultyTable)) {
      ctx.best = ctx.runnerUp;
    }
  }
  if (ctx.best)
    ctx.best->score = std::clamp(ctx.best->score, -1.0f, 1.0f);
  return ctx.best;
}

} // namespace mnm::encounter
