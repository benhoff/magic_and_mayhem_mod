#include "encounter_scene.hpp"
#include "../../game/simulation/pe32_los_projectile.hpp"
#include "../command-session/native_geometry.hpp"
#include "../native-encounter/encounter.hpp"
#include "../native-encounter/spell_catalog.hpp"
#include "../../assets/effect_animation_catalog.hpp"
#include "../../assets/palette_lighting.hpp"
#include "../../assets/persistence.hpp"
#include "../../assets/sprite_loader.hpp"
#include "../../reconstruction/rendering/effect_animation_selection.hpp"
#include "../../reconstruction/rendering/terrain_camera.hpp"
#include <QPainter>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <iterator>
#include <stdexcept>
#include <unordered_map>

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

  for (unsigned i = 0; i < profile.native.animation.size(); ++i) {
    if (encounter::isRealmBattle(profile.bytes) && i == 0) {
      const std::string animBase =
          trimWizardAnimBase(!profile.allWizardAnimFiles.empty() && !profile.allWizardAnimFiles[0].empty()
                                 ? profile.allWizardAnimFiles[0]
                                 : profile.wizardAnimFiles[0]);
      const assets::ResourceId id = wizardResourceIdForAnim(animBase);
      manifest.nativeAnimations.push_back(id);
      manifest.assets.push_back(
          {id, {assets::ResourceImageFormat::sprite, "Creatures/" + animBase + ".spr",
                "Creatures/" + animBase + ".ani", {}, {}}});
      continue;
    }
    if (const auto it = assetToSpecies.find(i); it != assetToSpecies.end()) {
      const auto meta = encounter::speciesMetadata(it->second);
      if (!meta)
        throw std::invalid_argument("Missing species metadata for scene animation");
      const assets::ResourceId id{assets::ResourceKind::creature,
                                  canonicalResourceName(meta->name)};
      manifest.nativeAnimations.push_back(id);
      manifest.assets.push_back(
          {id, {assets::ResourceImageFormat::sprite,
                spritePathForAnimation(meta->animationPath),
                meta->animationPath, {}, {}}});
      continue;
    }
    if (encounter::isRealmBattle(profile.bytes)) {
      const unsigned effectIndex = i - 1;
      const assets::ResourceId id{assets::ResourceKind::effect,
                                  "effects" + std::to_string(effectIndex)};
      const std::string base = "Sprites/Effects" + std::to_string(effectIndex);
      manifest.nativeAnimations.push_back(id);
      manifest.assets.push_back(
          {id, {assets::ResourceImageFormat::sprite, base + ".spr",
                base + ".ani", {}, {}}});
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
  return manifest;
}

game::CreatureRuleSession restore(game::State saved,
                                  const encounter::Profile &profile) {
  game::World world(0);
  world.restore(std::move(saved));
  return {std::move(world), encounter::runtime(profile)};
}

const command_session::model::AutonomousCreature *
liveCreature(const game::World &world, const command_session::Continuation &state,
             SceneIdentity identity) {
  const auto *entity = world.find({identity.slot, identity.generation});
  if (!entity || identity.family != game::Family::creature ||
      entity->family != identity.family)
    return nullptr;
  const auto &actor = state.world.creatures.at(identity.slot);
  return actor.ai.active && actor.ai.health > 0 ? &actor : nullptr;
}

const command_session::model::AutonomousCreature *
liveCreatureInSlots(const std::vector<game::Slot> &slots,
                    const command_session::Continuation &state, SceneIdentity identity) {
  if (identity.family != game::Family::creature || identity.slot >= slots.size() ||
      identity.slot >= state.world.creatures.size())
    return nullptr;
  const auto &slot = slots[identity.slot];
  if (!slot.entity || slot.generation != identity.generation ||
      slot.entity->family != game::Family::creature)
    return nullptr;
  const auto &actor = state.world.creatures[identity.slot];
  return actor.ai.active && actor.ai.health > 0 ? &actor : nullptr;
}

QImage stripDialogueBlueKey(const QImage &src) {
  if (src.isNull())
    return {};
  QImage img = src.convertToFormat(QImage::Format_ARGB32);
  for (int y = 0; y < img.height(); ++y) {
    auto *row = reinterpret_cast<QRgb *>(img.scanLine(y));
    for (int x = 0; x < img.width(); ++x) {
      const int r = qRed(row[x]);
      const int g = qGreen(row[x]);
      const int b = qBlue(row[x]);
      if (b >= 140 && b > r + 45 && b > g + 45)
        row[x] = qRgba(0, 0, 0, 0);
      else if (b >= 110 && b > r + 30 && b > g + 30) {
        const int diff = b - std::max(r, g);
        const int alpha = std::clamp(255 - (diff - 30) * 16, 0, 255);
        row[x] = qRgba(r, g, std::min(b, std::max(r, g) + 12), alpha);
      }
    }
  }
  return img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

assets::AssetStore assetStore(const std::filesystem::path &root) {
  auto result = assets::AssetStore::create(root);
  if (const auto *error = std::get_if<assets::Error>(&result))
    throw std::runtime_error(error->detail);
  return std::get<assets::AssetStore>(std::move(result));
}

std::vector<QImage> loadSpriteImages(const assets::AssetStore &store,
                                     const std::string &relativePath,
                                     unsigned maxFrames = 256) {
  std::vector<QImage> out;
  auto opened = store.open(relativePath);
  auto *filePtr = std::get_if<std::unique_ptr<assets::AssetFile>>(&opened);
  if (!filePtr || !*filePtr)
    return out;
  assets::SpriteLimits limits;
  limits.inputBytes = 16 * 1024 * 1024;
  limits.frames = 1500;
  limits.width = 256;
  limits.height = 256;
  limits.pixels = 16 * 1024 * 1024;
  limits.decodedBytes = 32 * 1024 * 1024;
  limits.scannedBytes = 32 * 1024 * 1024;
  auto decoded = assets::loadSprite(**filePtr, limits);
  const auto *sprite = std::get_if<assets::Sprite>(&decoded);
  if (!sprite)
    return out;
  const std::size_t count = std::min<std::size_t>(sprite->frames.size(), maxFrames);
  out.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    const auto &frame = sprite->frames[i];
    if (frame.empty()) {
      out.emplace_back();
      continue;
    }
    QImage img(int(frame.width), int(frame.height), QImage::Format_ARGB32);
    if (img.isNull()) {
      out.emplace_back();
      continue;
    }
    for (unsigned y = 0; y < frame.height; ++y) {
      auto *row = reinterpret_cast<QRgb *>(img.scanLine(int(y)));
      for (unsigned x = 0; x < frame.width; ++x) {
        const std::size_t n = std::size_t(y) * frame.width + x;
        if (!frame.opaqueMask[n]) {
          row[x] = 0;
          continue;
        }
        if (sprite->storage == assets::SpriteStorage::rgb565) {
          const auto word = std::get<std::vector<std::uint16_t>>(frame.pixels)[n];
          const unsigned r = word >> 11;
          const unsigned g = (word >> 5) & 63u;
          const unsigned b = word & 31u;
          row[x] = qRgb((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2));
        } else if (frame.paletteIndex && *frame.paletteIndex < sprite->palettes.size()) {
          const auto idx = std::get<std::vector<std::uint8_t>>(frame.pixels)[n];
          const auto rgb = sprite->palettes[*frame.paletteIndex][idx];
          row[x] = qRgb(rgb.red, rgb.green, rgb.blue);
        } else {
          row[x] = 0;
        }
      }
    }
    out.push_back(std::move(img));
  }
  return out;
}

std::vector<QImage> nonEmptyFrames(std::vector<QImage> frames, std::size_t cap = 16) {
  std::vector<QImage> out;
  for (auto &img : frames) {
    if (!img.isNull()) {
      out.push_back(std::move(img));
      if (out.size() >= cap)
        break;
    }
  }
  return out;
}

std::vector<EncounterArtAtlas::ManaOrbSlice> loadManaOrbSlices(
    const assets::AssetStore &store, const std::string &relativePath) {
  std::vector<EncounterArtAtlas::ManaOrbSlice> out;
  auto opened = store.open(relativePath);
  auto *filePtr = std::get_if<std::unique_ptr<assets::AssetFile>>(&opened);
  if (!filePtr || !*filePtr)
    return out;
  assets::SpriteLimits limits;
  limits.inputBytes = 16 * 1024 * 1024;
  limits.frames = 256;
  limits.width = 256;
  limits.height = 256;
  limits.pixels = 16 * 1024 * 1024;
  limits.decodedBytes = 32 * 1024 * 1024;
  limits.scannedBytes = 32 * 1024 * 1024;
  auto decoded = assets::loadSprite(**filePtr, limits);
  const auto *sprite = std::get_if<assets::Sprite>(&decoded);
  if (!sprite)
    return out;
  out.reserve(sprite->frames.size());
  for (const auto &frame : sprite->frames) {
    EncounterArtAtlas::ManaOrbSlice slice;
    slice.originX = frame.originX;
    slice.originY = frame.originY;
    if (!frame.empty()) {
      QImage img(int(frame.width), int(frame.height), QImage::Format_ARGB32);
      if (!img.isNull()) {
        for (unsigned y = 0; y < frame.height; ++y) {
          auto *row = reinterpret_cast<QRgb *>(img.scanLine(int(y)));
          for (unsigned x = 0; x < frame.width; ++x) {
            const std::size_t n = std::size_t(y) * frame.width + x;
            if (!frame.opaqueMask[n]) {
              row[x] = 0;
              continue;
            }
            if (sprite->storage == assets::SpriteStorage::rgb565) {
              const auto word = std::get<std::vector<std::uint16_t>>(frame.pixels)[n];
              const unsigned r = word >> 11;
              const unsigned g = (word >> 5) & 63u;
              const unsigned b = word & 31u;
              row[x] = qRgb((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2));
            } else if (frame.paletteIndex && *frame.paletteIndex < sprite->palettes.size()) {
              const auto idx = std::get<std::vector<std::uint8_t>>(frame.pixels)[n];
              const auto rgb = sprite->palettes[*frame.paletteIndex][idx];
              row[x] = qRgb(rgb.red, rgb.green, rgb.blue);
            } else {
              row[x] = 0;
            }
          }
        }
        slice.image = std::move(img);
      }
    }
    out.push_back(std::move(slice));
  }
  return out;
}

EncounterArtAtlas loadEncounterArtAtlas(const std::filesystem::path &install) {
  EncounterArtAtlas atlas;
  atlas.installRoot = install;
  auto storeRes = assets::AssetStore::create(install);
  const auto *store = std::get_if<assets::AssetStore>(&storeRes);
  if (!store)
    return atlas;
  atlas.spellIcons = loadSpriteImages(*store, "Sprites/SplIcons.spr", 160);
  atlas.creaturePortraits = loadSpriteImages(*store, "Sprites/spotIcons.spr", 32);
  if (auto opened = store->open("Interface/CharacterScreen/800x600/WizardFace0.JPG");
      auto *f = std::get_if<std::unique_ptr<assets::AssetFile>>(&opened)) {
    if (auto bytes = assets::readWhole(**f, 2 * 1024 * 1024);
        const auto *data = std::get_if<std::vector<std::uint8_t>>(&bytes)) {
      QImage img = QImage::fromData(data->data(), int(data->size()));
      if (!img.isNull()) {
        img = img.convertToFormat(QImage::Format_ARGB32);
        const int w = img.width(), h = img.height();
        auto isBlueKey = [](QRgb px) {
          const int r = qRed(px), g = qGreen(px), b = qBlue(px);
          return b >= 140 && b > r + 65 && b > g + 65;
        };
        std::vector<std::uint8_t> visited(std::size_t(w) * std::size_t(h), 0u);
        std::vector<QPoint> stack;
        stack.reserve(std::size_t(w + h) * 2u);
        auto tryPush = [&](int x, int y) {
          if (x < 0 || y < 0 || x >= w || y >= h) return;
          const std::size_t idx = std::size_t(y) * std::size_t(w) + std::size_t(x);
          if (!visited[idx] && isBlueKey(img.pixel(x, y))) {
            visited[idx] = 1u;
            stack.emplace_back(x, y);
          }
        };
        for (int x = 0; x < w; ++x) { tryPush(x, 0); tryPush(x, h - 1); }
        for (int y = 0; y < h; ++y) { tryPush(0, y); tryPush(w - 1, y); }
        while (!stack.empty()) {
          const QPoint pt = stack.back();
          stack.pop_back();
          img.setPixel(pt, qRgba(0, 0, 0, 0));
          tryPush(pt.x() - 1, pt.y());
          tryPush(pt.x() + 1, pt.y());
          tryPush(pt.x(), pt.y() - 1);
          tryPush(pt.x(), pt.y() + 1);
        }
        int minX = w, minY = h, maxX = -1, maxY = -1;
        for (int y = 0; y < h; ++y) {
          const QRgb *row = reinterpret_cast<const QRgb *>(img.constScanLine(y));
          for (int x = 0; x < w; ++x) {
            if (qAlpha(row[x]) > 16) {
              minX = std::min(minX, x);
              minY = std::min(minY, y);
              maxX = std::max(maxX, x);
              maxY = std::max(maxY, y);
            }
          }
        }
        if (maxX >= minX && maxY >= minY) {
          const int pad = 4;
          const QRect crop(std::max(0, minX - pad), std::max(0, minY - pad),
                           std::min(w, maxX + pad + 1) - std::max(0, minX - pad),
                           std::min(h, maxY + pad + 1) - std::max(0, minY - pad));
          img = img.copy(crop);
        }
        atlas.wizardPortrait = std::move(img);
      }
    }
  }
  atlas.manaBlackSlices = loadManaOrbSlices(*store, "Sprites/manablack.spr");
  atlas.manaDullSlices = loadManaOrbSlices(*store, "Sprites/manadullyellow.spr");
  atlas.manaYellowSlices = loadManaOrbSlices(*store, "Sprites/manayellow.spr");
  {
    std::vector<QImage> yellowImgs;
    yellowImgs.reserve(atlas.manaYellowSlices.size());
    for (const auto &s : atlas.manaYellowSlices)
      yellowImgs.push_back(s.image);
    atlas.manaShardFrames = nonEmptyFrames(std::move(yellowImgs), 16);
  }
  atlas.magicItemFrames = nonEmptyFrames(loadSpriteImages(*store, "Sprites/magico80.spr", 64), 32);
  if (atlas.magicItemFrames.empty())
    atlas.magicItemFrames = nonEmptyFrames(loadSpriteImages(*store, "Sprites/magico64.spr", 64), 32);
  atlas.markerFrames = loadSpriteImages(*store, "Sprites/markers.spr", 64);
  atlas.cureFrames = nonEmptyFrames(loadSpriteImages(*store, "Sprites/Cure.spr", 16), 8);
  atlas.subvertFrames = nonEmptyFrames(loadSpriteImages(*store, "Sprites/Subvert.spr", 16), 8);
  atlas.projectileFrames = nonEmptyFrames(loadSpriteImages(*store, "Sprites/effects0.spr", 24), 12);
  atlas.hazardFrames = nonEmptyFrames(loadSpriteImages(*store, "Sprites/effects4.spr", 24), 12);
  atlas.totemFrames = nonEmptyFrames(loadSpriteImages(*store, "Sprites/Effects6.spr", 24), 12);
  atlas.lightningFrames = nonEmptyFrames(loadSpriteImages(*store, "Sprites/effects7.spr", 24), 12);
  return atlas;
}
QImage decodeEffectAniAtlasFrame(const EncounterArtAtlas &atlas,
                                 const EncounterArtAtlas::EffectAniFrameSpec &spec,
                                 unsigned tick) {
  if (spec.frames.empty() || atlas.installRoot.empty())
    return {};
  auto cacheIt = atlas.effectFileFramesCache.find(spec.assetIndex);
  if (cacheIt == atlas.effectFileFramesCache.end()) {
    std::vector<QImage> decoded;
    auto storeRes = assets::AssetStore::create(atlas.installRoot);
    if (const auto *store = std::get_if<assets::AssetStore>(&storeRes)) {
      decoded = loadSpriteImages(
          *store, "Sprites/Effects" + std::to_string(spec.assetIndex) + ".spr", 1500u);
    }
    cacheIt = atlas.effectFileFramesCache.emplace(spec.assetIndex, std::move(decoded)).first;
  }
  const auto &allFrames = cacheIt->second;
  if (allFrames.empty())
    return {};
  const std::uint32_t frameIdx = spec.frames[(tick / 2u) % spec.frames.size()];
  if (frameIdx >= allFrames.size())
    return {};
  return allFrames[frameIdx];
}
} // namespace

QImage EncounterArtAtlas::spellIcon(unsigned spellId) const {
  if (spellIcons.empty())
    return {};
  // Authentic Chaos.exe Sprites/SplIcons.spr layout: spells start at frame (spellId + 2).
  // (Matches LiveHudAssets / live_gameplay_hud.cpp: frameIdx = rec.id + 2u.)
  const std::size_t frameIdx = std::size_t(spellId) + 2u;
  if (frameIdx < spellIcons.size() && !spellIcons[frameIdx].isNull())
    return spellIcons[frameIdx];
  if (spellId < spellIcons.size() && !spellIcons[spellId].isNull())
    return spellIcons[spellId];
  const std::size_t idx = frameIdx % spellIcons.size();
  return spellIcons[idx];
}

QImage EncounterArtAtlas::unitPortrait(unsigned type) const {
  if (type == 0)
    return wizardPortrait;
  if (type < creaturePortraits.size() && !creaturePortraits[type].isNull())
    return creaturePortraits[type];
  return {};
}

QImage EncounterArtAtlas::mapItemSprite(unsigned kind, unsigned itemId, unsigned tick) const {
  if (kind == 0u) {
    if (QImage authentic = worldObjectSprite(19u, tick); !authentic.isNull())
      return authentic;
    if (!manaShardFrames.empty())
      return manaShardFrames[(tick / 2u) % manaShardFrames.size()];
  }
  if (kind == 3u) {
    if (QImage authentic = worldObjectSprite(0u, tick); !authentic.isNull())
      return authentic;
  }
  if (!magicItemFrames.empty())
    return magicItemFrames[(itemId + kind * 5u) % magicItemFrames.size()];
  return {};
}

QImage EncounterArtAtlas::markerFrame(unsigned index) const {
  if (index < markerFrames.size())
    return markerFrames[index];
  return {};
}

QImage EncounterArtAtlas::manaOrbIcon(unsigned mana, unsigned maxMana, unsigned cost) const {
  const std::size_t slices =
      std::min({manaBlackSlices.size(), manaDullSlices.size(), manaYellowSlices.size()});
  if (slices == 0u)
    return {};
  const unsigned denom = std::max(1u, maxMana);
  const unsigned clampedMana = std::min(mana, denom);
  if (manaOrbCacheValid && manaOrbCacheMana == clampedMana && manaOrbCacheMax == denom &&
      manaOrbCacheCost == cost) {
    return manaOrbCacheImage;
  }
  // Exact Chaos.exe 0x4c5ab0..0x4c5d09 128-slice radial mana ring logic:
  //   [0, brightEnd)     -> ManaYellow.spr     (bright yellow: mana remaining after cast)
  //   [brightEnd, filled)-> ManaDullYellow.spr (dull yellow: cost of armed cast, or all mana if unaffordable)
  //   [filled, slices)   -> manablack.spr      (black: empty mana)
  const std::size_t filled =
      clampedMana == 0u
          ? 0u
          : std::min<std::size_t>(slices, (std::uint64_t(clampedMana) * slices) / denom);
  std::size_t brightEnd = filled;
  if (cost > 0u) {
    if (clampedMana < cost) {
      brightEnd = 0u;
    } else if (clampedMana == cost && clampedMana > 0u) {
      brightEnd = std::min<std::size_t>(1u, filled);
    } else {
      brightEnd = std::min<std::size_t>(
          filled, (std::uint64_t(clampedMana - cost) * slices) / denom);
      if (brightEnd == filled && filled > 1u)
        brightEnd = filled - 1u;
    }
  }
  // Compute exact slice extents relative to anchor (0, 0) so no slice is clipped
  // (installed manayellow.spr has negative origins [-99..0], spanning [0..120] x [0..119]).
  int minX = INT_MAX, minY = INT_MAX, maxX = INT_MIN, maxY = INT_MIN;
  for (std::size_t i = 0; i < slices; ++i) {
    const auto &slice = manaYellowSlices[i];
    if (slice.image.isNull())
      continue;
    minX = std::min(minX, -slice.originX);
    minY = std::min(minY, -slice.originY);
    maxX = std::max(maxX, -slice.originX + slice.image.width());
    maxY = std::max(maxY, -slice.originY + slice.image.height());
  }
  if (minX > maxX || minY > maxY)
    return {};
  const int spanW = maxX - minX;
  const int spanH = maxY - minY;
  const int side = std::max(spanW, spanH) + 4;
  const int ox = (side - spanW) / 2 - minX;
  const int oy = (side - spanH) / 2 - minY;
  QImage canvas(side, side, QImage::Format_ARGB32_Premultiplied);
  canvas.fill(Qt::transparent);
  QPainter p(&canvas);
  for (std::size_t i = 0; i < slices; ++i) {
    const auto &slice = (i < brightEnd) ? manaYellowSlices[i]
                        : (i < filled)  ? manaDullSlices[i]
                                        : manaBlackSlices[i];
    if (!slice.image.isNull())
      p.drawImage(ox - slice.originX, oy - slice.originY, slice.image);
  }
  p.end();
  manaOrbCacheValid = true;
  manaOrbCacheMana = clampedMana;
  manaOrbCacheMax = denom;
  manaOrbCacheCost = cost;
  manaOrbCacheImage = canvas;
  return canvas;
}

QImage EncounterArtAtlas::worldObjectSprite(unsigned objectType, unsigned tick) const {
  if (const auto it = worldObjectAnimSpecs.find(objectType); it != worldObjectAnimSpecs.end()) {
    if (QImage img = decodeEffectAniAtlasFrame(*this, it->second, tick); !img.isNull())
      return img;
  }
  if (objectType == 19u && !manaShardFrames.empty())
    return manaShardFrames[(tick / 2u) % manaShardFrames.size()];
  if (!magicItemFrames.empty())
    return magicItemFrames[objectType % magicItemFrames.size()];
  return {};
}

bool EncounterArtAtlas::hasWorldObjectSprite(unsigned objectType) const {
  const auto it = worldObjectAnimSpecs.find(objectType);
  return it != worldObjectAnimSpecs.end() && !it->second.frames.empty();
}

bool EncounterArtAtlas::hasSpellEffectSprite(unsigned spellId) const {
  const auto it = spellEffectAnimSpecs.find(spellId);
  return it != spellEffectAnimSpecs.end() && !it->second.frames.empty();
}

QImage EncounterArtAtlas::effectSprite(unsigned extendedKind, unsigned spellId, unsigned tick) const {
  if (const auto it = spellEffectAnimSpecs.find(spellId); it != spellEffectAnimSpecs.end()) {
    if (QImage img = decodeEffectAniAtlasFrame(*this, it->second, tick); !img.isNull())
      return img;
  }
  const auto pick = [tick](const std::vector<QImage> &frames) -> QImage {
    if (frames.empty())
      return {};
    return frames[(tick / 2u) % frames.size()];
  };
  if (spellId == 41 && !cureFrames.empty())
    return pick(cureFrames);
  if (spellId == 54 && !subvertFrames.empty())
    return pick(subvertFrames);
  switch (extendedKind) {
  case unsigned(command_session::NativeExtendedEffectKind::areaProjectile):
  case unsigned(command_session::NativeExtendedEffectKind::bombardment):
  case unsigned(command_session::NativeExtendedEffectKind::summonThrow):
  case unsigned(command_session::NativeExtendedEffectKind::castDelivery):
    return pick(projectileFrames);
  case unsigned(command_session::NativeExtendedEffectKind::persistentZone):
    return pick(hazardFrames);
  case unsigned(command_session::NativeExtendedEffectKind::totem):
    return pick(totemFrames);
  case unsigned(command_session::NativeExtendedEffectKind::lightning):
    return pick(lightningFrames);
  case unsigned(command_session::NativeExtendedEffectKind::targetedBuff):
    return pick(cureFrames);
  case unsigned(command_session::NativeExtendedEffectKind::targetedDebuff):
    return pick(subvertFrames);
  default:
    return {};
  }
}

QImage EncounterArtAtlas::dialoguePortrait(const std::string &portraitName) const {
  if (portraitName.empty() || installRoot.empty())
    return {};
  std::string key = portraitName;
  std::transform(key.begin(), key.end(), key.begin(),
                 [](unsigned char ch) { return char(std::tolower(ch)); });
  if (auto it = dialoguePortraitCache.find(key); it != dialoguePortraitCache.end())
    return it->second;
  QImage img;
  auto storeRes = assets::AssetStore::create(installRoot);
  if (const auto *store = std::get_if<assets::AssetStore>(&storeRes)) {
    const std::string candidates[3] = {
        "Portraits/800x600/" + portraitName + " 800x600.JPG",
        "Portraits/800x600/" + portraitName + " 800x600.jpg",
        "Portraits/640x480/" + portraitName + " 640x480.JPG",
    };
    for (const auto &rel : candidates) {
      auto opened = store->open(rel);
      auto *f = std::get_if<std::unique_ptr<assets::AssetFile>>(&opened);
      if (!f || !*f)
        continue;
      if (auto bytes = assets::readWhole(**f, 2 * 1024 * 1024);
          const auto *data = std::get_if<std::vector<std::uint8_t>>(&bytes)) {
        img = stripDialogueBlueKey(QImage::fromData(data->data(), int(data->size())));
        if (!img.isNull())
          break;
      }
    }
  }
  if (img.isNull() && key.find("cornelius") != std::string::npos)
    img = wizardPortrait;
  dialoguePortraitCache.emplace(std::move(key), img);
  return img;
}

const char *spellName(unsigned spellId) {
  if (command_session::isAnySummonSpell(spellId))
    return encounter::creatureName(spellId);
  switch (spellId) {
  case 33: return "Gooey Blob";
  case 34: return "Meteor Shower";
  case 35: return "Tangle Vine";
  case 36: return "Unsummon Delay";
  case 38: return "Bury";
  case 41: return "Cure";
  case 42: return "Blood Lust";
  case 43: return "Disenchant";
  case 44: return "Earthbind";
  case 46: return "Gorgon Stare";
  case 50: return "Lure";
  case 52: return "Raise Dead";
  case 54: return "Subversion";
  case 55: return "Teleport";
  case 58: return "Fire";
  case 60: return "Unsummon";
  case 62: return "Super Fireball";
  case 65: return "Pestilence";
  case 68: return "Sloth";
  case 69: return "Totem of Life";
  case 70: return "Guardian";
  case 71: return "Fireball";
  case 72: return "Lightning";
  case 73: return "Magic Sphere";
  case 74: return "Iron Skin";
  case 75: return "Tornado";
  case 76: return "Terror";
  case 77: return "Magic Mist";
  case 78: return "Scythian Bow";
  case 79: return "Lucifer's Farewell";
  case 80: return "Levitate";
  case 81: return "Judgement";
  case 82: return "Haste";
  case 83: return "Excalibur";
  case 84: return "Ornithopter";
  case 85: return "Invisibility";
  case 86: return "Illusion";
  case 87: return "Chain Lightning";
  case 88: return "Storm Lightning";
  case 89: return "Super Fireball";
  case 90: return "Creature Explode";
  case 91: return "Totem of Fear";
  case 92: return "Lorelei";
  case 93: return "Arrow";
  case 94: return "Stone";
  case 95: return "Spear";
  case 96: return "Quill";
  case 97: return "Hypnotic Gaze";
  case 98: return "Magic Arrow";
  case 99: return "Fire Attack";
  case 100: return "Bolt Lightning";
  default: return "Spell";
  }
}

const char *ingredientName(unsigned ingredientId) {
  // Exact 21 installed Magic & Mayhem ingredients matching CFG/Encrypted/mitems.cfg & CFG/mitt.cfg.
  static constexpr const char *kNames[21] = {
      "Alectorius",          "Brimstone",    "Tincal",       "Mandrake",
      "Holly",               "Laurel",       "Phosphorus",   "Hemlock",
      "Belladonna",          "Clover",       "Galactides",   "Bloodstone",
      "Blue Zircon",         "Valerian",     "Salamanders Feather", "Calundronius",
      "Silver",              "Mistletoe",    "Iron",         "Sardonyx",
      "Diamond"};
  return ingredientId < 21u ? kNames[ingredientId] : "Ingredient";
}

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
  auto mission = loaded.resume(bytes);
  return EncounterScene(MissionTag{}, install, std::move(loaded), std::move(mission),
                        shareContext, externalSurface);
}

