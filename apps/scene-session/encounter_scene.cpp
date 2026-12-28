#include "encounter_scene_internal.hpp"
#include "../command-session/native_geometry.hpp"
#include "../native-encounter/encounter_combat_api.hpp"
#include "../native-encounter/encounter_profile.hpp"
#include "../native-encounter/spell_catalog.hpp"
#include "../../assets/persistence.hpp"
#include "../../reconstruction/rendering/terrain_camera.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <stdexcept>

namespace mnm::scene {
namespace {
const assets::ResourceId body{assets::ResourceKind::creature, "crocodile"};
SceneManifest plainsManifest(std::size_t animations, bool roster) {
  SceneManifest manifest;
  manifest.terrain = {assets::ResourceKind::terrain, "celtic/plains"};
  manifest.assets = {
      {manifest.terrain,
       {assets::ResourceImageFormat::sprite, "Realms/Celtic/Plains/Terrain.spr",
        {}, "Realms/Celtic/Plains/Terrain.ttd", {}}},
      {body,
       {assets::ResourceImageFormat::sprite, "Creatures/Crocodile.spr",
        "Creatures/crocodile.ani", {}, {}}}};
  manifest.terrainAnimation = "Realms/Celtic/Plains/terrain.ani";
  manifest.nativeAnimations.push_back(body);
  manifest.viewport = {0, 0, 768, 432};
  if (animations > 1) {
    manifest.viewport = {0, 0, 1120, 640};
    // Match the exact registry order in decodeWizardInputs.
    for (unsigned i = 1; i < animations; ++i) {
      const bool faun = roster && i + 1 == animations;
      const auto path = faun ? "Creatures/faun"
                             : i == 1 ? "Creatures/Greek Male"
                                      : "Sprites/Effects" + std::to_string(i - 2);
      const assets::ResourceId id{
          faun || i == 1 ? assets::ResourceKind::creature : assets::ResourceKind::effect,
          faun ? "faun" : i == 1 ? "greek-male" : "effects" + std::to_string(i - 2)};
      manifest.nativeAnimations.push_back(id);
      manifest.assets.push_back({id, {assets::ResourceImageFormat::sprite,
                                      path + ".spr", path + ".ani", {}, {}}});
    }
  }
  manifest.autoFocus = false;
  manifest.lightPlayer = -1;
  manifest.admission.forceVisible = true;

  return manifest;
}

std::string canonicalResourceName(std::string text) {
  for (char &ch : text) {
    if (ch >= 'A' && ch <= 'Z')
      ch = char(ch - 'A' + 'a');
    else if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '/' || ch == '-' || ch == '_'))
      ch = '-';
  }
  return text;
}

std::string spritePathForAnimation(const char *animationPath) {
  std::string path(animationPath);
  if (path.size() >= 4 &&
      canonicalResourceName(path.substr(path.size() - 4)) == "-ani")
    path.replace(path.size() - 4, 4, ".spr");
  return path;
}

std::string trimWizardAnimBase(std::string raw) {
  for (char &ch : raw) {
    if (ch == '\\')
      ch = '/';
  }
  const auto slash = raw.rfind('/');
  if (slash != std::string::npos)
    raw = raw.substr(slash + 1);
  if (raw.size() >= 4) {
    const std::string ext = canonicalResourceName(raw.substr(raw.size() - 4));
    if (ext == "-ani" || ext == "-spr")
      raw.resize(raw.size() - 4);
  }
  while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front())))
    raw.erase(raw.begin());
  while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back())))
    raw.pop_back();
  return raw.empty() ? std::string("Greek Male") : raw;
}

assets::ResourceId wizardResourceIdForAnim(const std::string &animBase) {
  return {assets::ResourceKind::creature, "wizard-" + canonicalResourceName(animBase)};
}

void bindWizardOwnerResources(NativeSceneSourceBindings &bindings,
                              const encounter::Profile &profile) {
  bindings.wizardOwnerResources.fill(std::nullopt);
  if (!encounter::isRealmBattle(profile.bytes))
    return;
  const std::size_t count = std::min<std::size_t>(profile.allWizardAnimFiles.size(), 8u);
  for (std::size_t w = 0; w < count; ++w) {
    if (profile.allWizardAnimFiles[w].empty())
      continue;
    bindings.wizardOwnerResources[w] =
        wizardResourceIdForAnim(trimWizardAnimBase(profile.allWizardAnimFiles[w]));
  }
}

SceneManifest realmSceneManifest(const encounter::Profile &profile,
                                 const std::string &explicitTerrainDir = {}) {
  std::string terrainRoot = "Realms/Celtic/Plains";
  if (!explicitTerrainDir.empty()) {
    terrainRoot = explicitTerrainDir;
    while (!terrainRoot.empty() && terrainRoot.back() == '/')
      terrainRoot.pop_back();
  } else if (!profile.terrainSpriteDir.empty()) {
    terrainRoot = profile.terrainSpriteDir;
    while (!terrainRoot.empty() && terrainRoot.back() == '/')
      terrainRoot.pop_back();
  } else if (!profile.realmLabel.empty()) {
    const auto slash = profile.realmLabel.rfind('/');
    if (slash != std::string::npos && slash > 0)
      terrainRoot = "Realms/" + profile.realmLabel.substr(0, slash);
  }
  SceneManifest manifest;
  manifest.terrain = {assets::ResourceKind::terrain, canonicalResourceName(terrainRoot)};
  manifest.assets.push_back(
      {manifest.terrain,
       {assets::ResourceImageFormat::sprite, terrainRoot + "/Terrain.spr",
        {}, terrainRoot + "/Terrain.ttd", {}}});
  manifest.terrainAnimation = terrainRoot + "/terrain.ani";
  manifest.viewport = {0, 0, 1120, 640};

  std::unordered_map<unsigned, unsigned> assetToSpecies;
  if (encounter::isRealmBattle(profile.bytes)) {
    for (const auto &[typeId, sp] : profile.dynamicSpecies)
      assetToSpecies[sp.nativeType.bodyAsset] = typeId;
  } else {
    for (unsigned typeId : encounter::allCreatureSpecies()) {
      const auto &nt = profile.native.types[typeId];
      if (nt.width > 0 && nt.bodyAsset < profile.native.animation.size())
        assetToSpecies[nt.bodyAsset] = typeId;
    }
  }
  std::unordered_map<unsigned, std::string> assetToWizardAnim;
  for (const auto &[key, entry] : profile.wizardAnimMotionSamples) {
    if (entry.animationAsset < profile.native.animation.size()) {
      assetToWizardAnim[entry.animationAsset] =
          entry.animBase.empty() ? key : entry.animBase;
    }
  }
  auto addManifestAssetOnce = [&](const assets::ResourceId &id,
                                  const assets::ResourceRecipe &recipe) {
    const bool alreadyPresent = std::any_of(
        manifest.assets.begin(), manifest.assets.end(),
        [&](const auto &entry) {
          return entry.id.kind == id.kind && entry.id.name == id.name;
        });
    if (!alreadyPresent)
      manifest.assets.push_back({id, recipe});
  };

  for (unsigned i = 0; i < profile.native.animation.size(); ++i) {
    if (encounter::isRealmBattle(profile.bytes) && i == 0) {
      const std::string animBase =
          trimWizardAnimBase(!profile.allWizardAnimFiles.empty() && !profile.allWizardAnimFiles[0].empty()
                                 ? profile.allWizardAnimFiles[0]
                                 : profile.wizardAnimFiles[0]);
      const assets::ResourceId id = wizardResourceIdForAnim(animBase);
      manifest.nativeAnimations.push_back(id);
      addManifestAssetOnce(
          id, {assets::ResourceImageFormat::sprite, "Creatures/" + animBase + ".spr",
               "Creatures/" + animBase + ".ani", {}, {}});
      continue;
    }
    if (const auto wit = assetToWizardAnim.find(i); wit != assetToWizardAnim.end()) {
      const std::string animBase = trimWizardAnimBase(wit->second);
      const assets::ResourceId id = wizardResourceIdForAnim(animBase);
      manifest.nativeAnimations.push_back(id);
      addManifestAssetOnce(
          id, {assets::ResourceImageFormat::sprite, "Creatures/" + animBase + ".spr",
               "Creatures/" + animBase + ".ani", {}, {}});
      continue;
    }
    if (const auto it = assetToSpecies.find(i); it != assetToSpecies.end()) {
      const auto meta = encounter::speciesMetadata(it->second);
      if (!meta)
        throw std::invalid_argument("Missing species metadata for scene animation");
      const assets::ResourceId id{assets::ResourceKind::creature,
                                  canonicalResourceName(meta->name)};
      manifest.nativeAnimations.push_back(id);
      addManifestAssetOnce(
          id, {assets::ResourceImageFormat::sprite,
               spritePathForAnimation(meta->animationPath),
               meta->animationPath, {}, {}});
      continue;
    }
    if (encounter::isRealmBattle(profile.bytes)) {
      const unsigned effectIndex = i - 1;
      const assets::ResourceId id{assets::ResourceKind::effect,
                                  "effects" + std::to_string(effectIndex)};
      const std::string base = "Sprites/Effects" + std::to_string(effectIndex);
      manifest.nativeAnimations.push_back(id);
      addManifestAssetOnce(
          id, {assets::ResourceImageFormat::sprite, base + ".spr",
               base + ".ani", {}, {}});
      continue;
    }
    throw std::invalid_argument("Unmapped scene animation asset index");
  }

  // Register distinct per-wizard sprite/animation pairs (e.g. CelticWizard, Medwizard01)
  // alongside the player wizard so campaign enemy wizards render with their authentic .wzd sprites.
  if (encounter::isRealmBattle(profile.bytes) && profile.allWizardAnimFiles.size() > 1u) {
    const std::size_t count = std::min<std::size_t>(profile.allWizardAnimFiles.size(), 8u);
    for (std::size_t w = 1; w < count; ++w) {
      if (profile.allWizardAnimFiles[w].empty())
        continue;
      const std::string animBase = trimWizardAnimBase(profile.allWizardAnimFiles[w]);
      const assets::ResourceId id = wizardResourceIdForAnim(animBase);
      const bool alreadyPresent = std::any_of(
          manifest.assets.begin(), manifest.assets.end(),
          [&](const auto &entry) {
            return entry.id.kind == id.kind && entry.id.name == id.name;
          });
      if (!alreadyPresent) {
        manifest.assets.push_back(
            {id, {assets::ResourceImageFormat::sprite, "Creatures/" + animBase + ".spr",
                  "Creatures/" + animBase + ".ani", {}, {}}});
      }
    }
  }

  manifest.shading.count = 32;
  if (profile.waterLevel > 0u) {
    manifest.blueTerrainPalette = reconstruction::BlueTerrainPaletteConfig{
        40, 60, 2.2, {-0.1, 0.1, 0.6}};
  }
  manifest.autoFocus = false;
  manifest.lightPlayer = -1;
  manifest.admission.forceVisible = true;
  // Exact Chaos.exe default detail tier (0x00689995 = 2): admits tier-2 roofs and
  // tall trees in mode == 1 instead of silently dropping (flags8 & 3) == 2 cells.
  manifest.admission.player = 2u;
  if (encounter::isRealmBattle(profile.bytes)) {
    // Retail Chaos.exe clears dungeon/cutaway void regions to pure black rather than
    // the synthetic 0x2124 debug slate used by standalone fixture tests.
    manifest.backgroundPixel = 0u;
  }
  return manifest;
}

