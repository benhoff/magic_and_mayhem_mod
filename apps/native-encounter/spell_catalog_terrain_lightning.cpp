#include "spell_catalog_internal.hpp"
#include "../../game/simulation/pe32_blast_wave.hpp"
#include "../../game/simulation/pe32_spell_mechanics.hpp"
#include "../../game/simulation/pe32_kinematics_pushback.hpp"
#include "../../game/simulation/pe32_spatial_types.hpp"
#include "../../game/simulation/pe32_spell_cast_rules.hpp"
#include "../../game/simulation/pe32_spell_effects.hpp"
#include "../../game/simulation/pe32_spell_hazards.hpp"
#include "../../game/simulation/pe32_spell_parity.hpp"
#include "../../reconstruction/pathfinding/route_search.hpp"
#include "../command-session/native_regional.hpp"
#include "../command-session/native_regional_graph.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace mnm::encounter::spell_detail {

bool applyDisenchantToSlot(cs::Continuation &c, const Profile &profile,
                           const cs::NativeConsequences &fx,
                           cs::NativeWizardState &s, unsigned owner,
                           unsigned slot, unsigned effectiveStrength) {
  if (slot >= c.world.creatures.size() || slot >= c.maintenance.size() ||
      slot >= c.execution.size()) {
    return false;
  }
  auto &a = c.world.creatures.at(slot);
  if (!living(a))
    return false;
  // Exact Chaos.exe 0x0048ba03..0x0048ba58: ET 45 checks creature +0x7c (illusion flag)
  // BEFORE the hyperbolic MR check (0x0048ba74). If set, it calls AdjustHealth(-health,
  // owner, pos, 1), plays 3D sound 733 (0x2dd Disbelieve) at the ET 45 cell
  // (x, y, z + (height >> 1)), destroys the ET 45 tile, and skips the MR PRNG draw.
  if (s.economy.originalRules && a.block7c != 0u && !m::isWizardKind(a.ai.kind)) {
    fx.maintenance.health(a, -int(a.ai.health), int(owner), true);
    const m::Cell disbelieveCell{
        a.ai.position.x, a.ai.position.y,
        a.ai.position.z + int(std::max(1u, a.height) >> 1)};
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::effectCue, 0x2ddu,
            a.ai.slot, 43u, disbelieveCell});
    return true;
  }
  // Exact 0x0048ba74..0x0048bb67 hyperbolic MR check on all creatures in wave (DoMRCheck = TRUE):
  // draws from world simulation PRNG (0x006e1ac8 = c.native.random).
  if (s.economy.originalRules) {
    const unsigned targetMr = targetMagicResistFor(c, profile, a.ai.slot);
    if (!game::pe32DisenchantStripsTarget(m::nextRandom(c.native.random), targetMr,
                                          effectiveStrength)) {
      return false;
    }
  }
  auto &maint = c.maintenance.at(slot);
  auto &exec = c.execution.at(slot);
  bool stripped = false;
  auto clearU = [&](unsigned &field) {
    if (field) {
      field = 0;
      stripped = true;
    }
  };
  clearU(exec.mitigation90);
  clearU(maint.timer94);
  if (a.ai.bloodLust) {
    a.ai.bloodLust = false;
    stripped = true;
  }
  clearU(maint.status778);
  clearU(maint.status77c);
  const bool hadStatus780 = (maint.status780 != 0u);
  clearU(maint.status780);
  if (maint.statusEffect == 50u) {
    maint.statusEffect.reset();
    stripped = true;
  }
  if (hadStatus780 && fx.maintenance.repairReference) {
    // Exact Chaos.exe 0x0048bbd0..0x0048bc28: clearing +0x780 (Lure) invokes
    // Creature::RepairReference (0x00508b00) on all active peer creatures so
    // lured followers drop +0x784 (block784) and +0x64c (ai.target).
    fx.maintenance.repairReference(slot);
  }
  clearU(maint.status78c);
  if (maint.damageEffect.has_value()) {
    maint.damageEffect.reset();
    stripped = true;
  }
  clearU(maint.status821);
  if (a.animationKind == 1u) {
    a.animationKind = 0u;
    stripped = true;
  }
  clearU(maint.status8c5);
  clearU(maint.status8d5);
  // Exact Chaos.exe 0x0048bae0..0x0048bc7d: Disenchant clears magical statuses
  // (+0x90/+0x8c/+0x94/+0x778/form/+0x77c/+0x110/+0x780/+0x9c/+0x798/+0x78c),
  // NOT mundane burning (+0x744 status744).
  if (!s.economy.originalRules)
    clearU(maint.status744);
  clearU(maint.status114);
  const bool hadOrnithopter = (maint.flight809 > 0u || a.animationKind == 3u);
  const bool hadLevitate = (maint.status819 > 0u);
  clearU(maint.flight110);
  clearU(maint.flight809);
  if (s.economy.originalRules && hadLevitate && fx.maintenance.expireLevitate) {
    // Exact Chaos.exe 0x0048bc4f..0x0048bc5f: Disenchant invokes Creature::EndLevitate
    // (0x00520e70), clearing +0x798/+0x723/+0x722/+0x104 and queueing behavior 16
    // (FALLING) if airborne (+0x108) or Reset if grounded.
    fx.maintenance.expireLevitate(a);
    stripped = true;
  } else {
    clearU(maint.status819);
  }
  clearU(maint.status81d);
  if (!s.economy.originalRules && maint.status8cd != 0) {
    maint.status8cd = 0;
    stripped = true;
  }
  if (a.mode == 1u && exec.absorptionTimer > 0u) {
    if (s.economy.originalRules) {
      // Exact Chaos.exe 0x0048bc2a..0x0048bc4f: Disenchant sets petrify timer
      // (+0x9c) to 1 so tickStunAction breaks the stone animation cleanly on
      // the following tick rather than snapping immediately to idle.
      exec.absorptionTimer = 1u;
    } else {
      exec.absorptionTimer = 0u;
      a.mode = 0u;
      if (a.ai.behavior == 8u) {
        a.ai.behavior = 1u;
        a.ai.action = 1u;
        exec.actionCallback = 1u;
        if (slot < c.bindings.size())
          c.bindings[slot] = m::CommandBehaviorBinding::idle;
      }
    }
    stripped = true;
  }
  clearActorArtifactEffects(c, slot);
  if (a.specialVision && (s.economy.originalRules || a.ai.type != 13)) {
    a.specialVision = 0;
    stripped = true;
  }
  if (a.protection8c9) {
    a.protection8c9 = 0;
    stripped = true;
  }
  if (a.block723) {
    a.block723 = 0;
    stripped = true;
  }
  if (a.block71c) {
    a.block71c = 0;
    stripped = true;
  }
  const unsigned baseCombat =
      m::isWizardKind(a.ai.kind) ? profile.wizardBaseCombatRating(slot) : 0u;
  if (exec.valueScale8ed != baseCombat) {
    exec.valueScale8ed = baseCombat;
    stripped = true;
  }
  if (!a.ai.ranged && a.rangedDistance) {
    a.rangedDistance = 0;
    stripped = true;
  }
  const bool isNaturalFlyer =
      !m::isWizardKind(a.ai.kind) &&
      a.ai.type < profile.native.types.size() &&
      profile.native.types[a.ai.type].scalar.type_3c != 0;
  if (a.flag104 && !isNaturalFlyer) {
    a.flag104 = 0;
    stripped = true;
  }
  if (a.animationKind == 3u && !isNaturalFlyer) {
    a.animationKind = 0u;
    stripped = true;
  }
  if (hadOrnithopter)
    clearActiveTargetedSpellEffects(c, slot, 84u);
  // Banish Illusions (creatures with finite lifespan or Chaos.exe +0x7c illusion flag).
  if ((maint.lifespan > 0 || a.block7c != 0u) && !m::isWizardKind(a.ai.kind)) {
    maint.lifespan = 0;
    fx.maintenance.health(a, -int(a.ai.health), int(owner), true);
    stripped = true;
  }
  if (stripped)
    exec.dirtyValue = 1;
  return stripped;
}

