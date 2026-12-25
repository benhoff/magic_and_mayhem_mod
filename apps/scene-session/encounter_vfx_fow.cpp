#include "encounter_vfx_fow.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

namespace mnm::scene {
namespace {

bool pointNearViewport(float x, float y, render::Rect vp, float margin = 128.0f) {
  return std::isfinite(x) && std::isfinite(y) &&
         x >= float(vp.left) - margin && x <= float(vp.right) + margin &&
         y >= float(vp.top) - margin && y <= float(vp.bottom) + margin;
}

std::pair<render::Rgb8, render::Rgb8> hazardColors(unsigned spellId) {
  using render::Rgb8;
  switch (spellId) {
  case 33: return {Rgb8{123, 230, 76}, Rgb8{85, 190, 50}};   // Gooey Blob
  case 35: return {Rgb8{76, 201, 106}, Rgb8{50, 155, 76}};   // Tangle Vine
  case 58: return {Rgb8{255, 118, 42}, Rgb8{225, 72, 20}};   // Fire
  case 65: return {Rgb8{155, 224, 67}, Rgb8{108, 172, 38}};  // Pestilence
  case 68: return {Rgb8{143, 148, 214}, Rgb8{102, 106, 178}};// Sloth
  case 75: return {Rgb8{191, 230, 255}, Rgb8{135, 196, 240}};// Tornado
  case 76: return {Rgb8{212, 107, 255}, Rgb8{164, 68, 218}}; // Terror
  case 77: return {Rgb8{127, 224, 245}, Rgb8{84, 182, 210}}; // Magic Mist
  case 81: return {Rgb8{255, 226, 122}, Rgb8{225, 178, 72}}; // Judgement
  default: return {Rgb8{255, 132, 54}, Rgb8{210, 84, 28}};
  }
}

render::Rgb8 totemColor(unsigned spellId) {
  using render::Rgb8;
  switch (spellId) {
  case 69: return Rgb8{108, 242, 168}; // Totem of Life
  case 70: return Rgb8{124, 198, 255}; // Guardian
  case 91: return Rgb8{242, 109, 125}; // Totem of Fear
  default: return Rgb8{227, 150, 255}; // Lorelei / other
  }
}

std::pair<render::Rgb8, render::Rgb8> creatureProjectileColors(unsigned spellId) {
  using render::Rgb8;
  switch (spellId) {
  case 93: return {Rgb8{255, 238, 156}, Rgb8{224, 172, 64}};  // Arrow
  case 94: return {Rgb8{220, 216, 208}, Rgb8{140, 136, 128}}; // Stone
  case 95: return {Rgb8{240, 246, 255}, Rgb8{168, 182, 204}}; // Spear
  case 96: return {Rgb8{166, 250, 118}, Rgb8{84, 186, 48}};   // Quill
  case 97: return {Rgb8{232, 174, 255}, Rgb8{164, 78, 230}};  // Hypnotic Gaze
  case 98: return {Rgb8{180, 244, 255}, Rgb8{72, 188, 255}};  // Magic Arrow
  case 99: return {Rgb8{255, 232, 160}, Rgb8{255, 96, 28}};   // Fire Attack
  case 100: return {Rgb8{236, 252, 255}, Rgb8{92, 206, 255}}; // Bolt Lightning
  default: return {Rgb8{255, 232, 148}, Rgb8{220, 148, 56}};
  }
}

std::pair<float, float> computeTrailTail(float headX, float headY,
                                         float refX, float refY,
                                         float defaultDx, float defaultDy,
                                         float maxLen) {
  float dx = refX - headX;
  float dy = refY - headY;
  const float len = std::hypot(dx, dy);
  if (len < 1.5f) {
    dx = defaultDx;
    dy = defaultDy;
  } else if (len > maxLen) {
    const float s = maxLen / len;
    dx *= s;
    dy *= s;
  }
  return {headX + dx, headY + dy};
}

bool ownerIsAllied(const command_session::Continuation &state, int owner) {
  const int local = state.world.localOwner;
  if (owner == local)
    return true;
  if (local >= 0 && local < 8 && owner >= 0 && owner < 8)
    return state.world.relation[local][owner] != 0;
  return false;
}

// Distinguishes 0/1/2 minimap visibility grids from 0..255 PE32 light visibility
// grids (where 0 = unexplored, 1..128 = explored shroud <= ambient, 129..255 = live).
struct VisibilityGridView {
  const std::uint8_t *data = nullptr;
  int width = 0;
  int height = 0;
  bool active = false;
  bool lightScale = false;

  static VisibilityGridView make(const std::vector<std::uint8_t> &grid,
                                 int w, int h, bool enabled) {
    VisibilityGridView v;
    if (!enabled || w <= 0 || h <= 0 ||
        grid.size() != static_cast<std::size_t>(w) * static_cast<std::size_t>(h)) {
      return v;
    }
    v.data = grid.data();
    v.width = w;
    v.height = h;
    v.active = true;
    for (std::uint8_t b : grid) {
      if (b > 2u) {
        v.lightScale = true;
        break;
      }
    }
    return v;
  }

  std::uint8_t raw(int x, int y) const {
    if (!active)
      return 255u;
    if (x < 0 || x >= width || y < 0 || y >= height)
      return 0u;
    return data[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                static_cast<std::size_t>(x)];
  }

  bool isExplored(int x, int y) const {
    if (!active)
      return true;
    return raw(x, y) > 0u;
  }

  bool isLive(int x, int y) const {
    if (!active)
      return true;
    const std::uint8_t v = raw(x, y);
    return lightScale ? (v > 128u) : (v >= 2u);
  }
};

} // namespace

render::SpellVfxFrame buildEncounterSpellVfxFrame(
    const command_session::Continuation &state,
    const reconstruction::TerrainCamera &camera,
    render::Rect viewport,
    const std::vector<encounter::MissionPortal> *missionPortals,
    double visualTickOffset,
    const std::vector<encounter::RealmPowerSite> *powerSites,
    const std::vector<std::uint8_t> &visibilityStates,
    bool enableFogOfWar,
    bool suppressFallbackLightningBeams) {
  render::SpellVfxFrame frame;
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 ||
      dims.z <= 0 || dims.z > 32) {
    return frame;
  }
  const auto vis =
      VisibilityGridView::make(visibilityStates, dims.x, dims.y, enableFogOfWar);

  const reconstruction::TerrainViewProjection proj(
      static_cast<std::uint32_t>(dims.x),
      static_cast<std::uint32_t>(dims.y),
      camera);
  auto projectFine = [&](int fx, int fy, int fz) -> std::pair<float, float> {
    const auto p = proj.project(fx, fy, fz);
    return {static_cast<float>(p[0]), static_cast<float>(p[1])};
  };
  auto projectCell = [&](command_session::model::Cell c) -> std::pair<float, float> {
    return projectFine(c.x * 32 + 16, c.y * 32 + 16, c.z * 16);
  };

  const unsigned tick = state.native.tick;
  const double visualTick = std::max(0.0, double(tick) + visualTickOffset);
  const float hazardPhase = static_cast<float>(std::fmod(visualTick, 24.0) / 24.0);
  const float totemPhase = static_cast<float>(std::fmod(visualTick, 32.0) / 32.0);

  // 1. Observation points are logical visibility anchors only in Chaos.exe
  //    (no synthetic ground rings around mission portals or sight beacons).