game::CreatureRuleSession restore(game::State saved,
                                  const encounter::Profile &profile) {
  game::World world(0);
  world.restore(std::move(saved));
  return {std::move(world), encounter::runtime(profile)};
}

assets::AssetStore assetStore(const std::filesystem::path &root) {
  auto result = assets::AssetStore::create(root);
  if (const auto *error = std::get_if<assets::Error>(&result))
    throw std::runtime_error(error->detail);
  return std::get<assets::AssetStore>(std::move(result));
}
} // namespace

EncounterScene EncounterScene::open(const std::filesystem::path &install,
                                    const std::filesystem::path &checkpoint) {
  return {install, game::readSnapshot(checkpoint)};
}

EncounterScene EncounterScene::createMission(const std::filesystem::path &install,
                                             const encounter::InstalledMissionLoadOptions &options,
                                             QOpenGLContext *shareContext,
                                             QOffscreenSurface *externalSurface) {
  auto loaded = encounter::loadInstalledCampaignMission(install, options);
  auto mission = loaded.start(options.seed);
  return EncounterScene(MissionTag{}, install, std::move(loaded), std::move(mission),
                        shareContext, externalSurface);
}

EncounterScene EncounterScene::openMission(const std::filesystem::path &install,
                                           const encounter::InstalledMissionLoadOptions &options,
                                           const std::filesystem::path &checkpointPath,
                                           QOpenGLContext *shareContext,
                                           QOffscreenSurface *externalSurface) {
  auto loaded = encounter::loadInstalledCampaignMission(install, options);
  const auto bytes = encounter::readMissionCheckpointFile(checkpointPath);
  const auto cp = encounter::decodeMissionCheckpoint(bytes);
  if (!cp.simulationState.campaign.empty() && loaded.profile.bytes != cp.simulationState.campaign) {
    loaded.profile = encounter::decodeInputs(cp.simulationState.campaign);
    encounter::populateWizardAnimMotionBanks(install, loaded.profile);
  }
  auto mission = loaded.resume(bytes);
  return EncounterScene(MissionTag{}, install, std::move(loaded), std::move(mission),
                        shareContext, externalSurface);
}

std::unique_ptr<EncounterScene> EncounterScene::createMissionUnique(
    const std::filesystem::path &install,
    const encounter::InstalledMissionLoadOptions &options,
    QOpenGLContext *shareContext,
    QOffscreenSurface *externalSurface,
    std::optional<reconstruction::TerrainViewport> viewportOverride) {
  auto loaded = encounter::loadInstalledCampaignMission(install, options);
  auto mission = loaded.start(options.seed);
  return std::unique_ptr<EncounterScene>(new EncounterScene(
      MissionTag{}, install, std::move(loaded), std::move(mission),
      shareContext, externalSurface, viewportOverride));
}

std::unique_ptr<EncounterScene> EncounterScene::openMissionUnique(
    const std::filesystem::path &install,
    const encounter::InstalledMissionLoadOptions &options,
    const std::filesystem::path &checkpointPath,
    QOpenGLContext *shareContext,
    QOffscreenSurface *externalSurface) {
  auto loaded = encounter::loadInstalledCampaignMission(install, options);
  const auto bytes = encounter::readMissionCheckpointFile(checkpointPath);
  const auto cp = encounter::decodeMissionCheckpoint(bytes);
  if (!cp.simulationState.campaign.empty() && loaded.profile.bytes != cp.simulationState.campaign) {
    loaded.profile = encounter::decodeInputs(cp.simulationState.campaign);
    encounter::populateWizardAnimMotionBanks(install, loaded.profile);
  }
  auto mission = loaded.resume(bytes);
  return std::unique_ptr<EncounterScene>(new EncounterScene(
      MissionTag{}, install, std::move(loaded), std::move(mission), shareContext, externalSurface));
}

std::unique_ptr<EncounterScene> EncounterScene::openMissionFromBytes(
    const std::filesystem::path &install,
    const encounter::InstalledMissionLoadOptions &options,
    const game::Bytes &checkpointBytes,
    QOpenGLContext *shareContext,
    QOffscreenSurface *externalSurface,
    std::optional<reconstruction::TerrainViewport> viewportOverride) {
  auto loaded = encounter::loadInstalledCampaignMission(install, options);
  const auto cp = encounter::decodeMissionCheckpoint(checkpointBytes);
  if (!cp.simulationState.campaign.empty() && loaded.profile.bytes != cp.simulationState.campaign) {
    loaded.profile = encounter::decodeInputs(cp.simulationState.campaign);
    encounter::populateWizardAnimMotionBanks(install, loaded.profile);
  }
  auto mission = loaded.resume(checkpointBytes);
  return std::unique_ptr<EncounterScene>(new EncounterScene(
      MissionTag{}, install, std::move(loaded), std::move(mission),
      shareContext, externalSurface, viewportOverride));
}

EncounterScene::EncounterScene(MissionTag, const std::filesystem::path &install,
                               encounter::LoadedCampaignMission loaded,
                               encounter::CampaignMissionSession mission,
                               QOpenGLContext *shareContext,
                               QOffscreenSurface *externalSurface,
                               std::optional<reconstruction::TerrainViewport> viewportOverride)
    : simulation_([&] {
        manifest_ = realmSceneManifest(loaded.profile, loaded.terrainSpriteDir);
        manifest_.admission.player = std::clamp(loaded.startDetailLevel, 1u, 3u);
        if (viewportOverride)
          manifest_.viewport = *viewportOverride;
        bindings_ = nativeSceneBindings(loaded.profile.native, manifest_.nativeAnimations,
                                        loaded.profile.initial.native.profileStamp);
        bindings_.crocodileViewZero = false;
        bindings_.visualElevationAndShadows = true;
        bindings_.enableStatusPrintFx = true;
        bindings_.terrainDetailLevel = manifest_.admission.player;
        bindings_.navigationSeal = loaded.profile.navigationSeal;
        bindWizardOwnerResources(bindings_, loaded.profile);
        encounterProfile_ = std::make_shared<const encounter::Profile>(loaded.profile);
        profile_ = std::make_shared<const command_session::NativeCreatureProfile>(
            encounterProfile_->native);
        return restore(mission.session().exportState(), *encounterProfile_);
      }()),
      loadedMission_(std::make_unique<encounter::LoadedCampaignMission>(std::move(loaded))),
      mission_(std::make_unique<encounter::CampaignMissionSession>(std::move(mission))),
      gl_(shareContext, externalSurface) {
  auto &manifest = manifest_;
  const auto &c = committed();
  inWorldAmbientEnvironment_ = true;
  ambientWeather_ = resolveEncounterWeatherConfig(
      loadedMission_->realm, loadedMission_->regionId);
  loadVisualFxCatalogs(install);
  seedPrintFxTracker(c);
  populateTransientEffectBindings(bindings_, c);
  auto source = nativeSceneSnapshot(c, bindings_, epoch_, ++revision_);
  const auto &d = source.dimensions;
  reconstruction::bindTerrainCamera(manifest.camera, d.x, d.y, d.z);
  reconstruction::setTerrainCameraViewport(manifest.camera, manifest.viewport);
  reconstruction::expandTerrainCameraWindow(manifest.camera, d.x, d.y, d.z, manifest.viewport);
  manifest.camera.wrapColumnPriority = std::int32_t(d.x) * 32;
  manifest.camera.wrapRowPriority = std::int32_t(d.y) * 32;
  manifest.camera.specialLayer =
      (encounterProfile_ && encounterProfile_->waterLevel > 0u &&
       encounterProfile_->waterLevel < unsigned(d.z))
          ? encounterProfile_->waterLevel
          : 0u;
  if (!c.world.creatures.empty()) {
    const auto focus = c.world.creatures.at(0).ai.position;
    reconstruction::setTerrainCameraCellPosition(
        manifest.camera, d.x, d.y, d.z, focus.x, focus.y, focus.z);
  }
  SceneSessionLimits limits;
  limits.entities = 8192;
  limits.draws = std::max<std::size_t>(sceneDrawLimit_, 32768u);
  limits.rendering.draws = limits.draws;
  bindings_.maxEntities = limits.entities;
  limits.rendering.cache.indexedAtlas = true;
  limits.rendering.cache.pixels = 32ULL * 1024 * 1024;
  limits.rendering.cache.atlasFrames = 8192;
  limits.rendering.cacheColourRectangles = true;
  limits.rendering.colourCacheSlots = 256;
  limits.resources.residentResources = 256;
  limits.resources.decodedBytes = 256ULL * 1024 * 1024;
  // EncounterScene::buildTerrainMap animates all flags10 & 8 linked terrain cells
  // from encounterProfile_->linkedTerrainAnimations every tick. Cells restored from
  // retail .sav files (Map::Save 0x00501a60) retain bit 8 on resolved TTD sprite
  // frames rather than raw TERRAIN.ANI sequence IDs, so strip bit 8 before passing
  // source.terrain to EntityMap to avoid out-of-range sequence lookups.
  if (source.terrain) {
    for (auto &cell : source.terrain->cells)
      cell.flags10 &= ~std::uint16_t(8u);
  }
  scene_ = std::make_unique<SceneSession>(
      gl_, assetStore(install), manifest, limits,
      source.terrain, SceneMapInputKind::assetSequences);
  if (encounterProfile_)
    prewarmEncounterResources();
  art_ = loadEncounterArtAtlas(install);
  populateArtAtlasEffectSpecs();
  baseCrocodileViewZero_ = bindings_.crocodileViewZero;
  updateMinimapVisibility(c);
  if (inWorldFogOfWar_ && !currentVisibility_.empty()) {
    bindings_.visibilityMask = currentVisibility_;
    lastBoundVisibilityRevision_ = visibilityRevision_;
    lastBoundFowEnabled_ = true;
  } else {
    bindings_.visibilityMask.clear();
    lastBoundVisibilityRevision_ = visibilityRevision_;
    lastBoundFowEnabled_ = false;
  }
  syncActivePrintFxBindings();
  populateTransientEffectBindings(bindings_, c);
  const auto sharedTerrain = prepareSharedTerrain(c);
  tick_ = c.native.tick;
  preparedTick_ = c.native.tick;
  source = nativeSceneSnapshot(c, bindings_, epoch_, ++revision_, 0u, &sharedTerrain);
  source.committedTerrainRevision = cachedTerrainContentRevision_;
  source.committedTerrainGeometryRevision = cachedTerrainGeometryRevision_;
  publish(std::move(source), &c);
}