namespace {
void applyDisenchantImpl(cs::Continuation &c, const Profile &profile,
                         const cs::NativeConsequences &fx,
                         cs::NativeWizardState &s, unsigned owner, m::Cell center,
                         unsigned radius, unsigned currentEffectSlot,
                         std::optional<unsigned> waveRing,
                         std::vector<unsigned> *visitedActors,
                         m::Cell origin,
                         int blastInitialPower = 0) {
  const auto &disMeta = spellMetaFor(s, 43u);
  const unsigned disStrength =
      disMeta.strength > 0 ? unsigned(disMeta.strength) : game::kPe32DefaultDisenchantStrength;
  const unsigned effectiveRadius =
      s.economy.originalRules ? std::max(radius, 10u) : radius;
  // Exact Chaos.exe 0x0048b8c6 -> 0x004a07e0 -> 0x004a0370..0x004a0458:
  // BlastWave propagates 19x19x19 cell power (250, falloff 25), stores cell power
  // into ET 44/45 +0x60 (read by 0x0048ba66 as MR strip strength), and schedules
  // ET 44 -> ET 45 delay = (distance_metric(|dx|,|dy|,|dz|>>1) >> 1) + 1 ticks.
  (void)origin;
  const m::Cell waveCenter = center;
  std::optional<game::Pe32BlastWaveGrid> disBlastWave;
  if (s.economy.originalRules && waveRing.has_value()) {
    const int initPower = std::max(
        1, blastInitialPower > 0 ? blastInitialPower
                                 : (disMeta.damage > 0 ? disMeta.damage : 250));
    // Exact Chaos.exe 0x0048bcce (`push 0x1`): Disenchant calls BlastWave with
    // ignoreResistance = true so destructible terrain (trees/bushes) fully occludes it.
    disBlastWave = propagateNativeBlastWave(c, profile, waveCenter, initPower, 25, true);
    // Exact Chaos.exe 0x004a03c7..0x004a049c: Disenchant (BlastWave mode 2) has no
    // immediate fallback when EffectManager::Alloc (1875-slot dynamic pool) returns
    // NULL; zero out positive cells beyond the admitted MSVC-order prefix.
    if (currentEffectSlot < s.effects.size()) {
      const unsigned encodedAvail =
          s.effects[currentEffectSlot].placement.parameters[kPe32BlastLeaseAvailParam];
      if (encodedAvail > 0u) {
        const unsigned maxAdmitted = encodedAvail - 1u;
        unsigned seen = 0u;
        for (const auto &off : game::pe32BlastOrderMsvcOffsets()) {
          const std::size_t idx = game::Pe32BlastWaveGrid::index(
              game::kPe32BlastGridCenter + off.x,
              game::kPe32BlastGridCenter + off.y,
              game::kPe32BlastGridCenter + off.z);
          if (disBlastWave->power[idx] <= 0)
            continue;
          if (seen >= maxAdmitted)
            disBlastWave->power[idx] = 0;
          ++seen;
        }
      }
    }
  }
  bool anyDispelled = false;
  struct OrderedDisenchantTarget {
    std::size_t bfsOrder;
    unsigned slot;
    unsigned effectiveStrength;
  };
  std::vector<OrderedDisenchantTarget> orderedTargets;
  orderedTargets.reserve(c.world.creatures.size());
  for (auto &a : c.world.creatures) {
    if (!living(a) || !withinRadius(a.ai.position, center, effectiveRadius, c.world.dimensions))
      continue;
    unsigned effectiveStrength = disStrength;
    std::size_t bfsOrder = a.ai.slot;
    if (waveRing.has_value()) {
      // Exact Chaos.exe 0x0048b9ce..0x0048b9e3 + 0x004a0370..0x004a0458:
      // BlastWave is a 19x19x19 grid (|dx|,|dy|,|dz| <= 9), ET 45 checks creature
      // (x, y, z + (height >> 1)), and ET 44 -> ET 45 delay is
      // (0x004eac10(|dx|, |dy|, |dz| >> 1) >> 1) + 1 ticks + 13-tick ET 45 anim.
      const int sdx = game::pe32TorusSignedDelta(
          a.ai.position.x, waveCenter.x, c.world.dimensions.x);
      const int sdy = game::pe32TorusSignedDelta(
          a.ai.position.y, waveCenter.y, c.world.dimensions.y);
      const int midZ = a.ai.position.z + (std::max(1, int(a.height)) >> 1);
      const int sdz = midZ - waveCenter.z;
      const int dx = std::abs(sdx);
      const int dy = std::abs(sdy);
      const int dz = std::abs(sdz);
      if (dx > 9 || dy > 9 || dz > 9)
        continue;
      if (disBlastWave.has_value()) {
        const int cellPower = disBlastWave->atOffset(sdx, sdy, sdz);
        if (cellPower <= 0)
          continue;
        effectiveStrength = unsigned(cellPower);
      }
      const int d3 = reconstruction::distance_metric(dx, dy, dz >> 1);
      const unsigned ringIdx = unsigned(d3 >> 1);
      // Exact Chaos.exe 0x004a0455: ET 45 cells execute in MSVC6 qsort BlastWave
      // allocation order (pe32BlastOrderMsvcOffsets), and the first freeSlotsBefore
      // positive cells recycle EffectManager slots < ET 6's slot, delaying their
      // ET 44 -> ET 45 arrival by +1 tick.
      const auto &offs = game::pe32BlastOrderMsvcOffsets();
      const unsigned freeSlotsBefore =
          (currentEffectSlot < s.effects.size())
              ? s.effects[currentEffectSlot].placement.parameters[54]
              : 0u;
      bfsOrder = offs.size();
      unsigned blastSlot = 0u;
      unsigned targetBlastSlot = 0u;
      for (std::size_t oi = 0u; oi < offs.size(); ++oi) {
        if (!disBlastWave.has_value() ||
            disBlastWave->atOffset(offs[oi].x, offs[oi].y, offs[oi].z) > 0) {
          ++blastSlot;
        }
        if (offs[oi].x == sdx && offs[oi].y == sdy && offs[oi].z == sdz) {
          bfsOrder = oi;
          targetBlastSlot = blastSlot;
          break;
        }
      }
      const unsigned slotDelay =
          (targetBlastSlot > 0u && targetBlastSlot <= freeSlotsBefore) ? 1u : 0u;
      if (ringIdx + slotDelay != *waveRing)
        continue;
      if (visitedActors &&
          std::find(visitedActors->begin(), visitedActors->end(), a.ai.slot) !=
              visitedActors->end()) {
        continue;
      }
      if (visitedActors)
        visitedActors->push_back(a.ai.slot);
    }
    orderedTargets.push_back({bfsOrder, a.ai.slot, effectiveStrength});
  }
  if (waveRing.has_value() && orderedTargets.size() > 1u) {
    std::stable_sort(orderedTargets.begin(), orderedTargets.end(),
                     [](const auto &lhs, const auto &rhs) {
                       return lhs.bfsOrder < rhs.bfsOrder;
                     });
  }
  for (const auto &ot : orderedTargets) {
    if (applyDisenchantToSlot(c, profile, fx, s, owner, ot.slot,
                              ot.effectiveStrength)) {
      anyDispelled = true;
    }
  }
  // Cancel active persistent spell effects (totems, clouds, hazards, storms) in radius.
  // Exact Chaos.exe 0x0048b921..0x0048bc84: SPELL_43 Disenchant (ET 45 mode=2) only
  // dispels creature statuses and Illusions; it never cancels Fire (ET 14), Gooey Blob
  // (ET 25/26), or other persistent spell effects under originalRules.
  if (!s.economy.originalRules && (!waveRing.has_value() || *waveRing == 0u)) {
    for (unsigned i = 0; i < s.effects.size(); ++i) {
      if (i == currentEffectSlot)
        continue;
      auto &other = s.effects[i];
      if (!other.active || !other.extended)
        continue;
      const auto k = other.extended->kind;
      if ((k == cs::NativeExtendedEffectKind::persistentZone ||
           k == cs::NativeExtendedEffectKind::totem ||
           k == cs::NativeExtendedEffectKind::bombardment) &&
          withinRadius(other.extended->aim, center, radius, c.world.dimensions)) {
        if (other.spell == 58u)
          clearFireHazardFlags(c, profile, other);
        other.active = false;
        other.extended.reset();
        anyDispelled = true;
      }
    }
  }
  if (anyDispelled)
    increment(s.dispels);
}
} // namespace

void applyDisenchant(cs::Continuation &c, const Profile &profile,
                     const cs::NativeConsequences &fx,
                     cs::NativeWizardState &s, unsigned owner, m::Cell center,
                     unsigned radius, unsigned currentEffectSlot) {
  applyDisenchantImpl(c, profile, fx, s, owner, center, radius, currentEffectSlot,
                      std::nullopt, nullptr, {});
}

std::vector<m::Cell> applyBuryTerrainEdit(cs::Continuation &c,
                                          const Profile &profile,
                                          const cs::NativeConsequences &fx,
                                          unsigned source, unsigned owner,
                                          m::Cell aim, unsigned radius,
                                          int damage) {
  const auto dims = c.world.dimensions;
  std::vector<cs::NativeTerrainEdit> edits;
  std::vector<m::Cell> editedCells;

  auto hasLivingActorAt = [&](int x, int y, int z) -> bool {
    for (const auto &actor : c.world.creatures) {
      if (!actor.ai.active || actor.ai.health <= 0)
        continue;
      const int w = std::max(1, int(actor.width));
      const int h = std::max(1, int(actor.height));
      if (x >= actor.ai.position.x && x < actor.ai.position.x + w &&
          y >= actor.ai.position.y && y < actor.ai.position.y + w &&
          z >= actor.ai.position.z && z < actor.ai.position.z + h) {
        return true;
      }
    }
    return false;
  };

  auto isFullSolid = [&](std::uint16_t k) -> bool {
    return k != 0 && k < profile.native.terrain.size() &&
           profile.native.terrain[k].classification_94 == 16;
  };
  std::uint16_t fallbackSolidKind = 0;
  bool searchedFallback = false;
  auto getFallbackSolidKind = [&]() -> std::uint16_t {
    if (searchedFallback)
      return fallbackSolidKind;
    searchedFallback = true;
    const int maxZ = std::clamp(aim.z + 1, 0, std::max(0, dims.z - 1));
    int bestDist = std::numeric_limits<int>::max();
    for (int z = 0; z <= maxZ; ++z) {
      for (int y = 0; y < dims.y; ++y) {
        for (int x = 0; x < dims.x; ++x) {
          const std::size_t idx =
              (std::size_t(z) * unsigned(dims.y) + unsigned(y)) * unsigned(dims.x) +
              unsigned(x);
          const auto &cell = c.native.cells[idx];
          if (isFullSolid(cell.kind) && !(cell.flags & 0x4000u) &&
              !(cell.links & 0x80u)) {
            const int d = std::abs(x - aim.x) + std::abs(y - aim.y) +
                          std::abs(z - aim.z) * 4;
            if (d < bestDist) {
              bestDist = d;
              fallbackSolidKind = cell.kind;
            }
          }
        }
      }
    }
    if (fallbackSolidKind != 0)
      return fallbackSolidKind;
    for (const auto &cell : c.native.cells) {
      if (isFullSolid(cell.kind) && !(cell.flags & 0x4000u) &&
          !(cell.links & 0x80u)) {
        fallbackSolidKind = cell.kind;
        return fallbackSolidKind;
      }
    }
    for (std::size_t k = 1; k < profile.native.terrain.size(); ++k) {
      if (profile.native.terrain[k].classification_94 == 16) {
        fallbackSolidKind = std::uint16_t(k);
        return fallbackSolidKind;
      }
    }
    return 0;
  };

  const bool originalRules =
      c.native.wizards && c.native.wizards->economy.originalRules;
  // Exact Chaos.exe 0x0048d198..0x0048d49e -> 0x0049f5c0(mode=2) -> 0x004a048c..0x004a049c:
  // Bury (SPELL_38) spawns BlastWave mode=2 (ET=44) which checks creatures via
  // Creature::Bury (0x00515f30) and never raises 3x3 solid terrain blocks.
  // Keep the synthetic 3x3 raised-earth mound only in non-originalRules mode.
  if (!originalRules) {
    const bool sealedBorder = !profile.navigationSeal.empty();
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        int nx = aim.x + dx;
        int ny = aim.y + dy;
        if (sealedBorder) {
          if (nx < 1 || nx >= dims.x - 1 || ny < 1 || ny >= dims.y - 1)
            continue;
        } else {
          nx = wrapCoord(nx, dims.x);
          ny = wrapCoord(ny, dims.y);
        }
        const int scanTop = std::clamp(aim.z, 0, std::max(0, dims.z - 2));
        int surfaceZ = -1;
        std::uint16_t surfaceKind = 0;
        int surfaceH = 0;
        for (int z = scanTop; z >= 0; --z) {
          const std::size_t gIdx =
              (std::size_t(z) * unsigned(dims.y) + unsigned(ny)) * unsigned(dims.x) +
              unsigned(nx);
          if (gIdx >= c.native.cells.size())
            continue;
          const std::uint16_t k = c.native.cells[gIdx].kind;
          if (k != 0 && k < profile.native.terrain.size() &&
              profile.native.terrain[k].classification_94 > 0) {
            surfaceZ = z;
            surfaceKind = k;
            surfaceH = profile.native.terrain[k].classification_94;
            break;
          }
        }
        if (surfaceZ < 0)
          continue;
        const int raiseZ = (surfaceH >= 16) ? (surfaceZ + 1) : surfaceZ;
        if (raiseZ < 0 || raiseZ >= dims.z - 1)
          continue;
        const std::size_t rIdx =
            (std::size_t(raiseZ) * unsigned(dims.y) + unsigned(ny)) * unsigned(dims.x) +
            unsigned(nx);
        if (rIdx >= c.native.cells.size())
          continue;
        const std::uint16_t rk = c.native.cells[rIdx].kind;
        const bool alreadySolid =
            rk != 0 && rk < profile.native.terrain.size() &&
            profile.native.terrain[rk].classification_94 >= 16;
        const std::uint16_t blockKind =
            (surfaceH >= 16) ? surfaceKind : getFallbackSolidKind();
        if (blockKind != 0 && !alreadySolid &&
            c.native.cells[rIdx].occupant == 0xffff &&
            !hasLivingActorAt(nx, ny, raiseZ)) {
          edits.push_back({{nx, ny, raiseZ}, blockKind, 0x4000u, 0u});
          editedCells.push_back({nx, ny, raiseZ});
          const std::uint16_t topperKind =
              (rk != 0 && rk < profile.native.terrain.size() &&
               profile.native.terrain[rk].classification_94 < 16)
                  ? rk
                  : std::uint16_t(0);
          if (topperKind != 0 && raiseZ + 1 < dims.z - 1) {
            const int capZ = raiseZ + 1;
            const std::size_t capIdx =
                (std::size_t(capZ) * unsigned(dims.y) + unsigned(ny)) *
                    unsigned(dims.x) +
                unsigned(nx);
            if (capIdx < c.native.cells.size() &&
                c.native.cells[capIdx].kind == 0 &&
                c.native.cells[capIdx].occupant == 0xffff &&
                !hasLivingActorAt(nx, ny, capZ)) {
              edits.push_back({{nx, ny, capZ}, topperKind, 0x4000u, 0u});
            }
          }
          continue;
        }
      }
    }

    if (edits.empty()) {
      for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
          int nx = aim.x + dx;
          int ny = aim.y + dy;
          if (sealedBorder) {
            if (nx < 1 || nx >= dims.x - 1 || ny < 1 || ny >= dims.y - 1)
              continue;
          } else {
            nx = wrapCoord(nx, dims.x);
            ny = wrapCoord(ny, dims.y);
          }
          const int nz = std::clamp(aim.z, 1, std::max(1, dims.z - 2));
          const std::size_t idx =
              (std::size_t(nz) * unsigned(dims.y) + unsigned(ny)) * unsigned(dims.x) +
              unsigned(nx);
          if (idx >= c.native.cells.size())
            continue;
          const auto occupant = c.native.cells[idx].occupant;
          if (occupant != 0xffff &&
              m::isWizardKind(c.world.creatures.at(occupant - 1).ai.kind))
            continue;
          edits.push_back({{nx, ny, nz}, c.native.cells[idx].kind, 0x4000u, 0x4000u});
          editedCells.push_back({nx, ny, nz});
        }
      }
    }

    if (!edits.empty()) {
      cs::editNativeTerrain(c, profile.native, edits);
      increment(c.native.wizards->terrainEdits);
    }
  }
  // Exact PE32 Bury creature hit (0x0048d35c..0x0048d3ea + 0x00515f30 Creature::Bury):
  // SPELL_38.Damage (35) is strictly the terrain fissure parameter; creature resist
  // uses SPELL_38.SpellStrength (0) and Creature::Bury deals zero HP damage, instead
  // setting sink countdown (+0x750 = 0, +0xcff = (TileHeight + 3) * 10).
  (void)fx;
  (void)source;
  (void)damage;
  auto &ws = *c.native.wizards;
  if (ws.economy.originalRules) {
    // Exact Chaos.exe 0x0048d461 -> ET 44/45 -> 0x0048d313..0x0048d412:
    // delayed BlastWave arrival nodes (ws.holyWaterNodes) perform the per-cell
    // Undead/Summoned MR check and Creature::Bury using live cell blast power.
    return editedCells;
  }
  const auto &buryMeta = spellMetaFor(ws, 38u);
  const int buryStrength = buryMeta.strength;
  for (auto &a : c.world.creatures) {
    if (!living(a) || m::isWizardKind(a.ai.kind) ||
        isAllied(c, int(owner), a.ai.owner) ||
        !withinRadius(a.ai.position, aim, radius, c.world.dimensions) ||
        isTargetMagicImmune(c, a.ai.slot))
      continue;
    const auto buryRes = game::pe32EvaluateBuryTarget(
        m::nextRandom(ws.random), buryStrength, int(a.ai.type),
        targetMagicResist(c, profile, a), buryMeta.checkMR);
    if (buryRes.buried) {
      auto &maint = c.maintenance.at(a.ai.slot);
      maint.marker750 = 0u;
      maint.lifespan = int(a.height + 3u) * 10;
      a.block723 = 1u;
      increment(ws.impacts);
    }
  }
  return editedCells;
}