  // 2. Stage S6 extended wizard effects (hazards, totems, lightning, projectiles,
  //    bombardment, terrain edits, targeted buffs/debuffs).
  if (state.native.wizards) {
    const auto &wiz = *state.native.wizards;
    for (std::size_t ei = 0; ei < wiz.effects.size(); ++ei) {
      const auto &e = wiz.effects[ei];
      if (!e.active || !e.extended)
        continue;
      const auto &ex = *e.extended;
      const bool alliedEffect = ownerIsAllied(state, int(ex.owner));
      const auto allowEffectCell = [&](int cx, int cy) -> bool {
        return alliedEffect ? vis.isExplored(cx, cy) : vis.isLive(cx, cy);
      };
      switch (ex.kind) {
      case command_session::NativeExtendedEffectKind::persistentZone: {
        // Gooey Blob (33), Tangle Vine (35), Fire (58), Tornado (75), and Magic Mist (77)
        // render via authentic effectani.cfg sprites in EncounterScene (no flat procedural ring).
        if (e.spell == 33u || e.spell == 35u || e.spell == 58u || e.spell == 75u ||
            e.spell == 77u) {
          break;
        }
        if (!allowEffectCell(ex.aim.x, ex.aim.y))
          break;
        const auto [cx, cy] = projectCell(ex.aim);
        if (!pointNearViewport(cx, cy, viewport, 180.0f))
          break;
        const auto [rim, fill] = hazardColors(e.spell);
        const float rx = std::clamp(static_cast<float>(ex.radius) * 18.0f, 24.0f, 160.0f);
        frame.groundRings.push_back(
            render::makeHazardRing(cx, cy, rx, rx * 0.5f, rim, fill, hazardPhase));
        break;
      }
      case command_session::NativeExtendedEffectKind::totem: {
        // Totem of Life (69), Guardian (70), Totem of Fear (91), and Lorelei (92)
        // render via authentic ANI_24/25/26 sprites in EncounterScene (no flat procedural ring).
        if (e.spell == 69u || e.spell == 70u || e.spell == 91u || e.spell == 92u)
          break;
        if (!allowEffectCell(ex.aim.x, ex.aim.y))
          break;
        const auto [cx, cy] = projectCell(ex.aim);
        if (!pointNearViewport(cx, cy, viewport, 160.0f))
          break;
        const float rx = std::clamp(static_cast<float>(ex.radius) * 16.0f, 22.0f, 140.0f);
        frame.groundRings.push_back(
            render::makeTotemRing(cx, cy, rx, rx * 0.5f, totemColor(e.spell), totemPhase));
        break;
      }
      case command_session::NativeExtendedEffectKind::lightning: {
        if (suppressFallbackLightningBeams)
          break;
        std::vector<command_session::model::Cell> cells;
        std::vector<std::pair<float, float>> pts;
        cells.push_back(ex.origin);
        pts.push_back(projectCell(ex.origin));
        for (const auto &tc : ex.trailCells) {
          cells.push_back(tc);
          pts.push_back(projectCell(tc));
        }
        if (pts.size() == 1) {
          cells.push_back(ex.aim);
          pts.push_back(projectCell(ex.aim));
        }
        for (std::size_t k = 1; k < pts.size(); ++k) {
          if (!allowEffectCell(cells[k - 1].x, cells[k - 1].y) &&
              !allowEffectCell(cells[k].x, cells[k].y)) {
            continue;
          }
          const auto [x0, y0] = pts[k - 1];
          const auto [x1, y1] = pts[k];
          if (!pointNearViewport(x0, y0, viewport) &&
              !pointNearViewport(x1, y1, viewport)) {
            continue;
          }
          render::VfxBeam beam;
          beam.x0 = x0;
          beam.y0 = y0 - 12.0f;
          beam.x1 = x1;
          beam.y1 = y1 - 12.0f;
          beam.coreColor = render::Rgb8{242, 250, 255};
          beam.glowColor = render::Rgb8{84, 194, 255};
          beam.coreRadius = 1.6f;
          beam.glowRadius = 4.8f;
          beam.jaggedness = 8.5f;
          beam.segments = 8u;
          beam.seed = static_cast<std::uint32_t>(
              (tick + 1u) * 2654435761u ^ static_cast<std::uint32_t>(ei * 31u + k * 97u + e.spell * 13u));
          beam.intensity = 255u;
          frame.beams.push_back(beam);
        }
        break;
      }
      case command_session::NativeExtendedEffectKind::areaProjectile: {
        const int cellX = e.placement.active ? (static_cast<int>(e.placement.units[0]) >> 5) : ex.aim.x;
        const int cellY = e.placement.active ? (static_cast<int>(e.placement.units[1]) >> 5) : ex.aim.y;
        if (!allowEffectCell(cellX, cellY))
          break;
        const auto [hx, hy] = e.placement.active
                                  ? projectFine(static_cast<int>(e.placement.units[0]),
                                                static_cast<int>(e.placement.units[1]),
                                                static_cast<int>(e.placement.units[2]))
                                  : projectCell(ex.aim);
        if (!pointNearViewport(hx, hy, viewport, 96.0f))
          break;
        const auto [ox, oy] = projectCell(ex.origin);
        const auto [tx, ty] = computeTrailTail(hx, hy, ox, oy, -14.0f, -8.0f, 34.0f);
        const bool arcane = e.spell == 73u || e.spell == 83u || e.spell == 86u;
        render::VfxProjectileTrail trail;
        trail.headX = hx;
        trail.headY = hy;
        trail.tailX = tx;
        trail.tailY = ty;
        trail.headColor = arcane ? render::Rgb8{216, 248, 255} : render::Rgb8{255, 242, 188};
        trail.tailColor = arcane ? render::Rgb8{76, 186, 255} : render::Rgb8{255, 96, 24};
        trail.headRadius = 4.0f;
        trail.tailRadius = 1.4f;
        trail.intensity = 215u;
        trail.seed = static_cast<std::uint32_t>((tick + 1u) * 19u + ei * 37u + e.spell);
        trail.sparks = true;
        frame.projectiles.push_back(trail);
        break;
      }
      case command_session::NativeExtendedEffectKind::bombardment: {
        // Exact Chaos.exe: Storm Lightning (88, ET 0x09) spawns child SPELL_72 bolts
        // via Pe32LightningPool, and Meteor Shower (34, ET 0x22) spawns child ET 0x23
        // descending meteor sprites ([ANI_55]/[ANI_56]) — neither draws an artificial
        // procedural ground ellipse or fixed center laser beam.
        if (e.spell == 88u || e.spell == 34u)
          break;
        if (!allowEffectCell(ex.aim.x, ex.aim.y))
          break;
        const auto [cx, cy] = projectCell(ex.aim);
        if (!pointNearViewport(cx, cy, viewport, 180.0f))
          break;
        const render::Rgb8 rim{255, 108, 46};
        const render::Rgb8 fill{210, 64, 20};
        const float rx = std::clamp(static_cast<float>(ex.radius) * 18.0f, 28.0f, 150.0f);
        frame.groundRings.push_back(
            render::makeHazardRing(cx, cy, rx, rx * 0.5f, rim, fill, hazardPhase));
        const float skyX = cx - 26.0f + static_cast<float>(tick & 7u) * 3.5f;
        const float skyY = cy - 78.0f;
        render::VfxProjectileTrail meteor;
        meteor.tailX = skyX;
        meteor.tailY = skyY;
        meteor.headX = cx;
        meteor.headY = cy;
        meteor.headColor = render::Rgb8{255, 244, 196};
        meteor.tailColor = render::Rgb8{255, 92, 24};
        meteor.headRadius = 6.5f;
        meteor.tailRadius = 1.8f;
        meteor.intensity = 255u;
        meteor.seed = static_cast<std::uint32_t>((tick + 1u) * 3571u + ei * 41u);
        meteor.sparks = true;
        frame.projectiles.push_back(meteor);
        break;
      }
      case command_session::NativeExtendedEffectKind::terrainEdit: {
        // Bury (38) renders its authentic PE32 3D ANI_51 sparkle curtain in EncounterScene
        // (0x004a02e0 -> Effect 0x2c/0x2d), and Tangle Seed ET 0x28 renders [ANI_31] directly,
        // without an artificial yellow ground ring.
        if (e.spell == 38u ||
            (e.placement.active && e.placement.type == 0x28u))
          break;
        if (!allowEffectCell(ex.aim.x, ex.aim.y))
          break;
        const auto [cx, cy] = projectCell(ex.aim);
        if (!pointNearViewport(cx, cy, viewport, 140.0f))
          break;
        if (e.placement.active && e.placement.type == 0x0bu) {
          // Exact Chaos.exe 0x00468ea2 -> 0x0048d417 (ET 0x0b Holy Water radial wave):
          // expanding radiant golden-white cleansing wave across radius 6.
          const float progress =
              std::clamp(static_cast<float>(6u - std::min(6u, ex.remainingTicks)) / 5.0f,
                         0.15f, 1.0f);
          const float rx = std::clamp(24.0f + progress * 96.0f, 24.0f, 128.0f);
          render::VfxGroundRing wave = render::makeHazardRing(
              cx, cy, rx, rx * 0.5f, render::Rgb8{255, 250, 210},
              render::Rgb8{255, 224, 128}, progress);
          wave.thickness = 2.6f;
          wave.rimAlpha = static_cast<std::uint8_t>(std::lround(235.0f * (1.15f - 0.5f * progress)));
          wave.fillAlpha = static_cast<std::uint8_t>(std::lround(72.0f * (1.1f - 0.6f * progress)));
          frame.groundRings.push_back(wave);
          break;
        }
        const render::Rgb8 tint{255, 224, 134};
        const float rx = std::clamp(static_cast<float>(ex.radius) * 16.0f, 24.0f, 120.0f);
        frame.groundRings.push_back(
            render::makeCastWindupRing(cx, cy, rx, rx * 0.5f, 0.75f, tint));
        break;
      }
      case command_session::NativeExtendedEffectKind::targetedBuff:
      case command_session::NativeExtendedEffectKind::targetedDebuff: {
        // Spells bound to authentic effectani.cfg sprites + PrintFX (Disenchant 43, Earthbind 44,
        // Lure 50, Subversion 54, Sloth 68, Iron Skin 74, Lucifer's Farewell 79, Haste 82)
        // do not emit synthetic procedural ground ellipses in Chaos.exe.
        if (e.spell == 43u || e.spell == 44u || e.spell == 50u || e.spell == 54u ||
            e.spell == 68u || e.spell == 74u || e.spell == 79u || e.spell == 82u) {
          break;
        }
        if (!allowEffectCell(ex.aim.x, ex.aim.y))
          break;
        const auto [cx, cy] = projectCell(ex.aim);
        if (!pointNearViewport(cx, cy, viewport, 96.0f))
          break;
        const bool isBuff = ex.kind == command_session::NativeExtendedEffectKind::targetedBuff;
        const render::Rgb8 tint = isBuff ? render::Rgb8{124, 198, 255}
                                         : render::Rgb8{224, 112, 255};
        const float pulse = static_cast<float>(tick & 7u) / 7.0f;
        frame.groundRings.push_back(
            render::makeCastWindupRing(cx, cy, 24.0f, 12.0f, 0.5f + 0.5f * pulse, tint));
        break;
      }
      case command_session::NativeExtendedEffectKind::none:
      default:
        break;
      }
    }

    // 3. Wizard cast-windup auras (player and visible enemy wizards).
    for (const auto &ctrl : wiz.controllers) {
      if (!ctrl.pendingCast)
        continue;
      if (ctrl.actor >= state.world.creatures.size())
        continue;
      const auto &ai = state.world.creatures[ctrl.actor].ai;
      if (!ai.active || ai.health <= 0)
        continue;
      const bool allied = ownerIsAllied(state, ai.owner);
      if (!allied && state.native.ownerVisibility && !ai.visible[0])
        continue;
      if (vis.active && !(allied ? vis.isExplored(ai.position.x, ai.position.y)
                                 : vis.isLive(ai.position.x, ai.position.y)))
        continue;
      const auto [cx, cy] = projectCell(ai.position);
      if (!pointNearViewport(cx, cy, viewport, 96.0f))
        continue;
      const auto &pc = *ctrl.pendingCast;
      const unsigned total = std::max(1u, pc.totalTicks);
      const unsigned done = total > pc.remainingTicks ? (total - pc.remainingTicks) : 0u;
      const float progress = static_cast<float>(done) / static_cast<float>(total);
      render::Rgb8 aura{255, 224, 134};
      if (pc.spell < wiz.spellMeta.size()) {
        const unsigned align = wiz.spellMeta[pc.spell].alignment;
        if (align == 0u)
          aura = render::Rgb8{124, 206, 255}; // Law
        else if (align == 2u)
          aura = render::Rgb8{255, 112, 128}; // Chaos
      }
      frame.groundRings.push_back(
          render::makeCastWindupRing(cx, cy, 28.0f, 14.0f, progress, aura));
    }
  }

