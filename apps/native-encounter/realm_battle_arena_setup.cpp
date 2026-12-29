#include "realm_battle_internal.hpp"
#include "species.hpp"
#include "spell_catalog.hpp"
#include "../../game/simulation/pe32_ai_loadout_deploy.hpp"
#include "../../game/simulation/pe32_terrain_placement_intel.hpp"
#include "../../reconstruction/rendering/effect_animation_selection.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../command-session/native_owner_sources.hpp"
#include <algorithm>
#include <cmath>
#include <set>
#include <tuple>

namespace mnm::encounter::detail {
namespace {

std::optional<cs::model::Cell> findStandNear(
    cs::NativeCreatureGeometry &geometry,
    const cs::model::AutonomousCreature &actor,
    cs::model::Cell center,
    cs::model::Extent dims,
    int maxRadius) {
  const int minX = 1;
  const int minY = 1;
  const int maxX = std::max(1, dims.x - int(actor.width));
  const int maxY = std::max(1, dims.y - int(actor.width));
  const int cx = std::clamp(center.x, minX, maxX);
  const int cy = std::clamp(center.y, minY, maxY);
  const int cz = std::clamp(center.z, 1, std::max(1, dims.z - 2));

  auto tryColumn = [&](int x, int y, int maxDz) -> std::optional<cs::model::Cell> {
    if (x < minX || x > maxX || y < minY || y > maxY)
      return std::nullopt;
    const int dzLimit = std::min(maxDz, dims.z - 1);
    for (int dz = 0; dz <= dzLimit; ++dz) {
      for (int sign : {1, -1}) {
        if (dz == 0 && sign == -1)
          continue;
        const int z = cz + sign * dz;
        if (z < 1 || z >= dims.z - 1)
          continue;
        const cs::model::Cell q{x, y, z};
        if (geometry.legal(actor, q) && geometry.ground(actor, q))
          return q;
      }
    }
    return std::nullopt;
  };

  auto search = [&](int radiusLimit, int maxDz) -> std::optional<cs::model::Cell> {
    const int rMax = std::min(maxRadius, radiusLimit);
    for (int radius = 0; radius <= rMax; ++radius) {
      for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != radius)
            continue;
          if (auto found = tryColumn(cx + dx, cy + dy, maxDz))
            return found;
        }
      }
    }
    return std::nullopt;
  };

  if (auto samePlane = search(12, 1))
    return samePlane;
  if (auto nearPlane = search(maxRadius, 2))
    return nearPlane;
  return search(maxRadius, dims.z);
}

std::vector<cs::model::Cell> collectWalkableComponent(
    cs::NativeCreatureGeometry &geometry,
    const cs::model::AutonomousCreature &probe,
    cs::model::Cell start,
    cs::model::Extent dims,
    int maxRadius,
    std::size_t maxCells) {
  std::vector<cs::model::Cell> out;
  if (!geometry.legal(probe, start) || !geometry.ground(probe, start))
    return out;
  const int minX = 1;
  const int minY = 1;
  const int maxX = std::max(1, dims.x - int(probe.width));
  const int maxY = std::max(1, dims.y - int(probe.width));
  std::set<std::tuple<int, int, int>> seen;
  seen.emplace(start.x, start.y, start.z);
  out.push_back(start);
  for (std::size_t head = 0; head < out.size() && out.size() < maxCells; ++head) {
    const auto cur = out[head];
    for (int dy = -1; dy <= 1 && out.size() < maxCells; ++dy) {
      for (int dx = -1; dx <= 1 && out.size() < maxCells; ++dx) {
        if (dx == 0 && dy == 0)
          continue;
        const int nx = cur.x + dx;
        const int ny = cur.y + dy;
        if (nx < minX || nx > maxX || ny < minY || ny > maxY)
          continue;
        if (std::max(std::abs(nx - start.x), std::abs(ny - start.y)) > maxRadius)
          continue;
        for (int dz : {0, 1, -1}) {
          const int nz = cur.z + dz;
          if (nz < 1 || nz >= dims.z - 1)
            continue;
          if (seen.count({nx, ny, nz}) != 0)
            continue;
          const cs::model::Cell next{nx, ny, nz};
          if (geometry.legal(probe, next) && geometry.ground(probe, next)) {
            seen.emplace(nx, ny, nz);
            out.push_back(next);
            break;
          }
        }
      }
    }
  }
  return out;
}

void initializePoolAndRelations(const DecodedRealmBattleInputs &d, cs::Continuation &c) {
  const unsigned wizardCount = unsigned(d.wizardDefs.size());
  c.world.creatures.resize(d.poolCapacity);
  c.execution.resize(d.poolCapacity);
  c.actions.motion.resize(d.poolCapacity);
  c.bindings.assign(d.poolCapacity, cs::model::CommandBehaviorBinding::idle);
  c.generations.assign(d.poolCapacity, 1);
  for (auto &rel : c.world.relation)
    rel.fill(0);
  for (unsigned i = 0; i < 8; ++i)
    c.world.relation[i][i] = 1;
  for (unsigned a = 0; a < wizardCount; ++a) {
    for (unsigned b = 0; b < wizardCount; ++b) {
      if (d.wizardTeams[a] == d.wizardTeams[b])
        c.world.relation[a][b] = 1;
    }
  }
  c.world.human.fill(false);
  int primaryLocalOwner = 0;
  bool foundHuman = false;
  for (unsigned w = 0; w < wizardCount; ++w) {
    c.world.human[w] = d.wizardHumans[w];
    if (d.wizardHumans[w] && !foundHuman) {
      primaryLocalOwner = int(w);
      foundHuman = true;
    }
  }
  c.world.localOwner = primaryLocalOwner;
  c.environment.localOwner = primaryLocalOwner;
}