void executeChainLightning(cs::Continuation &c, const Profile &profile,
                           const cs::NativeConsequences &fx,
                           cs::NativeWizardState &s,
                           cs::NativeExtendedEffect &ex) {
  // Exact Chaos.exe 0x0048dd6f -> 0x0048f120 (Effect::ArcChainLightning):
  //   - G01 (0x0048f17f): record current victim; stop at 20 hops.
  //   - G02 (0x0048f1c5): filter candidates via Creature::CanSeeCreature (0x00515270:
  //     victim sight range << 5 + 0x004e14a0 3D quarter-sub LOS with mist, ignoreMist for Spying Eye).
  //   - G03 (0x0048f1df): skip ONLY current victim slot (allows bouncing back onto caster).
  //   - G04 (0x0048f2f0): 3D toroidal Euclidean distance trunc(hypot(hypot(dx, dy), |dz|)) < 100.
  //   - G05 (0x0048f318): buffer at most 20 visible living candidates in pool slot order.
  //   - G06 (0x0048f3a3): select nearest unvisited buffered candidate with dist < 100.
  //   - G07 (0x0048f3e0): subtract SPELL[87].DamageDecay (10) and stop when nextDamage <= 2.
  const unsigned current = ex.target;
  if (current >= c.world.creatures.size()) {
    ex.hopsRemaining = 0u;
    ex.resolved = true;
    return;
  }
  auto &victim = c.world.creatures.at(current);
  if (!living(victim)) {
    // Exact Chaos.exe 0x0048dd6f -> 0x00514860 -> 0x00513e40: Chain Lightning
    // does not guard on victim->health/active before TakeDamage, so hitting a
    // banished/dead slot that still retains mode == 1 (petrified) or mode == 2
    // (frozen) triggers Creature::Shatter (SFX 0x400 / 1024) before stopping.
    if (s.economy.originalRules && (victim.mode == 1u || victim.mode == 2u) &&
        !isTargetMagicImmune(c, victim.ai.slot)) {
      const unsigned retaliateSource =
          !ex.visitedActors.empty() ? ex.visitedActors.front() : ex.source;
      fx.damage(victim, std::max(1, ex.damage), int(ex.owner), retaliateSource);
    }
    ex.hopsRemaining = 0u;
    ex.resolved = true;
    return;
  }
  // Exact Chaos.exe 0x0048ddb8 / 0x0048f159: Effect+0x64 (visited[0]) is seeded
  // with casterId (ex.source) at cast init so Chain Lightning never bounces back
  // onto its original caster.
  if (ex.visitedActors.empty() && ex.source < c.world.creatures.size() &&
      ex.source != current) {
    ex.visitedActors.push_back(ex.source);
  }
  ex.visitedActors.push_back(current);
  ex.trailCells.push_back(victim.ai.position);
  // Exact Chaos.exe 0x0048ddae / 0x0048f3cd..0x0048f3ec: Chain Lightning hops
  // overwrite Effect.source with the previous victim for LOS chaining, but
  // TakeDamage (0x00514860) never applies the previous victim's Lord/King rank
  // booster to the original wizard's Chain Lightning damage.
  const unsigned retaliateSource =
      !ex.visitedActors.empty() ? ex.visitedActors.front() : ex.source;
  if (!isTargetMagicImmune(c, victim.ai.slot)) {
    fx.damage(victim, std::max(1, ex.damage), int(ex.owner), retaliateSource);
    increment(s.impacts);
    ++ex.appliedCount;
  }
  notifySpellAttackRetaliation(c, victim, retaliateSource);

  if (ex.hopsRemaining <= 1u || ex.visitedActors.size() >= 20u) {
    ex.hopsRemaining = 0u;
    ex.resolved = true;
    return;
  }

  const auto dims = c.world.dimensions;
  const m::Cell fromPos = victim.ai.position;
  int viewRange = 8;
  if (const auto spIt = profile.dynamicSpecies.find(victim.ai.type);
      spIt != profile.dynamicSpecies.end() && spIt->second.sight.range > 0) {
    viewRange = spIt->second.sight.range;
  }
  const std::int32_t maxSubRange = static_cast<std::int32_t>(std::max(1, viewRange)) << 5;
  const bool ignoreMist = (victim.ai.type == game::kPe32SpeciesSpyingEye);
  // Exact Chaos.exe 0x00515270 (Creature::CanSeeCreature):
  // start at victim.finePosition + (aimXY, aimXY, aimZ) + muzzleOffsets[dir],
  // end at cand.finePosition + (aimXY, aimXY, aimZ).
  const unsigned vDir = victim.ai.slot < c.actions.motion.size()
                            ? (c.actions.motion[victim.ai.slot].direction & 7u)
                            : 0u;
  const m::Cell vMuzzle =
      victim.ai.type < profile.native.types.size()
          ? profile.native.types[victim.ai.type].muzzleOffsets.at(vDir)
          : m::Cell{0, 0, 0};
  const game::Pe32IntVec3 losStart{
      victim.finePosition.x + victim.aimXY + vMuzzle.x,
      victim.finePosition.y + victim.aimXY + vMuzzle.y,
      victim.finePosition.z + victim.aimZ + vMuzzle.z};

  struct ChainCandidate {
    unsigned slot = UINT32_MAX;
    int dist = 999;
  };
  std::array<ChainCandidate, 20u> buffered{};
  std::size_t bufferedCount = 0u;
  for (const auto &cand : c.world.creatures) {
    if (!living(cand) || cand.ai.slot == victim.ai.slot)
      continue;
    const int dx = game::pe32TorusSignedDelta(cand.ai.position.x, fromPos.x, dims.x);
    const int dy = game::pe32TorusSignedDelta(cand.ai.position.y, fromPos.y, dims.y);
    if (std::abs(dx) > viewRange || std::abs(dy) > viewRange)
      continue;
    const game::Pe32IntVec3 losEnd{
        cand.finePosition.x + cand.aimXY,
        cand.finePosition.y + cand.aimXY,
        cand.finePosition.z + cand.aimZ};
    if (!hasQuarterSubLos3D(c, profile, s, losStart, losEnd, maxSubRange, ignoreMist))
      continue;
    const int dz = std::abs(cand.ai.position.z - fromPos.z);
    const int dist3d = static_cast<int>(
        std::hypot(std::hypot(static_cast<double>(dx), static_cast<double>(dy)),
                   static_cast<double>(dz)));
    buffered[bufferedCount++] = {cand.ai.slot, dist3d};
    if (bufferedCount >= 20u)
      break; // Exact G05 (0x0048f318): 20-candidate stack buffer cap.
  }

  unsigned nextTarget = UINT32_MAX;
  int bestDist = 100; // Exact G04 (0x0048f16a): init 0x64 (100).
  for (std::size_t i = 0u; i < bufferedCount; ++i) {
    if (std::find(ex.visitedActors.begin(), ex.visitedActors.end(),
                  buffered[i].slot) != ex.visitedActors.end()) {
      continue;
    }
    if (buffered[i].dist < bestDist) {
      bestDist = buffered[i].dist;
      nextTarget = buffered[i].slot;
    }
  }
  if (nextTarget == UINT32_MAX) {
    ex.hopsRemaining = 0u;
    ex.resolved = true;
    return;
  }

  const int decay = std::max(1, ex.strength > 0 ? ex.strength : 10);
  const int nextDamage = ex.damage - decay;
  if (nextDamage <= 2) {
    ex.hopsRemaining = 0u;
    ex.resolved = true;
    return;
  }
  ex.damage = nextDamage;
  ex.target = nextTarget;
  // Exact Chaos.exe 0x00495ea6 + 0x0052280e: Chain Lightning hop spawns ET 48
  // playing 903 (Thunder) at hop origin and 743 (Shocker) on the next target.
  recordSimulationCue(
      c, {0u, c.native.tick, SimulationCueKind::effectCue, 903u,
          current, 87u, victim.ai.position});
  triggerPe32ElectricShock(c, profile, nextTarget, 87u);
  if (s.economy.originalRules) {
    // Exact Chaos.exe 0x0048f3ec -> 0x00493f20 (0x004940ce):
    // Bounced ET 48 sets source (+0x44) to the previous struck creature and
    // initializes owner (+0x212) from that creature's owner, so enemy-to-enemy
    // bounces do not credit death mana to the original wizard caster.
    ex.source = current;
    ex.owner = unsigned(std::max(0, victim.ai.owner));
  }
  --ex.hopsRemaining;
  // Exact Chaos.exe 0x0048ddd0 -> 0x0048f120 (before 0x004943f0 frees the old slot):
  // When ET=48 starts in slot 0 (ticks > 12 after t=1 EVT spawn effects expire),
  // odd hops allocate a higher Effect slot Y > X which EffectManager::Update visits
  // once more on the same tick (5 wall-clock ticks to impact), whereas even hops
  // reuse freed lower slot X < Y (6 wall-clock ticks to impact). When cast during
  // early ticks <= 12 while EVT spawn effects occupy slots 0..3, ET=48 starts at
  // slot >= 4 so hop 1 reuses a lower freed slot < curSlot (6 wall-clock ticks).
  const std::size_t hitCount = ex.trailCells.size();
  const bool earlySpawnSlotReuse = (c.native.tick <= 12u && hitCount == 1u);
  ex.pulseInterval = (!earlySpawnSlotReuse && (hitCount & 1u)) ? 5u : 6u;
  ex.pulseCounter = 0u;
  ex.remainingTicks = 12u;
}