  // 4. Stage S5 creature ranged projectiles (SPELL_93..100).
  // Physical projectiles (93 Arrow, 94 Stone, 95 Spear, 96 Quill) render via their
  // authentic effectani.cfg sprites in native_source.cpp; keep subtle glow trails
  // only for magical/gaze creature bolts (97..100).
  for (std::size_t pi = 0; pi < state.native.projectiles.size(); ++pi) {
    const auto &pr = state.native.projectiles[pi];
    if (!pr.active || !pr.placement.active)
      continue;
    if (pr.spell >= 93u && pr.spell <= 96u)
      continue;
    const bool alliedProj =
        pr.attacker < state.world.creatures.size() &&
        ownerIsAllied(state, state.world.creatures[pr.attacker].ai.owner);
    const int pCellX = static_cast<int>(pr.placement.units[0]) >> 5;
    const int pCellY = static_cast<int>(pr.placement.units[1]) >> 5;
    if (vis.active && !(alliedProj ? vis.isExplored(pCellX, pCellY)
                                   : vis.isLive(pCellX, pCellY)))
      continue;
    const auto [hx, hy] = projectFine(static_cast<int>(pr.placement.units[0]),
                                      static_cast<int>(pr.placement.units[1]),
                                      static_cast<int>(pr.placement.units[2]));
    if (!pointNearViewport(hx, hy, viewport, 96.0f))
      continue;
    float refX = hx - 12.0f;
    float refY = hy - 6.0f;
    if (pr.attacker < state.world.creatures.size()) {
      const auto [ax, ay] = projectCell(state.world.creatures[pr.attacker].ai.position);
      refX = ax;
      refY = ay;
    }
    const auto [tx, ty] = computeTrailTail(hx, hy, refX, refY, -12.0f, -6.0f, 24.0f);
    const auto [headCol, tailCol] = creatureProjectileColors(pr.spell);
    render::VfxProjectileTrail trail;
    trail.headX = hx;
    trail.headY = hy;
    trail.tailX = tx;
    trail.tailY = ty;
    trail.headColor = headCol;
    trail.tailColor = tailCol;
    trail.headRadius = pr.spell >= 98u ? 5.2f : 4.2f;
    trail.tailRadius = 1.2f;
    trail.intensity = 245u;
    trail.seed = static_cast<std::uint32_t>((tick + 1u) * 29u + pi * 61u + pr.spell);
    trail.sparks = pr.spell >= 97u;
    frame.projectiles.push_back(trail);
  }

  // 5. Open scripted campaign mission portals render natively via Chaos.exe
  //    Terrain tile 0x16e pedestal + Effect 0x4e (Effects10.ani seq 2) +
  //    4-quadrant Effect 0x3f (Effects8.ani seq 1..4) in EncounterScene.
  (void)missionPortals;

  // Place-of-Power charging renders natively via Chaos.exe Effect Type 0x11
  // (Effects5.ani seq 6, SpritePrinter = TRANSPARENT) in EncounterScene.
  (void)powerSites;

  return frame;
}

render::IsometricFogTransform buildEncounterFogTransform(
    int mapWidth,
    int mapHeight,
    int mapLayers,
    const reconstruction::TerrainCamera &camera) {
  render::IsometricFogTransform t{};
  if (mapWidth <= 0 || mapWidth > 128 || mapHeight <= 0 || mapHeight > 128 ||
      mapLayers <= 0 || mapLayers > 32) {
    return t;
  }
  const reconstruction::TerrainViewProjection proj(
      static_cast<std::uint32_t>(mapWidth),
      static_cast<std::uint32_t>(mapHeight),
      camera);
  const int refX = std::clamp(static_cast<int>(camera.column), 0, mapWidth - 1);
  const int refY = std::clamp(static_cast<int>(camera.row), 0, mapHeight - 1);
  const int refZ = std::clamp(static_cast<int>(camera.f41), 0, mapLayers - 1);
  const auto refScreen = proj.project(refX * 32 + 16, refY * 32 + 16, refZ * 16);

  t.centerX = static_cast<float>(refScreen[0]);
  t.centerY = static_cast<float>(refScreen[1]);
  t.originCellX = static_cast<float>(refX) + 0.5f;
  t.originCellY = static_cast<float>(refY) + 0.5f;

  // Exact inverse Jacobian of TerrainViewProjection::project across views 0..3.
  constexpr float kInv64 = 1.0f / 64.0f;
  constexpr float kInv32 = 1.0f / 32.0f;
  switch (camera.view & 3u) {
  case 0u:
    t.dCellX_dx = kInv64;
    t.dCellX_dy = kInv32;
    t.dCellY_dx = -kInv64;
    t.dCellY_dy = kInv32;
    break;
  case 1u:
    t.dCellX_dx = kInv64;
    t.dCellX_dy = -kInv32;
    t.dCellY_dx = kInv64;
    t.dCellY_dy = kInv32;
    break;
  case 2u:
    t.dCellX_dx = -kInv64;
    t.dCellX_dy = -kInv32;
    t.dCellY_dx = kInv64;
    t.dCellY_dy = -kInv32;
    break;
  case 3u:
  default:
    t.dCellX_dx = -kInv64;
    t.dCellX_dy = kInv32;
    t.dCellY_dx = -kInv64;
    t.dCellY_dy = -kInv32;
    break;
  }
  return t;
}