std::unique_ptr<EncounterScene> EncounterScene::createMissionUnique(
    const std::filesystem::path &install,
    const encounter::InstalledMissionLoadOptions &options,
    QOpenGLContext *shareContext,
    QOffscreenSurface *externalSurface) {
  auto loaded = encounter::loadInstalledCampaignMission(install, options);
  auto mission = loaded.start(options.seed);
  return std::unique_ptr<EncounterScene>(new EncounterScene(
      MissionTag{}, install, std::move(loaded), std::move(mission), shareContext, externalSurface));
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
  if (!cp.simulationState.campaign.empty() && loaded.profile.bytes != cp.simulationState.campaign)
    loaded.profile = encounter::decodeInputs(cp.simulationState.campaign);
  auto mission = loaded.resume(bytes);
  return std::unique_ptr<EncounterScene>(new EncounterScene(
      MissionTag{}, install, std::move(loaded), std::move(mission), shareContext, externalSurface));
}

std::unique_ptr<EncounterScene> EncounterScene::openMissionFromBytes(
    const std::filesystem::path &install,
    const encounter::InstalledMissionLoadOptions &options,
    const game::Bytes &checkpointBytes,
    QOpenGLContext *shareContext,
    QOffscreenSurface *externalSurface) {
  auto loaded = encounter::loadInstalledCampaignMission(install, options);
  const auto cp = encounter::decodeMissionCheckpoint(checkpointBytes);
  if (!cp.simulationState.campaign.empty() && loaded.profile.bytes != cp.simulationState.campaign)
    loaded.profile = encounter::decodeInputs(cp.simulationState.campaign);
  auto mission = loaded.resume(checkpointBytes);
  return std::unique_ptr<EncounterScene>(new EncounterScene(
      MissionTag{}, install, std::move(loaded), std::move(mission), shareContext, externalSurface));
}