void initializeWizardSpellCatalog(const DecodedRealmBattleInputs &d, Profile &p,
                                  cs::NativeWizardState &ws) {
  ws.dynamicSummonPool = true;
  ws.spells.resize(104);
  ws.admission.spells.resize(104);
  ws.admission.profiles.resize(8);
  ws.admission.resource.resize(d.poolCapacity);
  ws.admission.direction.resize(d.poolCapacity);
  ws.usedSummonSlots.assign(std::max<std::size_t>(8, d.poolCapacity), 0);
  if (d.enableFullSpellbook)
    ws.effectCapacity = 128u;
  ws.effects.resize(ws.effectCapacity);
  ws.regenerationRate = 5;
  ws.regenerationPeriod = 5;

  // Exact Chaos.exe SpellDef::Load (0x57b09c..0x57b5d9, +0x289..+0x2cd) 18 AI_*
  // spell weight keys in contiguous feature ID 37..54 order.
  static constexpr std::array<const char *, 18> kPe32SpellAiWeightKeys{{
      "AI_FlyingCreature",   // +0x289 (id 37)
      "AI_UndeadCreature",   // +0x28d (id 38)
      "AI_OtherCreature",    // +0x291 (id 39)
      "AI_OffensivePowerUp", // +0x295 (id 40)
      "AI_DefensivePowerUp", // +0x299 (id 41)
      "AI_Missile",          // +0x29d (id 42)
      "AI_Area",             // +0x2a1 (id 43)
      "AI_AntiMR",           // +0x2a5 (id 44)
      "AI_AntiIntelligence", // +0x2a9 (id 45)
      "AI_AntiUndead",       // +0x2ad (id 46)
      "AI_AntiBravery",      // +0x2b1 (id 47)
      "AI_AntiFlying",       // +0x2b5 (id 48)
      "AI_Pestilence",       // +0x2b9 (id 49)
      "AI_Guardian",         // +0x2bd (id 50)
      "AI_Totemoflife",      // +0x2c1 (id 51)
      "AI_Disenchant",       // +0x2c5 (id 52)
      "AI_Restrictors",      // +0x2c9 (id 53)
      "AI_Evaders",          // +0x2cd (id 54)
  }};
  p.native.hasSpellAiWeights = true;
  for (unsigned i = 0; i < 104; ++i) {
    const auto section = "SPELL_" + std::to_string(i);
    auto &v = ws.spells[i];
    // Exact Chaos.exe SpellTable::Load (0x0057a550) clamps:
    //   Range [0, 100], ManaCost [0, 300], SpellStrength [0, 500],
    //   Speed [1, 32], Damage [0, 255], Duration [0, 20000], BalanceAmount [0, 100].
    v.magnitude = (i == 41 || i == 42)
                      ? std::clamp(configInt(d.spells, section, "SpellStrength"), 0, 500)
                      : std::clamp(configInt(d.spells, section, "Damage"), 0, 255);
    v.duration = std::clamp(configInt(d.spells, section, "Duration"), 0, 20000);
    v.range = std::clamp(configInt(d.spells, section, "Range"), 0, 100);
    v.speed = std::clamp(configInt(d.spells, section, "Speed"), 1, 32);
    auto &adm = ws.admission.spells[i];
    adm.cost = unsigned(std::clamp(configInt(d.spells, section, "ManaCost"), 0, 300));
    adm.resourceMode = 1;
    adm.resourceDelta = unsigned(std::clamp(configInt(d.spells, section, "BalanceAmount"), 0, 100));
    for (std::size_t w = 0; w < kPe32SpellAiWeightKeys.size(); ++w) {
      p.native.spellAiWeights[i][w] =
          std::max(0, configInt(d.spells, section, kPe32SpellAiWeightKeys[w], 0));
    }
  }
  parseMuzzleOffsets(d.cfg, 0, ws.admission.muzzle[0]);
  for (unsigned sp : d.roster) {
    parseMuzzleOffsets(d.cfg, sp, ws.admission.muzzle[sp]);
    need(ws.admission.spells[sp].cost > 0, "realm battle summon spell cost");
  }
  for (unsigned sp : {41u, 42u, 73u})
    need(ws.admission.spells[sp].cost > 0, "realm battle utility spell cost");
  loadProfileSpellCfg(d.spells, p);
  if (d.enableFullSpellbook) {
    loadSpellCatalogMetadata(d.spells, *d.chaosCfg, *d.mitemsCfg, ws);
    if (d.defaultCastWindup > 0) {
      for (unsigned sp = 1; sp < 104; ++sp)
        if (cs::isCatalogSpell(sp))
          ws.spellMeta[sp].castWindup = d.defaultCastWindup;
    }
  }

  const auto cure = d.recipes.entries.at(
      reconstruction::selectEffectAnimation(77, 41, {}, UINT32_MAX, {}));
  ws.cureAsset = d.firstEffect + cure.assetIndex;
  ws.cureSequence = cure.sequence;
  const auto bloodLust = d.recipes.entries.at(
      reconstruction::selectEffectAnimation(77, 42, {}, UINT32_MAX, {}));
  ws.bloodLustAsset = d.firstEffect + bloodLust.assetIndex;
  ws.bloodLustSequence = bloodLust.sequence;
  const auto projectile = d.recipes.entries.at(
      reconstruction::selectEffectAnimation(3, 73, {}, UINT32_MAX, {}));
  ws.projectileAsset = d.firstEffect + projectile.assetIndex;
  ws.projectileSequence = projectile.sequence;
}

std::optional<Pe32AiLoadoutOptimizeOptions> buildAiLoadoutOptions(
    const DecodedRealmBattleInputs &d,
    const game::Pe32AiLoadoutCatalog &aiLoadoutCatalog,
    unsigned w) {
  const bool isAiWizard = w < d.wizardHumans.size() ? !d.wizardHumans[w] : (w > 0u);
  if (!isAiWizard)
    return std::nullopt;
  Pe32AiLoadoutOptimizeOptions aiOpt;
  aiOpt.enabled = true;
  aiOpt.maxMana = d.wizardMaxMana[w];
  aiOpt.trials = 32u;
  aiOpt.seed = 0x579d30u ^ (d.stitchedRegionSeed * 2654435761u) ^ (w * 0x9e3779b9u);
  aiOpt.catalog = &aiLoadoutCatalog;
  return aiOpt;
}

void filterRosterSummonSpells(const DecodedRealmBattleInputs &d,
                              cs::NativeWizardController &ctrl) {
  // Filter out any summon spells for species not loaded in this battle's roster.
  for (unsigned sp = 1; sp <= 23; ++sp) {
    if (d.rosterSet.count(sp) == 0) {
      ctrl.spellbook.innateSpells[sp] = false;
      ctrl.learned[sp] = false;
    }
  }
}

void applyPlayerLoadoutOverrides(const DecodedRealmBattleInputs &d,
                                 const cs::NativeWizardState &ws,
                                 bool authenticSpellbook,
                                 bool playerHasExplicitAssignments,
                                 cs::NativeWizardController &ctrl) {
  if (d.playerControlLimit > 0)
    ctrl.spellbook.controlLimit = d.playerControlLimit;
  if (!d.playerTalismanAssignments || (authenticSpellbook && !playerHasExplicitAssignments))
    return;
  ctrl.spellbook.assignments = *d.playerTalismanAssignments;
  // Ensure every explicitly slotted ingredient is counted and its
  // alignment-matched recipe spell is learned.
  for (unsigned align = 0; align < 3; ++align) {
    const unsigned slots = std::min(ctrl.spellbook.talismanCounts[align], 21u);
    for (unsigned s = 0; s < 21; ++s) {
      if (s >= slots) {
        ctrl.spellbook.assignments[align * 21u + s] = -1;
        continue;
      }
      const int ing = ctrl.spellbook.assignments[align * 21u + s];
      if (ing >= 0 && ing < 21) {
        ctrl.spellbook.ingredients[unsigned(ing)] =
            std::max(1u, ctrl.spellbook.ingredients[unsigned(ing)]);
        if (unsigned(ing) < ws.ingredientRecipes.size()) {
          const unsigned sp = ws.ingredientRecipes[unsigned(ing)].spell[align];
          if (sp > 0 && sp < 104 && cs::isWizardSpell(sp))
            ctrl.learned[sp] = true;
        }
      }
    }
  }
  if (authenticSpellbook) {
    cs::recomputeWizardSpellbook(ctrl, ws.ingredientRecipes);
  }
}