std::vector<render::DynamicPointLight> buildEncounterDynamicLights(
    const command_session::Continuation &state,
    const reconstruction::TerrainCamera &camera,
    render::Rect viewport,
    const assets::EffectTypeCatalog *effectCatalog,
    const std::vector<encounter::MissionPortal> *missionPortals,
    const std::vector<encounter::RealmPowerSite> *powerSites,
    const std::vector<std::uint8_t> &visibilityStates,
    bool enableFogOfWar) {
  std::vector<render::DynamicPointLight> lights;
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 ||
      dims.z <= 0 || dims.z > 32) {
    return lights;
  }
  const auto vis =
      VisibilityGridView::make(visibilityStates, dims.x, dims.y, enableFogOfWar);

  const reconstruction::TerrainViewProjection proj(
      static_cast<std::uint32_t>(dims.x),
      static_cast<std::uint32_t>(dims.y),
      camera);
  auto projectFine = [&](int fx, int fy, int fz) -> std::pair<int, int> {
    const auto p = proj.project(fx, fy, fz);
    return {static_cast<int>(std::lround(p[0])), static_cast<int>(std::lround(p[1]))};
  };
  auto projectCell = [&](command_session::model::Cell c) -> std::pair<int, int> {
    return projectFine(c.x * 32 + 16, c.y * 32 + 16, c.z * 16);
  };
  auto resolveRadius = [&](std::uint32_t effectId, std::int32_t fallbackRadius) -> std::int32_t {
    if (effectCatalog && !effectCatalog->effects.empty()) {
      const auto meta = render::resolveEffectRenderMetadata(effectId, *effectCatalog, 16);
      if (meta.lightRadiusPixels > 0)
        return std::clamp<std::int32_t>(meta.lightRadiusPixels, 24, 160);
    }
    return fallbackRadius;
  };

  auto pushLight = [&](int cx, int cy, std::int32_t radius, render::Rgb8 color,
                       std::uint8_t intensity) {
    if (lights.size() >= 24u || radius <= 0 || intensity == 0u)
      return;
    if (!pointNearViewport(float(cx), float(cy), viewport, float(radius)))
      return;
    lights.push_back({cx, cy, radius, color, intensity});
  };

  // 1. Active wizard spell effects (using effects.cfg light diameters when available).
  if (state.native.wizards) {
    const auto &wiz = *state.native.wizards;
    for (const auto &e : wiz.effects) {
      if (!e.active)
        continue;
      if (e.extended) {
        const auto &ex = *e.extended;
        const bool alliedEffect = ownerIsAllied(state, int(ex.owner));
        const auto allowEffectCell = [&](int cx, int cy) -> bool {
          return alliedEffect ? vis.isExplored(cx, cy) : vis.isLive(cx, cy);
        };
        const std::uint32_t fxaId = e.placement.type;
        switch (ex.kind) {
        case command_session::NativeExtendedEffectKind::areaProjectile: {
          const int cellX = e.placement.active ? (static_cast<int>(e.placement.units[0]) >> 5) : ex.aim.x;
          const int cellY = e.placement.active ? (static_cast<int>(e.placement.units[1]) >> 5) : ex.aim.y;
          if (!allowEffectCell(cellX, cellY))
            break;
          const auto [hx, hy] = e.placement.active
                                    ? projectFine(static_cast<int>(e.placement.units[0]),
                                                  static_cast<int>(e.placement.units[1]),
                                                  static_cast<int>(e.placement.units[2]))
                                    : projectCell(ex.aim);
          const bool arcane = e.spell == 73u || e.spell == 83u || e.spell == 86u;
          const render::Rgb8 col = arcane ? render::Rgb8{92, 192, 255}
                                          : render::Rgb8{255, 136, 48};
          pushLight(hx, hy, resolveRadius(fxaId, 56), col, 88u);
          break;
        }
        case command_session::NativeExtendedEffectKind::lightning: {
          if (!allowEffectCell(ex.aim.x, ex.aim.y))
            break;
          const auto [ax, ay] = projectCell(ex.aim);
          const std::uint32_t boltFxa = fxaId ? fxaId : 21u; // [FXA_21] LightSourceDiameter = 10
          pushLight(ax, ay - 10, resolveRadius(boltFxa, 68), render::Rgb8{120, 212, 255}, 102u);
          break;
        }
        case command_session::NativeExtendedEffectKind::bombardment: {
          // Chaos.exe [FXA_9] (Storm Lightning ET 0x09) and [FXA_34] (Meteor Shower)
          // have no static center spotlight; only child bolts/meteors illuminate.
          if (e.spell == 88u || e.spell == 34u)
            break;
          if (!allowEffectCell(ex.aim.x, ex.aim.y))
            break;
          const auto [cx, cy] = projectCell(ex.aim);
          pushLight(cx, cy, resolveRadius(fxaId, 76), render::Rgb8{255, 110, 38}, 96u);
          break;
        }
        case command_session::NativeExtendedEffectKind::persistentZone: {
          // Chaos.exe [FXA_10] Magic Mist (77) has LightSourceDiameter = 0 (no spotlight blob).
          if (e.spell == 77u)
            break;
          if (e.spell == 58u && !ex.trailCells.empty()) {
            const auto [rim, _fill] = hazardColors(e.spell);
            const std::size_t lightCap = std::min<std::size_t>(ex.trailCells.size(), 8u);
            for (std::size_t ti = 0u; ti < lightCap; ++ti) {
              const auto &tc = ex.trailCells[ti];
              if (!allowEffectCell(tc.x, tc.y))
                continue;
              const auto [cx, cy] = projectCell(tc);
              pushLight(cx, cy, resolveRadius(fxaId, 52), rim, 64u);
            }
            break;
          }
          if (!allowEffectCell(ex.aim.x, ex.aim.y))
            break;
          const auto [cx, cy] = projectCell(ex.aim);
          const auto [rim, _fill] = hazardColors(e.spell);
          pushLight(cx, cy, resolveRadius(fxaId, 64), rim, 68u);
          break;
        }
        case command_session::NativeExtendedEffectKind::totem: {
          if (!allowEffectCell(ex.aim.x, ex.aim.y))
            break;
          const auto [cx, cy] = projectCell(ex.aim);
          pushLight(cx, cy, resolveRadius(fxaId, 52), totemColor(e.spell), 64u);
          break;
        }
        case command_session::NativeExtendedEffectKind::targetedBuff:
        case command_session::NativeExtendedEffectKind::targetedDebuff: {
          if (!allowEffectCell(ex.aim.x, ex.aim.y))
            break;
          const auto [cx, cy] = projectCell(ex.aim);
          const bool isBuff = ex.kind == command_session::NativeExtendedEffectKind::targetedBuff;
          pushLight(cx, cy, resolveRadius(fxaId, 44),
                    isBuff ? render::Rgb8{120, 200, 255} : render::Rgb8{220, 112, 255}, 64u);
          break;
        }
        case command_session::NativeExtendedEffectKind::terrainEdit: {
          if (!allowEffectCell(ex.aim.x, ex.aim.y))
            break;
          const auto [cx, cy] = projectCell(ex.aim);
          pushLight(cx, cy, resolveRadius(fxaId, 52), render::Rgb8{235, 186, 108}, 58u);
          break;
        }
        case command_session::NativeExtendedEffectKind::none:
        default:
          break;
        }
      } else if (e.placement.active) {
        // Classic non-extended missile/spell effect (e.g. Magic Sphere / Cure / Blood Lust).
        const int cellX = static_cast<int>(e.placement.units[0]) >> 5;
        const int cellY = static_cast<int>(e.placement.units[1]) >> 5;
        if (vis.active && !vis.isLive(cellX, cellY))
          continue;
        const auto [hx, hy] = projectFine(static_cast<int>(e.placement.units[0]),
                                          static_cast<int>(e.placement.units[1]),
                                          static_cast<int>(e.placement.units[2]));
        const render::Rgb8 col = e.spell == 42u   ? render::Rgb8{255, 92, 72}
                                 : e.spell == 41u ? render::Rgb8{140, 245, 178}
                                                  : render::Rgb8{130, 215, 255};
        pushLight(hx, hy, resolveRadius(e.placement.type, 48), col, 72u);
      }
    }

    // 2. Active cast-windup wizard aura lights.
    for (const auto &ctrl : wiz.controllers) {
      if (!ctrl.pendingCast || ctrl.actor >= state.world.creatures.size())
        continue;
      const auto &ai = state.world.creatures[ctrl.actor].ai;
      if (!ai.active || ai.health <= 0)
        continue;
      const bool allied = ownerIsAllied(state, ai.owner);
      if (!allied && state.native.ownerVisibility && !ai.visible[0])
        continue;
      if (vis.active && !(allied ? vis.isExplored(ai.position.x, ai.position.y)
                                 : vis.isLive(ai.position.x, ai.position.y)))
        continue;
      const auto [cx, cy] = projectCell(ai.position);
      render::Rgb8 aura{255, 220, 128};
      if (ctrl.pendingCast->spell < wiz.spellMeta.size()) {
        const unsigned align = wiz.spellMeta[ctrl.pendingCast->spell].alignment;
        if (align == 0u)
          aura = render::Rgb8{118, 202, 255};
        else if (align == 2u)
          aura = render::Rgb8{255, 108, 126};
      }
      pushLight(cx, cy - 12, 46, aura, 62u);
    }
  }

  // 3. Observation points, portals ([FXA_62]/[FXA_65]/[FXA_78]), and Place of Power
  //    charging ([FXA_17]) have LightSourceDiameter = 0 in Chaos.exe effects.cfg.
  (void)missionPortals;
  (void)powerSites;

  return lights;
}