EncounterScene::EncounterScene(MissionTag, const std::filesystem::path &install,
                               encounter::LoadedCampaignMission loaded,
                               encounter::CampaignMissionSession mission,
                               QOpenGLContext *shareContext,
                               QOffscreenSurface *externalSurface)
    : simulation_([&] {
        manifest_ = realmSceneManifest(loaded.profile, loaded.terrainSpriteDir);
        bindings_ = nativeSceneBindings(loaded.profile.native, manifest_.nativeAnimations,
                                        loaded.profile.initial.native.profileStamp);
        bindings_.crocodileViewZero = false;
        bindings_.visualElevationAndShadows = true;
        bindings_.enableStatusPrintFx = true;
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
  auto source = nativeSceneSnapshot(c, bindings_, epoch_, ++revision_);
  const auto &d = source.dimensions;
  reconstruction::bindTerrainCamera(manifest.camera, d.x, d.y, d.z);
  reconstruction::setTerrainCameraViewport(manifest.camera, manifest.viewport);
  reconstruction::expandTerrainCameraWindow(manifest.camera, d.x, d.y, d.z, manifest.viewport);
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
  limits.draws = sceneDrawLimit_;
  limits.rendering.draws = sceneDrawLimit_;
  limits.rendering.cache.indexedAtlas = true;
  limits.rendering.cacheColourRectangles = true;
  limits.resources.residentResources = 192;
  limits.resources.decodedBytes = 256ULL * 1024 * 1024;
  scene_ = std::make_unique<SceneSession>(
      gl_, assetStore(install), manifest, limits,
      source.terrain, SceneMapInputKind::assetSequences);
  if (encounterProfile_) {
    std::vector<assets::ResourceId> prewarm = bindings_.animations;
    for (const auto &res : bindings_.wizardOwnerResources) {
      if (res)
        prewarm.push_back(*res);
    }
    if (hermesAnimData_)
      prewarm.push_back(hermesAnimData_->resource);
    scene_->prewarmResources(prewarm);
  }
  art_ = loadEncounterArtAtlas(install);
  populateArtAtlasEffectSpecs();
  updateMinimapVisibility(c);
  if (inWorldFogOfWar_ && !currentVisibility_.empty()) {
    auto initialBindings = bindings_;
    initialBindings.visibilityMask = currentVisibility_;
    populateTransientEffectBindings(initialBindings, c);
    source = nativeSceneSnapshot(c, initialBindings, epoch_, ++revision_);
  } else {
    auto initialBindings = bindings_;
    populateTransientEffectBindings(initialBindings, c);
    source = nativeSceneSnapshot(c, initialBindings, epoch_, ++revision_);
  }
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
  }
  loadVisualFxCatalogs(install);
  seedPrintFxTracker(c);
  auto source = nativeSceneSnapshot(c, bindings_, epoch_, ++revision_);
  const auto &d = source.dimensions;
  reconstruction::bindTerrainCamera(manifest.camera, d.x, d.y, d.z);
  reconstruction::setTerrainCameraViewport(manifest.camera, manifest.viewport);
  reconstruction::expandTerrainCameraWindow(manifest.camera, d.x, d.y, d.z, manifest.viewport);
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
  limits.draws = sceneDrawLimit_;
  limits.rendering.draws = sceneDrawLimit_;
  limits.rendering.cache.indexedAtlas = bool(c.native.wizards) || bool(encounterProfile_);
  limits.rendering.cacheColourRectangles = true;
  limits.resources.residentResources = 192;
  limits.resources.decodedBytes = 256ULL * 1024 * 1024;
  scene_ = std::make_unique<SceneSession>(
      gl_, assetStore(install), manifest, limits,
      source.terrain, SceneMapInputKind::assetSequences);
  if (encounterProfile_) {
    std::vector<assets::ResourceId> prewarm = bindings_.animations;
    for (const auto &res : bindings_.wizardOwnerResources) {
      if (res)
        prewarm.push_back(*res);
    }
    if (hermesAnimData_)
      prewarm.push_back(hermesAnimData_->resource);
    scene_->prewarmResources(prewarm);
  }
  art_ = loadEncounterArtAtlas(install);
  populateArtAtlasEffectSpecs();
  updateMinimapVisibility(c);
  if (inWorldFogOfWar_ && !currentVisibility_.empty()) {
    auto initialBindings = bindings_;
    initialBindings.visibilityMask = currentVisibility_;
    populateTransientEffectBindings(initialBindings, c);
    source = nativeSceneSnapshot(c, initialBindings, epoch_, ++revision_);
  } else {
    auto initialBindings = bindings_;
    populateTransientEffectBindings(initialBindings, c);
    source = nativeSceneSnapshot(c, initialBindings, epoch_, ++revision_);
  }
  publish(std::move(source), &c);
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
  authenticSpellIds_.clear();
  bindings_.worldObjectVisuals.clear();
  bindings_.extendedSpellVisuals.clear();
  pe32VfxConfig_ = render::Pe32VfxConfig::retailDefaults();
  pe32LightConfig_ = render::Pe32LightConfig::retailDefaults();
  pe32SelectTolerance_ = render::kPe32RetailSelectTolerance;
  if (!install.empty()) {
    auto storeRes = assets::AssetStore::create(install);
    if (const auto *store = std::get_if<assets::AssetStore>(&storeRes)) {
      auto bundleRes = assets::loadEncryptedGameDataBundle(*store);
      if (const auto *bundle = std::get_if<assets::EncryptedGameDataBundle>(&bundleRes)) {
        if (!bundle->printFx.programs.empty())
          printFxCatalog_ = bundle->printFx;
        colorLutConfig_ = render::colorLutConfigFromCatalog(bundle->colorTables);
        effectTypeCatalog_ = bundle->effects;
        objectCatalog_ = bundle->objects;
        if (!encounterProfile_ && !objectCatalog_.objects.empty())
          artifactCatalog_ = game::buildArtifactCatalog(objectCatalog_);
      }
      auto chaosFile = store->open("CFG/Encrypted/chaos.cfg");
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
        auto cfgFile = store->open("CFG/Encrypted/chaos.cfg");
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
        auto prefFile = store->open("CFG/prefs.cfg");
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
      // Bind authentic effectani.cfg sprites for creature ranged projectiles (SPELL_93..100).
      bindings_.creatureProjectileVisuals.clear();
      try {
        auto effectCatalog = assets::loadEffectAnimationCatalog(*store);
        std::vector<std::shared_ptr<const assets::Animation>> sharedAnims;
        sharedAnims.reserve(effectCatalog.animations.size());
        for (auto &anim : effectCatalog.animations)
          sharedAnims.push_back(std::make_shared<const assets::Animation>(std::move(anim)));
        for (unsigned spell : {93u, 94u, 95u, 96u, 97u, 98u, 99u, 100u}) {
          const unsigned lookupSpell = (spell == 100u) ? 102u : spell;
          const auto ordinal =
              (spell == 97u)
                  ? 30u // Authentic effectani.cfg ANI_30 hypnotic spiral for Black Dog Gaze
                  : reconstruction::selectEffectAnimation(3u, lookupSpell, {}, UINT32_MAX, {});
          if (ordinal == reconstruction::NoEffectAnimation ||
              ordinal >= effectCatalog.recipes.entries.size())
            continue;
          const auto &recipe = effectCatalog.recipes.entries[ordinal];
          if (recipe.assetIndex >= sharedAnims.size())
            continue;
          const assets::ResourceId wanted{assets::ResourceKind::effect,
                                          "effects" + std::to_string(recipe.assetIndex)};
          const bool registered = std::any_of(
              bindings_.animations.begin(), bindings_.animations.end(),
              [&](const assets::ResourceId &id) {
                return id.kind == wanted.kind && id.name == wanted.name;
              });
          if (!registered)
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
          loaded.registeredInSession = std::any_of(
              bindings_.animations.begin(), bindings_.animations.end(),
              [&](const assets::ResourceId &id) {
                return id.kind == loaded.resource.kind && id.name == loaded.resource.name;
              });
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
            vis.lit = (rec.printer == 31u);
            vis.liftZ = 16;
            vis.cycleStates = rec.cycleStates;
            bindings_.worldObjectVisuals.emplace(objSpec.id, std::move(vis));
          }
        }

        // 2. Bind authentic effectani.cfg sprites for extended wizard spells via selectEffectAnimation.
        auto bindExtendedSpell = [&](unsigned spellId, unsigned phase, std::uint32_t ordinal,
                                     int liftZ = 16) {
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
            vis.lit = (rec.printer == 31u);
            vis.liftZ = liftZ;
            vis.cycleStates = rec.cycleStates;
            bindings_.extendedSpellVisuals[spellId | (phase << 16)] = std::move(vis);
          }
        };
        const std::vector<std::uint32_t> noClasses;
        // Core selectEffectAnimation() mappings
        bindExtendedSpell(71u, 0u, reconstruction::selectEffectAnimation(2u, 71u, noClasses, UINT32_MAX, noClasses), 16); // Fireball -> ANI_0
        bindExtendedSpell(62u, 0u, reconstruction::selectEffectAnimation(5u, 62u, noClasses, UINT32_MAX, noClasses), 16); // Super Fireball -> ANI_0
        bindExtendedSpell(62u, 2u, reconstruction::selectEffectAnimation(0u, 62u, noClasses, UINT32_MAX, noClasses), 16); // Super Fireball flame -> ANI_59
        bindExtendedSpell(89u, 0u, reconstruction::selectEffectAnimation(2u, 89u, noClasses, UINT32_MAX, noClasses), 16); // Super Fireball (straight) -> ANI_0
        bindExtendedSpell(89u, 2u, reconstruction::selectEffectAnimation(0u, 89u, noClasses, UINT32_MAX, noClasses), 16);
        bindExtendedSpell(33u, 1u, 41u, 16); // Gooey Blob start -> ANI_41
        bindExtendedSpell(33u, 0u, 42u, 16); // Gooey Blob norm -> ANI_42
        bindExtendedSpell(33u, 2u, reconstruction::selectEffectAnimation(0u, 33u, noClasses, UINT32_MAX, noClasses), 16); // Gooey Blob die -> ANI_43
        bindExtendedSpell(34u, 1u, reconstruction::selectEffectAnimation(35u, 34u, noClasses, UINT32_MAX, noClasses), 16); // Meteor falling -> ANI_55
        bindExtendedSpell(34u, 0u, reconstruction::selectEffectAnimation(36u, 34u, noClasses, UINT32_MAX, noClasses), 16); // Meteor exploding -> ANI_56
        bindExtendedSpell(34u, 2u, reconstruction::selectEffectAnimation(37u, 34u, noClasses, UINT32_MAX, noClasses), 16); // Meteor terrain hit -> ANI_57
        bindExtendedSpell(35u, 0u, reconstruction::selectEffectAnimation(0u, 35u, noClasses, UINT32_MAX, noClasses), 16); // Tangle Vine -> ANI_63
        bindExtendedSpell(38u, 0u, reconstruction::selectEffectAnimation(0u, 38u, noClasses, UINT32_MAX, noClasses), 16); // Bury -> ANI_51
        bindExtendedSpell(43u, 0u, reconstruction::selectEffectAnimation(0u, 43u, noClasses, UINT32_MAX, noClasses), 16); // Disenchant -> ANI_48
        bindExtendedSpell(44u, 0u, reconstruction::selectEffectAnimation(0u, 44u, noClasses, UINT32_MAX, noClasses), 16); // Earthbind -> ANI_71
        bindExtendedSpell(50u, 0u, reconstruction::selectEffectAnimation(0u, 50u, noClasses, UINT32_MAX, noClasses), 16); // Lure -> ANI_30
        bindExtendedSpell(54u, 0u, reconstruction::selectEffectAnimation(0u, 54u, noClasses, UINT32_MAX, noClasses), 16); // Subversion -> ANI_75
        bindExtendedSpell(58u, 0u, reconstruction::selectEffectAnimation(0u, 58u, noClasses, UINT32_MAX, noClasses), 16); // Fire -> ANI_59
        bindExtendedSpell(68u, 0u, reconstruction::selectEffectAnimation(0u, 68u, noClasses, UINT32_MAX, noClasses), 16); // Sloth -> ANI_87
        bindExtendedSpell(74u, 0u, reconstruction::selectEffectAnimation(0u, 74u, noClasses, UINT32_MAX, noClasses), 16); // Iron Skin -> ANI_34
        bindExtendedSpell(77u, 0u, reconstruction::selectEffectAnimation(0u, 77u, noClasses, UINT32_MAX, noClasses), 16); // Magic Mist -> ANI_28
        bindExtendedSpell(79u, 0u, reconstruction::selectEffectAnimation(0u, 79u, noClasses, UINT32_MAX, noClasses), 16); // Lucifer's Farewell -> ANI_70
        bindExtendedSpell(82u, 0u, reconstruction::selectEffectAnimation(0u, 82u, noClasses, UINT32_MAX, noClasses), 16); // Haste -> ANI_69
        // Totems (ANI_24/25/26 in EFFECTS6 seq 178..180), Tornado (ANI_9/10),
        // Lightning / Chain / Storm (ANI_60/66 in EFFECTS7), Judgement (ANI_72 in EFFECTS9)
        bindExtendedSpell(69u, 0u, 24u, 16); // Totem of Life -> ANI_24 (Law)
        bindExtendedSpell(70u, 0u, 25u, 16); // Guardian -> ANI_25 (Neutral)
        bindExtendedSpell(91u, 0u, 26u, 16); // Totem of Fear -> ANI_26 (Chaos)
        bindExtendedSpell(92u, 0u, 24u, 16); // Lorelei -> ANI_24 (Law)
        bindExtendedSpell(75u, 1u, 9u, 16);  // Tornado spinup -> ANI_9
        bindExtendedSpell(75u, 0u, 10u, 16); // Tornado loop -> ANI_10
        bindExtendedSpell(72u, 0u, 60u, 16); // Lightning -> ANI_60
        bindExtendedSpell(87u, 0u, 66u, 16); // Chain Lightning -> ANI_66
        bindExtendedSpell(88u, 0u, 66u, 16); // Storm Lightning -> ANI_66
        bindExtendedSpell(81u, 0u, 72u, 16); // Judgement -> ANI_72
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

        // Bind authentic Chaos.exe Effect Type 0x11 (Place of Power charging mist):
        // 0x494ab0 case 0x11 -> effectani.cfg ordinal 62 ([ANI_62]: EFFECTS5 seq 6,
        // SpritePrinter = TRANSPARENT / kind 2).
        powerPointChargeVisual_.reset();
        constexpr std::size_t kPowerPointEffectAniOrdinal = 62u;
        if (kPowerPointEffectAniOrdinal < effectAniRecipes_.size()) {
          const auto &recEntry = effectAniRecipes_[kPowerPointEffectAniOrdinal];
          if (recEntry.registeredInSession && !recEntry.records.empty()) {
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
            if (!visual.sustain.empty())
              powerPointChargeVisual_ = std::move(visual);
          }
        }
      } catch (const std::exception &) {
        // Optional enhancement; procedural projectile trails remain as fallback.
      }
      // Load authentic realm terrain.ani sequence 16 for Place-of-Power stone animation
      // (stamped continuously by Chaos.exe 0x4ecc80 -> 0x4f2f20).
      powerPointTerrainAnim_ = {};
      if (manifest_.terrainAnimation && !manifest_.terrainAnimation->empty()) {
        try {
          auto aniFile = store->open(*manifest_.terrainAnimation);
          if (auto *file = std::get_if<std::unique_ptr<assets::AssetFile>>(&aniFile);
              file && *file) {
            auto decoded = assets::loadAnimation(**file);
            if (const auto *anim = std::get_if<assets::Animation>(&decoded);
                anim && 17u < anim->starts.size()) {
              const std::uint32_t s0 = anim->starts[16u];
              const std::uint32_t s1 = anim->starts[17u];
              for (std::uint32_t r = s0; r < s1 && r < anim->records.size(); ++r) {
                const auto &rec = anim->records[r];
                if (rec.opcode == 1u && rec.argument >= 0) {
                  powerPointTerrainAnim_.ticksPerFrame =
                      std::max(1u, static_cast<unsigned>(rec.argument) + 1u);
                } else if (rec.opcode == 0u && rec.argument >= 0 && rec.argument <= 65535) {
                  powerPointTerrainAnim_.frames.push_back(
                      static_cast<std::uint16_t>(rec.argument));
                }
              }
            }
          }
        } catch (const std::exception &) {
        }
      }
      if (powerPointTerrainAnim_.frames.empty()) {
        // Celtic terrain.ani seq 16 fallback: 6x 285, then 286..291.
        powerPointTerrainAnim_.frames = {
            285u, 285u, 285u, 285u, 285u, 285u, 286u, 287u, 288u, 289u, 290u, 291u};
        powerPointTerrainAnim_.ticksPerFrame = 1u;
      }

      // Load authentic CREATURE_27 Hermes sprite & animation (Creatures/Hermes.spr +
      // Creatures/Hermes.ani) so Hermes animates in-world during scripted dialogues.
      hermesAnimData_.reset();
      try {
        auto sprCheck = store->open("Creatures/Hermes.spr");
        auto aniFile = store->open("Creatures/Hermes.ani");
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

      // Register authentic battlefield sprite sets:
      //  - Sprites/LordKing.spr + Sprites/LordKing.ani (Lord/King veterancy badges)
      //  - Sprites/flys.spr (buzzing flies over dead physical corpses)
      //  - Sprites/selcur.spr (animated 3D ground order / target cursor ring)
      //  - Creatures/BodyParts/*.spr (all 26 species + Offal/OffalSml/Blob explosion gibs)
      auto registerOptionalSprite = [&](const assets::ResourceId &id, const std::string &sprPath,
                                        const std::optional<std::string> &aniPath = std::nullopt) -> bool {
        auto sprCheck = store->open(sprPath);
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
          auto aniFile = store->open("Sprites/LordKing.ani");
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
          auto opened = store->open(entry.file);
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
  addSpellAtlas(58u, reconstruction::selectEffectAnimation(0u, 58u, noClasses, UINT32_MAX, noClasses));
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

void EncounterScene::seedPrintFxTracker(const command_session::Continuation &state) {
  trackedActors_.clear();
  activePrintFx_.clear();
  lastPrintFxTick_ = state.native.tick;
  lastObservedWizardCasts_ = state.native.wizards ? state.native.wizards->casts : 0u;
  totalPe32ParticlesSpawned_ = 0u;
  pe32ParticleRng_ = state.seed ? (state.seed ^ 0x9e3779b9u) : 0x13572468u;
  const auto dims = state.world.dimensions;
  if (dims.x > 0 && dims.y > 0 && dims.z > 0) {
    pe32Particles_.emplace(
        dims.x << render::kPe32SubTileShiftXY,
        dims.y << render::kPe32SubTileShiftXY,
        dims.z << render::kPe32SubTileShiftZ,
        pe32VfxConfig_, pe32ParticleRng_);
    pe32LightFow_.emplace(dims.x, dims.y, dims.z, pe32LightConfig_);
    pe32MagicMist_.emplace(dims.x, dims.y);
  } else {
    pe32Particles_.reset();
    pe32LightFow_.reset();
    pe32MagicMist_.reset();
  }
  pe32AnimatedTiles_.clear();
  pe32PowerPointTimers_.resetAll();
  pe32ManaSpriteSpawner_.reset(state.native.tick);
  powerSiteEffects_.clear();
  if (encounterProfile_) {
    const auto sites = encounter::realmPowerSites(state, *encounterProfile_);
    powerSiteEffects_.resize(sites.size());
    for (std::size_t i = 0; i < sites.size(); ++i) {
      const auto &site = sites[i];
      const bool occupied =
          !site.contested && (site.player >= 0 || site.enemy >= 0 || site.controllingOwner >= 0);
      if (occupied && powerPointChargeVisual_) {
        powerSiteEffects_[i].phase = powerPointChargeVisual_->windup.empty()
                                         ? PowerSiteEffectState::Phase::sustain
                                         : PowerSiteEffectState::Phase::windup;
        powerSiteEffects_[i].index = 0u;
      }
    }
  }
  pe32LightVisibility_.clear();
  ++lightVisibilityRevision_;
  lastPe32LightTick_ = state.native.tick;
  pe32LightSeeded_ = false;
  lastPlayerLightCell_.reset();
  wizardDeathEffects_.clear();
  wizardDeathFireworks_.clear();
  nextWizardDeathSlot_ = 1u;
  deathFinaleTicks_ = 0u;
  transientEffects_.clear();
  nextTransientEffectSlot_ = 1u;
  trackedExtendedEffects_.clear();
  trackedCreatureProjectiles_.clear();
  totalSummonBurstVisualsSpawned_ = 0u;
  totalCreateSpellVisualsSpawned_ = 0u;
  totalExplosionVisualsSpawned_ = 0u;
  totalSmokeTrailVisualsSpawned_ = 0u;
  totalBuryBurstVisualsSpawned_ = 0u;
  for (unsigned i = 0; i < state.world.creatures.size(); ++i) {
    const auto &a = state.world.creatures[i].ai;
    trackedActors_[i] = TrackedActorVisual{
        a.active && a.health > 0, a.health, a.owner,
        game::Point{a.position.x, a.position.y, a.position.z}};
  }
  if (state.native.wizards) {
    for (unsigned i = 0; i < state.native.wizards->effects.size(); ++i) {
      const auto &ef = state.native.wizards->effects[i];
      if (!ef.active || !ef.extended)
        continue;
      const auto &ex = *ef.extended;
      const game::Point fine =
          ((ex.kind == command_session::NativeExtendedEffectKind::areaProjectile ||
            ex.kind == command_session::NativeExtendedEffectKind::summonThrow ||
            ex.kind == command_session::NativeExtendedEffectKind::castDelivery) &&
           ef.placement.active)
              ? game::Point{int(ef.placement.units[0]), int(ef.placement.units[1]), int(ef.placement.units[2])}
              : game::Point{ex.aim.x * 32 + 16, ex.aim.y * 32 + 16, ex.aim.z * 16 + 16};
      const game::Point cell{ex.aim.x, ex.aim.y, ex.aim.z};
      trackedExtendedEffects_[{i, ef.generation}] =
          TrackedExtendedEffectVisual{ef.spell, ex.kind, fine, cell, ex.appliedCount, ex.resolved, false};
    }
  }
  for (unsigned pi = 0; pi < state.native.projectiles.size(); ++pi) {
    const auto &pr = state.native.projectiles[pi];
    if (!pr.active || !pr.placement.active)
      continue;
    const game::Point fine{int(pr.placement.units[0]), int(pr.placement.units[1]), int(pr.placement.units[2])};
    const game::Point cell{int(pr.placement.position[0]), int(pr.placement.position[1]), int(pr.placement.position[2])};
    trackedCreatureProjectiles_[{pi, pr.generation}] =
        TrackedCreatureProjectileVisual{pr.spell, fine, cell};
  }
}

void EncounterScene::spawnWizardDeathExplosion(
    const command_session::model::AutonomousCreature &wizard,
    const command_session::model::Extent &dims) {
  // Exact PE32 0x0049d640 -> 0x004896b0 -> Effect 22 (WIZARD_DIE):
  //   fineX = wizard.fineX + aimXY (+16), fineY = wizard.fineY + aimXY (+16),
  //   fineZ = wizard.fineZ + wizard.height * 16 (+32) plus +16 vertical anchor
  //   compensation (matching session.cpp:1621 creature -16px baseline) so
  //   Effects9.ani's +40px sprite offset centers squarely on the dying wizard.
  const int maxFx = std::max(0, dims.x * 32 - 1);
  const int maxFy = std::max(0, dims.y * 32 - 1);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  const int fx = std::clamp(wizard.finePosition.x + 16, 0, maxFx);
  const int fy = std::clamp(wizard.finePosition.y + 16, 0, maxFy);
  const int heightOffset = int(std::max(1u, wizard.height)) * 16;
  const int fz = std::clamp(wizard.finePosition.z + heightOffset + 16, 0, maxFz);

  ActiveWizardDeathEffect eff;
  eff.slotId = nextWizardDeathSlot_++;
  eff.generation = 1u;
  eff.fine = {fx, fy, fz};
  eff.cell = {
      std::clamp(wizard.ai.position.x, 0, std::max(0, dims.x - 1)),
      std::clamp(wizard.ai.position.y, 0, std::max(0, dims.y - 1)),
      std::clamp(wizard.ai.position.z, 0, std::max(0, dims.z - 1))};
  eff.ageTicks = 0u;
  if (!wizardDieRecords_.empty()) {
    eff.controller.emplace(wizardDieRecords_);
    eff.controller->start(false);
    const auto ev = eff.controller->tick();
    if (ev == 2)
      spawnWizardDeathFirework(eff, dims);
  }
  wizardDeathEffects_.push_back(std::move(eff));

  // Initial golden/magic burst of PE32 spark particles around the dying wizard.
  if (pe32Particles_) {
    auto nextRand = [&]() -> std::uint32_t {
      pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
      return (pe32ParticleRng_ >> 16) & 0x7fffu;
    };
    auto randSigned = [&](int span) -> int {
      return span > 0 ? int(nextRand() % static_cast<std::uint32_t>(span * 2 + 1)) - span : 0;
    };
    const render::Pe32SubTilePos origin{
        fx, fy, std::clamp(wizard.finePosition.z + 16, 8, maxFz)};
    for (int k = 0; k < 22; ++k) {
      const int vx = randSigned(6);
      const int vy = randSigned(6);
      const int vz = 2 + int(nextRand() % 6u);
      const std::uint32_t colorTag = static_cast<std::uint32_t>(k % 3);
      if (pe32Particles_->spawnSpellCastParticle(origin, vx, vy, vz, 64, colorTag))
        ++totalPe32ParticlesSpawned_;
    }
  }
}

void EncounterScene::spawnWizardDeathFirework(
    const ActiveWizardDeathEffect &parent,
    const command_session::model::Extent &dims) {
  // Exact PE32 0x00493c30 -> Effect 71 (FIREWORKS): dx,dy in [-6..+5] tiles, dz = +5 tiles,
  // speed = 20 sub-units/tick, color = rand() % 3 (0=blue seq 7, 1=green seq 8, 2=red seq 6).
  auto nextRand = [&]() -> std::uint32_t {
    pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
    return (pe32ParticleRng_ >> 16) & 0x7fffu;
  };
  const int dxTiles = int(nextRand() % 12u) - 6;
  const int dyTiles = int(nextRand() % 12u) - 6;
  const int targetTileX = std::clamp(parent.cell.x + dxTiles, 0, std::max(0, dims.x - 1));
  const int targetTileY = std::clamp(parent.cell.y + dyTiles, 0, std::max(0, dims.y - 1));
  const int targetTileZ = std::min(std::max(0, dims.z - 1), parent.cell.z + 5);
  const std::uint8_t colorIdx = static_cast<std::uint8_t>(nextRand() % 3u);
  const int launchZ = std::clamp(parent.cell.z * 16 + 20, 0, std::max(0, dims.z * 16 - 1));

  ActiveWizardFirework fw;
  fw.slotId = nextWizardDeathSlot_++;
  fw.generation = 1u;
  fw.colorIndex = colorIdx;
  fw.fine = {parent.fine.x, parent.fine.y, launchZ};
  fw.prevFine = fw.fine;
  fw.targetFine = {targetTileX * 32 + 16, targetTileY * 32 + 16, targetTileZ * 16 + 8};
  fw.ageTicks = 0u;
  if (!fireworkRecords_[colorIdx].empty()) {
    fw.controller.emplace(fireworkRecords_[colorIdx]);
    fw.controller->start(false);
    fw.controller->tick();
  }
  wizardDeathFireworks_.push_back(std::move(fw));
}

void EncounterScene::advanceWizardDeathEffects(
    const command_session::model::Extent &dims, std::uint32_t dt) {
  if (dt == 0u || (wizardDeathEffects_.empty() && wizardDeathFireworks_.empty()))
    return;
  auto nextRand = [&]() -> std::uint32_t {
    pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
    return (pe32ParticleRng_ >> 16) & 0x7fffu;
  };
  auto randSigned = [&](int span) -> int {
    return span > 0 ? int(nextRand() % static_cast<std::uint32_t>(span * 2 + 1)) - span : 0;
  };

  for (std::uint32_t step = 0u; step < dt; ++step) {
    // 1. Advance active WIZARD_DIE (Effect 22) animations and spawn FIREWORKS on op=5 arg=2 events.
    for (auto it = wizardDeathEffects_.begin(); it != wizardDeathEffects_.end();) {
      ++it->ageTicks;
      bool finished = false;
      if (it->controller) {
        const std::int32_t ev = it->controller->tick();
        if (ev == 2) {
          spawnWizardDeathFirework(*it, dims);
        } else if (ev == 1 || !it->controller->state().forward.active) {
          finished = true;
        }
      } else {
        // Fallback when effectani.cfg assets are unavailable in synthetic fixtures.
        if (it->ageTicks == 6u || it->ageTicks == 10u || it->ageTicks == 14u ||
            it->ageTicks == 19u || it->ageTicks == 24u) {
          spawnWizardDeathFirework(*it, dims);
        }
        if (it->ageTicks >= 38u)
          finished = true;
      }
      if (finished)
        it = wizardDeathEffects_.erase(it);
      else
        ++it;
    }

    // 2. Advance active FIREWORKS (Effect 71) orbs at speed 20 sub-units/tick with RGB spark trails.
    const int maxFx = std::max(0, dims.x * 32 - 1);
    const int maxFy = std::max(0, dims.y * 32 - 1);
    const int maxFz = std::max(0, dims.z * 16 - 1);
    for (auto it = wizardDeathFireworks_.begin(); it != wizardDeathFireworks_.end();) {
      ++it->ageTicks;
      it->prevFine = it->fine;
      const double dx = double(it->targetFine.x - it->fine.x);
      const double dy = double(it->targetFine.y - it->fine.y);
      const double dz = double(it->targetFine.z - it->fine.z);
      const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
      constexpr double kFireworkSpeed = 20.0; // PE32 0x00493d89: push $0x14
      const bool arrived = dist <= kFireworkSpeed || it->ageTicks >= 36u;
      if (arrived) {
        it->fine = it->targetFine;
      } else {
        const double inv = kFireworkSpeed / dist;
        it->fine.x = std::clamp(int(std::lround(it->fine.x + dx * inv)), 0, maxFx);
        it->fine.y = std::clamp(int(std::lround(it->fine.y + dy * inv)), 0, maxFy);
        it->fine.z = std::clamp(int(std::lround(it->fine.z + dz * inv)), 0, maxFz);
      }

      if (pe32Particles_) {
        const int trailCount = arrived ? 6 : std::max(1, std::min(pe32VfxConfig_.particlesPerFrame, 4));
        const render::Pe32SubTilePos origin{it->fine.x, it->fine.y, std::max(4, it->fine.z)};
        // Map PE32 firework color (0=blue, 1=green, 2=red) onto spell-cast spark palette tags.
        const std::uint32_t tag = it->colorIndex == 0u ? 0u : (it->colorIndex == 1u ? 1u : 2u);
        for (int k = 0; k < trailCount; ++k) {
          const int vx = arrived ? randSigned(4) : randSigned(2);
          const int vy = arrived ? randSigned(4) : randSigned(2);
          const int vz = arrived ? (1 + int(nextRand() % 4u)) : randSigned(2);
          if (pe32Particles_->spawnSpellCastParticle(origin, vx, vy, vz, 64, tag))
            ++totalPe32ParticlesSpawned_;
        }
      }

      if (arrived) {
        it = wizardDeathFireworks_.erase(it);
      } else {
        if (it->controller) {
          const std::int32_t ev = it->controller->tick();
          if (ev == 1 || !it->controller->state().forward.active) {
            it->controller->rewind();
            it->controller->tick();
          }
        }
        ++it;
      }
    }
  }
}

void EncounterScene::populateWizardDeathBindings(
    NativeSceneSourceBindings &activeBindings) const {
  activeBindings.wizardDeathVisuals.clear();
  if (wizardDeathEffects_.empty() && wizardDeathFireworks_.empty())
    return;
  const auto &c = committed();
  const unsigned baseSlot =
      (c.native.wizards ? unsigned(c.native.wizards->effects.size()) : 0u) +
      unsigned(c.native.projectiles.size()) + 1024u;
  if (!wizardDieResource_.name.empty()) {
    for (const auto &eff : wizardDeathEffects_) {
      if (!eff.controller || !eff.controller->state().forward.displayedRecord.has_value())
        continue;
      NativeSceneSourceBindings::WizardDeathSpriteVisual vis;
      vis.slotId = eff.slotId;
      vis.generation = eff.generation;
      vis.effectType = 22u;
      vis.fine = eff.fine;
      vis.resource = wizardDieResource_;
      vis.sequence = wizardDieSequence_;
      vis.continuation = eff.controller->state();
      activeBindings.wizardDeathVisuals.push_back(std::move(vis));
    }
  }
  if (!fireworkResource_.name.empty()) {
    for (const auto &fw : wizardDeathFireworks_) {
      if (!fw.controller || !fw.controller->state().forward.displayedRecord.has_value())
        continue;
      NativeSceneSourceBindings::WizardDeathSpriteVisual vis;
      vis.slotId = fw.slotId;
      vis.generation = fw.generation;
      vis.effectType = 71u;
      vis.fine = fw.fine;
      vis.resource = fireworkResource_;
      vis.sequence = fireworkSequences_[fw.colorIndex % 3u];
      vis.continuation = fw.controller->state();
      const SceneIdentity fwId{game::Family::missileEffect, baseSlot + fw.slotId, fw.generation};
      activeBindings.previousFinePositions[fwId] = {fw.prevFine.x, fw.prevFine.y, fw.prevFine.z};
      activeBindings.wizardDeathVisuals.push_back(std::move(vis));
    }
  }
}

void EncounterScene::spawnSummonBurstEffect(
    const command_session::model::AutonomousCreature &creature,
    const command_session::Continuation &state) {
  // Exact PE32 Effect 41 (SUMMON_CREATURE): selectEffectAnimation picks ANI_14..19
  // (EFFECTS1 seq 0..5, TRANSPARENT) by alignment (Law/Neutral/Chaos) and 1x1 vs 2x2 footprint.
  static constexpr std::array<std::uint32_t, 28> kDefaultSpeciesAlignment{{
      1u, // 0: Wizard (Neutral)
      0u, 0u, 0u, 0u, 0u, 0u, 0u, // 1..7: Law (Brownie..Unicorn)
      2u, 2u, 2u, 2u, 2u, 2u, 2u, // 8..14: Chaos (Hellhound..Zombie)
      1u, 1u, 1u, 1u, 1u,         // 15..19: Neutral (Bat..Faun)
      0u,                         // 20: Champion of Law
      1u, 1u,                     // 21..22: Troll, Spying Eye
      2u,                         // 23: Champion of Chaos
      1u, 1u, 1u, 1u              // 24..27: Rival wizards / Hermes
  }};
  std::vector<std::uint32_t> kindClasses(28u, 1u);
  for (std::size_t s = 0; s < 28u; ++s)
    kindClasses[s] = kDefaultSpeciesAlignment[s];
  if (state.native.wizards) {
    const auto &meta = state.native.wizards->spellMeta;
    for (std::size_t s = 1; s < std::min<std::size_t>(meta.size(), 28u); ++s) {
      if (meta[s].alignment <= 2u)
        kindClasses[s] = meta[s].alignment;
    }
  }
  std::uint32_t aniOrdinal = 16u; // Default Neutral 1x1 swirl
  if (creature.ai.type < 27u) {
    const std::uint32_t selected = reconstruction::selectEffectAnimation(
        41u, creature.ai.type, kindClasses, UINT32_MAX, {});
    if (selected != reconstruction::NoEffectAnimation)
      aniOrdinal = selected;
  } else {
    aniOrdinal = (creature.width >= 2u) ? 19u : 16u;
  }
  const auto &dims = state.world.dimensions;
  const int maxFx = std::max(0, dims.x * 32 - 1);
  const int maxFy = std::max(0, dims.y * 32 - 1);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  const int fx = std::clamp(creature.finePosition.x + 16, 0, maxFx);
  const int fy = std::clamp(creature.finePosition.y + 16, 0, maxFy);
  const int fz = std::clamp(creature.finePosition.z + 16, 0, maxFz);

  ActiveTransientEffect eff;
  eff.slotId = nextTransientEffectSlot_++;
  eff.generation = 1u;
  eff.effectType = 41u; // SUMMON_CREATURE
  eff.aniOrdinal = aniOrdinal;
  eff.fine = {fx, fy, fz};
  eff.cell = {
      std::clamp(creature.ai.position.x, 0, std::max(0, dims.x - 1)),
      std::clamp(creature.ai.position.y, 0, std::max(0, dims.y - 1)),
      std::clamp(creature.ai.position.z, 0, std::max(0, dims.z - 1))};
  eff.ageTicks = 0u;
  eff.maxTicks = 28u;
  eff.emitLight = true;
  const std::uint32_t align =
      creature.ai.type < kindClasses.size() ? kindClasses[creature.ai.type] : 1u;
  eff.lightColor = align == 0u   ? render::Rgb8{120, 210, 255}
                   : align == 2u ? render::Rgb8{255, 118, 128}
                                 : render::Rgb8{152, 245, 190};
  if (aniOrdinal < effectAniRecipes_.size() && !effectAniRecipes_[aniOrdinal].records.empty()) {
    eff.controller.emplace(effectAniRecipes_[aniOrdinal].records);
    eff.controller->start(false);
    (void)eff.controller->tick();
  }
  transientEffects_.push_back(std::move(eff));
  ++totalSummonBurstVisualsSpawned_;

  // Authentic Chaos.exe 0x00494ab0 case 8 (CREATESPELL): paired creation swirl
  // spawned alongside every SUMMON_CREATURE (41) at the same world location.
  ActiveTransientEffect createEff;
  createEff.slotId = nextTransientEffectSlot_++;
  createEff.generation = 1u;
  createEff.effectType = 8u; // CREATESPELL
  createEff.aniOrdinal = aniOrdinal;
  createEff.fine = {fx, fy, fz};
  createEff.cell = {
      std::clamp(creature.ai.position.x, 0, std::max(0, dims.x - 1)),
      std::clamp(creature.ai.position.y, 0, std::max(0, dims.y - 1)),
      std::clamp(creature.ai.position.z, 0, std::max(0, dims.z - 1))};
  createEff.ageTicks = 0u;
  createEff.maxTicks = 18u;
  createEff.emitLight = false;
  if (aniOrdinal < effectAniRecipes_.size() && !effectAniRecipes_[aniOrdinal].records.empty()) {
    createEff.controller.emplace(effectAniRecipes_[aniOrdinal].records);
    createEff.controller->start(false);
    (void)createEff.controller->tick();
  }
  transientEffects_.push_back(std::move(createEff));
  ++totalCreateSpellVisualsSpawned_;
}

void EncounterScene::spawnSmokeTrailEffect(
    game::Point fine, game::Point cell,
    const command_session::model::Extent &dims,
    unsigned spellId) {
  // Exact Chaos.exe 0x00494ab0 case 0x13 (SMOKETRAIL) effectani.cfg ordinals:
  //   0x44 (68 Sloth) -> ANI_89, 0x5d/0x62 (93/98 Arrow) -> ANI_40,
  //   0x5e (94 Stone) -> ANI_76, 0x60 (96 Quill) -> ANI_77,
  //   default (71 Fireball / 62 / 89) -> ANI_29.
  std::uint32_t aniOrdinal = 29u;
  switch (spellId) {
  case 68u: aniOrdinal = 89u; break;
  case 93u:
  case 98u: aniOrdinal = 40u; break;
  case 94u: aniOrdinal = 76u; break;
  case 96u: aniOrdinal = 77u; break;
  default:  aniOrdinal = 29u; break;
  }
  if (aniOrdinal >= effectAniRecipes_.size() || effectAniRecipes_[aniOrdinal].records.empty()) {
    if (29u < effectAniRecipes_.size() && !effectAniRecipes_[29u].records.empty())
      aniOrdinal = 29u;
  }
  const int maxFx = std::max(0, dims.x * 32 - 1);
  const int maxFy = std::max(0, dims.y * 32 - 1);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  ActiveTransientEffect eff;
  eff.slotId = nextTransientEffectSlot_++;
  eff.generation = 1u;
  eff.effectType = 19u; // SMOKETRAIL
  eff.aniOrdinal = aniOrdinal;
  eff.fine = {
      std::clamp(fine.x, 0, maxFx),
      std::clamp(fine.y, 0, maxFy),
      std::clamp(fine.z, 0, maxFz)};
  eff.cell = {
      std::clamp(cell.x, 0, std::max(0, dims.x - 1)),
      std::clamp(cell.y, 0, std::max(0, dims.y - 1)),
      std::clamp(cell.z, 0, std::max(0, dims.z - 1))};
  eff.ageTicks = 0u;
  eff.maxTicks = 10u;
  eff.emitLight = false;
  if (aniOrdinal < effectAniRecipes_.size() && !effectAniRecipes_[aniOrdinal].records.empty()) {
    eff.controller.emplace(effectAniRecipes_[aniOrdinal].records);
    eff.controller->start(false);
    (void)eff.controller->tick();
  }
  transientEffects_.push_back(std::move(eff));
  ++totalSmokeTrailVisualsSpawned_;
}

void EncounterScene::spawnExplosionEffect(
    game::Point fine, game::Point cell,
    const command_session::model::Extent &dims,
    bool largeExplosion) {
  // Exact PE32 Effect 13 (EXPLODE -> ANI_6, EFFECTS3 seq 0) and
  // Effect 45 (LARGE_EXPLOSION -> ANI_56, EFFECTS3 seq 7).
  std::uint32_t aniOrdinal = largeExplosion ? 56u : 6u;
  if (aniOrdinal >= effectAniRecipes_.size() || effectAniRecipes_[aniOrdinal].records.empty()) {
    if (6u < effectAniRecipes_.size() && !effectAniRecipes_[6u].records.empty())
      aniOrdinal = 6u;
  }
  const int maxFx = std::max(0, dims.x * 32 - 1);
  const int maxFy = std::max(0, dims.y * 32 - 1);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  const int fx = std::clamp(fine.x, 0, maxFx);
  const int fy = std::clamp(fine.y, 0, maxFy);
  const int fz = std::clamp(fine.z, 0, maxFz);

  ActiveTransientEffect eff;
  eff.slotId = nextTransientEffectSlot_++;
  eff.generation = 1u;
  eff.effectType = largeExplosion ? 45u : 13u;
  eff.aniOrdinal = aniOrdinal;
  eff.fine = {fx, fy, fz};
  eff.cell = {
      std::clamp(cell.x, 0, std::max(0, dims.x - 1)),
      std::clamp(cell.y, 0, std::max(0, dims.y - 1)),
      std::clamp(cell.z, 0, std::max(0, dims.z - 1))};
  eff.ageTicks = 0u;
  eff.maxTicks = largeExplosion ? 26u : 20u;
  eff.emitLight = true;
  eff.lightColor = largeExplosion ? render::Rgb8{255, 190, 92} : render::Rgb8{255, 152, 64};
  if (aniOrdinal < effectAniRecipes_.size() && !effectAniRecipes_[aniOrdinal].records.empty()) {
    eff.controller.emplace(effectAniRecipes_[aniOrdinal].records);
    eff.controller->start(false);
    (void)eff.controller->tick();
  }
  transientEffects_.push_back(std::move(eff));
  ++totalExplosionVisualsSpawned_;

  // Fiery ember burst particles complementing the authentic explosion sprite.
  if (pe32Particles_) {
    auto nextRand = [&]() -> std::uint32_t {
      pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
      return (pe32ParticleRng_ >> 16) & 0x7fffu;
    };
    auto randSigned = [&](int span) -> int {
      return span > 0 ? int(nextRand() % static_cast<std::uint32_t>(span * 2 + 1)) - span : 0;
    };
    const int count = largeExplosion ? 12 : 7;
    const render::Pe32SubTilePos origin{fx, fy, std::max(4, fz)};
    for (int k = 0; k < count; ++k) {
      const int vx = randSigned(largeExplosion ? 5 : 4);
      const int vy = randSigned(largeExplosion ? 5 : 4);
      const int vz = 2 + int(nextRand() % 5u);
      if (pe32Particles_->spawnSpellCastParticle(origin, vx, vy, vz, 52, 2u))
        ++totalPe32ParticlesSpawned_;
    }
  }
}

void EncounterScene::spawnBurySparkleCurtain(
    game::Point aimCell, unsigned radius,
    const command_session::model::Extent &dims) {
  // Exact PE32 Bury (SPELL_38, 0x0048d486 -> 0x004a02e0 -> Effect 0x2c -> 0x2d):
  // Spawns staggered 3D flood-fill volume of [ANI_51] (EFFECTS5 seq 8, SpritePrinter=TRANSPARENT)
  // blue/violet falling sparkles across the buried area, delayed outward by distance/2 ticks.
  constexpr std::uint32_t kBuryAniOrdinal = 51u;
  if (kBuryAniOrdinal >= effectAniRecipes_.size() ||
      effectAniRecipes_[kBuryAniOrdinal].records.empty() ||
      dims.x <= 0 || dims.y <= 0 || dims.z <= 0) {
    return;
  }
  const int r = std::clamp(int(radius), 2, 4);
  const int maxFx = std::max(0, dims.x * 32 - 1);
  const int maxFy = std::max(0, dims.y * 32 - 1);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  const int maxDz = std::min(4, std::max(1, dims.z - 1 - std::max(0, aimCell.z)));
  std::size_t spawned = 0u;
  for (int dy = -r; dy <= r; ++dy) {
    for (int dx = -r; dx <= r; ++dx) {
      const int distSq = dx * dx + dy * dy;
      if (distSq > r * r + 2)
        continue;
      const int cx = std::clamp(aimCell.x + dx, 0, dims.x - 1);
      const int cy = std::clamp(aimCell.y + dy, 0, dims.y - 1);
      const int dist = int(std::lround(std::sqrt(double(distSq))));
      // Dense core + checkerboard outer columns keeps the curtain lush and within draw budgets.
      if (dist >= 3 && (((dx + dy) & 1) != 0))
        continue;
      for (int dz = 0; dz <= maxDz; ++dz) {
        if (dz > 0 && dist >= 2 && (((dx + dy + dz) & 1) != 0))
          continue;
        const int cz = std::clamp(aimCell.z + dz, 0, dims.z - 1);
        const int jitterX = ((dx * 11 + dy * 7 + dz * 13) % 9) - 4;
        const int jitterY = ((dx * 5 - dy * 9 + dz * 7) % 9) - 4;
        ActiveTransientEffect eff;
        eff.slotId = nextTransientEffectSlot_++;
        eff.generation = 1u;
        eff.effectType = 45u; // PE32 Effect 0x2d (LARGE_EXPLOSION) after 0x2c delay
        eff.aniOrdinal = kBuryAniOrdinal;
        eff.fine = {
            std::clamp(cx * 32 + 16 + jitterX, 0, maxFx),
            std::clamp(cy * 32 + 16 + jitterY, 0, maxFy),
            std::clamp(cz * 16 + 12, 0, maxFz)};
        eff.cell = {cx, cy, cz};
        eff.ageTicks = 0u;
        eff.maxTicks = 32u;
        eff.delayTicks = static_cast<std::uint32_t>(dist / 2 + (dz > 0 ? 1 : 0));
        eff.emitLight = (dx == 0 && dy == 0 && dz == 0);
        eff.lightColor = render::Rgb8{124, 154, 255};
        eff.controller.emplace(effectAniRecipes_[kBuryAniOrdinal].records);
        if (eff.delayTicks == 0u) {
          eff.controller->start(false);
          (void)eff.controller->tick();
        }
        transientEffects_.push_back(std::move(eff));
        ++spawned;
        if (spawned >= 110u)
          break;
      }
      if (spawned >= 110u)
        break;
    }
    if (spawned >= 110u)
      break;
  }
  if (spawned > 0u)
    ++totalBuryBurstVisualsSpawned_;
}

void EncounterScene::advanceTransientEffects(std::uint32_t dt) {
  if (dt == 0u || transientEffects_.empty())
    return;
  for (std::uint32_t step = 0u; step < dt; ++step) {
    for (auto it = transientEffects_.begin(); it != transientEffects_.end();) {
      if (it->delayTicks > 0u) {
        --it->delayTicks;
        if (it->delayTicks == 0u && it->controller) {
          it->controller->start(false);
          (void)it->controller->tick();
        }
        ++it;
        continue;
      }
      ++it->ageTicks;
      bool finished = (it->ageTicks >= it->maxTicks);
      if (it->controller) {
        const std::int32_t ev = it->controller->tick();
        if (ev == 1 || !it->controller->state().forward.active)
          finished = true;
      }
      if (finished)
        it = transientEffects_.erase(it);
      else
        ++it;
    }
  }
}

void EncounterScene::populateTransientEffectBindings(
    NativeSceneSourceBindings &activeBindings,
    const command_session::Continuation &state) const {
  activeBindings.transientEffectVisuals.clear();
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const bool hasVis =
      inWorldFogOfWar_ &&
      currentVisibility_.size() == std::size_t(dims.x) * std::size_t(dims.y);
  auto cellExplored = [&](int cx, int cy) -> bool {
    if (!hasVis)
      return true;
    if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
      return false;
    return currentVisibility_[std::size_t(cy) * std::size_t(dims.x) + std::size_t(cx)] > 0u;
  };

  // 1. One-shot event bursts (SUMMON_CREATURE ANI_14..19, EXPLODE ANI_6, LARGE_EXPLOSION ANI_56, Bury ANI_51).
  for (const auto &eff : transientEffects_) {
    if (eff.delayTicks > 0u || eff.aniOrdinal >= effectAniRecipes_.size())
      continue;
    const auto &rec = effectAniRecipes_[eff.aniOrdinal];
    if (!rec.registeredInSession || !eff.controller ||
        !eff.controller->state().forward.displayedRecord.has_value())
      continue;
    if (!cellExplored(eff.cell.x, eff.cell.y))
      continue;
    NativeSceneSourceBindings::TransientEffectSpriteVisual vis;
    vis.slotId = eff.slotId;
    vis.generation = eff.generation;
    vis.effectType = eff.effectType;
    vis.fine = eff.fine;
    vis.resource = rec.resource;
    vis.sequence = rec.sequence;
    vis.printer = rec.printer;
    if (!effectTypeCatalog_.effects.empty()) {
      const auto meta =
          render::resolveEffectRenderMetadata(eff.effectType, effectTypeCatalog_, 16);
      vis.lit = meta.lightSourceAffected;
    } else {
      vis.lit = (rec.printer == 31u || eff.effectType == 19u);
    }
    vis.continuation = eff.controller->state();
    activeBindings.transientEffectVisuals.push_back(std::move(vis));
  }

  // 2. Open campaign mission portals (EFFECTS10 ANI_32 + ANI_58).
  const int maxFx = std::max(0, dims.x * 32 - 1);
  const int maxFy = std::max(0, dims.y * 32 - 1);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  std::uint32_t envSlot = 20000u;
  auto emitEnvLoop = [&](std::uint32_t ordinal, std::uint32_t effectType,
                         int cx, int cy, int cz, std::uint32_t phaseOffset) {
    if (ordinal >= effectAniRecipes_.size())
      return;
    const auto &rec = effectAniRecipes_[ordinal];
    if (!rec.registeredInSession || rec.cycleStates.empty())
      return;
    if (!cellExplored(cx, cy))
      return;
    NativeSceneSourceBindings::TransientEffectSpriteVisual vis;
    vis.slotId = envSlot++;
    vis.generation = 1u;
    vis.effectType = effectType;
    vis.fine = {
        std::clamp(cx * 32 + 16, 0, maxFx),
        std::clamp(cy * 32 + 16, 0, maxFy),
        std::clamp(cz * 16 + 16, 0, maxFz)};
    vis.resource = rec.resource;
    vis.sequence = rec.sequence;
    vis.printer = rec.printer;
    vis.lit = (rec.printer == 31u);
    vis.continuation = rec.cycleStates[(state.native.tick + phaseOffset) % rec.cycleStates.size()];
    activeBindings.transientEffectVisuals.push_back(std::move(vis));
  };

  if (mission_) {
    const auto portals = mission_->portals();
    for (std::size_t pi = 0; pi < portals.size(); ++pi) {
      const auto &portal = portals[pi];
      if (!portal.open)
        continue;
      emitEnvLoop(32u, 62u, portal.arenaPosition.x, portal.arenaPosition.y,
                  portal.arenaPosition.z, std::uint32_t(pi * 3u));
      emitEnvLoop(58u, 63u, portal.arenaPosition.x, portal.arenaPosition.y,
                  portal.arenaPosition.z, std::uint32_t(pi * 3u + 2u));
    }
  }

  // 3. Occupied Places of Power are rendered natively via applyPowerPointChargeEffects
  //    using authentic Chaos.exe Effect Type 0x11 (0x494ab0 case 0x11 -> [ANI_62],
  //    EFFECTS5 seq 6, SpritePrinter = TRANSPARENT 4-pass blend).
}

void EncounterScene::updatePrintFxTracker(const command_session::Continuation &state) {
  const std::uint32_t dt =
      state.native.tick > lastPrintFxTick_
          ? std::min<std::uint32_t>(state.native.tick - lastPrintFxTick_, 64u)
          : 0u;
  lastPrintFxTick_ = state.native.tick;

  if (!bindings_.enableStatusPrintFx) {
    activePrintFx_.clear();
  } else {
    for (auto it = activePrintFx_.begin(); it != activePrintFx_.end();) {
      const unsigned slot = it->first.slot;
      const bool stillAlive =
          slot < state.world.creatures.size() &&
          slot < state.generations.size() &&
          state.generations[slot] == it->first.generation &&
          state.world.creatures[slot].ai.active &&
          state.world.creatures[slot].ai.health > 0;
      if (!stillAlive) {
        it = activePrintFx_.erase(it);
        continue;
      }
      if (dt > 0u)
        render::advancePrintFx(it->second, printFxCatalog_, dt);
      const bool expiredFlash =
          it->second.programId == static_cast<std::uint32_t>(render::PrintFxId::flash) &&
          it->second.totalTicks >= 5u;
      if (it->second.finished || expiredFlash)
        it = activePrintFx_.erase(it);
      else
        ++it;
    }
  }

  auto nextRand = [&]() -> std::uint32_t {
    pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
    return (pe32ParticleRng_ >> 16) & 0x7fffu;
  };
  auto randSigned = [&](int span) -> int {
    if (span <= 0)
      return 0;
    return int(nextRand() % static_cast<std::uint32_t>(span * 2 + 1)) - span;
  };
  auto spawnBloodBurst = [&](const command_session::model::AutonomousCreature &creature,
                             int baseCount) {
    if (!pe32Particles_ || pe32VfxConfig_.bloodLevel <= 0 || baseCount <= 0)
      return;
    const int count = std::clamp((baseCount * pe32VfxConfig_.bloodLevel + 50) / 100, 1, 12);
    const render::Pe32SubTilePos origin{
        creature.finePosition.x,
        creature.finePosition.y,
        std::max(4, creature.finePosition.z + 8)};
    for (int k = 0; k < count; ++k) {
      const int vx = randSigned(4);
      const int vy = randSigned(4);
      const int vz = 2 + int(nextRand() % 5u);
      if (pe32Particles_->spawnBloodOrGore(origin, vx, vy, vz, creature.ai.slot + k))
        ++totalPe32ParticlesSpawned_;
    }
  };
  auto spawnCastBurst = [&](const command_session::model::AutonomousCreature &caster,
                            int count, std::uint32_t colorTag) {
    if (!pe32Particles_ || count <= 0)
      return;
    const render::Pe32SubTilePos origin{
        caster.finePosition.x,
        caster.finePosition.y,
        std::max(8, caster.finePosition.z + 12)};
    const int speed = std::max(1, pe32VfxConfig_.castSpeed);
    for (int k = 0; k < count; ++k) {
      const int vx = randSigned(speed);
      const int vy = randSigned(speed);
      const int vz = 1 + int(nextRand() % 4u);
      if (pe32Particles_->spawnSpellCastParticle(origin, vx, vy, vz, 64, colorTag))
        ++totalPe32ParticlesSpawned_;
    }
  };

  // Advance any already-running wizard death explosions/fireworks and transient event
  // bursts before detecting newly spawned/dying actors on this tick so fresh bursts start at frame 0.
  if (dt > 0u) {
    advanceWizardDeathEffects(state.world.dimensions, dt);
    advanceTransientEffects(dt);
    advanceBodyPartGibs(state.world.dimensions, dt);
    if (groundOrderBeacon_.active) {
      groundOrderBeacon_.ageTicks += dt;
      if (groundOrderBeacon_.ageTicks >= groundOrderBeacon_.maxTicks)
        groundOrderBeacon_.active = false;
    }
  }

  std::set<std::tuple<int, int, int>> explodedCellsThisTick;
  for (unsigned i = 0; i < state.world.creatures.size(); ++i) {
    const auto &creature = state.world.creatures[i];
    const auto &a = creature.ai;
    const bool nowAlive = a.active && a.health > 0;
    auto prevIt = trackedActors_.find(i);
    const TrackedActorVisual prev =
        prevIt != trackedActors_.end() ? prevIt->second : TrackedActorVisual{};
    if (nowAlive && i < state.generations.size() && state.generations[i] != 0u) {
      const SceneIdentity id{game::Family::creature, i, state.generations[i]};
      if (!prev.active) {
        if (bindings_.enableStatusPrintFx)
          activePrintFx_[id] = render::startPrintFx(render::PrintFxId::summon);
        const bool isWizardType =
            (a.type == 0u || a.type == 24u || a.type == 25u || a.type == 26u);
        if (!isWizardType)
          spawnSummonBurstEffect(creature, state);
        if (dt > 0u)
          spawnCastBurst(creature, std::max(2, pe32VfxConfig_.particlesPerFrame),
                         static_cast<std::uint32_t>(a.owner & 3));
      } else if (prev.owner >= 0 && prev.owner != a.owner) {
        if (bindings_.enableStatusPrintFx)
          activePrintFx_[id] = render::startPrintFx(render::PrintFxId::subvert);
        if (dt > 0u)
          spawnCastBurst(creature, std::min(6, std::max(2, pe32VfxConfig_.subvertFailParticles / 5)),
                         2u);
      } else if (std::abs(a.position.x - prev.position.x) +
                     std::abs(a.position.y - prev.position.y) >= 4) {
        if (bindings_.enableStatusPrintFx)
          activePrintFx_[id] = render::startPrintFx(render::PrintFxId::reappearTeleport);
        if (dt > 0u)
          spawnCastBurst(creature, std::max(2, pe32VfxConfig_.particlesPerFrame), 0u);
      } else if (a.health < prev.health) {
        if (bindings_.enableStatusPrintFx && activePrintFx_.find(id) == activePrintFx_.end())
          activePrintFx_[id] = render::startPrintFx(render::PrintFxId::flash);
        if (dt > 0u)
          spawnBloodBurst(creature, 3);
      }
    } else if (prev.active && !nowAlive) {
      const bool isRealWizard =
          (a.type == 0u || a.type == 24u || a.type == 25u || a.type == 26u) &&
          creature.block7c == 0u;
      if (isRealWizard) {
        spawnWizardDeathExplosion(creature, state.world.dimensions);
      } else {
        const bool isExplodingDeath =
            a.type == 8u || a.type == 6u || // Hellhound (8) or Phoenix (6)
            (i < state.maintenance.size() && state.maintenance[i].status78c != 0u); // Lucifer's Farewell
        if (isExplodingDeath) {
          const game::Point fine{
              creature.finePosition.x + 16,
              creature.finePosition.y + 16,
              creature.finePosition.z + 16};
          const game::Point cell{a.position.x, a.position.y, a.position.z};
          spawnExplosionEffect(fine, cell, state.world.dimensions, true);
          explodedCellsThisTick.insert({cell.x, cell.y, cell.z});
        }
        if (dt > 0u)
          spawnBloodBurst(creature, 8);
        if (a.physical != 0u && pe32VfxConfig_.bloodLevel > 0) {
          const bool heavyBlast = isExplodingDeath || prev.health >= 18u;
          spawnBodyPartGibs(creature, state.world.dimensions, heavyBlast);
        }
        if (a.physical != 0u && a.type != 22u && pe32VfxConfig_.bloodLevel > 0) {
          if (bloodSplatters_.size() >= 64u)
            bloodSplatters_.erase(bloodSplatters_.begin());
          bloodSplatters_.push_back(BloodSplatter{
              game::Point{a.position.x, a.position.y, a.position.z},
              game::Point{creature.finePosition.x + 16, creature.finePosition.y + 16,
                          creature.finePosition.z},
              nextRand() ^ (i * 2654435761u)});
        }
      }
    }
    trackedActors_[i] = TrackedActorVisual{
        nowAlive, a.health, a.owner,
        game::Point{a.position.x, a.position.y, a.position.z}};
  }

  // Track extended wizard effects & creature projectiles to spawn authentic
  // EXPLODE (E13 ANI_6) / LARGE_EXPLOSION (E45 ANI_56) bursts on impact/resolution.
  {
    std::map<std::pair<unsigned, unsigned>, TrackedExtendedEffectVisual> nextExtended;
    if (state.native.wizards) {
      for (unsigned idx = 0; idx < state.native.wizards->effects.size(); ++idx) {
        const auto &ef = state.native.wizards->effects[idx];
        if (!ef.active || !ef.extended)
          continue;
        const auto &ex = *ef.extended;
        const std::pair<unsigned, unsigned> key{idx, ef.generation};
        const bool isMovingProj =
            (ex.kind == command_session::NativeExtendedEffectKind::areaProjectile ||
             ex.kind == command_session::NativeExtendedEffectKind::summonThrow ||
             ex.kind == command_session::NativeExtendedEffectKind::castDelivery) &&
            ef.placement.active;
        const game::Point fine =
            isMovingProj
                ? game::Point{int(ef.placement.units[0]), int(ef.placement.units[1]),
                              int(ef.placement.units[2]) +
                                  (ex.kind == command_session::NativeExtendedEffectKind::areaProjectile ? 16 : 0)}
                : game::Point{ex.aim.x * 32 + 16, ex.aim.y * 32 + 16, ex.aim.z * 16 + 16};
        const game::Point cell{
            isMovingProj ? (int(ef.placement.units[0]) >> 5) : ex.aim.x,
            isMovingProj ? (int(ef.placement.units[1]) >> 5) : ex.aim.y,
            isMovingProj ? (int(ef.placement.units[2]) >> 4) : ex.aim.z};
        const auto prevIt = trackedExtendedEffects_.find(key);
        const bool alreadyExploded = prevIt != trackedExtendedEffects_.end() && prevIt->second.explosionSpawned;
        bool explodedNow = alreadyExploded;
        if (!explodedNow && (ef.spell == 79u || ef.spell == 90u) && ex.resolved) {
          if (explodedCellsThisTick.insert({cell.x, cell.y, cell.z}).second)
            spawnExplosionEffect(fine, cell, state.world.dimensions, true);
          explodedNow = true;
        } else if (!explodedNow && ef.spell == 38u &&
                   ex.kind == command_session::NativeExtendedEffectKind::terrainEdit &&
                   ex.resolved) {
          spawnBurySparkleCurtain(game::Point{ex.aim.x, ex.aim.y, ex.aim.z},
                                  ex.radius, state.world.dimensions);
          explodedNow = true;
        } else if (ef.spell == 34u && prevIt != trackedExtendedEffects_.end() &&
                   ex.appliedCount > prevIt->second.appliedCount) {
          spawnExplosionEffect(fine, cell, state.world.dimensions, true);
        }
        nextExtended.emplace(
            key, TrackedExtendedEffectVisual{ef.spell, ex.kind, fine, cell,
                                             ex.appliedCount, ex.resolved, explodedNow});
        if (dt > 0u && ex.kind == command_session::NativeExtendedEffectKind::areaProjectile &&
            ef.placement.active && (ef.spell == 71u || ef.spell == 62u || ef.spell == 89u)) {
          spawnSmokeTrailEffect(fine, cell, state.world.dimensions, ef.spell);
        } else if (dt > 0u &&
                   ex.kind == command_session::NativeExtendedEffectKind::castDelivery &&
                   ef.placement.active && pe32Particles_) {
          // Emit trailing magic sparkles for AGENT3 (LOF_PARTICLE) and THROWCAST/STRAIGHTCAST orbs.
          const bool isAgent3 = (ex.hopsRemaining == 30u);
          const std::uint32_t colorTag =
              (ef.spell == 50u || ef.spell == 91u || ef.spell == 92u) ? 0u
              : (ef.spell == 33u || ef.spell == 52u || ef.spell == 58u) ? 2u
                                                                        : 1u;
          const int sparks = isAgent3 ? 4 : 1;
          const render::Pe32SubTilePos origin{fine.x, fine.y, std::max(4, fine.z)};
          for (int k = 0; k < sparks; ++k) {
            pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
            const int vx = int((pe32ParticleRng_ >> 16) % 5u) - 2;
            pe32ParticleRng_ = pe32ParticleRng_ * 1103515245u + 12345u;
            const int vy = int((pe32ParticleRng_ >> 16) % 5u) - 2;
            const int vz = isAgent3 ? 1 : 0;
            if (pe32Particles_->spawnSpellCastParticle(origin, vx, vy, vz, 36, colorTag))
              ++totalPe32ParticlesSpawned_;
          }
        }
      }
    }
    for (const auto &[key, prev] : trackedExtendedEffects_) {
      if (nextExtended.find(key) != nextExtended.end() || prev.explosionSpawned)
        continue;
      if (prev.spell == 71u) {
        spawnExplosionEffect(prev.fine, prev.cell, state.world.dimensions, false);
      } else if (prev.spell == 62u || prev.spell == 89u) {
        spawnExplosionEffect(prev.fine, prev.cell, state.world.dimensions, true);
      } else if (prev.spell == 79u || prev.spell == 90u) {
        if (explodedCellsThisTick.insert({prev.cell.x, prev.cell.y, prev.cell.z}).second)
          spawnExplosionEffect(prev.fine, prev.cell, state.world.dimensions, true);
      }
    }
    trackedExtendedEffects_ = std::move(nextExtended);

    std::map<std::pair<unsigned, unsigned>, TrackedCreatureProjectileVisual> nextProj;
    for (unsigned pi = 0; pi < state.native.projectiles.size(); ++pi) {
      const auto &pr = state.native.projectiles[pi];
      if (!pr.active || !pr.placement.active)
        continue;
      const game::Point fine{int(pr.placement.units[0]), int(pr.placement.units[1]), int(pr.placement.units[2]) + 16};
      const game::Point cell{int(pr.placement.position[0]), int(pr.placement.position[1]), int(pr.placement.position[2])};
      nextProj.emplace(std::make_pair(pi, pr.generation),
                       TrackedCreatureProjectileVisual{pr.spell, fine, cell});
      if (dt > 0u && (pr.spell == 94u || pr.spell == 99u)) {
        spawnSmokeTrailEffect(fine, cell, state.world.dimensions, pr.spell);
      }
    }
    for (const auto &[key, prev] : trackedCreatureProjectiles_) {
      if (nextProj.find(key) != nextProj.end())
        continue;
      if (prev.spell == 99u) { // Fire Attack (Hellhound / Dragon)
        spawnExplosionEffect(prev.fine, prev.cell, state.world.dimensions, false);
      }
    }
    trackedCreatureProjectiles_ = std::move(nextProj);
  }

  // Emit PE32 spell-cast particles for active wizard cast windups / new casts and
  // orbiting Pest Flies for active Pestilence (spell 65) hazards, then step 20 Hz pool.
  if (pe32Particles_ && dt > 0u) {
    if (state.native.wizards) {
      const auto &ws = *state.native.wizards;
      const bool castIncremented = ws.casts > lastObservedWizardCasts_;
      lastObservedWizardCasts_ = ws.casts;
      for (const auto &ctrl : ws.controllers) {
        if (ctrl.actor >= state.world.creatures.size())
          continue;
        const auto &wiz = state.world.creatures[ctrl.actor];
        if (!wiz.ai.active || wiz.ai.health == 0)
          continue;
        const std::uint32_t alignTag =
            ctrl.spellbook.alignmentBalance > 0 ? 1u
                                                : (ctrl.spellbook.alignmentBalance < 0 ? 2u : 0u);
        if (ctrl.pendingCast.has_value() && pe32VfxConfig_.particlesPerFrame > 0) {
          spawnCastBurst(wiz, std::min(pe32VfxConfig_.particlesPerFrame, 4), alignTag);
        } else if (castIncremented && pe32VfxConfig_.particlesPerFrame > 0) {
          spawnCastBurst(wiz, std::min(pe32VfxConfig_.particlesPerFrame, 4), alignTag);
        }
      }
      std::vector<std::uint32_t> activePestTags;
      for (std::size_t idx = 0; idx < ws.effects.size(); ++idx) {
        const auto &eff = ws.effects[idx];
        if (!eff.active || !eff.extended || eff.spell != 65u)
          continue;
        const std::uint32_t tag = static_cast<std::uint32_t>(idx + 1u);
        activePestTags.push_back(tag);
        if (pe32Particles_->countKind(render::Pe32ParticleKind::pestFly) < 16u) {
          const render::Pe32SubTilePos anchor{
              eff.extended->aim.x * 32 + 16,
              eff.extended->aim.y * 32 + 16,
              std::max(12, eff.extended->aim.z * 16 + 16)};
          const render::Pe32SubTilePos start{
              anchor.x + randSigned(16),
              anchor.y + randSigned(16),
              std::max(4, anchor.z + randSigned(6))};
          if (pe32Particles_->spawnPestFly(start, anchor, tag))
            ++totalPe32ParticlesSpawned_;
        }
      }
      // Rising emerald healing sparkles complementing authentic Cure (41) [ANI_74] sprite.
      for (const auto &eff : ws.effects) {
        if (!eff.active || eff.extended || eff.spell != 41u)
          continue;
        game::Point cp{eff.cure.position.x, eff.cure.position.y, eff.cure.position.z};
        if (eff.cure.target < state.world.creatures.size()) {
          const auto &tgt = state.world.creatures[eff.cure.target];
          if (tgt.ai.active && tgt.ai.health > 0) {
            cp = {tgt.finePosition.x + int(tgt.aimXY),
                  tgt.finePosition.y + int(tgt.aimXY),
                  tgt.finePosition.z + tgt.aimZ};
          }
        }
        const render::Pe32SubTilePos origin{cp.x, cp.y, std::max(6, cp.z)};
        for (int k = 0; k < 3; ++k) {
          if (pe32Particles_->spawnSpellCastParticle(
                  origin, randSigned(3), randSigned(3), 2 + int(nextRand() % 3u), 38, 1u))
            ++totalPe32ParticlesSpawned_;
        }
      }
      pe32Particles_->pruneKindNotInTags(render::Pe32ParticleKind::pestFly, activePestTags);
    }
    for (std::uint32_t s = 0; s < dt; ++s)
      (void)pe32Particles_->stepTick();
  }

  // Exact PE32 Phase 16 (Magic Mist 0x00534380), Phase 17a (Animated Map Tiles 0x004f2e20),
  // and Phase 17b (Places-of-Power 15x8 timer matrix 0x004f3900).
  if (dt > 0u) {
    if (pe32MagicMist_ && state.native.wizards) {
      for (const auto &eff : state.native.wizards->effects) {
        if (!eff.active || !eff.extended)
          continue;
        if (eff.spell == 47u || eff.spell == 65u) {
          const int rad = std::clamp<int>(static_cast<int>(eff.extended->radius), 1, 5);
          const int z0 = std::clamp<int>(eff.extended->aim.z, 0, std::max(0, state.world.dimensions.z - 1));
          const int z1 = std::min<int>(z0 + 2, std::max(0, state.world.dimensions.z - 1));
          pe32MagicMist_->stampDisk(
              eff.extended->aim.x, eff.extended->aim.y, rad, 16u,
              static_cast<std::int8_t>(z0), static_cast<std::int8_t>(z1));
        }
      }
    }
    for (std::uint32_t s = 0; s < dt; ++s) {
      pe32PowerPointTimers_.stepTick();
      (void)pe32AnimatedTiles_.stepTick();
      if (pe32MagicMist_)
        pe32MagicMist_->stepTick();
    }
    // Advance authentic Chaos.exe Effect Type 0x11 (Effects5.ani seq 6) playback
    // for occupied Place-of-Power sites (wind-up -> sustain loop -> wind-down).
    if (encounterProfile_) {
      const auto sites = encounter::realmPowerSites(state, *encounterProfile_);
      if (powerSiteEffects_.size() != sites.size())
        powerSiteEffects_.assign(sites.size(), PowerSiteEffectState{});
      if (powerPointChargeVisual_) {
        const auto &vis = *powerPointChargeVisual_;
        for (std::size_t i = 0; i < sites.size(); ++i) {
          const auto &site = sites[i];
          const bool occupied =
              !site.contested && (site.player >= 0 || site.enemy >= 0 || site.controllingOwner >= 0);
          auto &st = powerSiteEffects_[i];
          // Ambient Place of Power pulse (Chaos.exe tick ~151: Effect Type 0x11 + 1029 'Mana recharge')
          // periodically triggers on revealed unoccupied sites as well.
          const bool cellVisible =
              !inWorldFogOfWar_ ||
              (site.position.x >= 0 && site.position.x < state.world.dimensions.x &&
               site.position.y >= 0 && site.position.y < state.world.dimensions.y &&
               currentVisibility_.size() ==
                   std::size_t(state.world.dimensions.x) * std::size_t(state.world.dimensions.y) &&
               currentVisibility_[std::size_t(site.position.y) *
                                      std::size_t(state.world.dimensions.x) +
                                  std::size_t(site.position.x)] >= 2u);
          if (!occupied && cellVisible && dt > 0u && state.native.tick >= 150u &&
              ((state.native.tick + std::uint32_t(i * 37u)) % 150u) < dt &&
              st.ambientPulseTicks == 0u) {
            st.ambientPulseTicks = 18u;
            ++totalPowerSiteAmbientPulses_;
            lastPowerSiteAmbientCell_ = game::Point{site.position.x, site.position.y, site.position.z};
          }
          for (std::uint32_t s = 0; s < dt; ++s) {
            if (st.ambientPulseTicks > 0u)
              --st.ambientPulseTicks;
            const bool activeVisual = occupied || st.ambientPulseTicks > 0u;
            if (activeVisual) {
              if (st.phase == PowerSiteEffectState::Phase::idle ||
                  st.phase == PowerSiteEffectState::Phase::winddown) {
                st.phase = vis.windup.empty() ? PowerSiteEffectState::Phase::sustain
                                              : PowerSiteEffectState::Phase::windup;
                st.index = 0u;
                if (occupied) {
                  ++totalPowerSiteChargeActivations_;
                  lastPowerSiteChargeCell_ =
                      game::Point{site.position.x, site.position.y, site.position.z};
                }
              } else if (st.phase == PowerSiteEffectState::Phase::windup) {
                if (++st.index >= vis.windup.size()) {
                  st.phase = PowerSiteEffectState::Phase::sustain;
                  st.index = 0u;
                }
              } else if (st.phase == PowerSiteEffectState::Phase::sustain) {
                st.index = (st.index + 1u) % vis.sustain.size();
              }
            } else {
              if (st.phase == PowerSiteEffectState::Phase::windup ||
                  st.phase == PowerSiteEffectState::Phase::sustain) {
                if (!vis.winddown.empty()) {
                  st.phase = PowerSiteEffectState::Phase::winddown;
                  st.index = 0u;
                } else {
                  st.phase = PowerSiteEffectState::Phase::idle;
                  st.index = 0u;
                }
              } else if (st.phase == PowerSiteEffectState::Phase::winddown) {
                if (++st.index >= vis.winddown.size()) {
                  st.phase = PowerSiteEffectState::Phase::idle;
                  st.index = 0u;
                }
              }
            }
          }
        }
      }
    }
  }
}

void EncounterScene::updateMinimapVisibility(const command_session::Continuation &c) {
  const auto d = c.world.dimensions;
  if (!c.native.ownerVisibility || d.x <= 0 || d.y <= 0) {
    if (!currentVisibility_.empty()) {
      currentVisibility_.clear();
      ++visibilityRevision_;
    }
    return;
  }
  const std::size_t area = std::size_t(d.x) * std::size_t(d.y);
  if (exploredVisibility_.size() != area)
    exploredVisibility_.assign(area, 0u);
  scratchVisibility_ = exploredVisibility_;

  auto revealDisk = [&](int cx, int cy, int radius) {
    const int r = std::clamp(radius, 1, 48);
    const int r2 = r * r;
    const int x0 = std::max(0, cx - r);
    const int x1 = std::min(d.x - 1, cx + r);
    const int y0 = std::max(0, cy - r);
    const int y1 = std::min(d.y - 1, cy + r);
    for (int y = y0; y <= y1; ++y) {
      const int dy = y - cy;
      const std::size_t rowOff = std::size_t(y) * std::size_t(d.x);
      for (int x = x0; x <= x1; ++x) {
        const int dx = x - cx;
        if (dx * dx + dy * dy <= r2) {
          const std::size_t idx = rowOff + std::size_t(x);
          scratchVisibility_[idx] = 2u;
          exploredVisibility_[idx] = 1u;
        }
      }
    }
  };

  const auto isAlliedToLocal = [&](int owner) -> bool {
    if (owner == 0)
      return true;
    if (encounterProfile_ && !encounterProfile_->wizardTeams.empty() &&
        owner >= 0 && std::size_t(owner) < encounterProfile_->wizardTeams.size()) {
      return encounterProfile_->wizardTeams[std::size_t(owner)] ==
             encounterProfile_->wizardTeams[0];
    }
    return false;
  };
  const auto &vis = *c.native.ownerVisibility;
  for (unsigned i = 0; i < c.world.creatures.size(); ++i) {
    const auto &a = c.world.creatures[i].ai;
    if (!a.active || !a.health || !isAlliedToLocal(a.owner))
      continue;
    const int range = i < vis.definitions.size() ? std::max(5, vis.definitions[i].range) : 8;
    revealDisk(a.position.x, a.position.y, range);
  }
  for (const auto &op : c.native.observationPoints) {
    if (!isAlliedToLocal(op.owner) || (!op.permanent && op.remaining == 0))
      continue;
    revealDisk(op.position.x, op.position.y, std::max(1, op.range));
  }
  if (dialogueFocus_.active && dialogueFocus_.illuminate) {
    revealDisk(dialogueFocus_.speakerCell.x, dialogueFocus_.speakerCell.y, 7);
  }
  if (scratchVisibility_ != currentVisibility_) {
    currentVisibility_.swap(scratchVisibility_);
    ++visibilityRevision_;
  }

  // Exact PE32 5-buffer 3D octant FOW (8-tick amortised) & dynamic lighting (2-tick
  // saturating additive) compositor (0x004f27a0 / 0x004f27d0 / 0x004f2ad0).
  if (d.z > 0 && pe32LightConfig_.fowAndLightsEnabled) {
    if (!pe32LightFow_ || pe32LightFow_->width() != d.x ||
        pe32LightFow_->height() != d.y || pe32LightFow_->depth() != d.z) {
      pe32LightFow_.emplace(d.x, d.y, d.z, pe32LightConfig_);
      pe32LightSeeded_ = false;
    }
    const bool needInitial = !pe32LightSeeded_;
    bool forceTeleportRefresh = false;
    std::optional<game::Point> curPlayerCell;
    if (!c.world.creatures.empty() && c.world.creatures[0].ai.active &&
        c.world.creatures[0].ai.health > 0) {
      const auto &p0 = c.world.creatures[0].ai.position;
      curPlayerCell = game::Point{p0.x, p0.y, p0.z};
      if (lastPlayerLightCell_) {
        const int jump = std::max(std::abs(p0.x - lastPlayerLightCell_->x),
                                  std::abs(p0.y - lastPlayerLightCell_->y));
        if (jump > 3)
          forceTeleportRefresh = true;
      }
      if (!forceTeleportRefresh && pe32LightVisibility_.size() == area &&
          p0.x >= 0 && p0.x < d.x && p0.y >= 0 && p0.y < d.y &&
          pe32LightVisibility_[std::size_t(p0.y) * std::size_t(d.x) + std::size_t(p0.x)] == 0u) {
        forceTeleportRefresh = true;
      }
    }
    const std::uint32_t lightDt =
        c.native.tick > lastPe32LightTick_
            ? std::min<std::uint32_t>(c.native.tick - lastPe32LightTick_, 8u)
            : 0u;
    if (needInitial || forceTeleportRefresh || lightDt > 0u) {
      lastPe32LightTick_ = c.native.tick;
      pe32LightSeeded_ = true;
      lastPlayerLightCell_ = curPlayerCell;
      std::vector<render::Pe32FowUnitProbe> probes;
      probes.reserve(c.world.creatures.size() + c.native.observationPoints.size());
      for (unsigned i = 0; i < c.world.creatures.size(); ++i) {
        const auto &a = c.world.creatures[i].ai;
        if (!a.active || !a.health)
          continue;
        // Exact 0x004f27d0 -> 0x004f2140(x, y, z, 0x21): every living allied unit
        // stamps the FOW radius index 33 (R=17) 3D octant kernel.
        probes.push_back({a.position.x, a.position.y, a.position.z, a.owner,
                          true, true, render::kPe32FowRadiusIndex});
      }
      for (const auto &op : c.native.observationPoints) {
        if (!op.permanent && op.remaining == 0)
          continue;
        probes.push_back({op.position.x, op.position.y, op.position.z, op.owner,
                          true, true, render::kPe32FowRadiusIndex});
      }
      if (dialogueFocus_.active && dialogueFocus_.illuminate) {
        probes.push_back({dialogueFocus_.speakerCell.x, dialogueFocus_.speakerCell.y,
                          dialogueFocus_.speakerCell.z, 0, true, true,
                          render::kPe32FowRadiusIndex});
      }

      std::vector<render::Pe32DynamicLightSource> dynLights;
      if (c.native.wizards) {
        for (const auto &e : c.native.wizards->effects) {
          if (!e.active)
            continue;
          int lx = 0, ly = 0, lz = 0;
          if (e.placement.active) {
            lx = static_cast<int>(e.placement.units[0]) / 32;
            ly = static_cast<int>(e.placement.units[1]) / 32;
            lz = static_cast<int>(e.placement.units[2]) / 16;
          } else if (e.extended) {
            lx = e.extended->aim.x;
            ly = e.extended->aim.y;
            lz = e.extended->aim.z;
          } else {
            continue;
          }
          int radiusTiles = 6;
          if (!effectTypeCatalog_.effects.empty()) {
            const auto meta =
                render::resolveEffectRenderMetadata(e.placement.type, effectTypeCatalog_, 16);
            if (meta.lightRadiusPixels > 0)
              radiusTiles = std::clamp(meta.lightRadiusPixels / 12, 2, 14);
          }
          const int radiusIdx = std::clamp((radiusTiles - 1) * 2 + 1,
                                           render::kPe32MinKernelIndex,
                                           render::kPe32MaxKernelIndex);
          dynLights.push_back({lx, ly, lz, radiusIdx, true, true});
        }
      }
      for (const auto &pr : c.native.projectiles) {
        if (!pr.active || !pr.placement.active || effectTypeCatalog_.effects.empty())
          continue;
        const std::uint32_t fxaId = game::pe32CreatureProjectileEffectType(pr.spell);
        const auto meta =
            render::resolveEffectRenderMetadata(fxaId, effectTypeCatalog_, 16);
        if (meta.lightRadiusPixels <= 0)
          continue;
        const int radiusTiles = std::clamp(meta.lightRadiusPixels / 12, 2, 14);
        const int radiusIdx = std::clamp((radiusTiles - 1) * 2 + 1,
                                         render::kPe32MinKernelIndex,
                                         render::kPe32MaxKernelIndex);
        dynLights.push_back({static_cast<int>(pr.placement.units[0]) / 32,
                             static_cast<int>(pr.placement.units[1]) / 32,
                             static_cast<int>(pr.placement.units[2]) / 16,
                             radiusIdx, true, true});
      }
      for (const auto &eff : wizardDeathEffects_) {
        dynLights.push_back({eff.cell.x, eff.cell.y, eff.cell.z, 17, true, true});
      }
      for (const auto &eff : transientEffects_) {
        if (!eff.emitLight)
          continue;
        const int radiusIdx = eff.effectType == 45u ? 17 : (eff.effectType == 13u ? 13 : 11);
        dynLights.push_back({eff.cell.x, eff.cell.y, eff.cell.z, radiusIdx, true, true});
      }
      if (encounterProfile_) {
        for (const auto &site : encounter::realmPowerSites(c, *encounterProfile_)) {
          const bool occupied =
              !site.contested && (site.player >= 0 || site.enemy >= 0 || site.controllingOwner >= 0);
          if (!occupied)
            continue;
          const int pulseRadius = ((c.native.tick / 4u) % 2u) == 0u ? 11 : 9;
          dynLights.push_back({site.position.x, site.position.y,
                               std::max(0, site.position.z), pulseRadius, true, true});
        }
      }

      render::Pe32VisionRelations rel;
      rel.localPlayer = 0;
      rel.alliedSharedVision = [&](int owner, int local) {
        return local == 0 && isAlliedToLocal(owner);
      };
      if (needInitial || forceTeleportRefresh)
        pe32LightFow_->requestForceRefresh();
      const std::uint32_t steps =
          (needInitial || forceTeleportRefresh) ? std::max<std::uint32_t>(1u, lightDt) : lightDt;
      bool anyCommit = needInitial || forceTeleportRefresh;
      for (std::uint32_t s = 0; s < steps; ++s) {
        const auto rep = pe32LightFow_->stepTick(probes, rel, dynLights);
        if (rep.fowCommitted || rep.lightsCommitted)
          anyCommit = true;
      }
      if (anyCommit || pe32LightVisibility_.size() != area) {
        auto exported = pe32LightFow_->exportFowOverlayVisibilityU8();
        if (exported != pe32LightVisibility_) {
          pe32LightVisibility_.swap(exported);
          ++lightVisibilityRevision_;
        }
      }
    }
  }
}

void EncounterScene::redraw(SceneFramePlan next,
                            const command_session::Continuation *stateOverride,
                            double visualTickOffset) {
  const auto renderStart = std::chrono::steady_clock::now();
  const auto &state = stateOverride ? *stateOverride : committed();
  std::size_t baseDraws = 0;
  if (next.hasFlatDraws()) {
    baseDraws = next.draws.size();
  } else {
    for (const auto &entry : next.queue) {
      if (!entry.rasterize)
        continue;
      ++baseDraws;
      if (entry.draw.visible)
        baseDraws += entry.continuations.size();
    }
  }
  const std::size_t maxExtra =
      sceneDrawLimit_ > baseDraws ? (sceneDrawLimit_ - baseDraws) : 0u;
  std::optional<std::vector<encounter::MissionPortal>> portals;
  if (mission_)
    portals = mission_->portals();
  const render::Rect vp{
      manifest_.viewport.left, manifest_.viewport.top,
      manifest_.viewport.right, manifest_.viewport.bottom};
  EncounterEnvironmentConfig envCfg;
  if (inWorldAmbientEnvironment_) {
    envCfg.enableWaterVfx = encounterProfile_ && encounterProfile_->waterLevel > 0u;
    envCfg.enableWeatherVfx = true;
    envCfg.waterLevel = encounterProfile_ ? encounterProfile_->waterLevel : 0u;
    envCfg.weather = activeWeather();
    envCfg.waterStyle.shimmerMode = render::CompositeMode::additive;
    envCfg.waterStyle.enableShoreFoam = false;
    envCfg.waterStyle.shimmerDensity = 0.45f;
    envCfg.terrainCatalog = profile_ ? &profile_->terrain : nullptr;
  }
  const auto &cam = scene_->camera();
  const std::vector<render::SceneDraw> *precomputedFow = nullptr;
  const auto dims = state.world.dimensions;
  const std::size_t mapArea =
      (dims.x > 0 && dims.y > 0) ? static_cast<std::size_t>(dims.x) * static_cast<std::size_t>(dims.y) : 0u;
  const bool usePe32Light =
      pe32LightConfig_.fowAndLightsEnabled &&
      pe32LightSeeded_ &&
      pe32LightFow_.has_value() &&
      pe32LightFow_->width() == dims.x &&
      pe32LightFow_->height() == dims.y &&
      pe32LightFow_->depth() == dims.z &&
      mapArea > 0u && pe32LightVisibility_.size() == mapArea;
  const auto &fowGrid = usePe32Light ? pe32LightVisibility_ : currentVisibility_;
  const std::uint64_t fowRev = usePe32Light ? lightVisibilityRevision_ : visibilityRevision_;
  static const std::vector<render::SceneDraw> kNoOverlayFow;
  if (inWorldFogOfWar_ && dims.x > 0 && dims.y > 0 && dims.z > 0 &&
      fowGrid.size() == mapArea) {
    if (usePe32Light) {
      // Native PE32 3D per-tile palette shading (source.publishedLight) handles FOW
      // directly in SceneSession without blocky 2D screen-space quadtree rectangles.
      precomputedFow = &kNoOverlayFow;
    } else {
      const FowCacheKey key{
          dims.x, dims.y, dims.z,
          cam.view, cam.span, cam.diagonal, cam.cutLevel, cam.mode,
          cam.column, cam.row,
          cam.f11, cam.f15, cam.f41, cam.f45, cam.f49, cam.f4d, cam.f51, cam.f55,
          cam.wrapColumnPriority, cam.wrapRowPriority,
          cam.specialLayer,
          vp.left, vp.top, vp.right, vp.bottom,
          fowRev,
      };
      if (!cachedFowValid_ || !(cachedFowKey_ == key)) {
        const auto transform = buildEncounterFogTransform(dims.x, dims.y, dims.z, cam);
        render::IsometricFogStyle style;
        style.minTileSize = 8;
        style.bilinearFeather = true;
        cachedFowDraws_ = render::emitIsometricFogOfWarDraws(
            dims.x, dims.y, fowGrid, transform, vp, style);
        cachedFowKey_ = key;
        cachedFowValid_ = true;
      }
      precomputedFow = &cachedFowDraws_;
    }
  }
  std::vector<encounter::RealmPowerSite> powerSites;
  if (encounterProfile_ && inWorldSpellVfx_)
    powerSites = encounter::realmPowerSites(state, *encounterProfile_);
  next.postDraws = buildEncounterPostDraws(
      state, cam, vp, inWorldSpellVfx_, inWorldFogOfWar_,
      fowGrid, portals ? &*portals : nullptr, maxExtra, &lastVfxStats_,
      bindings_.enableStatusPrintFx ? &effectTypeCatalog_ : nullptr,
      inWorldAmbientEnvironment_ ? &envCfg : nullptr, visualTickOffset,
      precomputedFow,
      (inWorldSpellVfx_ && pe32Particles_) ? &*pe32Particles_ : nullptr,
      (inWorldSpellVfx_ && pe32MagicMist_ && pe32MagicMist_->active()) ? &*pe32MagicMist_ : nullptr,
      powerSites.empty() ? nullptr : &powerSites);
  if (inWorldSpellVfx_ && !bloodSplatters_.empty() && dims.x > 0 && dims.y > 0) {
    const reconstruction::TerrainViewProjection proj(dims.x, dims.y, cam);
    const bool hasVis =
        inWorldFogOfWar_ && currentVisibility_.size() == std::size_t(dims.x) * std::size_t(dims.y);
    for (const auto &sp : bloodSplatters_) {
      if (sp.cell.x < 0 || sp.cell.x >= dims.x || sp.cell.y < 0 || sp.cell.y >= dims.y)
        continue;
      if (hasVis && currentVisibility_[std::size_t(sp.cell.y) * std::size_t(dims.x) +
                                       std::size_t(sp.cell.x)] == 0u)
        continue;
      const auto [cx, cy] = proj.project(sp.fine.x, sp.fine.y, sp.fine.z);
      if (cx < vp.left - 24 || cx >= vp.right + 24 || cy < vp.top - 24 || cy >= vp.bottom + 24)
        continue;
      std::uint32_t rng = sp.seed ? sp.seed : 0x51a77e1u;
      for (int k = 0; k < 5; ++k) {
        rng = rng * 1664525u + 1013904223u;
        const int ox = int((rng >> 16) % 21u) - 10;
        rng = rng * 1664525u + 1013904223u;
        const int oy = int((rng >> 16) % 11u) - 5;
        const int w = (k % 2 == 0) ? 3 : 2;
        const int h = 2;
        const std::uint16_t col565 =
            (k % 2 == 0)
                ? static_cast<std::uint16_t>(((122u >> 3) << 11) | ((18u >> 2) << 5) | (18u >> 3))
                : static_cast<std::uint16_t>(((86u >> 3) << 11) | ((12u >> 2) << 5) | (12u >> 3));
        render::Image patch;
        patch.width = w;
        patch.height = h;
        patch.pixels.assign(std::size_t(w) * std::size_t(h), col565);
        render::SceneDraw d;
        d.anchorX = cx + ox;
        d.anchorY = cy + oy;
        d.viewport = vp;
        d.clip = true;
        d.visible = true;
        d.colourRectangle = render::ColourRectangle{std::move(patch)};
        next.postDraws.push_back(std::move(d));
      }
    }
  }
  if (inWorldSpellVfx_ &&
      (!wizardDeathEffects_.empty() || !wizardDeathFireworks_.empty() || !transientEffects_.empty()) &&
      dims.x > 0 && dims.y > 0) {
    const reconstruction::TerrainViewProjection proj(dims.x, dims.y, cam);
    const bool hasVis =
        inWorldFogOfWar_ && currentVisibility_.size() == std::size_t(dims.x) * std::size_t(dims.y);
    auto lightCellVisible = [&](int cx, int cy) -> bool {
      if (!hasVis)
        return true;
      if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
        return false;
      return currentVisibility_[std::size_t(cy) * std::size_t(dims.x) + std::size_t(cx)] >= 2u;
    };
    std::vector<render::DynamicPointLight> deathLights;
    deathLights.reserve(wizardDeathEffects_.size() + wizardDeathFireworks_.size() + transientEffects_.size());
    for (const auto &eff : wizardDeathEffects_) {
      if (!lightCellVisible(eff.cell.x, eff.cell.y))
        continue;
      const auto [sx, sy] = proj.project(eff.fine.x, eff.fine.y, std::max(0, eff.fine.z - 28));
      const float lifeFrac = std::clamp(1.0f - float(eff.ageTicks) / 40.0f, 0.0f, 1.0f);
      const float pulse = eff.ageTicks < 6u
                              ? (0.65f + 0.35f * (float(eff.ageTicks) / 5.0f))
                              : lifeFrac;
      const int radius = std::clamp(int(std::lround(70.0f + 55.0f * pulse)), 24, 136);
      const std::uint8_t intensity =
          static_cast<std::uint8_t>(std::clamp(int(std::lround(175.0f * pulse)), 16, 210));
      deathLights.push_back({sx, sy - 8, radius, render::Rgb8{255, 218, 132}, intensity});
    }
    const double alpha = std::clamp(1.0 + visualTickOffset, 0.0, 1.0);
    for (const auto &fw : wizardDeathFireworks_) {
      if (!lightCellVisible(fw.fine.x >> 5, fw.fine.y >> 5))
        continue;
      const int ix = int(std::lround(double(fw.prevFine.x) + double(fw.fine.x - fw.prevFine.x) * alpha));
      const int iy = int(std::lround(double(fw.prevFine.y) + double(fw.fine.y - fw.prevFine.y) * alpha));
      const int iz = int(std::lround(double(fw.prevFine.z) + double(fw.fine.z - fw.prevFine.z) * alpha));
      const auto [sx, sy] = proj.project(ix, iy, iz);
      const render::Rgb8 rgb = fw.colorIndex == 0u
                                   ? render::Rgb8{116, 156, 255}
                                   : (fw.colorIndex == 1u ? render::Rgb8{120, 245, 148}
                                                          : render::Rgb8{255, 132, 104});
      deathLights.push_back({sx, sy, 42, rgb, 128u});
    }
    for (const auto &eff : transientEffects_) {
      if (!eff.emitLight || !lightCellVisible(eff.cell.x, eff.cell.y))
        continue;
      const auto [sx, sy] = proj.project(eff.fine.x, eff.fine.y, std::max(0, eff.fine.z - 16));
      const float lifeFrac =
          std::clamp(1.0f - float(eff.ageTicks) / float(std::max(1u, eff.maxTicks)), 0.0f, 1.0f);
      const float baseR = eff.effectType == 45u ? 92.0f : (eff.effectType == 13u ? 68.0f : 56.0f);
      const int radius = std::clamp(int(std::lround(baseR * (0.45f + 0.55f * lifeFrac))), 20, 116);
      const std::uint8_t intensity =
          static_cast<std::uint8_t>(std::clamp(int(std::lround(165.0f * lifeFrac)), 16, 190));
      deathLights.push_back({sx, sy - 6, radius, eff.lightColor, intensity});
    }
    if (!deathLights.empty()) {
      auto lightDraws = render::emitDynamicPointLightDraws(deathLights, vp, 192u);
      next.postDraws.insert(next.postDraws.end(),
                            std::make_move_iterator(lightDraws.begin()),
                            std::make_move_iterator(lightDraws.end()));
    }
  }
  if (inWorldFogOfWar_ && usePe32Light) {
    std::size_t shaded = 0u;
    for (std::uint8_t v : pe32LightVisibility_) {
      if (v < 255u)
        ++shaded;
    }
    lastVfxStats_.fowShadedTiles = shaded;
  }

  render::SceneBatchBudget budget;
  if (bindings_.animations.size() > 1) {
    budget.draws = 4096;
    budget.time = std::chrono::milliseconds(50);
  }
  scene_->render(next, budget);
  frame_ = std::move(next);
  ++renderedFrameCount_;
  lastStepTiming_.renderMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - renderStart)
          .count();
}

void EncounterScene::setInWorldSpellVfx(bool enabled) {
  if (inWorldSpellVfx_ == enabled)
    return;
  inWorldSpellVfx_ = enabled;
  redraw(scene_->recompose());
}

void EncounterScene::setInWorldFogOfWar(bool enabled) {
  if (inWorldFogOfWar_ == enabled)
    return;
  inWorldFogOfWar_ = enabled;
  publishState(committed());
}

void EncounterScene::setInWorldAmbientEnvironment(bool enabled) {
  if (inWorldAmbientEnvironment_ == enabled)
    return;
  inWorldAmbientEnvironment_ = enabled;
  redraw(scene_->recompose());
}

void EncounterScene::setWeatherOverride(std::optional<render::WeatherConfig> weather) {
  weatherOverride_ = std::move(weather);
  if (inWorldAmbientEnvironment_)
    redraw(scene_->recompose());
}

void EncounterScene::capturePreviousFinePositions(const command_session::Continuation &state) {
  previousFinePositions_.clear();
  for (unsigned i = 0; i < state.world.creatures.size(); ++i) {
    const auto &a = state.world.creatures[i];
    if (!a.ai.active || i >= state.generations.size() || !state.generations[i])
      continue;
    const SceneIdentity id{game::Family::creature, i, state.generations[i]};
    previousFinePositions_[id] = {a.finePosition.x, a.finePosition.y, a.finePosition.z};
  }
  if (state.native.wizards) {
    for (unsigned ei = 0; ei < state.native.wizards->effects.size(); ++ei) {
      const auto &ef = state.native.wizards->effects[ei];
      if (!ef.active || !ef.extended || !ef.placement.active ||
          (ef.extended->kind != command_session::NativeExtendedEffectKind::areaProjectile &&
           ef.extended->kind != command_session::NativeExtendedEffectKind::summonThrow &&
           ef.extended->kind != command_session::NativeExtendedEffectKind::castDelivery))
        continue;
      const int lift =
          ef.extended->kind == command_session::NativeExtendedEffectKind::areaProjectile ? 16 : 0;
      const SceneIdentity id{game::Family::missileEffect, ei, ef.generation ? ef.generation : 1u};
      previousFinePositions_[id] = {int(ef.placement.units[0]),
                                    int(ef.placement.units[1]),
                                    int(ef.placement.units[2]) + lift};
    }
  }
  const unsigned slotBase =
      state.native.wizards ? unsigned(state.native.wizards->effects.size()) : 0u;
  for (unsigned pi = 0; pi < state.native.projectiles.size(); ++pi) {
    const auto &pr = state.native.projectiles[pi];
    if (!pr.active || !pr.placement.active || !pr.generation)
      continue;
    const SceneIdentity id{game::Family::missileEffect, slotBase + pi, pr.generation};
    previousFinePositions_[id] = {int(pr.placement.units[0]),
                                  int(pr.placement.units[1]),
                                  int(pr.placement.units[2])};
  }
}

void EncounterScene::attachPublishedLight(
    SceneSourceSnapshot &source,
    const command_session::Continuation &state) const {
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const bool hasPe32Grid =
      pe32LightConfig_.fowAndLightsEnabled &&
      pe32LightSeeded_ &&
      pe32LightFow_.has_value() &&
      pe32LightFow_->width() == dims.x &&
      pe32LightFow_->height() == dims.y &&
      pe32LightFow_->depth() == dims.z;
  const std::uint32_t specialLayer = scene_ ? scene_->camera().specialLayer : manifest_.camera.specialLayer;
  const bool hasWaterLayer = specialLayer > 0u && specialLayer < unsigned(dims.z);
  if (!hasPe32Grid && !hasWaterLayer)
    return;

  const std::size_t halfZ = static_cast<std::size_t>((dims.z + 1) / 2);
  const std::size_t total =
      static_cast<std::size_t>(dims.x) * static_cast<std::size_t>(dims.y) * halfZ;
  ScenePublishedLight light;
  light.quantum = 4;
  light.layerRamp = hasWaterLayer ? 8 : 0;
  light.forceVisible = true;
  if (!inWorldFogOfWar_ || !hasPe32Grid) {
    light.samples.assign(total, 0);
  } else {
    const auto &raw = pe32LightFow_->displayGrid();
    light.samples.resize(total);
    // Use the authentic PE32 3D octant light/FOW field directly (LightRamp=7,
    // AmbientLight=-50) without artificially over-brightening the inner ring.
    for (std::size_t i = 0; i < total; ++i) {
      const int v = static_cast<int>(raw[i]);
      light.samples[i] = static_cast<std::int8_t>(
          std::clamp(v, static_cast<int>(render::kPe32LightDarkest), 0));
    }
  }
  source.publishedLight = std::move(light);
}

void EncounterScene::applyPowerPointTerrainAnimation(
    SceneSourceSnapshot &source,
    const command_session::Continuation &state) const {
  if (!source.terrain || !encounterProfile_ || !profile_ ||
      powerPointTerrainAnim_.frames.empty())
    return;
  auto &map = *source.terrain;
  const auto sites = encounter::realmPowerSites(state, *encounterProfile_);
  const unsigned tpf = std::max(1u, powerPointTerrainAnim_.ticksPerFrame);
  const std::size_t stepIdx =
      static_cast<std::size_t>(state.native.tick / tpf) % powerPointTerrainAnim_.frames.size();
  const unsigned animFrame = powerPointTerrainAnim_.frames[stepIdx];
  if (animFrame >= profile_->terrain.size() ||
      profile_->terrain[animFrame].classification_94 != 16) {
    return;
  }
  // Authentic Chaos.exe 0x4ecc80 -> 0x4f2f20: Place-of-Power center stones loop
  // realm terrain.ani sequence 16 (frames 285..291) continuously.
  for (const auto &site : sites) {
    const auto &pt = site.position;
    const int gz = pt.z - 1;
    if (pt.x < 0 || unsigned(pt.x) >= map.width ||
        pt.y < 0 || unsigned(pt.y) >= map.height ||
        gz < 0 || unsigned(gz) >= map.layers) {
      continue;
    }
    const std::size_t idx =
        (std::size_t(gz) * map.height + std::size_t(pt.y)) * map.width + std::size_t(pt.x);
    if (idx >= map.cells.size())
      continue;
    const unsigned curDef = map.cells[idx].definition;
    if (curDef < 285u || curDef > 291u)
      continue;
    map.cells[idx].definition = std::uint16_t(animFrame);
  }
}

void EncounterScene::applyPowerPointChargeEffects(
    SceneSourceSnapshot &source,
    const command_session::Continuation &state) const {
  if (!encounterProfile_ || !powerPointChargeVisual_ || powerSiteEffects_.empty())
    return;
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const auto sites = encounter::realmPowerSites(state, *encounterProfile_);
  const std::size_t count = std::min(sites.size(), powerSiteEffects_.size());
  const auto &vis = *powerPointChargeVisual_;
  const bool hasFow = inWorldFogOfWar_ && currentVisibility_.size() ==
                                              std::size_t(dims.x) * std::size_t(dims.y);
  for (std::size_t i = 0; i < count; ++i) {
    const auto &st = powerSiteEffects_[i];
    if (st.phase == PowerSiteEffectState::Phase::idle)
      continue;
    const PowerPointChargeVisual::FrameStep *step = nullptr;
    if (st.phase == PowerSiteEffectState::Phase::windup && st.index < vis.windup.size())
      step = &vis.windup[st.index];
    else if (st.phase == PowerSiteEffectState::Phase::sustain && st.index < vis.sustain.size())
      step = &vis.sustain[st.index];
    else if (st.phase == PowerSiteEffectState::Phase::winddown && st.index < vis.winddown.size())
      step = &vis.winddown[st.index];
    if (!step)
      continue;
    const auto &site = sites[i];
    if (site.position.x < 0 || site.position.x >= dims.x ||
        site.position.y < 0 || site.position.y >= dims.y ||
        site.position.z < 0 || site.position.z >= dims.z)
      continue;
    if (hasFow) {
      const bool friendly =
          site.player >= 0 ||
          (site.controllingOwner >= 0 &&
           (site.controllingOwner == 0 ||
            (site.controllingOwner < 8 && state.world.relation[0][site.controllingOwner] != 0)));
      const std::uint8_t cellVis = currentVisibility_[
          std::size_t(site.position.y) * std::size_t(dims.x) + std::size_t(site.position.x)];
      if (friendly ? (cellVis == 0u) : (cellVis < 2u))
        continue;
    }
    // Exact Chaos.exe 0x49d120 / 0x494ab0 case 0x11 / [FXA_17]:
    // Spawn Effect Type 0x11 at (x*32+16, y*32+16, (z+1)*16) with SpritePrinter = TRANSPARENT (2),
    // LightSourceAffected = TRUE, LightSourceDiameter = 0.
    // SceneSession projects non-cell-projected entities at visit(z).anchorY + 16 for fineZ = z*16,
    // so fineZ = (z+1)*16 matches both Chaos.exe's depth layer and visit(z+1).anchorY via dy - 16.
    SceneEntitySource entity;
    entity.identity = {game::Family::missileEffect, 60000u + static_cast<std::uint32_t>(i), 1u};
    entity.type = 0x11u;
    entity.owner = -1;
    entity.requiresLightAdmission = false;
    entity.cell = {site.position.x, site.position.y,
                   std::clamp(site.position.z + 1, 0, dims.z - 1)};
    entity.fine = {site.position.x * 32 + 16, site.position.y * 32 + 16,
                   (site.position.z + 1) * 16};
    entity.effectDraw = SceneEffectDrawState{vis.printerKind, true, true, false, false};
    SceneLayerSource layer;
    layer.channel = 3;
    layer.kind = static_cast<int>(vis.printerKind);
    layer.lit = true;
    layer.priority = 7;
    layer.animation.resource = vis.resource;
    layer.animation.fixedFrame = step->frame;
    layer.animation.fixedFrameOffset =
        reconstruction::AnimationOffset{step->dx, step->dy - 16};
    entity.layers.push_back(std::move(layer));
    source.entities.push_back(std::move(entity));
  }
}

void EncounterScene::publish(SceneSourceSnapshot source,
                             const command_session::Continuation *stateOverride,
                             double visualTickOffset) {
  const auto &lightState = stateOverride ? *stateOverride : committed();
  if (!source.traversalViewport)
    source.traversalViewport = reconstruction::terrainTraversalViewport(manifest_.viewport);
  applyPowerPointTerrainAnimation(source, lightState);
  applyPowerPointChargeEffects(source, lightState);
  applyHermesVisual(source, lightState);
  applyBattlefieldSprites(source, lightState);
  attachPublishedLight(source, lightState);
  std::size_t lutActors = 0;
  std::size_t pfxActors = 0;
  for (const auto &entity : source.entities) {
    bool hasLut = false;
    bool hasPfx = false;
    for (const auto &layer : entity.layers) {
      if (layer.colorLut != render::ColorLutEffect::normal)
        hasLut = true;
      if (layer.printFxStep.has_value())
        hasPfx = true;
    }
    if (hasLut)
      ++lutActors;
    if (hasPfx)
      ++pfxActors;
  }
  lastColorLutActors_ = lutActors;
  lastPrintFxActors_ = pfxActors;
  const auto tick = source.tick;
  SceneFrameOptions frameOptions;
  if (tick > preparedTick_) {
    for (const auto &entity : source.entities) {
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
  const auto prepareStart = std::chrono::steady_clock::now();
  auto next = scene_->prepare(std::move(source), frameOptions);
  lastStepTiming_.prepareMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - prepareStart)
          .count();
  preparedTick_ = tick;
  redraw(std::move(next), stateOverride, visualTickOffset);
  tick_ = tick;
}

void EncounterScene::syncRoofCutLevel(const command_session::Continuation &state) {
  if (!scene_)
    return;
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 2 ||
      state.native.cells.size() !=
          std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z)) {
    return;
  }
  auto hasSolidAt = [&](int x, int y, int z) -> bool {
    if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
      return false;
    const auto &cell = state.native.cells[(std::size_t(z) * dims.y + y) * dims.x + x];
    return cell.kind != 0u;
  };
  bool underRoof = false;
  int cutBaseZ = dims.z;
  int firstRoofZ = dims.z;
  auto cam = scene_->camera();
  if (!state.world.creatures.empty()) {
    const auto &wiz = state.world.creatures[0].ai;
    if (wiz.active && wiz.health > 0) {
      cutBaseZ = wiz.position.z;
      const int camDist = std::max(std::abs(int(cam.column) - wiz.position.x),
                                   std::abs(int(cam.row) - wiz.position.y));
      if (camDist <= 14) {
        const int zMin = wiz.position.z + 2;
        const int zMax = std::min(dims.z - 1, wiz.position.z + 10);
        for (int rz = zMin; rz <= zMax && !underRoof; ++rz) {
          if (!hasSolidAt(wiz.position.x, wiz.position.y, rz))
            continue;
          int coveredCols = 0;
          for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
              if (hasSolidAt(wiz.position.x + dx, wiz.position.y + dy, rz) ||
                  hasSolidAt(wiz.position.x + dx, wiz.position.y + dy, rz - 1) ||
                  hasSolidAt(wiz.position.x + dx, wiz.position.y + dy, rz + 1)) {
                ++coveredCols;
              }
            }
          }
          if (coveredCols >= 6) {
            underRoof = true;
            firstRoofZ = rz;
          }
        }
      }
    }
  }
  autoRoofCutActive_ = underRoof;
  const std::uint32_t fullCut = static_cast<std::uint32_t>(dims.z);
  const int targetCutZ =
      autoRoofCutActive_ && !manualRoofRemoval_
          ? std::max(cutBaseZ + 1, firstRoofZ - (cam.view == 0u ? 1 : 0))
          : (cutBaseZ + (cam.view == 0u ? 1 : 2));
  const std::uint32_t desiredCut =
      (manualRoofRemoval_ || autoRoofCutActive_)
          ? static_cast<std::uint32_t>(std::clamp(targetCutZ, 1, dims.z))
          : fullCut;
  if (cam.cutLevel != desiredCut || cam.mode != 0u) {
    cam.cutLevel = desiredCut;
    cam.mode = 0u;
    scene_->setCamera(cam);
  }
}