void applyPe32LightningGooeyCounterAtSpawn(cs::Continuation &c, const Profile &profile,
                                           cs::NativeWizardState &s, m::Cell to) {
  const auto dims = c.world.dimensions;
  if (to.x < 0 || to.x >= dims.x || to.y < 0 || to.y >= dims.y ||
      to.z < 0 || to.z >= dims.z)
    return;
  // Exact Chaos.exe 0x00495459 (InitEffect ET 21, targetId == -1) -> 0x00493e20:
  // Ground-targeted Lightning counters active Gooey Blob (EffectType 0x1a) at spawn
  // on the struck cell (or z+1 above a full solid block class94 == 0x10), subtracting
  // SPELL[72].Damage (90) from remaining lifetime (+0x1d2) and switching its animation
  // to [ANI_7] (EFFECTS0.ani seq 8, 4 passes x 2 frames = 8 ticks -> event 2 -> 0x00497d32).
  const std::size_t idx =
      (std::size_t(to.z) * unsigned(dims.y) + unsigned(to.y)) * unsigned(dims.x) +
      unsigned(to.x);
  std::uint16_t originTileId = 0u;
  std::int32_t originClass94 = 0;
  if (idx < c.native.cells.size()) {
    originTileId = c.native.cells[idx].kind;
    if (originTileId < profile.native.terrain.size())
      originClass94 = profile.native.terrain[originTileId].classification_94;
  }
  const auto &lMeta = spellMetaFor(s, 72u);
  const std::int32_t counterDmg =
      lMeta.damage > 0 ? lMeta.damage : game::kPe32LightningGooeyCounterDamage;
  auto cellHead = [&](game::Pe32TileCoord3 cell) -> std::uint16_t {
    for (std::size_t i = 0; i < s.effects.size(); ++i) {
      const auto &other = s.effects[i];
      if (!other.active || !other.extended ||
          other.extended->kind != cs::NativeExtendedEffectKind::persistentZone ||
          pe32SpellDescriptor(other.spell).kind != Pe32SpellHandlerKind::gooeyBlob ||
          other.extended->appliedCount == 0u ||
          other.extended->hopsRemaining == 27u) {
        continue;
      }
      bool onCell = (other.extended->aim.x == cell.x &&
                     other.extended->aim.y == cell.y &&
                     other.extended->aim.z == cell.z);
      for (const auto &tc : other.extended->trailCells) {
        if (tc.x == cell.x && tc.y == cell.y && tc.z == cell.z) {
          onCell = true;
          break;
        }
      }
      if (onCell)
        return static_cast<std::uint16_t>(i + 1u);
    }
    return game::kPe32MapCellEffectListEmpty;
  };
  auto lookupNode = [&](std::uint16_t effId) -> std::optional<game::Pe32CellEffectNode> {
    if (effId == 0u || effId == game::kPe32MapCellEffectListEmpty)
      return std::nullopt;
    const std::size_t slot = static_cast<std::size_t>(effId - 1u);
    if (slot >= s.effects.size() || !s.effects[slot].active || !s.effects[slot].extended)
      return std::nullopt;
    game::Pe32CellEffectNode node;
    node.effectType = game::kPe32EffectTypeGooeyBlobActive;
    node.remainingLifetime = static_cast<std::int32_t>(s.effects[slot].extended->remainingTicks);
    node.nextEffectId = game::kPe32MapCellEffectListEmpty;
    return node;
  };
  const auto counter = game::pe32EvaluateSpellCounterEffect1A(
      {to.x, to.y, to.z}, {dims.x, dims.y, dims.z}, originTileId, originClass94,
      cellHead, lookupNode, counterDmg);
  if (counter.hit && counter.matchedEffectId > 0u) {
    const std::size_t slot = static_cast<std::size_t>(counter.matchedEffectId - 1u);
    if (slot < s.effects.size() && s.effects[slot].active && s.effects[slot].extended) {
      auto &blob = s.effects[slot];
      if (counter.newRemainingLifetime <= 0) {
        if (s.economy.originalRules) {
          blob.extended->hopsRemaining = 27u;
          blob.extended->remainingTicks = 12u;
        } else {
          for (const auto &tc : blob.extended->trailCells)
            unlinkGooeyActionObject(c, profile, tc);
          blob.active = false;
          blob.extended.reset();
          increment(s.expirations);
        }
      } else {
        blob.extended->remainingTicks = static_cast<unsigned>(counter.newRemainingLifetime);
        if (s.economy.originalRules && counter.resetAnimation)
          blob.placement.parameters[3] = 8u;
      }
      increment(s.impacts);
    }
  }
}