render::WeatherConfig resolveEncounterWeatherConfig(
    std::string_view realmLabel,
    std::int32_t regionId) {
  auto containsCI = [](std::string_view hay, std::string_view needle) {
    if (needle.size() > hay.size())
      return false;
    for (std::size_t i = 0; i + needle.size() <= hay.size(); ++i) {
      bool match = true;
      for (std::size_t j = 0; j < needle.size(); ++j) {
        char a = hay[i + j];
        char b = needle[j];
        if (a >= 'A' && a <= 'Z') a = char(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = char(b - 'A' + 'a');
        if (a != b) {
          match = false;
          break;
        }
      }
      if (match)
        return true;
    }
    return false;
  };

  std::uint32_t realmIndex = 0u;
  if (containsCI(realmLabel, "greek"))
    realmIndex = 1u;
  else if (containsCI(realmLabel, "medieval"))
    realmIndex = 2u;

  std::uint32_t localId = regionId > 0 ? static_cast<std::uint32_t>(regionId) : 1u;
  if (regionId <= 0) {
    // Extract trailing region number from labels like "Greek/REGION6" when present.
    std::size_t end = realmLabel.size();
    while (end > 0 && realmLabel[end - 1] >= '0' && realmLabel[end - 1] <= '9')
      --end;
    if (end < realmLabel.size()) {
      unsigned parsed = 0;
      for (std::size_t i = end; i < realmLabel.size(); ++i)
        parsed = parsed * 10u + unsigned(realmLabel[i] - '0');
      if (parsed > 0 && parsed <= 32u)
        localId = parsed;
    }
  }

  auto cfg = render::weatherPresetForRealm(realmIndex, localId);
  // SceneRenderer ColourRectangle tiles use a solid 64x64 mask, so additive mode
  // keeps zero-valued background pixels 100% transparent with zero dark-box edges.
  auto scaleRgb = [](render::Rgb8 c, float f) -> render::Rgb8 {
    return {static_cast<std::uint8_t>(std::clamp(int(std::lround(float(c.r) * f)), 0, 255)),
            static_cast<std::uint8_t>(std::clamp(int(std::lround(float(c.g) * f)), 0, 255)),
            static_cast<std::uint8_t>(std::clamp(int(std::lround(float(c.b) * f)), 0, 255))};
  };
  if (cfg.compositeMode != render::CompositeMode::additive) {
    const float gain = cfg.kind == render::WeatherKind::mist ? 0.24f : 0.42f;
    cfg.primaryColor = scaleRgb(cfg.primaryColor, gain);
    cfg.secondaryColor = scaleRgb(cfg.secondaryColor, gain);
    cfg.compositeMode = render::CompositeMode::additive;
  } else if (cfg.kind == render::WeatherKind::fireflies) {
    // Keep fireflies subtle so they blend with Chaos.exe lighting rather than
    // appearing as harsh white specks over terrain.
    cfg.primaryColor = scaleRgb(cfg.primaryColor, 0.45f);
    cfg.secondaryColor = scaleRgb(cfg.secondaryColor, 0.45f);
    cfg.intensity = std::min(cfg.intensity, 0.22f);
  }
  return cfg;
}

std::vector<render::WaterTileInstance> buildEncounterWaterTiles(
    const command_session::Continuation &state,
    const reconstruction::TerrainCamera &camera,
    render::Rect viewport,
    unsigned waterLevel,
    const std::vector<reconstruction::TerrainValidityRecord> *terrainCatalog,
    const std::vector<std::uint8_t> &visibilityStates,
    std::size_t maxWaterTiles) {
  std::vector<render::WaterTileInstance> tiles;
  const auto dims = state.world.dimensions;
  if (waterLevel == 0u || maxWaterTiles == 0u ||
      dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 ||
      dims.z <= 0 || dims.z > 32 || int(waterLevel) >= dims.z ||
      state.native.cells.size() !=
          std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z)) {
    return tiles;
  }

  const auto cellAt = [&](int x, int y, int z) -> const command_session::NativeGeometryCell & {
    const std::size_t idx =
        (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) * std::size_t(dims.x) +
        std::size_t(x);
    return state.native.cells[idx];
  };
  const auto hasSurfaceBlock = [&](std::uint16_t kind) -> bool {
    if (kind == 0u)
      return false;
    if (!terrainCatalog)
      return true;
    return kind < terrainCatalog->size() && (*terrainCatalog)[kind].classification_94 > 0;
  };

  std::vector<std::uint8_t> isWater(std::size_t(dims.x) * std::size_t(dims.y), 0u);
  for (int y = 0; y < dims.y; ++y) {
    for (int x = 0; x < dims.x; ++x) {
      const auto &wCell = cellAt(x, y, int(waterLevel));
      if (wCell.flags & 0x4000u)
        continue;
      bool covered = false;
      for (int z = int(waterLevel); z < dims.z; ++z) {
        if (hasSurfaceBlock(cellAt(x, y, z).kind)) {
          covered = true;
          break;
        }
      }
      if (!covered)
        isWater[std::size_t(y) * std::size_t(dims.x) + std::size_t(x)] = 1u;
    }
  }

  const reconstruction::TerrainViewProjection proj(
      static_cast<std::uint32_t>(dims.x),
      static_cast<std::uint32_t>(dims.y),
      camera);
  // Camera-forward unit step (+x/+y on screen moves toward the viewer).
  // Skip post-draw water overlays when tall foreground terrain/trees overhang
  // the water cell along the sightline so shimmer never bleeds onto canopies.
  const auto p00 = proj.project(0, 0, 0);
  const auto px1 = proj.project(32, 0, 0);
  const auto py1 = proj.project(0, 32, 0);
  const int fx = (px1[1] >= p00[1]) ? 1 : -1;
  const int fy = (py1[1] >= p00[1]) ? 1 : -1;
  const auto hasBlockingAbove = [&](int cx, int cy, int zStart) -> bool {
    if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
      return false;
    for (int z = std::max(0, zStart); z < dims.z; ++z) {
      if (cellAt(cx, cy, z).kind != 0u)
        return true;
    }
    return false;
  };
  const auto isVisuallyOverhung = [&](int x, int y) -> bool {
    const int wl = int(waterLevel);
    return hasBlockingAbove(x + fx, y + fy, wl + 1) ||
           hasBlockingAbove(x + 2 * fx, y + 2 * fy, wl + 2) ||
           hasBlockingAbove(x + fx, y, wl + 2) ||
           hasBlockingAbove(x, y + fy, wl + 2);
  };
  const auto vis = VisibilityGridView::make(
      visibilityStates, dims.x, dims.y, !visibilityStates.empty());
  const int vpCenterX = (viewport.left + viewport.right) / 2;
  const int vpCenterY = (viewport.top + viewport.bottom) / 2;

  struct RankedTile {
    std::int64_t distSq = 0;
    render::WaterTileInstance tile{};
  };
  std::vector<RankedTile> visible;
  visible.reserve(256u);

  for (int y = 0; y < dims.y; ++y) {
    for (int x = 0; x < dims.x; ++x) {
      const std::size_t idx = std::size_t(y) * std::size_t(dims.x) + std::size_t(x);
      if (!isWater[idx])
        continue;
      // Require live visibility so darkened/shrouded water never gleams with
      // full-brightness additive white shimmer speckles.
      if (vis.active && !vis.isLive(x, y))
        continue;
      if (isVisuallyOverhung(x, y))
        continue;
      const auto p = proj.project(x * 32 + 16, y * 32 + 16, int(waterLevel) * 16);
      if (p[0] < viewport.left - 36 || p[0] > viewport.right + 36 ||
          p[1] < viewport.top - 24 || p[1] > viewport.bottom + 24) {
        continue;
      }
      render::WaterTileInstance inst;
      inst.screenX = p[0];
      inst.screenY = p[1];
      inst.halfWidth = 32;
      inst.halfHeight = 16;
      inst.gridX = x;
      inst.gridY = y;
      inst.shoreMask = render::computeWaterShoreMask(dims.x, dims.y, isWater, x, y);
      inst.deepWater =
          waterLevel >= 2u && !hasSurfaceBlock(cellAt(x, y, int(waterLevel) - 1).kind);
      const std::int64_t dx = std::int64_t(p[0]) - vpCenterX;
      const std::int64_t dy = std::int64_t(p[1]) - vpCenterY;
      visible.push_back({dx * dx + dy * dy, inst});
    }
  }

  if (visible.size() > maxWaterTiles) {
    std::nth_element(visible.begin(), visible.begin() + std::ptrdiff_t(maxWaterTiles),
                     visible.end(), [](const RankedTile &a, const RankedTile &b) {
                       return a.distSq < b.distSq;
                     });
    visible.resize(maxWaterTiles);
  }
  tiles.reserve(visible.size());
  for (const auto &r : visible)
    tiles.push_back(r.tile);
  return tiles;
}