EncounterScene::EncounterScene(const std::filesystem::path &install,
                               game::State saved,
                               QOpenGLContext *shareContext,
                               QOffscreenSurface *externalSurface)
    : simulation_([&] {
        const bool realmBattle = encounter::isRealmBattle(saved.campaign);
        const bool realmMap = encounter::isRealmMapSkirmish(saved.campaign);
        const bool speciesSkirmish = encounter::isSpeciesSkirmish(saved.campaign);
        if (realmBattle || realmMap || speciesSkirmish) {
          auto profile = encounter::decodeInputs(saved.campaign);
          if (realmBattle)
            encounter::populateWizardAnimMotionBanks(install, profile);
          manifest_ = realmSceneManifest(profile);
          bindings_ = nativeSceneBindings(profile.native, manifest_.nativeAnimations,
                                          profile.initial.native.profileStamp);
          bindings_.crocodileViewZero = false;
          bindings_.visualElevationAndShadows = true;
          bindings_.enableStatusPrintFx = true;
          bindings_.navigationSeal = profile.navigationSeal;
          bindWizardOwnerResources(bindings_, profile);
          encounterProfile_ = std::make_shared<const encounter::Profile>(std::move(profile));
          auto session = restore(std::move(saved), *encounterProfile_);
          profile_ = std::make_shared<const command_session::NativeCreatureProfile>(
              encounterProfile_->native);
          return session;
        }
        const bool mana = encounter::isManaBattle(saved.campaign);
        const bool mixed = mana || (saved.campaign.size() >= 8 &&
            std::equal(saved.campaign.begin(), saved.campaign.begin() + 8, "MNMWIZ01"));
        auto installed = mixed ? encounter::battleInputs(install, encounter::battleMode(saved.campaign))
                               : encounter::loadInputs(install, {0, 0, 12, 12});
        if (saved.campaign != installed)
          throw std::invalid_argument(
              mixed ? "Checkpoint does not match the installed 32x32 wizard profile" :
              "Checkpoint does not match the installed 12x12 Plains encounter profile");
        auto profile = encounter::decodeInputs(std::move(installed));
        manifest_ = plainsManifest(profile.native.animation.size(),
                                   encounter::isRosterBattle(profile.bytes));
        bindings_ = nativeSceneBindings(profile.native, manifest_.nativeAnimations,
                                        profile.initial.native.profileStamp);
        bindings_.crocodileViewZero = true;
        if (mixed)
          bindings_.navigationSeal = std::move(profile.navigationSeal);
        auto session = restore(std::move(saved), profile);
        profile_ = std::make_shared<const command_session::NativeCreatureProfile>(
            std::move(profile.native));
        return session;
      }()),
      gl_(shareContext, externalSurface) {
  auto &manifest = manifest_;
  const auto &c = committed();
  if (encounterProfile_) {
    inWorldAmbientEnvironment_ = true;
    ambientWeather_ = resolveEncounterWeatherConfig(encounterProfile_->realmLabel, 0);
  } else if (!c.native.wizards) {
    // Minimal 12x12 Plains Crocodile-only checkpoints render pure terrain + actor
    // SPR parity without transient spell/blood/fly/gib overlay sprites.
    inWorldSpellVfx_ = false;
  }
  loadVisualFxCatalogs(install);
  seedPrintFxTracker(c);
  populateTransientEffectBindings(bindings_, c);
  auto source = nativeSceneSnapshot(c, bindings_, epoch_, ++revision_);
  const auto &d = source.dimensions;
  reconstruction::bindTerrainCamera(manifest.camera, d.x, d.y, d.z);
  reconstruction::setTerrainCameraViewport(manifest.camera, manifest.viewport);
  reconstruction::expandTerrainCameraWindow(manifest.camera, d.x, d.y, d.z, manifest.viewport);
  manifest.camera.wrapColumnPriority = std::int32_t(d.x) * 32;
  manifest.camera.wrapRowPriority = std::int32_t(d.y) * 32;
  manifest.camera.specialLayer =
      (encounterProfile_ && encounterProfile_->waterLevel > 0u &&
       encounterProfile_->waterLevel < unsigned(d.z))
          ? encounterProfile_->waterLevel
          : 0u;
  if (encounterProfile_ && !c.world.creatures.empty()) {
    const auto focus = c.world.creatures.at(0).ai.position;
    reconstruction::setTerrainCameraCellPosition(
        manifest.camera, d.x, d.y, d.z, focus.x, focus.y, focus.z);
  } else {
    reconstruction::setTerrainCameraCellPosition(
        manifest.camera, d.x, d.y, d.z, c.native.wizards ? 5 : d.x / 2,
        c.native.wizards ? 4 : d.y / 2, 3);
  }
  SceneSessionLimits limits;
  limits.entities = 8192;
  limits.draws = std::max<std::size_t>(sceneDrawLimit_, 32768u);
  limits.rendering.draws = limits.draws;
  bindings_.maxEntities = limits.entities;
  limits.rendering.cache.indexedAtlas = bool(c.native.wizards) || bool(encounterProfile_);
  if (limits.rendering.cache.indexedAtlas) {
    limits.rendering.cache.pixels = 32ULL * 1024 * 1024;
    limits.rendering.cache.atlasFrames = 8192;
  }
  limits.rendering.cacheColourRectangles = true;
  limits.rendering.colourCacheSlots = 256;
  limits.resources.residentResources = 256;
  limits.resources.decodedBytes = 256ULL * 1024 * 1024;
  // EncounterScene::buildTerrainMap animates all flags10 & 8 linked terrain cells
  // from encounterProfile_->linkedTerrainAnimations every tick. Cells restored from
  // retail .sav files (Map::Save 0x00501a60) retain bit 8 on resolved TTD sprite
  // frames rather than raw TERRAIN.ANI sequence IDs, so strip bit 8 before passing
  // source.terrain to EntityMap to avoid out-of-range sequence lookups.
  if (source.terrain) {
    for (auto &cell : source.terrain->cells)
      cell.flags10 &= ~std::uint16_t(8u);
  }
  scene_ = std::make_unique<SceneSession>(
      gl_, assetStore(install), manifest, limits,
      source.terrain, SceneMapInputKind::assetSequences);
  if (encounterProfile_)
    prewarmEncounterResources();
  art_ = loadEncounterArtAtlas(install);
  populateArtAtlasEffectSpecs();
  baseCrocodileViewZero_ = bindings_.crocodileViewZero;
  updateMinimapVisibility(c);
  if (inWorldFogOfWar_ && !currentVisibility_.empty()) {
    bindings_.visibilityMask = currentVisibility_;
    lastBoundVisibilityRevision_ = visibilityRevision_;
    lastBoundFowEnabled_ = true;
  } else {
    bindings_.visibilityMask.clear();
    lastBoundVisibilityRevision_ = visibilityRevision_;
    lastBoundFowEnabled_ = false;
  }
  syncActivePrintFxBindings();
  populateTransientEffectBindings(bindings_, c);
  const auto sharedTerrain = prepareSharedTerrain(c);
  tick_ = c.native.tick;
  preparedTick_ = c.native.tick;
  source = nativeSceneSnapshot(c, bindings_, epoch_, ++revision_, 0u, &sharedTerrain);
  source.committedTerrainRevision = cachedTerrainContentRevision_;
  source.committedTerrainGeometryRevision = cachedTerrainGeometryRevision_;
  publish(std::move(source), &c);
}

std::shared_ptr<const assets::MapAsset> EncounterScene::prepareSharedTerrain(
    const command_session::Continuation &state) {
  const auto dims = state.world.dimensions;
  const std::uint32_t animWorldTick =
      state.native.tick + (mission_ ? mission_->savedWorldCounter() : 0u);
  std::uint32_t ppAnimFrame = 0xFFFFu;
  if (encounterProfile_ && profile_ && !powerPointTerrainAnim_.empty()) {
    const unsigned f = powerPointTerrainAnim_.frameAt(animWorldTick);
    if (f < profile_->terrain.size() && profile_->terrain[f].classification_94 == 16)
      ppAnimFrame = f;
  }
  std::uint64_t portalSignature = 0u;
  if (mission_ && profile_ && 0x16eu < profile_->terrain.size()) {
    for (const auto &portal : mission_->portals()) {
      if (!portal.open)
        continue;
      portalSignature = portalSignature * 1099511628211ull ^
                        (static_cast<std::uint64_t>(portal.arenaPosition.x & 0xff) |
                         (static_cast<std::uint64_t>(portal.arenaPosition.y & 0xff) << 8) |
                         (static_cast<std::uint64_t>(portal.arenaPosition.z & 0xff) << 16) |
                         (static_cast<std::uint64_t>(portal.eventId) << 24));
    }
  }
  const BaseTerrainKey baseKey{state.auxSessionId, state.native.cellEpoch,
                               dims.x, dims.y, dims.z, state.native.cells.size(),
                               portalSignature};
  const bool baseMatches = cachedTerrainBuffers_[0] && (cachedBaseTerrainKey_ == baseKey);
  const auto applyAnimatedOverlay = [&](assets::MapAsset &dstMap) {
    for (const auto &entry : cachedAnimatedFlagCells_) {
      if (entry.index >= dstMap.cells.size() || entry.seqId >= terrainAnimSequences_.size())
        continue;
      const auto &seq = terrainAnimSequences_[entry.seqId];
      if (seq.empty())
        continue;
      const std::uint16_t frameDef = seq.frameAt(animWorldTick);
      if (!profile_ || frameDef < profile_->terrain.size())
        dstMap.cells[entry.index].definition = frameDef;
    }
    for (const auto &entry : cachedLinkedAnimCells_) {
      if (entry.index >= dstMap.cells.size() || entry.seqId >= terrainAnimSequences_.size())
        continue;
      const auto &seq = terrainAnimSequences_[entry.seqId];
      if (seq.empty())
        continue;
      const std::uint16_t frameDef = seq.frameAt(animWorldTick);
      if (!profile_ || frameDef < profile_->terrain.size())
        dstMap.cells[entry.index].definition = frameDef;
    }
    if (ppAnimFrame != 0xFFFFu) {
      for (std::size_t idx : cachedPowerPointCells_) {
        if (idx < dstMap.cells.size())
          dstMap.cells[idx].definition = std::uint16_t(ppAnimFrame);
      }
    }
  };

  if (baseMatches) {
    const bool hasAnyAnimated =
        !cachedAnimatedFlagCells_.empty() || !cachedLinkedAnimCells_.empty();
    const std::uint32_t animTick = hasAnyAnimated ? animWorldTick : 0u;
    if (cachedTerrainLastSlot_ >= 0 &&
        cachedTerrainBuffers_[std::size_t(cachedTerrainLastSlot_)] &&
        cachedTerrainAppliedAnimTick_ == animTick &&
        cachedTerrainAppliedPpFrame_ == ppAnimFrame) {
      return cachedTerrainBuffers_[std::size_t(cachedTerrainLastSlot_)];
    }
    int slot = -1;
    for (int s = 0; s < 2; ++s) {
      if (cachedTerrainBuffers_[std::size_t(s)] &&
          cachedTerrainBuffers_[std::size_t(s)].use_count() == 1) {
        slot = s;
        break;
      }
    }
    std::shared_ptr<assets::MapAsset> target;
    if (slot >= 0) {
      target = cachedTerrainBuffers_[std::size_t(slot)];
    } else if (!cachedTerrainBuffers_[1]) {
      cachedTerrainBuffers_[1] = std::make_shared<assets::MapAsset>(*cachedTerrainBuffers_[0]);
      slot = 1;
      target = cachedTerrainBuffers_[1];
    } else {
      target = std::make_shared<assets::MapAsset>(*cachedTerrainBuffers_[0]);
    }
    applyAnimatedOverlay(*target);
    ++cachedTerrainContentRevision_;
    cachedTerrainAppliedAnimTick_ = animTick;
    cachedTerrainAppliedPpFrame_ = ppAnimFrame;
    if (slot >= 0) {
      cachedTerrainLastSlot_ = slot;
      return cachedTerrainBuffers_[std::size_t(slot)];
    }
    cachedTerrainLastSlot_ = -1;
    return target;
  }

  auto baseMap = std::make_shared<assets::MapAsset>();
  baseMap->width = unsigned(dims.x);
  baseMap->height = unsigned(dims.y);
  baseMap->layers = unsigned(dims.z);
  baseMap->cells.resize(state.native.cells.size());
  cachedAnimatedFlagCells_.clear();
  cachedLinkedAnimCells_.clear();
  cachedPowerPointCells_.clear();
  for (std::size_t i = 0; i < baseMap->cells.size(); ++i) {
    const auto &src = state.native.cells[i];
    auto &dst = baseMap->cells[i];
    const std::uint16_t def = src.kind;
    // Realm/campaign maps resolve raw .map flags10 & 8 sequence IDs into
    // encounterProfile_->linkedTerrainAnimations at load/stitch time, whereas
    // .sav-restored cells retain bit 8 on resolved TTD sprite frames. Only treat
    // bit 8 as a raw terrain.ani sequence ID when no encounterProfile_ is present.
    if (!encounterProfile_ && (src.flags & 0x0008u) != 0u &&
        def < terrainAnimSequences_.size() && !terrainAnimSequences_[def].empty()) {
      cachedAnimatedFlagCells_.push_back({i, def});
    }
    dst.definition = def;
    dst.flags8 = src.links;
    dst.flags10 = src.flags;
    dst.references = {0xffff, 0xffff, 0xffff};
  }
  if (!terrainAnimSequences_.empty() && encounterProfile_ &&
      !encounterProfile_->linkedTerrainAnimations.empty()) {
    cachedLinkedAnimCells_.reserve(encounterProfile_->linkedTerrainAnimations.size());
    for (const auto &[cellIdx, seqId] : encounterProfile_->linkedTerrainAnimations) {
      if (cellIdx >= baseMap->cells.size() || state.native.cells[cellIdx].kind == 0u)
        continue;
      if (seqId >= terrainAnimSequences_.size() || terrainAnimSequences_[seqId].empty())
        continue;
      cachedLinkedAnimCells_.push_back({cellIdx, std::uint16_t(seqId)});
    }
  }
  for (auto index : bindings_.navigationSeal)
    baseMap->cells.at(index).flags10 &= ~0x4000u;
  if (mission_ && profile_ && 0x16eu < profile_->terrain.size()) {
    // Exact Chaos.exe 0x00496424 + 0x004966a9: place stone portal pedestal tile 0x16e
    // (cls94=8 half-height block) at each open portal's standing cell and clear the
    // empty-cell skip bit (flags8 &= ~0x80) so terrain traversal renders it.
    for (const auto &portal : mission_->portals()) {
      if (!portal.open)
        continue;
      const auto &pt = portal.arenaPosition;
      if (pt.x < 0 || unsigned(pt.x) >= baseMap->width ||
          pt.y < 0 || unsigned(pt.y) >= baseMap->height ||
          pt.z < 0 || unsigned(pt.z) >= baseMap->layers) {
        continue;
      }
      const std::size_t idx =
          (std::size_t(pt.z) * baseMap->height + std::size_t(pt.y)) * baseMap->width + std::size_t(pt.x);
      if (idx < baseMap->cells.size()) {
        baseMap->cells[idx].definition = 0x16eu;
        baseMap->cells[idx].flags8 &= static_cast<std::uint16_t>(~0x0080u);
        baseMap->cells[idx].flags10 &= static_cast<std::uint16_t>(~0x4000u);
      }
    }
  }
  if (encounterProfile_) {
    const auto &sites = cachedPowerSites(state);
    for (const auto &site : sites) {
      const auto &pt = site.position;
      const int gz = pt.z - 1;
      if (pt.x < 0 || unsigned(pt.x) >= baseMap->width ||
          pt.y < 0 || unsigned(pt.y) >= baseMap->height ||
          gz < 0 || unsigned(gz) >= baseMap->layers)
        continue;
      const std::size_t idx =
          (std::size_t(gz) * baseMap->height + std::size_t(pt.y)) * baseMap->width + std::size_t(pt.x);
      if (idx >= baseMap->cells.size())
        continue;
      const unsigned curDef = baseMap->cells[idx].definition;
      if (curDef >= 285u && curDef <= 291u)
        cachedPowerPointCells_.push_back(idx);
    }
  }
  const bool hasAnyAnimated =
      !cachedAnimatedFlagCells_.empty() || !cachedLinkedAnimCells_.empty();
  const std::uint32_t animTick = hasAnyAnimated ? animWorldTick : 0u;
  cachedBaseTerrainKey_ = baseKey;
  cachedTerrainBuffers_[0] = std::move(baseMap);
  cachedTerrainBuffers_[1].reset();
  applyAnimatedOverlay(*cachedTerrainBuffers_[0]);
  cachedTerrainLastSlot_ = 0;
  cachedTerrainAppliedAnimTick_ = animTick;
  cachedTerrainAppliedPpFrame_ = ppAnimFrame;
  ++cachedTerrainGeometryRevision_;
  ++cachedTerrainContentRevision_;
  return cachedTerrainBuffers_[0];
}

