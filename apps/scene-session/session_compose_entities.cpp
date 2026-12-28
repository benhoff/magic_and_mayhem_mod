#include "session_internal.hpp"
#include "creature_cell_draw.hpp"
#include "../../reconstruction/animation/attachment.hpp"
#include "../../reconstruction/rendering/startup_canvas.hpp"
#include "../../renderer/sprites/tint_colour.hpp"
#include <algorithm>
#include <stdexcept>

namespace mnm::scene {

void SceneSession::ComposeContext::composeCreatureCells() {
  // Initialize shared R250 particle RNG before creature traversal so Levitate
  // jitter advances it in traversal order prior to sorted kind-8 particles.
  if (source.particles) {
    const auto &flies = source.particles->flies;
    if (!source.terrainPlayer || flies.randomFirst >= flies.randomWords.size() ||
        flies.randomSecond >= flies.randomWords.size())
      throw std::invalid_argument("Incomplete World particle projection source");
    particleRandom.emplace(0);
    particleRandom->first = flies.randomFirst;
    particleRandom->second = flies.randomSecond;
    particleRandom->words = flies.randomWords;
  }
  const auto spriteBounds = [&](const assets::ResourceId &id, std::uint32_t frameIdx)
      -> std::optional<SceneSpriteBounds> {
    const auto &res = session.resources_.resident(id);
    const auto *spr = std::get_if<assets::Sprite>(&res.image);
    if (!spr || frameIdx >= spr->frames.size())
      return std::nullopt;
    const auto &f = spr->frames[frameIdx];
    return SceneSpriteBounds{int(f.width), int(f.height), int(f.originX), int(f.originY)};
  };
  std::vector<render::SceneDraw> passes;
  passes.reserve(4);
  for (const auto &row : planCreatureCellDraws(source, map, catalog, visits(), camera,
                                               &state.visualHistory, &verticalBars,
                                               particleRandom ? &*particleRandom : nullptr,
                                               spriteBounds)) {
    if (source.mixedCellOrder)
      activeBucket = std::uint32_t(row.visit * phaseCount + creaturePhase);
    const auto &entity = source.entities[row.entity];
    const auto &layer = entity.layers.front();
    const auto &resourceId = row.overlayResource ? *row.overlayResource
        : (row.ownerIconFrame ? source.creatureCells->ownerIcons->resource.value()
        : layer.animation.resource);
    const auto frame = row.ownerIconFrame.value_or(row.bodyFrameOverride.value_or(*layer.animation.fixedFrame));
    const auto &resource = session.load(resourceId);
    if (frame >= resource.frameCount())
      throw std::out_of_range("Scene creature cell draw frame");
    const auto &art = std::get<assets::Sprite>(resource.image).frames.at(frame);
    const int padX = int(source.clipPadX);
    const auto baseY = std::int64_t(row.y) + art.height - art.originY;
    int drawY = row.y;
    render::Rect pass1Clip = viewport;
    std::optional<int> splitY;
    if (row.rasterClipOffset) {
      splitY = int(baseY + *row.rasterClipOffset);
      if (*splitY > viewport.top && *splitY < viewport.bottom)
        pass1Clip = {viewport.left + padX, viewport.top,
                     viewport.right + 2 * padX, std::max(0, *splitY)};
    }
    if (row.waterSinkDelta != -30000) {
      drawY = detail::narrow(std::int64_t(row.y) - row.waterSinkDelta + art.height);
      if (baseY > viewport.top && baseY < viewport.bottom)
        pass1Clip = {viewport.left + padX, viewport.top,
                     viewport.right + 2 * padX, int(baseY)};
    }
    const bool isCreatureArt = !row.ownerIconFrame && !row.overlayResource;
    passes.clear();
    if (const auto clipped1 = clampClip(pass1Clip)) {
      appendPrinterPasses(passes, resourceId, frame, row.x, drawY,
                          row.kind, row.shade, row.paletteIndex, *clipped1,
                          isCreatureArt, false);
    }
    const bool hasPass2 = row.allowTwoPass && splitY &&
        *splitY < viewport.bottom &&
        row.kind != 1 && row.kind != 6 && row.kind != 7 &&
        row.kind != 8 && row.kind != 9;
    if (hasPass2) {
      const render::Rect pass2Raw{viewport.left, std::max(0, *splitY),
                                  viewport.right + 2 * padX, viewport.bottom};
      if (const auto clipped2 = clampClip(pass2Raw)) {
        const bool underwaterBlue = (row.kind == 0 || row.kind == 2 ||
            (row.kind >= 3 && row.kind <= 5) || row.kind == 31) && row.shade != -127;
        const unsigned pass2Pal = underwaterBlue ? 1u : row.paletteIndex;
        appendPrinterPasses(passes, resourceId, frame, row.x, drawY,
                            row.kind, row.shade, pass2Pal, *clipped2,
                            isCreatureArt, false);
      }
    }
    render::SceneDraw primary = passes.empty()
        ? render::SceneDraw{resourceId, frame, row.x, drawY}
        : std::move(passes[0]);
    if (passes.empty())
      primary.viewport = viewport;
    SceneFrameEntry entry{std::move(primary), row.depth, row.kind, row.shade,
                          entity.identity, {}, false, !passes.empty()};
    if (row.isBody) {
      creaturePickEntries.push_back({
          ScenePickSnapshot::EntryKind::creature,
          entity.creatureDraw ? entity.creatureDraw->aliveOrRaiseDead : (entity.health > 0),
          resolvePickBank(resourceId), std::uint32_t(row.visit),
          std::uint32_t(frame), ~0u, ~0u,
          row.x, row.preJitterY, row.depth,
          entity.identity.slot, entity.identity.generation, std::uint32_t(entity.owner)});
    }
    if (passes.size() > 1) {
      entry.continuations.reserve(passes.size() - 1);
      for (std::size_t p = 1; p < passes.size(); ++p)
        entry.continuations.push_back(std::move(passes[p]));
    }
    add(std::move(entry), {});
  }
}

void SceneSession::ComposeContext::composeEntitiesAndEffects() {
  const reconstruction::TerrainViewProjection projection(map.width, map.height,
                                                         camera);
  std::vector<render::SceneDraw> passes;
  passes.reserve(4);
  std::vector<render::SceneDraw> fxPasses;
  fxPasses.reserve(4);
  const auto drawEntity = [&](const SceneEntitySource &entity,
                              const reconstruction::TerrainVisit *visit) {
    const int visPlayer =
        source.entityVisibilityPlayer.value_or(session.manifest_.lightPlayer);
    if (visPlayer >= 0 && visPlayer < 8 &&
        !entity.visible.at(unsigned(visPlayer)))
      return;
    std::optional<assets::AnimationRecord> body;
    const auto centre = entity.identity.family == game::Family::creature ? 16 : 0;
    const auto x = detail::narrow(std::int64_t(entity.fine.x) + centre);
    const auto y = detail::narrow(std::int64_t(entity.fine.y) + centre);
    auto [anchorX, anchorY] = projection.project(x, y, entity.fine.z);
    const auto &bodyPlacement = entity.viewZeroBody;
    auto depth = bodyPlacement ? bodyPlacement->depthFine : game::Point{x, y, entity.fine.z};
    if (bodyPlacement) {
      if (camera.view != 0 || entity.identity.family != game::Family::creature)
        throw std::invalid_argument("View-zero body placement requires a creature");
      const auto cell = projection.project(entity.cell.x * 32, entity.cell.y * 32,
                                           entity.fine.z);
      anchorX = detail::narrow(std::int64_t(cell[0]) + bodyPlacement->fromCell.x);
      anchorY = detail::narrow(std::int64_t(cell[1]) + bodyPlacement->fromCell.y);
    } else if (entity.creatureDepth) {
      if (entity.identity.family != game::Family::creature)
        throw std::invalid_argument("Creature depth placement requires a creature");
      // TerrainViewProjection::project(fine.x + 16, fine.y + 16, fine.z) equals
      // (visit.anchorX + projDelta.x, visit.anchorY + 16*cell.z - fine.z + projDelta.y + 16)
      // across all 4 camera views. Subtract 16px vertically to match PE32 0x004f8960
      // (creature_cell_draw.cpp) so creature feet stand squarely in their own tile diamond.
      anchorY = detail::narrow(std::int64_t(anchorY) - 16);
      auto nearestCell = [](int cell, int next, int extent) -> int {
        if (extent > 0) {
          if (next - cell > extent / 2)
            return next - extent;
          if (cell - next > extent / 2)
            return next + extent;
        }
        return next;
      };
      game::Point depthCell = entity.cell;
      if (entity.creatureDepth->routeCell) {
        const auto &route = *entity.creatureDepth->routeCell;
        const int hx = nearestCell(depthCell.x, route.x, int(map.width));
        const int hy = nearestCell(depthCell.y, route.y, int(map.height));
        depthCell = {
            (camera.view == 1u || camera.view == 2u) ? std::min(depthCell.x, hx)
                                                     : std::max(depthCell.x, hx),
            camera.view < 2u ? std::max(depthCell.y, hy) : std::min(depthCell.y, hy),
            std::max(depthCell.z, route.z)};
      }
      if (entity.width == 2u) {
        if (camera.view == 0u || camera.view == 3u)
          ++depthCell.x;
        if (camera.view < 2u)
          ++depthCell.y;
      }
      int depthX = detail::narrow(std::int64_t(depthCell.x) * 32 + 16);
      int depthY = detail::narrow(std::int64_t(depthCell.y) * 32 + 16);
      const int depthZ = std::max(detail::narrow(std::int64_t(depthCell.z) * 16),
                                  entity.creatureDepth->minFineZ);
      if (entity.type == 17u && entity.creatureDepth->facing < 8u) {
        const unsigned relFacing = (entity.creatureDepth->facing - camera.view * 2u) & 7u;
        if (relFacing == 0u || relFacing == 6u) {
          if (camera.view == 0u || camera.view == 3u)
            depthX += 30;
          else if (camera.view == 1u)
            depthY += 30;
          else
            depthX -= 30;
        } else if (relFacing == 7u) {
          switch (camera.view) {
          case 0u: depthX += 32; depthY += 30; break;
          case 1u: depthY += 32; depthX -= 30; break;
          case 2u: depthY -= 32; depthX -= 30; break;
          case 3u: depthX += 32; depthY -= 30; break;
          }
        }
      }
      depth = {depthX, depthY, depthZ};
    } else if (!entity.projectEffectFromCell &&
               entity.identity.family == game::Family::missileEffect &&
               entity.type == 45u) {
      // Exact Chaos.exe 0x004f9331..0x004f936e: Map::Render projects ET 45
      // (BlastWave sparkle/cloud) from tile-corner fine (cx*32, cy*32, cz*16)
      // relative to visit->anchorY (16px above TerrainViewProjection::project).
      anchorY = detail::narrow(std::int64_t(anchorY) - 16);
    }
    int visitPriority = 0;
    if (!entity.projectEffectFromCell &&
        (camera.wrapColumnPriority != 0 || camera.wrapRowPriority != 0)) {
      // Match traverseTerrainInto's per-seam wrap priority across all 4 camera
      // views so entities on the wrapped half of the viewport sort in front of
      // their supporting terrain tiles rather than underneath them.
      const auto start = projection.startCell();
      const bool useViewZeroSign = (depth.z >= 500 || camera.view == 0u);
      const std::int64_t wrapCols =
          (useViewZeroSign || camera.view == 3u)
              ? (entity.cell.x < start[0] ? 1 : 0)
              : (entity.cell.x > start[0] ? 1 : 0);
      const std::int64_t wrapRows =
          (useViewZeroSign || camera.view == 1u)
              ? (entity.cell.y < start[1] ? 1 : 0)
              : (entity.cell.y > start[1] ? 1 : 0);
      visitPriority = detail::narrow(
          wrapCols * std::int64_t(camera.wrapColumnPriority) +
          wrapRows * std::int64_t(camera.wrapRowPriority));
    }
    if (entity.projectEffectFromCell) {
      if (camera.view > 3 || entity.identity.family != game::Family::missileEffect)
        throw std::invalid_argument("Cell-projected effect requires a valid camera view");
      if (!visit)
        return;
      const auto dx = std::int64_t(entity.fine.x) - 32 * entity.cell.x - 16;
      const auto dy = std::int64_t(entity.fine.y) - 32 * entity.cell.y - 16;
      std::int64_t sx = 0, sy = 0;
      switch (camera.view) {
        case 0: sx = dx - dy; sy = (dx + dy) / 2; break;
        case 1: sx = dx + dy; sy = (dy - dx) / 2; break;
        case 2: sx = dy - dx; sy = -((dx + dy) / 2); break;
        default: sx = -(dx + dy); sy = (dx - dy) / 2; break;
      }
      // The cell traversal has already accounted for the current layer.
      anchorX = detail::narrow(visit->anchorX + sx);
      anchorY = detail::narrow(visit->anchorY + sy - (entity.fine.z & 15));
      visitPriority = visit->priority;
      if (entity.type == 8) {
        // Type 8 sorts at the cell centre; an exact grid boundary advances the
        // camera-facing depth coordinate only while the raster keeps fine pose.
        std::int64_t ex = entity.cell.x, ey = entity.cell.y;
        if (!(entity.fine.x & 31) && (camera.view == 0 || camera.view == 3)) ++ex;
        if (!(entity.fine.y & 31) && camera.view < 2) ++ey;
        depth = {detail::narrow(ex * 32 + 16), detail::narrow(ey * 32 + 16),
                 detail::narrow(std::int64_t(entity.cell.z) * 16)};
      }
    }
    for (const auto &layer : entity.layers) {
      if (layer.livingOnly &&
          !reconstruction::modeOneVisible(entity.health ? 1 : 0, 1))
        continue;
      auto resourceId = layer.animation.resource;
      std::size_t frame = layer.animation.fixedFrame.value_or(0);
      std::optional<assets::AnimationRecord> displayed;
      if (!layer.animation.fixedFrame.has_value() && !state.receivers.empty() &&
          state.receivers.count({entity.identity.token(), layer.channel})) {
        const auto pose =
            (stagedAnimation ? stagedAnimation->value : session.animations_)
                .snapshot({entity.identity.token(), layer.channel});
        if (!pose.frame)
          continue;
        resourceId = pose.resource;
        frame = *pose.frame;
        displayed = detail::record(loadCached(resourceId), pose);
      }
      const auto &resource = loadCached(resourceId);
      if (frame >= resource.frameCount())
        throw std::out_of_range("Scene entity frame");
      if (!layer.attachment && displayed)
        body = displayed;
      auto offset = layer.animation.fixedFrameOffset.value_or(
          reconstruction::AnimationOffset{});
      if (layer.attachment) {
        if (!body)
          continue;
        offset = reconstruction::attachmentOffset(
            *body, *layer.attachment, entity.width, camera.view);
        if (layer.addHalfSpriteHeight) {
          if (const auto *spr = std::get_if<assets::Sprite>(&resource.image);
              spr && frame < spr->frames.size()) {
            offset.y = detail::narrow(std::int64_t(offset.y) +
                                      std::int64_t(spr->frames[frame].height >> 1));
          }
        }
        if (layer.addChildOffset && displayed) {
          const auto child = reconstruction::spriteOffset(*displayed, 1u, camera.view);
          offset.x = detail::narrow(std::int64_t(offset.x) + child.x);
          offset.y = detail::narrow(std::int64_t(offset.y) + child.y);
        }
      } else if (displayed)
        offset = reconstruction::spriteOffset(*displayed, entity.width,
                                              camera.view);
      const auto baseShade = layer.lit ? lightAt(unsigned(entity.cell.x),
                                                 unsigned(entity.cell.y),
                                                 unsigned(entity.cell.z)) : 0;
      if (layer.minVisibleShade && baseShade < *layer.minVisibleShade)
        continue;
      const auto shade = layer.shadeBoost != 0
                             ? std::clamp(baseShade + layer.shadeBoost, -127, 127)
                             : baseShade;
      const auto key = reconstruction::spriteDepthKey(
          {depth.x, depth.y, depth.z,
           detail::narrow(std::int64_t(layer.priority) + visitPriority)}, camera.view);
      const int drawX = detail::narrow(std::int64_t(anchorX) + offset.x);
      const int drawY = detail::narrow(std::int64_t(anchorY) + offset.y);
      if (entity.effectDraw ||
          (layer.kind == 2 && resourceId.kind == assets::ResourceKind::effect)) {
        const auto *effSprite = std::get_if<assets::Sprite>(&resource.image);
        const bool effClipped = effSprite && !effSprite->frames.at(frame).empty() &&
            (std::int64_t(drawX) - effSprite->frames.at(frame).originX < viewport.left ||
             std::int64_t(drawX) - effSprite->frames.at(frame).originX +
                 effSprite->frames.at(frame).width >= viewport.right);
        const bool belowWater = source.shadowClipLayer &&
            unsigned(entity.cell.z) < *source.shadowClipLayer;
        const bool useBlueTerrain = resourceId == session.manifest_.terrain &&
            detail::usesBlueTerrainPalette(session.manifest_) && published &&
            unsigned(entity.cell.z) < camera.specialLayer && shade <= 0 &&
            (shade != -127 || effClipped);
        const bool isCreatureArt = resourceId.kind == assets::ResourceKind::creature;
        passes.clear();
        appendPrinterPasses(passes, resourceId, frame, drawX, drawY,
                            layer.kind, shade, belowWater ? 1u : 0u, viewport,
                            isCreatureArt, useBlueTerrain);
        SceneFrameEntry entry{passes.empty() ? render::SceneDraw{resourceId, frame, drawX, drawY}
                                             : std::move(passes[0]),
                              key, layer.kind, shade, entity.identity, {}, false, !passes.empty()};
        if (passes.size() > 1) {
          entry.continuations.reserve(passes.size() - 1);
          for (std::size_t p = 1; p < passes.size(); ++p)
            entry.continuations.push_back(std::move(passes[p]));
        }
        add(std::move(entry), {});
      } else {
        const auto *sprite = std::get_if<assets::Sprite>(&resource.image);
        const bool indexed = sprite && sprite->storage == assets::SpriteStorage::indexed8 &&
                             frame < sprite->frames.size() && !sprite->frames[frame].empty();
        const bool hasCustomFx = layer.colorLut != render::ColorLutEffect::normal ||
                                 layer.printFxStep.has_value();

        auto resolveStatusPalette = [&](render::ColorLutEffect lut, bool blueFx,
                                        std::int32_t lightAdjuster) -> render::SharedColourTable {
          const std::uint32_t palIdx =
              sprite->frames[frame].paletteIndex.value_or(0u);
          const StatusLutKey cacheKey{resourceId, resource.revision, palIdx,
                                      static_cast<std::uint8_t>(lut), blueFx, lightAdjuster};
          if (const auto it = session.statusLutCache_.find(cacheKey);
              it != session.statusLutCache_.end())
            return it->second;
          if (session.statusLutCache_.size() >= 256u)
            session.statusLutCache_.clear();

          std::array<std::uint16_t, 256> lut565{};
          if (palIdx < sprite->palettes.size()) {
            const auto &srcPal = sprite->palettes[palIdx];
            for (std::size_t idx = 0; idx < 256u; ++idx) {
              render::Rgb8 c{srcPal[idx].red, srcPal[idx].green, srcPal[idx].blue};
              const std::uint32_t seed = static_cast<std::uint32_t>(idx * 2654435761u);
              if (lut != render::ColorLutEffect::normal)
                c = render::transformColorLut(c, lut, source.colorLutConfig, seed);
              if (blueFx)
                c = render::transformColorLut(c, render::ColorLutEffect::blue,
                                              source.colorLutConfig, seed);
              if (lightAdjuster != 0) {
                const int boost = lightAdjuster * 2;
                c.r = static_cast<std::uint8_t>(std::clamp(int(c.r) + boost, 0, 255));
                c.g = static_cast<std::uint8_t>(std::clamp(int(c.g) + boost, 0, 255));
                c.b = static_cast<std::uint8_t>(std::clamp(int(c.b) + boost, 0, 255));
              }
              lut565[idx] = render::packRgb565(c);
            }
          }
          auto shared = render::SharedColourTable::immutable(lut565);
          session.statusLutCache_.emplace(cacheKey, shared);
          return shared;
        };

        auto applyLayerPalette = [&](render::SceneDraw &d, render::ColorLutEffect lut,
                                     bool blueFx, std::int32_t lightAdjuster) {
          if (!indexed)
            return;
          if (lut != render::ColorLutEffect::normal || blueFx || lightAdjuster != 0) {
            d.colours = resolveStatusPalette(lut, blueFx, lightAdjuster);
          } else if (!session.manifest_.paletteModes.empty()) {
            session.palettes_.applyResolved(d, resolvePaletteCached(resourceId),
                                            defaultPaletteOrdinal(), shade);
          }
        };

        render::SceneDraw draw{resourceId, frame, drawX, drawY};
        draw.viewport = viewport;
        draw.composite = layer.composite;

        fxPasses.clear();
        if (hasCustomFx && layer.printFxStep.has_value()) {
          const auto &step = *layer.printFxStep;
          const bool blueFx = step.colorFx == assets::PrintFxColorMode::blue;
          const std::array<assets::SpritePrintType, 3> passTypes{
              step.pass1, step.pass2, step.pass3};
          for (const auto pt : passTypes) {
            if (pt == assets::SpritePrintType::none || pt == assets::SpritePrintType::shadow)
              continue;
            render::SceneDraw pass{resourceId, frame, drawX, drawY};
            pass.viewport = viewport;
            pass.clip = true;
            switch (pt) {
            case assets::SpritePrintType::normal:
              pass.composite.mode = render::CompositeMode::copy;
              applyLayerPalette(pass, layer.colorLut, blueFx, step.lightAdjuster);
              fxPasses.push_back(std::move(pass));
              break;
            case assets::SpritePrintType::trans25:
              pass.composite.mode = render::CompositeMode::quarterSource;
              applyLayerPalette(pass, layer.colorLut, blueFx, step.lightAdjuster);
              fxPasses.push_back(std::move(pass));
              break;
            case assets::SpritePrintType::trans50:
              pass.composite.mode = render::CompositeMode::half;
              applyLayerPalette(pass, layer.colorLut, blueFx, step.lightAdjuster);
              fxPasses.push_back(std::move(pass));
              break;
            case assets::SpritePrintType::trans75:
              pass.composite.mode = render::CompositeMode::quarterDestination;
              applyLayerPalette(pass, layer.colorLut, blueFx, step.lightAdjuster);
              fxPasses.push_back(std::move(pass));
              break;
            case assets::SpritePrintType::inc:
              pass.composite.mode = render::CompositeMode::additive;
              applyLayerPalette(pass, layer.colorLut, blueFx, step.lightAdjuster);
              fxPasses.push_back(std::move(pass));
              break;
            case assets::SpritePrintType::outlineGold:
            case assets::SpritePrintType::outlineBlue:
            case assets::SpritePrintType::outlinePink: {
              if (!indexed)
                break;
              const auto &art = sprite->frames[frame];
              const auto left = std::int64_t(drawX) - art.originX;
              if (art.opaqueRuns.empty() || left < viewport.left ||
                  left + art.width > viewport.right) {
                break;
              }
              std::array<std::uint32_t, 3> rgb{244u, 198u, 13u};
              if (pt == assets::SpritePrintType::outlineBlue)
                rgb = {10u, 10u, 255u};
              else if (pt == assets::SpritePrintType::outlinePink)
                rgb = {214u, 95u, 172u};
              const auto word =
                  render::tintColour565(rgb[0], rgb[1], rgb[2], std::clamp(shade, -127, 127));
              pass.composite.mode = render::CompositeMode::tintOutline;
              pass.colours.emplace().fill(word);
              fxPasses.push_back(std::move(pass));
              break;
            }
            case assets::SpritePrintType::shimmer2:
            case assets::SpritePrintType::shimmer3:
            case assets::SpritePrintType::shimmer6:
            case assets::SpritePrintType::shimmer8: {
              // Authentic PE32 PRT_SHIMMER_1..8 (kind 15..22, 0x58072d..0x58076a):
              // displace already-drawn destination pixels in-place inside the
              // sprite silhouette rather than re-blitting a second opaque copy
              // of the creature via placeSource.
              if (!sprite || frame >= sprite->frames.size() || sprite->frames[frame].empty())
                break;
              const auto &art = sprite->frames[frame];
              const auto left = std::int64_t(drawX) - art.originX;
              const unsigned amplitude =
                  pt == assets::SpritePrintType::shimmer2   ? 2u
                  : pt == assets::SpritePrintType::shimmer3 ? 3u
                  : pt == assets::SpritePrintType::shimmer6 ? 6u
                                                            : 8u;
              auto &composite = pass.composite;
              composite.mode = render::CompositeMode::displace;
              composite.retainOutsideDisplacement = true;
              pass.wholeOpaqueRunClipping = true;
              const std::uint32_t waveTick = source.tick + source.waveTickOffset;
              if (left < viewport.left || left + art.width > viewport.right) {
                composite.rowPeriod = 16;
                for (unsigned j = 0; j < 16; ++j)
                  composite.rowOffsets[j] = std::abs(8 - int((waveTick + j) & 15u));
              } else {
                static const auto table = reconstruction::startupWaveTableForPrecision<double>();
                composite.rowPeriod = 2 * amplitude;
                composite.rowOffsets =
                    reconstruction::startupWaveOffsets(table, amplitude, waveTick);
              }
              fxPasses.push_back(std::move(pass));
              break;
            }
            case assets::SpritePrintType::water: {
              if (!sprite || frame >= sprite->frames.size() || sprite->frames[frame].empty())
                break;
              const auto &art = sprite->frames[frame];
              const auto left = std::int64_t(drawX) - art.originX;
              const auto top = std::int64_t(drawY) - art.originY;
              if (left < viewport.left || left + art.width >= viewport.right)
                break;
              const auto skip = top < viewport.top ? std::uint32_t(viewport.top - top) : 0u;
              const auto &wt = detail::waterWaveTable();
              pass.composite.mode = render::CompositeMode::displace;
              pass.composite.retainOutsideDisplacement = true;
              pass.composite.rowPeriod = 16;
              const std::uint32_t waveTick = source.tick + source.waveTickOffset;
              for (unsigned j = 0; j < 16; ++j)
                pass.composite.rowOffsets[j] = wt[(j + waveTick + 1u - skip) & 15u];
              fxPasses.push_back(std::move(pass));
              break;
            }
            case assets::SpritePrintType::none:
            case assets::SpritePrintType::shadow:
              break;
            }
          }
        }

        if (!fxPasses.empty()) {
          SceneFrameEntry entry{std::move(fxPasses[0]), key, layer.kind, shade, entity.identity, {}};
          for (std::size_t p = 1; p < fxPasses.size(); ++p)
            entry.continuations.push_back(std::move(fxPasses[p]));
          add(std::move(entry), {});
        } else {
          applyLayerPalette(draw, layer.colorLut, false, 0);
          SceneFrameEntry entry{draw, key, layer.kind, shade, entity.identity, {}};
          if (entity.projectEffectFromCell && layer.kind == 2) {
            passes.clear();
            appendPrinterPasses(passes, resourceId, frame, drawX, drawY,
                                2, shade, 0u, viewport, false, false);
            if (!passes.empty()) {
              entry.draw = std::move(passes[0]);
              for (std::size_t p = 1; p < passes.size(); ++p)
                entry.continuations.push_back(std::move(passes[p]));
            }
          }
          add(std::move(entry), {});
        }
        if (layer.emitGroundShadow && entity.health > 0) {
          if (const auto *shadowSprite = std::get_if<assets::Sprite>(&resource.image);
              shadowSprite && frame < shadowSprite->frames.size() && !shadowSprite->frames[frame].empty()) {
            const auto &f = shadowSprite->frames[frame];
            const int shadowX = drawX;
            const int shadowY = detail::narrow(std::int64_t(drawY) + layer.shadowOffsetY);
            const std::int64_t sLeft = std::int64_t(shadowX) - f.originX;
            const std::int64_t sTop =
                std::int64_t(shadowY) - f.originY + std::int64_t(f.height) / 2;
            const std::int64_t sShift = std::int64_t(f.height) / 2;
            const std::int64_t sRows = (std::int64_t(f.height) + 1) / 2;
            if (sLeft >= viewport.left && sLeft + f.width + sShift <= viewport.right &&
                sTop >= viewport.top && sTop + sRows <= viewport.bottom &&
                sLeft >= 0 && sTop >= 0 &&
                sLeft + f.width + sShift <= session.canvasExtent_[0] &&
                sTop + sRows <= session.canvasExtent_[1]) {
              render::SceneDraw shadowDraw{resourceId, frame, shadowX, shadowY};
              shadowDraw.viewport = viewport;
              shadowDraw.clip = true;
              shadowDraw.composite.mode = render::CompositeMode::projectedShadow;
              const int groundDepthZ = std::max(0, depth.z - layer.shadowOffsetY);
              const auto shadowKey = reconstruction::spriteDepthKey(
                  {depth.x, depth.y, groundDepthZ,
                   detail::narrow(std::int64_t(3) + visitPriority)},
                  camera.view);
              add(SceneFrameEntry{std::move(shadowDraw), shadowKey, 1, shade,
                                  std::nullopt, {}},
                  {});
            }
          }
        }
        if (entity.identity.family == game::Family::creature && !layer.attachment) {
          creaturePickEntries.push_back({
              ScenePickSnapshot::EntryKind::creature, entity.health > 0,
              resolvePickBank(resourceId), ~0u,
              std::uint32_t(frame), ~0u, ~0u,
              drawX, drawY, key,
              entity.identity.slot, entity.identity.generation, std::uint32_t(entity.owner)});
        }
      }
    }
  };
  activeBucket.reset();
  std::vector<std::pair<std::size_t, const SceneEntitySource *>> effectsByCell;
  for (const auto &entity : source.entities) {
    if (source.creatureCells && entity.identity.family == game::Family::creature)
      continue;
    if (!entity.projectEffectFromCell) {
      // Exact Chaos.exe roof/layer cutaway (0x004f8458 / 0x004fbe66): when mode == 0,
      // creatures and effects are submitted inside the per-cell Z loop (0..cutLevel in
      // view 0, 0..cutLevel-1 in views 1..3), so entities on cut-away layers are hidden.
      if (camera.mode == 0u &&
          (camera.view == 0u ? entity.cell.z > int(camera.cutLevel)
                             : entity.cell.z >= int(camera.cutLevel))) {
        continue;
      }
      drawEntity(entity, nullptr);
      continue;
    }
    if (source.mixedCellOrder) {
      if (!entity.effectCellOrder)
        continue;
      const auto &c = entity.cell;
      const auto cell = (std::size_t(c.z) * map.height + c.y) * map.width + c.x;
      effectsByCell.emplace_back(cell, &entity);
      continue;
    }
    const auto &visitList = visits();
    const auto visit = std::find_if(visitList.begin(), visitList.end(), [&](const auto &candidate) {
      return candidate.column == unsigned(entity.cell.x) &&
             candidate.row == unsigned(entity.cell.y) &&
             candidate.layer == unsigned(entity.cell.z);
    });
    if (visit != visitList.end())
      drawEntity(entity, &*visit);
  }
  if (effectsByCell.size() > 1) {
    std::stable_sort(effectsByCell.begin(), effectsByCell.end(),
                     [](const auto &a, const auto &b) {
                       if (a.first != b.first)
                         return a.first < b.first;
                       return a.second->effectCellOrder < b.second->effectCellOrder;
                     });
  }
  if (source.mixedCellOrder) {
    if (!effectsByCell.empty()) {
      const auto &visitList = visits();
      for (std::size_t i = 0; i < visitList.size(); ++i) {
        const std::size_t targetCell = visitList[i].cell;
        auto it = std::lower_bound(
            effectsByCell.begin(), effectsByCell.end(), targetCell,
            [](const auto &entry, std::size_t cell) { return entry.first < cell; });
        if (it == effectsByCell.end() || it->first != targetCell)
          continue;
        activeBucket = std::uint32_t(i * phaseCount + effectPhase);
        const int cellLight = lightAt(visitList[i].column % map.width,
                                      visitList[i].row % map.height,
                                      visitList[i].layer);
        const int shadeFloor = source.creatureCells ? source.creatureCells->ownShadeFloor : -127;
        const bool spectator = source.creatureCells && source.creatureCells->player < 0;
        bool first = true;
        for (; it != effectsByCell.end() && it->first == targetCell; ++it) {
          const auto *entity = it->second;
          if (entity->effectDraw) {
            const auto &ed = *entity->effectDraw;
            if (ed.heightClipped)
              break;
            const bool visible = ed.visible && (shadeFloor < cellLight + 15 || ed.alwaysVisible);
            const bool admitted = visible || (first && spectator);
            first = false;
            if (!admitted)
              continue;
          } else {
            first = false;
          }
          drawEntity(*entity, &visitList[i]);
        }
      }
    }
    auto &mixed = session.mixedScratch_;
    mixed.resize(mixedBuckets.size() + queue.size());
    std::uint32_t offset = 0;
    for (auto &count : bucketCounts) {
      const auto n = count;
      count = offset;
      offset += n;
    }
    for (const auto &[bucket, item] : mixedBuckets)
      mixed[bucketCounts[bucket]++] = item;
    std::copy(queue.begin(), queue.end(), mixed.begin() + mixedBuckets.size());
    queue.swap(mixed);
    activeBucket.reset();
  }
}

} // namespace mnm::scene