void configureWizardSpellbook(const DecodedRealmBattleInputs &d, const Profile &p,
                              const cs::NativeWizardState &ws,
                              const game::Pe32AiLoadoutCatalog &aiLoadoutCatalog,
                              unsigned w, cs::NativeWizardController &ctrl) {
  if (!d.enableFullSpellbook) {
    for (unsigned sp : d.roster)
      ctrl.learned[sp] = true;
    for (unsigned sp : {41u, 42u, 73u})
      ctrl.learned[sp] = true;
    return;
  }

  const unsigned primaryHuman = [&]() {
    for (unsigned i = 0; i < d.wizardHumans.size(); ++i)
      if (d.wizardHumans[i])
        return i;
    return 0u;
  }();
  const auto &wd = d.wizardDefs[w];
  const bool authenticSpellbook =
      d.wizardAuthenticSpellbook[w] &&
      (!wd.startSpells.empty() || !wd.startMagicItems.empty());
  const bool playerHasExplicitAssignments =
      w == primaryHuman && d.hasPlayerLoadout && d.playerTalismanAssignments.has_value() &&
      std::any_of(d.playerTalismanAssignments->begin(), d.playerTalismanAssignments->end(),
                  [](int ing) { return ing >= 0 && ing < 21; });
  const auto aiOpt = buildAiLoadoutOptions(d, aiLoadoutCatalog, w);
  const Pe32AiLoadoutOptimizeOptions *aiOptPtr = aiOpt ? &*aiOpt : nullptr;

  if (d.hasQuickBattleRules && d.quickBattleMagicItems.has_value()) {
    // Exact Chaos.exe Quick Battle (0x005751b0 + 0x00579d30):
    // Wizards start ONLY with spells granted by their Quick Battle magic items
    // (0 items -> 0 spells until artefacts/ingredients are collected on map).
    std::vector<unsigned> qbIngredients;
    if (*d.quickBattleMagicItems > 0u) {
      auto mitemEntries = game::canonicalPe32QuickBattleMitemTable();
      for (std::size_t idx = 0u; idx < mitemEntries.size(); ++idx) {
        const std::string sec = "Item_" + std::to_string(idx);
        if (d.mitemsCfg) {
          const int wt = configInt(*d.mitemsCfg, sec, "SelectionWeight",
                                   static_cast<int>(mitemEntries[idx].selectionWeight));
          mitemEntries[idx].selectionWeight = std::clamp(wt, 0, 100);
          const std::array<const char *, 3> keys = {"LawSpell", "NeutralSpell", "ChaosSpell"};
          for (std::size_t a = 0u; a < 3u; ++a) {
            const int rawSid = configInt(*d.mitemsCfg, sec, keys[a], 92);
            const std::uint32_t sid =
                (rawSid < 0 || rawSid >= 92) ? 92u : static_cast<std::uint32_t>(rawSid);
            mitemEntries[idx].spellIds[a] = sid;
          }
        }
        for (std::size_t a = 0u; a < 3u; ++a) {
          const std::uint32_t sid = mitemEntries[idx].spellIds[a];
          if (sid < game::kPe32MitemNoSpellSentinel && sid < ws.admission.spells.size())
            mitemEntries[idx].spellManaCosts[a] = ws.admission.spells[sid].cost;
          else
            mitemEntries[idx].spellManaCosts[a] = 0u;
        }
      }
      // Exact Chaos.exe 0x004ae6a8..0x004ae749: Quick Battle samples one shared
      // match pool of `quickBattleMagicItems` ingredients via 0x005751b0 using the
      // match's base mana limit (0x6c375c), grants each wizard `w` the prefix of
      // length `count - (count * handicap[w]) / 100`, and each AI wizard then
      // independently optimizes its 9 talisman slots via 0x00579D30 against its
      // own handicap-scaled maxMana.
      auto rng = cs::model::seedRandom(
          d.stitchedRegionSeed != 0u ? d.stitchedRegionSeed : 0x6d6e6d31u);
      const unsigned matchManaLimit =
          d.startingMana > 0u ? d.startingMana : d.wizardMaxMana[w];
      const auto sampled = game::pe32SampleQuickBattleMagicItems(
          mitemEntries, static_cast<std::int32_t>(*d.quickBattleMagicItems),
          matchManaLimit,
          [&]() { return cs::model::nextRandom(rng); });
      const unsigned handicapPct =
          w < p.quickBattleHandicaps.size() ? p.quickBattleHandicaps[w] : 0u;
      const unsigned baseCount = static_cast<unsigned>(sampled.pickedIds.size());
      const unsigned grantedCount = baseCount - (baseCount * handicapPct) / 100u;
      qbIngredients.reserve(grantedCount);
      for (unsigned idx = 0u; idx < grantedCount; ++idx)
        qbIngredients.push_back(static_cast<unsigned>(sampled.pickedIds[idx]));
    }
    const std::vector<unsigned> &grantForWiz =
        (w == primaryHuman && !d.grantIngredients.empty()) ? d.grantIngredients : qbIngredients;
    initializeWizardSpellbook(ctrl, wd, ws.ingredientRecipes, {}, grantForWiz,
                              d.talismans, /*includeWzdStartSpells=*/false, aiOptPtr);
    filterRosterSummonSpells(d, ctrl);
  } else if (authenticSpellbook) {
    const std::vector<unsigned> playerInnate =
        (w == primaryHuman) ? d.extraSpells : std::vector<unsigned>{};
    const std::vector<unsigned> playerGrants =
        (w == primaryHuman) ? d.grantIngredients : std::vector<unsigned>{};
    const std::optional<std::array<unsigned, 3>> playerTalismans =
        (w == primaryHuman && d.hasPlayerLoadout) ? std::optional<std::array<unsigned, 3>>(d.talismans)
                                                  : std::nullopt;
    const bool includeWzdItems =
        !(w == primaryHuman && d.hasPlayerLoadout &&
          (!d.grantIngredients.empty() || playerHasExplicitAssignments));
    initializeWizardSpellbook(ctrl, wd, ws.ingredientRecipes, playerInnate, playerGrants,
                              playerTalismans,
                              /*includeWzdStartSpells=*/!(w == primaryHuman && playerHasExplicitAssignments),
                              aiOptPtr, includeWzdItems);
    filterRosterSummonSpells(d, ctrl);
  } else {
    std::vector<unsigned> innate = d.roster;
    innate.push_back(41u);
    innate.push_back(42u);
    innate.push_back(73u);
    for (unsigned sp : d.extraSpells)
      innate.push_back(sp);
    const bool loadWzdStart = d.hasMultiWizard || (d.hasWizardProfiles && w == primaryHuman);
    initializeWizardSpellbook(ctrl, wd, ws.ingredientRecipes, innate,
                              d.grantIngredients, d.talismans, loadWzdStart,
                              aiOptPtr);
    if (loadWzdStart)
      filterRosterSummonSpells(d, ctrl);
  }

  if (p.wizardDifficultyModifiers[w] != 0) {
    const auto &sc = p.wizardPe32ScaledStats[w];
    ctrl.spellbook.controlLimit = unsigned(std::clamp(sc.controlLimit, 1, 40));
    ctrl.spellbook.magicResistance = unsigned(std::clamp(sc.magicResist, 0, 1000));
    ctrl.spellbook.intelligence = unsigned(std::clamp(sc.intelligence, 0, 1000));
  }
  if (w == primaryHuman && d.hasPlayerLoadout) {
    applyPlayerLoadoutOverrides(d, ws, authenticSpellbook, playerHasExplicitAssignments, ctrl);
  }
  if (d.hasQuickBattleRules) {
    // Exact Chaos.exe 0x005924f0: apply handicap-scaled Quick Battle control limit
    // uniformly across ALL active wizards (including slot 0 and AI slots 1..7).
    const unsigned baseCtrl = d.quickBattleControlLimit.value_or(
        d.playerControlLimit > 0u ? d.playerControlLimit : ctrl.spellbook.controlLimit);
    const unsigned h = w < p.quickBattleHandicaps.size() ? p.quickBattleHandicaps[w] : 0u;
    ctrl.spellbook.controlLimit = baseCtrl - (baseCtrl * h) / 100u;
  }
}