void EncounterScene::setManualRoofRemoval(bool active) {
  if (manualRoofRemoval_ == active)
    return;
  manualRoofRemoval_ = active;
  publishState(committed());
}

void EncounterScene::applyHermesVisual(
    SceneSourceSnapshot &source, const command_session::Continuation &state) const {
  if (!hermesAnimData_ || hermesVisual_.phase == HermesVisualState::Phase::inactive)
    return;
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const int maxFineX = std::max(0, dims.x * 32 - 1);
  const int maxFineY = std::max(0, dims.y * 32 - 1);
  const int maxFineZ = std::max(0, dims.z * 16 - 1);
  const double alpha = std::clamp(lastInterpolationAlpha_, 0.0, 1.0);
  const int renderFineX = std::clamp(
      int(std::lround(double(hermesVisual_.prevFineX) +
                      (double(hermesVisual_.fineX) - double(hermesVisual_.prevFineX)) * alpha)),
      0, maxFineX);
  const int renderFineY = std::clamp(
      int(std::lround(double(hermesVisual_.prevFineY) +
                      (double(hermesVisual_.fineY) - double(hermesVisual_.prevFineY)) * alpha)),
      0, maxFineY);
  const int renderFineZ = std::clamp(
      int(std::lround(double(hermesVisual_.prevFineZ) +
                      (double(hermesVisual_.fineZ) - double(hermesVisual_.prevFineZ)) * alpha)),
      0, maxFineZ);
  const unsigned camView = scene_ ? (scene_->camera().view & 3u) : 0u;
  const unsigned dir = (hermesVisual_.worldFacing - 2u * camView) & 7u;
  const auto &dirAnim = hermesAnimData_->dirs[dir];
  const bool perched = hermesVisual_.phase == HermesVisualState::Phase::perched;
  if (dirAnim.flyFrames.empty())
    return;
  // When perched on the ground during dialogue, hold completely still on the single
  // Block 36 rest frame (matching Chaos.exe's paused dialogue frame — no continual flapping).
  // During active flight (swooping in or flying off after OK), play the 6-frame wingbeat.
  const std::uint32_t frameId =
      (perched && dirAnim.hasPerchedFrame)
          ? dirAnim.perchedFrame
          : dirAnim.flyFrames[hermesVisual_.animTicks % dirAnim.flyFrames.size()];

  const int cx = std::clamp(renderFineX / 32, 0, dims.x - 1);
  const int cy = std::clamp(renderFineY / 32, 0, dims.y - 1);
  const int cz = std::clamp(renderFineZ / 16, 0, dims.z - 1);

  SceneEntitySource entity;
  entity.identity = {game::Family::missileEffect, 60200u, 1u};
  entity.type = 27u; // CREATURE_27 (Hermes)
  entity.owner = 0;
  entity.health = 1000;
  entity.visible.fill(true);
  entity.requiresLightAdmission = false;
  entity.projectEffectFromCell = false;
  entity.cell = {cx, cy, cz};
  entity.fine = {renderFineX, renderFineY, renderFineZ};
  SceneLayerSource layer;
  layer.channel = 0;
  layer.kind = 0;
  layer.priority = 7;
  layer.lit = true;
  layer.emitGroundShadow = true;
  layer.shadowOffsetY = std::max(0, renderFineZ - hermesVisual_.groundFineZ);
  layer.animation.resource = hermesAnimData_->resource;
  layer.animation.fixedFrame = frameId;
  layer.animation.fixedFrameOffset =
      reconstruction::AnimationOffset{dirAnim.dx, dirAnim.dy - 16};
  entity.layers.push_back(std::move(layer));
  source.entities.push_back(std::move(entity));
}