std::vector<render::SceneDraw> emitEncounterPe32ParticleDraws(
    const render::Pe32ParticleManager &manager,
    const command_session::Continuation &state,
    const reconstruction::TerrainCamera &camera,
    render::Rect viewport,
    const std::vector<std::uint8_t> &visibilityStates,
    bool enableFogOfWar,
    std::size_t maxDraws,
    double visualTickOffset) {
  std::vector<render::SceneDraw> out;
  const auto &particles = manager.particles();
  if (particles.empty() || maxDraws == 0u ||
      viewport.right <= viewport.left || viewport.bottom <= viewport.top) {
    return out;
  }
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 ||
      dims.z <= 0 || dims.z > 32) {
    return out;
  }
  const auto vis =
      VisibilityGridView::make(visibilityStates, dims.x, dims.y, enableFogOfWar);
  const reconstruction::TerrainViewProjection proj(
      static_cast<std::uint32_t>(dims.x),
      static_cast<std::uint32_t>(dims.y),
      camera);
  const auto &cfg = manager.config();
  const double dtOffset = std::clamp(visualTickOffset, -1.0, 1.0);
  const std::size_t limit = std::min(particles.size(), maxDraws);
  out.reserve(limit);

  auto scaleRgb = [](render::Rgb8 c, float mul) -> render::Rgb8 {
    return {
        static_cast<std::uint8_t>(std::clamp(int(std::lround(float(c.r) * mul)), 0, 255)),
        static_cast<std::uint8_t>(std::clamp(int(std::lround(float(c.g) * mul)), 0, 255)),
        static_cast<std::uint8_t>(std::clamp(int(std::lround(float(c.b) * mul)), 0, 255)),
    };
  };

  for (const auto &p : particles) {
    if (out.size() >= maxDraws)
      break;
    const auto tile = render::pe32SubTileToTile(p.pos);
    float visDim = 1.0f;
    if (vis.active) {
      if (!vis.isExplored(tile.x, tile.y))
        continue;
      if (!vis.isLive(tile.x, tile.y)) {
        if (!(p.kind == render::Pe32ParticleKind::goreChunk && p.landed))
          continue;
        visDim = 0.45f;
      }
    }

    // Smooth sub-tick visual interpolation for airborne particles.
    const bool airborne = !(p.kind == render::Pe32ParticleKind::goreChunk && p.landed);
    const int fx = airborne ? int(std::lround(double(p.pos.x) + double(p.vx) * dtOffset)) : p.pos.x;
    const int fy = airborne ? int(std::lround(double(p.pos.y) + double(p.vy) * dtOffset)) : p.pos.y;
    const int fz = std::max(0, airborne ? int(std::lround(double(p.pos.z) + double(p.vz) * dtOffset))
                                        : p.pos.z);
    const auto screen = proj.project(fx, fy, fz);
    const int sx = screen[0];
    const int sy = screen[1];

    int w = 2;
    int h = 2;
    render::Rgb8 rgb{255, 224, 140};
    render::CompositeMode mode = render::CompositeMode::additive;

    switch (p.kind) {
    case render::Pe32ParticleKind::spellCast: {
      const float inten = std::clamp(float(p.intensity) / 96.0f, 0.25f, 1.0f);
      w = (p.intensity >= 48) ? 3 : 2;
      h = w;
      if ((p.tag & 3u) == 1u)
        rgb = render::Rgb8{255, 228, 128}; // Law / gold spark
      else if ((p.tag & 3u) == 2u)
        rgb = render::Rgb8{255, 112, 168}; // Chaos / crimson-violet spark
      else
        rgb = render::Rgb8{120, 218, 255}; // Neutral / azure spark
      rgb = scaleRgb(rgb, inten * visDim);
      mode = render::CompositeMode::additive;
      break;
    }
    case render::Pe32ParticleKind::bloodDroplet: {
      w = 2;
      h = 2;
      rgb = scaleRgb(render::Rgb8{186, 18, 22}, visDim);
      mode = render::CompositeMode::copy;
      break;
    }
    case render::Pe32ParticleKind::goreChunk: {
      const int gsz = std::clamp(render::pe32ClampGoreSizeRuntime(p.size), 1, 8);
      w = gsz + 1;
      h = std::max(2, gsz);
      rgb = scaleRgb(render::Rgb8{148, 20, 24}, visDim);
      if (p.landed && p.floorTimer < 30)
        mode = render::CompositeMode::quarterSource;
      else if (p.landed && p.floorTimer < 80)
        mode = render::CompositeMode::half;
      else
        mode = render::CompositeMode::copy;
      break;
    }
    case render::Pe32ParticleKind::pestFly: {
      w = 2;
      h = 2;
      rgb = scaleRgb(render::Rgb8{76, 128, 36}, visDim);
      mode = render::CompositeMode::copy;
      break;
    }
    case render::Pe32ParticleKind::ambientEffect: {
      w = 2;
      h = 2;
      rgb = scaleRgb(render::Rgb8{164, 214, 255}, visDim);
      mode = render::CompositeMode::additive;
      break;
    }
    case render::Pe32ParticleKind::charmSparkle: {
      const float fade = std::clamp(float(p.lives) / 25.0f, 0.3f, 1.0f);
      w = 3;
      h = 3;
      rgb = scaleRgb(render::Rgb8{255, 168, 255}, fade * visDim);
      mode = render::CompositeMode::additive;
      break;
    }
    }

    const int left = std::max(viewport.left, sx - w / 2);
    const int top = std::max(viewport.top, sy - h / 2);
    const int right = std::min(viewport.right, left + w);
    const int bottom = std::min(viewport.bottom, top + h);
    if (right <= left || bottom <= top)
      continue;

    const int rw = right - left;
    const int rh = bottom - top;
    render::SceneDraw draw;
    draw.anchorX = left;
    draw.anchorY = top;
    draw.visible = true;
    draw.clip = true;
    draw.viewport = viewport;
    if (mode == render::CompositeMode::additive &&
        !(p.kind == render::Pe32ParticleKind::goreChunk && cfg.texturedGore)) {
      draw.additive = render::AdditiveRectangle{
          rw, rh,
          {static_cast<std::uint16_t>(rgb.r >> 3),
           static_cast<std::uint16_t>(rgb.g >> 2),
           static_cast<std::uint16_t>(rgb.b >> 3)}};
    } else {
      render::Image patch;
      patch.width = rw;
      patch.height = rh;
      if (p.kind == render::Pe32ParticleKind::goreChunk && cfg.texturedGore) {
        patch.pixels.resize(static_cast<std::size_t>(rw) * static_cast<std::size_t>(rh));
        for (int py = 0; py < rh; ++py) {
          for (int px = 0; px < rw; ++px) {
            const float shade = render::pe32TexturedGoreScale(
                px, py, rw, rh, cfg.texturedGoreUpper, cfg.texturedGoreLower);
            const auto pxRgb = scaleRgb(rgb, std::clamp(shade, 0.2f, 1.35f));
            patch.pixels[static_cast<std::size_t>(py) * static_cast<std::size_t>(rw) +
                         static_cast<std::size_t>(px)] = render::packRgb565(pxRgb);
          }
        }
      } else {
        patch.pixels.assign(static_cast<std::size_t>(rw) * static_cast<std::size_t>(rh),
                            render::packRgb565(rgb));
      }
      draw.composite.mode = mode;
      draw.colourRectangle = render::ColourRectangle{std::move(patch)};
    }
    out.push_back(std::move(draw));
  }
  return out;
}

std::vector<render::SceneDraw> emitEncounterPe32LightningDraws(
    const render::Pe32LightningPool &pool,
    const command_session::Continuation &state,
    const reconstruction::TerrainCamera &camera,
    render::Rect viewport,
    const std::vector<std::uint8_t> &visibilityStates,
    bool enableFogOfWar,
    std::size_t maxDraws) {
  std::vector<render::SceneDraw> out;
  if (pool.segments().empty() || maxDraws == 0u ||
      viewport.right <= viewport.left || viewport.bottom <= viewport.top) {
    return out;
  }
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 ||
      dims.z <= 0 || dims.z > 32) {
    return out;
  }
  const auto vis =
      VisibilityGridView::make(visibilityStates, dims.x, dims.y, enableFogOfWar);
  const reconstruction::TerrainViewProjection proj(
      static_cast<std::uint32_t>(dims.x),
      static_cast<std::uint32_t>(dims.y),
      camera);
  auto projectFn = [&](int subX, int subY, int subZ) -> std::pair<float, float> {
    const auto p = proj.project(subX, subY, subZ);
    return {static_cast<float>(p[0]), static_cast<float>(p[1])};
  };

  render::SpellVfxFrame frame;
  if (!vis.active) {
    frame.lightningSegments =
        render::projectPe32LightningSegments(pool, projectFn, viewport, 64.0f);
  } else {
    frame.lightningSegments.reserve(pool.segments().size());
    auto wrapTile = [](int v, int span) {
      int r = v % span;
      return r < 0 ? r + span : r;
    };
    for (const auto &entry : pool.segments()) {
      if (entry.remainingTicks <= 0)
        continue;
      const int tx0 = wrapTile(entry.seg.x0 >> render::kPe32SubTileShiftXY, dims.x);
      const int ty0 = wrapTile(entry.seg.y0 >> render::kPe32SubTileShiftXY, dims.y);
      const int tx1 = wrapTile(entry.seg.x1 >> render::kPe32SubTileShiftXY, dims.x);
      const int ty1 = wrapTile(entry.seg.y1 >> render::kPe32SubTileShiftXY, dims.y);
      if (!vis.isExplored(tx0, ty0) && !vis.isExplored(tx1, ty1))
        continue;
      const auto [sx0, sy0] = projectFn(entry.seg.x0, entry.seg.y0, entry.seg.z0);
      const auto [sx1, sy1] = projectFn(entry.seg.x1, entry.seg.y1, entry.seg.z1);
      if (!std::isfinite(sx0) || !std::isfinite(sy0) ||
          !std::isfinite(sx1) || !std::isfinite(sy1)) {
        continue;
      }
      if (std::hypot(sx1 - sx0, sy1 - sy0) > 640.0f)
        continue;
      if (std::max(sx0, sx1) < static_cast<float>(viewport.left) - 64.0f ||
          std::min(sx0, sx1) > static_cast<float>(viewport.right) + 64.0f ||
          std::max(sy0, sy1) < static_cast<float>(viewport.top) - 64.0f ||
          std::min(sy0, sy1) > static_cast<float>(viewport.bottom) + 64.0f) {
        continue;
      }
      render::VfxLightningSegment seg;
      seg.x0 = sx0;
      seg.y0 = sy0;
      seg.x1 = sx1;
      seg.y1 = sy1;
      if (entry.style == 1) {
        seg.coreColor = render::Rgb8{214, 240, 255};
        seg.glowColor = render::Rgb8{70, 152, 245};
        seg.coreRadius = 1.1f;
        seg.glowRadius = 3.2f;
      } else if (entry.style >= 2) {
        seg.coreColor = render::Rgb8{236, 248, 255};
        seg.glowColor = render::Rgb8{112, 184, 255};
        seg.coreRadius = 1.4f;
        seg.glowRadius = 4.0f;
      }
      seg.intensity = entry.remainingTicks <= 1 ? 155u
                      : (entry.remainingTicks == 2 ? 210u : 255u);
      frame.lightningSegments.push_back(seg);
    }
  }
  if (frame.lightningSegments.empty())
    return out;
  auto draws = render::emitSpellVfxDraws(frame, viewport, render::CompositeMode::additive);
  if (draws.size() > maxDraws)
    draws.resize(maxDraws);
  return draws;
}