void populateWizardActorsAndControllers(const DecodedRealmBattleInputs &d, const Profile &p,
                                        cs::Continuation &c, cs::NativeWizardState &ws) {
  const unsigned wizardCount = unsigned(d.wizardDefs.size());
  // Controller-less owners (e.g. Wandering owner 2 or neutral map armies) stay -1 so
  // scheduleCreatures invokes ownerWork (strategicCreatureWork) just like Chaos.exe.
  c.environment.ownerController.fill(-1);
  // Exact Chaos.exe CreatureManager::Reset (0x0052a050): phase90 starts at 0.
  c.scheduler.phase90 = 0;
  const auto hth0 = matrixRow(d.hth, "HTH_Matrix", 0);
  const auto enemy0 = matrixRow(d.hth, "FearHate_Matrix", 0);
  const auto ally0 = matrixRow(d.hth, "Assist_Matrix", 0);
  const auto retal0 = d.hth.find("ResponsetoLRC_Matrix", "Creat_00")
                          ? matrixRow(d.hth, "ResponsetoLRC_Matrix", 0)
                          : matrixRow(d.hth, "Evasion_Matrix", 0);
  const int wizBravery = configInt(d.cfg, "CREATURE_0", "Bravery", 100);
  const auto aiLoadoutCatalog =
      d.enableFullSpellbook ? buildPe32AiLoadoutCatalog(p, ws)
                            : game::Pe32AiLoadoutCatalog{};

  for (unsigned w = 0; w < wizardCount; ++w) {
    c.environment.ownerController[w] = int(w);
    auto &a = c.world.creatures[w];
    a.ai.slot = w;
    a.ai.type = 0;
    a.ai.kind = 0;
    a.ai.owner = int(w);
    a.ai.active = true;
    a.width = unsigned(p.native.types[0].width);
    a.height = unsigned(p.native.types[0].height);
    a.movementKind = unsigned(p.native.types[0].movementKind);
    a.aimXY = a.width == 1 ? 16 : 32;
    a.aimZ = int(a.height) * 8;
    a.ai.health = a.ai.maximumHealth = d.wizardMaxHealth[w];
    a.ai.bravery = wizBravery;
    // Exact Chaos.exe Creature::Create (0x005070e0): initialize Creature+0x88
    // (Intelligence) on wizards from CREATURE_0 / difficulty-scaled wizard stats
    // so autonomous hazard-flee checks (0x00518529) read Intelligence (50), not Bravery.
    a.intelligence = std::clamp(
        p.wizardPe32ScaledStats[w].intelligence > 0
            ? p.wizardPe32ScaledStats[w].intelligence
            : int(p.native.types[0].intelligence),
        0, 1000);
    // Exact Chaos.exe Creature::Create (0x005070e0): spawned wizards default to
    // direction = 3 (SE), matching initial idle animation seq = 64 + 8*k + 3.
    if (w < c.actions.motion.size())
      c.actions.motion[w].direction = 3u;
    if (w < c.execution.size())
      c.execution[w].animationFacing = (3u - 2u * p.native.cameraTurn) & 7u;
    // Exact Chaos.exe 0x00502f41..0x00502f67: actor+0xf8 (ai.physical) is IsUndead.
    a.ai.physical = 0u;
    a.hazardSensitive = p.native.types[0].burnDamage != 0u ? 1u : 0u;
    a.configFlags |= 4u;
    a.ai.hth = hth0;
    a.ai.enemyRadius = enemy0;
    a.ai.allyRadius = ally0;
    a.ai.retaliateThreshold = retal0;
    c.execution[w].actionCallback = 15;
    c.execution[w].roamRange = 0;
    c.execution[w].roamInterval = 0;
    // Exact Chaos.exe 0x00592b33..0x00592b60: copy difficulty-scaled CombatModifier (+0x50)
    // to wizard +0x8ed (meleeBonusPct) and MagicResistance (+0x48) to +0x84 (power84).
    c.execution[w].valueScale8ed = p.wizardBaseCombatRating(w);
    c.execution[w].power84 =
        unsigned(std::clamp(p.wizardPe32ScaledStats[w].magicResist, 0, 1000));

    cs::NativeWizardController ctrl;
    ctrl.actor = w;
    ctrl.maximumMana = d.wizardMaxMana[w];
    // Exact Chaos.exe 0x00592e42..0x00592e60 (1-2KB #07 G07): reset valid .wzd
    // ACTION_01..10 scripted action countdowns on wizard spawn.
    if (w < p.wizardScriptedActions.size()) {
      for (const auto &act : p.wizardScriptedActions[w]) {
        if (!act.valid || act.slot < 1u || act.slot > ctrl.scriptedActionTimers.size())
          continue;
        auto &rt = ctrl.scriptedActionTimers[act.slot - 1u];
        rt.valid = true;
        rt.completed = false;
        rt.remainingActions = act.numberOfActions;
        rt.countdownTicks = std::max(0, act.waitingTimeTicks);
      }
    }
    ctrl.producing = !d.powerPointsOnly;
    configureWizardSpellbook(d, p, ws, aiLoadoutCatalog, w, ctrl);
    ws.controllers.push_back(ctrl);
    ws.admission.resource[w] = d.wizardStartMana[w] * 256u;
  }
  if (d.hasQuickBattleRules) {
    ws.quickBattleRuntimes.resize(wizardCount);
    for (unsigned w = 0; w < wizardCount; ++w) {
      auto &rt = ws.quickBattleRuntimes[w];
      rt.remainingLives = std::clamp(p.quickBattleLives, 1u, 20u);
      rt.respawnTimerTicks = 0u;
      rt.kills = 0u;
      rt.deaths = 0u;
      rt.score = 0;
      rt.handicapPct = w < p.quickBattleHandicaps.size() ? p.quickBattleHandicaps[w] : 0u;
    }
    ws.quickBattleTimeExpired = false;
    ws.quickBattleRemainingTicks =
        p.quickBattleGameTime > 0u ? (p.quickBattleGameTime * 60u * 15u) : 0u;
  }
}

void populateGuardsAndSummonPool(const DecodedRealmBattleInputs &d, const Profile &p,
                                 cs::Continuation &c) {
  const unsigned wizardCount = unsigned(d.wizardDefs.size());
  const unsigned guardCount = unsigned(d.guards.size());
  const auto &firstSp = p.dynamicSpecies.at(d.roster.front());

  for (unsigned i = 0; i < guardCount; ++i) {
    const unsigned slot = wizardCount + i;
    applyLoadedSpeciesToActor(c, slot, int(d.guards[i].owner),
                              p.dynamicSpecies.at(d.guards[i].type));
    c.world.creatures[slot].ai.active = true;
  }

  for (unsigned slot = wizardCount + guardCount; slot < d.poolCapacity; ++slot) {
    const int dormantOwner =
        (guardCount == 0u && slot == d.aiGuardSlot && d.aiGuardOwner < 8u)
            ? int(d.aiGuardOwner)
            : 0;
    applyLoadedSpeciesToActor(c, slot, dormantOwner, firstSp);
    c.world.creatures[slot].ai.active = false;
    c.world.creatures[slot].ai.health = 0;
  }
}

struct ArenaPlacement {
  cs::model::Cell anchor{};
  std::vector<cs::model::Cell> cells;
  bool anchorMatchedAuthoredStart = false;
};

void commitActorStand(cs::Continuation &c, cs::NativeCreatureGeometry &geometry,
                      unsigned slot, cs::model::Cell stand, bool reserve = true) {
  auto &actor = c.world.creatures[slot];
  actor.ai.position = stand;
  actor.destination = stand;
  actor.ai.home = stand;
  c.execution[slot].roamHome = stand;
  geometry.snap(actor, stand);
  if (reserve)
    geometry.reserve(actor, stand, true);
}