void executeDirectLightning(cs::Continuation &c, const Profile &profile,
                            const cs::NativeConsequences &fx,
                            cs::NativeWizardState &s,
                            cs::NativeExtendedEffect &ex) {
  const auto dims = c.world.dimensions;
  const m::Cell from = ex.origin;
  const m::Cell to = ex.target < c.world.creatures.size()
                         ? c.world.creatures.at(ex.target).ai.position
                         : ex.aim;
  const int dx = game::pe32TorusSignedDelta(to.x, from.x, dims.x);
  const int dy = game::pe32TorusSignedDelta(to.y, from.y, dims.y);
  const int dz = to.z - from.z;
  const int steps = std::max({1, std::abs(dx), std::abs(dy)});
  const unsigned cap = std::min(unsigned(steps), 32u);
  for (unsigned k = 0; k <= cap && ex.trailCells.size() < 64; ++k) {
    const int x = wrapCoord(from.x + (dx * int(k)) / int(std::max(1u, cap)), dims.x);
    const int y = wrapCoord(from.y + (dy * int(k)) / int(std::max(1u, cap)), dims.y);
    const int z = from.z + (dz * int(k)) / int(std::max(1u, cap));
    ex.trailCells.push_back({x, y, z});
  }
  if (ex.target < c.world.creatures.size()) {
    auto &victim = c.world.creatures.at(ex.target);
    if (living(victim)) {
      if (!isTargetMagicImmune(c, victim.ai.slot)) {
        fx.damage(victim, std::max(1, ex.damage), int(ex.owner), ex.source);
        increment(s.impacts);
        ++ex.appliedCount;
      }
      // Chaos.exe 0x0048dcd9..0x0048dcf1 -> 0x00493790: notify target of spell attacker.
      const unsigned retaliateSource =
      !ex.visitedActors.empty() ? ex.visitedActors.front() : ex.source;
  notifySpellAttackRetaliation(c, victim, retaliateSource);
    }
  } else {
    if (to.x >= 0 && to.x < dims.x && to.y >= 0 && to.y < dims.y &&
        to.z >= 0 && to.z < dims.z) {
      const std::size_t idx =
          (std::size_t(to.z) * unsigned(dims.y) + unsigned(to.y)) * unsigned(dims.x) +
          unsigned(to.x);
      std::uint16_t originTileId = 0u;
      if (idx < c.native.cells.size())
        originTileId = c.native.cells[idx].kind;
      if (!s.economy.originalRules)
        applyPe32LightningGooeyCounterAtSpawn(c, profile, s, to);
      // Exact Chaos.exe 0x0048dc8c -> 0x0048dcf3 -> 0x0048ecf0: when targetId == -1
      // (ground-targeted Lightning or Storm Lightning bolt whose TraceSkyDropImpact
      // 0x0048a270 missed all creature hitboxes), 0x0048dc89 shatters struck totem
      // pillars [0x14d..0x16e] via Totem::Destroy (0x00490354 / 0x0049064b, sound 1026).
      if (originTileId >= 0x14du && originTileId <= 0x16eu) {
        bool shatteredTotem = false;
        int topClearedZ = to.z;
        bool destroyedTotem = false;
        for (auto &ef : s.effects) {
          if (!ef.active || !ef.extended)
            continue;
          const bool isTotemSpell =
              ef.extended->kind == cs::NativeExtendedEffectKind::totem ||
              ef.spell == 65u || ef.spell == 69u || ef.spell == 70u ||
              ef.spell == 91u || ef.spell == 92u;
          if (!isTotemSpell)
            continue;
          if (ef.extended->aim.x == to.x && ef.extended->aim.y == to.y) {
            const auto spec = game::pe32TotemPillarSpec(ef.spell);
            const int height = spec.valid ? spec.pillarHeight : 8;
            // Exact Chaos.exe 0x00490354..0x00490543 (Totem::Destroy):
            // iterate downward from top slice (baseZ + height - 1) down to baseZ + 1;
            // if a cell's kind is outside [baseTileId, baseTileId + height) (e.g.
            // overwritten by Tangle Vine 0x89), 0x00490374 jumps past ebx -= layerStride,
            // halting downward clearing at that non-totem tile.
            for (int dz = height - 1; dz >= 1; --dz) {
              const int z = ef.extended->aim.z + dz;
              if (z < 0 || z >= dims.z)
                continue;
              const std::size_t cIdx =
                  (std::size_t(z) * std::size_t(dims.y) + std::size_t(ef.extended->aim.y)) *
                      std::size_t(dims.x) +
                  std::size_t(ef.extended->aim.x);
              if (cIdx < c.native.cells.size()) {
                auto &cell = c.native.cells[cIdx];
                if (!spec.valid ||
                    (cell.kind >= spec.baseTileId &&
                     cell.kind < static_cast<std::uint16_t>(spec.baseTileId + spec.pillarHeight))) {
                  clearTotemPillarCell(c, profile, cIdx);
                  topClearedZ = std::max(topClearedZ, z);
                } else {
                  break;
                }
              }
            }
            ef.active = false;
            ef.extended.reset();
            destroyedTotem = true;
            shatteredTotem = true;
            break;
          }
        }
        if (!destroyedTotem) {
          int totemBaseZ = -1;
          for (int z = 0; z < dims.z; ++z) {
            const std::size_t cIdx =
                (std::size_t(z) * std::size_t(dims.y) + std::size_t(to.y)) *
                    std::size_t(dims.x) +
                std::size_t(to.x);
            if (cIdx < c.native.cells.size() &&
                c.native.cells[cIdx].kind >= 0x14du &&
                c.native.cells[cIdx].kind <= 0x16eu) {
              if (totemBaseZ < 0)
                totemBaseZ = z;
              if (z > totemBaseZ) {
                shatteredTotem = true;
                clearTotemPillarCell(c, profile, cIdx);
                topClearedZ = std::max(topClearedZ, z);
              }
            }
          }
        }
        if (shatteredTotem) {
          recordSimulationCue(
              c, {0u, c.native.tick, SimulationCueKind::actionAudio,
                  1026u, ex.source, 0u, m::Cell{to.x, to.y, topClearedZ}});
        }
      }
    }
  }
  // Exact Chaos.exe 0x0048dd00..0x0048dd6a -> 0x0048eb5a: draw from world simulation
  // PRNG (0x006e1ac8 = c.native.random) in [1..100]; on non-water tiles, if roll >=
  // SPELL[72].SpellStrength (3), morph to SPELL_58 Fire and ignite.
  bool isWaterTile = false;
  if (to.x >= 0 && to.x < dims.x && to.y >= 0 && to.y < dims.y &&
      to.z >= 0 && to.z < dims.z) {
    const std::size_t idx =
        (std::size_t(to.z) * unsigned(dims.y) + unsigned(to.y)) *
            unsigned(dims.x) +
        unsigned(to.x);
    if (idx < c.native.cells.size())
      isWaterTile = (c.native.cells[idx].flags & 0x10u) != 0u;
  }
  // Exact Chaos.exe 0x0048dd00..0x0048dd5a -> 0x0048eb40(1, 100): draw from world
  // simulation PRNG in [1..100]; on non-water tiles, if roll >= SPELL[72].Duration
  // (0x6b13c9, +4 after Damage = 1), morph ET 21 into SPELL_58 Fire (ET 14).
  const unsigned roll = ((m::nextRandom(c.native.random) & 0x7fffffffu) % 100u) + 1u;
  const unsigned fireThreshold =
      (72u < s.spells.size() && s.spells[72u].duration > 0)
          ? unsigned(s.spells[72u].duration)
          : 1u;
  if (roll < fireThreshold)
    ex.hopsRemaining = 0u;
  if (!isWaterTile && roll >= fireThreshold) {
    unsigned igniteSlot = UINT32_MAX;
    if (s.economy.originalRules) {
      // Exact Chaos.exe 0x0048dd5a -> 0x00494ab0 -> 0x00495130 -> 0x0048a770:
      // ET 21 morphs into ET 14 Fire via ValidateAndDropFirePlacement first;
      // if placement fails (e.g. non-flammable stone/PoP burnTime==0, underwater,
      // or occluded), ET 14 destroys itself before 0x00495236 (Creature::SetOnFire).
      auto probePlace = [&](std::int32_t px, std::int32_t py, std::int32_t pz) {
        game::Pe32FirePlacementCellInfo info;
        if (px < 0 || px >= dims.x || py < 0 || py >= dims.y || pz < 0 || pz >= dims.z)
          return info;
        const std::size_t idx =
            (std::size_t(pz) * std::size_t(dims.y) + std::size_t(py)) * std::size_t(dims.x) +
            std::size_t(px);
        if (idx >= c.native.cells.size())
          return info;
        const auto &cell = c.native.cells[idx];
        info.tileId = cell.kind;
        info.cellFlags = cell.flags;
        info.burnTime = terrainBurnTimeC4(profile, cell.kind);
        if (cell.kind < profile.native.terrain.size())
          info.flagsB0 = profile.native.terrain[cell.kind].flags_b0;
        return info;
      };
      m::Cell dropOrigin = to;
      if (ex.target < c.world.creatures.size()) {
        const auto &tgt = c.world.creatures.at(ex.target);
        const int aimXY = tgt.aimXY > 0 ? tgt.aimXY : int(tgt.width) * 16;
        const int fx = wrapCoord(tgt.finePosition.x + aimXY, std::max(1, dims.x * 32));
        const int fy = wrapCoord(tgt.finePosition.y + aimXY, std::max(1, dims.y * 32));
        dropOrigin = {fx >> 5, fy >> 5, tgt.ai.position.z};
      }
      const auto place = game::pe32ValidateAndDropFirePlacement(
          {dropOrigin.x, dropOrigin.y, dropOrigin.z}, {dims.x, dims.y, dims.z},
          static_cast<std::int32_t>(profile.waterLevel), probePlace);
      if (place.valid) {
        const int checkZ = place.landedCell.z + 1;
        if (place.landedCell.x >= 0 && place.landedCell.x < dims.x &&
            place.landedCell.y >= 0 && place.landedCell.y < dims.y &&
            checkZ >= 0 && checkZ < dims.z) {
          const std::size_t occIdx =
              (std::size_t(checkZ) * unsigned(dims.y) + unsigned(place.landedCell.y)) *
                  unsigned(dims.x) +
              unsigned(place.landedCell.x);
          if (occIdx < c.native.cells.size()) {
            const std::uint16_t occ = c.native.cells[occIdx].occupant;
            if (occ != 0xffffu && unsigned(occ - 1u) < c.world.creatures.size())
              igniteSlot = unsigned(occ - 1u);
          }
        }
      }
    } else if (ex.target < c.world.creatures.size()) {
      igniteSlot = ex.target;
    }
    if (igniteSlot < c.world.creatures.size()) {
      auto &victim = c.world.creatures.at(igniteSlot);
      if (victim.ai.active &&
          (s.economy.originalRules || living(victim)) &&
          !isTargetMagicImmune(c, victim.ai.slot) &&
          victim.protection8c9 == 0u) {
        const unsigned burnTime =
            victim.ai.type < profile.native.types.size()
                ? profile.native.types[victim.ai.type].burnTime
                : 0u;
        if (burnTime > 0u) {
          auto &maint = c.maintenance.at(victim.ai.slot);
          maint.status744 = std::max(maint.status744, burnTime);
          maint.status748 =
              unsigned(std::max<std::int32_t>(1, profile.pe32StatusTick.spell58FireData1));
          maint.status74c = ex.owner;
        }
      }
    }
  }
  ex.resolved = true;
}


void executeBuryEffect(cs::Continuation &c, const Profile &profile,
                       const cs::NativeConsequences &fx, unsigned effectIdx) {
  const auto &ex = *c.native.wizards->effects[effectIdx].extended;
  const unsigned source = ex.source;
  const unsigned owner = ex.owner;
  const m::Cell aim = ex.aim;
  const unsigned radius = ex.radius;
  const int dmg = std::max(1, ex.damage);
  auto edited = applyBuryTerrainEdit(c, profile, fx, source, owner, aim, radius, dmg);
  // Re-acquire after editNativeTerrain move-assigned c.
  auto &eAfter = c.native.wizards->effects[effectIdx];
  if (eAfter.extended) {
    eAfter.extended->trailCells.insert(
        eAfter.extended->trailCells.end(), edited.begin(), edited.end());
    ++eAfter.extended->appliedCount;
    eAfter.extended->resolved = true;
  }
}

void executeDisenchantEffect(cs::Continuation &c, const Profile &profile,
                             const cs::NativeConsequences &fx, unsigned effectIdx) {
  auto &s = *c.native.wizards;
  auto &ex = *s.effects[effectIdx].extended;
  if (s.economy.originalRules) {
    const unsigned ring = ex.appliedCount;
    const unsigned maxRings = 11u;
    // Exact Chaos.exe 0x0048b921..0x0048ba9c: each ET 45 Disenchant cell
    // independently tests MapCell[cx,cy,cz].occupant when its ET 44 delay
    // expires with no cross-ring visited-actor deduplication, so a creature
    // that walks/levitates into a later-arriving ET 45 cell is tested again.
    applyDisenchantImpl(c, profile, fx, s, ex.owner, ex.aim, ex.radius, effectIdx,
                        ring, nullptr, ex.origin, ex.damage);
    ++ex.appliedCount;
    if (ex.appliedCount >= maxRings) {
      ex.resolved = true;
    } else if (ex.remainingTicks < 2u) {
      ex.remainingTicks = 2u;
    }
  } else {
    applyDisenchant(c, profile, fx, s, ex.owner, ex.aim, ex.radius, effectIdx);
    ++ex.appliedCount;
    ex.resolved = true;
  }
}

