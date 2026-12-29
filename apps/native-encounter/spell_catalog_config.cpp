#include "spell_catalog_internal.hpp"
#include "../../game/simulation/pe32_ai_loadout_deploy.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <sstream>
#include <stdexcept>

namespace mnm::encounter {
using namespace spell_detail;
namespace {

int parseInt(const std::string &text, int fallback = 0) {
  const auto first = text.find_first_not_of(" \t\r\n");
  if (first == std::string::npos)
    return fallback;
  const auto last = text.find_last_not_of(" \t\r\n");
  const auto trimmed = text.substr(first, last - first + 1);
  int value = fallback;
  const auto res = std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), value);
  return (res.ec == std::errc{} && res.ptr == trimmed.data() + trimmed.size())
             ? value
             : fallback;
}

int cfgInt(const assets::Config &cfg, const std::string &section,
           const char *key, int fallback = 0) {
  const auto *v = cfg.find(section, key);
  return v ? parseInt(*v, fallback) : fallback;
}

double cfgDouble(const assets::Config &cfg, const std::string &section,
                 const char *key, double fallback = 1.0) {
  const auto *v = cfg.find(section, key);
  if (!v)
    return fallback;
  const auto first = v->find_first_not_of(" \t\r\n");
  if (first == std::string::npos)
    return fallback;
  const auto last = v->find_last_not_of(" \t\r\n");
  const std::string trimmed = v->substr(first, last - first + 1);
  char *endPtr = nullptr;
  const double parsed = std::strtod(trimmed.c_str(), &endPtr);
  if (endPtr == trimmed.c_str() || !std::isfinite(parsed))
    return fallback;
  return parsed;
}

bool cfgBool(const assets::Config &cfg, const std::string &section,
             const char *key, bool fallback = false) {
  const auto *v = cfg.find(section, key);
  if (!v)
    return fallback;
  std::string s = *v;
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char ch) { return char(std::toupper(ch)); });
  return s.find("TRUE") != std::string::npos;
}

unsigned parseLofType(const assets::Config &cfg, const std::string &section) {
  const auto *v = cfg.find(section, "LOFType");
  if (!v)
    return 0u;
  if (v->find("LOF_THROWCAST") != std::string::npos)
    return 6u;
  if (v->find("LOF_STRAIGHTCAST") != std::string::npos)
    return 7u;
  if (v->find("LOF_PARTICLE") != std::string::npos)
    return 30u;
  return 0u;
}

} // namespace

void loadProfileSpellCfg(const assets::Config &spellsCfg, Profile &profile) {
  for (unsigned i = 0; i < 104u; ++i) {
    const std::string sec = "SPELL_" + std::to_string(i);
    auto &entry = profile.spellCfg[i];
    entry.loaded = true;
    // Exact Chaos.exe SpellTable::Load clamps:
    //   Data1 in [0, 9999] (0x57afc8..0x57b009), AI_Adjustment >= 0.0 (0x57af6c..0x57af91).
    entry.data1 = std::clamp(
        cfgInt(spellsCfg, sec, "Data1", pe32SpellDescriptor(i).defaultData1), 0, 9999);
    entry.data2 = std::clamp(cfgInt(spellsCfg, sec, "Data2", 0), 0, 9999);
    entry.data3 = std::clamp(cfgInt(spellsCfg, sec, "Data3", 0), 0, 9999);
    entry.lofType = parseLofType(spellsCfg, sec);
    entry.aiAdjustment = std::max(0.0, cfgDouble(spellsCfg, sec, "AI_Adjustment", 1.0));
  }
  // Exact Chaos.exe 0x006c007d (default_scalar in 0x0050585e / 0x00511991) is
  // SPELL_84 (Ornithopter) Data1 (400 in spells.cfg), governing non-flyer airborne speed.
  if (profile.spellCfg[84].data1 > 0) {
    profile.native.defaultScalar = unsigned(profile.spellCfg[84].data1);
    for (auto &t : profile.native.types)
      t.scalar.default_scalar = profile.native.defaultScalar;
  }
}