void EncounterScene::spawnBodyPartGibs(
    const command_session::model::AutonomousCreature &creature,
    const command_session::model::Extent &dims, bool explosive) {
  if (bodyPartResources_.empty() || dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const unsigned type = creature.ai.type;
  auto speciesIt = bodyPartResources_.find(type);
  const auto offalIt = bodyPartResources_.find(creature.width >= 2u ? 24u : 25u);
  const auto blobIt = bodyPartResources_.find(26u);
  if (speciesIt == bodyPartResources_.end())
    speciesIt = (offalIt != bodyPartResources_.end()) ? offalIt : blobIt;
  if (speciesIt == bodyPartResources_.end())
    return;

  std::uint32_t rng =
      (creature.ai.slot * 2654435761u) ^ (committed().native.tick * 40503u) ^ 0x61b5u;
  auto nextU = [&]() -> std::uint32_t {
    rng = rng * 1664525u + 1013904223u;
    return rng;
  };
  auto randRange = [&](float lo, float hi) -> float {
    const float u = float((nextU() >> 8) & 0xffffu) / 65535.0f;
    return lo + (hi - lo) * u;
  };

  const unsigned speciesCount = explosive ? std::min(5u, speciesIt->second.partCount)
                                          : std::min(2u, speciesIt->second.partCount);
  const unsigned extraOffal = explosive ? 2u : 1u;
  const float baseX = float(creature.finePosition.x + 16);
  const float baseY = float(creature.finePosition.y + 16);
  const float groundZ = float(std::max(0, creature.finePosition.z));
  const float speedScale = explosive ? 1.0f : 0.55f;

  auto emitGib = [&](const BodyPartResource &res, unsigned partIdx) {
    if (res.partCount == 0u)
      return;
    if (bodyPartGibs_.size() >= 64u)
      bodyPartGibs_.erase(bodyPartGibs_.begin());
    const float angle = randRange(0.0f, 6.2831853f);
    const float horiz = randRange(2.5f, 7.5f) * speedScale;
    ActiveBodyPartGib gib;
    gib.slotId = nextBodyPartGibSlot_++;
    gib.resource = res.resource;
    gib.partIndex = partIdx % res.partCount;
    gib.x = baseX + randRange(-6.0f, 6.0f);
    gib.y = baseY + randRange(-6.0f, 6.0f);
    gib.z = groundZ + randRange(8.0f, 18.0f);
    gib.vx = std::cos(angle) * horiz;
    gib.vy = std::sin(angle) * horiz;
    gib.vz = randRange(5.5f, 11.5f) * speedScale;
    gib.groundZ = groundZ;
    bodyPartGibs_.push_back(std::move(gib));
  };

  const unsigned startPart = nextU() % std::max(1u, speciesIt->second.partCount);
  for (unsigned k = 0; k < speciesCount; ++k)
    emitGib(speciesIt->second, startPart + k);
  const auto extraIt = (type == 16u || type == 22u) && blobIt != bodyPartResources_.end()
                           ? blobIt
                           : offalIt;
  if (extraIt != bodyPartResources_.end()) {
    const unsigned oStart = nextU() % std::max(1u, extraIt->second.partCount);
    for (unsigned k = 0; k < extraOffal; ++k)
      emitGib(extraIt->second, oStart + k);
  }
}

void EncounterScene::advanceBodyPartGibs(const command_session::model::Extent &dims,
                                         std::uint32_t dt) {
  if (bodyPartGibs_.empty() || dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const float maxFx = float(std::max(1, dims.x * 32 - 2));
  const float maxFy = float(std::max(1, dims.y * 32 - 2));
  const float maxFz = float(std::max(1, dims.z * 16 - 2));
  const std::uint32_t steps = std::min<std::uint32_t>(dt, 8u);
  for (auto &gib : bodyPartGibs_) {
    for (std::uint32_t s = 0; s < steps; ++s) {
      ++gib.ageTicks;
      if (gib.settled)
        continue;
      gib.x = std::clamp(gib.x + gib.vx, 1.0f, maxFx);
      gib.y = std::clamp(gib.y + gib.vy, 1.0f, maxFy);
      gib.z += gib.vz;
      gib.vz -= 2.1f;
      if (gib.z <= gib.groundZ) {
        gib.z = gib.groundZ;
        if (gib.bounces < 1u && std::abs(gib.vz) > 3.5f) {
          gib.vz = -gib.vz * 0.36f;
          gib.vx *= 0.52f;
          gib.vy *= 0.52f;
          ++gib.bounces;
        } else {
          gib.vx = gib.vy = gib.vz = 0.0f;
          gib.settled = true;
        }
      } else if (gib.z > maxFz) {
        gib.z = maxFz;
        gib.vz = -std::abs(gib.vz) * 0.3f;
      }
    }
  }
}

void EncounterScene::triggerGroundOrderBeacon(game::Point cell) {
  ++totalGroundOrderBeaconsSpawned_;
  lastGroundOrderBeaconCell_ = cell;
  if (!selcurResource_)
    return;
  groundOrderBeacon_.active = true;
  groundOrderBeacon_.cell = cell;
  groundOrderBeacon_.ageTicks = 0u;
  groundOrderBeacon_.maxTicks = 18u;
}

void EncounterScene::setHoveredGroundTarget(std::optional<game::Point> cell) {
  if (hoveredGroundTarget_.has_value() == cell.has_value() &&
      (!cell || (hoveredGroundTarget_->x == cell->x && hoveredGroundTarget_->y == cell->y &&
                 hoveredGroundTarget_->z == cell->z))) {
    return;
  }
  hoveredGroundTarget_ = cell;
}

void EncounterScene::applyBattlefieldSprites(
    SceneSourceSnapshot &source, const command_session::Continuation &state) const {
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const bool hasVis =
      inWorldFogOfWar_ && currentVisibility_.size() == std::size_t(dims.x) * std::size_t(dims.y);
  auto cellVis = [&](int x, int y) -> std::uint8_t {
    if (!hasVis)
      return 2u;
    if (x < 0 || x >= dims.x || y < 0 || y >= dims.y)
      return 0u;
    return currentVisibility_[std::size_t(y) * std::size_t(dims.x) + std::size_t(x)];
  };
  const int maxFx = std::max(0, dims.x * 32 - 1);
  const int maxFy = std::max(0, dims.y * 32 - 1);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  const std::uint32_t tick = state.native.tick;

  // 1. Authentic Sprites/LordKing.spr spinning veterancy crowns over Lord/King creatures.
  if (lordKingVisual_) {
    const auto &lk = *lordKingVisual_;
    for (unsigned slot = 0; slot < state.world.creatures.size(); ++slot) {
      const auto &cr = state.world.creatures[slot];
      if (!cr.ai.active || cr.ai.health == 0 || slot >= state.generations.size() ||
          state.generations[slot] == 0u) {
        continue;
      }
      if (cr.ai.owner != 0 && cellVis(cr.ai.position.x, cr.ai.position.y) < 2u)
        continue;
      const auto prog = encounter::veterancy(state, {slot, state.generations[slot]});
      if (!prog || prog->rank == 0u)
        continue;
      const bool isKing = prog->rank >= 2u;
      const auto &frames = isKing ? lk.kingFrames : lk.lordFrames;
      const std::size_t loopStart = isKing ? lk.kingLoopStart : lk.lordLoopStart;
      if (frames.empty())
        continue;
      const std::size_t loopLen = std::max<std::size_t>(1u, frames.size() - loopStart);
      const std::uint32_t frame = frames[loopStart + ((tick / 2u + slot) % loopLen)];
      const int fx = std::clamp(cr.finePosition.x + 16, 0, maxFx);
      const int fy = std::clamp(cr.finePosition.y + 16, 0, maxFy);
      const int fz = std::clamp(cr.finePosition.z + int(cr.height) * 16 + 14, 0, maxFz);
      SceneEntitySource entity;
      entity.identity = {game::Family::missileEffect, 60300u + slot, 1u};
      entity.type = 0x30u;
      entity.owner = -1;
      entity.visible.fill(true);
      entity.requiresLightAdmission = false;
      entity.projectEffectFromCell = false;
      entity.cell = {std::clamp(cr.ai.position.x, 0, dims.x - 1),
                     std::clamp(cr.ai.position.y, 0, dims.y - 1),
                     std::clamp(cr.ai.position.z, 0, dims.z - 1)};
      entity.fine = {fx, fy, fz};
      SceneLayerSource layer;
      layer.channel = 0;
      layer.kind = 0;
      layer.priority = 7;
      layer.lit = false;
      layer.animation.resource = lk.resource;
      layer.animation.fixedFrame = frame;
      layer.animation.fixedFrameOffset = reconstruction::AnimationOffset{0, -16};
      entity.layers.push_back(std::move(layer));
      source.entities.push_back(std::move(entity));
    }
  }

  // 2. Authentic Sprites/flys.spr buzzing flies swarming over dead physical corpses.
  if (flysResource_) {
    const double t = double(tick);
    for (unsigned slot = 0; slot < state.world.creatures.size(); ++slot) {
      const auto &cr = state.world.creatures[slot];
      if (!cr.ai.active || cr.ai.health != 0 || cr.ai.physical == 0u ||
          cr.ai.type == 0u || cr.ai.type == 22u || cr.ai.type == 27u) {
        continue;
      }
      if (cellVis(cr.ai.position.x, cr.ai.position.y) == 0u)
        continue;
      const int cx = std::clamp(cr.ai.position.x, 0, dims.x - 1);
      const int cy = std::clamp(cr.ai.position.y, 0, dims.y - 1);
      const int cz = std::clamp(cr.ai.position.z, 0, dims.z - 1);
      for (unsigned k = 0; k < 3u; ++k) {
        const double phase = t * (0.31 + 0.07 * double(k)) + double(slot) * 1.9 + double(k) * 2.1;
        const int fx = std::clamp(
            cr.finePosition.x + 16 + int(std::lround(std::cos(phase) * 11.0)), 0, maxFx);
        const int fy = std::clamp(
            cr.finePosition.y + 16 + int(std::lround(std::sin(phase * 1.37) * 9.0)), 0, maxFy);
        const int fz = std::clamp(
            cr.finePosition.z + 18 + int(std::lround(std::sin(phase * 1.9) * 4.0)), 0, maxFz);
        SceneEntitySource entity;
        entity.identity = {game::Family::missileEffect, 60400u + slot * 4u + k, 1u};
        entity.type = 0x31u;
        entity.owner = -1;
        entity.visible.fill(true);
        entity.requiresLightAdmission = false;
        entity.projectEffectFromCell = false;
        entity.cell = {cx, cy, cz};
        entity.fine = {fx, fy, fz};
        SceneLayerSource layer;
        layer.channel = 0;
        layer.kind = 0;
        layer.priority = 7;
        layer.lit = true;
        layer.animation.resource = *flysResource_;
        layer.animation.fixedFrame = (tick + k + slot) % 3u;
        layer.animation.fixedFrameOffset = reconstruction::AnimationOffset{0, -16};
        entity.layers.push_back(std::move(layer));
        source.entities.push_back(std::move(entity));
      }
    }
  }

  // 3. Authentic Creatures/BodyParts/*.spr tumbling and settled gibs.
  for (std::size_t idx = 0; idx < bodyPartGibs_.size(); ++idx) {
    const auto &gib = bodyPartGibs_[idx];
    const int fx = std::clamp(int(std::lround(gib.x)), 0, maxFx);
    const int fy = std::clamp(int(std::lround(gib.y)), 0, maxFy);
    const int fz = std::clamp(int(std::lround(gib.z)), 0, maxFz);
    const int cx = std::clamp(fx / 32, 0, dims.x - 1);
    const int cy = std::clamp(fy / 32, 0, dims.y - 1);
    const int cz = std::clamp(int(std::lround(gib.groundZ)) / 16, 0, dims.z - 1);
    if (cellVis(cx, cy) == 0u)
      continue;
    const std::uint32_t frame =
        gib.settled ? (gib.partIndex * 9u + 8u)
                    : (gib.partIndex * 9u + ((gib.ageTicks + gib.partIndex) % 8u));
    SceneEntitySource entity;
    entity.identity = {game::Family::missileEffect, 61000u + (gib.slotId & 0x3ffu), 1u};
    entity.type = 0x32u;
    entity.owner = -1;
    entity.health = 100;
    entity.visible.fill(true);
    entity.requiresLightAdmission = false;
    entity.projectEffectFromCell = false;
    entity.cell = {cx, cy, cz};
    entity.fine = {fx, fy, fz};
    SceneLayerSource layer;
    layer.channel = 0;
    layer.kind = 0;
    layer.priority = gib.settled ? 2 : 7;
    layer.lit = true;
    if (!gib.settled) {
      layer.emitGroundShadow = true;
      layer.shadowOffsetY = std::max(0, fz - int(std::lround(gib.groundZ)));
    }
    layer.animation.resource = gib.resource;
    layer.animation.fixedFrame = frame;
    layer.animation.fixedFrameOffset = reconstruction::AnimationOffset{0, -16};
    entity.layers.push_back(std::move(layer));
    source.entities.push_back(std::move(entity));
  }

  // 4. Authentic Sprites/selcur.spr animated ground order beacon & ground-spell aim preview.
  if (selcurResource_) {
    auto emitSelcur = [&](std::uint32_t slotId, game::Point cell, std::uint32_t frame) {
      const int cx = std::clamp(cell.x, 0, dims.x - 1);
      const int cy = std::clamp(cell.y, 0, dims.y - 1);
      const int cz = std::clamp(cell.z, 0, dims.z - 1);
      if (cellVis(cx, cy) == 0u)
        return;
      SceneEntitySource entity;
      entity.identity = {game::Family::missileEffect, slotId, 1u};
      entity.type = 0x33u;
      entity.owner = -1;
      entity.visible.fill(true);
      entity.requiresLightAdmission = false;
      entity.projectEffectFromCell = false;
      entity.cell = {cx, cy, cz};
      entity.fine = {cx * 32 + 16, cy * 32 + 16, std::clamp(cz * 16 + 4, 0, maxFz)};
      SceneLayerSource layer;
      layer.channel = 0;
      layer.kind = 0;
      layer.priority = 7;
      layer.lit = false;
      layer.animation.resource = *selcurResource_;
      layer.animation.fixedFrame = frame;
      layer.animation.fixedFrameOffset = reconstruction::AnimationOffset{0, -16};
      entity.layers.push_back(std::move(layer));
      source.entities.push_back(std::move(entity));
    };
    if (groundOrderBeacon_.active) {
      emitSelcur(60210u, groundOrderBeacon_.cell, groundOrderBeacon_.ageTicks % 14u);
    }
    if (hoveredGroundTarget_) {
      emitSelcur(60211u, *hoveredGroundTarget_, (tick / 2u) % 14u);
    }
  }
}

void EncounterScene::stepHermesVisual(const command_session::model::Extent &dims) {
  if (hermesVisual_.phase == HermesVisualState::Phase::inactive)
    return;
  hermesVisual_.prevFineX = hermesVisual_.fineX;
  hermesVisual_.prevFineY = hermesVisual_.fineY;
  hermesVisual_.prevFineZ = hermesVisual_.fineZ;
  ++hermesVisual_.animTicks;
  const int maxFineX = std::max(0, dims.x * 32 - 1);
  const int maxFineY = std::max(0, dims.y * 32 - 1);
  const int maxFineZ = std::max(0, dims.z * 16 - 16);
  const int departTopZ = std::min(maxFineZ, hermesVisual_.groundFineZ + 176);
  switch (hermesVisual_.phase) {
  case HermesVisualState::Phase::descending: {
    // Swoop diagonally from the upper sky directly down onto the ground tile.
    auto approach = [](int cur, int tgt, int step) {
      if (cur < tgt)
        return std::min(tgt, cur + step);
      if (cur > tgt)
        return std::max(tgt, cur - step);
      return tgt;
    };
    hermesVisual_.fineX = approach(hermesVisual_.fineX, hermesVisual_.targetFineX, 8);
    hermesVisual_.fineY = approach(hermesVisual_.fineY, hermesVisual_.targetFineY, 6);
    hermesVisual_.fineZ = approach(hermesVisual_.fineZ, hermesVisual_.groundFineZ, 9);
    if (hermesVisual_.fineX == hermesVisual_.targetFineX &&
        hermesVisual_.fineY == hermesVisual_.targetFineY &&
        hermesVisual_.fineZ <= hermesVisual_.groundFineZ) {
      hermesVisual_.fineZ = hermesVisual_.groundFineZ;
      hermesVisual_.worldFacing = 5u; // Perched facing camera/player (Chaos.exe 0x56781b)
      hermesVisual_.phase = HermesVisualState::Phase::perched;
    }
    break;
  }
  case HermesVisualState::Phase::perched:
    // Landed squarely on the ground/pedestal (zero mid-air hovering or bobbing).
    hermesVisual_.fineX = hermesVisual_.targetFineX;
    hermesVisual_.fineY = hermesVisual_.targetFineY;
    hermesVisual_.fineZ = hermesVisual_.groundFineZ;
    break;
  case HermesVisualState::Phase::departing:
    // Authentic Chaos.exe 0x5683ac..0x56858d post-dialogue takeoff:
    // beat wings and fly diagonally up and away into the sky until off-screen.
    ++hermesVisual_.departTicks;
    hermesVisual_.worldFacing = 1u; // Flying away toward NE sky
    hermesVisual_.fineX = std::clamp(hermesVisual_.fineX + 10, 0, maxFineX);
    hermesVisual_.fineY = std::clamp(hermesVisual_.fineY - 8, 0, maxFineY);
    hermesVisual_.fineZ = std::min(maxFineZ, hermesVisual_.fineZ + 7);
    if (hermesVisual_.fineZ >= departTopZ || hermesVisual_.departTicks >= 30u)
      hermesVisual_.phase = HermesVisualState::Phase::inactive;
    break;
  case HermesVisualState::Phase::inactive:
    break;
  }
}

void EncounterScene::stepDialogueVisualsOnly() {
  if (!hasActiveHermesVisual())
    return;
  const auto &c = committed();
  stepHermesVisual(c.world.dimensions);
  publishState(c, 1.0);
}

void EncounterScene::applyDialogueFocus(const encounter::MissionDialogueRecord &dlg) {
  if (dialogueFocus_.active && dialogueFocus_.eventId == dlg.eventId)
    return;
  const auto &c = committed();
  const auto dims = c.world.dimensions;
  std::optional<game::Point> targetCell;
  if (dlg.action.resolvedLocation && mission_) {
    const auto arena =
        mission_->config().coordTransform.toArena(*dlg.action.resolvedLocation, dims.z);
    targetCell = game::Point{arena.x, arena.y, arena.z};
  } else if (!dlg.action.speakingCharacter.empty() && mission_) {
    if (const auto *act = mission_->findActor(dlg.action.speakingCharacter)) {
      if (act->slot < c.world.creatures.size() && c.world.creatures[act->slot].ai.active) {
        const auto p = c.world.creatures[act->slot].ai.position;
        targetCell = game::Point{p.x, p.y, p.z};
      }
    }
  }
  if (!dialogueFocus_.active && scene_) {
    dialogueFocus_.savedCamera = scene_->camera();
    dialogueFocus_.hasSavedCamera = true;
  }
  dialogueFocus_.active = true;
  dialogueFocus_.eventId = dlg.eventId;
  dialogueFocus_.illuminate = dlg.action.illuminate;
  dialogueFocus_.dontScrollBack = dlg.action.dontScrollBack;
  dialogueFocus_.speakerName =
      dlg.action.speakerName.empty() ? dlg.action.speakingCharacter : dlg.action.speakerName;
  const std::string lowerSpeaker = [&] {
    std::string s = dialogueFocus_.speakerName;
    for (char &ch : s)
      ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
  }();
  const bool speakerIsHermes =
      (lowerSpeaker.find("hermes") != std::string::npos) || dlg.action.hermesAtCharacter;
  dialogueFocus_.isHermes = speakerIsHermes && !dlg.action.disembodied;
  dialogueFocus_.hermesWait = dlg.action.hermesWait;
  if (targetCell && dims.x > 0 && dims.y > 0) {
    dialogueFocus_.speakerCell = {
        std::clamp(targetCell->x, 0, dims.x - 1),
        std::clamp(targetCell->y, 0, dims.y - 1),
        std::clamp(targetCell->z, 0, std::max(0, dims.z - 1))};
    centerCameraOnCell(dialogueFocus_.speakerCell);
  } else if (!c.world.creatures.empty()) {
    const auto p = c.world.creatures[0].ai.position;
    dialogueFocus_.speakerCell = {p.x, p.y, p.z};
  }
  if (dialogueFocus_.isHermes && hermesAnimData_) {
    const int maxFineX = std::max(0, dims.x * 32 - 1);
    const int maxFineY = std::max(0, dims.y * 32 - 1);
    const int maxFineZ = std::max(0, dims.z * 16 - 16);
    const int tgtX = std::clamp(dialogueFocus_.speakerCell.x * 32 + 16, 0, maxFineX);
    const int tgtY = std::clamp(dialogueFocus_.speakerCell.y * 32 + 16, 0, maxFineY);
    const int groundZ = std::clamp(dialogueFocus_.speakerCell.z * 16, 0, maxFineZ);
    const int skyZ = std::clamp(groundZ + 108, groundZ, maxFineZ);
    const bool alreadyNearTarget =
        hermesVisual_.phase != HermesVisualState::Phase::inactive &&
        std::max(std::abs(hermesVisual_.targetCell.x - dialogueFocus_.speakerCell.x),
                 std::abs(hermesVisual_.targetCell.y - dialogueFocus_.speakerCell.y)) <= 2;
    hermesVisual_.targetCell = dialogueFocus_.speakerCell;
    hermesVisual_.targetFineX = tgtX;
    hermesVisual_.targetFineY = tgtY;
    hermesVisual_.groundFineZ = groundZ;
    hermesVisual_.departTicks = 0u;
    hermesVisual_.waitAfterDismiss = dlg.action.hermesWait;
    if (alreadyNearTarget) {
      if (hermesVisual_.phase == HermesVisualState::Phase::departing) {
        hermesVisual_.phase = HermesVisualState::Phase::descending;
        hermesVisual_.worldFacing = 3u;
      } else if (hermesVisual_.phase == HermesVisualState::Phase::perched) {
        hermesVisual_.fineX = tgtX;
        hermesVisual_.fineY = tgtY;
        hermesVisual_.fineZ = groundZ;
        hermesVisual_.prevFineX = tgtX;
        hermesVisual_.prevFineY = tgtY;
        hermesVisual_.prevFineZ = groundZ;
        hermesVisual_.worldFacing = 5u;
      }
    } else {
      hermesVisual_.phase = HermesVisualState::Phase::descending;
      hermesVisual_.fineX = std::clamp(tgtX - 96, 0, maxFineX);
      hermesVisual_.fineY = std::clamp(tgtY - 72, 0, maxFineY);
      hermesVisual_.fineZ = skyZ;
      hermesVisual_.prevFineX = hermesVisual_.fineX;
      hermesVisual_.prevFineY = hermesVisual_.fineY;
      hermesVisual_.prevFineZ = hermesVisual_.fineZ;
      hermesVisual_.worldFacing = 3u; // Swooping in from NW toward target
    }
  } else if (hermesVisual_.phase != HermesVisualState::Phase::inactive &&
             hermesVisual_.phase != HermesVisualState::Phase::departing) {
    hermesVisual_.phase = HermesVisualState::Phase::departing;
    hermesVisual_.departTicks = 0u;
    hermesVisual_.waitAfterDismiss = false;
  }
  // Force PE32 light grid refresh so Illuminate = True lights up SpeechLocation immediately.
  if (dialogueFocus_.illuminate)
    pe32LightSeeded_ = false;
  publishState(c);
}

void EncounterScene::showOpeningHermesDialogue() {
  if (!hermesAnimData_)
    return;
  const auto &c = committed();
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 || c.world.creatures.empty())
    return;
  const auto wizPos = c.world.creatures[0].ai.position;
  // Perch Hermes landed on the ground immediately beside Cornelius so clicking OK
  // makes him lift off and fly away cleanly in view of the player.
  const game::Point perchCell{
      std::clamp(wizPos.x + 1, 0, dims.x - 1),
      std::clamp(wizPos.y + 1, 0, dims.y - 1),
      std::clamp(wizPos.z, 0, dims.z - 1)};
  dialogueFocus_ = {};
  dialogueFocus_.active = true;
  dialogueFocus_.isHermes = true;
  dialogueFocus_.speakerName = "Hermes";
  dialogueFocus_.speakerCell = perchCell;
  dialogueFocus_.dontScrollBack = true;

  const int maxFineX = std::max(0, dims.x * 32 - 1);
  const int maxFineY = std::max(0, dims.y * 32 - 1);
  const int maxFineZ = std::max(0, dims.z * 16 - 16);
  const int tgtX = std::clamp(perchCell.x * 32 + 16, 0, maxFineX);
  const int tgtY = std::clamp(perchCell.y * 32 + 16, 0, maxFineY);
  const int groundZ = std::clamp(perchCell.z * 16, 0, maxFineZ);
  hermesVisual_.targetCell = perchCell;
  hermesVisual_.targetFineX = tgtX;
  hermesVisual_.targetFineY = tgtY;
  hermesVisual_.groundFineZ = groundZ;
  hermesVisual_.fineX = tgtX;
  hermesVisual_.fineY = tgtY;
  hermesVisual_.fineZ = groundZ;
  hermesVisual_.prevFineX = tgtX;
  hermesVisual_.prevFineY = tgtY;
  hermesVisual_.prevFineZ = groundZ;
  hermesVisual_.worldFacing = 5u;
  hermesVisual_.departTicks = 0u;
  hermesVisual_.waitAfterDismiss = false;
  hermesVisual_.phase = HermesVisualState::Phase::perched;
  publishState(c);
}

void EncounterScene::clearDialogueFocus(bool allowRestoreCamera) {
  if (!dialogueFocus_.active)
    return;
  const bool restoreCam =
      allowRestoreCamera && dialogueFocus_.hasSavedCamera && !dialogueFocus_.dontScrollBack;
  const auto saved = dialogueFocus_.savedCamera;
  const bool wasIlluminated = dialogueFocus_.illuminate;
  dialogueFocus_ = {};
  if (hermesVisual_.phase != HermesVisualState::Phase::inactive) {
    if (hermesVisual_.waitAfterDismiss) {
      hermesVisual_.fineX = hermesVisual_.targetFineX;
      hermesVisual_.fineY = hermesVisual_.targetFineY;
      hermesVisual_.fineZ = hermesVisual_.groundFineZ;
      hermesVisual_.worldFacing = 5u;
      hermesVisual_.phase = HermesVisualState::Phase::perched;
    } else {
      hermesVisual_.phase = HermesVisualState::Phase::departing;
      hermesVisual_.departTicks = 0u;
      hermesVisual_.worldFacing = 1u;
    }
  }
  if (wasIlluminated)
    pe32LightSeeded_ = false;
  if (restoreCam && scene_) {
    scene_->setCamera(saved);
  }
  publishState(committed());
}

void EncounterScene::publishState(const command_session::Continuation &state,
                                  double interpolationAlpha) {
  const double alpha = std::clamp(interpolationAlpha, 0.0, 1.0);
  lastInterpolationAlpha_ = alpha;
  syncRoofCutLevel(state);
  updateMinimapVisibility(state);
  updatePrintFxTracker(state);
  const unsigned view = scene_->camera().view & 3u;
  auto activeBindings = bindings_;
  activeBindings.crocodileViewZero = bindings_.crocodileViewZero && view == 0;
  activeBindings.interpolationAlpha = alpha;
  if (alpha < 0.9999)
    activeBindings.previousFinePositions = previousFinePositions_;
  else
    activeBindings.previousFinePositions.clear();
  activeBindings.activePrintFxSteps.clear();
  if (activeBindings.enableStatusPrintFx) {
    for (const auto &[id, playback] : activePrintFx_) {
      if (const auto *step = render::currentPrintFxStep(playback, printFxCatalog_))
        activeBindings.activePrintFxSteps[id] = *step;
    }
  }
  if (inWorldFogOfWar_ && !currentVisibility_.empty())
    activeBindings.visibilityMask = currentVisibility_;
  else
    activeBindings.visibilityMask.clear();
  populateWizardDeathBindings(activeBindings);
  populateTransientEffectBindings(activeBindings, state);
  publish(nativeSceneSnapshot(state, activeBindings, epoch_, ++revision_, view), &state,
          alpha - 1.0);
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
  auto activeBindings = bindings_;
  activeBindings.crocodileViewZero = bindings_.crocodileViewZero && view == 0;
  activeBindings.interpolationAlpha = 1.0;
  activeBindings.previousFinePositions.clear();
  activeBindings.activePrintFxSteps.clear();
  if (inWorldFogOfWar_ && !currentVisibility_.empty())
    activeBindings.visibilityMask = currentVisibility_;
  else
    activeBindings.visibilityMask.clear();
  populateWizardDeathBindings(activeBindings);
  populateTransientEffectBindings(activeBindings, state);
  auto snapshot = nativeSceneSnapshot(state, activeBindings, epoch_, ++revision_, view);
  if (!snapshot.traversalViewport)
    snapshot.traversalViewport = reconstruction::terrainTraversalViewport(manifest_.viewport);
  applyPowerPointTerrainAnimation(snapshot, state);
  applyPowerPointChargeEffects(snapshot, state);
  attachPublishedLight(snapshot, state);
  SceneFrameOptions frameOptions;
  if (snapshot.tick > preparedTick_) {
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
  out.portals = mission_->portals();
  out.doors = mission_->doors().doors();
  out.doorEventHistory = mission_->doorEventHistory();
  out.totalExperience = mission_->totalExperience();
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

game::CommitResult EncounterScene::saveMissionCheckpoint(const std::filesystem::path &path) const {
  if (!mission_)
    throw std::invalid_argument("EncounterScene is not running a scripted campaign mission");
  return encounter::writeMissionCheckpointFile(path, mission_->exportCheckpointBytes());
}

std::optional<BattleStatus> EncounterScene::battle() const {
  const auto &c = committed();
  if (!c.native.wizards || !c.world.human[0])
    return {};
  const auto &w = *c.native.wizards;
  const auto &campaign = simulation_.worldView().state().campaign;
  const bool realmBattle = encounter::isRealmBattle(campaign);
  const unsigned wizardCount = unsigned(w.controllers.size());
  const unsigned defaultEnemyWizard = realmBattle ? 1u : 3u;
  const bool plannerOwnerValid =
      c.native.ownerPlanner &&
      c.native.ownerPlanner->owner < wizardCount &&
      c.native.ownerPlanner->owner < c.world.human.size() &&
      !c.world.human[c.native.ownerPlanner->owner];
  if (!w.mixed || !plannerOwnerValid ||
      !c.native.worldSummonGenerations || (c.native.ownerSources && !w.strategic.enabled) ||
      c.world.localOwner != 0 || wizardCount < 2u || wizardCount > 8u ||
      w.controllers.at(0).actor != 0 ||
      (!realmBattle && w.controllers.at(1).actor != defaultEnemyWizard) ||
      w.controllers[0].active)
    throw std::invalid_argument("Expected a human versus AI battle");
  const auto health = [&](unsigned i) {
    const auto &a = c.world.creatures.at(i).ai;
    return a.active ? unsigned(a.health) : 0u;
  };
  const auto teamOf = [&](unsigned owner) -> unsigned {
    if (encounterProfile_ && owner < encounterProfile_->wizardTeams.size())
      return encounterProfile_->wizardTeams[owner];
    if (owner < 8u && c.world.relation[0][owner] != 0)
      return 0u;
    return owner;
  };
  const unsigned localTeam = teamOf(0u);
  unsigned enemyWizard = defaultEnemyWizard;
  if (realmBattle) {
    bool foundLivingEnemy = false;
    bool foundAnyEnemy = false;
    for (unsigned idx = 1u; idx < wizardCount; ++idx) {
      const unsigned actorSlot = w.controllers[idx].actor;
      if (actorSlot >= c.world.creatures.size())
        continue;
      if (teamOf(idx) == localTeam)
        continue;
      if (!foundAnyEnemy) {
        enemyWizard = actorSlot;
        foundAnyEnemy = true;
      }
      if (health(actorSlot) > 0u) {
        enemyWizard = actorSlot;
        foundLivingEnemy = true;
        break;
      }
    }
    (void)foundLivingEnemy;
  }
  const auto outcome = encounter::evaluateBattleOutcome(c, 0);
  const auto result = [&]() {
    if (mission_) {
      switch (mission_->outcome()) {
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
      if (outcome.result == encounter::BattleResult::victory)
        return BattleResult::victory;
      if (outcome.result == encounter::BattleResult::defeat ||
          outcome.result == encounter::BattleResult::draw)
        return BattleResult::defeat;
      return BattleResult::playing;
    }
    return !health(0) ? BattleResult::defeat :
           !health(enemyWizard) ? BattleResult::victory : BattleResult::playing;
  }();
  BattleStatus status{};
  status.talismanAssignments.fill(-1);
  status.result = result;
  status.wizard = {game::Family::creature, 0, c.generations.at(0)};
  status.health = health(0);
  status.enemyHealth = health(enemyWizard);
  status.mana = w.admission.resource.at(0) / 256u;
  status.maximumMana = w.controllers[0].maximumMana;
  status.summonCost = w.admission.spells.at(17).cost;
  status.cureCost = w.admission.spells.at(41).cost;
  status.sphereCost = w.admission.spells.at(73).cost;
  status.enemyWizardSlot = enemyWizard;
  status.livingWizards = outcome.livingWizards;
  status.survivingFactions = outcome.survivingFactions;
  status.winningOwner = outcome.winningOwner;
  status.wizards.reserve(wizardCount);
  for (unsigned idx = 0u; idx < wizardCount; ++idx) {
    const auto &ctrl = w.controllers[idx];
    const unsigned actorSlot = ctrl.actor;
    BattleWizardSummary ws;
    ws.slot = actorSlot;
    ws.team = teamOf(idx);
    ws.human = idx < c.world.human.size() ? c.world.human[idx] : (idx == 0u);
    if (actorSlot < c.world.creatures.size()) {
      const auto &ai = c.world.creatures[actorSlot].ai;
      ws.alive = ai.active && ai.health > 0;
      ws.health = ws.alive ? unsigned(ai.health) : 0u;
      ws.maxHealth = std::max(1u, unsigned(ai.maximumHealth));
    }
    if (idx < w.admission.resource.size())
      ws.mana = w.admission.resource[idx] / 256u;
    if (encounterProfile_ && idx < encounterProfile_->allWizardNames.size() &&
        !encounterProfile_->allWizardNames[idx].empty()) {
      ws.name = encounterProfile_->allWizardNames[idx];
    } else if (encounterProfile_ && idx < 2u && !encounterProfile_->wizardNames[idx].empty()) {
      ws.name = encounterProfile_->wizardNames[idx];
    } else {
      ws.name = idx == 0u ? std::string("Player Wizard")
                          : ("Wizard " + std::to_string(idx + 1u));
    }
    status.wizards.push_back(std::move(ws));
  }
  status.interruptions = w.interruptions;
  status.terrainEdits = w.terrainEdits;
  status.subversions = w.subversions;
  status.teleports = w.teleports;
  status.dispels = w.dispels;
  status.itemsCollected = w.strategic.itemsCollected;
  const auto &ctrl0 = w.controllers[0];
  status.spellbookEnabled = ctrl0.spellbook.enabled || !w.spellMeta.empty();
  status.alignmentBalance = ctrl0.spellbook.alignmentBalance;
  status.controlLimit = ctrl0.spellbook.enabled ? ctrl0.spellbook.controlLimit : 0u;
  status.talismanCounts = ctrl0.spellbook.talismanCounts;
  status.ingredients = ctrl0.spellbook.ingredients;
  status.talismanAssignments = ctrl0.spellbook.assignments;
  if (ctrl0.pendingCast) {
    const auto &pc = *ctrl0.pendingCast;
    status.pendingCast = BattlePendingCast{
        pc.spell, pc.remainingTicks, pc.totalTicks, spellName(pc.spell)};
  }
  const unsigned regenRate =
      w.economy.originalRules ? w.economy.manaRecovery : w.regenerationRate;
  const unsigned regenPeriod = std::max(
      1u, w.economy.originalRules ? w.economy.manaRecoveryDelay : w.regenerationPeriod);
  if (realmBattle && encounterProfile_) {
    status.roster = true;
    status.faunCost = w.admission.spells.at(19).cost;
    status.bloodLustCost = w.admission.spells.at(42).cost;
    status.realmLabel = encounterProfile_->realmLabel;
    for (unsigned sp : encounter::allCreatureSpecies()) {
      if (ctrl0.learned[sp]) {
        status.summonSpells.push_back(
            {sp, w.admission.spells.at(sp).cost, encounter::creatureName(sp)});
      }
    }
    if (status.spellbookEnabled) {
      for (unsigned sp = 1; sp < ctrl0.learned.size(); ++sp) {
        if (!ctrl0.learned[sp] || !command_session::isWizardSpell(sp))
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
    const auto wizPos = c.world.creatures.at(0).ai.position;
    int bestDist = 1 << 30;
    for (const auto &site : encounter::realmPowerSites(c, *encounterProfile_)) {
      BattlePower bp{{site.position.x, site.position.y, site.position.z},
                     site.player, site.enemy,
                     regenRate, regenPeriod, nextPulse,
                     site.controllingOwner, site.contested};
      const int dist = std::abs(site.position.x - wizPos.x) +
                       std::abs(site.position.y - wizPos.y);
      if (dist < bestDist) {
        bestDist = dist;
        status.power = bp;
      }
      status.realmPowerSites.push_back(bp);
    }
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
      const auto dlg = mission_->pendingDialogue();
      bool allowTutorialCast = false;
      if (dlg && !dlg->action.tutorialCommand.empty()) {
        std::string cmdUpper = dlg->action.tutorialCommand;
        for (char &ch : cmdUpper)
          ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        if (cmdUpper == "SPELL_CAST" &&
            (!dlg->action.tutorialSpell || *dlg->action.tutorialSpell == static_cast<std::int32_t>(spell))) {
          allowTutorialCast = acknowledgeMissionDialogue(dlg->eventId);
        }
      }
      if (!allowTutorialCast)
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
      const auto dlg = mission_->pendingDialogue();
      bool allowTutorialCast = false;
      if (dlg && !dlg->action.tutorialCommand.empty()) {
        std::string cmdUpper = dlg->action.tutorialCommand;
        for (char &ch : cmdUpper)
          ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        if (cmdUpper == "SPELL_CAST" &&
            (!dlg->action.tutorialSpell || *dlg->action.tutorialSpell == static_cast<std::int32_t>(spell))) {
          allowTutorialCast = acknowledgeMissionDialogue(dlg->eventId);
        }
      }
      if (!allowTutorialCast)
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

void EncounterScene::castAtGround(SceneIdentity wizard, unsigned spell, int x, int y) {
  const auto point = pickedStand(x, y);
  if (!point)
    throw std::invalid_argument("Click on valid terrain to cast this spell");
  castAtCell(wizard, spell, *point);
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

void EncounterScene::stepDeathEffectsOnly() {
  if (!hasActiveDeathEffects())
    return;
  ++deathFinaleTicks_;
  const auto &state = committed();
  advanceWizardDeathEffects(state.world.dimensions, 1u);
  advanceTransientEffects(1u);
  if (pe32Particles_)
    (void)pe32Particles_->stepTick();
}

void EncounterScene::renderInterpolated(double alpha) {
  const auto renderTotalStart = std::chrono::steady_clock::now();
  const auto &c = committed();
  publishState(c, alpha);
  lastStepTiming_.tick = tick_;
  lastStepTiming_.totalMs =
      lastStepTiming_.simulationMs +
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - renderTotalStart)
          .count();
}

void EncounterScene::pan(int horizontal, int vertical) {
  auto camera = scene_->camera();
  const auto &map = scene_->map().map();
  reconstruction::scrollTerrainCamera(camera, map.width, map.height,
                                      horizontal, vertical);
  scene_->setCamera(camera);
  redraw(scene_->recompose());
  tick_ = preparedTick_;
}

void EncounterScene::centerCameraOnCell(game::Point cell) {
  auto camera = scene_->camera();
  const auto &map = scene_->map().map();
  const int cx = std::clamp(cell.x, 0, std::max(0, int(map.width) - 1));
  const int cy = std::clamp(cell.y, 0, std::max(0, int(map.height) - 1));
  const int cz = std::clamp(cell.z, 0, std::max(0, int(map.layers) - 1));
  reconstruction::setTerrainCameraCellPosition(camera, map.width, map.height, map.layers, cx, cy, cz);
  scene_->setCamera(camera);
  redraw(scene_->recompose());
  tick_ = preparedTick_;
}

void EncounterScene::rotateCamera(bool clockwise) {
  auto camera = scene_->camera();
  camera.view = (camera.view + (clockwise ? 1u : 3u)) & 3u;
  scene_->setCamera(camera);
  publishState(committed());
}

void EncounterScene::setCamera(const reconstruction::TerrainCamera &camera) {
  scene_->setCamera(camera);
  publishState(committed());
}

game::Bytes EncounterScene::encodeReplaySnapshot() const {
  if (mission_)
    return mission_->exportCheckpointBytes();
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
  trackedCreatureProjectiles_.clear();
  wizardDeathEffects_.clear();
  wizardDeathFireworks_.clear();
  nextWizardDeathSlot_ = 1u;
  deathFinaleTicks_ = 0u;
  bloodSplatters_.clear();
  bodyPartGibs_.clear();
  nextBodyPartGibSlot_ = 1u;
  groundOrderBeacon_ = {};
  hoveredGroundTarget_.reset();
  pendingDestructibleTargets_.clear();
  pendingDoorTargets_.clear();
  previousFinePositions_.clear();
  cachedFowValid_ = false;
  pe32LightSeeded_ = false;
  lastPlayerLightCell_.reset();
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
  updateMinimapVisibility(updated);
  publishState(updated);
  return true;
}

game::CommitResult EncounterScene::save(const std::filesystem::path &path) const {
  if (mission_)
    return saveMissionCheckpoint(path);
  return game::writeSnapshot(path, world().state());
}

bool EncounterScene::selectable(SceneIdentity identity) const {
  const auto &state = committed();
  if (mission_)
    return liveCreatureInSlots(mission_->session().slots(), state, identity) != nullptr;
  return liveCreature(simulation_.worldView(), state, identity) != nullptr;
}

std::optional<EncounterOrders> EncounterScene::ordersFor(SceneIdentity identity) const {
  const auto &state = committed();
  const auto *actor = mission_ ? liveCreatureInSlots(mission_->session().slots(), state, identity)
                               : liveCreature(simulation_.worldView(), state, identity);
  if (!actor || state.native.tick != tick_)
    return {};

  const auto describe = [&](unsigned kind, command_session::model::Cell cell,
                            int target) -> std::optional<EncounterOrderTarget> {
    if (kind == 2)
      return game::Point{cell.x, cell.y, cell.z};
    if (kind == 3 && target >= 0 && std::size_t(target) < state.generations.size()) {
      const game::Handle handle{unsigned(target), state.generations.at(target)};
      if (mission_) {
        const auto &slots = mission_->session().slots();
        if (handle.slot < slots.size() && slots[handle.slot].entity &&
            slots[handle.slot].generation == handle.generation &&
            slots[handle.slot].entity->family == game::Family::creature) {
          return SceneIdentity{game::Family::creature, handle.slot, handle.generation};
        }
      } else if (const auto *entity = simulation_.worldView().find(handle);
                 entity && entity->family == game::Family::creature) {
        return SceneIdentity{entity->family, handle.slot, handle.generation};
      }
    }
    return {};
  };

  EncounterOrders result;
  const auto &ai = actor->ai;
  result.active = describe(ai.pending, actor->destination, ai.target);
  result.pending = result.active.has_value();
  if (!result.pending)
    result.active = describe(ai.behavior, actor->destination, ai.target);

  const auto &execution = state.execution.at(identity.slot);
  const auto &queue = execution.orders;
  if (execution.follow >= 0) {
    const auto slot = unsigned(execution.follow);
    SceneIdentity ward{game::Family::creature, slot, state.generations.at(slot)};
    if (selectable(ward))
      result.guard = ward;
  }
  result.patrol = queue.size() == 2 && queue.front().kind == 2 && queue.back().kind == 2 &&
                  (execution.queuedFlag || queue.front().repeat);
  const auto current = std::find_if(queue.begin(), queue.end(), [&](const auto &order) {
    return execution.orderCursor == order.serial;
  });
  // The cursor names the active queue record, which is displayed above.
  for (auto next = current == queue.end() ? queue.begin() : std::next(current);
       next != queue.end(); ++next) {
    if (const auto order = describe(next->kind, next->destination, next->target))
      result.queued.push_back(*order);
  }
  return result;
}

std::optional<game::Point> EncounterScene::requestMove(SceneIdentity identity,
                                                        int x, int y) {
  const auto point = pickedStand(x, y);
  if (!point || !selectable(identity))
    return {};
  clearDestructibleTargets({identity});
  if (mission_) {
    if (!mission_->movePlayerGroup({{identity.slot, identity.generation}}, *point,
                                   encounter::Formation::line, false, false))
      return {};
    triggerGroundOrderBeacon(*point);
    return point;
  }
  if (!encounter::moveGroup(simulation_, *profile_, {{identity.slot, identity.generation}},
                            *point, encounter::Formation::line, false, false))
    return {};
  current_.reset();
  triggerGroundOrderBeacon(*point);
  return point;
}

std::optional<game::Point> EncounterScene::pickedStand(int x, int y) const {
  if (x < manifest_.viewport.left || x >= manifest_.viewport.right ||
      y < manifest_.viewport.top || y >= manifest_.viewport.bottom)
    return {};
  const auto &state = committed();
  if (state.native.tick != tick_)
    return {};
  const auto pick = scene_->pickGround(frame_, x, y).ground;
  if (!pick)
    return {};
  const auto d = state.world.dimensions;
  game::Point cell{int(pick->column), int(pick->row), int(pick->layer)};
  const auto index = (std::size_t(cell.z) * d.y + cell.y) * d.x + cell.x;
  // A full-height terrain tile supports a stand one cell above the hit.
  if (profile_->terrain.at(state.native.cells.at(index).kind).classification_94 == 16)
    ++cell.z;
  return cell;
}

bool EncounterScene::requestAttack(SceneIdentity attacker, SceneIdentity target) {
  return orderAttack(attacker, target, false);
}

std::optional<SceneIdentity> EncounterScene::queueAttack(SceneIdentity attacker,
                                                         int x, int y) {
  const auto target = scene_->pickActor(frame_, x, y);
  return target && orderAttack(attacker, *target, true) ? target : std::nullopt;
}

bool EncounterScene::orderAttack(SceneIdentity attacker, SceneIdentity target,
                                 bool queued) {
  if (!selectable(attacker) || !selectable(target) || committed().native.tick != tick_)
    return false;
  if (!queued)
    clearDestructibleTargets({attacker});
  if (mission_) {
    return mission_->targetPlayerGroup({{attacker.slot, attacker.generation}},
                                       {target.slot, target.generation}, queued, false);
  }
  if (!encounter::targetGroup(simulation_, {{attacker.slot, attacker.generation}},
                              {target.slot, target.generation}, queued, false))
    return false;
  current_.reset();
  return true;
}

std::optional<EncounterOrderTarget>
EncounterScene::requestOrder(SceneIdentity actor, int x, int y, bool queued) {
  return requestGroup({actor}, x, y, encounter::Formation::line,
                      encounter::Directive::automatic, queued);
}

std::optional<EncounterOrderTarget>
EncounterScene::requestGroup(const std::vector<SceneIdentity> &members, int x, int y,
                             encounter::Formation formation, encounter::Directive directive,
                             bool queued) {
  using encounter::Directive;
  const auto &state = committed();
  if (members.empty() || state.native.tick != tick_)
    return {};
  std::vector<game::Handle> group;
  for (auto id : members) {
    if (!selectable(id))
      return {};
    group.push_back({id.slot, id.generation});
  }
  if (const auto target = scene_->pickActor(frame_, x, y)) {
    if (directive == Directive::patrol || !selectable(*target))
      return {};
    if (!queued)
      clearDestructibleTargets(members);
    if (mission_) {
      if (!mission_->targetPlayerGroup(group, {target->slot, target->generation}, queued,
                                       directive == Directive::guard))
        return {};
      return *target;
    }
    if (!encounter::targetGroup(simulation_, group, {target->slot, target->generation},
                                queued, directive == Directive::guard))
      return {};
    current_.reset();
    return *target;
  }

  // Interactive open mission portal click: move selected unit(s) onto the
  // portal stand so Cornelius walks into it and completes the mission.
  if (directive != Directive::guard && directive != Directive::patrol) {
    if (const auto portal = pickPortal(x, y)) {
      game::Point goal{portal->arenaPosition.x, portal->arenaPosition.y, portal->arenaPosition.z};
      if (mission_) {
        if (const auto entry = mission_->resolvePortalEntryStand(*portal))
          goal = {entry->x, entry->y, entry->z};
        else if (const auto stand = resolveStandAtColumn(goal.x, goal.y))
          goal = *stand;
        if (!queued)
          clearDestructibleTargets(members);
        if (!mission_->movePlayerGroup(std::move(group), goal, formation, queued, false))
          return {};
        return goal;
      }
    }

    // Interactive door / gate click: toggle immediately if already adjacent,
    // otherwise move to the nearest walkable stand beside the doorway and toggle on arrival.
    if (mission_) {
      if (const auto door = pickDoor(x, y); door && door->state != game::DoorState::destroyed) {
        if (!queued)
          clearDestructibleTargets(members);
        const game::Point doorCenter{(door->minCorner.x + door->maxCorner.x) / 2,
                                     (door->minCorner.y + door->maxCorner.y) / 2,
                                     door->minCorner.z};
        for (const auto &id : members) {
          if (id.slot < state.world.creatures.size()) {
            const auto &pos = state.world.creatures[id.slot].ai.position;
            const int dxy = door->distanceXY({pos.x, pos.y, pos.z});
            const int dz = std::abs(pos.z - door->minCorner.z);
            if (dxy <= 1 && dz <= 2 + std::max(0, door->tileHeight)) {
              (void)mission_->interactDoor(door->id, id.slot);
              publishState(mission_->continuation());
              return doorCenter;
            }
          }
        }
        const auto &leadPos = state.world.creatures[members.front().slot].ai.position;
        const auto stand = mission_->resolveDoorInteractionStand(*door, leadPos);
        const game::Point goal =
            stand ? game::Point{stand->x, stand->y, stand->z} : doorCenter;
        if (!mission_->movePlayerGroup(std::move(group), goal, formation, queued, false))
          return {};
        for (const auto &id : members)
          pendingDoorTargets_[id.slot] = door->id;
        return goal;
      }
    }

    // Interactive world object or map item click (chest, mana shard, ingredient,
    // talisman, food, or destructible crate/barrel).
    if (const auto obj = pickWorldObject(x, y)) {
      const auto resolved =
          resolveInteractionStand(state, members.front().slot, obj->position, obj->destructible);
      const game::Point goal = resolved ? *resolved : obj->position;
      if (!queued)
        clearDestructibleTargets(members);

      bool anyAlreadyAdjacent = false;
      if (obj->destructible && obj->source == EncounterWorldObjectSource::worldObject) {
        for (const auto &id : members) {
          if (id.slot < state.world.creatures.size()) {
            const auto &pos = state.world.creatures[id.slot].ai.position;
            const int dxy = std::max(std::abs(pos.x - obj->position.x),
                                     std::abs(pos.y - obj->position.y));
            const int dz = std::abs(pos.z - obj->position.z);
            if (dxy <= 1 && dz <= 2)
              anyAlreadyAdjacent = true;
          }
        }
      }

      bool moved = false;
      if (mission_) {
        moved = mission_->movePlayerGroup(std::move(group), goal, formation, queued, false);
      } else {
        moved = encounter::moveGroup(simulation_, *profile_, std::move(group), goal, formation,
                                     queued, false);
        if (moved)
          current_.reset();
      }
      if (!moved && !anyAlreadyAdjacent)
        return {};
      if (obj->destructible && obj->source == EncounterWorldObjectSource::worldObject) {
        for (const auto &id : members)
          pendingDestructibleTargets_[id.slot] = PendingDestructibleTarget{obj->id, 0u};
      }
      return goal;
    }
  }

  const auto point = pickedStand(x, y);
  if (!point || directive == Directive::guard)
    return {};
  if (!queued)
    clearDestructibleTargets(members);
  if (mission_) {
    if (!mission_->movePlayerGroup(std::move(group), *point, formation, queued,
                                   directive == Directive::patrol))
      return {};
    triggerGroundOrderBeacon(*point);
    return *point;
  }
  if (!encounter::moveGroup(simulation_, *profile_, std::move(group), *point,
                            formation, queued, directive == Directive::patrol))
    return {};
  current_.reset();
  triggerGroundOrderBeacon(*point);
  return *point;
}

std::optional<game::Point> EncounterScene::resolveStandAtColumn(int column, int row) const {
  const auto &state = committed();
  const auto d = state.world.dimensions;
  if (column < 0 || column >= d.x || row < 0 || row >= d.y || state.native.tick != tick_)
    return {};
  for (int z = d.z - 1; z >= 0; --z) {
    const auto index = (std::size_t(z) * d.y + std::size_t(row)) * d.x + std::size_t(column);
    const auto kind = state.native.cells.at(index).kind;
    if (kind == 0)
      continue;
    int standZ = z;
    if (profile_->terrain.at(kind).classification_94 == 16 && standZ + 1 < d.z)
      ++standZ;
    return game::Point{column, row, standZ};
  }
  return {};
}

std::optional<game::Point> EncounterScene::requestGroupAtCell(
    const std::vector<SceneIdentity> &members, game::Point cell, encounter::Formation formation,
    encounter::Directive directive, bool queued) {
  using encounter::Directive;
  if (members.empty() || committed().native.tick != tick_ || directive == Directive::guard)
    return {};
  std::vector<game::Handle> group;
  for (auto id : members) {
    if (!selectable(id))
      return {};
    group.push_back({id.slot, id.generation});
  }
  const auto stand = resolveStandAtColumn(cell.x, cell.y);
  const auto target = stand ? *stand : cell;
  if (!queued)
    clearDestructibleTargets(members);
  if (mission_) {
    if (!mission_->movePlayerGroup(std::move(group), target, formation, queued,
                                   directive == Directive::patrol))
      return {};
    triggerGroundOrderBeacon(target);
    return target;
  }
  if (!encounter::moveGroup(simulation_, *profile_, std::move(group), target, formation, queued,
                            directive == Directive::patrol))
    return {};
  current_.reset();
  triggerGroundOrderBeacon(target);
  return target;
}

bool EncounterScene::requestGroupTarget(const std::vector<SceneIdentity> &members,
                                        SceneIdentity target, bool queued, bool guard) {
  if (members.empty() || committed().native.tick != tick_ || !selectable(target))
    return false;
  std::vector<game::Handle> group;
  group.reserve(members.size());
  for (auto id : members) {
    if (!selectable(id))
      return false;
    group.push_back({id.slot, id.generation});
  }
  if (mission_) {
    return mission_->targetPlayerGroup(group, {target.slot, target.generation}, queued, guard);
  }
  if (!encounter::targetGroup(simulation_, group, {target.slot, target.generation}, queued, guard))
    return false;
  current_.reset();
  return true;
}

bool EncounterScene::stopGroup(const std::vector<SceneIdentity> &members) {
  if (members.empty() || committed().native.tick != tick_)
    return false;
  clearDestructibleTargets(members);
  if (mission_) {
    std::vector<game::Handle> group;
    group.reserve(members.size());
    for (auto id : members)
      group.push_back({id.slot, id.generation});
    return mission_->stopPlayerGroup(group);
  }
  const auto &state = committed();
  auto candidate = simulation_;
  for (auto id : members) {
    if (!selectable(id) || state.world.creatures.at(id.slot).ai.owner != 0)
      return false;
    candidate.command({{id.slot, id.generation}, game::CreatureOrderKind::clear, {}, {}});
  }
  simulation_ = std::move(candidate);
  current_.reset();
  return true;
}

render::Pe32IsoCamera EncounterScene::pe32IsoCamera() const {
  const auto &tc = scene_->camera();
  render::Pe32IsoCamera cam;
  cam.viewLeft = tc.f11;
  // TerrainCamera.f15 aligns with the tile's top diamond vertex while Pe32IsoCamera
  // adds the +16 half-tile center bias in camSubX/Y; adding +16 to viewTop yields
  // exact pixel-for-pixel agreement with TerrainViewProjection across rotations 0..3.
  cam.viewTop = tc.f15 + 16;
  cam.viewWidth = tc.f51;
  cam.viewHeight = tc.f55;
  cam.rotation = static_cast<std::uint8_t>(tc.view & 3u);
  cam.tileX = tc.column;
  cam.tileY = tc.row;
  cam.tileZ = tc.f41;
  cam.offX = tc.f45;
  cam.offY = tc.f49;
  cam.offZ = tc.f4d;
  cam.selectTolerance = pe32SelectTolerance_;
  return cam;
}

std::optional<SceneIdentity> EncounterScene::pickActor(int x, int y) const {
  const auto identity = scene_->pickActor(frame_, x, y);
  return identity && selectable(*identity) ? identity : std::nullopt;
}

std::optional<SceneIdentity> EncounterScene::pickActorPe32(int x, int y) const {
  if (const auto exact = pickActor(x, y))
    return exact;
  if (pe32SelectTolerance_ <= 0 ||
      x < manifest_.viewport.left || x >= manifest_.viewport.right ||
      y < manifest_.viewport.top || y >= manifest_.viewport.bottom) {
    return std::nullopt;
  }
  const auto &state = committed();
  if (state.native.tick != tick_)
    return std::nullopt;
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 || dims.z <= 0 || dims.z > 32)
    return std::nullopt;

  const render::Pe32IsoCamera cam = pe32IsoCamera();
  const render::Pe32ScreenPoint cursor{x, y};
  std::optional<SceneIdentity> best;
  std::int64_t bestDistSq =
      static_cast<std::int64_t>(pe32SelectTolerance_) * pe32SelectTolerance_ + 1;
  for (std::size_t slot = 0; slot < state.world.creatures.size(); ++slot) {
    const auto &c = state.world.creatures[slot];
    if (!c.ai.active || c.ai.health == 0 || slot >= state.generations.size() ||
        state.generations[slot] == 0u) {
      continue;
    }
    const SceneIdentity id{game::Family::creature, static_cast<std::uint32_t>(slot),
                           state.generations[slot]};
    if (!selectable(id))
      continue;
    const int subX = c.finePosition.x != 0 || c.finePosition.y != 0
                         ? c.finePosition.x
                         : (c.ai.position.x << render::kPe32IsoSubTileShiftXY) +
                               render::kPe32IsoTileHalfSubXY;
    const int subY = c.finePosition.x != 0 || c.finePosition.y != 0
                         ? c.finePosition.y
                         : (c.ai.position.y << render::kPe32IsoSubTileShiftXY) +
                               render::kPe32IsoTileHalfSubXY;
    const int subZ = c.finePosition.x != 0 || c.finePosition.y != 0
                         ? c.finePosition.z
                         : (c.ai.position.z << render::kPe32IsoSubTileShiftZ);
    const auto projected =
        render::pe32ProjectSubTile(cam, subX, subY, subZ, dims.x, dims.y);
    if (!render::pe32IsWithinSelectTolerance(cursor, projected, pe32SelectTolerance_))
      continue;
    const std::int64_t dx = static_cast<std::int64_t>(x) - projected.x;
    const std::int64_t dy = static_cast<std::int64_t>(y) - projected.y;
    const std::int64_t distSq = dx * dx + dy * dy;
    if (distSq < bestDistSq) {
      bestDistSq = distSq;
      best = id;
    }
  }
  return best;
}

std::optional<game::Point> EncounterScene::pickGround(int x, int y) const {
  return pickedStand(x, y);
}

std::optional<game::Point> EncounterScene::pickGroundPe32(
    int x, int y, std::optional<int> planeZ) const {
  if (x < manifest_.viewport.left || x >= manifest_.viewport.right ||
      y < manifest_.viewport.top || y >= manifest_.viewport.bottom) {
    return {};
  }
  const auto &state = committed();
  if (state.native.tick != tick_)
    return {};
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 || dims.z <= 0 || dims.z > 32)
    return {};

  const render::Pe32IsoCamera cam = pe32IsoCamera();
  if (planeZ) {
    const int z = std::clamp(*planeZ, 0, dims.z - 1);
    const auto tile = render::pe32PickTileAtZ(cam, x, y, z, dims.x, dims.y);
    return game::Point{tile.x, tile.y, z};
  }

  const bool hasCells =
      profile_ &&
      state.native.cells.size() ==
          std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z);
  if (hasCells) {
    for (int z = dims.z - 1; z >= 0; --z) {
      const auto tile = render::pe32PickTileAtZ(cam, x, y, z, dims.x, dims.y);
      const std::size_t idx =
          (std::size_t(z) * std::size_t(dims.y) + std::size_t(tile.y)) * std::size_t(dims.x) +
          std::size_t(tile.x);
      const auto kind = state.native.cells[idx].kind;
      if (kind == 0u || kind >= profile_->terrain.size())
        continue;
      int standZ = z;
      if (profile_->terrain[kind].classification_94 == 16 && standZ + 1 < dims.z)
        ++standZ;
      return game::Point{tile.x, tile.y, standZ};
    }
  }
  const int fallbackZ = std::clamp(cam.tileZ, 0, dims.z - 1);
  const auto tile = render::pe32PickTileAtZ(cam, x, y, fallbackZ, dims.x, dims.y);
  return game::Point{tile.x, tile.y, fallbackZ};
}

std::optional<QPointF> EncounterScene::projectCellToScreen(game::Point cell) const {
  const auto &state = committed();
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 || dims.z <= 0 || dims.z > 32)
    return {};
  const auto p = render::pe32ProjectTileCenter(
      pe32IsoCamera(), cell.x, cell.y, cell.z, dims.x, dims.y);
  return QPointF(double(p.x), double(p.y));
}

std::optional<game::Point>
EncounterScene::interpolatedActorFineCenter(SceneIdentity identity) const {
  if (identity.family != game::Family::creature || !selectable(identity))
    return {};
  const auto &state = committed();
  if (identity.slot >= state.world.creatures.size())
    return {};
  const auto &a = state.world.creatures[identity.slot];
  if (!a.ai.active || a.ai.health == 0)
    return {};

  const bool hasFine =
      a.finePosition.x != 0 || a.finePosition.y != 0 || a.finePosition.z != 0 ||
      (a.ai.position.x == 0 && a.ai.position.y == 0 && a.ai.position.z == 0);
  game::Point fine = hasFine
                         ? game::Point{a.finePosition.x, a.finePosition.y, a.finePosition.z}
                         : game::Point{a.ai.position.x * 32, a.ai.position.y * 32,
                                       a.ai.position.z * 16};

  const auto signedWord = [](std::uint32_t value) {
    return static_cast<int>(static_cast<std::int32_t>(value));
  };
  const unsigned view = scene_->camera().view & 3u;
  if (!(bindings_.crocodileViewZero && view == 0 && a.ai.type == 17) &&
      identity.slot < state.execution.size()) {
    const auto &execution = state.execution[identity.slot];
    const int residualX = signedWord(execution.actionRouteCounters[1]);
    const int residualY = signedWord(execution.actionRouteCounters[2]);
    fine.x = signedWord(std::uint32_t(fine.x) + std::uint32_t(residualX));
    fine.y = signedWord(std::uint32_t(fine.y) + std::uint32_t(residualY));
  }

  const double clampedAlpha = std::clamp(lastInterpolationAlpha_, 0.0, 1.0);
  if (bindings_.visualElevationAndShadows && a.ai.health > 0 && clampedAlpha < 0.9999) {
    if (const auto prevIt = previousFinePositions_.find(identity);
        prevIt != previousFinePositions_.end()) {
      const auto &prev = prevIt->second;
      const int dx = a.finePosition.x - prev[0];
      const int dy = a.finePosition.y - prev[1];
      const int dz = a.finePosition.z - prev[2];
      if (std::abs(dx) + std::abs(dy) <= 96 && std::abs(dz) <= 48) {
        const double lag = 1.0 - clampedAlpha;
        fine.x -= static_cast<int>(std::lround(double(dx) * lag));
        fine.y -= static_cast<int>(std::lround(double(dy) * lag));
        fine.z -= static_cast<int>(std::lround(double(dz) * lag));
      }
    }
  }

  // Match native_source.cpp visual flight altitude for flying / levitating units.
  if (bindings_.visualElevationAndShadows && a.ai.health > 0) {
    const bool hasMaint = identity.slot < state.maintenance.size();
    const bool levitating = hasMaint && state.maintenance[identity.slot].status819 > 0;
    const bool ornithopter = hasMaint && state.maintenance[identity.slot].flight809 > 0;
    const bool flying = a.ai.flying > 0 || a.flag104 != 0 || levitating || ornithopter;
    if (flying) {
      const auto dimensions = state.world.dimensions;
      int surfaceFineZ = a.ai.position.z * 16;
      if (dimensions.x > 0 && dimensions.y > 0 && dimensions.z > 0 &&
          !state.native.cells.empty()) {
        const int cx = std::clamp(a.ai.position.x, 0, dimensions.x - 1);
        const int cy = std::clamp(a.ai.position.y, 0, dimensions.y - 1);
        const int topZ = std::clamp(a.ai.position.z, 0, dimensions.z - 1);
        const auto columnSurface = [&](int x, int y) -> int {
          for (int z = topZ; z >= 0; --z) {
            const std::size_t idx =
                (std::size_t(z) * std::size_t(dimensions.y) + std::size_t(y)) *
                    std::size_t(dimensions.x) +
                std::size_t(x);
            if (idx >= state.native.cells.size())
              continue;
            const auto kind = state.native.cells[idx].kind;
            if (kind != 0 && kind < bindings_.terrainHeights.size() &&
                bindings_.terrainHeights[kind] > 0)
              return z * 16 + int(bindings_.terrainHeights[kind]);
          }
          return -1;
        };
        int foundSurface = columnSurface(cx, cy);
        if (a.width == 2) {
          for (int dy = 0; dy <= 1; ++dy) {
            for (int dx = 0; dx <= 1; ++dx) {
              const int nx = std::clamp(cx + dx, 0, dimensions.x - 1);
              const int ny = std::clamp(cy + dy, 0, dimensions.y - 1);
              foundSurface = std::max(foundSurface, columnSurface(nx, ny));
            }
          }
        }
        if (foundSurface >= 0)
          surfaceFineZ = foundSurface;
      }
      const int targetLift =
          levitating    ? 28
          : ornithopter ? 24
                        : std::clamp(int(bindings_.flyingHeights.at(a.ai.type)) * 4, 20, 32);
      const double visualTick = std::max(0.0, double(state.native.tick) - (1.0 - clampedAlpha));
      const int bob = static_cast<int>(
          std::lround(std::sin((visualTick + double(identity.slot * 7u)) * 0.35) * 3.0));
      fine.z = std::max(fine.z, surfaceFineZ + targetLift) + bob;
    }
  }

  // Anchor at the actor's 3D center of mass (torso midpoint: aimXY, aimZ)
  // rather than ground feet, matching projectiles, spells, and visibility.
  const int aimXY = a.aimXY > 0 ? a.aimXY : (a.width >= 2u ? 32 : 16);
  const int aimZ = a.aimZ > 0 ? a.aimZ : int(std::max(1u, a.height)) * 8;
  return game::Point{fine.x + aimXY, fine.y + aimXY, fine.z + aimZ};
}

std::optional<PickedWorldObject> EncounterScene::pickWorldObject(int x, int y) const {
  if (x < manifest_.viewport.left || x >= manifest_.viewport.right ||
      y < manifest_.viewport.top || y >= manifest_.viewport.bottom)
    return {};
  const auto &state = committed();
  if (state.native.tick != tick_)
    return {};
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 || dims.z <= 0 || dims.z > 32)
    return {};

  const render::Pe32IsoCamera cam = pe32IsoCamera();
  const int pickTol = std::min(22, std::max(1, pe32SelectTolerance_));
  const auto ground = pickedStand(x, y);

  std::optional<PickedWorldObject> best;
  double bestDistSq = double(pickTol) * double(pickTol);

  auto consider = [&](const PickedWorldObject &cand, int iconOffsetY) {
    const auto p = render::pe32ProjectTileCenter(
        cam, cand.position.x, cand.position.y, cand.position.z, dims.x, dims.y);
    const render::Pe32ScreenPoint target{p.x, p.y + iconOffsetY};
    const bool exactColumn =
        ground.has_value() && ground->x == cand.position.x && ground->y == cand.position.y;
    if (!exactColumn && !render::pe32IsWithinSelectTolerance({x, y}, target, pickTol))
      return;
    const double dx = double(x) - double(target.x);
    const double dy = double(y) - double(target.y);
    double distSq = dx * dx + dy * dy;
    if (exactColumn)
      distSq = std::min(distSq, 1.0);
    if (distSq <= bestDistSq) {
      bestDistSq = distSq;
      best = cand;
    }
  };

  for (const auto &obj : state.native.worldObjects) {
    if (!obj.active)
      continue;
    PickedWorldObject cand;
    cand.source = EncounterWorldObjectSource::worldObject;
    cand.id = obj.id;
    cand.category = obj.category;
    cand.itemId = obj.objectType;
    cand.position = {obj.position.x, obj.position.y, obj.position.z};
    cand.health = obj.health;
    cand.maximumHealth = obj.maximumHealth;
    cand.destructible = (obj.category == command_session::NativeWorldObjectKind::destructible);
    if (obj.category == command_session::NativeWorldObjectKind::destructible &&
        obj.objectType == 0u) {
      cand.label = "Destructible Object";
    } else {
      const std::string resolvedName = worldObjectDisplayName(obj.objectType);
      if (!resolvedName.empty() && resolvedName != "Unused") {
        cand.label = resolvedName;
      } else {
        switch (obj.category) {
        case command_session::NativeWorldObjectKind::food:
          cand.label = "Food";
          break;
        case command_session::NativeWorldObjectKind::manaArtifact:
          cand.label = "Mana Artifact";
          break;
        case command_session::NativeWorldObjectKind::talisman:
          cand.label = "Talisman";
          break;
        case command_session::NativeWorldObjectKind::chest:
          cand.label = "Treasure Chest";
          break;
        case command_session::NativeWorldObjectKind::destructible:
          cand.label = "Destructible Object";
          break;
        }
      }
    }
    consider(cand, -6);
  }

  if (state.native.wizards) {
    const auto &items = state.native.wizards->strategic.items;
    for (unsigned idx = 0; idx < items.size(); ++idx) {
      const auto &item = items[idx];
      if (!item.active)
        continue;
      PickedWorldObject cand;
      cand.source = EncounterWorldObjectSource::mapItem;
      cand.id = idx;
      cand.mapItemKind = item.kind;
      cand.itemId = item.itemId;
      cand.position = {item.position.x, item.position.y, item.position.z};
      cand.destructible = false;
      switch (item.kind) {
      case command_session::NativeMapItemKind::manaShard:
        cand.category = command_session::NativeWorldObjectKind::manaArtifact;
        cand.label = "Mana Shard";
        break;
      case command_session::NativeMapItemKind::ingredient:
        cand.category = command_session::NativeWorldObjectKind::manaArtifact;
        cand.label = std::string("Ingredient: ") + ingredientName(item.itemId);
        break;
      case command_session::NativeMapItemKind::talisman:
        cand.category = command_session::NativeWorldObjectKind::talisman;
        cand.label = item.itemId == 0u   ? "Talisman of Law"
                     : item.itemId == 2u ? "Talisman of Chaos"
                                         : "Talisman of Neutrality";
        break;
      case command_session::NativeMapItemKind::food:
        cand.category = command_session::NativeWorldObjectKind::food;
        cand.label = "Food";
        break;
      }
      consider(cand, -8);
    }
  }

  return best;
}

std::optional<encounter::MissionPortal> EncounterScene::pickPortal(int x, int y) const {
  if (!mission_ || x < manifest_.viewport.left || x >= manifest_.viewport.right ||
      y < manifest_.viewport.top || y >= manifest_.viewport.bottom)
    return {};
  const auto &state = committed();
  if (state.native.tick != tick_)
    return {};
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 || dims.z <= 0 || dims.z > 32)
    return {};

  const render::Pe32IsoCamera cam = pe32IsoCamera();
  const int pickTol = std::min(32, std::max(1, pe32SelectTolerance_));
  const auto ground = pickedStand(x, y);
  std::optional<encounter::MissionPortal> best;
  double bestDistSq = double(pickTol) * double(pickTol);

  for (const auto &portal : mission_->portals()) {
    if (!portal.open)
      continue;
    const auto p = render::pe32ProjectTileCenter(
        cam, portal.arenaPosition.x, portal.arenaPosition.y, portal.arenaPosition.z,
        dims.x, dims.y);
    const render::Pe32ScreenPoint target{p.x, p.y - 6};
    const bool nearGround =
        ground.has_value() &&
        std::max(std::abs(ground->x - portal.arenaPosition.x),
                 std::abs(ground->y - portal.arenaPosition.y)) <= 1;
    if (!nearGround && !render::pe32IsWithinSelectTolerance({x, y}, target, pickTol))
      continue;
    const double dx = double(x) - double(target.x);
    const double dy = double(y) - double(target.y);
    double distSq = dx * dx + dy * dy;
    if (nearGround) {
      distSq = std::min(distSq, 1.0);
    }
    if (distSq <= bestDistSq) {
      bestDistSq = distSq;
      best = portal;
    }
  }
  return best;
}

std::optional<game::DoorInstance> EncounterScene::pickDoor(int x, int y) const {
  if (!mission_ || x < manifest_.viewport.left || x >= manifest_.viewport.right ||
      y < manifest_.viewport.top || y >= manifest_.viewport.bottom)
    return {};
  const auto &state = committed();
  if (state.native.tick != tick_)
    return {};
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 || dims.z <= 0 || dims.z > 32)
    return {};

  const render::Pe32IsoCamera cam = pe32IsoCamera();
  const int pickTol = std::min(34, std::max(1, pe32SelectTolerance_));
  const auto ground = pickedStand(x, y);
  std::optional<game::DoorInstance> best;
  double bestDistSq = double(pickTol) * double(pickTol);

  for (const auto &door : mission_->doors().doors()) {
    if (door.state == game::DoorState::destroyed)
      continue;
    const int cx = (door.minCorner.x + door.maxCorner.x) / 2;
    const int cy = (door.minCorner.y + door.maxCorner.y) / 2;
    const int cz = door.minCorner.z;
    const auto p = render::pe32ProjectSubTile(
        cam, cx * 32 + 16, cy * 32 + 16, cz * 16 + 8, dims.x, dims.y);
    const render::Pe32ScreenPoint target{p.x, p.y - 8};
    const bool exactDoor = ground.has_value() && door.distanceXY(*ground) == 0;
    if (!exactDoor && !render::pe32IsWithinSelectTolerance({x, y}, target, pickTol))
      continue;
    const double dx = double(x) - double(target.x);
    const double dy = double(y) - double(target.y);
    double distSq = dx * dx + dy * dy;
    if (exactDoor)
      distSq = std::min(distSq, 1.0);
    if (distSq <= bestDistSq) {
      bestDistSq = distSq;
      best = door;
    }
  }
  return best;
}

unsigned EncounterScene::spawnWorldObject(command_session::NativeWorldObject object) {
  if (mission_) {
    const unsigned id = mission_->addWorldObject(std::move(object));
    publishState(mission_->continuation());
    return id;
  }
  if (!encounterProfile_)
    throw std::invalid_argument("EncounterScene cannot spawn world objects without encounter profile");
  const unsigned id = encounter::addWorldObject(simulation_, *encounterProfile_, std::move(object));
  current_.reset();
  publishState(committed());
  return id;
}

std::uint32_t EncounterScene::spawnDoor(game::DoorInstance spec) {
  if (!mission_)
    throw std::invalid_argument("EncounterScene doors require a scripted campaign mission");
  const std::uint32_t id = mission_->addDoor(std::move(spec));
  publishState(mission_->continuation());
  return id;
}

std::optional<game::DoorInteractionResult>
EncounterScene::interactDoor(std::uint32_t doorId, SceneIdentity actor) {
  if (!mission_)
    return std::nullopt;
  const auto result = mission_->interactDoor(doorId, actor.slot);
  publishState(mission_->continuation());
  return result;
}

std::optional<game::Point> EncounterScene::resolveInteractionStand(
    const command_session::Continuation &state, unsigned actorSlot, game::Point targetCell,
    bool preferAdjacent) const {
  if (!profile_ || actorSlot >= state.world.creatures.size())
    return resolveStandAtColumn(targetCell.x, targetCell.y);
  const auto &probe = state.world.creatures[actorSlot];
  const auto dims = state.world.dimensions;
  auto mutState = state;
  command_session::NativeCreatureGeometry geom(mutState, *profile_);
  const bool allowAir = probe.ai.flying != 0;

  auto legalAt = [&](int cx, int cy) -> std::optional<game::Point> {
    if (cx < 1 || cx >= dims.x - 1 || cy < 1 || cy >= dims.y - 1)
      return {};
    for (int dz : {0, 1, -1, 2, -2}) {
      const int cz = targetCell.z + dz;
      if (cz < 1 || cz >= dims.z - 1)
        continue;
      const command_session::model::Cell q{cx, cy, cz};
      if (geom.legal(probe, q) && (allowAir || geom.ground(probe, q)))
        return game::Point{q.x, q.y, q.z};
    }
    if (const auto col = resolveStandAtColumn(cx, cy)) {
      const command_session::model::Cell q{col->x, col->y, col->z};
      if (geom.legal(probe, q) && (allowAir || geom.ground(probe, q)))
        return col;
    }
    return {};
  };

  if (!preferAdjacent) {
    if (const auto exact = legalAt(targetCell.x, targetCell.y))
      return exact;
  }

  // Pick the closest legal adjacent cell (radius 1) to the actor's current cell.
  std::optional<game::Point> bestAdj;
  int bestScore = 1'000'000;
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      if (dx == 0 && dy == 0)
        continue;
      if (const auto cand = legalAt(targetCell.x + dx, targetCell.y + dy)) {
        const int score = std::abs(cand->x - probe.ai.position.x) +
                          std::abs(cand->y - probe.ai.position.y);
        if (score < bestScore) {
          bestScore = score;
          bestAdj = cand;
        }
      }
    }
  }
  if (bestAdj)
    return bestAdj;
  if (preferAdjacent) {
    if (const auto exact = legalAt(targetCell.x, targetCell.y))
      return exact;
  }
  return resolveStandAtColumn(targetCell.x, targetCell.y);
}