ArenaPlacement selectBattleArena(const DecodedRealmBattleInputs &d, const Profile &p,
                                 cs::NativeCreatureGeometry &geometry) {
  const auto &c = p.initial;
  const unsigned wizardCount = unsigned(d.wizardDefs.size());
  const auto dims = c.world.dimensions;
  cs::model::AutonomousCreature probe = c.world.creatures[0];
  for (const auto &[typeId, sp] : p.dynamicSpecies) {
    (void)typeId;
    probe.width = std::max(probe.width, unsigned(sp.nativeType.width));
    probe.height = std::max(probe.height, unsigned(sp.nativeType.height));
  }

  std::vector<cs::model::Cell> candidates;
  auto pushCandidates = [&](const std::vector<cs::model::Cell> &pts, int margin) {
    for (const auto &pt : pts) {
      if (pt.x >= margin && pt.x < dims.x - margin &&
          pt.y >= margin && pt.y < dims.y - margin &&
          pt.z >= 1 && pt.z < dims.z - 1) {
        candidates.push_back(pt);
      }
    }
  };
  bool useExactAuthoredStart = false;
  if (d.stitchedRegion && d.hasAuthoredPlayerStart &&
      d.authoredPlayerStart.x >= 1 && d.authoredPlayerStart.x < dims.x - 1 &&
      d.authoredPlayerStart.y >= 1 && d.authoredPlayerStart.y < dims.y - 1 &&
      d.authoredPlayerStart.z >= 1 && d.authoredPlayerStart.z < dims.z - 1) {
    candidates.push_back(d.authoredPlayerStart);
    useExactAuthoredStart = true;
  }
  if (p.mps) {
    const auto &primary = d.stitchedRegion ? p.mps->wizardAnchors : p.mps->powerPoints;
    const auto &secondary = d.stitchedRegion ? p.mps->powerPoints : p.mps->wizardAnchors;
    pushCandidates(primary, 6);
    pushCandidates(secondary, 6);
    if (candidates.empty()) {
      pushCandidates(primary, 2);
      pushCandidates(secondary, 2);
    }
  }
  candidates.push_back(
      {dims.x / 2, dims.y / 2, std::min(3, std::max(1, dims.z - 2))});

  ArenaPlacement result;
  result.anchor = candidates.front();
  const std::size_t maxArenaCells = wizardCount > 2u ? 480u : 320u;
  const std::size_t minArenaCells =
      std::min(maxArenaCells, std::size_t(d.poolCapacity) * 4 + 16);

  if (useExactAuthoredStart) {
    if (auto stand = findStandNear(geometry, c.world.creatures[0], d.authoredPlayerStart, dims, 4)) {
      auto comp = collectWalkableComponent(geometry, c.world.creatures[0], *stand, dims, 10,
                                           maxArenaCells);
      if (!comp.empty()) {
        result.anchor = *stand;
        result.cells = std::move(comp);
        result.anchorMatchedAuthoredStart = true;
      }
    }
  }
  if (!result.anchorMatchedAuthoredStart) {
    for (const auto &cand : candidates) {
      auto stand = findStandNear(geometry, probe, cand, dims, 8);
      if (!stand)
        continue;
      auto comp = collectWalkableComponent(geometry, probe, *stand, dims, 10, maxArenaCells);
      if (comp.size() > result.cells.size()) {
        result.anchor = *stand;
        result.cells = std::move(comp);
        if (result.cells.size() >= minArenaCells)
          break;
      }
    }
  }
  if (result.cells.empty()) {
    if (auto baseStand = findStandNear(geometry, c.world.creatures[0], result.anchor,
                                       dims, std::max(dims.x, dims.y))) {
      result.anchor = *baseStand;
      result.cells = collectWalkableComponent(geometry, c.world.creatures[0], result.anchor,
                                              dims, 10, maxArenaCells);
    }
  }
  return result;
}

void placeActorNearAnchor(cs::Continuation &c, cs::NativeCreatureGeometry &geometry,
                          const ArenaPlacement &arena, unsigned slot,
                          int offsetX, int offsetY) {
  const auto dims = c.world.dimensions;
  auto &actor = c.world.creatures[slot];
  const cs::model::Cell desired{
      std::clamp(arena.anchor.x + offsetX, 1, std::max(1, dims.x - 2)),
      std::clamp(arena.anchor.y + offsetY, 1, std::max(1, dims.y - 2)), arena.anchor.z};
  std::optional<cs::model::Cell> found;
  int bestScore = 1 << 30;
  for (const auto &cell : arena.cells) {
    if (!geometry.legal(actor, cell) || !geometry.ground(actor, cell))
      continue;
    const int dx = cell.x - desired.x;
    const int dy = cell.y - desired.y;
    const int dz = cell.z - desired.z;
    const int score = dx * dx + dy * dy + dz * dz * 16;
    if (score < bestScore) {
      bestScore = score;
      found = cell;
    }
  }
  if (!found)
    found = findStandNear(geometry, actor, desired, dims, std::max(dims.x, dims.y));
  need(found.has_value(), "realm battle has no legal stand for actor");
  commitActorStand(c, geometry, slot, *found);
}

// Exact Chaos.exe 0x005926f0 -> 0x004f0e70 (Map::AllocateRandomUnusedPoP):
// In Quick Battle / PoP-spawn mode without authored campaign starts, allocate
// a distinct random unused Place of Power for each wizard via simulation PRNG.
bool tryAllocateQuickBattleWizardPoPs(const DecodedRealmBattleInputs &d, const Profile &p,
                                      cs::Continuation &c, cs::NativeCreatureGeometry &geometry,
                                      bool anchorMatchedAuthoredStart) {
  (void)anchorMatchedAuthoredStart;
  const unsigned wizardCount = unsigned(d.wizardDefs.size());
  const auto dims = c.world.dimensions;
  // Exact Chaos.exe 0x00470500:128 -> 0x005926f0 -> 0x004f0e70:
  // In Quick Battle / MP, allocate a distinct random unused Place of Power for
  // every wizard whenever popCount >= wizardCount (regardless of MPS start anchors).
  if (!d.hasQuickBattleRules || !p.mps || p.mps->powerPoints.size() < wizardCount) {
    return false;
  }
  std::vector<game::Pe32PoPSpawnSlot> popSlots;
  popSlots.reserve(p.mps->powerPoints.size());
  for (const auto &pt : p.mps->powerPoints)
    popSlots.push_back({pt.x, pt.y, pt.z, false});
  auto popRng = cs::model::seedRandom(d.stitchedRegionSeed);
  std::vector<cs::model::Cell> chosenStands;
  chosenStands.reserve(wizardCount);
  for (unsigned w = 0; w < wizardCount; ++w) {
    auto &wiz = c.world.creatures[w];
    // Check if the chosen PoP cell itself has TerrainDef+0x94 == 16 (unshifted);
    // stamped powerPoints already point at standZ = g.z + 1, so only bump Z if
    // the cell at the slot coordinate is still a full-height (class 16) slab.
    auto alloc = game::pe32AllocateRandomUnusedPoP(
        popSlots, dims.x, dims.y, /*popBlockClassIs16=*/false,
        [&] { return cs::model::nextRandom(popRng); });
    if (!alloc.allocated)
      return false;
    cs::model::Cell target{alloc.x, alloc.y, alloc.z};
    if (target.z >= 0 && target.z < dims.z) {
      const std::size_t idx =
          (std::size_t(target.z) * std::size_t(dims.y) + std::size_t(target.y)) *
              std::size_t(dims.x) +
          std::size_t(target.x);
      if (idx < c.native.cells.size()) {
        const auto kind = c.native.cells[idx].kind;
        if (kind != 0u && kind < p.native.terrain.size() &&
            p.native.terrain[kind].classification_94 == 16 &&
            target.z + 1 < dims.z) {
          ++target.z;
        }
      }
    }
    auto stand = findStandNear(geometry, wiz, target, dims, 4);
    if (!stand)
      return false;
    chosenStands.push_back(*stand);
  }
  for (unsigned w = 0; w < wizardCount; ++w)
    commitActorStand(c, geometry, w, chosenStands[w]);
  return true;
}

