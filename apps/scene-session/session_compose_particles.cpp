#include "session_internal.hpp"
#include "particle_cell_draw.hpp"
#include "../../reconstruction/rendering/particle_publication.hpp"
#include <cmath>
#include <stdexcept>

namespace mnm::scene {
namespace detail {

bool clipTrail3D(std::int32_t &x0, std::int32_t &y0, std::int32_t &z0,
                 std::int32_t &x1, std::int32_t &y1, std::int32_t &z1,
                 std::int32_t xmin, std::int32_t xmax, std::int32_t ymin,
                 std::int32_t ymax, std::int32_t zmin, std::int32_t zmax) {
  const auto code = [&](std::int32_t x, std::int32_t y, std::int32_t z) -> unsigned {
    unsigned c = 0;
    if (z < zmin) c |= 32u;
    if (z > zmax) c |= 16u;
    if (x < xmin) c |= 8u;
    if (x > xmax) c |= 4u;
    if (y < ymin) c |= 2u;
    if (y > ymax) c |= 1u;
    return c;
  };
  // Exact 0x4dfd00 Cohen-Sutherland: z -> x -> y outcode order, float deltas,
  // multiply-before-divide with truncate-after-add relative to the clipped endpoint.
  for (int iter = 0; iter < 32; ++iter) {
    const unsigned c0 = code(x0, y0, z0), c1 = code(x1, y1, z1);
    if ((c0 | c1) == 0) return true;
    if ((c0 & c1) != 0) return false;
    const float dx = float(x1 - x0), dy = float(y1 - y0), dz = float(z1 - z0);
    const auto clipPoint = [&](unsigned out, std::int32_t &px, std::int32_t &py, std::int32_t &pz) {
      if (out & 32u) {
        py = int(double(zmin - pz) * double(dy) / double(dz) + double(py));
        px = int(double(zmin - pz) * double(dx) / double(dz) + double(px));
        pz = zmin;
      } else if (out & 16u) {
        py = int(double(zmax - pz) * double(dy) / double(dz) + double(py));
        px = int(double(zmax - pz) * double(dx) / double(dz) + double(px));
        pz = zmax;
      } else if (out & 8u) {
        py = int(double(xmin - px) * double(dy) / double(dx) + double(py));
        pz = int(double(xmin - px) * double(dz) / double(dx) + double(pz));
        px = xmin;
      } else if (out & 4u) {
        py = int(double(xmax - px) * double(dy) / double(dx) + double(py));
        pz = int(double(xmax - px) * double(dz) / double(dx) + double(pz));
        px = xmax;
      } else if (out & 2u) {
        px = int(double(ymin - py) * double(dx) / double(dy) + double(px));
        pz = int(double(ymin - py) * double(dz) / double(dy) + double(pz));
        py = ymin;
      } else {
        px = int(double(ymax - py) * double(dx) / double(dy) + double(px));
        pz = int(double(ymax - py) * double(dz) / double(dy) + double(pz));
        py = ymax;
      }
    };
    if (c0) clipPoint(c0, x0, y0, z0);
    else clipPoint(c1, x1, y1, z1);
  }
  return false;
}

bool clipTrail2D(std::int32_t &x0, std::int32_t &y0,
                 std::int32_t &x1, std::int32_t &y1,
                 std::int32_t left, std::int32_t top,
                 std::int32_t right, std::int32_t bottom) {
  const auto code = [&](std::int32_t x, std::int32_t y) -> unsigned {
    unsigned c = 0;
    if (x < left) c |= 8u;
    if (x > right) c |= 4u;
    if (y < top) c |= 2u;
    if (y > bottom) c |= 1u;
    return c;
  };
  for (int iter = 0; iter < 16; ++iter) {
    const unsigned c0 = code(x0, y0), c1 = code(x1, y1);
    if ((c0 | c1) == 0) return true;
    if ((c0 & c1) != 0) return false;
    const float dx = float(x1 - x0), dy = float(y1 - y0);
    const auto clipPoint = [&](unsigned out, std::int32_t &px, std::int32_t &py) {
      if (out & 8u) {
        py = int(double(left - px) * double(dy) / double(dx) + double(py));
        px = left;
      } else if (out & 4u) {
        py = int(double(right - px) * double(dy) / double(dx) + double(py));
        px = right;
      } else if (out & 2u) {
        px = int(double(top - py) * double(dx) / double(dy) + double(px));
        py = top;
      } else {
        px = int(double(bottom - py) * double(dx) / double(dy) + double(px));
        py = bottom;
      }
    };
    if (c0) clipPoint(c0, x0, y0);
    else clipPoint(c1, x1, y1);
  }
  return false;
}

} // namespace detail

void SceneSession::ComposeContext::composeParticlesAndTrails() {
  if (source.particles) {
    const auto &particles = *source.particles;
    const auto &flies = particles.flies;
    const auto rows = planParticleCellDraws(particles, map, camera, *source.terrainPlayer);
    const auto &region = particles.clip;
    const render::Rect particleClip{region.left, region.top, region.right, region.bottom};
    for (const auto &row : rows) {
      const auto &particle = particles.objects[row.slot];
      if (particle.raster == SceneParticleRaster::unsupported)
        throw std::invalid_argument("Admitted World particle has unsupported raster state");
      const bool fly = particle.raster == SceneParticleRaster::fly && particle.ownerVisible;
      const bool cure = particle.raster == SceneParticleRaster::cure && particle.ownerVisible;
      const bool subvert = particle.raster == SceneParticleRaster::subvert && particle.ownerVisible;
      const bool fadingGib = particle.raster == SceneParticleRaster::fadingGib;
      std::optional<render::CompositeMode> colour;
      switch (particle.raster) {
        case SceneParticleRaster::colourCopy: colour = render::CompositeMode::copy; break;
        case SceneParticleRaster::quarterDestination: colour = render::CompositeMode::quarterDestination; break;
        case SceneParticleRaster::half: colour = render::CompositeMode::half; break;
        case SceneParticleRaster::quarterSource: colour = render::CompositeMode::quarterSource; break;
        case SceneParticleRaster::extendedColour:
          switch (particle.extendedMode) {
            case 0: colour = render::CompositeMode::copy; break;
            case 1: colour = render::CompositeMode::quarterDestination; break;
            case 2: colour = render::CompositeMode::half; break;
            case 3: colour = render::CompositeMode::quarterSource; break;
            default: throw std::invalid_argument("Unsupported extended colour particle mode");
          }
          break;
        default: break;
      }
      const bool additive = particle.raster == SceneParticleRaster::additive ||
          particle.raster == SceneParticleRaster::extendedAdditive;
      const bool extRect = particle.raster == SceneParticleRaster::extendedColour ||
          particle.raster == SceneParticleRaster::extendedAdditive;
      const int maxExtent = extRect ? 64 : 2;
      if ((colour || additive) &&
          (particle.width < 1 || particle.width > maxExtent ||
           particle.height < 1 || particle.height > maxExtent))
        throw std::invalid_argument("World particle rectangle extent");
      render::SceneDraw draw{};
      SceneParticleRngKind rngKind = SceneParticleRngKind::none;
      if (fly) {
        if (!flies.resource || !flies.frames)
          throw std::invalid_argument("Visible World fly lacks a bound sprite bank");
        draw.resource = *flies.resource;
        rngKind = SceneParticleRngKind::fly;
      } else if (cure) {
        if (!particles.cure.resource || !particles.cure.frames)
          throw std::invalid_argument("Visible World cure particle lacks a bound sprite bank");
        draw.resource = *particles.cure.resource;
        rngKind = SceneParticleRngKind::cure;
      } else if (subvert) {
        if (!particles.subvert.resource || !particles.subvert.frames)
          throw std::invalid_argument("Visible World subvert particle lacks a bound sprite bank");
        draw.resource = *particles.subvert.resource;
        rngKind = SceneParticleRngKind::subvert;
      } else if (fadingGib) {
        if (!particle.gib || !particle.gib->resource)
          throw std::invalid_argument("Visible World fading gib lacks a bound sprite bank");
        const auto &gib = *particle.gib;
        const auto &gibRes = session.load(*gib.resource);
        if (gib.frame >= gibRes.frameCount())
          throw std::out_of_range("World fading gib frame");
        draw.resource = *gib.resource;
        draw.frame = gib.frame;
        draw.composite.mode = gib.phase > 75u ? render::CompositeMode::copy :
            gib.phase > 50u ? render::CompositeMode::quarterDestination :
            gib.phase > 25u ? render::CompositeMode::half : render::CompositeMode::quarterSource;
        if (const auto *sprite = std::get_if<assets::Sprite>(&gibRes.image);
            sprite && sprite->storage == assets::SpriteStorage::indexed8 &&
            !sprite->frames.at(gib.frame).empty() && !session.manifest_.paletteModes.empty())
          session.palettes_.apply(draw, defaultPaletteOrdinal(), gib.shade);
      }
      if (colour) {
        draw.composite.mode = *colour;
        if (particle.raster == SceneParticleRaster::extendedColour) {
          const auto count = std::size_t(particle.width) * particle.height;
          if (particle.extendedPixels.size() < count)
            throw std::invalid_argument("Extended colour particle pixel count");
          std::vector<std::uint32_t> pixels(count);
          for (std::size_t k = 0; k < count; ++k)
            pixels[k] = particle.extendedPixels[k];
          draw.colourRectangle = render::ColourRectangle{{particle.width, particle.height, std::move(pixels)}};
        } else {
          const auto begin = particle.rasterWords.begin();
          draw.colourRectangle = render::ColourRectangle{{particle.width, particle.height,
              {begin, begin + particle.width * particle.height}}};
        }
      }
      if (additive)
        draw.additive = render::AdditiveRectangle{particle.width, particle.height,
            {particle.rasterWords[0], particle.rasterWords[1], particle.rasterWords[2]}};
      draw.anchorX = row.x;
      draw.anchorY = row.y;
      draw.viewport = particleClip;
      const bool rasterize = fly || cure || subvert || fadingGib || colour || additive;
      SceneFrameEntry entry{draw, row.depth, 8, 0, {}, {}, false, rasterize, row.slot, rngKind};
      add(std::move(entry), {});
    }
  }
  if (source.trails && !source.trails->segments.empty()) {
    const auto &trails = *source.trails;
    if (!trails.resource || !trails.frames)
      throw std::invalid_argument("World trails lack a bound Lines.spr resource");
    const auto &trailRes = session.load(*trails.resource);
    const auto *trailSprite = std::get_if<assets::Sprite>(&trailRes.image);
    if (!trailSprite || trailSprite->frames.size() != trails.frames)
      throw std::invalid_argument("World trail sprite bank mismatch");
    const reconstruction::ParticleCamera pose{
        camera.view, int(map.width), int(map.height), camera.column, camera.row, camera.f41,
        camera.f45, camera.f49, camera.f4d, camera.f11, camera.f15, camera.f51, camera.f55,
        int(camera.diagonal)};
    const std::int32_t worldW = int(map.width) * 32, worldH = int(map.height) * 32;
    const auto trailClip = source.particles
        ? render::Rect{source.particles->clip.left, source.particles->clip.top,
                       source.particles->clip.right, source.particles->clip.bottom}
        : viewport;
    std::size_t queuedSubsegments = 0;
    const auto floorShift = [](std::int32_t v, unsigned bits) -> std::int32_t {
      const std::int32_t d = 1 << bits;
      return v >= 0 ? (v >> bits) : -(((-v) + d - 1) >> bits);
    };
    for (const auto &seg : trails.segments) {
      if (queuedSubsegments >= 1024u)
        break;
      if (seg.frame >= trailSprite->frames.size())
        throw std::out_of_range("World trail frame out of range");
      std::int32_t x0 = seg.start.x, y0 = seg.start.y, z0 = seg.start.z;
      std::int32_t x1 = seg.end.x, y1 = seg.end.y, z1 = seg.end.z;
      const std::int32_t dx = x0 - x1, dy = y0 - y1;
      if (std::abs(dx) > std::abs(dx + worldW)) x1 -= worldW;
      if (std::abs(dx) > std::abs(dx - worldW)) x1 += worldW;
      if (std::abs(dy) > std::abs(dy + worldH)) y1 -= worldH;
      if (std::abs(dy) > std::abs(dy - worldH)) y1 += worldH;
      std::int32_t cx0 = x0, cy0 = y0, cz0 = z0;
      std::int32_t cx1 = x1, cy1 = y1, cz1 = z1;
      for (int step = 0; step < 256 && queuedSubsegments < 1024u; ++step) {
        const std::int32_t cellX = floorShift(cx0, 5);
        const std::int32_t cellY = floorShift(cy0, 5);
        const std::int32_t cellZ = floorShift(cz0, 4);
        const std::int32_t bx = cellX * 32, by = cellY * 32, bz = cellZ * 16;
        if (!detail::clipTrail3D(cx0, cy0, cz0, cx1, cy1, cz1,
                                 bx - 1, bx + 32, by - 1, by + 32, bz - 1, bz + 16))
          break;
        auto wrapCoord = [](std::int32_t v, std::int32_t period) {
          if (v < 0) return v + period;
          if (v >= period) return v - period;
          return v;
        };
        reconstruction::ParticleObject p0{}, p1{};
        p0.put(4, wrapCoord(cx0, worldW));
        p0.put(8, wrapCoord(cy0, worldH));
        p0.put(12, cz0);
        p1.put(4, wrapCoord(cx1, worldW));
        p1.put(8, wrapCoord(cy1, worldH));
        p1.put(12, cz1);
        auto s0 = reconstruction::projectOriginalParticle(pose, p0);
        auto s1 = reconstruction::projectOriginalParticle(pose, p1);
        if (std::abs(s1[0] - s0[0]) <= 64 && std::abs(s1[1] - s0[1]) <= 48) {
          std::int32_t sx0 = s0[0], sy0 = s0[1], sx1 = s1[0], sy1 = s1[1];
          if (detail::clipTrail2D(sx0, sy0, sx1, sy1,
                                  trailClip.left, trailClip.top, trailClip.right, trailClip.bottom)) {
            ++queuedSubsegments;
            const auto wrappedCellX = ((cellX % int(map.width)) + int(map.width)) % int(map.width);
            const auto wrappedCellY = ((cellY % int(map.height)) + int(map.height)) % int(map.height);
            const auto priority = reconstruction::particlePublicationPriority(pose, wrappedCellX, wrappedCellY);
            const auto depth = reconstruction::spriteDepthKey({bx + 16, by + 16, bz + 1, priority}, camera.view);
            render::SceneDraw placeholder{*trails.resource, seg.frame, 0, 0};
            placeholder.viewport = trailClip;
            SceneFrameEntry entry{placeholder, depth, 9, seg.shade, {}, {}, false, true, {},
                                  SceneParticleRngKind::none,
                                  SceneTrailEntry{sx0, sy0, sx1, sy1, seg.frame, seg.shade, seg.palette, *trails.resource}};
            add(std::move(entry), {});
          }
        }
        if (cx1 == x1 && cy1 == y1 && cz1 == z1)
          break;
        cx0 = cx1; cy0 = cy1; cz0 = cz1;
        cx1 = x1; cy1 = y1; cz1 = z1;
      }
    }
  }
}

} // namespace mnm::scene
