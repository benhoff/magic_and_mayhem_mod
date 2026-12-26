#include "encounter_scene.hpp"
#include "../../game/simulation/pe32_ballistic_solver.hpp"
#include "../../assets/effect_animation_catalog.hpp"
#include "../../assets/palette_lighting.hpp"
#include "../../assets/sprite_loader.hpp"
#include "../../reconstruction/animation/no_cd.hpp"
#include "../../reconstruction/rendering/effect_animation_selection.hpp"
#include <algorithm>
#include <cctype>
#include <map>
#include <stdexcept>
#include <tuple>

namespace mnm::scene {
namespace {

bool isEffectAnimationRegistered(const NativeSceneSourceBindings &bindings,
                                 const assets::ResourceId &wanted) {
  return std::any_of(
      bindings.animations.begin(), bindings.animations.end(),
      [&](const assets::ResourceId &id) {
        return id.kind == wanted.kind && id.name == wanted.name;
      });
}

void populateEffectAniCycleFrames(
    NativeSceneSourceBindings::EffectAniVisual &vis,
    const std::vector<assets::AnimationRecord> &records) {
  vis.cycleFrames.clear();
  vis.cycleFrames.reserve(vis.cycleStates.size());
  for (const auto &st : vis.cycleStates) {
    if (!st.forward.displayedRecord.has_value() ||
        *st.forward.displayedRecord >= records.size()) {
      vis.cycleFrames.clear();
      return;
    }
    const auto &disp = records[*st.forward.displayedRecord];
    if (disp.opcode != 0u || disp.argument < 0) {
      vis.cycleFrames.clear();
      return;
    }
    vis.cycleFrames.push_back(
        {static_cast<std::uint32_t>(disp.argument),
         reconstruction::spriteOffset(disp, 1u, 0u)});
  }
}

} // namespace

void EncounterScene::loadEncryptedBundleAndChaosConfig(
    const assets::AssetStore &store) {
  auto bundleRes = assets::loadEncryptedGameDataBundle(store);
  if (const auto *bundle = std::get_if<assets::EncryptedGameDataBundle>(&bundleRes)) {
    if (!bundle->printFx.programs.empty())
      printFxCatalog_ = bundle->printFx;
    colorLutConfig_ = render::colorLutConfigFromCatalog(bundle->colorTables);
    effectTypeCatalog_ = bundle->effects;
    if (14u < effectTypeCatalog_.effects.size())
      bindings_.fireClippedToHeight = effectTypeCatalog_.effects[14u].clippedToHeight;
    objectCatalog_ = bundle->objects;
    if (!encounterProfile_ && !objectCatalog_.objects.empty())
      artifactCatalog_ = game::buildArtifactCatalog(objectCatalog_);
  }
  auto chaosFile = store.open("CFG/Encrypted/chaos.cfg");
  if (auto *file = std::get_if<std::unique_ptr<assets::AssetFile>>(&chaosFile);
      file && *file) {
    auto raw = assets::readWhole(**file, 1024 * 1024);
    if (auto *bytes = std::get_if<std::vector<std::uint8_t>>(&raw)) {
      auto packed = assets::decodePackedContainer(*bytes);
      if (const auto *container = std::get_if<assets::PackedContainer>(&packed)) {
        const std::string_view iniText(
            reinterpret_cast<const char *>(container->decoded.data()),
            container->decoded.size());
        pe32VfxConfig_ = render::parsePe32VfxConfigFromChaosCfg(iniText);
        pe32LightConfig_ = render::parsePe32LightConfigFromChaosCfg(iniText);
        pe32SelectTolerance_ = render::pe32ParseSelectToleranceFromChaosCfg(
            iniText, render::kPe32RetailSelectTolerance);
      }
    }
  }
  {
    auto cfgFile = store.open("CFG/Encrypted/chaos.cfg");
    if (auto *file = std::get_if<std::unique_ptr<assets::AssetFile>>(&cfgFile);
        file && *file) {
      auto lightFields = assets::loadPaletteLightingFields(**file);
      if (const auto *fields = std::get_if<assets::PaletteLightingFields>(&lightFields)) {
        manifest_.shading = reconstruction::applyPaletteLighting(
            manifest_.shading, {fields->lightCurve, fields->colourFactor,
                                fields->lightPower, fields->colourPower});
      }
    }
  }
  {
    auto prefFile = store.open("CFG/prefs.cfg");
    if (auto *file = std::get_if<std::unique_ptr<assets::AssetFile>>(&prefFile);
        file && *file) {
      auto prefFields = assets::loadTerrainPalettePreference(**file);
      if (const auto *fields = std::get_if<assets::TerrainPalettePreference>(&prefFields)) {
        auto updated = reconstruction::applyTerrainPalettePreference(
            manifest_.shading, fields->lightLevels);
        if (updated.count >= 16u && updated.count <= 256u &&
            (updated.count & (updated.count - 1u)) == 0u) {
          manifest_.shading = updated;
        }
      }
    }
  }
}

void EncounterScene::bindCreatureProjectileVisuals(
    const assets::EffectAnimationCatalog &effectCatalog,
    const std::vector<std::shared_ptr<const assets::Animation>> &sharedAnims) {
  for (unsigned spell : {93u, 94u, 95u, 96u, 97u, 98u, 99u, 100u, 101u, 102u}) {
    const unsigned lookupSpell = (spell == 100u) ? 102u : spell;
    const auto ordinal =
        (spell == 97u || spell == 101u)
            ? 30u // Authentic effectani.cfg ANI_30 hypnotic/paralysis beam (EffectType 0x22)
            : reconstruction::selectEffectAnimation(3u, lookupSpell, {}, UINT32_MAX, {});
    if (ordinal == reconstruction::NoEffectAnimation ||
        ordinal >= effectCatalog.recipes.entries.size())
      continue;
    const auto &recipe = effectCatalog.recipes.entries[ordinal];
    if (recipe.assetIndex >= sharedAnims.size())
      continue;
    const assets::ResourceId wanted{assets::ResourceKind::effect,
                                    "effects" + std::to_string(recipe.assetIndex)};
    if (!isEffectAnimationRegistered(bindings_, wanted))
      continue;
    NativeSceneSourceBindings::CreatureProjectileVisual vis;
    vis.resource = wanted;
    vis.sequence = recipe.sequence;
    vis.effectType = game::pe32CreatureProjectileEffectType(spell);
    vis.directional16 = (spell == 93u || spell == 95u || spell == 98u);
    vis.pitch5 = vis.directional16;
    if (!effectTypeCatalog_.effects.empty()) {
      const auto meta =
          render::resolveEffectRenderMetadata(vis.effectType, effectTypeCatalog_, 16);
      vis.lit = meta.lightSourceAffected;
    } else {
      vis.lit = (vis.effectType != 2u);
    }
    vis.animation = sharedAnims[recipe.assetIndex];
    bindings_.creatureProjectileVisuals.emplace(spell, std::move(vis));
  }
}

void EncounterScene::decodeAllEffectAniRecipes(
    const assets::EffectAnimationCatalog &effectCatalog,
    const std::vector<std::shared_ptr<const assets::Animation>> &sharedAnims) {
  // Decode all effectani.cfg recipes (ANI_0..221) once for world objects, extended
  // spells, portals/PoPs, wizard death effects, and transient event bursts.
  effectAniRecipes_.resize(effectCatalog.recipes.entries.size());
  for (std::size_t ord = 0; ord < effectCatalog.recipes.entries.size(); ++ord) {
    const auto &recipe = effectCatalog.recipes.entries[ord];
    if (recipe.assetIndex >= sharedAnims.size())
      continue;
    const auto &anim = *sharedAnims[recipe.assetIndex];
    if (std::size_t(recipe.sequence) + 1u >= anim.starts.size())
      continue;
    const auto first = anim.starts[recipe.sequence];
    const auto end = anim.starts[recipe.sequence + 1u];
    if (end <= first || end > anim.records.size())
      continue;
    LoadedEffectAniRecipe loaded;
    loaded.assetIndex = recipe.assetIndex;
    loaded.sequence = recipe.sequence;
    loaded.printer = recipe.printer;
    loaded.resource = {assets::ResourceKind::effect,
                       "effects" + std::to_string(recipe.assetIndex)};
    loaded.registeredInSession = isEffectAnimationRegistered(bindings_, loaded.resource);
    loaded.records.assign(anim.records.begin() + first, anim.records.begin() + end);
    reconstruction::NoCdAnimationController ctrl(loaded.records);
    ctrl.start(false);
    for (unsigned step = 0u; step < 64u; ++step) {
      const std::int32_t ev = ctrl.tick();
      if (ctrl.state().forward.displayedRecord.has_value()) {
        const std::uint32_t recIdx = *ctrl.state().forward.displayedRecord;
        loaded.cycleStates.push_back(ctrl.state());
        if (recIdx < loaded.records.size() && loaded.records[recIdx].argument >= 0) {
          const auto sprIdx = std::uint32_t(loaded.records[recIdx].argument);
          if (loaded.spriteFrames.empty() || loaded.spriteFrames.back() != sprIdx)
            loaded.spriteFrames.push_back(sprIdx);
        }
      }
      if (ev == 1 || !ctrl.state().forward.active)
        break;
    }
    if (loaded.cycleStates.empty()) {
      // Fallback: find the first frame-displaying opcode directly if sequence stops early.
      for (std::uint32_t ri = 0; ri < loaded.records.size(); ++ri) {
        if (loaded.records[ri].opcode == 0u && loaded.records[ri].argument >= 0) {
          reconstruction::AnimationControllerState st{};
          st.forward.active = true;
          st.forward.pc = ri;
          st.forward.displayedRecord = ri;
          loaded.cycleStates.push_back(st);
          loaded.spriteFrames.push_back(std::uint32_t(loaded.records[ri].argument));
          break;
        }
      }
    }
    effectAniRecipes_[ord] = std::move(loaded);
  }
}

void EncounterScene::bindWorldObjectAndPickupVisuals(
    const assets::EffectAnimationCatalog &effectCatalog,
    const std::vector<std::shared_ptr<const assets::Animation>> &sharedAnims) {
  // 1. Bind all active world object effectani.cfg sprites via objects.cfg AnimNum (ANI_102..221).
  for (const auto &objSpec : objectCatalog_.objects) {
    if (objSpec.animNum <= 0 || std::size_t(objSpec.animNum) >= effectAniRecipes_.size())
      continue;
    std::size_t ord = std::size_t(objSpec.animNum);
    // Retail 1998 Effects6.ani sequences 47 (ANI_149: Summon Champion of Law) and
    // 50 (ANI_152: Chest, ANI_159: Summon Champion of Chaos) contain only a terminal
    // stop opcode [(6, -1)]. Fall back to their closest authentic EFFECTS6 counterpart.
    if (effectAniRecipes_[ord].cycleStates.empty()) {
      if (objSpec.id == 47u && 134u < effectAniRecipes_.size())
        ord = 134u; // Summon Knight statue (EFFECTS6)
      else if (objSpec.id == 58u && 140u < effectAniRecipes_.size())
        ord = 140u; // Summon Skeleton statue (EFFECTS6)
      else if (objSpec.id == 50u && 154u < effectAniRecipes_.size())
        ord = 154u; // Chest Key / Chest emblem (EFFECTS6)
    }
    const auto &rec = effectAniRecipes_[ord];
    if (rec.cycleStates.empty())
      continue;
    objectAnimOrdinal_[objSpec.id] = unsigned(ord);
    if (rec.registeredInSession) {
      NativeSceneSourceBindings::EffectAniVisual vis;
      vis.resource = rec.resource;
      vis.sequence = rec.sequence;
      vis.printer = rec.printer;
      // Exact Chaos.exe 0x004f8960:575: all map objects (including TRANSPARENT
      // Mana Sprites [ANI_121]) are shaded by their cell light local_c4.
      vis.lit = true;
      vis.liftZ = 16;
      vis.cycleStates = rec.cycleStates;
      populateEffectAniCycleFrames(vis, rec.records);
      bindings_.worldObjectVisuals.emplace(objSpec.id, std::move(vis));
    }
    // 1b. Load authentic Chaos.exe Effect 39 (OBJECT_TELEPORT) / Effect 88 floating pickup
    // sequence from effectani.cfg Data1 (0x00495bd6 / 0x00495c4b).
    if (ord < effectCatalog.recipes.entries.size()) {
      const auto &cfgRecipe = effectCatalog.recipes.entries[ord];
      const std::uint32_t pickupSeq = cfgRecipe.data1;
      if (cfgRecipe.assetIndex < sharedAnims.size()) {
        const auto &anim = *sharedAnims[cfgRecipe.assetIndex];
        if (std::size_t(pickupSeq) + 1u < anim.starts.size()) {
          const auto first = anim.starts[pickupSeq];
          const auto end = anim.starts[pickupSeq + 1u];
          if (end > first && end <= anim.records.size()) {
            LoadedEffectAniRecipe pickupLoaded;
            pickupLoaded.assetIndex = cfgRecipe.assetIndex;
            pickupLoaded.sequence = pickupSeq;
            pickupLoaded.printer = cfgRecipe.printer;
            pickupLoaded.resource = {assets::ResourceKind::effect,
                                     "effects" + std::to_string(cfgRecipe.assetIndex)};
            pickupLoaded.registeredInSession = rec.registeredInSession;
            pickupLoaded.records.assign(anim.records.begin() + first,
                                        anim.records.begin() + end);
            if (!pickupLoaded.records.empty())
              objectPickupRecipes_[objSpec.id] = std::move(pickupLoaded);
          }
        }
      }
    }
    if (objectPickupRecipes_.find(objSpec.id) == objectPickupRecipes_.end() &&
        !rec.records.empty()) {
      objectPickupRecipes_[objSpec.id] = rec;
    }
  }
}

void EncounterScene::bindFoodTeleportAndDigitRecipes(
    const assets::EffectAnimationCatalog &effectCatalog,
    const std::vector<std::shared_ptr<const assets::Animation>> &sharedAnims) {
  // 1c. Load authentic Chaos.exe Effect 38 (EAT_FOOD, 0x0049596a) sequences:
  // ANI_61.AnimationNo (171) + foodId in EFFECTS6 for Meat(0), Bread(1), Fruit(2), Fish(3), Wine(4), Pie(6).
  if (61u < effectCatalog.recipes.entries.size()) {
    const auto &eatBase = effectCatalog.recipes.entries[61u];
    if (eatBase.assetIndex < sharedAnims.size()) {
      const auto &anim = *sharedAnims[eatBase.assetIndex];
      const assets::ResourceId eatRes{assets::ResourceKind::effect,
                                      "effects" + std::to_string(eatBase.assetIndex)};
      const bool eatReg = isEffectAnimationRegistered(bindings_, eatRes);
      for (unsigned foodId : {0u, 1u, 2u, 3u, 4u, 6u}) {
        const std::uint32_t seq = eatBase.sequence + foodId;
        if (std::size_t(seq) + 1u >= anim.starts.size())
          continue;
        const auto first = anim.starts[seq];
        const auto end = anim.starts[seq + 1u];
        if (end <= first || end > anim.records.size())
          continue;
        LoadedEffectAniRecipe eatLoaded;
        eatLoaded.assetIndex = eatBase.assetIndex;
        eatLoaded.sequence = seq;
        eatLoaded.printer = eatBase.printer;
        eatLoaded.resource = eatRes;
        eatLoaded.registeredInSession = eatReg;
        eatLoaded.records.assign(anim.records.begin() + first,
                                 anim.records.begin() + end);
        if (!eatLoaded.records.empty())
          foodEatRecipes_[foodId] = std::move(eatLoaded);
      }
    }
  }

  // 1d. Load authentic Chaos.exe Effect 55 (ARTIFACT_TELEPORT, 0x0049617d -> ANI_10 = EFFECTS5 seq 3).
  if (10u < effectAniRecipes_.size() && !effectAniRecipes_[10u].records.empty()) {
    artifactTeleportRecipe_ = effectAniRecipes_[10u];
  }

  // 1e. Load authentic Chaos.exe Effect 0x52 (DIGIT, 0x0049d720 -> 0x00496aa9):
  //     [ANI_82..ANI_86] (EFFECTS5 base seqs 12, 22, 32, 42, 52) + digit 0..9.
  for (const std::uint32_t digitOrd : {
           render::kPe32FloatingDigitAni3Left,
           render::kPe32FloatingDigitAniCenter,
           render::kPe32FloatingDigitAni3Right,
           render::kPe32FloatingDigitAni2Left,
           render::kPe32FloatingDigitAni2Right}) {
    if (digitOrd >= effectCatalog.recipes.entries.size())
      continue;
    const auto &digitBase = effectCatalog.recipes.entries[digitOrd];
    if (digitBase.assetIndex >= sharedAnims.size())
      continue;
    const auto &anim = *sharedAnims[digitBase.assetIndex];
    const assets::ResourceId digitRes{assets::ResourceKind::effect,
                                      "effects" + std::to_string(digitBase.assetIndex)};
    const bool digitReg = isEffectAnimationRegistered(bindings_, digitRes);
    for (std::uint32_t d = 0u; d < 10u; ++d) {
      const std::uint32_t seq = digitBase.sequence + d;
      if (std::size_t(seq) + 1u >= anim.starts.size())
        continue;
      const auto first = anim.starts[seq];
      const auto end = anim.starts[seq + 1u];
      if (end <= first || end > anim.records.size())
        continue;
      LoadedEffectAniRecipe digitLoaded;
      digitLoaded.assetIndex = digitBase.assetIndex;
      digitLoaded.sequence = seq;
      digitLoaded.printer = digitBase.printer;
      digitLoaded.resource = digitRes;
      digitLoaded.registeredInSession = digitReg;
      digitLoaded.records.assign(anim.records.begin() + first,
                                 anim.records.begin() + end);
      if (!digitLoaded.records.empty())
        floatingDigitRecipes_[seq] = std::move(digitLoaded);
    }
  }
}

void EncounterScene::bindLevitatePlatformVisuals(
    const assets::AssetStore &store,
    const assets::EffectAnimationCatalog &effectCatalog,
    const std::vector<std::shared_ptr<const assets::Animation>> &sharedAnims) {
  // 1f. Bind authentic Chaos.exe 0x00522880 (SP.080.platform-artwork):
  //     effectani.cfg [ANI_90] (EFFECTS11, base seq 2 for 1x1, seq 3 for 2x2,
  //     NORMAL printer) with exact frame half-heights for 0x00520540.
  constexpr std::size_t kLevitatePlatformAniOrdinal = 90u;
  if (kLevitatePlatformAniOrdinal >= effectCatalog.recipes.entries.size())
    return;
  const auto &platCfg = effectCatalog.recipes.entries[kLevitatePlatformAniOrdinal];
  if (platCfg.assetIndex >= sharedAnims.size())
    return;
  const auto &platAnim = *sharedAnims[platCfg.assetIndex];
  const assets::ResourceId platRes{assets::ResourceKind::effect,
                                   "effects" + std::to_string(platCfg.assetIndex)};
  if (!isEffectAnimationRegistered(bindings_, platRes))
    return;

  std::vector<int> frameHalfHeights;
  if (platCfg.assetIndex < effectCatalog.spritePaths.size() &&
      !effectCatalog.spritePaths[platCfg.assetIndex].empty()) {
    auto sprFile = store.open(effectCatalog.spritePaths[platCfg.assetIndex]);
    if (auto *fp = std::get_if<std::unique_ptr<assets::AssetFile>>(&sprFile);
        fp && *fp) {
      auto decodedSpr = assets::loadSprite(**fp, assets::SpriteLimits{});
      if (const auto *spr = std::get_if<assets::Sprite>(&decodedSpr)) {
        frameHalfHeights.reserve(spr->frames.size());
        for (const auto &f : spr->frames)
          frameHalfHeights.push_back(static_cast<int>(f.height >> 1u));
      }
    }
  }
  for (std::size_t widthIdx = 0u; widthIdx < 2u; ++widthIdx) {
    const std::uint32_t seq = platCfg.sequence + static_cast<std::uint32_t>(widthIdx);
    if (std::size_t(seq) + 1u >= platAnim.starts.size())
      continue;
    const auto first = platAnim.starts[seq];
    const auto end = platAnim.starts[seq + 1u];
    if (end <= first || end > platAnim.records.size())
      continue;
    NativeSceneSourceBindings::LevitatePlatformVisual vis;
    vis.resource = platRes;
    vis.sequence = seq;
    vis.printer = platCfg.printer;
    bool sawEvent2 = false;
    bool afterLoop = false;
    std::vector<NativeSceneSourceBindings::LevitatePlatformVisual::FrameStep> preLoop;
    for (std::uint32_t r = first; r < end; ++r) {
      const auto &rec = platAnim.records[r];
      if (rec.opcode == 0u && rec.argument >= 0) {
        std::int32_t dx = 0, dy = 0;
        std::memcpy(&dx, &rec.metadata[0], sizeof(dx));
        std::memcpy(&dy, &rec.metadata[1], sizeof(dy));
        const auto fIdx = static_cast<std::uint32_t>(rec.argument);
        const int halfH = fIdx < frameHalfHeights.size()
                              ? frameHalfHeights[fIdx]
                              : 16;
        NativeSceneSourceBindings::LevitatePlatformVisual::FrameStep step{
            fIdx, int(dx), int(dy), halfH};
        if (afterLoop)
          vis.winddown.push_back(step);
        else if (sawEvent2)
          vis.sustain.push_back(step);
        else
          preLoop.push_back(step);
      } else if (rec.opcode == 5u && rec.argument == 2 && !sawEvent2 && !afterLoop) {
        vis.windup = std::move(preLoop);
        preLoop.clear();
        sawEvent2 = true;
      } else if (rec.opcode == 4u && rec.argument < 0 && !afterLoop) {
        if (!sawEvent2) {
          const std::size_t loopLen =
              std::min<std::size_t>(std::size_t(-rec.argument), preLoop.size());
          const std::size_t split = preLoop.size() - loopLen;
          vis.windup.assign(preLoop.begin(), preLoop.begin() + std::ptrdiff_t(split));
          vis.sustain.assign(preLoop.begin() + std::ptrdiff_t(split), preLoop.end());
          preLoop.clear();
        }
        afterLoop = true;
      }
    }
    if (!afterLoop && !preLoop.empty())
      vis.sustain = std::move(preLoop);
    if (!vis.sustain.empty() || !vis.windup.empty())
      bindings_.levitatePlatformVisuals[widthIdx] = std::move(vis);
  }
  if (bindings_.levitatePlatformVisuals[0].has_value())
    authenticSpellIds_.insert(80u);
}

void EncounterScene::bindFireFlameVisuals(
    const assets::EffectAnimationCatalog &effectCatalog,
    const std::vector<std::shared_ptr<const assets::Animation>> &sharedAnims) {
  // 1g. Bind authentic Chaos.exe ground Fire (Effect::Init(0x0e) @ 0x004952be..0x0049534a)
  //     and burning-creature flames (0x004fb43d..0x004fb4ef + 0x0052b2e8..0x0052b350):
  //     effectani.cfg [ANI_6] (EFFECTS3, base seq 0, SpritePrinter = TRANSPARENT (2)):
  //       seq 0 (flam >= 48), seq 1 (20..47), seq 2 (5..19 & normal burning creatures),
  //       seq 3 (< 5 & small burning creatures species 1 & 15).
  constexpr std::size_t kFireFlameAniOrdinal = 6u;
  if (kFireFlameAniOrdinal >= effectCatalog.recipes.entries.size())
    return;
  const auto &fireCfg = effectCatalog.recipes.entries[kFireFlameAniOrdinal];
  if (fireCfg.assetIndex >= sharedAnims.size())
    return;
  const auto &fireAnim = *sharedAnims[fireCfg.assetIndex];
  const assets::ResourceId fireRes{assets::ResourceKind::effect,
                                   "effects" + std::to_string(fireCfg.assetIndex)};
  if (!isEffectAnimationRegistered(bindings_, fireRes))
    return;

  for (std::uint32_t tier = 0u; tier < 4u; ++tier) {
    const std::uint32_t seq = fireCfg.sequence + tier;
    if (std::size_t(seq) + 1u >= fireAnim.starts.size())
      continue;
    const auto first = fireAnim.starts[seq];
    const auto end = fireAnim.starts[seq + 1u];
    if (end <= first || end > fireAnim.records.size())
      continue;
    std::vector<assets::AnimationRecord> recs(
        fireAnim.records.begin() + first, fireAnim.records.begin() + end);
    reconstruction::NoCdAnimationController ctrl(recs);
    ctrl.start(false);
    NativeSceneSourceBindings::EffectAniVisual vis;
    vis.resource = fireRes;
    vis.sequence = seq;
    vis.printer = fireCfg.printer; // 2 = TRANSPARENT (4-pass 0x57e8e0)
    vis.lit = false;
    vis.liftZ = 16;
    NativeSceneSourceBindings::BurningFlameVisual burnVis;
    burnVis.resource = fireRes;
    burnVis.sequence = seq;
    burnVis.printer = fireCfg.printer;
    for (unsigned step = 0u; step < 64u; ++step) {
      const std::int32_t ev = ctrl.tick();
      if (ctrl.state().forward.displayedRecord.has_value()) {
        const std::uint32_t recIdx = *ctrl.state().forward.displayedRecord;
        vis.cycleStates.push_back(ctrl.state());
        if (recIdx < recs.size() && recs[recIdx].argument >= 0) {
          std::int32_t dx = 0, dy = 0;
          std::memcpy(&dx, &recs[recIdx].metadata[0], sizeof(dx));
          std::memcpy(&dy, &recs[recIdx].metadata[1], sizeof(dy));
          burnVis.steps.push_back(
              {static_cast<std::uint32_t>(recs[recIdx].argument), int(dx), int(dy)});
        }
      }
      if (ev == 1 || !ctrl.state().forward.active)
        break;
    }
    if (!vis.cycleStates.empty()) {
      populateEffectAniCycleFrames(vis, recs);
      bindings_.fireFlameVisuals[tier] = std::move(vis);
    }
    if (!burnVis.steps.empty()) {
      if (tier == 2u)
        bindings_.burningFlameVisuals[0] = std::move(burnVis);
      else if (tier == 3u)
        bindings_.burningFlameVisuals[1] = std::move(burnVis);
    }
  }

  // 1h. Bind authentic Chaos.exe Tornado funnel (0x00492b40 -> ET 0x14 -> [ANI_64]):
  //     EFFECTS4 sequences 2..17 (4 width tiers x 4 rotating quadrants, TRANSPARENT50).
  constexpr std::size_t kTornadoCloudAniOrdinal = 64u;
  if (kTornadoCloudAniOrdinal < effectCatalog.recipes.entries.size()) {
    const auto &tCfg = effectCatalog.recipes.entries[kTornadoCloudAniOrdinal];
    if (tCfg.assetIndex < sharedAnims.size()) {
      const auto &tAnim = *sharedAnims[tCfg.assetIndex];
      const assets::ResourceId tRes{assets::ResourceKind::effect,
                                    "effects" + std::to_string(tCfg.assetIndex)};
      if (isEffectAnimationRegistered(bindings_, tRes)) {
        for (std::uint32_t k = 0u; k < 16u; ++k) {
          const std::uint32_t seq = tCfg.sequence + k;
          if (std::size_t(seq) + 1u >= tAnim.starts.size())
            continue;
          const auto first = tAnim.starts[seq];
          const auto end = tAnim.starts[seq + 1u];
          if (end <= first || end > tAnim.records.size())
            continue;
          std::vector<assets::AnimationRecord> recs(
              tAnim.records.begin() + first, tAnim.records.begin() + end);
          reconstruction::NoCdAnimationController ctrl(recs);
          ctrl.start(false);
          NativeSceneSourceBindings::EffectAniVisual vis;
          vis.resource = tRes;
          vis.sequence = seq;
          vis.printer = tCfg.printer; // 4 = TRANSPARENT50
          vis.lit = true;
          vis.liftZ = 16;
          for (unsigned step = 0u; step < 64u; ++step) {
            const std::int32_t ev = ctrl.tick();
            if (ctrl.state().forward.displayedRecord.has_value())
              vis.cycleStates.push_back(ctrl.state());
            if (ev == 1 || !ctrl.state().forward.active)
              break;
          }
          if (!vis.cycleStates.empty()) {
            populateEffectAniCycleFrames(vis, recs);
            bindings_.tornadoFunnelVisuals[k] = std::move(vis);
          }
        }
      }
    }
  }

  // 1i. Exact Chaos.exe 0x0052008a..0x005200d2 (Creature::EquipWizardMode mode 1 Excalibur):
  //     Bind [ANI_36] (0x6898d0 + 0x240, 16-byte stride 0x10 -> ordinal 36, EFFECTS2 seq 40..47,
  //     NORMAL) so creatures and wizards enchanted with Excalibur (animationKind == 1
  //     or status821 > 0) render the floating Excalibur sword above their head.
  constexpr std::size_t kExcaliburOverlayAniOrdinal = 36u;
  if (kExcaliburOverlayAniOrdinal < effectCatalog.recipes.entries.size()) {
    const auto &exCfg = effectCatalog.recipes.entries[kExcaliburOverlayAniOrdinal];
    if (exCfg.assetIndex < sharedAnims.size()) {
      const auto &exAnim = *sharedAnims[exCfg.assetIndex];
      const assets::ResourceId exRes{assets::ResourceKind::effect,
                                     "effects" + std::to_string(exCfg.assetIndex)};
      if (isEffectAnimationRegistered(bindings_, exRes)) {
        for (std::uint32_t facing = 0u; facing < 8u; ++facing) {
          const std::uint32_t seq = exCfg.sequence + facing;
          if (std::size_t(seq) + 1u >= exAnim.starts.size())
            continue;
          const auto first = exAnim.starts[seq];
          const auto end = exAnim.starts[seq + 1u];
          if (end <= first || end > exAnim.records.size())
            continue;
          std::vector<assets::AnimationRecord> recs(
              exAnim.records.begin() + first, exAnim.records.begin() + end);
          reconstruction::NoCdAnimationController ctrl(recs);
          ctrl.start(false);
          NativeSceneSourceBindings::EffectAniVisual exVis;
          exVis.resource = exRes;
          exVis.sequence = seq;
          exVis.printer = exCfg.printer;
          exVis.lit = true;
          for (unsigned step = 0u; step < 64u; ++step) {
            const std::int32_t ev = ctrl.tick();
            if (ctrl.state().forward.displayedRecord.has_value())
              exVis.cycleStates.push_back(ctrl.state());
            if (ev == 1 || !ctrl.state().forward.active)
              break;
          }
          if (!exVis.cycleStates.empty())
            bindings_.excaliburOverlayVisuals[facing] = std::move(exVis);
        }
      }
    }
  }
}

void EncounterScene::bindExtendedSpellAndDeathVisuals() {
  // 2. Bind authentic effectani.cfg sprites for extended wizard spells via selectEffectAnimation.
  // Exact Chaos.exe 0x004f8960 -> 0x0049a5f0: effects are shaded by cell light iff
  // effects.cfg LightSourceAffected == TRUE (NOT by SpritePrinter == NORMAL).
  auto bindExtendedSpell = [&](unsigned spellId, unsigned phase, std::uint32_t ordinal,
                               int liftZ = 16, bool fallbackLit = true,
                               std::uint32_t fxaType = 0u) {
    if (ordinal == reconstruction::NoEffectAnimation ||
        ordinal >= effectAniRecipes_.size())
      return;
    const auto &rec = effectAniRecipes_[ordinal];
    if (rec.cycleStates.empty())
      return;
    authenticSpellIds_.insert(spellId);
    if (rec.registeredInSession) {
      NativeSceneSourceBindings::EffectAniVisual vis;
      vis.resource = rec.resource;
      vis.sequence = rec.sequence;
      vis.printer = rec.printer;
      if (fxaType > 0u && !effectTypeCatalog_.effects.empty()) {
        vis.lit = render::resolveEffectRenderMetadata(
                      fxaType, effectTypeCatalog_, 16)
                      .lightSourceAffected;
      } else {
        vis.lit = fallbackLit;
      }
      vis.liftZ = liftZ;
      vis.cycleStates = rec.cycleStates;
      populateEffectAniCycleFrames(vis, rec.records);
      bindings_.extendedSpellVisuals[spellId | (phase << 16)] = std::move(vis);
    }
  };
  const std::vector<std::uint32_t> noClasses;
  // Core selectEffectAnimation() mappings
  // areaProjectile placement.units[2] is already at muzzle/torso height (fineZ + aimZ);
  // keep liftZ = 0 so Fireball / Super Fireball flight sprites don't float a full tile too high.
  bindExtendedSpell(71u, 0u, reconstruction::selectEffectAnimation(2u, 71u, noClasses, UINT32_MAX, noClasses), 0, false, 2u); // Fireball -> ANI_0 ([FXA_2])
  bindExtendedSpell(62u, 0u, reconstruction::selectEffectAnimation(5u, 62u, noClasses, UINT32_MAX, noClasses), 0, false, 2u); // Super Fireball -> ANI_0 ([FXA_2])
  bindExtendedSpell(62u, 2u, reconstruction::selectEffectAnimation(0u, 62u, noClasses, UINT32_MAX, noClasses), 16, false); // Super Fireball flame -> ANI_59
  bindExtendedSpell(89u, 0u, reconstruction::selectEffectAnimation(2u, 89u, noClasses, UINT32_MAX, noClasses), 0, false, 2u); // Super Fireball (straight) -> ANI_0 ([FXA_2])
  bindExtendedSpell(89u, 2u, reconstruction::selectEffectAnimation(0u, 89u, noClasses, UINT32_MAX, noClasses), 16, false);
  bindExtendedSpell(33u, 1u, 41u, 16, true, 25u); // Gooey Blob start -> ANI_41 ([FXA_25])
  bindExtendedSpell(33u, 0u, 42u, 16, true, 26u); // Gooey Blob norm -> ANI_42 ([FXA_26])
  bindExtendedSpell(33u, 2u, reconstruction::selectEffectAnimation(0u, 33u, noClasses, UINT32_MAX, noClasses), 16, true); // Gooey Blob die -> ANI_43
  bindExtendedSpell(34u, 1u, reconstruction::selectEffectAnimation(35u, 34u, noClasses, UINT32_MAX, noClasses), 16, false, 35u); // Meteor falling -> ANI_55 ([FXA_35])
  bindExtendedSpell(34u, 0u, reconstruction::selectEffectAnimation(36u, 34u, noClasses, UINT32_MAX, noClasses), 16, false, 36u); // Meteor exploding -> ANI_56 ([FXA_36])
  bindExtendedSpell(34u, 2u, reconstruction::selectEffectAnimation(37u, 34u, noClasses, UINT32_MAX, noClasses), 16, false, 37u); // Meteor terrain hit -> ANI_57 ([FXA_37])
  bindExtendedSpell(35u, 0u, reconstruction::selectEffectAnimation(0u, 35u, noClasses, UINT32_MAX, noClasses), 16, true); // Tangle Vine -> ANI_63
  // Exact Chaos.exe 0x00467f1e -> 0x00496ea9 (ET 0x28, param 0x1f = 31):
  // Tangle Seed secondary vine burst plays effectani.cfg [ANI_31].
  bindExtendedSpell(35u, 4u, 31u, 16, true);
  bindExtendedSpell(38u, 0u, reconstruction::selectEffectAnimation(0u, 38u, noClasses, UINT32_MAX, noClasses), 16, false, 44u); // Bury -> ANI_51 ([FXA_44])
  bindExtendedSpell(43u, 0u, reconstruction::selectEffectAnimation(0u, 43u, noClasses, UINT32_MAX, noClasses), 16, true); // Disenchant -> ANI_48
  bindExtendedSpell(44u, 0u, reconstruction::selectEffectAnimation(0u, 44u, noClasses, UINT32_MAX, noClasses), 16, true); // Earthbind -> ANI_71
  // Exact Chaos.exe 0x0048c4a7 -> ET 67 (0x43) -> [ANI_32] (EFFECTS10 seq 0, TRANSPARENT):
  // floating emerald Gorgon mask above petrified target.
  bindExtendedSpell(46u, 0u, 32u, 36, true, 67u);
  bindExtendedSpell(50u, 0u, reconstruction::selectEffectAnimation(0u, 50u, noClasses, UINT32_MAX, noClasses), 16, true); // Lure -> ANI_30
  bindExtendedSpell(54u, 0u, reconstruction::selectEffectAnimation(0u, 54u, noClasses, UINT32_MAX, noClasses), 16, true); // Subversion -> ANI_75
  // Fire (58, EffectType 0x0e @ 0x004952be): authentic [ANI_6] (EFFECTS3 seq 0..3,
  // TRANSPARENT 4-pass flame, [FXA_14] LightSourceAffected=FALSE) instead of opaque ANI_59.
  if (bindings_.fireFlameVisuals[2].has_value()) {
    authenticSpellIds_.insert(58u);
    bindings_.extendedSpellVisuals[58u] = *bindings_.fireFlameVisuals[2];
  } else {
    bindExtendedSpell(58u, 0u, 6u, 16, false, 14u);
  }
  bindExtendedSpell(68u, 0u, reconstruction::selectEffectAnimation(0u, 68u, noClasses, UINT32_MAX, noClasses), 16, true); // Sloth -> ANI_87
  bindExtendedSpell(74u, 0u, reconstruction::selectEffectAnimation(0u, 74u, noClasses, UINT32_MAX, noClasses), 16, true); // Iron Skin -> ANI_34
  bindExtendedSpell(77u, 0u, reconstruction::selectEffectAnimation(0u, 77u, noClasses, UINT32_MAX, noClasses), 16, true, 10u); // Magic Mist -> ANI_28 ([FXA_10])
  bindExtendedSpell(79u, 0u, reconstruction::selectEffectAnimation(0u, 79u, noClasses, UINT32_MAX, noClasses), 16, false, 70u); // Lucifer's Farewell -> ANI_70 ([FXA_70])
  bindExtendedSpell(82u, 0u, reconstruction::selectEffectAnimation(0u, 82u, noClasses, UINT32_MAX, noClasses), 16, true); // Haste -> ANI_69
  // Exact Chaos.exe 0x0048fdd0: all 5 totems (65 Pestilence, 69 Totem of Life,
  // 70 Guardian, 91 Totem of Fear, 92 Lorelei) render natively via stacked 3D
  // Terrain.ttd pillar tiles [0x14d..0x16d] stamped into c.native.cells (NOT
  // EFFECTS6 seq 178..180 ANI_24/25/26, which are key/box/hand object icons).
  authenticSpellIds_.insert(65u);
  authenticSpellIds_.insert(69u);
  authenticSpellIds_.insert(70u);
  authenticSpellIds_.insert(91u);
  authenticSpellIds_.insert(92u);
  // Tornado (75): 9-layer spiraling EFFECTS4 funnel (ANI_64 seqs 2..17) with ANI_9/10 fallback.
  bindExtendedSpell(75u, 1u, 9u, 16);
  bindExtendedSpell(75u, 0u, 10u, 16);
  authenticSpellIds_.insert(72u);      // Lightning -> 3D Pe32LightningPool
  authenticSpellIds_.insert(87u);      // Chain Lightning -> 3D Pe32LightningPool
  authenticSpellIds_.insert(88u);      // Storm Lightning -> 3D Pe32LightningPool
  // Exact Chaos.exe 0x0048d66f -> ET 69 (0x45) @ 0x496897 -> [ANI_58] (EFFECTS10 seq 1):
  // floating glowing Judgement sky halo ring.
  bindExtendedSpell(81u, 0u, 58u, 64);
  // Non-extended authentic spells (Cure=41, Blood Lust=42, Magic Sphere=73)
  for (unsigned nonExtSpell : {41u, 42u, 73u}) {
    const auto ord = reconstruction::selectEffectAnimation(0u, nonExtSpell, noClasses, UINT32_MAX, noClasses);
    if (ord != reconstruction::NoEffectAnimation && ord < effectAniRecipes_.size() &&
        !effectAniRecipes_[ord].cycleStates.empty())
      authenticSpellIds_.insert(nonExtSpell);
  }
  // Creature projectiles (93..96, 98..100)
  for (const auto &[projSpell, _] : bindings_.creatureProjectileVisuals)
    authenticSpellIds_.insert(projSpell);
  // Summon spells (1..23, 52 Raise Dead) use ANI_14..19 summon swirl bursts on landing
  // and PE32 THROWCAST (Effect 6 -> ANI_20 Law / ANI_21 Neutral / ANI_13 Chaos in EFFECTS1)
  // for the parabolic arcing cast orb traveling from wizard to destination tile.
  {
    static constexpr std::array<std::uint32_t, 24> kSummonAlign{{
        1u,                         // 0
        0u, 0u, 0u, 0u, 0u, 0u, 0u, // 1..7 Law
        2u, 2u, 2u, 2u, 2u, 2u, 2u, // 8..14 Chaos
        1u, 1u, 1u, 1u, 1u,         // 15..19 Neutral
        0u,                         // 20 Champion of Law
        1u, 1u,                     // 21..22 Troll, Spying Eye
        2u                          // 23 Champion of Chaos
    }};
    const std::vector<std::uint32_t> alignClasses(kSummonAlign.begin(), kSummonAlign.end());
    for (unsigned sp = 1u; sp <= 23u; ++sp) {
      const auto throwOrd = reconstruction::selectEffectAnimation(
          6u, sp, alignClasses, UINT32_MAX, noClasses);
      bindExtendedSpell(sp, 0u, throwOrd, 0);
    }
    // Non-summon PE32 cast-orb deliveries (phase 3):
    // THROWCAST (6), STRAIGHTCAST (7), and AGENT3 / LOF_PARTICLE (30).
    std::vector<std::uint32_t> fullAlign(104u, 1u); // Default Neutral (1 -> ANI_21)
    for (unsigned sp = 0u; sp < kSummonAlign.size(); ++sp)
      fullAlign[sp] = kSummonAlign[sp];
    fullAlign[50u] = 0u; // Lure (Law -> ANI_20)
    fullAlign[91u] = 0u; // Totem of Fear (Law -> ANI_20)
    fullAlign[92u] = 0u; // Lorelei (Law -> ANI_20)
    fullAlign[33u] = 2u; // Gooey Blob (Chaos -> ANI_27 via selectEffectAnimation)
    fullAlign[52u] = 2u; // Raise Dead (Chaos -> ANI_13)
    fullAlign[58u] = 2u; // Fire (Chaos -> ANI_13)
    for (unsigned sp : {33u, 35u, 38u, 43u, 44u, 46u, 50u, 52u, 54u, 58u,
                        60u, 65u, 68u, 69u, 70u, 75u, 76u, 77u, 78u, 81u,
                        83u, 84u, 85u, 86u, 91u, 92u}) {
      const unsigned peType =
          command_session::pe32SpellCastDeliveryType(sp, 0u, 1u);
      const unsigned selType = (peType == 30u) ? 7u : peType;
      const auto orbOrd = reconstruction::selectEffectAnimation(
          selType, sp, fullAlign, UINT32_MAX, noClasses);
      bindExtendedSpell(sp, 3u, orbOrd, 0);
    }
  }
  bool allSummonSwirlsReady = true;
  for (std::size_t ord = 14u; ord <= 19u; ++ord) {
    if (ord >= effectAniRecipes_.size() || effectAniRecipes_[ord].cycleStates.empty()) {
      allSummonSwirlsReady = false;
      break;
    }
  }
  if (allSummonSwirlsReady) {
    for (unsigned sp = 1u; sp <= 23u; ++sp)
      authenticSpellIds_.insert(sp);
    authenticSpellIds_.insert(52u);
  }

  // Bind authentic PE32 WIZARD_DIE (Effect 22 -> effectani.cfg [ANI_39] = Effects9.ani seq 0)
  // and FIREWORKS (Effect 71 -> [ANI_20]/[ANI_21]/[ANI_13] = effects1.ani seq 7/8/6).
  wizardDieResource_ = {};
  wizardDieRecords_.clear();
  fireworkResource_ = {};
  for (auto &recs : fireworkRecords_)
    recs.clear();
  auto extractRecipeRecords = [&](std::size_t ordinal, assets::ResourceId &outRes,
                                  std::uint32_t &outSeq,
                                  std::vector<assets::AnimationRecord> &outRecs) {
    if (ordinal >= effectAniRecipes_.size())
      return;
    const auto &rec = effectAniRecipes_[ordinal];
    if (!rec.registeredInSession || rec.records.empty())
      return;
    outRes = rec.resource;
    outSeq = rec.sequence;
    outRecs = rec.records;
  };
  extractRecipeRecords(39u, wizardDieResource_, wizardDieSequence_, wizardDieRecords_);
  const std::array<std::size_t, 3> fwOrdinals{{20u, 21u, 13u}};
  for (std::size_t c = 0; c < 3u; ++c) {
    assets::ResourceId res{};
    std::uint32_t seq = fireworkSequences_[c];
    extractRecipeRecords(fwOrdinals[c], res, seq, fireworkRecords_[c]);
    if (!res.name.empty()) {
      fireworkResource_ = res;
      fireworkSequences_[c] = seq;
    }
  }
  // Exact Chaos.exe 0x00520020..0x0052005b (Creature::EquipWizardMode mode 3 Ornithopter):
  // Bind [ANI_22] (0x6898d0 + 0x160, 16-byte stride 0x10 -> ordinal 22) as the special wing
  // overlay producer for all wizard/creature species so equipping Ornithopter renders wings
  // (NOT [ANI_44] Scythian Bow, which was a 0x160/8 stride typo).
  if (22u < effectAniRecipes_.size() && effectAniRecipes_[22u].registeredInSession) {
    const auto &wingRec = effectAniRecipes_[22u];
    std::uint32_t catIdx = 0u;
    auto it = std::find(bindings_.specialCatalog.begin(), bindings_.specialCatalog.end(),
                        wingRec.resource);
    if (it != bindings_.specialCatalog.end()) {
      catIdx = static_cast<std::uint32_t>(it - bindings_.specialCatalog.begin());
    } else {
      catIdx = static_cast<std::uint32_t>(bindings_.specialCatalog.size());
      bindings_.specialCatalog.push_back(wingRec.resource);
    }
    for (std::size_t spType = 0u; spType < bindings_.special.size(); ++spType) {
      if (!bindings_.special[spType]) {
        bindings_.special[spType] =
            reconstruction::CreatureSpecialView{wingRec.sequence, catIdx};
      }
    }
  }
  // Exact Chaos.exe 0x005227ff..0x00522820 (Creature::Shock / block855):
  // Lightning/Chain/Storm/Bolt Lightning shock sets execution.block855 = 1 and binds
  // auxiliary[MaintenanceAnimation::response] (index 3) to the secondary response ANI.
  bindings_.secondaryAuxiliary.fill(
      static_cast<unsigned>(reconstruction::combat::MaintenanceAnimation::response));
}

void EncounterScene::bindPowerPointAndPortalVisuals(
    const std::vector<std::shared_ptr<const assets::Animation>> &sharedAnims) {
  // Bind authentic Chaos.exe Effect Type 0x11 (Place of Power charging mist):
  // 0x494ab0 case 0x11 -> effectani.cfg ordinal 62 ([ANI_62]: EFFECTS5 seq 6,
  // SpritePrinter = TRANSPARENT / kind 2).
  auto decodeWindupSustainVisual =
      [&](std::size_t ordinal) -> std::optional<PowerPointChargeVisual> {
    if (ordinal >= effectAniRecipes_.size())
      return std::nullopt;
    const auto &recEntry = effectAniRecipes_[ordinal];
    if (!recEntry.registeredInSession || recEntry.records.empty())
      return std::nullopt;
    PowerPointChargeVisual visual;
    visual.resource = recEntry.resource;
    visual.printerKind = recEntry.printer;
    std::vector<PowerPointChargeVisual::FrameStep> preLoop;
    bool afterLoop = false;
    for (const auto &rec : recEntry.records) {
      if (rec.opcode == 0u && rec.argument >= 0) {
        std::int32_t dx = 0, dy = 0;
        std::memcpy(&dx, &rec.metadata[0], sizeof(dx));
        std::memcpy(&dy, &rec.metadata[1], sizeof(dy));
        PowerPointChargeVisual::FrameStep step{
            static_cast<std::uint32_t>(rec.argument), int(dx), int(dy)};
        if (afterLoop)
          visual.winddown.push_back(step);
        else
          preLoop.push_back(step);
      } else if (rec.opcode == 4u && rec.argument < 0 && !afterLoop) {
        const std::size_t loopLen =
            std::min<std::size_t>(std::size_t(-rec.argument), preLoop.size());
        const std::size_t split = preLoop.size() - loopLen;
        visual.windup.assign(preLoop.begin(), preLoop.begin() + std::ptrdiff_t(split));
        visual.sustain.assign(preLoop.begin() + std::ptrdiff_t(split), preLoop.end());
        afterLoop = true;
      }
    }
    if (!afterLoop)
      visual.sustain = std::move(preLoop);
    if (visual.sustain.empty())
      return std::nullopt;
    return visual;
  };
  powerPointChargeVisual_ = decodeWindupSustainVisual(62u);

  // Bind authentic Chaos.exe Effect Type 0x4e (PORTAL_VISUAL):
  // 0x496799 -> effectani.cfg ordinal 95 ([ANI_95]: EFFECTS10 seq 2,
  // SpritePrinter = TRANSPARENT / kind 2, 6f wind-up / 10f sustain loop / 5f wind-down).
  portalVisual_ = decodeWindupSustainVisual(95u);

  // Bind authentic Chaos.exe Effect Type 0x3f (PORTAL_RING):
  // 0x49674e + 0x493270 -> effectani.cfg ordinal 68 ([ANI_68]: EFFECTS8 seq 1..4,
  // SpritePrinter = TRANSPARENT / kind 2, 61 frames per quadrant).
  portalRingVisual_.reset();
  constexpr std::size_t kPortalRingAniOrdinal = 68u;
  if (kPortalRingAniOrdinal < effectAniRecipes_.size()) {
    const auto &recEntry = effectAniRecipes_[kPortalRingAniOrdinal];
    if (recEntry.registeredInSession && recEntry.assetIndex < sharedAnims.size()) {
      const auto &anim = *sharedAnims[recEntry.assetIndex];
      if (5u < anim.starts.size()) {
        PortalRingVisual ringVis;
        ringVis.resource = recEntry.resource;
        ringVis.printerKind = recEntry.printer;
        bool ok = true;
        for (std::size_t q = 0u; q < 4u; ++q) {
          const std::uint32_t seqIdx = static_cast<std::uint32_t>(q + 1u);
          const std::uint32_t s0 = anim.starts[seqIdx];
          const std::uint32_t s1 = anim.starts[seqIdx + 1u];
          for (std::uint32_t r = s0; r < s1 && r < anim.records.size(); ++r) {
            const auto &rec = anim.records[r];
            if (rec.opcode == 0u && rec.argument >= 0) {
              std::int32_t dx = 0, dy = 0;
              std::memcpy(&dx, &rec.metadata[0], sizeof(dx));
              std::memcpy(&dy, &rec.metadata[1], sizeof(dy));
              ringVis.quadrants[q].push_back(PowerPointChargeVisual::FrameStep{
                  static_cast<std::uint32_t>(rec.argument), int(dx), int(dy)});
            }
          }
          if (ringVis.quadrants[q].empty())
            ok = false;
        }
        if (ok)
          portalRingVisual_ = std::move(ringVis);
      }
    }
  }
}

void EncounterScene::loadEffectAniCatalogAndBindings(
    const assets::AssetStore &store) {
  // Bind authentic effectani.cfg sprites for creature ranged projectiles (SPELL_93..102).
  bindings_.creatureProjectileVisuals.clear();
  try {
    auto effectCatalog = assets::loadEffectAnimationCatalog(store);
    std::vector<std::shared_ptr<const assets::Animation>> sharedAnims;
    sharedAnims.reserve(effectCatalog.animations.size());
    for (auto &anim : effectCatalog.animations)
      sharedAnims.push_back(std::make_shared<const assets::Animation>(std::move(anim)));
    bindCreatureProjectileVisuals(effectCatalog, sharedAnims);
    decodeAllEffectAniRecipes(effectCatalog, sharedAnims);
    bindWorldObjectAndPickupVisuals(effectCatalog, sharedAnims);
    bindFoodTeleportAndDigitRecipes(effectCatalog, sharedAnims);
    bindLevitatePlatformVisuals(store, effectCatalog, sharedAnims);
    bindFireFlameVisuals(effectCatalog, sharedAnims);
    bindExtendedSpellAndDeathVisuals();
    bindPowerPointAndPortalVisuals(sharedAnims);
  } catch (const std::exception &) {
    // Optional enhancement; procedural projectile trails remain as fallback.
  }
}

void EncounterScene::loadPowerPointTerrainAnim(
    const assets::AssetStore &store) {
  // Load all realm terrain.ani sequences (campfires, torches, braziers, waterfalls,
  // flags, and sequence 16 Place-of-Power stones stamped by Chaos.exe 0x4ecc80 -> 0x4f2f20).
  powerPointTerrainAnim_ = {};
  terrainAnimSequences_.clear();
  if (manifest_.terrainAnimation && !manifest_.terrainAnimation->empty()) {
    try {
      auto aniFile = store.open(*manifest_.terrainAnimation);
      if (auto *file = std::get_if<std::unique_ptr<assets::AssetFile>>(&aniFile);
          file && *file) {
        auto decoded = assets::loadAnimation(**file);
        if (const auto *anim = std::get_if<assets::Animation>(&decoded);
            anim && anim->starts.size() >= 2u) {
          const std::size_t seqCount = anim->starts.size() - 1u;
          terrainAnimSequences_.resize(seqCount);
          for (std::size_t seq = 0u; seq < seqCount; ++seq) {
            const std::uint32_t s0 = anim->starts[seq];
            const std::uint32_t s1 = anim->starts[seq + 1u];
            auto &out = terrainAnimSequences_[seq];
            if (s1 <= s0 || s1 > anim->records.size())
              continue;
            // Exact Chaos.exe AnimationPlayer unroll (reconstruction::NoCdAnimationPlayer):
            // preserves per-frame opcode 1 delay changes and opcode 4 loop carry-over
            // (e.g. Celtic/Swamp/terrain.ani sequences 32..34 swamp bubbles).
            std::vector<assets::AnimationRecord> seqRecs(
                anim->records.begin() + static_cast<std::ptrdiff_t>(s0),
                anim->records.begin() + static_cast<std::ptrdiff_t>(s1));
            try {
              reconstruction::NoCdAnimationPlayer player(seqRecs);
              player.start();
              using StateKey = std::tuple<std::size_t, std::uint32_t, std::uint32_t,
                                          std::uint32_t, std::uint32_t, std::size_t>;
              std::map<StateKey, std::size_t> seen;
              constexpr std::size_t kMaxUnrollTicks = 4096u;
              for (std::size_t step = 0u; step < kMaxUnrollTicks; ++step) {
                const auto sp = player.sprite();
                const auto &st = player.state();
                if (!sp.has_value() || *sp > 65535u)
                  break;
                const StateKey key{
                    st.pc, st.delay, st.elapsed, st.repeats, st.breakFlag,
                    st.displayedRecord.value_or(SIZE_MAX)};
                if (const auto it = seen.find(key); it != seen.end()) {
                  out.loopStart = it->second;
                  break;
                }
                seen.emplace(key, out.timeline.size());
                out.timeline.push_back(static_cast<std::uint16_t>(*sp));
                if (!st.active)
                  break;
                (void)player.tick();
                if (!player.state().active)
                  break;
              }
            } catch (const std::exception &) {
              out.timeline.clear();
            }
            for (std::uint32_t r = s0; r < s1 && r < anim->records.size(); ++r) {
              const auto &rec = anim->records[r];
              if (rec.opcode == 1u && rec.argument >= 0) {
                out.ticksPerFrame =
                    std::max(1u, static_cast<unsigned>(rec.argument) + 1u);
              } else if (rec.opcode == 0u && rec.argument >= 0 && rec.argument <= 65535) {
                out.frames.push_back(static_cast<std::uint16_t>(rec.argument));
              }
            }
          }
          if (16u < terrainAnimSequences_.size() &&
              !terrainAnimSequences_[16u].empty()) {
            powerPointTerrainAnim_ = terrainAnimSequences_[16u];
          }
        }
      }
    } catch (const std::exception &) {
    }
  }
  if (powerPointTerrainAnim_.empty()) {
    // Celtic terrain.ani seq 16 fallback: 6x 285, then 286..291.
    powerPointTerrainAnim_.frames = {
        285u, 285u, 285u, 285u, 285u, 285u, 286u, 287u, 288u, 289u, 290u, 291u};
    powerPointTerrainAnim_.timeline = powerPointTerrainAnim_.frames;
    powerPointTerrainAnim_.loopStart = 0u;
    powerPointTerrainAnim_.ticksPerFrame = 1u;
  }
}

void EncounterScene::loadHermesAnimation(const assets::AssetStore &store) {
  // Load authentic CREATURE_27 Hermes sprite & animation (Creatures/Hermes.spr +
  // Creatures/Hermes.ani) so Hermes animates in-world during scripted dialogues.
  hermesAnimData_.reset();
  try {
    auto sprCheck = store.open("Creatures/Hermes.spr");
    auto aniFile = store.open("Creatures/Hermes.ani");
    if (std::holds_alternative<std::unique_ptr<assets::AssetFile>>(sprCheck) &&
        std::holds_alternative<std::unique_ptr<assets::AssetFile>>(aniFile)) {
      auto &file = std::get<std::unique_ptr<assets::AssetFile>>(aniFile);
      if (file) {
        auto decoded = assets::loadAnimation(*file);
        if (const auto *anim = std::get_if<assets::Animation>(&decoded);
            anim && 72u < anim->starts.size()) {
          HermesAnimData data;
          data.resource = {assets::ResourceKind::creature, "hermes"};
          bool ok = true;
          for (unsigned d = 0u; d < 8u; ++d) {
            auto &dir = data.dirs[d];
            // Stationary anchor (dx, dy) from Block 8 (seq 64..71: in-place hover/fly)
            // so wingbeat frames have zero horizontal root-motion drift.
            const std::uint32_t h0 = anim->starts[64u + d];
            const std::uint32_t h1 = anim->starts[64u + d + 1u];
            for (std::uint32_t r = h0; r < h1 && r < anim->records.size(); ++r) {
              const auto &rec = anim->records[r];
              if (rec.opcode == 0u && rec.argument >= 0) {
                std::int32_t dx = -49, dy = -33;
                std::memcpy(&dx, &rec.metadata[0], sizeof(dx));
                std::memcpy(&dy, &rec.metadata[1], sizeof(dy));
                dir.dx = int(dx);
                dir.dy = int(dy);
                break;
              }
            }
            // Full 6-frame smooth wingbeat cycle from Block 0 (seq 0..7, first 6 frames).
            const std::uint32_t f0 = anim->starts[d];
            const std::uint32_t f1 = anim->starts[d + 1u];
            for (std::uint32_t r = f0;
                 r < f1 && r < anim->records.size() && dir.flyFrames.size() < 6u; ++r) {
              const auto &rec = anim->records[r];
              if (rec.opcode == 0u && rec.argument >= 0)
                dir.flyFrames.push_back(static_cast<std::uint32_t>(rec.argument));
            }
            if (dir.flyFrames.empty()) {
              for (std::uint32_t r = h0;
                   r < h1 && r < anim->records.size() && dir.flyFrames.size() < 6u; ++r) {
                const auto &rec = anim->records[r];
                if (rec.opcode == 0u && rec.argument >= 0)
                  dir.flyFrames.push_back(static_cast<std::uint32_t>(rec.argument));
              }
            }
            // Single static rest frame from Block 36 (seq 288..295: HFLA resting pose)
            // so Hermes holds completely still while perched during dialogue rather than
            // continually flapping up/down (Block 1's [HFLA, HFLD] flap).
            if (296u <= anim->starts.size()) {
              const std::uint32_t s0 = anim->starts[288u + d];
              const std::uint32_t s1 = anim->starts[288u + d + 1u];
              for (std::uint32_t r = s0; r < s1 && r < anim->records.size(); ++r) {
                const auto &rec = anim->records[r];
                if (rec.opcode == 0u && rec.argument >= 0) {
                  dir.perchedFrame = static_cast<std::uint32_t>(rec.argument);
                  dir.hasPerchedFrame = true;
                  break;
                }
              }
            }
            if (!dir.hasPerchedFrame && !dir.flyFrames.empty()) {
              dir.perchedFrame = dir.flyFrames.front();
              dir.hasPerchedFrame = true;
            }
            if (dir.flyFrames.empty())
              ok = false;
          }
          if (ok) {
            const bool alreadyPresent = std::any_of(
                manifest_.assets.begin(), manifest_.assets.end(),
                [&](const auto &entry) {
                  return entry.id.kind == data.resource.kind &&
                         entry.id.name == data.resource.name;
                });
            if (!alreadyPresent) {
              manifest_.assets.push_back(
                  {data.resource,
                   {assets::ResourceImageFormat::sprite, "Creatures/Hermes.spr",
                    "Creatures/Hermes.ani", {}, {}}});
            }
            hermesAnimData_ = std::move(data);
          }
        }
      }
    }
  } catch (const std::exception &) {
  }
}

void EncounterScene::loadBattlefieldSpriteResources(
    const assets::AssetStore &store) {
  // Register authentic battlefield sprite sets:
  //  - Sprites/LordKing.spr + Sprites/LordKing.ani (Lord/King veterancy badges)
  //  - Sprites/flys.spr (buzzing flies over dead physical corpses)
  //  - Sprites/selcur.spr (animated 3D ground order / target cursor ring)
  //  - Creatures/BodyParts/*.spr (all 26 species + Offal/OffalSml/Blob explosion gibs)
  auto registerOptionalSprite = [&](const assets::ResourceId &id, const std::string &sprPath,
                                    const std::optional<std::string> &aniPath = std::nullopt) -> bool {
    auto sprCheck = store.open(sprPath);
    if (!std::holds_alternative<std::unique_ptr<assets::AssetFile>>(sprCheck))
      return false;
    const bool alreadyPresent = std::any_of(
        manifest_.assets.begin(), manifest_.assets.end(),
        [&](const auto &entry) {
          return entry.id.kind == id.kind && entry.id.name == id.name;
        });
    if (!alreadyPresent) {
      manifest_.assets.push_back(
          {id, {assets::ResourceImageFormat::sprite, sprPath, aniPath, {}, {}}});
    }
    return true;
  };

  lordKingVisual_.reset();
  try {
    const assets::ResourceId lkId{assets::ResourceKind::effect, "lordking"};
    if (registerOptionalSprite(lkId, "Sprites/LordKing.spr", "Sprites/LordKing.ani")) {
      LordKingVisual lk;
      lk.resource = lkId;
      auto aniFile = store.open("Sprites/LordKing.ani");
      if (auto *file = std::get_if<std::unique_ptr<assets::AssetFile>>(&aniFile);
          file && *file) {
        auto decoded = assets::loadAnimation(**file);
        if (const auto *anim = std::get_if<assets::Animation>(&decoded);
            anim && 2u < anim->starts.size()) {
          auto parseSeq = [&](unsigned seqIdx, std::vector<std::uint32_t> &frames,
                              std::size_t &loopStart) {
            const std::uint32_t s0 = anim->starts[seqIdx];
            const std::uint32_t s1 = anim->starts[seqIdx + 1u];
            for (std::uint32_t r = s0; r < s1 && r < anim->records.size(); ++r) {
              const auto &rec = anim->records[r];
              if (rec.opcode == 0u && rec.argument >= 0) {
                frames.push_back(static_cast<std::uint32_t>(rec.argument));
              } else if (rec.opcode == 4u && rec.argument < 0 && !frames.empty()) {
                const std::size_t back =
                    std::min<std::size_t>(std::size_t(-rec.argument), frames.size());
                loopStart = frames.size() - back;
              }
            }
          };
          parseSeq(0u, lk.lordFrames, lk.lordLoopStart);
          parseSeq(1u, lk.kingFrames, lk.kingLoopStart);
        }
      }
      if (lk.lordFrames.empty()) {
        for (std::uint32_t f = 29u; f <= 51u; ++f)
          lk.lordFrames.push_back(f);
        lk.lordLoopStart = 11u;
      }
      if (lk.kingFrames.empty()) {
        for (std::uint32_t f = 0u; f <= 28u; ++f)
          lk.kingFrames.push_back(f);
        lk.kingLoopStart = 11u;
      }
      lordKingVisual_ = std::move(lk);
    }
  } catch (const std::exception &) {
  }

  flysResource_.reset();
  try {
    const assets::ResourceId flysId{assets::ResourceKind::ui, "flys"};
    if (registerOptionalSprite(flysId, "Sprites/flys.spr", std::nullopt))
      flysResource_ = flysId;
  } catch (const std::exception &) {
  }

  selcurResource_.reset();
  try {
    const assets::ResourceId selId{assets::ResourceKind::ui, "selcur"};
    if (registerOptionalSprite(selId, "Sprites/selcur.spr", std::nullopt))
      selcurResource_ = selId;
  } catch (const std::exception &) {
  }

  bindings_.ownerMarkerResource.reset();
  bindings_.ownerMarkerFrameCount = 0u;
  bindings_.ownerMarkerMinShade = int(pe32LightConfig_.indicatorLightLevel);
  try {
    auto opened = store.open("Sprites/markers.spr");
    if (auto *file = std::get_if<std::unique_ptr<assets::AssetFile>>(&opened); file && *file) {
      std::array<std::uint8_t, 16> hdr{};
      const auto rd = assets::readExact(**file, hdr.data(), std::int64_t(hdr.size()));
      if (!rd.error.has_value() && rd.transferred >= std::int64_t(hdr.size())) {
        const std::uint32_t frameCount =
            std::uint32_t(hdr[12]) | (std::uint32_t(hdr[13]) << 8) |
            (std::uint32_t(hdr[14]) << 16) | (std::uint32_t(hdr[15]) << 24);
        const assets::ResourceId markerId{assets::ResourceKind::ui, "owner_markers"};
        if (frameCount > 26u &&
            registerOptionalSprite(markerId, "Sprites/markers.spr", std::nullopt)) {
          bindings_.ownerMarkerResource = markerId;
          bindings_.ownerMarkerFrameCount = frameCount;
        }
      }
    }
  } catch (const std::exception &) {
  }

  bodyPartResources_.clear();
  try {
    struct BodyPartEntry {
      unsigned key;
      const char *tag;
      const char *file;
    };
    static constexpr BodyPartEntry kBodyParts[] = {
        {1u, "brownie", "Creatures/BodyParts/Brownie.spr"},
        {2u, "centaur", "Creatures/BodyParts/Centaur.spr"},
        {3u, "elf", "Creatures/BodyParts/Elf.spr"},
        {4u, "griffin", "Creatures/BodyParts/Griffin.spr"},
        {5u, "hero", "Creatures/BodyParts/Hero.spr"},
        {6u, "phoenix", "Creatures/BodyParts/Phoenix.spr"},
        {7u, "unicorn", "Creatures/BodyParts/Unicorn.spr"},
        {8u, "dog", "Creatures/BodyParts/Dog.spr"},
        {9u, "manticore", "Creatures/BodyParts/Manticore.spr"},
        {10u, "redcap", "Creatures/BodyParts/Redcap.spr"},
        {11u, "skeleton", "Creatures/BodyParts/Skeleton.spr"},
        {12u, "vampire", "Creatures/BodyParts/Vampire.spr"},
        {13u, "wraith", "Creatures/BodyParts/Wraith.spr"},
        {14u, "zombie", "Creatures/BodyParts/Zombie.spr"},
        {15u, "bat", "Creatures/BodyParts/Bat.spr"},
        {16u, "basilisk", "Creatures/BodyParts/Basilisk.spr"},
        {17u, "crocodile", "Creatures/BodyParts/Crocodile.spr"},
        {18u, "dragon", "Creatures/BodyParts/Dragon.spr"},
        {19u, "faun", "Creatures/BodyParts/Faun.spr"},
        {20u, "law", "Creatures/BodyParts/Law.spr"},
        {21u, "troll", "Creatures/BodyParts/Troll.spr"},
        {22u, "eye", "Creatures/BodyParts/eye.spr"},
        {23u, "chaos", "Creatures/BodyParts/Chaos.spr"},
        {24u, "offal", "Creatures/BodyParts/Offal.spr"},
        {25u, "offalsml", "Creatures/BodyParts/OffalSml.spr"},
        {26u, "blob", "Creatures/BodyParts/Blob.spr"},
    };
    for (const auto &entry : kBodyParts) {
      auto opened = store.open(entry.file);
      auto *file = std::get_if<std::unique_ptr<assets::AssetFile>>(&opened);
      if (!file || !*file)
        continue;
      std::array<std::uint8_t, 16> hdr{};
      const auto rd = assets::readExact(**file, hdr.data(), std::int64_t(hdr.size()));
      if (rd.error.has_value() || rd.transferred < std::int64_t(hdr.size())) {
        continue;
      }
      const std::uint32_t frameCount =
          std::uint32_t(hdr[12]) | (std::uint32_t(hdr[13]) << 8) |
          (std::uint32_t(hdr[14]) << 16) | (std::uint32_t(hdr[15]) << 24);
      const unsigned partCount = frameCount / 9u;
      if (partCount == 0u)
        continue;
      const assets::ResourceId id{assets::ResourceKind::ui,
                                  std::string("bodypart_") + entry.tag};
      if (registerOptionalSprite(id, entry.file, std::nullopt))
        bodyPartResources_.emplace(entry.key, BodyPartResource{id, partCount});
    }
  } catch (const std::exception &) {
  }
}

void EncounterScene::loadVisualFxCatalogs(const std::filesystem::path &install) {
  printFxCatalog_ = render::canonicalInstalledPrintFxCatalog();
  colorLutConfig_ = render::canonicalInstalledColorLutConfig();
  effectTypeCatalog_ = {};
  objectCatalog_ = {};
  artifactCatalog_ = (encounterProfile_ && !encounterProfile_->artifactCatalog.artifacts.empty())
                         ? encounterProfile_->artifactCatalog
                         : game::canonicalInstalledArtifactCatalog();
  effectAniRecipes_.clear();
  objectAnimOrdinal_.clear();
  objectPickupRecipes_.clear();
  foodEatRecipes_.clear();
  artifactTeleportRecipe_.reset();
  floatingDigitRecipes_.clear();
  authenticSpellIds_.clear();
  bindings_.worldObjectVisuals.clear();
  bindings_.extendedSpellVisuals.clear();
  bindings_.levitatePlatformVisuals = {};
  bindings_.burningFlameVisuals = {};
  bindings_.excaliburOverlayVisuals = {};
  bindings_.ownerMarkerResource.reset();
  bindings_.ownerMarkerFrameCount = 0u;
  pe32VfxConfig_ = render::Pe32VfxConfig::retailDefaults();
  pe32LightConfig_ = render::Pe32LightConfig::retailDefaults();
  pe32SelectTolerance_ = render::kPe32RetailSelectTolerance;
  if (!install.empty()) {
    auto storeRes = assets::AssetStore::create(install);
    if (const auto *store = std::get_if<assets::AssetStore>(&storeRes)) {
      loadEncryptedBundleAndChaosConfig(*store);
      loadEffectAniCatalogAndBindings(*store);
      loadPowerPointTerrainAnim(*store);
      loadHermesAnimation(*store);
      loadBattlefieldSpriteResources(*store);
    }
  }
  bindings_.colorLutConfig = colorLutConfig_;
}

void EncounterScene::populateArtAtlasEffectSpecs() {
  art_.worldObjectAnimSpecs.clear();
  art_.spellEffectAnimSpecs.clear();
  for (const auto &[objType, ordinal] : objectAnimOrdinal_) {
    if (ordinal >= effectAniRecipes_.size())
      continue;
    const auto &rec = effectAniRecipes_[ordinal];
    if (rec.spriteFrames.empty())
      continue;
    art_.worldObjectAnimSpecs[objType] =
        EncounterArtAtlas::EffectAniFrameSpec{rec.assetIndex, rec.printer, rec.spriteFrames};
  }
  auto addSpellAtlas = [&](unsigned spellId, std::uint32_t ordinal) {
    if (ordinal == reconstruction::NoEffectAnimation || ordinal >= effectAniRecipes_.size())
      return;
    const auto &rec = effectAniRecipes_[ordinal];
    if (rec.spriteFrames.empty())
      return;
    art_.spellEffectAnimSpecs[spellId] =
        EncounterArtAtlas::EffectAniFrameSpec{rec.assetIndex, rec.printer, rec.spriteFrames};
  };
  const std::vector<std::uint32_t> noClasses;
  addSpellAtlas(71u, reconstruction::selectEffectAnimation(2u, 71u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(62u, reconstruction::selectEffectAnimation(5u, 62u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(89u, reconstruction::selectEffectAnimation(2u, 89u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(33u, 42u);
  addSpellAtlas(34u, reconstruction::selectEffectAnimation(35u, 34u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(35u, reconstruction::selectEffectAnimation(0u, 35u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(38u, reconstruction::selectEffectAnimation(0u, 38u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(41u, reconstruction::selectEffectAnimation(0u, 41u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(42u, reconstruction::selectEffectAnimation(0u, 42u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(43u, reconstruction::selectEffectAnimation(0u, 43u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(44u, reconstruction::selectEffectAnimation(0u, 44u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(50u, reconstruction::selectEffectAnimation(0u, 50u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(54u, reconstruction::selectEffectAnimation(0u, 54u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(58u, 6u); // Fire -> ANI_6 (EFFECTS3 TRANSPARENT flame)
  addSpellAtlas(68u, reconstruction::selectEffectAnimation(0u, 68u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(69u, 24u);
  addSpellAtlas(70u, 25u);
  addSpellAtlas(72u, 60u);
  addSpellAtlas(73u, reconstruction::selectEffectAnimation(0u, 73u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(74u, reconstruction::selectEffectAnimation(0u, 74u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(75u, 10u);
  addSpellAtlas(77u, reconstruction::selectEffectAnimation(0u, 77u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(79u, reconstruction::selectEffectAnimation(0u, 79u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(81u, 72u);
  addSpellAtlas(82u, reconstruction::selectEffectAnimation(0u, 82u, noClasses, UINT32_MAX, noClasses));
  addSpellAtlas(87u, 66u);
  addSpellAtlas(88u, 66u);
  addSpellAtlas(91u, 26u);
  addSpellAtlas(92u, 24u);
  addSpellAtlas(97u, 30u);
}

bool EncounterScene::hasAuthenticObjectSprite(unsigned objectType) const {
  if (bindings_.worldObjectVisuals.find(objectType) != bindings_.worldObjectVisuals.end())
    return true;
  if (art_.hasWorldObjectSprite(objectType))
    return true;
  const auto it = objectAnimOrdinal_.find(objectType);
  return it != objectAnimOrdinal_.end() && it->second < effectAniRecipes_.size() &&
         !effectAniRecipes_[it->second].cycleStates.empty();
}

bool EncounterScene::hasDepthSortedObjectSprite(unsigned objectType) const {
  const auto it = bindings_.worldObjectVisuals.find(objectType);
  return it != bindings_.worldObjectVisuals.end() && !it->second.cycleStates.empty();
}

bool EncounterScene::hasAuthenticSpellEffectSprite(unsigned spellId) const {
  if (authenticSpellIds_.count(spellId) != 0u)
    return true;
  if (bindings_.extendedSpellVisuals.find(spellId) != bindings_.extendedSpellVisuals.end())
    return true;
  if (bindings_.creatureProjectileVisuals.find(spellId) != bindings_.creatureProjectileVisuals.end())
    return true;
  return art_.hasSpellEffectSprite(spellId);
}

bool EncounterScene::hasDepthSortedSpellEffectSprite(unsigned spellId) const {
  const auto it = bindings_.extendedSpellVisuals.find(spellId);
  return it != bindings_.extendedSpellVisuals.end() && !it->second.cycleStates.empty();
}

std::string EncounterScene::worldObjectDisplayName(unsigned objectType) const {
  if (const auto *spec = artifactCatalog_.find(objectType); spec && !spec->name.empty())
    return spec->name;
  return {};
}
} // namespace mnm::scene