void placeTwoWizardBattleActors(const DecodedRealmBattleInputs &d, cs::Continuation &c,
                                cs::NativeCreatureGeometry &geometry,
                                const ArenaPlacement &arena, bool placedQuickBattlePoPs) {
  const unsigned wizardCount = 2u;
  const unsigned guardCount = unsigned(d.guards.size());
  const auto dims = c.world.dimensions;
  if (placedQuickBattlePoPs) {
    // Wizards already placed at distinct 0x004f0e70 PoP spawns; place guards near their owners.
    std::array<unsigned, 2> guardRank{};
    for (unsigned i = 0; i < guardCount; ++i) {
      const unsigned slot = wizardCount + i;
      const unsigned owner = d.guards[i].owner;
      const unsigned rank = guardRank[owner]++;
      const auto wpos = c.world.creatures[owner].ai.position;
      auto &guardActor = c.world.creatures[slot];
      const cs::model::Cell desired{
          std::clamp(wpos.x + (owner == 0u ? 2 : -2), 1, std::max(1, dims.x - 2)),
          std::clamp(wpos.y + int(rank) * 2 - 1, 1, std::max(1, dims.y - 2)), wpos.z};
      if (auto stand = findStandNear(geometry, guardActor, desired, dims, 8)) {
        commitActorStand(c, geometry, slot, *stand);
      } else {
        placeActorNearAnchor(c, geometry, arena, slot, owner == 0 ? -2 : 2, int(rank) * 3 - 1);
      }
    }
    return;
  } else if (arena.anchorMatchedAuthoredStart) {
    placeActorNearAnchor(c, geometry, arena, 0, 0, 0);
    if (!d.enemyWizardAnchors.empty()) {
      auto &enemy = c.world.creatures[1];
      if (auto enemyStand = findStandNear(geometry, enemy, d.enemyWizardAnchors.front(), dims, 8)) {
        commitActorStand(c, geometry, 1, *enemyStand);
      } else {
        placeActorNearAnchor(c, geometry, arena, 1, 4, 0);
      }
    } else {
      placeActorNearAnchor(c, geometry, arena, 1, 4, 0);
    }
  } else {
    placeActorNearAnchor(c, geometry, arena, 0, -4, 0);
    placeActorNearAnchor(c, geometry, arena, 1, 4, 0);
  }
  std::array<unsigned, 2> guardRank{};
  for (unsigned i = 0; i < guardCount; ++i) {
    const unsigned slot = wizardCount + i;
    const unsigned owner = d.guards[i].owner;
    const unsigned rank = guardRank[owner]++;
    const int offsetX = owner == 0 ? (arena.anchorMatchedAuthoredStart ? 2 : -2) : 2;
    const int offsetY = int(rank) * 3 - 1;
    placeActorNearAnchor(c, geometry, arena, slot, offsetX, offsetY);
  }
}

void placeMultiWizardBattleActors(const DecodedRealmBattleInputs &d, cs::Continuation &c,
                                  cs::NativeCreatureGeometry &geometry,
                                  const ArenaPlacement &arena, bool placedQuickBattlePoPs) {
  const unsigned wizardCount = unsigned(d.wizardDefs.size());
  const unsigned guardCount = unsigned(d.guards.size());
  const auto dims = c.world.dimensions;
  static constexpr std::array<std::pair<int, int>, 8> kWizardOffsets{{
      {-6, 0},
      {6, 0},
      {0, -6},
      {0, 6},
      {-5, -5},
      {5, -5},
      {5, 5},
      {-5, 5},
  }};
  static constexpr std::array<std::pair<int, int>, 8> kGuardBaseOffsets{{
      {-4, 0},
      {4, 0},
      {0, -4},
      {0, 4},
      {-3, -3},
      {3, -3},
      {3, 3},
      {-3, 3},
  }};
  std::array<bool, 8> wizardPlacedAtAnchor{};
  if (placedQuickBattlePoPs) {
    for (unsigned w = 0; w < wizardCount; ++w)
      wizardPlacedAtAnchor[w] = true;
  } else if (arena.anchorMatchedAuthoredStart) {
    placeActorNearAnchor(c, geometry, arena, 0, 0, 0);
    wizardPlacedAtAnchor[0] = true;
    for (unsigned w = 1; w < wizardCount; ++w) {
      bool placed = false;
      if (w - 1u < d.enemyWizardAnchors.size()) {
        auto &enemy = c.world.creatures[w];
        if (auto enemyStand =
                findStandNear(geometry, enemy, d.enemyWizardAnchors[w - 1u], dims, 8)) {
          commitActorStand(c, geometry, w, *enemyStand);
          wizardPlacedAtAnchor[w] = true;
          placed = true;
        }
      }
      if (!placed)
        placeActorNearAnchor(c, geometry, arena, w, kWizardOffsets[w].first, kWizardOffsets[w].second);
    }
  } else {
    for (unsigned w = 0; w < wizardCount; ++w)
      placeActorNearAnchor(c, geometry, arena, w, kWizardOffsets[w].first, kWizardOffsets[w].second);
  }
  std::array<unsigned, 8> guardRank{};
  for (unsigned i = 0; i < guardCount; ++i) {
    const unsigned slot = wizardCount + i;
    const unsigned owner = d.guards[i].owner;
    const unsigned rank = guardRank[owner]++;
    const int spread = rank == 0 ? 0 : (rank % 2 == 1 ? 2 : -2) * int((rank + 1) / 2);
    if (arena.anchorMatchedAuthoredStart && owner > 0u && owner < wizardCount &&
        wizardPlacedAtAnchor[owner]) {
      auto &guardActor = c.world.creatures[slot];
      const auto wpos = c.world.creatures[owner].ai.position;
      const cs::model::Cell desired{
          std::clamp(wpos.x + ((owner == 2u || owner == 3u) ? spread : 2), 1,
                     std::max(1, dims.x - 2)),
          std::clamp(wpos.y + ((owner != 2u && owner != 3u) ? spread : 2), 1,
                     std::max(1, dims.y - 2)),
          wpos.z};
      if (auto guardStand = findStandNear(geometry, guardActor, desired, dims, 8)) {
        commitActorStand(c, geometry, slot, *guardStand);
        continue;
      }
    }
    const int baseX =
        (owner == 0u && arena.anchorMatchedAuthoredStart) ? 2 : kGuardBaseOffsets[owner].first;
    const int baseY =
        (owner == 0u && arena.anchorMatchedAuthoredStart) ? 0 : kGuardBaseOffsets[owner].second;
    const int offsetX = baseX + ((owner == 2u || owner == 3u) ? spread : 0);
    const int offsetY = baseY + ((owner != 2u && owner != 3u) ? spread : 0);
    placeActorNearAnchor(c, geometry, arena, slot, offsetX, offsetY);
  }
}

void placeWizardsGuardsAndPool(const DecodedRealmBattleInputs &d, const Profile &p,
                               cs::Continuation &c, cs::NativeCreatureGeometry &geometry,
                               const ArenaPlacement &arena) {
  const unsigned wizardCount = unsigned(d.wizardDefs.size());
  const unsigned guardCount = unsigned(d.guards.size());
  const bool placedQuickBattlePoPs =
      tryAllocateQuickBattleWizardPoPs(d, p, c, geometry, arena.anchorMatchedAuthoredStart);
  if (wizardCount == 2u) {
    placeTwoWizardBattleActors(d, c, geometry, arena, placedQuickBattlePoPs);
  } else {
    placeMultiWizardBattleActors(d, c, geometry, arena, placedQuickBattlePoPs);
  }
  for (unsigned slot = wizardCount + guardCount; slot < d.poolCapacity; ++slot)
    commitActorStand(c, geometry, slot, arena.anchor, /*reserve=*/false);
}