void EncounterScene::publishState(const command_session::Continuation &state,
                                  double interpolationAlpha,
                                  bool forceTickSync) {
  if (pendingCamera_) {
    scene_->setCamera(*pendingCamera_);
    pendingCamera_.reset();
    lastSyncedPublishTick_ = UINT32_MAX;
  }
  const double alpha = std::clamp(interpolationAlpha, 0.0, 1.0);
  lastInterpolationAlpha_ = alpha;
  const std::uint64_t liveRev = currentStateRevision();
  const bool needTickSync =
      forceTickSync ||
      state.native.tick != lastSyncedPublishTick_ ||
      epoch_ != lastSyncedPublishEpoch_ ||
      liveRev != lastSyncedPublishRevision_ ||
      dialogueFocus_.active;
  if (needTickSync) {
    syncRoofCutLevel(state);
    updateMinimapVisibility(state);
    updatePrintFxTracker(state);
    lastSyncedPublishTick_ = state.native.tick;
    lastSyncedPublishEpoch_ = epoch_;
    lastSyncedPublishRevision_ = liveRev;
  }
  const unsigned view = scene_->camera().view & 3u;
  bindings_.crocodileViewZero = baseCrocodileViewZero_ && view == 0;
  bindings_.suppressHermesCreatureEntity = hasActiveHermesVisual();
  bindings_.interpolationAlpha = alpha;
  const bool usePrevFine = (alpha < 0.9999 && !previousFinePositions_.empty());
  if (usePrevFine)
    bindings_.previousFinePositions.swap(previousFinePositions_);
  else
    bindings_.previousFinePositions.clear();
  syncActivePrintFxBindings();
  if (lastBoundFowEnabled_ != inWorldFogOfWar_ ||
      lastBoundVisibilityRevision_ != visibilityRevision_) {
    if (inWorldFogOfWar_ && !currentVisibility_.empty())
      bindings_.visibilityMask = currentVisibility_;
    else
      bindings_.visibilityMask.clear();
    lastBoundFowEnabled_ = inWorldFogOfWar_;
    lastBoundVisibilityRevision_ = visibilityRevision_;
  }
  populateWizardDeathBindings(bindings_);
  populateTransientEffectBindings(bindings_, state);
  const auto sharedTerrain = prepareSharedTerrain(state);
  auto snapshot =
      nativeSceneSnapshot(state, bindings_, epoch_, ++revision_, view, &sharedTerrain);
  snapshot.committedTerrainRevision = cachedTerrainContentRevision_;
  snapshot.committedTerrainGeometryRevision = cachedTerrainGeometryRevision_;
  if (usePrevFine)
    bindings_.previousFinePositions.swap(previousFinePositions_);
  publish(std::move(snapshot), &state, alpha - 1.0);
}

void EncounterScene::syncPreparedTickIfBehind(const command_session::Continuation &state) {
  if (state.native.tick <= preparedTick_)
    return;
  // SceneSession::prepare requires contiguous tick deltas (<= 1). When a
  // decoupled presentation loop catches up across multiple simulation ticks
  // before rendering (e.g. 2x/4x speed or a wall-clock stall), commit the
  // pending tick's scene state without rasterizing so the subsequent
  // renderInterpolated() never encounters a clock gap > 1.
  const unsigned view = scene_->camera().view & 3u;
  bindings_.crocodileViewZero = baseCrocodileViewZero_ && view == 0;
  bindings_.suppressHermesCreatureEntity = hasActiveHermesVisual();
  bindings_.interpolationAlpha = 1.0;
  bindings_.previousFinePositions.clear();
  bindings_.activePrintFxSteps.clear();
  if (lastBoundFowEnabled_ != inWorldFogOfWar_ ||
      lastBoundVisibilityRevision_ != visibilityRevision_) {
    if (inWorldFogOfWar_ && !currentVisibility_.empty())
      bindings_.visibilityMask = currentVisibility_;
    else
      bindings_.visibilityMask.clear();
    lastBoundFowEnabled_ = inWorldFogOfWar_;
    lastBoundVisibilityRevision_ = visibilityRevision_;
  }
  populateWizardDeathBindings(bindings_);
  populateTransientEffectBindings(bindings_, state);
  const auto sharedTerrain = prepareSharedTerrain(state);
  auto snapshot =
      nativeSceneSnapshot(state, bindings_, epoch_, ++revision_, view, &sharedTerrain);
  snapshot.committedTerrainRevision = cachedTerrainContentRevision_;
  snapshot.committedTerrainGeometryRevision = cachedTerrainGeometryRevision_;
  if (!snapshot.traversalViewport)
    snapshot.traversalViewport = reconstruction::terrainTraversalViewport(manifest_.viewport);
  applyEntityVisibilityPolicy(snapshot, state);
  applyPowerPointTerrainAnimation(snapshot, state);
  applyPowerPointChargeEffects(snapshot, state);
  attachPublishedLight(snapshot, state);
  SceneFrameOptions frameOptions;
  const auto snapshotEpoch = snapshot.epoch;
  if (preparedEpoch_ == snapshotEpoch && snapshot.tick > preparedTick_) {
    for (const auto &entity : snapshot.entities) {
      if (entity.identity.family != game::Family::creature || entity.type != 0)
        continue;
      const bool hasOwnedAniLayer = std::any_of(
          entity.layers.begin(), entity.layers.end(), [](const SceneLayerSource &layer) {
            return !layer.animation.fixedFrame && !layer.animation.continuation &&
                   !layer.animation.pose;
          });
      if (hasOwnedAniLayer)
        frameOptions.visualTicks.push_back(entity.identity);
    }
  }
  (void)scene_->prepare(std::move(snapshot), frameOptions);
  preparedEpoch_ = snapshotEpoch;
  preparedTick_ = state.native.tick;
}

const command_session::Continuation &EncounterScene::committed() const {
  if (mission_)
    return mission_->continuation();
  if (!current_) {
    if (auto live = command_session::sharedContinuation(simulation_))
      current_ = std::move(live);
    else
      current_ = std::make_shared<const command_session::Continuation>(
          command_session::decode(world().state().systems));
  }
  return *current_;
}