void loadSpellCatalogMetadata(const assets::Config &spellsCfg,
                              const assets::Config &chaosCfg,
                              const assets::Config &mitemsCfg,
                              cs::NativeWizardState &state) {
  // Parse chaos.cfg EffectRadius = count, SMALL, MEDIUM, LARGE
  std::array<unsigned, 3> radii{{3u, 5u, 7u}};
  if (const auto *radStr = chaosCfg.find("GLOBAL_OPTIONS", "EffectRadius")) {
    std::istringstream in(*radStr);
    std::string tok;
    std::vector<int> vals;
    while (std::getline(in, tok, ','))
      vals.push_back(parseInt(tok, 3));
    if (vals.size() >= 4) {
      radii[0] = unsigned(std::clamp(vals[1], 1, 16));
      radii[1] = unsigned(std::clamp(vals[2], 1, 16));
      radii[2] = unsigned(std::clamp(vals[3], 1, 16));
    }
  }

  state.spellMeta.assign(104, {});
  for (unsigned i = 0; i < 104; ++i) {
    const std::string sec = "SPELL_" + std::to_string(i);
    auto &meta = state.spellMeta[i];
    // Exact Chaos.exe SpellTable::Load (0x0057a550) clamps & AllowedTargets switch:
    //   Damage in [0, 255] (0x57ac4d..0x57ac8e), SpellStrength in [0, 500] (0x57a7bb..0x57a7fc),
    //   AllowedTargets 14-entry bitmask switch (0x57a9e1..0x57aac7 / 0x57b608),
    //   BalanceAmount in [0, 100] (0x57adbd..0x57adfc).
    meta.damage = std::clamp(cfgInt(spellsCfg, sec, "Damage", 0), 0, 255);
    meta.strength = std::clamp(cfgInt(spellsCfg, sec, "SpellStrength", 0), 0, 500);
    meta.data1 = std::max(0, cfgInt(spellsCfg, sec, "Data1", 0));
    if (spellsCfg.find(sec, "AllowedTargets") != nullptr) {
      meta.allowedTargets = pe32DecodeAllowedTargetsMask(
          cfgInt(spellsCfg, sec, "AllowedTargets", 0));
    } else {
      meta.allowedTargets = 0u;
    }
    meta.balanceAmount = unsigned(std::clamp(cfgInt(spellsCfg, sec, "BalanceAmount", 0), 0, 100));
    meta.checkMR = cfgBool(spellsCfg, sec, "DoMRCheck", false);
    meta.checkIT = cfgBool(spellsCfg, sec, "DoITCheck", false);
    meta.checkBR = cfgBool(spellsCfg, sec, "DoBRCheck", false);
    if (const auto *rad = spellsCfg.find(sec, "Radius")) {
      if (rad->find("LARGE") != std::string::npos)
        meta.radius = radii[2];
      else if (rad->find("MEDIUM") != std::string::npos)
        meta.radius = radii[1];
      else
        meta.radius = radii[0];
    }
    if (const auto *align = spellsCfg.find(sec, "Alignment")) {
      if (align->find("LAW") != std::string::npos)
        meta.alignment = 0;
      else if (align->find("CHAOS") != std::string::npos)
        meta.alignment = 2;
      else
        meta.alignment = 1;
    }
    if (i < state.admission.spells.size()) {
      state.admission.spells[i].resourceMode = meta.alignment;
      state.admission.spells[i].resourceDelta = meta.balanceAmount;
      if (const auto *lof = spellsCfg.find(sec, "LOFType")) {
        if (lof->find("STRAIGHTCAST") != std::string::npos)
          state.admission.spells[i].travelKind = 1;
        else if (lof->find("THROWCAST") != std::string::npos)
          state.admission.spells[i].travelKind = 2;
        else if (lof->find("PARTICLE") != std::string::npos)
          state.admission.spells[i].travelKind = 3;
        else
          state.admission.spells[i].travelKind = 0;
      }
    }
  }

  // Parse mitems.cfg across PE32's full 25-slot [Item_0..Item_24] table (0x00574c70):
  //   - G03 (0x00574dbe): missing or empty LawSpell/NeutralSpell/ChaosSpell preserves slot
  //     (initialized to NO_SPELL sentinel 92 rather than 0).
  //   - G04..G06 (0x00574dd5): parsed values <= -1 or >= 92 map to 92 (NO_SPELL).
  //   - SelectionWeight (0x00575007) clamped to [0, 100] (1,490 clamped total weight).
  constexpr unsigned kPe32MitemSlots = 25u;
  constexpr unsigned kPe32NoSpell = 92u;
  std::array<std::array<unsigned, 3>, kPe32MitemSlots> mitemSpellTable{};
  for (auto &row : mitemSpellTable)
    row.fill(kPe32NoSpell);
  static constexpr std::array<const char *, 3> kMitemSpellKeys = {
      "LawSpell", "NeutralSpell", "ChaosSpell"};
  for (unsigned i = 0; i < kPe32MitemSlots; ++i) {
    const std::string sec = "Item_" + std::to_string(i);
    for (unsigned a = 0; a < 3u; ++a) {
      const auto *raw = mitemsCfg.find(sec, kMitemSpellKeys[a]);
      if (!raw)
        continue;
      std::size_t first = raw->find_first_not_of(" \t\r\n");
      if (first == std::string::npos)
        continue;
      try {
        const int v = std::stoi(raw->substr(first));
        mitemSpellTable[i][a] =
            (v <= -1 || v >= static_cast<int>(kPe32NoSpell))
                ? kPe32NoSpell
                : static_cast<unsigned>(v);
      } catch (...) {
        mitemSpellTable[i][a] = 0u;
      }
    }
  }
  state.ingredientRecipes.assign(21, {});
  for (unsigned i = 0; i < 21; ++i) {
    const std::string sec = "Item_" + std::to_string(i);
    auto &r = state.ingredientRecipes[i];
    r.spell[0] = mitemSpellTable[i][0];
    r.spell[1] = mitemSpellTable[i][1];
    r.spell[2] = mitemSpellTable[i][2];
    r.weight = unsigned(std::clamp(cfgInt(mitemsCfg, sec, "SelectionWeight", 50), 0, 100));
  }

  // Parse chaos.cfg [MANA_SYSTEM] (0x004e59c0..0x004e5fe5, clamped [1, 100]) & [GLOBAL_OPTIONS] AlignDrift.
  state.economy.originalRules = true;
  state.economy.manaGenerationPercent =
      unsigned(std::clamp(cfgInt(chaosCfg, "MANA_SYSTEM", "ManaGeneration", 20), 1, 100));
  state.economy.manaRecoveryDelay =
      unsigned(std::clamp(cfgInt(chaosCfg, "MANA_SYSTEM", "ManaRecoveryDelay", 30), 1, 100));
  state.economy.manaRecovery =
      unsigned(std::clamp(cfgInt(chaosCfg, "MANA_SYSTEM", "ManaRecovery", 1), 1, 100));
  state.economy.healthReductionPercent = 0u;
  state.economy.alignDrift =
      unsigned(std::clamp(cfgInt(chaosCfg, "GLOBAL_OPTIONS", "AlignDrift", 128), 0, 10000));
}