void executeRaiseDeadGraveyardCollapse(cs::Continuation &c, const Profile &profile,
                                       const cs::NativeConsequences &,
                                       unsigned effectIdx) {
  if (!c.native.wizards || effectIdx >= c.native.wizards->effects.size())
    return;
  auto &e = c.native.wizards->effects[effectIdx];
  if (!e.extended)
    return;
  const auto dims = c.world.dimensions;
  const m::Cell aim = e.extended->aim;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 || aim.x < 0 || aim.x >= dims.x ||
      aim.y < 0 || aim.y >= dims.y || aim.z < 0 || aim.z >= dims.z) {
    e.extended->resolved = true;
    e.extended->remainingTicks = 1u;
    return;
  }

  const std::uint16_t replKind =
      game::kPe32GraveyardReplacementTileIndex < profile.native.terrain.size()
          ? terrainReplacementA4(profile, game::kPe32GraveyardReplacementTileIndex)
          : std::uint16_t(0u);
  auto cellIndex = [&](std::int32_t z) -> std::size_t {
    return (std::size_t(z) * std::size_t(dims.y) + std::size_t(aim.y)) *
               std::size_t(dims.x) +
           std::size_t(aim.x);
  };
  auto hasGraveFlag = [&](std::int32_t z) -> bool {
    if (z < 0 || z >= dims.z)
      return false;
    const std::size_t idx = cellIndex(z);
    if (idx >= c.native.cells.size())
      return false;
    const unsigned k = c.native.cells[idx].kind;
    return k < profile.native.terrain.size() &&
           (profile.native.terrain[k].flags_b0 & game::kPe32GraveyardTileFlag) != 0u;
  };
  auto readTileId = [&](std::int32_t z) -> std::uint16_t {
    if (z < 0 || z >= dims.z)
      return 0u;
    const std::size_t idx = cellIndex(z);
    return idx < c.native.cells.size() ? static_cast<std::uint16_t>(c.native.cells[idx].kind)
                                       : std::uint16_t(0u);
  };

  game::Pe32GraveyardCollapseStepState state{};
  state.firstStep = (e.extended->appliedCount == 0u);
  state.stepCounter = e.extended->hopsRemaining;
  state.baseZ = aim.z;
  const auto out = game::pe32StepGraveyardColumnCollapse(
      state, aim.z, dims.z, replKind, hasGraveFlag, readTileId);

  if (out.ranFirstStep) {
    e.extended->aim.z = state.baseZ;
    const std::size_t baseIdx = cellIndex(state.baseZ);
    // Exact Chaos.exe 0x004920f9 (G02): link EffectType 0x18 into cell(baseZ) unless
    // cell.flags & 0x4000 is set; clear cell.links bit 0x80 on link.
    if (out.shouldLinkBaseCell && baseIdx < c.native.cells.size()) {
      game::Pe32EffectMapCellLinkState cellLink{};
      cellLink.flagsA = c.native.cells[baseIdx].flags;
      cellLink.links8 = c.native.cells[baseIdx].links;
      cellLink.effectHead = game::kPe32MapCellEffectListEmpty;
      std::vector<game::Pe32EffectLinkNode> pool(c.native.wizards->effects.size());
      if (game::pe32LinkEffectToMapCell(
              cellLink, static_cast<std::uint16_t>(effectIdx), pool)) {
        c.native.cells[baseIdx].links = cellLink.links8;
      }
    }
    // Exact Chaos.exe 0x004921d0 -> 0x004eb040(0xff): single-cell blast damage on baseZ.
    if (out.shouldBlastBaseCell0xFF) {
      (void)applyNativeBlastTerrainDamage(
          c, profile, {aim.x, aim.y, state.baseZ}, 0xff, 0xff, false);
    }
  }

  if (out.editCount > 0u) {
    std::vector<cs::NativeTerrainEdit> edits;
    edits.reserve(out.editCount);
    for (std::uint32_t ei = 0u; ei < out.editCount; ++ei) {
      edits.push_back(
          {{aim.x, aim.y, out.edits[ei].z}, out.edits[ei].newTileId, 0u, 0u});
    }
    cs::editNativeTerrain(c, profile.native, edits);
    if (c.native.wizards)
      increment(c.native.wizards->terrainEdits);
  }

  // Re-acquire after potential editNativeTerrain mutation.
  if (!c.native.wizards || effectIdx >= c.native.wizards->effects.size())
    return;
  auto &eAfter = c.native.wizards->effects[effectIdx];
  if (!eAfter.extended)
    return;
  ++eAfter.extended->appliedCount;
  eAfter.extended->hopsRemaining = state.stepCounter;
  if (out.finished) {
    eAfter.extended->resolved = true;
    eAfter.extended->remainingTicks = 1u;
  } else {
    eAfter.extended->pulseCounter =
        game::kPe32GraveyardSinkStepInterval > 0u
            ? (game::kPe32GraveyardSinkStepInterval - 1u)
            : 0u;
    if (eAfter.extended->remainingTicks < game::kPe32GraveyardSinkStepInterval + 2u)
      eAfter.extended->remainingTicks = game::kPe32GraveyardSinkStepInterval + 2u;
  }
}

const std::array<TerrainEditFn, kHandlerKindCount> &terrainEditTable() {
  static const auto table = [] {
    std::array<TerrainEditFn, kHandlerKindCount> t{};
    t[kindIdx(Pe32SpellHandlerKind::bury)] = &executeBuryEffect;
    t[kindIdx(Pe32SpellHandlerKind::disenchant)] = &executeDisenchantEffect;
    t[kindIdx(Pe32SpellHandlerKind::raiseDead)] = &executeRaiseDeadGraveyardCollapse;
    return t;
  }();
  return table;
}

namespace {

bool triggerMeteorShower(cs::Continuation &c, cs::NativeWizardState &s,
                         const Pe32SpellDescriptor &desc,
                         cs::NativeExtendedEffect &) {
  const auto &mMeta = spellMetaFor(s, desc.spellId);
  return game::pe32ShouldSpawnMeteor(
      m::nextRandom(c.native.random), mMeta.strength > 0 ? mMeta.strength : desc.defaultStrength);
}

bool triggerStormLightning(cs::Continuation &c, cs::NativeWizardState &s,
                           const Pe32SpellDescriptor &desc,
                           cs::NativeExtendedEffect &ex) {
  if (s.economy.originalRules) {
    const unsigned stormStrength =
        ex.strength > 0 ? unsigned(ex.strength) : unsigned(desc.defaultStrength);
    return game::pe32StormLightningStrikesFromPrng(m::nextRandom(c.native.random), stormStrength);
  }
  if (ex.pulseCounter == 0) {
    ex.pulseCounter = ex.pulseInterval;
    return true;
  }
  --ex.pulseCounter;
  return false;
}

} // namespace

const std::array<BombardmentTriggerFn, kHandlerKindCount> &
bombardmentTriggerTable() {
  static const auto table = [] {
    std::array<BombardmentTriggerFn, kHandlerKindCount> t{};
    t[kindIdx(Pe32SpellHandlerKind::meteorShower)] = &triggerMeteorShower;
    t[kindIdx(Pe32SpellHandlerKind::stormLightning)] = &triggerStormLightning;
    return t;
  }();
  return table;
}