std::optional<EncounterMissionStatus> EncounterScene::missionStatus() const {
  if (!mission_ || !loadedMission_)
    return std::nullopt;
  EncounterMissionStatus out;
  out.realm = loadedMission_->realm;
  out.regionId = loadedMission_->regionId;
  out.regionName = loadedMission_->regionName;
  out.difficulty = loadedMission_->difficulty;
  out.pausedForDialogue = mission_->pausedForDialogue();
  out.pendingDialogue = mission_->pendingDialogue();
  out.highlightedTutorialSpell = mission_->highlightedTutorialSpell();
  out.portals = mission_->portals();
  out.doors = mission_->doors().doors();
  out.doorEventHistory = mission_->doorEventHistory();
  out.totalExperience = mission_->totalExperience();
  out.maxRegionExperience = mission_->maxRegionExperience();
  out.awardedIngredients = mission_->awardedIngredients();
  out.gainedItems = mission_->gainedItems();
  out.rewardHistory = mission_->rewardHistory();
  out.latestReward = mission_->latestReward();
  out.exitedViaPortal = mission_->playerExitedViaPortal();
  out.playerName = mission_->config().playerName;
  out.rivalName = mission_->config().rivalName;
  out.outcome = mission_->outcome();
  out.stats = mission_->stats();
  out.scenarioTick = mission_->runner().elapsedTicks();
  if (!out.rivalName.empty()) {
    if (const auto *rival = mission_->findActor(out.rivalName)) {
      const auto &c = mission_->continuation();
      if (rival->slot < c.world.creatures.size()) {
        const auto &ai = c.world.creatures[rival->slot].ai;
        out.rivalAlive = !rival->exited && ai.active && ai.health > 0;
        out.rivalActivated = out.rivalAlive || rival->exited || ai.health == 0;
      }
    }
  }
  return out;
}

bool EncounterScene::acknowledgeMissionDialogue(std::uint32_t eventId) {
  if (!mission_)
    return false;
  if (!mission_->acknowledgeDialogue(eventId))
    return false;
  publishState(mission_->continuation());
  return true;
}

std::optional<game::ScenarioDialogueChainResult>
EncounterScene::acknowledgeMissionDialogueAndChain(std::uint32_t eventId,
                                                   bool skipDialogueChain) {
  if (!mission_)
    return std::nullopt;
  const auto pending = mission_->pendingDialogue();
  if (!pending || pending->eventId != eventId)
    return std::nullopt;
  auto res = mission_->acknowledgeDialogueAndChain(eventId, skipDialogueChain);
  publishState(mission_->continuation());
  return res;
}

game::CommitResult EncounterScene::saveMissionCheckpoint(const std::filesystem::path &path) const {
  if (!mission_)
    throw std::invalid_argument("EncounterScene is not running a scripted campaign mission");
  auto cp = mission_->exportCheckpoint();
  if (pe32LightFow_ && pe32LightSeeded_)
    cp.mapShroudGrid = pe32LightFow_->shroudGrid();
  return encounter::writeMissionCheckpointFile(path, encounter::encodeMissionCheckpoint(cp));
}

namespace {

unsigned creatureHealthOrZero(const command_session::Continuation &c, unsigned slot) {
  const auto &a = c.world.creatures.at(slot).ai;
  return a.active ? unsigned(a.health) : 0u;
}

unsigned wizardTeamOf(const command_session::Continuation &c,
                      const std::shared_ptr<const encounter::Profile> &profile,
                      unsigned owner) {
  if (profile && owner < profile->wizardTeams.size())
    return profile->wizardTeams[owner];
  if (owner < 8u) {
    for (unsigned rep = 0u; rep <= owner; ++rep) {
      if (c.world.relation[rep][owner] != 0 && c.world.relation[owner][rep] != 0)
        return rep;
    }
  }
  return owner;
}

void validateHumanVsAiBattle(const command_session::Continuation &c,
                             const command_session::NativeWizardState &w,
                             bool realmBattle,
                             unsigned defaultEnemyWizard) {
  const unsigned wizardCount = unsigned(w.controllers.size());
  const bool plannerOwnerValid =
      !c.native.ownerPlanner ||
      (c.native.ownerPlanner->owner < wizardCount &&
       c.native.ownerPlanner->owner < c.world.human.size() &&
       !c.world.human[c.native.ownerPlanner->owner]);
  const bool mixedValid =
      !w.mixed || (c.native.worldSummonGenerations.has_value() && c.native.ownerPlanner.has_value());
  const bool localOwnerValid =
      c.world.localOwner >= 0 && unsigned(c.world.localOwner) < wizardCount &&
      unsigned(c.world.localOwner) < c.world.human.size() &&
      c.world.human[unsigned(c.world.localOwner)];
  if (!mixedValid || !plannerOwnerValid ||
      (c.native.ownerSources && !w.strategic.enabled) ||
      !localOwnerValid || wizardCount < 2u || wizardCount > 8u ||
      w.controllers.at(0).actor != 0 ||
      (!realmBattle && w.controllers.at(1).actor != defaultEnemyWizard) ||
      w.controllers[unsigned(c.world.localOwner)].active) {
    throw std::invalid_argument("Expected a human versus AI battle");
  }
}

unsigned resolvePrimaryEnemyWizardSlot(const command_session::Continuation &c,
                                       const command_session::NativeWizardState &w,
                                       const std::shared_ptr<const encounter::Profile> &profile,
                                       bool realmBattle,
                                       unsigned defaultEnemyWizard,
                                       unsigned localIdx) {
  unsigned enemyWizard = defaultEnemyWizard;
  if (!realmBattle)
    return enemyWizard;

  const unsigned localTeam = wizardTeamOf(c, profile, localIdx);
  const unsigned wizardCount = unsigned(w.controllers.size());
  bool foundAnyEnemy = false;
  for (unsigned idx = 0u; idx < wizardCount; ++idx) {
    if (idx == localIdx)
      continue;
    const unsigned actorSlot = w.controllers[idx].actor;
    if (actorSlot >= c.world.creatures.size())
      continue;
    if (wizardTeamOf(c, profile, idx) == localTeam)
      continue;
    if (!foundAnyEnemy) {
      enemyWizard = actorSlot;
      foundAnyEnemy = true;
    }
    if (creatureHealthOrZero(c, actorSlot) > 0u) {
      return actorSlot;
    }
  }
  return enemyWizard;
}

BattleResult resolveBattleResult(const command_session::Continuation &c,
                                 const encounter::CampaignMissionSession *mission,
                                 bool realmBattle,
                                 unsigned wizardCount,
                                 unsigned localActor,
                                 unsigned enemyWizard,
                                 encounter::BattleResult outcomeResult) {
  if (mission) {
    switch (mission->outcome()) {
    case encounter::MissionOutcome::victory:
      return BattleResult::victory;
    case encounter::MissionOutcome::defeat:
      return BattleResult::defeat;
    case encounter::MissionOutcome::inProgress:
    default:
      return BattleResult::playing;
    }
  }
  if (realmBattle && wizardCount >= 2u) {
    if (outcomeResult == encounter::BattleResult::victory)
      return BattleResult::victory;
    if (outcomeResult == encounter::BattleResult::defeat ||
        outcomeResult == encounter::BattleResult::draw)
      return BattleResult::defeat;
    return BattleResult::playing;
  }
  return !creatureHealthOrZero(c, localActor)
             ? BattleResult::defeat
             : !creatureHealthOrZero(c, enemyWizard) ? BattleResult::victory
                                                     : BattleResult::playing;
}

std::vector<BattleWizardSummary> buildWizardSummaries(
    const command_session::Continuation &c,
    const command_session::NativeWizardState &w,
    const std::shared_ptr<const encounter::Profile> &profile) {
  const unsigned wizardCount = unsigned(w.controllers.size());
  std::vector<BattleWizardSummary> summaries;
  summaries.reserve(wizardCount);
  for (unsigned idx = 0u; idx < wizardCount; ++idx) {
    const auto &ctrl = w.controllers[idx];
    const unsigned actorSlot = ctrl.actor;
    BattleWizardSummary ws;
    ws.slot = actorSlot;
    ws.team = wizardTeamOf(c, profile, idx);
    ws.human = idx < c.world.human.size() ? c.world.human[idx] : (idx == 0u);
    if (actorSlot < c.world.creatures.size()) {
      const auto &ai = c.world.creatures[actorSlot].ai;
      ws.alive = ai.active && ai.health > 0;
      ws.health = ws.alive ? unsigned(ai.health) : 0u;
      ws.maxHealth = std::max(1u, unsigned(ai.maximumHealth));
    }
    if (actorSlot < w.admission.resource.size())
      ws.mana = w.admission.resource[actorSlot] / 256u;
    if (idx < w.quickBattleRuntimes.size())
      ws.remainingLives = w.quickBattleRuntimes[idx].remainingLives;
    else if (profile && profile->quickBattleLives > 0u)
      ws.remainingLives = ws.alive ? profile->quickBattleLives : 0u;
    if (profile && idx < profile->allWizardNames.size() &&
        !profile->allWizardNames[idx].empty()) {
      ws.name = profile->allWizardNames[idx];
    } else if (profile && idx < 2u && !profile->wizardNames[idx].empty()) {
      ws.name = profile->wizardNames[idx];
    } else {
      ws.name = idx == 0u ? std::string("Player Wizard")
                          : ("Wizard " + std::to_string(idx + 1u));
    }
    summaries.push_back(std::move(ws));
  }
  return summaries;
}

void populateRealmSpellsAndPowerSites(const command_session::Continuation &c,
                                      const command_session::NativeWizardState &w,
                                      const encounter::Profile &profile,
                                      unsigned regenRate,
                                      unsigned regenPeriod,
                                      unsigned localIdx,
                                      BattleStatus &status) {
  const auto &ctrlLocal = w.controllers[localIdx];
  const unsigned localActor = ctrlLocal.actor;
  status.roster = true;
  status.faunCost = w.admission.spells.at(19).cost;
  status.bloodLustCost = w.admission.spells.at(42).cost;
  status.realmLabel = profile.realmLabel;

  for (unsigned sp : encounter::allCreatureSpecies()) {
    if (ctrlLocal.learned[sp]) {
      status.summonSpells.push_back(
          {sp, w.admission.spells.at(sp).cost, encounter::creatureName(sp)});
    }
  }
  if (status.spellbookEnabled) {
    for (unsigned sp = 1; sp < ctrlLocal.learned.size(); ++sp) {
      if (!ctrlLocal.learned[sp] || !command_session::isWizardSpell(sp))
        continue;
      BattleSpellEntry entry;
      entry.spellId = sp;
      entry.cost = w.admission.spells.at(sp).cost;
      entry.category = unsigned(command_session::classifyWizardSpell(sp));
      entry.targetsActor = command_session::spellTargetsActor(sp);
      entry.targetsGround = command_session::spellTargetsGround(sp);
      entry.hostile = encounter::spellIsHostileActorTarget(sp);
      entry.name = command_session::isAnySummonSpell(sp)
                       ? std::string("Summon ") + encounter::creatureName(sp)
                       : std::string(spellName(sp));
      if (sp < w.spellMeta.size()) {
        entry.alignment = w.spellMeta[sp].alignment;
        entry.castWindup = w.spellMeta[sp].castWindup;
      } else {
        entry.alignment = sp == 41 ? 0u : (sp == 42 || sp == 73) ? 2u : 1u;
      }
      status.learnedSpells.push_back(std::move(entry));
    }
  }

  const unsigned nextPulse = regenPeriod - w.tick % regenPeriod;
  const auto wizPos = c.world.creatures.at(localActor).ai.position;
  const auto dims = c.world.dimensions;
  auto wrappedAbs = [](int a, int b, int span) -> int {
    int diff = std::abs(a - b);
    if (span > 0 && diff > span / 2)
      diff = span - diff;
    return diff;
  };
  int bestDist = 1 << 30;
  for (const auto &site : encounter::realmPowerSites(c, profile)) {
    BattlePower bp{{site.position.x, site.position.y, site.position.z},
                   site.player, site.enemy,
                   regenRate, regenPeriod, nextPulse,
                   site.controllingOwner, site.contested};
    const int dist = wrappedAbs(site.position.x, wizPos.x, dims.x) +
                     wrappedAbs(site.position.y, wizPos.y, dims.y);
    if (dist < bestDist) {
      bestDist = dist;
      status.power = bp;
    }
    status.realmPowerSites.push_back(bp);
  }
}

} // namespace