game::Pe32AiLoadoutCatalog buildPe32AiLoadoutCatalog(
    const Profile &profile, const cs::NativeWizardState &state) {
  game::Pe32AiLoadoutCatalog cat;
  const std::size_t spellCount = std::min<std::size_t>(cat.spells.size(), 104u);
  for (std::size_t i = 0u; i < spellCount; ++i) {
    auto &s = cat.spells[i];
    if (i < state.admission.spells.size())
      s.manaCost = state.admission.spells[i].cost;
    if (i < state.spellMeta.size())
      s.damage = static_cast<std::uint32_t>(std::max(0, state.spellMeta[i].damage));
    if (profile.native.hasSpellAiWeights) {
      // Exact kPe32SpellAiWeightKeys indices: [3]=AI_OffensivePowerUp (+0x295),
      // [4]=AI_DefensivePowerUp (+0x299).
      s.aiOffensivePowerUp = profile.native.spellAiWeights[i][3] != 0;
      s.aiDefensivePowerUp = profile.native.spellAiWeights[i][4] != 0;
    }
  }
  if (profile.spellCfg[46].loaded && profile.spellCfg[46].data1 > 0)
    cat.gorgonShatterDamageThreshold = static_cast<std::uint32_t>(profile.spellCfg[46].data1);

  for (std::size_t sp = 0u; sp < cat.creatures.size(); ++sp) {
    auto &c = cat.creatures[sp];
    const auto &nt = profile.native.types[sp];
    c.canFly = nt.canFly;
    c.hasRanged = nt.rangedSpell != 0u;
    if (const auto it = profile.dynamicSpecies.find(static_cast<unsigned>(sp));
        it != profile.dynamicSpecies.end()) {
      c.canFly = c.canFly || it->second.canFly;
      c.hasRanged = c.hasRanged || it->second.fireRange > 0 || it->second.rangedSpell != 0u;
      c.roleFlags = it->second.aiRoleFlags;
    }
  }

  for (std::size_t item = 0u; item < cat.recipes.size() && item < state.ingredientRecipes.size();
       ++item) {
    for (std::size_t align = 0u; align < 3u; ++align) {
      const unsigned sp = state.ingredientRecipes[item].spell[align];
      cat.recipes[item][align] = static_cast<std::uint8_t>(std::min(sp, 255u));
    }
  }
  return cat;
}