void EncounterScene::clearDestructibleTargets(const std::vector<SceneIdentity> &members) {
  for (const auto &id : members) {
    pendingDestructibleTargets_.erase(id.slot);
    pendingDoorTargets_.erase(id.slot);
  }
}

bool EncounterScene::advancePendingDoorTargets() {
  if (!mission_ || pendingDoorTargets_.empty())
    return false;
  bool interacted = false;
  std::vector<std::pair<unsigned, std::uint32_t>> triggers;
  {
    const auto &state = committed();
    for (auto it = pendingDoorTargets_.begin(); it != pendingDoorTargets_.end();) {
      const unsigned slot = it->first;
      const std::uint32_t doorId = it->second;
      const auto *door = mission_->doors().findDoor(doorId);
      if (slot >= state.world.creatures.size() || !door ||
          door->state == game::DoorState::destroyed) {
        it = pendingDoorTargets_.erase(it);
        continue;
      }
      const auto &actor = state.world.creatures[slot];
      if (!actor.ai.active || actor.ai.health == 0 || actor.ai.owner != 0) {
        it = pendingDoorTargets_.erase(it);
        continue;
      }
      const int dxy = door->distanceXY({actor.ai.position.x, actor.ai.position.y,
                                        actor.ai.position.z});
      const int dz = std::abs(actor.ai.position.z - door->minCorner.z);
      if (dxy <= 1 && dz <= 2 + std::max(0, door->tileHeight)) {
        triggers.emplace_back(slot, doorId);
        it = pendingDoorTargets_.erase(it);
        continue;
      }
      ++it;
    }
  }
  std::set<std::uint32_t> triggeredDoors;
  for (const auto &[slot, doorId] : triggers) {
    if (!triggeredDoors.insert(doorId).second)
      continue;
    (void)mission_->interactDoor(doorId, slot);
    interacted = true;
    // Clear any other units queued for the same door now that it was toggled.
    for (auto it = pendingDoorTargets_.begin(); it != pendingDoorTargets_.end();) {
      if (it->second == doorId)
        it = pendingDoorTargets_.erase(it);
      else
        ++it;
    }
  }
  return interacted;
}