std::optional<BattleStatus> EncounterScene::battle() const {
  const auto &c = committed();
  if (!c.native.wizards)
    return {};
  const auto &w = *c.native.wizards;
  const unsigned wizardCount = unsigned(w.controllers.size());
  const unsigned simLocalIdx =
      (c.world.localOwner >= 0 && unsigned(c.world.localOwner) < wizardCount)
          ? unsigned(c.world.localOwner)
          : 0u;
  if (simLocalIdx >= c.world.human.size() || !c.world.human[simLocalIdx])
    return {};
  const auto &campaign = simulation_.worldView().state().campaign;
  const bool realmBattle = encounter::isRealmBattle(campaign);
  const unsigned defaultEnemyWizard = realmBattle ? (simLocalIdx == 0u ? 1u : 0u) : 3u;
  validateHumanVsAiBattle(c, w, realmBattle, defaultEnemyWizard);

  const unsigned localIdx = unsigned(viewOwner(c));
  const unsigned localActor = w.controllers[localIdx].actor;
  const unsigned enemyWizard = resolvePrimaryEnemyWizardSlot(
      c, w, encounterProfile_, realmBattle,
      realmBattle ? (localIdx == 0u ? 1u : 0u) : defaultEnemyWizard, localIdx);
  const auto outcome = encounter::evaluateBattleOutcome(c, int(simLocalIdx));

  BattleStatus status{};
  status.localOwner = int(localIdx);
  status.talismanAssignments.fill(-1);
  status.result = resolveBattleResult(
      c, mission_.get(), realmBattle, wizardCount, localActor, enemyWizard, outcome.result);
  status.wizard = {game::Family::creature, localActor, c.generations.at(localActor)};
  status.health = creatureHealthOrZero(c, localActor);
  status.enemyHealth = creatureHealthOrZero(c, enemyWizard);
  status.mana = w.admission.resource.at(localActor) / 256u;
  status.maximumMana = w.controllers[localIdx].maximumMana;
  status.summonCost = w.admission.spells.at(17).cost;
  status.cureCost = w.admission.spells.at(41).cost;
  status.sphereCost = w.admission.spells.at(73).cost;
  status.enemyWizardSlot = enemyWizard;
  status.livingWizards = outcome.livingWizards;
  status.survivingFactions = outcome.survivingFactions;
  status.winningOwner = outcome.winningOwner;
  status.quickBattleLives =
      encounterProfile_ ? std::clamp(encounterProfile_->quickBattleLives, 1u, 20u) : 1u;
  status.wizards = buildWizardSummaries(c, w, encounterProfile_);
  status.interruptions = w.interruptions;
  status.terrainEdits = w.terrainEdits;
  status.subversions = w.subversions;
  status.teleports = w.teleports;
  status.dispels = w.dispels;
  status.itemsCollected = w.strategic.itemsCollected;

  const auto &ctrlLocal = w.controllers[localIdx];
  status.spellbookEnabled = ctrlLocal.spellbook.enabled || !w.spellMeta.empty();
  status.alignmentBalance = ctrlLocal.spellbook.alignmentBalance;
  status.controlLimit = ctrlLocal.spellbook.enabled ? ctrlLocal.spellbook.controlLimit : 0u;
  status.talismanCounts = ctrlLocal.spellbook.talismanCounts;
  status.ingredients = ctrlLocal.spellbook.ingredients;
  status.talismanAssignments = ctrlLocal.spellbook.assignments;
  if (ctrlLocal.pendingCast) {
    const auto &pc = *ctrlLocal.pendingCast;
    status.pendingCast = BattlePendingCast{
        pc.spell, pc.remainingTicks, pc.totalTicks, spellName(pc.spell)};
  }

  const unsigned regenRate =
      w.economy.originalRules ? w.economy.manaRecovery : w.regenerationRate;
  const unsigned regenPeriod = std::max(
      1u, w.economy.originalRules ? w.economy.manaRecoveryDelay : w.regenerationPeriod);
  if (realmBattle && encounterProfile_) {
    populateRealmSpellsAndPowerSites(c, w, *encounterProfile_, regenRate, regenPeriod, localIdx,
                                     status);
  } else if (encounter::isRosterBattle(campaign)) {
    status.roster = true;
    status.faunCost = w.admission.spells.at(19).cost;
    status.bloodLustCost = w.admission.spells.at(42).cost;
  }
  if (!realmBattle && encounter::isManaBattle(campaign)) {
    const auto site = encounter::manaSite(c);
    const auto point = site.center;
    status.power = BattlePower{{point.x, point.y, point.z}, site.player, site.enemy,
                               regenRate, regenPeriod,
                               regenPeriod - w.tick % regenPeriod};
  }
  return status;
}

void EncounterScene::cast(SceneIdentity wizard, unsigned spell,
                          std::optional<SceneIdentity> target) {
  const auto status = battle();
  const auto simTick = mission_ ? mission_->session().tick() : simulation_.worldView().state().tick;
  if (!status || status->result != BattleResult::playing || !(wizard == status->wizard) ||
      (target && !selectable(*target)) || tick_ != simTick)
    throw std::invalid_argument("Cast requires a live wizard and current target");
  game::CreatureIntent intent{{wizard.slot, wizard.generation}, game::CreatureOrderKind::cast, {}, {}};
  intent.spell = spell;
  if (target)
    intent.target = game::Handle{target->slot, target->generation};
  if (mission_) {
    if (mission_->pausedForDialogue()) {
      // Exact Chaos.exe 0x004fdc97 -> 0x0056c1b0 (IsInterfaceCommandRestricted):
      // active tutorial dialogue allows SPELL_CAST iff TutorialCommand == SPELL_CAST
      // and TutorialSpell == -1 or TutorialSpell == spell.
      const auto dlg = mission_->pendingDialogue();
      const bool allowedByTutorialGate =
          dlg && !dlg->action.tutorialCommand.empty() &&
          !mission_->isInterfaceCommandRestricted(
              "SPELL_CAST", static_cast<std::int32_t>(spell), -1);
      if (!allowedByTutorialGate || !acknowledgeMissionDialogue(dlg->eventId))
        throw std::invalid_argument("Acknowledge mission dialogue before casting");
    }
    mission_->command(intent);
    publishState(mission_->continuation());
    return;
  }
  auto candidate = simulation_;
  candidate.command(intent);
  auto state = command_session::sharedContinuation(candidate);
  if (!state)
    state = std::make_shared<const command_session::Continuation>(
        command_session::decode(candidate.world().state().systems));
  publishState(*state);
  simulation_ = std::move(candidate);
  current_ = std::move(state);
}

void EncounterScene::castForWizard(SceneIdentity wizard, unsigned spell,
                                   std::optional<SceneIdentity> target) {
  const auto status = battle();
  const auto simTick = mission_ ? mission_->session().tick() : simulation_.worldView().state().tick;
  if (!status || status->result != BattleResult::playing || !selectable(wizard) ||
      (target && !selectable(*target)) || tick_ != simTick)
    throw std::invalid_argument("Cast requires a live wizard and current target");
  game::CreatureIntent intent{{wizard.slot, wizard.generation}, game::CreatureOrderKind::cast, {}, {}};
  intent.spell = spell;
  if (target)
    intent.target = game::Handle{target->slot, target->generation};
  auto candidate = simulation_;
  candidate.command(intent);
  auto state = command_session::sharedContinuation(candidate);
  if (!state)
    state = std::make_shared<const command_session::Continuation>(
        command_session::decode(candidate.world().state().systems));
  publishState(*state);
  simulation_ = std::move(candidate);
  current_ = std::move(state);
}

void EncounterScene::castAtCell(SceneIdentity wizard, unsigned spell, game::Point cell) {
  const auto status = battle();
  const auto simTick = mission_ ? mission_->session().tick() : simulation_.worldView().state().tick;
  if (!status || status->result != BattleResult::playing || !(wizard == status->wizard) ||
      tick_ != simTick)
    throw std::invalid_argument("Ground cast requires a live wizard");
  game::CreatureIntent intent{{wizard.slot, wizard.generation}, game::CreatureOrderKind::cast, cell, {}};
  intent.spell = spell;
  if (mission_) {
    if (mission_->pausedForDialogue()) {
      // Exact Chaos.exe 0x004fdc97 -> 0x0056c1b0 (IsInterfaceCommandRestricted).
      const auto dlg = mission_->pendingDialogue();
      const bool allowedByTutorialGate =
          dlg && !dlg->action.tutorialCommand.empty() &&
          !mission_->isInterfaceCommandRestricted(
              "SPELL_CAST", static_cast<std::int32_t>(spell), -1);
      if (!allowedByTutorialGate || !acknowledgeMissionDialogue(dlg->eventId))
        throw std::invalid_argument("Acknowledge mission dialogue before casting");
    }
    mission_->command(intent);
    triggerGroundOrderBeacon(cell);
    publishState(mission_->continuation());
    return;
  }
  auto candidate = simulation_;
  candidate.command(intent);
  auto state = command_session::sharedContinuation(candidate);
  if (!state)
    state = std::make_shared<const command_session::Continuation>(
        command_session::decode(candidate.world().state().systems));
  triggerGroundOrderBeacon(cell);
  publishState(*state);
  simulation_ = std::move(candidate);
  current_ = std::move(state);
}

void EncounterScene::castAtCellForWizard(SceneIdentity wizard, unsigned spell, game::Point cell) {
  const auto status = battle();
  const auto simTick = mission_ ? mission_->session().tick() : simulation_.worldView().state().tick;
  if (!status || status->result != BattleResult::playing || !selectable(wizard) ||
      tick_ != simTick)
    throw std::invalid_argument("Ground cast requires a live wizard");
  game::CreatureIntent intent{{wizard.slot, wizard.generation}, game::CreatureOrderKind::cast, cell, {}};
  intent.spell = spell;
  auto candidate = simulation_;
  candidate.command(intent);
  auto state = command_session::sharedContinuation(candidate);
  if (!state)
    state = std::make_shared<const command_session::Continuation>(
        command_session::decode(candidate.world().state().systems));
  if (wizard == status->wizard)
    triggerGroundOrderBeacon(cell);
  publishState(*state);
  simulation_ = std::move(candidate);
  current_ = std::move(state);
}

int EncounterScene::viewOwner(const command_session::Continuation &state) const {
  if (observerOwner_.has_value()) {
    const int obs = *observerOwner_;
    if (obs >= 0 && obs < 8 &&
        (!state.native.wizards || unsigned(obs) < state.native.wizards->controllers.size())) {
      return obs;
    }
  }
  return (state.world.localOwner >= 0 && state.world.localOwner < 8) ? state.world.localOwner : 0;
}

int EncounterScene::localOwner() const {
  return viewOwner(committed());
}