std::vector<render::SceneDraw> emitEncounterMagicMistDraws(
    const render::Pe32MagicMistGrid &mist,
    const command_session::Continuation &state,
    const reconstruction::TerrainCamera &camera,
    render::Rect viewport,
    const std::vector<std::uint8_t> &visibilityStates,
    bool enableFogOfWar,
    std::size_t maxDraws) {
  std::vector<render::SceneDraw> out;
  if (!mist.active() || maxDraws == 0u ||
      viewport.right <= viewport.left || viewport.bottom <= viewport.top) {
    return out;
  }
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 ||
      dims.z <= 0 || dims.z > 32 ||
      mist.width() != dims.x || mist.height() != dims.y) {
    return out;
  }
  const auto vis =
      VisibilityGridView::make(visibilityStates, dims.x, dims.y, enableFogOfWar);
  const reconstruction::TerrainViewProjection proj(
      static_cast<std::uint32_t>(dims.x),
      static_cast<std::uint32_t>(dims.y),
      camera);
  out.reserve(std::min<std::size_t>(maxDraws, 128u));

  for (int y = 0; y < dims.y && out.size() < maxDraws; ++y) {
    for (int x = 0; x < dims.x && out.size() < maxDraws; ++x) {
      const auto &cell = mist.cellAt(x, y);
      if (cell.ttl == 0u)
        continue;
      if (vis.active && !vis.isLive(x, y))
        continue;
      const int zMid = std::clamp<int>(
          (static_cast<int>(cell.zMin) + static_cast<int>(cell.zMax)) / 2, 0, dims.z - 1);
      const auto p = proj.project(x * 32 + 16, y * 32 + 16, zMid * 16 + 8);
      const std::uint32_t cellHash =
          static_cast<std::uint32_t>(x * 73856093u) ^
          static_cast<std::uint32_t>(y * 19349663u);
      const int w = 11;
      const int h = 11;
      const int rawLeft = p[0] - w / 2;
      const int rawTop = p[1] - h / 2;
      const int left = std::max(viewport.left, rawLeft);
      const int top = std::max(viewport.top, rawTop);
      const int right = std::min(viewport.right, rawLeft + w);
      const int bottom = std::min(viewport.bottom, rawTop + h);
      if (right <= left || bottom <= top)
        continue;
      const int rw = right - left;
      const int rh = bottom - top;
      const float ttlScale =
          cell.ttl >= 12u ? 1.0f : (0.25f + 0.75f * (static_cast<float>(cell.ttl) / 12.0f));
      render::Image patch;
      patch.width = rw;
      patch.height = rh;
      patch.pixels.assign(static_cast<std::size_t>(rw) * static_cast<std::size_t>(rh), 0u);
      // Crisp Chaos.exe Magic Mist (0x00534380) 4-point twinkling star sparkle per column.
      const int cx = w / 2;
      const int cy = h / 2;
      const unsigned phase = (cell.animFrame + cellHash) & 3u;
      const float peak = (phase == 0u) ? 255.0f : ((phase == 1u) ? 215.0f : ((phase == 2u) ? 165.0f : 115.0f));
      const int armLen = (phase <= 1u) ? 4 : 3;
      for (int py = top; py < bottom; ++py) {
        const int ady = std::abs((py - rawTop) - cy);
        for (int px = left; px < right; ++px) {
          const int adx = std::abs((px - rawLeft) - cx);
          float lum = 0.0f;
          if (adx == 0 && ady == 0)
            lum = peak;
          else if ((adx == 0 && ady <= armLen) || (ady == 0 && adx <= armLen))
            lum = peak * (1.0f - 0.22f * static_cast<float>(adx + ady));
          else if (adx == 1 && ady == 1)
            lum = peak * 0.42f;
          const float scaled = lum * ttlScale;
          if (scaled < 8.0f)
            continue;
          const std::uint8_t r = static_cast<std::uint8_t>(std::clamp(scaled * 0.96f, 0.0f, 255.0f));
          const std::uint8_t g = static_cast<std::uint8_t>(std::clamp(scaled * 0.99f, 0.0f, 255.0f));
          const std::uint8_t b = static_cast<std::uint8_t>(std::clamp(scaled * 1.00f, 0.0f, 255.0f));
          patch.pixels[static_cast<std::size_t>(py - top) * static_cast<std::size_t>(rw) +
                       static_cast<std::size_t>(px - left)] =
              render::packRgb565(render::Rgb8{r, g, b});
        }
      }
      render::SceneDraw draw;
      draw.anchorX = left;
      draw.anchorY = top;
      draw.visible = true;
      draw.clip = true;
      draw.viewport = viewport;
      draw.composite.mode = render::CompositeMode::additive;
      draw.colourRectangle = render::ColourRectangle{std::move(patch)};
      out.push_back(std::move(draw));
    }
  }
  return out;
}

