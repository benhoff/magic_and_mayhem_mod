#include "encounter_scene_internal.hpp"
#include "../native-encounter/encounter_types.hpp"
#include "../../assets/sprite_loader.hpp"
#include <QPainter>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdexcept>

namespace mnm::scene {
namespace {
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

} // namespace

EncounterArtAtlas loadEncounterArtAtlas(const std::filesystem::path &install) {
  EncounterArtAtlas atlas;
  atlas.installRoot = install;
  auto storeRes = assets::AssetStore::create(install);
  const auto *store = std::get_if<assets::AssetStore>(&storeRes);
  if (!store)
    return atlas;
  atlas.spellIcons = loadSpriteImages(*store, "Sprites/SplIcons.spr", 300);
  atlas.creaturePortraits = loadSpriteImages(*store, "Sprites/spotIcons.spr", 32);
  {
    const auto qbButtons = loadSpriteImages(
        *store, "Interface/MultiplayerBattleSetup/MultiPBattle Screen buttons 800-600.spr", 64);
    if (qbButtons.size() >= 61u) {
      atlas.quickBattlePortraits.reserve(12u);
      for (std::size_t i = 0u; i < 12u; ++i) {
        const std::size_t frameIdx = 27u + i * 3u;
        atlas.quickBattlePortraits.push_back(
            frameIdx < qbButtons.size() ? qbButtons[frameIdx] : QImage{});
      }
    }
  }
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

namespace {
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

QImage EncounterArtAtlas::quickBattleWizardPortrait(int portraitIndex) const {
  if (portraitIndex >= 0 && std::size_t(portraitIndex) < quickBattlePortraits.size() &&
      !quickBattlePortraits[std::size_t(portraitIndex)].isNull()) {
    return quickBattlePortraits[std::size_t(portraitIndex)];
  }
  return wizardPortrait;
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

QImage EncounterArtAtlas::artifactIcon(unsigned objectId) const {
  // Exact Chaos.exe SplIcons.spr layout: object/artifact icons sit at objectId + 0x86 (134).
  const std::size_t idx = std::size_t(objectId) + 0x86u;
  if (idx < spellIcons.size() && !spellIcons[idx].isNull())
    return spellIcons[idx];
  return worldObjectSprite(objectId, 0u);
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
} // namespace mnm::scene