bool EncounterScene::setObserverOwner(std::optional<int> owner, bool centerCamera) {
  const auto &c = committed();
  if (owner.has_value()) {
    if (*owner < 0 || *owner >= 8)
      return false;
    if (!c.native.wizards || unsigned(*owner) >= c.native.wizards->controllers.size())
      return false;
  }
  const bool changed = (observerOwner_ != owner);
  observerOwner_ = owner;
  if (changed) {
    exploredVisibility_.clear();
    currentVisibility_.clear();
    pe32LightFow_.reset();
    pe32FowDriver_.reset();
    pe32LightSeeded_ = false;
    pe32SavedShroudApplied_ = false;
    cachedPublishedLight_.reset();
    lastSyncedPublishTick_ = UINT32_MAX;
    ++visibilityRevision_;
    publishState(c);
  }
  if (centerCamera && c.native.wizards) {
    const unsigned targetIdx = unsigned(viewOwner(c));
    if (targetIdx < c.native.wizards->controllers.size()) {
      const unsigned actorSlot = c.native.wizards->controllers[targetIdx].actor;
      if (actorSlot < c.world.creatures.size()) {
        const auto pos = c.world.creatures[actorSlot].ai.position;
        centerCameraOnCell({pos.x, pos.y, pos.z}, true);
      }
    }
  }
  return true;
}

bool EncounterScene::setLocalOwner(int owner) {
  if (owner < 0 || owner >= 8)
    return false;
  const auto &c = committed();
  if (!c.native.wizards || unsigned(owner) >= c.native.wizards->controllers.size())
    return false;
  exploredVisibility_.clear();
  currentVisibility_.clear();
  pe32LightFow_.reset();
  pe32LightSeeded_ = false;
  pe32SavedShroudApplied_ = false;
  ++visibilityRevision_;
  const bool ok = mutateSandboxState(
      [owner](command_session::Continuation &state) {
        state.world.localOwner = owner;
        state.environment.localOwner = owner;
        if (state.native.ownerVisibility)
          state.native.ownerVisibility->scan.localPlayer = owner;
      },
      /*resetVisualTrackers=*/false);
  if (!ok)
    return false;
  const auto &updated = committed();
  if (updated.native.wizards && unsigned(owner) < updated.native.wizards->controllers.size()) {
    const unsigned actorSlot = updated.native.wizards->controllers[unsigned(owner)].actor;
    if (actorSlot < updated.world.creatures.size()) {
      const auto pos = updated.world.creatures[actorSlot].ai.position;
      centerCameraOnCell({pos.x, pos.y, pos.z}, true);
    }
  }
  return true;
}

bool EncounterScene::setWizardAiControlled(unsigned ownerIdx, bool aiControlled) {
  const auto &c = committed();
  if (ownerIdx >= 8u || !c.native.wizards ||
      ownerIdx >= c.native.wizards->controllers.size()) {
    return false;
  }
  return mutateSandboxState(
      [ownerIdx, aiControlled](command_session::Continuation &state) {
        state.world.human[ownerIdx] = !aiControlled;
        if (state.native.wizards && ownerIdx < state.native.wizards->controllers.size()) {
          auto &ctrl = state.native.wizards->controllers[ownerIdx];
          if (!aiControlled) {
            if (ctrl.active) {
              ++state.native.wizards->retirements;
              ctrl.active.reset();
            }
            ctrl.best.reset();
            ctrl.candidate.reset();
            ctrl.executionComplete = false;
            if (state.native.ownerPlanner && state.native.ownerPlanner->owner == ownerIdx) {
              std::optional<unsigned> fallbackAi;
              for (unsigned i = 0u; i < state.native.wizards->controllers.size() && i < 8u; ++i) {
                if (!state.world.human[i]) {
                  fallbackAi = i;
                  break;
                }
              }
              if (fallbackAi) {
                state.native.ownerPlanner->owner = *fallbackAi;
                state.native.ownerPlanner->actor =
                    state.native.wizards->controllers[*fallbackAi].actor;
              } else {
                state.native.ownerPlanner.reset();
                state.native.wizards->mixed.reset();
              }
            }
          }
        }
      },
      /*resetVisualTrackers=*/false);
}

bool EncounterScene::applyWizardTalismanAssignments(unsigned ownerIdx,
                                                    const std::array<int, 63> &assignments) {
  const auto &c = committed();
  if (ownerIdx >= 8u || !c.native.wizards ||
      ownerIdx >= c.native.wizards->controllers.size()) {
    return false;
  }
  return mutateSandboxState(
      [ownerIdx, assignments](command_session::Continuation &state) {
        if (!state.native.wizards || ownerIdx >= state.native.wizards->controllers.size())
          return;
        auto &ws = *state.native.wizards;
        auto &ctrl = ws.controllers[ownerIdx];
        ctrl.spellbook.assignments = assignments;
        for (unsigned align = 0u; align < 3u; ++align) {
          const unsigned slots = std::min(ctrl.spellbook.talismanCounts[align], 21u);
          for (unsigned s = 0u; s < 21u; ++s) {
            if (s >= slots) {
              ctrl.spellbook.assignments[align * 21u + s] = -1;
              continue;
            }
            const int ing = ctrl.spellbook.assignments[align * 21u + s];
            if (ing >= 0 && ing < 21) {
              ctrl.spellbook.ingredients[unsigned(ing)] =
                  std::max(1u, ctrl.spellbook.ingredients[unsigned(ing)]);
            }
          }
        }
        command_session::recomputeWizardSpellbook(ctrl, ws.ingredientRecipes);
      },
      /*resetVisualTrackers=*/false);
}

void EncounterScene::castAtGround(SceneIdentity wizard, unsigned spell, int x, int y) {
  const auto point = pickedStand(x, y);
  if (!point)
    throw std::invalid_argument("Click on valid terrain to cast this spell");
  castAtCell(wizard, spell, *point);
}

bool EncounterScene::activateInventoryArtifact(SceneIdentity wizard, unsigned invIndex) {
  const auto status = battle();
  const auto simTick = mission_ ? mission_->session().tick() : simulation_.worldView().state().tick;
  if (!status || status->result != BattleResult::playing || !(wizard == status->wizard) ||
      tick_ != simTick) {
    return false;
  }
  if (mission_) {
    if (mission_->pausedForDialogue())
      return false;
    const bool ok = mission_->activateInventoryArtifact(wizard.slot, invIndex);
    if (ok) {
      const auto &after = committed();
      updatePrintFxTracker(after);
      publishState(after);
    }
    return ok;
  }
  game::CreatureIntent intent{
      {wizard.slot, wizard.generation}, game::CreatureOrderKind::useItem, {}, {}};
  intent.spell = invIndex;
  try {
    auto candidate = simulation_;
    candidate.command(intent);
    auto state = command_session::sharedContinuation(candidate);
    if (!state)
      state = std::make_shared<const command_session::Continuation>(
          command_session::decode(candidate.world().state().systems));
    simulation_ = std::move(candidate);
    current_ = std::move(state);
    updatePrintFxTracker(*current_);
    publishState(*current_);
    return true;
  } catch (const std::exception &) {
    return false;
  }
}

bool EncounterScene::activateInventoryArtifactForWizard(SceneIdentity wizard, unsigned invIndex) {
  const auto status = battle();
  const auto simTick = mission_ ? mission_->session().tick() : simulation_.worldView().state().tick;
  if (!status || status->result != BattleResult::playing || !selectable(wizard) ||
      tick_ != simTick) {
    return false;
  }
  game::CreatureIntent intent{
      {wizard.slot, wizard.generation}, game::CreatureOrderKind::useItem, {}, {}};
  intent.spell = invIndex;
  try {
    auto candidate = simulation_;
    candidate.command(intent);
    auto state = command_session::sharedContinuation(candidate);
    if (!state)
      state = std::make_shared<const command_session::Continuation>(
          command_session::decode(candidate.world().state().systems));
    simulation_ = std::move(candidate);
    current_ = std::move(state);
    updatePrintFxTracker(*current_);
    publishState(*current_);
    return true;
  } catch (const std::exception &) {
    return false;
  }
}

void EncounterScene::step() {
  if (auto status = battle(); status && status->result != BattleResult::playing &&
      committed().native.tick == tick_)
    return;
  const auto totalStart = std::chrono::steady_clock::now();
  lastStepTiming_ = {};
  // If a previous step committed but presentation failed, the scene must
  // recover that tick before another simulation step can be admitted.
  const auto before = committed().native.tick;
  bool destructibleMutated = false;
  if (before == tick_) {
    const auto &beforeState = committed();
    syncPreparedTickIfBehind(beforeState);
    capturePreviousFinePositions(beforeState);
    const auto simStart = std::chrono::steady_clock::now();
    if (mission_) {
      lastMissionStepReport_ = mission_->step();
      if (lastMissionStepReport_ && !committed().world.creatures.empty() &&
          committed().world.creatures[0].ai.active) {
        const auto &wizPos = committed().world.creatures[0].ai.position;
        for (const auto &reward : lastMissionStepReport_->rewards) {
          if (reward.kind == encounter::MissionRewardKind::experience &&
              reward.amount > 0 && reward.amount <= render::kPe32FloatingNumberMaxValue) {
            spawnFloatingNumberEffect({wizPos.x, wizPos.y, wizPos.z}, int(reward.amount),
                                      committed());
          }
        }
      }
    } else {
      lastMissionStepReport_.reset();
      simulation_.step();
      current_.reset();
    }
    destructibleMutated = advancePendingDestructibleTargets();
    if (advancePendingDoorTargets())
      destructibleMutated = true;
    stepHermesVisual(committed().world.dimensions);
    lastStepTiming_.simulationMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - simStart)
            .count();
  }
  const auto &c = committed();
  if (preparedTick_ == c.native.tick && !mission_ && !destructibleMutated) {
    ++revision_;
    lastInterpolationAlpha_ = 1.0;
    redraw(scene_->recompose(), &c, 0.0);
    tick_ = c.native.tick;
  } else {
    publishState(c, 1.0);
  }
  lastStepTiming_.tick = tick_;
  lastStepTiming_.totalMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - totalStart)
          .count();
}

bool EncounterScene::stepSimulationOnly() {
  if (auto status = battle(); status && status->result != BattleResult::playing &&
      committed().native.tick == tick_)
    return false;
  const auto simStart = std::chrono::steady_clock::now();
  const auto &beforeState = committed();
  const auto beforeTick = beforeState.native.tick;
  syncPreparedTickIfBehind(beforeState);
  capturePreviousFinePositions(beforeState);
  if (mission_) {
    lastMissionStepReport_ = mission_->step();
    if (lastMissionStepReport_ && !committed().world.creatures.empty() &&
        committed().world.creatures[0].ai.active) {
      const auto &wizPos = committed().world.creatures[0].ai.position;
      for (const auto &reward : lastMissionStepReport_->rewards) {
        if (reward.kind == encounter::MissionRewardKind::experience &&
            reward.amount > 0 && reward.amount <= render::kPe32FloatingNumberMaxValue) {
          spawnFloatingNumberEffect({wizPos.x, wizPos.y, wizPos.z}, int(reward.amount),
                                    committed());
        }
      }
    }
  } else {
    lastMissionStepReport_.reset();
    simulation_.step();
    current_.reset();
  }
  (void)advancePendingDestructibleTargets();
  (void)advancePendingDoorTargets();
  lastStepTiming_.simulationMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - simStart)
          .count();
  const auto &afterState = committed();
  stepHermesVisual(afterState.world.dimensions);
  updateMinimapVisibility(afterState);
  updatePrintFxTracker(afterState);
  tick_ = afterState.native.tick;
  lastStepTiming_.tick = tick_;
  return afterState.native.tick > beforeTick;
}

bool EncounterScene::hasActiveDeathEffects() const {
  if (deathFinaleTicks_ >= 64u)
    return false;
  return !wizardDeathEffects_.empty() || !wizardDeathFireworks_.empty();
}

bool EncounterScene::hasActivePortalExitEffects() const {
  if (deathFinaleTicks_ >= 64u)
    return false;
  return !activePortalRings_.empty();
}