void initializeEncounterBackend(const DecodedRealmBattleInputs &d, cs::Continuation &c) {
  // Initialize MNMECB01 -> MNMECB02 backend before regional/planner setup.
  c.backend.assign(8 + d.poolCapacity * 31 * 4 + 6 * 4, 0);
  std::copy_n("MNMECB01", 8, c.backend.begin());
  for (unsigned i = 0; i < d.poolCapacity; ++i) {
    const auto pos = 8 + i * 31 * 4;
    const auto hp = c.world.creatures[i].ai.active
                        ? c.world.creatures[i].ai.maximumHealth
                        : 0u;
    for (unsigned j = 0; j < 4; ++j) {
      c.backend[pos + j] = std::uint8_t(hp >> (j * 8));
      c.backend[pos + 4 + j] = std::uint8_t(14u >> (j * 8));
      c.backend[pos + 16 + j] = 255;
    }
  }
  initializeVeterancy(c);
}

void configureNavigationVisibilityAndPlanner(DecodedRealmBattleInputs &d, Profile &p) {
  auto &c = p.initial;
  const unsigned wizardCount = unsigned(d.wizardDefs.size());
  const unsigned guardCount = unsigned(d.guards.size());
  const auto dims = c.world.dimensions;

  cs::prepareNativeContinuation(c, p.native);
  const unsigned mapArea = unsigned(dims.x) * unsigned(dims.y);
  const unsigned regionalCapacity =
      mapArea <= 1600u ? 1024u : (mapArea <= 6400u ? 2048u : 4096u);
  enableRegionalNavigation(p, regionalCapacity);
  enableOwnerVisibility(p);

  // Mirror allied team relations into owner visibility sharing and regional danger sharing.
  if (c.native.ownerVisibility) {
    auto &vis = *c.native.ownerVisibility;
    for (unsigned a = 0; a < wizardCount; ++a) {
      for (unsigned b = 0; b < wizardCount; ++b) {
        if (a != b && c.world.relation[a][b] != 0)
          vis.sharing[a][b] = 1;
      }
    }
    for (auto &actor : c.world.creatures) {
      const unsigned ao = unsigned(actor.ai.owner);
      for (unsigned o = 0; o < 8; ++o) {
        if (c.world.relation[ao][o] && vis.sharing[ao][o])
          actor.ai.visible[o] = 30;
      }
    }
  }
  if (c.native.regionalDanger) {
    auto &shared = c.native.regionalDanger->inputs.shared;
    for (unsigned a = 0; a < wizardCount; ++a) {
      for (unsigned b = 0; b < wizardCount; ++b) {
        if (c.world.relation[a][b] != 0)
          shared[a][b] = 1;
      }
    }
  }

  if (d.aiGuardOwner < 8u && !c.world.human[d.aiGuardOwner]) {
    cs::prepareNativeOwnerPlanner(c, std::move(d.brainModel), d.aiGuardOwner, d.aiGuardSlot, 17);
    c.native.wizards->mixed.emplace();
    c.native.mixedSummonSources.emplace();
    const auto slotCapacity = std::max<std::size_t>(8, c.world.creatures.size());
    auto &generations = c.native.worldSummonGenerations.emplace(slotCapacity, 0u);
    for (unsigned slot = wizardCount + guardCount; slot < d.poolCapacity; ++slot)
      generations.at(slot) = c.generations.at(slot);
  }
}

void configureStrategicAiMapState(const DecodedRealmBattleInputs &d, Profile &p,
                                  const std::vector<cs::model::Cell> &arenaCells) {
  if (!d.enableStrategicAI)
    return;
  auto &c = p.initial;
  const auto dims = c.world.dimensions;
  if (c.native.ownerPlanner)
    cs::prepareNativeMixedAutomaticSources(c, true, true);
  auto &strat = c.native.wizards->strategic;
  strat.enabled = true;
  if (p.mps) {
    for (const auto &pt : p.mps->powerPoints) {
      if (pt.x >= 0 && pt.x < dims.x && pt.y >= 0 && pt.y < dims.y &&
          pt.z >= 0 && pt.z < dims.z && strat.powerPoints.size() < 128) {
        strat.powerPoints.push_back(pt);
        // Populate regionalDanger->inputs.observationPoints with Place of Power
        // cells (Chaos.exe 0x431bf6 / ownerTaskOnSpecialCell) so creatures holding
        // a PoP satisfy !allOffSpecialCells and don't abandon it for Kind-6 attack.
        if (c.native.regionalDanger) {
          auto &obs = c.native.regionalDanger->inputs.observationPoints;
          auto pushObs = [&](const cs::model::Cell &cell) {
            if (obs.size() >= 128)
              return;
            if (std::find(obs.begin(), obs.end(), cell) == obs.end())
              obs.push_back(cell);
          };
          pushObs(pt);
          if (pt.z + 1 < dims.z)
            pushObs({pt.x, pt.y, pt.z + 1});
        }
      }
    }
    if (!d.hasQuickBattleRules) {
      unsigned idx = 0;
      for (const auto &art : p.mps->artifacts) {
        if (art.x >= 0 && art.x < dims.x && art.y >= 0 && art.y < dims.y &&
            art.z >= 0 && art.z < dims.z && strat.items.size() < 128) {
          cs::NativeMapItem item;
          item.position = art;
          item.active = true;
          item.kind = (idx % 2 == 0) ? cs::NativeMapItemKind::manaShard
                                     : cs::NativeMapItemKind::ingredient;
          item.itemId = idx % 21u;
          item.magnitude = 30u;
          strat.items.push_back(item);
          ++idx;
        }
      }
    }
  }
  // Ensure at least one nearby collectible mana shard & ingredient inside the arena
  // if the section MPS has no artifacts near the battle arena.
  if (strat.items.empty() && !d.hasQuickBattleRules && arenaCells.size() >= 6) {
    cs::NativeMapItem shard;
    shard.position = arenaCells[arenaCells.size() / 3];
    shard.active = true;
    shard.kind = cs::NativeMapItemKind::manaShard;
    shard.magnitude = 35u;
    strat.items.push_back(shard);

    cs::NativeMapItem ing;
    ing.position = arenaCells[(arenaCells.size() * 2) / 3];
    ing.active = true;
    ing.kind = cs::NativeMapItemKind::ingredient;
    ing.itemId = 1u; // Cure / Fireball / Raise Dead ingredient
    ing.magnitude = 1u;
    strat.items.push_back(ing);
  }
}