std::vector<render::SceneDraw> buildEncounterPostDraws(
    const command_session::Continuation &state,
    const reconstruction::TerrainCamera &camera,
    render::Rect viewport,
    bool enableSpellVfx,
    bool enableFogOfWar,
    const std::vector<std::uint8_t> &visibilityStates,
    const std::vector<encounter::MissionPortal> *missionPortals,
    std::size_t maxAdditionalDraws,
    EncounterVfxFowStats *outStats,
    const assets::EffectTypeCatalog *effectCatalog,
    const EncounterEnvironmentConfig *environment,
    double visualTickOffset,
    const std::vector<render::SceneDraw> *precomputedFowDraws,
    const render::Pe32ParticleManager *pe32Particles,
    const render::Pe32MagicMistGrid *pe32MagicMist,
    const std::vector<encounter::RealmPowerSite> *powerSites,
    const render::Pe32LightningPool *pe32Lightning,
    const std::vector<render::SceneDraw> *precomputedWaterDraws,
    std::size_t precomputedWaterTileCount) {
  EncounterVfxFowStats stats{};
  std::vector<render::SceneDraw> post;
  if (maxAdditionalDraws == 0 ||
      viewport.right <= viewport.left || viewport.bottom <= viewport.top) {
    if (outStats)
      *outStats = stats;
    return post;
  }

  const double visualTick = std::max(0.0, double(state.native.tick) + visualTickOffset);
  const float timeSeconds = static_cast<float>(visualTick * 0.08);

  // 0. Animated isometric water-tile shimmer & shoreline foam (submitted before
  //    spell VFX, dynamic lights, and Fog-of-War so effects layer cleanly over water).
  if (environment && environment->enableWaterVfx && environment->waterLevel > 0u) {
    if (precomputedWaterDraws != nullptr) {
      stats.waterTiles = precomputedWaterTileCount;
      const std::size_t waterBudget = std::min<std::size_t>(maxAdditionalDraws, 192u);
      const std::size_t take = std::min(precomputedWaterDraws->size(), waterBudget);
      stats.waterDraws = take;
      post.reserve(take);
      for (std::size_t i = 0; i < take; ++i)
        post.push_back((*precomputedWaterDraws)[i]);
    } else {
      static const std::vector<std::uint8_t> kNoFogVisibility;
      const auto waterTiles = buildEncounterWaterTiles(
          state, camera, viewport, environment->waterLevel,
          environment->terrainCatalog,
          enableFogOfWar ? visibilityStates : kNoFogVisibility,
          environment->maxWaterTiles);
      stats.waterTiles = waterTiles.size();
      if (!waterTiles.empty()) {
        auto style = environment->waterStyle;
        style.shimmerMode = render::CompositeMode::additive;
        style.foamMode = render::CompositeMode::additive;
        // Quantize shimmer phase to 10 Hz (every 2 sim ticks) so consecutive 60 Hz
        // frames hit the SceneRenderer colourAtlas_ cache instead of uploading fresh
        // 64x64 shimmer patches 60 times/sec.
        const float waterTimeSeconds = static_cast<float>((state.native.tick / 2u) * 0.16);
        auto waterDraws = render::emitWaterSurfaceDraws(
            waterTiles, viewport, waterTimeSeconds, style);
        const std::size_t waterBudget = std::min<std::size_t>(maxAdditionalDraws, 192u);
        const std::size_t take = std::min(waterDraws.size(), waterBudget);
        stats.waterDraws = take;
        post.reserve(take);
        for (std::size_t i = 0; i < take; ++i)
          post.push_back(std::move(waterDraws[i]));
      }
    }
  }

  // 1. In-world additive RGB565 Spell VFX + FXA dynamic point lights
  //    (submitted before FOW so unexplored darkness masks lights cleanly).
  if (enableSpellVfx) {
    const bool pe32LightningAvailable = (pe32Lightning != nullptr);
    const bool hasPe32Lightning =
        pe32LightningAvailable && pe32Lightning->activeCount() > 0u;
    const auto vfxFrame = buildEncounterSpellVfxFrame(
        state, camera, viewport, missionPortals, visualTickOffset, powerSites,
        visibilityStates, enableFogOfWar, pe32LightningAvailable);
    stats.groundRings = vfxFrame.groundRings.size();
    stats.projectiles = vfxFrame.projectiles.size();
    stats.beams = vfxFrame.beams.size();
    const std::size_t remForVfx =
        maxAdditionalDraws > post.size() ? (maxAdditionalDraws - post.size()) : 0u;
    if (remForVfx > 0u &&
        (!vfxFrame.groundRings.empty() || !vfxFrame.projectiles.empty() ||
         !vfxFrame.beams.empty())) {
      auto vfxDraws = render::emitSpellVfxDraws(
          vfxFrame, viewport, render::CompositeMode::additive);
      const std::size_t take = std::min(vfxDraws.size(), remForVfx);
      stats.vfxDraws = take;
      post.reserve(post.size() + take);
      for (std::size_t i = 0; i < take; ++i)
        post.push_back(std::move(vfxDraws[i]));
    }

    // 1b. PE32 1,792-slot VFX particles (spell-cast sparks, blood/gore, pest flies),
    //     FOW-culled and bounded so Apple M1 60 Hz draw budgets stay intact.
    if (pe32Particles != nullptr && pe32Particles->activeCount() > 0u) {
      stats.pe32Particles = pe32Particles->activeCount();
      const std::size_t remForParticles =
          maxAdditionalDraws > post.size() ? (maxAdditionalDraws - post.size()) : 0u;
      if (remForParticles > 0u) {
        auto pDraws = emitEncounterPe32ParticleDraws(
            *pe32Particles, state, camera, viewport, visibilityStates, enableFogOfWar,
            std::min<std::size_t>(remForParticles, 256u), visualTickOffset);
        stats.pe32ParticleDraws = pDraws.size();
        post.reserve(post.size() + pDraws.size());
        for (auto &d : pDraws)
          post.push_back(std::move(d));
      }
    }

    // 1b-lightning. PE32 1,024-segment 3D midpoint-displacement fractal lightning
    //     pool (0x004e08a0 / 0x004e0f00), FOW-culled and bounded.
    if (hasPe32Lightning) {
      stats.pe32LightningSegments = pe32Lightning->activeCount();
      const std::size_t remForLightning =
          maxAdditionalDraws > post.size() ? (maxAdditionalDraws - post.size()) : 0u;
      if (remForLightning > 0u) {
        auto lDraws = emitEncounterPe32LightningDraws(
            *pe32Lightning, state, camera, viewport, visibilityStates, enableFogOfWar,
            std::min<std::size_t>(remForLightning, 128u));
        stats.pe32LightningDraws = lDraws.size();
        post.reserve(post.size() + lDraws.size());
        for (auto &d : lDraws)
          post.push_back(std::move(d));
      }
    }

    // 1c. PE32 Magic Mist 2-tick half-grid overlay draws (0x00534380).
    if (pe32MagicMist != nullptr && pe32MagicMist->active()) {
      const std::size_t remForMist =
          maxAdditionalDraws > post.size() ? (maxAdditionalDraws - post.size()) : 0u;
      if (remForMist > 0u) {
        auto mistDraws = emitEncounterMagicMistDraws(
            *pe32MagicMist, state, camera, viewport, visibilityStates, enableFogOfWar,
            std::min<std::size_t>(remForMist, 512u));
        stats.pe32MagicMistDraws = mistDraws.size();
        post.reserve(post.size() + mistDraws.size());
        for (auto &d : mistDraws)
          post.push_back(std::move(d));
      }
    }

    const std::size_t remForLights =
        maxAdditionalDraws > post.size() ? (maxAdditionalDraws - post.size()) : 0u;
    if (remForLights > 0u) {
      const auto lights = buildEncounterDynamicLights(
          state, camera, viewport, effectCatalog, missionPortals, powerSites,
          visibilityStates, enableFogOfWar);
      stats.dynamicLights = lights.size();
      if (!lights.empty()) {
        auto lightDraws = render::emitDynamicPointLightDraws(
            lights, viewport, std::min<std::size_t>(remForLights, 128u));
        stats.dynamicLightDraws = lightDraws.size();
        post.reserve(post.size() + lightDraws.size());
        for (auto &d : lightDraws)
          post.push_back(std::move(d));
      }
    }
  }

  // 2. In-world feathered isometric Fog-of-War shroud tiles (zero CPU readbacks).
  const auto dims = state.world.dimensions;
  const std::size_t remaining =
      maxAdditionalDraws > post.size() ? (maxAdditionalDraws - post.size()) : 0u;
  if (enableFogOfWar && remaining > 0 && dims.x > 0 && dims.y > 0 && dims.z > 0 &&
      visibilityStates.size() == static_cast<std::size_t>(dims.x) * static_cast<std::size_t>(dims.y)) {
    if (precomputedFowDraws != nullptr && precomputedFowDraws->size() <= remaining) {
      const std::size_t take = precomputedFowDraws->size();
      stats.fowDraws = take;
      post.reserve(post.size() + take);
      for (std::size_t i = 0; i < take; ++i)
        post.push_back((*precomputedFowDraws)[i]);
    } else {
      const auto transform = buildEncounterFogTransform(dims.x, dims.y, dims.z, camera);
      render::IsometricFogStyle style;
      style.minTileSize = 8;
      style.bilinearFeather = true;
      auto fowDraws = render::emitIsometricFogOfWarDraws(
          dims.x, dims.y, visibilityStates, transform, viewport, style);
      if (fowDraws.size() > remaining) {
        // Fallback to coarser subdivision if remaining draw budget is tight.
        style.minTileSize = 16;
        fowDraws = render::emitIsometricFogOfWarDraws(
            dims.x, dims.y, visibilityStates, transform, viewport, style);
      }
      const std::size_t take = std::min(fowDraws.size(), remaining);
      stats.fowDraws = take;
      post.reserve(post.size() + take);
      for (std::size_t i = 0; i < take; ++i)
        post.push_back(std::move(fowDraws[i]));
    }
  }

  // 3. Atmospheric ambient weather (rain, storm, snow, mist, embers, fireflies)
  //    with world-space camera parallax and zero CPU readbacks.
  const std::size_t remForWeather =
      maxAdditionalDraws > post.size() ? (maxAdditionalDraws - post.size()) : 0u;
  if (environment && environment->enableWeatherVfx && remForWeather > 0u &&
      environment->weather.kind != render::WeatherKind::none &&
      environment->weather.intensity > 0.0f &&
      dims.x > 0 && dims.x <= 128 && dims.y > 0 && dims.y <= 128) {
    const reconstruction::TerrainViewProjection proj(
        static_cast<std::uint32_t>(dims.x),
        static_cast<std::uint32_t>(dims.y),
        camera);
    const auto originPx = proj.project(0, 0, 0);
    auto weatherCfg = environment->weather;
    weatherCfg.compositeMode = render::CompositeMode::additive;
    auto weatherDraws = render::emitAmbientWeatherDraws(
        weatherCfg, viewport, timeSeconds,
        -static_cast<float>(originPx[0]), -static_cast<float>(originPx[1]));
    const std::size_t weatherBudget = std::min<std::size_t>(remForWeather, 256u);
    const bool cullUnexploredWeather =
        enableFogOfWar &&
        visibilityStates.size() == static_cast<std::size_t>(dims.x) * static_cast<std::size_t>(dims.y);
    const auto fogTransform = cullUnexploredWeather
        ? buildEncounterFogTransform(dims.x, dims.y, dims.z, camera)
        : render::IsometricFogTransform{};
    std::size_t emittedWeather = 0u;
    post.reserve(post.size() + std::min(weatherDraws.size(), weatherBudget));
    for (std::size_t i = 0; i < weatherDraws.size() && emittedWeather < weatherBudget; ++i) {
      auto &d = weatherDraws[i];
      if (cullUnexploredWeather && d.colourRectangle) {
        const float cx = static_cast<float>(d.anchorX) + 0.5f * static_cast<float>(d.colourRectangle->pixels.width);
        const float cy = static_cast<float>(d.anchorY) + 0.5f * static_cast<float>(d.colourRectangle->pixels.height);
        const float relX = cx - fogTransform.centerX;
        const float relY = cy - fogTransform.centerY;
        auto wrapCoord = [](int v, int span) {
          int r = v % span;
          return r < 0 ? r + span : r;
        };
        const int cellX = wrapCoord(
            static_cast<int>(std::floor(fogTransform.originCellX + relX * fogTransform.dCellX_dx + relY * fogTransform.dCellX_dy)),
            dims.x);
        const int cellY = wrapCoord(
            static_cast<int>(std::floor(fogTransform.originCellY + relX * fogTransform.dCellY_dx + relY * fogTransform.dCellY_dy)),
            dims.y);
        const std::uint8_t vis =
            visibilityStates[static_cast<std::size_t>(cellY) * static_cast<std::size_t>(dims.x) +
                             static_cast<std::size_t>(cellX)];
        const std::uint8_t minVis =
            (weatherCfg.kind == render::WeatherKind::fireflies) ? 192u : 1u;
        if (vis < minVis)
          continue;
      }
      post.push_back(std::move(d));
      ++emittedWeather;
    }
    stats.weatherDraws = emittedWeather;
  }

  if (outStats)
    *outStats = stats;
  return post;
}

} // namespace mnm::scene