void initializeWizardSpellbook(
    cs::NativeWizardController &controller,
    const assets::WizardDefinition &wzd,
    const std::vector<cs::NativeIngredientRecipe> &recipes,
    const std::vector<unsigned> &innateSpells,
    const std::vector<unsigned> &grantIngredients,
    const std::optional<std::array<unsigned, 3>> &overrideTalismans,
    bool includeWzdStartSpells,
    const Pe32AiLoadoutOptimizeOptions *aiLoadoutOpt,
    bool includeWzdStartMagicItems) {
  auto &sb = controller.spellbook;
  sb = cs::NativeWizardSpellbook{};
  sb.enabled = true;
  if (overrideTalismans) {
    sb.talismanCounts = *overrideTalismans;
  } else {
    // Exact Chaos.exe Wizard::Reset (0x00590a19..0x00590a25): omitted startTalismans_*
    // default to 0 (all retail _start*.wzd files specify explicit counts; rival AI .wzd
    // files omit them).
    sb.talismanCounts[0] =
        unsigned(std::clamp(wzd.stats.startTalismansLaw.value_or(0), 0, 21));
    sb.talismanCounts[1] =
        unsigned(std::clamp(wzd.stats.startTalismansNeutral.value_or(0), 0, 21));
    sb.talismanCounts[2] =
        unsigned(std::clamp(wzd.stats.startTalismansChaos.value_or(0), 0, 21));
  }
  // Exact Chaos.exe Wizard::Reset (0x005909eb..0x005909fb) + Wizard::Load non-zero
  // overwrite guard (0x00590e1a..0x00590f1e): omitted or 0 ControlLimit keeps default
  // 25 (e.g. _startGREEK.wzd, _startMEDIEVAL.wzd, Celtic82/84.wzd).
  const int rawControlLimit =
      (wzd.stats.controlLimit && *wzd.stats.controlLimit != 0)
          ? *wzd.stats.controlLimit
          : 25;
  sb.controlLimit = unsigned(std::clamp(rawControlLimit, 1, 40));
  sb.magicResistance =
      unsigned(std::clamp(wzd.stats.magicResistance.value_or(50), 0, 1000));
  sb.intelligence =
      unsigned(std::clamp(wzd.stats.intelligence.value_or(25), 0, 1000));
  const auto persDefaults = game::canonicalPe32PersonalityDefaults();
  sb.aggressiveAttack = wzd.stats.aggressiveAttack.value_or(persDefaults.aggressiveAttack);
  sb.cautiousAttack = wzd.stats.cautiousAttack.value_or(persDefaults.cautiousAttack);
  sb.occupyPowerPoint = wzd.stats.occupyPowerPoint.value_or(persDefaults.occupyPowerPoint);
  sb.collectMana = wzd.stats.collectMana.value_or(persDefaults.collectMana);
  sb.evadeDetection = wzd.stats.evadeDetection.value_or(persDefaults.evadeDetection);
  sb.scout = wzd.stats.scout.value_or(persDefaults.scout);
  sb.retreat = wzd.stats.retreat.value_or(persDefaults.retreat);
  sb.collectFood = wzd.stats.collectFood.value_or(persDefaults.collectFood);
  sb.protectWizard = wzd.stats.protectWizard.value_or(persDefaults.protectWizard);

  for (unsigned sp : innateSpells)
    if (sp < 104 && cs::isCatalogSpell(sp))
      sb.innateSpells[sp] = true;
  if (includeWzdStartSpells) {
    for (const auto &[sp, present] : wzd.startSpells)
      if (present && sp < 104 && cs::isCatalogSpell(sp))
        sb.innateSpells[sp] = true;
  }

  if (includeWzdStartMagicItems) {
    for (const auto &[id, present] : wzd.startMagicItems)
      if (present && id < 21)
        sb.ingredients[id] = std::min(99u, sb.ingredients[id] + 1u);
  }
  for (unsigned id : grantIngredients)
    if (id < 21)
      sb.ingredients[id] = std::min(99u, sb.ingredients[id] + 1u);

  std::array<unsigned, 3> nextSlot{};
  std::array<unsigned, 21> remaining = sb.ingredients;
  if (includeWzdStartSpells && !wzd.startSpells.empty()) {
    for (unsigned align = 0; align < 3; ++align) {
      for (unsigned item = 0; item < 21 && nextSlot[align] < sb.talismanCounts[align];
           ++item) {
        if (remaining[item] == 0)
          continue;
        const unsigned sp = item < recipes.size() ? recipes[item].spell[align] : 0u;
        const auto it = wzd.startSpells.find(sp);
        if (sp == 0 || it == wzd.startSpells.end() || !it->second || !cs::isCatalogSpell(sp))
          continue;
        sb.assignments[align * 21u + nextSlot[align]++] = int(item);
        --remaining[item];
      }
    }
  }
  if (aiLoadoutOpt && aiLoadoutOpt->enabled && aiLoadoutOpt->catalog) {
    // Exact Chaos.exe 0x00579D30 / 0x00579F70 AI wizard talisman-ingredient
    // trial scorer over remaining unslotted ingredients and open talisman slots.
    // Uses a local pre-match R250 stream (0x006574C8) so battle R250 is untouched.
    std::vector<std::int32_t> remainingItems;
    for (unsigned item = 0; item < 21u && remainingItems.size() < game::kPe32AiLoadoutMaxOwnedItems;
         ++item) {
      for (unsigned q = 0;
           q < remaining[item] && remainingItems.size() < game::kPe32AiLoadoutMaxOwnedItems; ++q) {
        remainingItems.push_back(static_cast<std::int32_t>(item));
      }
    }
    const std::array<std::uint32_t, 3> openTalismans{{
        sb.talismanCounts[0] > nextSlot[0] ? (sb.talismanCounts[0] - nextSlot[0]) : 0u,
        sb.talismanCounts[1] > nextSlot[1] ? (sb.talismanCounts[1] - nextSlot[1]) : 0u,
        sb.talismanCounts[2] > nextSlot[2] ? (sb.talismanCounts[2] - nextSlot[2]) : 0u,
    }};
    const std::uint32_t totalOpen = openTalismans[0] + openTalismans[1] + openTalismans[2];
    if (!remainingItems.empty() && totalOpen > 0u) {
      auto rng = reconstruction::combat::seedRandom(aiLoadoutOpt->seed);
      const auto best = game::pe32OptimizeAiWizardLoadout(
          remainingItems, openTalismans, aiLoadoutOpt->maxMana, *aiLoadoutOpt->catalog,
          std::max(1u, aiLoadoutOpt->trials),
          [&]() { return reconstruction::combat::nextRandom(rng); });
      for (const auto &[itemId, align] : best.pairings) {
        if (itemId < 0 || itemId >= 21 || align >= 3u)
          continue;
        const unsigned item = static_cast<unsigned>(itemId);
        if (remaining[item] == 0u || nextSlot[align] >= sb.talismanCounts[align])
          continue;
        const unsigned sp = item < recipes.size() ? recipes[item].spell[align] : 0u;
        if (sp == 0u || !cs::isCatalogSpell(sp))
          continue;
        sb.assignments[align * 21u + nextSlot[align]++] = itemId;
        --remaining[item];
      }
    }
  }
  for (unsigned align = 0; align < 3; ++align) {
    for (unsigned item = 0; item < 21 && nextSlot[align] < sb.talismanCounts[align];
         ++item) {
      while (remaining[item] > 0 && nextSlot[align] < sb.talismanCounts[align]) {
        const unsigned sp = item < recipes.size() ? recipes[item].spell[align] : 0u;
        if (sp == 0 || !cs::isCatalogSpell(sp))
          break;
        sb.assignments[align * 21u + nextSlot[align]++] = int(item);
        --remaining[item];
        break;
      }
    }
  }
  cs::recomputeWizardSpellbook(controller, recipes);
}

void applySpellAlignmentBalance(cs::NativeWizardState &state, unsigned actor,
                                unsigned spell) {
  auto it = std::find_if(state.controllers.begin(), state.controllers.end(),
                         [actor](const auto &v) { return v.actor == actor; });
  if (it == state.controllers.end() || !it->spellbook.enabled)
    return;
  const auto &meta = spellMetaFor(state, spell);
  if (meta.alignment == 0)
    it->spellbook.alignmentBalance =
        std::min(1000, it->spellbook.alignmentBalance + int(meta.balanceAmount));
  else if (meta.alignment == 2)
    it->spellbook.alignmentBalance =
        std::max(-1000, it->spellbook.alignmentBalance - int(meta.balanceAmount));
}

} // namespace mnm::encounter