void resolveQuickBattleDoorWallAnims(Profile &p) {
  // Exact Chaos.exe 0x004f0011..0x004f0103 (Map::DeployQuickBattleArtefacts G04):
  // Probe 4 cardinal neighbors (0x5e4380) around objectId == 0x32 markers for
  // flags_b0 & 0x10 wall pairs on z and z+1, selecting doors.ani sequence (+8 for 0xc9..0xcc).
  const auto dims = p.initial.world.dimensions;
  if (!p.mps || p.mps->doorWallMarkers.empty() || p.native.terrain.empty() ||
      dims.x <= 0 || dims.y <= 0 || dims.z <= 0) {
    return;
  }
  constexpr int kCardDx[4] = {0, 1, 0, -1};
  constexpr int kCardDy[4] = {-1, 0, 1, 0};
  for (const auto &marker : p.mps->doorWallMarkers) {
    if (marker.x < 0 || marker.x >= dims.x || marker.y < 0 || marker.y >= dims.y ||
        marker.z < 0 || marker.z + 1 >= dims.z) {
      continue;
    }
    std::array<bool, 4> wallPairs{};
    std::array<std::uint16_t, 4> upperTiles{};
    for (std::size_t dir = 0u; dir < 4u; ++dir) {
      const int nx = (marker.x + kCardDx[dir] + dims.x) % dims.x;
      const int ny = (marker.y + kCardDy[dir] + dims.y) % dims.y;
      const std::size_t idx0 =
          (std::size_t(marker.z) * std::size_t(dims.y) + std::size_t(ny)) *
              std::size_t(dims.x) +
          std::size_t(nx);
      const std::size_t idx1 =
          (std::size_t(marker.z + 1) * std::size_t(dims.y) + std::size_t(ny)) *
              std::size_t(dims.x) +
          std::size_t(nx);
      if (idx0 >= p.initial.native.cells.size() || idx1 >= p.initial.native.cells.size())
        continue;
      const std::uint16_t k0 = p.initial.native.cells[idx0].kind;
      const std::uint16_t k1 = p.initial.native.cells[idx1].kind;
      upperTiles[dir] = k1;
      if (k0 < p.native.terrain.size() && k1 < p.native.terrain.size() &&
          (p.native.terrain[k0].flags_b0 & 0x10u) != 0u &&
          (p.native.terrain[k1].flags_b0 & 0x10u) != 0u) {
        wallPairs[dir] = true;
      }
    }
    if (const auto seq = game::pe32SelectQuickBattleDoorWallAnimSequence(wallPairs, upperTiles)) {
      p.mps->doorWallAnims.push_back({marker, *seq});
    }
  }
}

void deployQuickBattleArtefacts(const DecodedRealmBattleInputs &d, Profile &p,
                                const std::vector<cs::model::Cell> &arenaCells) {
  // Exact Chaos.exe 0x004eff00 Map::DeployQuickBattleArtefacts:
  // When Quick-Battle / Multiplayer placement rules are provided, deploy weighted
  // WorldObjects (objects.cfg 0..96 Weighting) across kind==6 candidate anchors plus
  // Mana Sprite (0x13 = 19) backfill up to quickBattleManaSprites.
  if (!d.hasQuickBattleRules ||
      (d.quickBattleArtefacts.value_or(0u) == 0u && d.quickBattleManaSprites.value_or(0u) == 0u)) {
    return;
  }
  const auto dims = p.initial.world.dimensions;
  std::vector<cs::model::Cell> candidates;
  auto pushInBounds = [&](const cs::model::Cell &cell) {
    if (cell.x < 0 || cell.x >= dims.x || cell.y < 0 || cell.y >= dims.y ||
        cell.z < 0 || cell.z >= dims.z) {
      return;
    }
    // Exact Chaos.exe 0x004effdf (GAP-1K-14): skip solid tiles with classification_94 == 0x10.
    const std::size_t idx =
        (std::size_t(cell.z) * std::size_t(dims.y) + std::size_t(cell.y)) *
            std::size_t(dims.x) +
        std::size_t(cell.x);
    if (idx < p.initial.native.cells.size()) {
      const unsigned kind = p.initial.native.cells[idx].kind;
      if (kind != 0u && kind < p.native.terrain.size() &&
          p.native.terrain[kind].classification_94 == 0x10) {
        return;
      }
    }
    candidates.push_back(cell);
  };
  if (p.mps) {
    for (const auto &k6 : p.mps->kind6ArtifactAnchors)
      pushInBounds(k6);
    if (candidates.empty()) {
      for (const auto &art : p.mps->artifacts)
        pushInBounds(art);
    }
  }
  if (candidates.empty() && !arenaCells.empty()) {
    const std::size_t desired = std::min<std::size_t>(
        arenaCells.size(),
        std::size_t(d.quickBattleArtefacts.value_or(0u)) +
            std::size_t(d.quickBattleManaSprites.value_or(0u)));
    const std::size_t stride =
        std::max<std::size_t>(1u, arenaCells.size() / std::max<std::size_t>(1u, desired));
    for (std::size_t i = 0u; i < arenaCells.size() && candidates.size() < desired; i += stride)
      pushInBounds(arenaCells[i]);
  }
  if (candidates.empty())
    return;

  auto qbRng = cs::model::seedRandom(d.stitchedRegionSeed);
  const auto deployed = game::pe32DeployQuickBattleArtefacts(
      p.artifactCatalog,
      candidates.size(),
      d.quickBattleArtefacts.value_or(0u),
      d.quickBattleManaSprites.value_or(0u),
      [&]() { return cs::model::nextRandom(qbRng); });
  p.initial.native.manaSpriteRespawnCells.clear();
  p.initial.native.activeManaSpriteCount = 0u;
  for (const auto &cell : candidates) {
    if (p.initial.native.manaSpriteRespawnCells.size() >= 512u)
      break;
    p.initial.native.manaSpriteRespawnCells.push_back(cell);
  }
  for (const auto &item : deployed.placements) {
    if (p.initial.native.worldObjects.size() >= 128u || item.candidateIndex >= candidates.size())
      break;
    const auto *spec = p.artifactCatalog.find(item.objectId);
    cs::NativeWorldObject obj;
    obj.active = true;
    obj.objectType = item.objectId;
    if (item.objectId <= 6u && item.objectId != 5u) {
      obj.category = cs::NativeWorldObjectKind::food;
      obj.magnitude = spec && spec->healthRestore > 0 ? unsigned(spec->healthRestore) : 40u;
    } else if (item.objectId == 50u) {
      obj.category = cs::NativeWorldObjectKind::chest;
      obj.magnitude = 0u;
    } else {
      obj.category = cs::NativeWorldObjectKind::manaArtifact;
      if (spec && spec->manaRestore > 0)
        obj.magnitude = unsigned(spec->manaRestore);
      else if (spec && spec->initialCharges > 0u)
        obj.magnitude = spec->initialCharges;
      else
        obj.magnitude = 1u;
      if (item.objectId == 19u)
        ++p.initial.native.activeManaSpriteCount;
    }
    obj.position = candidates[item.candidateIndex];
    encounter::addWorldObject(p.initial, obj);
  }
}

} // namespace

void populateWizardsAndSpellbooks(DecodedRealmBattleInputs &d, Profile &p) {
  auto &c = p.initial;
  initializePoolAndRelations(d, c);
  auto &ws = c.native.wizards.emplace();
  initializeWizardSpellCatalog(d, p, ws);
  populateWizardActorsAndControllers(d, p, c, ws);
  populateGuardsAndSummonPool(d, p, c);
}

void placeActorsAndFinalizeBattle(DecodedRealmBattleInputs &d, Profile &p) {
  auto &c = p.initial;
  cs::NativeCreatureGeometry geometry(c, p.native);
  const auto arena = selectBattleArena(d, p, geometry);
  placeWizardsGuardsAndPool(d, p, c, geometry, arena);
  initializeEncounterBackend(d, c);
  configureNavigationVisibilityAndPlanner(d, p);
  configureStrategicAiMapState(d, p, arena.cells);
  resolveQuickBattleDoorWallAnims(p);
  deployQuickBattleArtefacts(d, p, arena.cells);
  cs::updateNativeWorldPlannerSources(c);
  cs::validate(c);
}

} // namespace mnm::encounter::detail