bool EncounterScene::advancePendingDestructibleTargets() {
  if (pendingDestructibleTargets_.empty())
    return false;
  bool mutated = false;
  std::vector<std::pair<unsigned, unsigned>> strikes; // (objectId, damage)

  {
    const auto &state = committed();
    for (auto it = pendingDestructibleTargets_.begin(); it != pendingDestructibleTargets_.end();) {
      const unsigned slot = it->first;
      auto &entry = it->second;
      if (slot >= state.world.creatures.size() ||
          entry.objectId >= state.native.worldObjects.size()) {
        it = pendingDestructibleTargets_.erase(it);
        continue;
      }
      const auto &actor = state.world.creatures[slot];
      const auto &obj = state.native.worldObjects[entry.objectId];
      if (!actor.ai.active || actor.ai.health == 0 || actor.ai.owner != 0 ||
          !obj.active || obj.category != command_session::NativeWorldObjectKind::destructible) {
        it = pendingDestructibleTargets_.erase(it);
        continue;
      }
      const int dxy = std::max(std::abs(actor.ai.position.x - obj.position.x),
                               std::abs(actor.ai.position.y - obj.position.y));
      const int dz = std::abs(actor.ai.position.z - obj.position.z);
      if (dxy <= 1 && dz <= 2) {
        if (entry.cooldown == 0) {
          const int hth = actor.ai.type < actor.ai.hth.size() ? actor.ai.hth[actor.ai.type] : 0;
          const unsigned dmg = unsigned(hth > 0 ? hth : 10);
          strikes.emplace_back(entry.objectId, dmg);
          entry.cooldown = 3u;
        } else {
          --entry.cooldown;
        }
      }
      ++it;
    }
  }

  for (const auto &[objId, dmg] : strikes) {
    bool destroyed = false;
    if (mission_) {
      destroyed = mission_->damageWorldObject(objId, dmg);
      mutated = true;
    } else if (encounterProfile_) {
      destroyed = encounter::damageWorldObject(simulation_, *encounterProfile_, objId, dmg);
      current_.reset();
      mutated = true;
    }
    if (destroyed) {
      for (auto it = pendingDestructibleTargets_.begin(); it != pendingDestructibleTargets_.end();) {
        if (it->second.objectId == objId)
          it = pendingDestructibleTargets_.erase(it);
        else
          ++it;
      }
    }
  }
  return mutated;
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