void EncounterScene::stepDeathEffectsOnly() {
  if (!hasActiveDeathEffects() && !hasActivePortalExitEffects())
    return;
  ++deathFinaleTicks_;
  invalidatePostDrawCaches();
  const auto &state = committed();
  advanceWizardDeathEffects(state.world.dimensions, 1u);
  advanceTransientEffects(1u);
  advancePortalEffects(1u);
  if (pe32Particles_)
    (void)pe32Particles_->stepTick();
  if (pe32Lightning_)
    (void)pe32Lightning_->stepTick();
}

void EncounterScene::renderInterpolated(double alpha) {
  const auto renderTotalStart = std::chrono::steady_clock::now();
  const auto &c = committed();
  publishState(c, alpha, false);
  lastStepTiming_.tick = tick_;
  lastStepTiming_.totalMs =
      lastStepTiming_.simulationMs +
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - renderTotalStart)
          .count();
}

void EncounterScene::prewarmEncounterResources() {
  if (!scene_)
    return;
  std::set<assets::ResourceId> boundInManifest;
  for (const auto &entry : manifest_.assets)
    boundInManifest.insert(entry.id);
  std::set<assets::ResourceId> seen;
  std::vector<assets::ResourceId> prewarm;
  auto add = [&](const assets::ResourceId &id) {
    if (!id.name.empty() && boundInManifest.count(id) != 0 && seen.insert(id).second)
      prewarm.push_back(id);
  };
  const std::size_t prewarmAnimCount =
      (encounterProfile_ && encounterProfile_->native.stampedAnimationCount > 0u &&
       encounterProfile_->native.stampedAnimationCount <= bindings_.animations.size())
          ? encounterProfile_->native.stampedAnimationCount
          : bindings_.animations.size();
  for (std::size_t i = 0; i < prewarmAnimCount; ++i)
    add(bindings_.animations[i]);
  for (const auto &res : bindings_.wizardOwnerResources)
    if (res) add(*res);
  for (const auto &[spell, vis] : bindings_.creatureProjectileVisuals)
    add(vis.resource);
  for (const auto &[obj, vis] : bindings_.worldObjectVisuals)
    add(vis.resource);
  for (const auto &[spell, vis] : bindings_.extendedSpellVisuals)
    add(vis.resource);
  for (const auto &[species, bp] : bodyPartResources_)
    add(bp.resource);
  for (const auto &rec : effectAniRecipes_)
    if (rec.registeredInSession)
      add(rec.resource);
  if (!wizardDieResource_.name.empty())
    add(wizardDieResource_);
  if (!fireworkResource_.name.empty())
    add(fireworkResource_);
  if (powerPointChargeVisual_)
    add(powerPointChargeVisual_->resource);
  if (hermesAnimData_)
    add(hermesAnimData_->resource);
  if (lordKingVisual_)
    add(lordKingVisual_->resource);
  if (flysResource_)
    add(*flysResource_);
  if (selcurResource_)
    add(*selcurResource_);
  scene_->prewarmResources(prewarm);
}

void EncounterScene::pan(int horizontal, int vertical, bool redrawNow) {
  auto camera = pendingCamera_.value_or(scene_->camera());
  const auto &map = scene_->map().map();
  reconstruction::scrollTerrainCamera(camera, map.width, map.height,
                                      horizontal, vertical);
  lastSyncedPublishTick_ = UINT32_MAX;
  if (redrawNow) {
    pendingCamera_.reset();
    scene_->setCamera(camera);
    redraw(scene_->recompose());
  } else {
    pendingCamera_ = camera;
  }
  tick_ = preparedTick_;
}

void EncounterScene::centerCameraOnCell(game::Point cell, bool redrawNow) {
  auto camera = pendingCamera_.value_or(scene_->camera());
  const auto &map = scene_->map().map();
  auto wrapAxis = [](int coord, std::uint32_t span) -> int {
    if (span == 0u)
      return 0;
    const int s = int(span);
    int r = coord % s;
    return r < 0 ? r + s : r;
  };
  const int cx = wrapAxis(cell.x, map.width);
  const int cy = wrapAxis(cell.y, map.height);
  const int cz = std::clamp(cell.z, 0, std::max(0, int(map.layers) - 1));
  reconstruction::setTerrainCameraCellPosition(camera, map.width, map.height, map.layers, cx, cy, cz);
  lastSyncedPublishTick_ = UINT32_MAX;
  if (redrawNow) {
    pendingCamera_.reset();
    scene_->setCamera(camera);
    redraw(scene_->recompose());
  } else {
    pendingCamera_ = camera;
  }
  tick_ = preparedTick_;
}

void EncounterScene::rotateCamera(bool clockwise, bool redrawNow) {
  auto camera = pendingCamera_.value_or(scene_->camera());
  camera.view = (camera.view + (clockwise ? 1u : 3u)) & 3u;
  lastSyncedPublishTick_ = UINT32_MAX;
  if (redrawNow) {
    pendingCamera_.reset();
    scene_->setCamera(camera);
    publishState(committed());
  } else {
    pendingCamera_ = camera;
  }
}

void EncounterScene::setCamera(const reconstruction::TerrainCamera &camera) {
  pendingCamera_.reset();
  scene_->setCamera(camera);
  lastSyncedPublishTick_ = UINT32_MAX;
  publishState(committed());
}

game::Bytes EncounterScene::encodeReplaySnapshot() const {
  if (mission_) {
    auto cp = mission_->exportCheckpoint();
    if (pe32LightFow_ && pe32LightSeeded_)
      cp.mapShroudGrid = pe32LightFow_->shroudGrid();
    return encounter::encodeMissionCheckpoint(cp);
  }
  return game::encodeSnapshot(world().state());
}

bool EncounterScene::restoreReplaySnapshotInPlace(const game::Bytes &snapshotBytes) {
  if (snapshotBytes.empty())
    return false;
  if (mission_) {
    if (!loadedMission_)
      return false;
    auto resumed = loadedMission_->resume(snapshotBytes);
    *mission_ = std::move(resumed);
    lastMissionStepReport_.reset();
    tick_ = mission_->continuation().native.tick;
  } else {
    if (!encounterProfile_)
      return false;
    auto saved = game::decodeSnapshot(snapshotBytes);
    simulation_ = restore(std::move(saved), *encounterProfile_);
    tick_ = simulation_.worldView().state().tick;
  }
  current_.reset();
  ++epoch_;
  transientEffects_.clear();
  nextTransientEffectSlot_ = 1u;
  trackedExtendedEffects_.clear();
  lastSeenEffectImpactSeq_ = 0u;
  lastExplosionFine_.reset();
  trackedCreatureProjectiles_.clear();
  wizardDeathEffects_.clear();
  wizardDeathFireworks_.clear();
  nextWizardDeathSlot_ = 1u;
  deathFinaleTicks_ = 0u;
  bloodSplatters_.clear();
  bodyPartGibs_.clear();
  nextBodyPartGibSlot_ = 1u;
  groundOrderBeacon_ = {};
  dialogueFocus_ = {};
  hermesVisual_ = {};
  hoveredGroundTarget_.reset();
  pendingDestructibleTargets_.clear();
  pendingDoorTargets_.clear();
  previousFinePositions_.clear();
  cachedFowValid_ = false;
  pendingCamera_.reset();
  cachedTerrainBuffers_[0].reset();
  cachedTerrainBuffers_[1].reset();
  cachedTerrainLastSlot_ = -1;
  cachedTerrainAppliedAnimTick_ = UINT32_MAX;
  cachedTerrainAppliedPpFrame_ = 0xFFFFu;
  cachedPublishedLight_.reset();
  invalidatePostDrawCaches();
  lastSyncedPublishTick_ = UINT32_MAX;
  lastBoundVisibilityRevision_ = UINT64_MAX;
  exploredVisibility_.clear();
  currentVisibility_.clear();
  pe32LightSeeded_ = false;
  pe32SavedShroudApplied_ = false;
  pe32FowDriver_.reset();
  const auto &c = committed();
  tick_ = c.native.tick;
  preparedTick_ = tick_;
  seedPrintFxTracker(c);
  updateMinimapVisibility(c);
  publishState(c);
  return true;
}

bool EncounterScene::mutateSandboxState(
    const std::function<void(command_session::Continuation &)> &mutator,
    bool resetVisualTrackers) {
  if (!mutator)
    return false;
  if (mission_) {
    auto bytes = mission_->exportCheckpointBytes();
    auto cp = encounter::decodeMissionCheckpoint(bytes);
    auto c = command_session::decode(cp.simulationState.systems);
    mutator(c);
    for (unsigned i = 0; i < cp.simulationState.slots.size() && i < c.world.creatures.size(); ++i) {
      auto &slot = cp.simulationState.slots[i];
      const auto &a = c.world.creatures[i];
      slot.generation = c.generations[i];
      if (!slot.entity)
        slot.entity = game::Entity{};
      auto &e = *slot.entity;
      e.family = game::Family::creature;
      e.type = a.ai.type;
      e.owner = unsigned(a.ai.owner);
      e.x = a.ai.position.x;
      e.y = a.ai.position.y;
      e.z = a.ai.position.z;
      e.target = a.ai.target < 0
                     ? std::optional<game::Handle>{}
                     : std::optional<game::Handle>{
                           {unsigned(a.ai.target), c.generations.at(unsigned(a.ai.target))}};
    }
    cp.simulationState.systems = command_session::encode(c);
    return restoreReplaySnapshotInPlace(encounter::encodeMissionCheckpoint(cp));
  }
  if (!encounterProfile_)
    return false;
  auto state = simulation_.world().state();
  auto c = command_session::decode(state.systems);
  mutator(c);
  for (unsigned i = 0; i < state.slots.size() && i < c.world.creatures.size(); ++i) {
    auto &slot = state.slots[i];
    const auto &a = c.world.creatures[i];
    slot.generation = c.generations[i];
    if (!slot.entity)
      slot.entity = game::Entity{};
    auto &e = *slot.entity;
    e.family = game::Family::creature;
    e.type = a.ai.type;
    e.owner = unsigned(a.ai.owner);
    e.x = a.ai.position.x;
    e.y = a.ai.position.y;
    e.z = a.ai.position.z;
    e.target = a.ai.target < 0
                   ? std::optional<game::Handle>{}
                   : std::optional<game::Handle>{
                         {unsigned(a.ai.target), c.generations.at(unsigned(a.ai.target))}};
  }
  state.systems = command_session::encode(c);
  simulation_ = restore(std::move(state), *encounterProfile_);
  current_.reset();
  const auto &updated = committed();
  tick_ = updated.native.tick;
  preparedTick_ = tick_;
  if (resetVisualTrackers) {
    previousFinePositions_.clear();
    seedPrintFxTracker(updated);
  }
  cachedTerrainBuffers_[0].reset();
  cachedTerrainBuffers_[1].reset();
  cachedTerrainLastSlot_ = -1;
  cachedTerrainAppliedAnimTick_ = UINT32_MAX;
  cachedTerrainAppliedPpFrame_ = 0xFFFFu;
  cachedPublishedLight_.reset();
  invalidatePostDrawCaches();
  lastSyncedPublishTick_ = UINT32_MAX;
  updateMinimapVisibility(updated);
  publishState(updated);
  return true;
}

game::CommitResult EncounterScene::save(const std::filesystem::path &path) const {
  if (mission_)
    return saveMissionCheckpoint(path);
  return game::writeSnapshot(path, world().state());
}
} // namespace mnm::scene