namespace {

bool tickDirectLightningWithFireMorph(cs::Continuation &c, const Profile &profile,
                                      const cs::NativeConsequences &fx,
                                      cs::NativeWizardState &s,
                                      cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  if (ex.resolved)
    return false;
  ++ex.pulseCounter;
  if (ex.pulseCounter < std::max(1u, ex.pulseInterval))
    return false;
  const auto dims = c.world.dimensions;
  m::Cell strikeCell = ex.aim;
  if (ex.hopsRemaining == 0u &&
      ex.target < c.world.creatures.size() && living(c.world.creatures.at(ex.target))) {
    const auto &tgt = c.world.creatures.at(ex.target);
    // Exact Chaos.exe 0x0048dd5a -> 0x00495135: direct-cast ET 21 Lightning
    // (ex.hopsRemaining == 0) tracks the target's aim center (finePosition + aimXY),
    // whereas Storm Lightning child bolts (0x0048dfdd, hopsRemaining == 1) keep
    // their sky-drop column (strike.x, strike.y).
    const int aimXY = tgt.aimXY > 0 ? tgt.aimXY : int(tgt.width) * 16;
    const int fx = wrapCoord(tgt.finePosition.x + aimXY, std::max(1, dims.x * 32));
    const int fy = wrapCoord(tgt.finePosition.y + aimXY, std::max(1, dims.y * 32));
    strikeCell = {fx >> 5, fy >> 5, tgt.ai.position.z};
  }
  executeDirectLightning(c, profile, fx, s, ex);
  // Chaos.exe 0x0048dd39..0x0048dd6a: morph Lightning into SPELL_58 FIRE (effectType 14)
  // on non-water terrain so the ground flame and visual effect match Chaos.exe.
  bool onWater = false;
  if (strikeCell.x >= 0 && strikeCell.x < dims.x &&
      strikeCell.y >= 0 && strikeCell.y < dims.y &&
      strikeCell.z >= 0 && strikeCell.z < dims.z) {
    const std::size_t idx =
        (std::size_t(strikeCell.z) * unsigned(dims.y) + unsigned(strikeCell.y)) *
            unsigned(dims.x) +
        unsigned(strikeCell.x);
    if (idx < c.native.cells.size()) {
      // Exact Chaos.exe 0x0048dd2c..0x0048dd3b -> 0x004906e0(cell, 0x10):
      // Lightning -> Fire morph skips ONLY cells with cell.flags & 0x10 already set;
      // water & burnability filtering is handled by validateAndDropFireAnchor (0x48a770).
      onWater = (c.native.cells[idx].flags & 0x10u) != 0u;
    }
  }
  if (!onWater && (ex.target != UINT32_MAX || ex.hopsRemaining != 0u)) {
    e.spell = 58u;
    increment(e.generation);
    ex.kind = cs::NativeExtendedEffectKind::persistentZone;
    ex.aim = strikeCell;
    ex.radius = 1u;
    // Exact Chaos.exe 0x0048dd5a -> 0x00495135 (ReInit ET 14):
    // Use the multi-tile Fire cluster (hopsRemaining = 64u, appliedCount = 17u so
    // BlastWave phase is skipped) so spawned spread tiles each tick & draw 0x00497e93
    // per tile on exact Chaos.exe cadence.
    ex.damage = 0;
    ex.remainingTicks = 600u;
    ex.pulseInterval = 1u;
    ex.pulseCounter = 0u;
    ex.appliedCount = 17u;
    ex.hopsRemaining = 64u;
    ex.resolved = false;
    ex.trailCells.clear();
    ex.trailCells.push_back(strikeCell);
    e.placement = {};
    e.placement.type = 14u; // Exact ET 14 FIRE
    unsigned burnC4 = 1u;
    if (strikeCell.x >= 0 && strikeCell.x < dims.x &&
        strikeCell.y >= 0 && strikeCell.y < dims.y &&
        strikeCell.z >= 0 && strikeCell.z < dims.z) {
      const std::size_t sIdx =
          (std::size_t(strikeCell.z) * std::size_t(dims.y) + std::size_t(strikeCell.y)) *
              std::size_t(dims.x) +
          std::size_t(strikeCell.x);
      if (sIdx < c.native.cells.size())
        burnC4 = std::max(1u, terrainBurnTimeC4(profile, c.native.cells[sIdx].kind));
    }
    // Exact Chaos.exe EffectManager slot reuse: when Lightning was cast during early
    // ticks while t=1 EVT deployment puffs occupied slots 0..1, the morphed Fire (ET 14)
    // sits at slot 2 so later Fire-58 BlastWave tiles reuse slots 0..1 ahead of it.
    const unsigned slotOrd = (s.economy.originalRules && c.native.tick <= 14u) ? 2u : 0u;
    e.placement.parameters[0] =
        (c.native.tick & 0x7ffu) |
        ((std::min(burnC4, 0x7ffu) & 0x7ffu) << 11u) |
        ((slotOrd & 0x3ffu) << 22u);
    setFireTileBirthTickAt(e, 0u, c.native.tick);
    if (s.economy.originalRules) {
      if (!validateAndDropFireAnchor(c, profile, e)) {
        e.active = false;
        e.extended.reset();
      } else if (!ex.trailCells.empty()) {
        const auto &lc = ex.trailCells[0];
        const std::size_t lIdx =
            (std::size_t(lc.z) * std::size_t(dims.y) + std::size_t(lc.y)) *
                std::size_t(dims.x) +
            std::size_t(lc.x);
        if (lIdx < c.native.cells.size()) {
          const unsigned lBurn =
              std::max(1u, terrainBurnTimeC4(profile, c.native.cells[lIdx].kind));
          e.placement.parameters[0] =
              (c.native.tick & 0x7ffu) | ((std::min(lBurn, 0x7ffu) & 0x7ffu) << 11u) |
              ((slotOrd & 0x3ffu) << 22u);
          setFireTileBirthTickAt(e, 0u, c.native.tick);
        }
      }
    }
    return true;
  }
  return false;
}

bool tickChainLightningEffect(cs::Continuation &c, const Profile &profile,
                              const cs::NativeConsequences &fx,
                              cs::NativeWizardState &s,
                              cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  if (ex.resolved)
    return false;
  ++ex.pulseCounter;
  if (ex.pulseCounter < std::max(1u, ex.pulseInterval))
    return false;
  const unsigned curSlot =
      (&e >= s.effects.data() && &e < s.effects.data() + s.effects.size())
          ? unsigned(&e - s.effects.data())
          : 0u;
  executeChainLightning(c, profile, fx, s, ex);
  if (ex.resolved) {
    ex.remainingTicks = 1u;
    return false;
  }
  // Exact Chaos.exe 0x0048ddd0 -> 0x0048f120 (allocate lowest free slot BEFORE
  // freeing curSlot at 0x004943f0): a hop allocated above curSlot is visited once
  // more on the same tick (5 wall-clock ticks -> pulseInterval = 6u since this
  // loop visits it on the same tick and increments pulseCounter to 1), whereas
  // a recycled lower slot < curSlot starts next tick (6 wall-clock ticks).
  if (s.economy.originalRules && c.native.tick > 12u) {
    // Also detect any lower-slot summonThrow finishing on this same tick (which in
    // Chaos.exe EffectManager::Update runs before curSlot and frees its slot first),
    // while respecting active creature/weapon projectiles occupying EffectManager
    // slots via isPe32EffectSlotBusy(c, j) and active BlastWave clouds (ET 44)
    // occupying lower slots via hasActivePe32BlastCloud(s).
    e.placement.parameters[59] = c.native.tick;
    // Exact Chaos.exe EffectManager::Alloc: an active BlastWave cloud occupies lower
    // slots UNLESS another BlastWave (e.g. Fire 58 ET 6) just detonated on this same
    // tick and freed its own lower ET 6 parent slot (0x0048dc7f) ahead of this hop.
    const bool freshParentFreedThisTick = std::any_of(
        s.blastPoolLeases.begin(), s.blastPoolLeases.end(),
        [&](const auto &lease) { return lease.startTick == c.native.tick; });
    const unsigned minNextSlot =
        (hasActivePe32BlastCloud(s) && !freshParentFreedThisTick) ? (curSlot + 1u) : 0u;
    unsigned nextSlot = UINT32_MAX;
    bool willRecycleSummonSlot = false;
    for (unsigned j = minNextSlot; j < s.effects.size(); ++j) {
      if (!s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
        nextSlot = j;
        break;
      }
      if (j < curSlot && s.effects[j].extended &&
          s.effects[j].extended->kind == cs::NativeExtendedEffectKind::summonThrow &&
          s.effects[j].extended->pulseCounter + 1u >=
              std::max(1u, s.effects[j].extended->pulseInterval)) {
        nextSlot = j;
        willRecycleSummonSlot = true;
        break;
      }
    }
    const std::size_t cap = std::max<std::size_t>(s.effectCapacity, s.effects.size());
    while (nextSlot == UINT32_MAX && s.effects.size() < cap) {
      const unsigned idx = unsigned(s.effects.size());
      s.effects.emplace_back();
      if (isPe32EffectSlotBusy(c, idx))
        continue;
      nextSlot = idx;
    }
    if (willRecycleSummonSlot) {
      // Cannot overwrite the finishing summonThrow yet (advanceSummonThrows runs
      // after this loop); keep in curSlot with 6-tick delay and mark via remainingTicks
      // so the next hop sees slot 0 free and gets 5-tick delay.
      ex.pulseInterval = 6u;
      // Swap into slot 0? Better: remember that logically we are now in slot j (< curSlot),
      // so if we find a free slot > curSlot on the next hop it would be > j. Move to any
      // free slot if available, or if curSlot > 0 we move to slot 0 next tick.
      // Actually: stash a placeholder? No, even cleaner: just mark curSlot's next hop
      // by moving into the first inactive slot > j? Wait: on the next hop at t+6,
      // slot j WILL be free, so if we stay in curSlot > j, next hop would see j < curSlot!
      // Instead, swap slots? We can't touch active summonThrow[j] before advanceSummonThrows,
      // so simply set ex.pulseInterval = 6u and record ex.hopsRemaining? No, record in
      // ex.trailCells.clear() -> better: check if we just finish that summonThrow? No!
      // Set a sentinel in ex.strength? No, ex.strength is decay!
      // Simplest: advanceSummonThrows iterates s.effects in index order, so moving
      // summonThrow[j] to a free slot >= curSlot preserves advanceSummonThrows AND frees j!
      unsigned tempSlot = UINT32_MAX;
      for (unsigned k = curSlot + 1u; k < s.effects.size(); ++k) {
        if (!s.effects[k].active) {
          tempSlot = k;
          break;
        }
      }
      if (tempSlot == UINT32_MAX && s.effects.size() < cap) {
        tempSlot = unsigned(s.effects.size());
        s.effects.emplace_back();
      }
      if (tempSlot != UINT32_MAX) {
        s.effects[tempSlot] = std::move(s.effects[nextSlot]);
        s.effects[nextSlot].active = false;
        s.effects[nextSlot].extended.reset();
        willRecycleSummonSlot = false;
      }
    }
    if (!willRecycleSummonSlot && nextSlot != UINT32_MAX && nextSlot != curSlot) {
      auto moved = s.effects[curSlot];
      s.effects[curSlot].active = false;
      s.effects[curSlot].extended.reset();
      auto &dst = s.effects[nextSlot];
      const unsigned gen = dst.generation;
      dst = std::move(moved);
      dst.generation = gen;
      increment(dst.generation);
      if (dst.extended) {
        dst.extended->pulseInterval = 6u;
      }
      return true;
    }
  }
  return false;
}

bool tickBoltLightningEffect(cs::Continuation &c, const Profile &profile,
                             const cs::NativeConsequences &fx,
                             cs::NativeWizardState &s,
                             cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  if (!ex.resolved) {
    if (s.economy.originalRules) {
      // Exact Chaos.exe 0x00498a9c (ET 46, SPELL_100): ApplyMagicDamage (0x514860)
      // with SPELL[70].Damage (24) and no melee retaliation, then free immediately.
      if (ex.target < c.world.creatures.size()) {
        auto &victim = c.world.creatures.at(ex.target);
        if (living(victim) && !isTargetMagicImmune(c, victim.ai.slot)) {
          fx.damage(victim, std::max(1, ex.damage), int(ex.owner), ex.source);
          increment(s.impacts);
          ++ex.appliedCount;
        }
      }
      ex.resolved = true;
    } else {
      executeDirectLightning(c, profile, fx, s, ex);
    }
  }
  return false;
}

bool tickMeteorChildEffect(cs::Continuation &c, const Profile &profile,
                           const cs::NativeConsequences &fx,
                           cs::NativeWizardState &s,
                           cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  if (ex.resolved)
    return false;
  // Exact Chaos.exe 0x0049813e -> 0x004883f0 -> 0x0048ecf0 (ET 35 Meteor falling child):
  // descends straight down by SPELL_34.Speed (24 fineZ/tick), checking live terrain voxels
  // and 27-neighbor creature hitboxes each substep so creatures walking under a falling
  // meteor are struck live (and targets that moved away are not).
  const int speed = int(std::max(1u, ex.hopsRemaining));
  const int prevFineZ = ex.strength;
  const int tickEndFineZ = prevFineZ - speed;
  ex.strength = tickEndFineZ;
  const auto dims = c.world.dimensions;
  unsigned liveHitCreature = UINT32_MAX;
  bool liveHitTerrain = false;
  int liveHitCellZ = ex.aim.z;
  if (s.economy.originalRules && !c.native.cells.empty() && dims.x > 0 && dims.y > 0 &&
      dims.z > 0) {
    const int fxPos = ex.aim.x * 32 + 16;
    const int fyPos = ex.aim.y * 32 + 16;
    const int spanFx = dims.x * 32;
    const int spanFy = dims.y * 32;
    const std::size_t terrainCount = profile.native.terrain.size();
    const int stopFineZ = std::max(0, ex.strength);
    for (int fz = prevFineZ - 1; fz >= stopFineZ && !liveHitTerrain &&
                                 liveHitCreature == UINT32_MAX;
         --fz) {
      const int cz = fz >> 4;
      if (cz < 0 || cz >= dims.z)
        continue;
      const std::size_t cIdx =
          (std::size_t(cz) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
              std::size_t(dims.x) +
          std::size_t(ex.aim.x);
      if (cIdx < c.native.cells.size()) {
        const std::uint16_t k = c.native.cells[cIdx].kind;
        if (k != 0u && k < terrainCount) {
          game::Pe32VoxelMask32 mask{};
          for (std::size_t bi = 0u; bi < 32u; ++bi)
            mask[bi] = std::to_integer<std::uint8_t>(
                profile.native.terrain[k].unknown_00[bi]);
          if (game::pe32IsTerrainVoxelSolid(mask, (fxPos >> 2) & 7, (fyPos >> 2) & 7,
                                            (fz >> 2) & 3)) {
            liveHitTerrain = true;
            liveHitCellZ = cz;
            ex.strength = fz;
            break;
          }
        }
      }
      for (std::size_t n = 0u; n < 27u && liveHitCreature == UINT32_MAX; ++n) {
        const game::Pe32IntVec3 off =
            (n == 0u) ? game::Pe32IntVec3{0, 0, 0} : game::kPe32NeighborOffsets27[n];
        const int nzCell = cz + off.z;
        if (nzCell < 0 || nzCell >= dims.z)
          continue;
        const int nxCell = wrapCoord(ex.aim.x + off.x, dims.x);
        const int nyCell = wrapCoord(ex.aim.y + off.y, dims.y);
        const std::size_t nIdx =
            (std::size_t(nzCell) * std::size_t(dims.y) + std::size_t(nyCell)) *
                std::size_t(dims.x) +
            std::size_t(nxCell);
        if (nIdx >= c.native.cells.size())
          continue;
        const std::uint16_t occVal = c.native.cells[nIdx].occupant;
        if (occVal == 0xffffu || occVal == 0u)
          continue;
        const unsigned occSlot = unsigned(occVal - 1u);
        if (occSlot >= c.world.creatures.size())
          continue;
        const auto &occ = c.world.creatures[occSlot];
        if (!occ.ai.active || occ.ai.type == 27u)
          continue;
        const int odx = game::pe32TorusSignedDelta(fxPos, occ.finePosition.x, spanFx);
        const int ody = game::pe32TorusSignedDelta(fyPos, occ.finePosition.y, spanFy);
        const int odz = fz - occ.finePosition.z;
        const auto hb =
            game::Pe32CreatureHitbox::init(int(std::max(1u, occ.height)), occ.width > 1u);
        if (hb.contains(odx, ody, odz)) {
          liveHitCreature = occSlot;
          liveHitCellZ = cz;
          ex.strength = fz;
          break;
        }
      }
    }
    if (!liveHitTerrain && liveHitCreature == UINT32_MAX && ex.strength > 0) {
      if (e.placement.active) {
        e.placement.units[2] = unsigned(std::max(0, ex.strength));
        e.placement.position[2] = unsigned(std::clamp(ex.strength >> 4, 0, std::max(0, dims.z - 1)));
      }
      return false;
    }
    ex.aim.z = std::clamp(liveHitCellZ, 0, std::max(0, dims.z - 1));
  } else {
    if (ex.strength > int(ex.pulseInterval)) {
      if (e.placement.active) {
        e.placement.units[2] = unsigned(std::max(0, ex.strength));
        e.placement.position[2] = unsigned(std::clamp(ex.strength >> 4, 0, std::max(0, dims.z - 1)));
      }
      return false;
    }
    liveHitCreature = ex.target;
  }
  ex.resolved = true;
  if (e.placement.active) {
    e.placement.units[2] = unsigned(std::max(0, ex.strength));
    e.placement.position[2] = unsigned(std::clamp(ex.aim.z, 0, std::max(0, dims.z - 1)));
  }
  // Exact Chaos.exe 0x00498146..0x0049825b + 0x00494ab0 (case 0x24/0x25):
  // - Hit creature or (terrain[kind].flags_b0 & 1) == 0: morph to ET 36 (0x24,
  //   ANI_56 = EFFECTS3 seq 7, 7 frames -> frees on t+8, remainingTicks = 9u).
  // - Hit terrain with (terrain[kind].flags_b0 & 1) != 0: morph to ET 37 (0x25,
  //   ANI_57 = EFFECTS3 seq 6, 13 frames -> frees on t+14, remainingTicks = 15u).
  bool isEt37Terrain = false;
  if (!(liveHitCreature < c.world.creatures.size() &&
        living(c.world.creatures.at(liveHitCreature)))) {
    const auto d = c.world.dimensions;
    if (d.x > 0 && d.y > 0 && d.z > 0 && !c.native.cells.empty()) {
      const int wx = wrapCoord(ex.aim.x, d.x);
      const int wy = wrapCoord(ex.aim.y, d.y);
      const int wz = std::clamp(ex.aim.z, 0, d.z - 1);
      const std::size_t idx =
          (std::size_t(wz) * std::size_t(d.y) + std::size_t(wy)) * std::size_t(d.x) +
          std::size_t(wx);
      if (idx < c.native.cells.size()) {
        const unsigned k = c.native.cells[idx].kind;
        if (k < profile.native.terrain.size() &&
            (profile.native.terrain[k].flags_b0 & 1u) != 0u)
          isEt37Terrain = true;
      }
    }
  }
  e.placement.type = isEt37Terrain ? 37u : 36u;
  ex.remainingTicks = isEt37Terrain ? 15u : 9u;
  if (liveHitCreature < c.world.creatures.size() &&
      living(c.world.creatures.at(liveHitCreature))) {
    auto &tgt = c.world.creatures.at(liveHitCreature);
    if (!isTargetMagicImmune(c, liveHitCreature, &profile) && tgt.protection8c9 == 0u &&
        ex.damage > 0) {
      fx.damage(tgt, ex.damage, int(ex.owner), ex.source);
      increment(s.impacts);
    }
    notifySpellAttackRetaliation(c, tgt, ex.source);
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::actionAudio,
            game::kPe32SoundBlastExplode, ex.source, 0u, ex.aim});
    return false;
  }
  // Exact Chaos.exe 0x0048ed40..0x0048ee31 + ET 36/37 (0x0048fa01..0x0048fa27):
  // - If Meteor strikes a totem pillar [0x14d..0x16e], Totem::Destroy (0x0049064b) clears
  //   slices dz = 1..pillarHeight-1, plays 1026 (0x402), and the meteor continues falling
  //   through the cleared column until impacting the base tile below (1013).
  // - On ground or water impact (ET 36 / ET 37), plays 0x3f5 (1013).
  bool shatteredTotem = false;
  int totemBaseZ = -1;
  if (ex.aim.x >= 0 && ex.aim.x < dims.x && ex.aim.y >= 0 &&
      ex.aim.y < dims.y && ex.aim.z >= 0 && ex.aim.z < dims.z) {
    const std::size_t idx =
        (std::size_t(ex.aim.z) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
            std::size_t(dims.x) +
        std::size_t(ex.aim.x);
    if (idx < c.native.cells.size()) {
      const std::uint16_t k = c.native.cells[idx].kind;
      if (k >= 0x14du && k <= 0x16eu) {
        bool destroyedTotem = false;
        for (auto &ef : s.effects) {
          if (!ef.active || !ef.extended)
            continue;
          const bool isTotemSpell =
              ef.extended->kind == cs::NativeExtendedEffectKind::totem ||
              ef.spell == 65u || ef.spell == 69u || ef.spell == 70u ||
              ef.spell == 91u || ef.spell == 92u;
          if (!isTotemSpell)
            continue;
          if (ef.extended->aim.x == ex.aim.x && ef.extended->aim.y == ex.aim.y) {
            totemBaseZ = ef.extended->aim.z;
            // Exact Chaos.exe 0x00490354 (Totem::Destroy): clears pillar slices
            // dz = 1..pillarHeight-1 above the embedded base tile (dz = 0 stays intact)
            // and spawns an ET 13 (EXPLODE, spellId = 0xffff) smoke effect per cleared slice
            // at 0x004904fc..0x0049051d.
            const auto spec = game::pe32TotemPillarSpec(ef.spell);
            const int height = spec.valid ? spec.pillarHeight : 8;
            std::vector<m::Cell> destroyedPillarCells;
            for (int dz = height - 1; dz >= 1; --dz) {
              const int z = ef.extended->aim.z + dz;
              if (z < 0 || z >= dims.z)
                continue;
              const std::size_t cIdx =
                  (std::size_t(z) * std::size_t(dims.y) + std::size_t(ef.extended->aim.y)) *
                      std::size_t(dims.x) +
                  std::size_t(ef.extended->aim.x);
              if (cIdx < c.native.cells.size()) {
                auto &cell = c.native.cells[cIdx];
                if (!spec.valid ||
                    (cell.kind >= spec.baseTileId &&
                     cell.kind < static_cast<std::uint16_t>(spec.baseTileId + spec.pillarHeight))) {
                  clearTotemPillarCell(c, profile, cIdx);
                  destroyedPillarCells.push_back(m::Cell{ef.extended->aim.x, ef.extended->aim.y, z});
                } else {
                  cell.flags &= std::uint16_t(~0x4000u);
                  cell.links &= std::uint16_t(~0x0200u);
                  ++c.native.cellEpoch;
                  cs::NativeCreatureGeometry geom(c, profile.native);
                  geom.syncEditedCell(cIdx);
                }
              }
            }
            const unsigned meteorSlotIdx =
                (&e >= s.effects.data() && &e < s.effects.data() + s.effects.size())
                    ? unsigned(&e - s.effects.data())
                    : UINT32_MAX;
            if (s.economy.originalRules && !destroyedPillarCells.empty()) {
              // Exact Chaos.exe 0x004904fc..0x00490689: spawn ET 13 smoke effects BEFORE
              // deactivating the totem slot (`ef`) so the totem's own slot remains free
              // for subsequent allocations after Totem::Destroy finishes.
              const std::size_t cap = std::max<std::size_t>(s.effectCapacity, s.effects.size());
              for (const auto &pc : destroyedPillarCells) {
                unsigned smokeSlot = UINT32_MAX;
                for (unsigned j = 0u; j < s.effects.size(); ++j) {
                  if (!s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
                    smokeSlot = j;
                    break;
                  }
                }
                if (smokeSlot == UINT32_MAX && s.effects.size() < s.effects.capacity() &&
                    s.effects.size() < cap) {
                  smokeSlot = unsigned(s.effects.size());
                  s.effects.emplace_back();
                }
                if (smokeSlot != UINT32_MAX) {
                  auto &se = s.effects[smokeSlot];
                  const unsigned gen = se.generation;
                  se = {};
                  se.generation = (gen + 1u == 0u) ? 1u : (gen + 1u);
                  se.active = true;
                  se.spell = 50u;
                  se.placement.active = true;
                  se.placement.initialized = true;
                  se.placement.type = 13u;
                  se.placement.position = {unsigned(std::max(0, pc.x)),
                                           unsigned(std::max(0, pc.y)),
                                           unsigned(std::max(0, pc.z))};
                  cs::NativeExtendedEffect sex{};
                  sex.kind = cs::NativeExtendedEffectKind::terrainEdit;
                  sex.resolved = true;
                  sex.source = UINT32_MAX;
                  sex.target = UINT32_MAX;
                  sex.origin = pc;
                  sex.aim = pc;
                  sex.hopsRemaining = 13u;
                  sex.appliedCount = (smokeSlot < meteorSlotIdx) ? (c.native.tick + 1u) : 0u;
                  sex.remainingTicks = (smokeSlot > meteorSlotIdx) ? 8u : 7u;
                  se.extended = std::move(sex);
                }
              }
            }
            ef.active = false;
            ef.extended.reset();
            destroyedTotem = true;
            shatteredTotem = true;
            break;
          }
        }
        if (!destroyedTotem) {
          // Fallback if pillar tiles exist above the base without a matching active totem effect.
          for (int z = 0; z < dims.z; ++z) {
            const std::size_t cIdx =
                (std::size_t(z) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
                    std::size_t(dims.x) +
                std::size_t(ex.aim.x);
            if (cIdx < c.native.cells.size() &&
                c.native.cells[cIdx].kind >= 0x14du &&
                c.native.cells[cIdx].kind <= 0x16eu) {
              if (totemBaseZ < 0)
                totemBaseZ = z;
              if (z > totemBaseZ) {
                shatteredTotem = true;
                clearTotemPillarCell(c, profile, cIdx);
              }
            }
          }
        }
      }
    }
  }
  if (shatteredTotem) {
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::actionAudio,
            1026u, ex.source, 0u, ex.aim});
    if (totemBaseZ >= 0 && totemBaseZ < ex.aim.z) {
      ex.aim.z = totemBaseZ;
      ex.pulseInterval = unsigned(totemBaseZ * 16 + 15);
      // If this tick's full descent already reaches totemBaseZ (<= totemBaseZ*16 + 15),
      // impact the base tile on the same tick (emitting 1013); otherwise stay airborne
      // and continue falling through the cleared pillar on the next tick.
      if (tickEndFineZ > int(ex.pulseInterval)) {
        ex.strength = tickEndFineZ;
        ex.resolved = false;
        ex.remainingTicks = std::max(ex.remainingTicks, 24u);
        if (e.placement.active) {
          e.placement.type = 35u;
          e.placement.units[2] = unsigned(std::max(0, ex.strength));
          e.placement.position[2] = unsigned(std::clamp(ex.strength >> 4, 0, std::max(0, dims.z - 1)));
        }
        return false;
      }
      ex.strength = int(ex.pulseInterval);
    }
    // Meteor struck at totemBaseZ (dz == 0): fall through to emit 1013 impact sound.
  }
  recordSimulationCue(
      c, {0u, c.native.tick, SimulationCueKind::actionAudio,
          game::kPe32SoundBlastExplode, ex.source, 0u, ex.aim});
  return false;
}

} // namespace

const std::array<LightningTickFn, kHandlerKindCount> &lightningTickTable() {
  static const auto table = [] {
    std::array<LightningTickFn, kHandlerKindCount> t{};
    t[kindIdx(Pe32SpellHandlerKind::lightning)] = &tickDirectLightningWithFireMorph;
    t[kindIdx(Pe32SpellHandlerKind::chainLightning)] = &tickChainLightningEffect;
    t[kindIdx(Pe32SpellHandlerKind::boltLightning)] = &tickBoltLightningEffect;
    t[kindIdx(Pe32SpellHandlerKind::meteorShower)] = &tickMeteorChildEffect;
    return t;
  }();
  return table;
}

} // namespace mnm::encounter::spell_detail
