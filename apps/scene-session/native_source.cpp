#include "native_source.hpp"
#include "../command-session/native_providers.hpp"
#include "../../assets/animation.hpp"
#include "../../reconstruction/animation/controller.hpp"
#include "../../reconstruction/rendering/view_refresh.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <stdexcept>

namespace mnm::scene {
namespace {
namespace model = reconstruction::combat;

game::Point point(model::Cell p) { return {p.x, p.y, p.z}; }

int signedWord(unsigned n) {
  return n <= 0x7fffffffu ? int(n) : int(std::int64_t(n) - 0x100000000ll);
}

int wrapFine(int v, int span) {
  if (span <= 0)
    return 0;
  int r = v % span;
  return r < 0 ? r + span : r;
}

int wrappedDelta(int cur, int old, int span) {
  int d = cur - old;
  if (span > 0) {
    if (d > span / 2)
      d -= span;
    else if (d < -span / 2)
      d += span;
  }
  return d;
}

void interpolateEntityFine(game::Point &fine, SceneIdentity identity,
                           const NativeSceneSourceBindings &b, model::Extent dimensions,
                           bool clampZ) {
  if (b.interpolationAlpha >= 0.9999)
    return;
  const auto prevIt = b.previousFinePositions.find(identity);
  if (prevIt == b.previousFinePositions.end())
    return;
  const double a = std::clamp(b.interpolationAlpha, 0.0, 1.0);
  const int spanFx = dimensions.x * 32;
  const int spanFy = dimensions.y * 32;
  const int dx = wrappedDelta(fine.x, prevIt->second[0], spanFx);
  const int dy = wrappedDelta(fine.y, prevIt->second[1], spanFy);
  fine.x = wrapFine(int(std::lround(double(prevIt->second[0]) + double(dx) * a)), spanFx);
  fine.y = wrapFine(int(std::lround(double(prevIt->second[1]) + double(dy) * a)), spanFy);
  const int zInterp =
      int(std::lround(double(prevIt->second[2]) + (double(fine.z) - double(prevIt->second[2])) * a));
  if (clampZ) {
    const int maxFz = std::max(0, dimensions.z * 16 - 1);
    fine.z = std::clamp(zInterp, 0, maxFz);
  } else {
    fine.z = zInterp;
  }
}

std::uint8_t cellVisibilityAt(const NativeSceneSourceBindings &b, model::Extent dimensions, int cx,
                              int cy) {
  if (b.visibilityMask.size() != std::size_t(dimensions.x) * std::size_t(dimensions.y))
    return 2u;
  if (cx < 0 || cx >= dimensions.x || cy < 0 || cy >= dimensions.y)
    return 0u;
  return b.visibilityMask[std::size_t(cy) * std::size_t(dimensions.x) + std::size_t(cx)];
}

bool isAlliedToLocalOwner(const command_session::Continuation &c, unsigned owner) {
  const unsigned local =
      (c.world.localOwner >= 0 && c.world.localOwner < 8) ? unsigned(c.world.localOwner) : 0u;
  if (owner == local)
    return true;
  return owner < 8u && c.world.relation[local][owner] != 0;
}

SceneViewZeroBody crocodilePlacement(const command_session::Continuation &c, unsigned slot) {
  const auto &a = c.world.creatures[slot];
  const auto &e = c.execution[slot];
  const auto &p = a.ai.position;
  const auto facing = c.actions.motion[slot].direction;
  const auto &extent = c.world.dimensions;
  const auto inCrop = [&](model::Cell cell) {
    return cell.x >= 0 && cell.x < extent.x && cell.y >= 0 && cell.y < extent.y && cell.z >= 0 &&
           cell.z < extent.z;
  };
  if (a.width != 2 || facing >= 8 || !inCrop(p))
    throw std::invalid_argument("View-zero Crocodile width, facing or cell");
  auto depth = point(p);
  int dx = signedWord(std::uint32_t(a.finePosition.x) - std::uint32_t(p.x) * 32u +
                      e.actionRouteCounters[1]);
  int dy = signedWord(std::uint32_t(a.finePosition.y) - std::uint32_t(p.y) * 32u +
                      e.actionRouteCounters[2]);
  if (a.ai.motion && !e.moveVariant) {
    const auto &route = c.actions.segments.at(slot);
    if (route.cursor >= route.count || route.cursor >= route.route.size())
      throw std::invalid_argument("View-zero Crocodile route cursor");
    const auto &end = route.route[route.cursor].position;
    if (!inCrop(end))
      throw std::invalid_argument("View-zero Crocodile route leaves the crop");
    // The sealed Plains crop has no wrapped routes.
    depth = {std::max(p.x, end.x), std::max(p.y, end.y), std::max(p.z, end.z)};
    static constexpr int stepX[] = {0, -32, -32, -32, 0, 32, 32, 32};
    static constexpr int stepY[] = {32, 32, 0, -32, -32, -32, 0, 32};
    dx = signedWord(std::uint32_t(dx) + std::uint32_t(stepX[facing]));
    dy = signedWord(std::uint32_t(dy) + std::uint32_t(stepY[facing]));
  }
  if (dx < -4096 || dx > 4096 || dy < -4096 || dy > 4096)
    throw std::out_of_range("View-zero Crocodile body offset");
  // Original width-two depth uses the far footprint corner. Three directions
  // of the Crocodile add a further facing-dependent depth correction.
  const int correction = facing == 7 ? 62 : facing == 0 || facing == 6 ? 30 : 0;
  return {{dx - dy, (dx + dy) / 2},
          {depth.x * 32 + 48 + correction, depth.y * 32 + 48, depth.z * 16}};
}

SceneLayerSource layer(const command_session::NativeAnimationChannel &c, unsigned channel,
                       const NativeSceneSourceBindings &b) {
  if (c.asset >= b.animations.size())
    throw std::out_of_range("Native scene ANI asset registry");
  SceneLayerSource result;
  result.channel = channel;
  result.animation.resource = b.animations[c.asset];
  result.animation.sequence = c.sequence;
  if (c.bound)
    result.animation.continuation = c.state;
  return result;
}

// Exact Chaos.exe 0x005e586c (28 x {int32 x, int32 y}) consumed by 0x00520540
// for Creature +0x7cc Levitate floating platform attachment.
constexpr std::array<std::array<int, 2>, 28> kPe32LevitatePlatformOffsets{{
    {{0, 0}},   {{5, 5}},   {{0, 0}},   {{0, 7}},   {{-5, 0}},  {{0, 8}},   {{0, -10}},
    {{0, -4}},  {{0, -10}}, {{0, -10}}, {{0, 7}},   {{0, 10}},  {{0, 7}},   {{0, 5}},
    {{0, 8}},   {{0, 0}},   {{0, 7}},   {{0, -20}}, {{0, 0}},   {{4, 7}},   {{0, 38}},
    {{0, 15}},  {{0, 0}},   {{0, 0}},   {{0, 0}},   {{0, 0}},   {{0, 0}},   {{0, 0}},
}};
constexpr unsigned kPe32LevitateWarmupTicks = 14u;

void populateSnapshotTerrain(const command_session::Continuation &c,
                             const NativeSceneSourceBindings &b,
                             const std::shared_ptr<const assets::MapAsset> *sharedTerrain,
                             SceneSourceSnapshot &result) {
  if (sharedTerrain && *sharedTerrain) {
    result.committedTerrain = *sharedTerrain;
    return;
  }
  const auto dimensions = c.world.dimensions;
  assets::MapAsset map;
  map.width = unsigned(dimensions.x);
  map.height = unsigned(dimensions.y);
  map.layers = unsigned(dimensions.z);
  map.cells.resize(c.native.cells.size());
  for (std::size_t i = 0; i < map.cells.size(); ++i) {
    const auto &source = c.native.cells[i];
    auto &cell = map.cells[i];
    cell.definition = source.kind;
    cell.flags8 = source.links;
    cell.flags10 = source.flags;
    cell.references = {0xffff, 0xffff, 0xffff};
  }
  // Do not hide the edge art just because this crop disallows crossing it.
  for (auto index : b.navigationSeal)
    map.cells.at(index).flags10 &= ~0x4000u;
  result.terrain = std::move(map);
}

std::map<unsigned, unsigned> collectLevitateWarmupElapsed(const command_session::Continuation &c,
                                                          const NativeSceneSourceBindings &b) {
  std::map<unsigned, unsigned> levitateWarmupElapsed;
  if ((!b.levitatePlatformVisuals[0] && !b.levitatePlatformVisuals[1]) || !c.native.wizards)
    return levitateWarmupElapsed;
  const auto count = c.world.creatures.size();
  for (const auto &ef : c.native.wizards->effects) {
    if (!ef.active || ef.spell != 80u || !ef.extended.has_value())
      continue;
    const auto &ex = *ef.extended;
    if ((ex.kind != command_session::NativeExtendedEffectKind::targetedBuff &&
         ex.kind != command_session::NativeExtendedEffectKind::targetedDebuff) ||
        ex.resolved || ex.target >= count)
      continue;
    const unsigned rem = std::min(kPe32LevitateWarmupTicks, ex.pulseCounter);
    levitateWarmupElapsed[ex.target] = kPe32LevitateWarmupTicks - rem;
  }
  return levitateWarmupElapsed;
}

void applyCreatureSubframeInterpolation(const model::AutonomousCreature &a, SceneIdentity identity,
                                        const NativeSceneSourceBindings &b, model::Extent dimensions,
                                        double clampedAlpha, game::Point &fine) {
  if (!b.visualElevationAndShadows || a.ai.health <= 0 || clampedAlpha >= 0.9999)
    return;
  const auto prevIt = b.previousFinePositions.find(identity);
  if (prevIt == b.previousFinePositions.end())
    return;
  const auto &prev = prevIt->second;
  const int dx = wrappedDelta(a.finePosition.x, prev[0], dimensions.x * 32);
  const int dy = wrappedDelta(a.finePosition.y, prev[1], dimensions.y * 32);
  const int dz = a.finePosition.z - prev[2];
  // Interpolate along the true world-space tick delta (a.finePosition - prev)
  // from the compensated anchor so walk-cycle rewinds never twitch backward on subframes.
  if (std::abs(dx) + std::abs(dy) <= 96 && std::abs(dz) <= 48) {
    const double lag = 1.0 - clampedAlpha;
    fine.x -= static_cast<int>(std::lround(double(dx) * lag));
    fine.y -= static_cast<int>(std::lround(double(dy) * lag));
    fine.z -= static_cast<int>(std::lround(double(dz) * lag));
  }
}

int applyCreatureElevationAndShadow(const command_session::Continuation &c,
                                    const NativeSceneSourceBindings &b, unsigned slot,
                                    double clampedAlpha, game::Point &fine, bool &creatureFlying) {
  const auto &a = c.world.creatures[slot];
  const auto dimensions = c.world.dimensions;
  const int cx = std::clamp(a.ai.position.x, 0, dimensions.x - 1);
  const int cy = std::clamp(a.ai.position.y, 0, dimensions.y - 1);
  const int topZ = std::clamp(a.ai.position.z, 0, dimensions.z - 1);
  const auto columnSurface = [&](int x, int y) -> int {
    for (int z = topZ; z >= 0; --z) {
      const std::size_t idx = (std::size_t(z) * std::size_t(dimensions.y) + std::size_t(y)) *
                                  std::size_t(dimensions.x) +
                              std::size_t(x);
      const auto kind = c.native.cells[idx].kind;
      if (kind != 0 && kind < b.terrainHeights.size() && b.terrainHeights[kind] > 0)
        return z * 16 + int(b.terrainHeights[kind]);
    }
    return -1;
  };
  int surfaceFineZ = columnSurface(cx, cy);
  if (a.width == 2) {
    for (int dy = 0; dy <= 1; ++dy) {
      for (int dx = 0; dx <= 1; ++dx) {
        const int nx = (cx + dx) % dimensions.x;
        const int ny = (cy + dy) % dimensions.y;
        surfaceFineZ = std::max(surfaceFineZ, columnSurface(nx, ny));
      }
    }
  }
  if (surfaceFineZ < 0)
    surfaceFineZ = a.ai.position.z * 16;

  const bool hasMaint = slot < c.maintenance.size();
  const bool levitating = hasMaint && c.maintenance[slot].status819 > 0;
  const bool ornithopter = hasMaint && c.maintenance[slot].flight809 > 0;
  // Exact Chaos.exe: Creature+0x104 (flag104) and +0x809 (flight809) denote flight
  // capability/fuel, NOT airborne altitude. Grounded Ornithopter wizards (ai.flying == 0)
  // stand on the ground until they take off (ai.flying > 0).
  const bool naturalFlyer = b.naturalFlyers[a.ai.type];
  const bool flying = a.ai.flying > 0 || levitating || (naturalFlyer && a.flag104 != 0);
  creatureFlying = flying;
  if (flying) {
    const int targetLift = levitating    ? 28
                           : ornithopter ? 24
                                         : std::clamp(int(b.flyingHeights.at(a.ai.type)) * 4, 20, 32);
    const double visualTick = std::max(0.0, double(c.native.tick) - (1.0 - clampedAlpha));
    const int bob =
        static_cast<int>(std::lround(std::sin((visualTick + double(slot * 7u)) * 0.35) * 3.0));
    fine.z = std::max(fine.z, surfaceFineZ + targetLift) + bob;
  }
  return std::max(0, fine.z - surfaceFineZ);
}

SceneCreatureDepthState buildCreatureDepthState(const command_session::Continuation &c,
                                                unsigned slot, bool creatureFlying,
                                                const game::Point &fine) {
  const auto &a = c.world.creatures[slot];
  const auto dimensions = c.world.dimensions;
  SceneCreatureDepthState depthState;
  depthState.facing = slot < c.actions.motion.size() ? c.actions.motion[slot].direction : 0u;
  if (creatureFlying && fine.z > 0)
    depthState.minFineZ = fine.z;
  const bool verticalMotion = slot < c.actions.motion.size() && c.actions.motion[slot].vertical;
  if (a.ai.motion && !verticalMotion && slot < c.actions.segments.size()) {
    const auto &route = c.actions.segments[slot];
    if (route.cursor < route.count && route.cursor < route.route.size()) {
      const auto &end = route.route[route.cursor].position;
      if (end.x >= 0 && end.x < dimensions.x && end.y >= 0 && end.y < dimensions.y && end.z >= 0 &&
          end.z < dimensions.z) {
        depthState.routeCell = point(end);
      }
    }
  }
  return depthState;
}

void applyCreatureStatusPrintFx(const command_session::Continuation &c,
                                const NativeSceneSourceBindings &b, unsigned slot,
                                SceneIdentity identity, SceneLayerSource &main) {
  const auto &a = c.world.creatures[slot];
  if (!b.enableStatusPrintFx || a.ai.health <= 0)
    return;
  const auto &execution = c.execution[slot];
  const bool hasMaint = slot < c.maintenance.size();
  const int localOwner =
      (c.world.localOwner >= 0 && c.world.localOwner < 8) ? c.world.localOwner : 0;
  const bool isLocalOwner = (a.ai.owner == localOwner);
  const bool isIllusion = (a.block7c != 0u);
  const bool hasLifespan = hasMaint && c.maintenance[slot].lifespan > 0;

  if (hasMaint && c.maintenance[slot].status8cd > 0 && a.ai.type != 27u) {
    main.colorLut = render::ColorLutEffect::stone;
  } else if (execution.mitigation90 > 0) {
    main.colorLut = render::ColorLutEffect::metal;
  } else if (a.ai.bloodLust && hasMaint && c.maintenance[slot].timer94 > 0) {
    main.colorLut = render::ColorLutEffect::redTint;
  } else if (hasLifespan && (isLocalOwner || !isIllusion)) {
    main.colorLut = render::ColorLutEffect::pale;
  } else if (hasMaint && c.maintenance[slot].status819 > 0) {
    main.colorLut = render::ColorLutEffect::blue;
  }

  if (const auto fxIt = b.activePrintFxSteps.find(identity); fxIt != b.activePrintFxSteps.end()) {
    main.printFxStep = fxIt->second;
  } else if (hasMaint && c.maintenance[slot].status8cd < 0) {
    // Exact Chaos.exe 0x0051e820 Creature::Unsummon / lethal Illusion vanish:
    // PRINTFX_8 water-ripple fade-out (9 ticks: trans75 -> trans50 -> trans25 + water).
    const int elapsed = std::max(0, -c.maintenance[slot].status8cd - 1);
    assets::PrintFxStep step;
    step.pass1 = elapsed < 2   ? assets::SpritePrintType::trans75
                 : elapsed < 5 ? assets::SpritePrintType::trans50
                               : assets::SpritePrintType::trans25;
    step.pass2 = assets::SpritePrintType::water;
    step.shadow = assets::SpritePrintType::none;
    main.printFxStep = step;
  } else if (a.ai.type == 13u) {
    // Exact Chaos.exe 0x00506534 + 0x0051e8ef: Wraith always spawns with invisibility8c=100
    // and PRINTFX_3 (trans50), or PRINTFX_12 (8 ticks trans50, 2 ticks trans50 + shimmer2)
    // for local illusions — never PRINTFX_13 (trans25).
    assets::PrintFxStep step;
    step.pass1 = assets::SpritePrintType::trans50;
    if (isIllusion && isLocalOwner && ((c.native.tick + slot) % 10u) >= 8u)
      step.pass2 = assets::SpritePrintType::shimmer2;
    step.shadow = (isIllusion && isLocalOwner) ? assets::SpritePrintType::shadow
                                               : assets::SpritePrintType::none;
    main.printFxStep = step;
  } else if (a.specialVision > 0) {
    assets::PrintFxStep step;
    step.pass1 = assets::SpritePrintType::trans25;
    step.shadow = assets::SpritePrintType::shadow;
    main.printFxStep = step;
  } else if (isIllusion && isLocalOwner) {
    // Exact Chaos.exe 0x0051e8ef: local owner's non-Wraith illusions play PRINTFX_7
    // (8 ticks normal, 2 ticks normal + shimmer2); enemy illusions stay visually normal
    // so rivals cannot trivially identify them.
    assets::PrintFxStep step;
    step.pass1 = assets::SpritePrintType::normal;
    if (((c.native.tick + slot) % 10u) >= 8u)
      step.pass2 = assets::SpritePrintType::shimmer2;
    step.shadow = assets::SpritePrintType::shadow;
    main.printFxStep = step;
  } else if (hasLifespan && (isLocalOwner || !isIllusion)) {
    assets::PrintFxStep step;
    step.pass1 = assets::SpritePrintType::trans50;
    step.pass2 = assets::SpritePrintType::shimmer2;
    step.shadow = assets::SpritePrintType::shadow;
    main.printFxStep = step;
  } else if (hasMaint && c.maintenance[slot].status8d5 > 0) {
    assets::PrintFxStep step;
    step.pass1 = assets::SpritePrintType::normal;
    step.pass2 = assets::SpritePrintType::outlinePink;
    step.shadow = assets::SpritePrintType::shadow;
    main.printFxStep = step;
  } else if (hasMaint && c.maintenance[slot].status819 > 0) {
    assets::PrintFxStep step;
    step.pass1 = assets::SpritePrintType::normal;
    step.pass2 = assets::SpritePrintType::outlineBlue;
    step.colorFx = assets::PrintFxColorMode::blue;
    step.shadow = assets::SpritePrintType::shadow;
    main.printFxStep = step;
  } else if (hasMaint && c.maintenance[slot].status780 > 0) {
    assets::PrintFxStep step;
    step.pass1 = assets::SpritePrintType::normal;
    step.pass2 = assets::SpritePrintType::outlineGold;
    step.shadow = assets::SpritePrintType::shadow;
    main.printFxStep = step;
  }
}

void appendLevitatePlatformLayer(const command_session::Continuation &c,
                                 const NativeSceneSourceBindings &b, unsigned slot,
                                 const std::map<unsigned, unsigned> &levitateWarmupElapsed,
                                 bool emitShadow, int shadowOffsetY, SceneEntitySource &entity) {
  // Exact Chaos.exe 0x00522880 + 0x00520540 + 0x004fb4ef..0x004fb602 (SP.080.platform-artwork):
  // For living non-naturally-flying creatures during Levitate warmup or active status819,
  // bind [ANI_90] (Effects11 seq 2 for 1x1, seq 3 for 2x2) at priority 5 (under body priority 6)
  // with species offset table 0x005e586c + half frame height and projected ground shadow.
  const auto &a = c.world.creatures[slot];
  if (a.ai.health <= 0 || a.ai.flying || b.naturalFlyers[a.ai.type])
    return;
  const bool levActive = slot < c.maintenance.size() && c.maintenance[slot].status819 > 0;
  const auto warmIt = levitateWarmupElapsed.find(slot);
  const bool levWarmup = warmIt != levitateWarmupElapsed.end();
  if (!levActive && !levWarmup)
    return;

  const std::size_t widthIdx = (a.width == 2u) ? 1u : 0u;
  const auto &platOpt = b.levitatePlatformVisuals[widthIdx].has_value()
                            ? b.levitatePlatformVisuals[widthIdx]
                            : b.levitatePlatformVisuals[0];
  if (!platOpt.has_value() || platOpt->resource.name.empty())
    return;

  const auto &platVis = *platOpt;
  const NativeSceneSourceBindings::LevitatePlatformVisual::FrameStep *step = nullptr;
  if (levActive && !platVis.sustain.empty()) {
    step = &platVis.sustain[(c.native.tick + slot) % platVis.sustain.size()];
  } else if (levWarmup && !platVis.windup.empty()) {
    const std::size_t idx = std::min<std::size_t>(warmIt->second, platVis.windup.size() - 1u);
    step = &platVis.windup[idx];
  } else if (!platVis.sustain.empty()) {
    step = &platVis.sustain[0];
  } else if (!platVis.windup.empty()) {
    step = &platVis.windup[0];
  }
  if (!step)
    return;

  SceneLayerSource plat;
  plat.channel = 5u;
  plat.priority = 5;
  plat.kind = static_cast<int>(platVis.printer);
  plat.lit = true;
  plat.livingOnly = true;
  plat.emitGroundShadow = emitShadow;
  plat.shadowOffsetY = shadowOffsetY;
  plat.animation.resource = platVis.resource;
  plat.animation.sequence = platVis.sequence;
  plat.animation.fixedFrame = step->frame;
  const auto &tab = kPe32LevitatePlatformOffsets[a.ai.type];
  plat.animation.fixedFrameOffset =
      reconstruction::AnimationOffset{tab[0] + step->dx, tab[1] + step->dy + step->halfHeight};
  entity.layers.push_back(std::move(plat));
}

void appendBurningFlameLayer(const command_session::Continuation &c,
                             const NativeSceneSourceBindings &b, unsigned slot,
                             SceneEntitySource &entity) {
  // Exact Chaos.exe 0x004fb43d..0x004fb4ef + 0x0052b2e8..0x0052b350:
  // Living creatures on fire (status744 > 0) render [ANI_6] (EFFECTS3, TRANSPARENT
  // printer = 2) at priority +8 in front of body: seq 3 for species 1 & 15,
  // seq 2 for all other creatures (including wizards).
  const auto &a = c.world.creatures[slot];
  if (a.ai.health <= 0 || slot >= c.maintenance.size() || c.maintenance[slot].status744 == 0u)
    return;
  const std::size_t sizeIdx = (a.ai.type == 1u || a.ai.type == 15u) ? 1u : 0u;
  const auto &burnOpt = b.burningFlameVisuals[sizeIdx].has_value() ? b.burningFlameVisuals[sizeIdx]
                                                                   : b.burningFlameVisuals[0];
  if (!burnOpt.has_value() || burnOpt->resource.name.empty() || burnOpt->steps.empty())
    return;
  const auto &burnVis = *burnOpt;
  const auto &step = burnVis.steps[(c.native.tick + slot * 3u) % burnVis.steps.size()];
  SceneLayerSource flame;
  flame.channel = 6u;
  flame.priority = 8;
  flame.kind = static_cast<int>(burnVis.printer);
  flame.lit = false;
  flame.livingOnly = true;
  flame.animation.resource = burnVis.resource;
  flame.animation.sequence = burnVis.sequence;
  flame.animation.fixedFrame = step.frame;
  flame.animation.fixedFrameOffset = reconstruction::AnimationOffset{step.dx, step.dy};
  entity.layers.push_back(std::move(flame));
}

void appendExcaliburOverlayLayer(const command_session::Continuation &c,
                                 const NativeSceneSourceBindings &b, unsigned slot,
                                 SceneEntitySource &entity) {
  // Exact Chaos.exe 0x0052008a..0x005200d2 (Creature::EquipWizardMode mode 1 Excalibur):
  // Living creatures or wizards with Excalibur active (animationKind == 1 or status821 > 0)
  // render the floating [ANI_36] sword (EFFECTS2 seq 40 + animFacing, NORMAL)
  // at AttachmentPoint::first (priority 7).
  const auto &a = c.world.creatures[slot];
  if (a.ai.health <= 0)
    return;
  const bool hasExcalibur =
      (a.animationKind == 1u) ||
      (slot < c.maintenance.size() && c.maintenance[slot].status821 > 0u);
  if (!hasExcalibur)
    return;
  const unsigned facing =
      (slot < c.execution.size() ? c.execution[slot].animationFacing : 0u) & 7u;
  const auto &exOpt = b.excaliburOverlayVisuals[facing].has_value()
                          ? b.excaliburOverlayVisuals[facing]
                          : b.excaliburOverlayVisuals[0];
  if (!exOpt.has_value() || exOpt->resource.name.empty() || exOpt->cycleStates.empty())
    return;
  const auto &exVis = *exOpt;
  SceneLayerSource sword;
  sword.channel = 7u;
  sword.priority = 8;
  sword.attachment = b.overlayPoints.at(a.ai.type);
  // Exact Chaos.exe 0x004faaee: Excalibur overlay pushes printer kind 0x1f (31, team color)
  // with shade + 32, priority + 8, and child offset.
  sword.kind = 31;
  sword.lit = exVis.lit;
  sword.shadeBoost = 32;
  sword.addChildOffset = true;
  sword.livingOnly = true;
  sword.animation.resource = exVis.resource;
  sword.animation.sequence = exVis.sequence;
  sword.animation.continuation =
      exVis.cycleStates[(c.native.tick + slot) % exVis.cycleStates.size()];
  entity.layers.push_back(std::move(sword));
}

void appendOwnerMarkerLayer(const command_session::Continuation &c,
                            const NativeSceneSourceBindings &b, unsigned slot,
                            SceneEntitySource &entity) {
  // Exact Chaos.exe 0x004f8960:1391-1409 (Sprites/markers.spr frames 26..33):
  // Non-local, living, non-selected creatures whose action != 3 and cell shade >= IndicatorLightLevel
  // render their army's faction pin (26 + army[owner].markerColor) at AttachmentPoint::first,
  // priority +11 (above Excalibur's +8), kind 31, shade +32.
  if (!b.ownerMarkerResource.has_value() || b.ownerMarkerFrameCount <= 26u)
    return;
  const auto &a = c.world.creatures[slot];
  if (a.ai.health <= 0 || a.ai.action == 3u)
    return;
  const int localOwner =
      (c.world.localOwner >= 0 && c.world.localOwner < 8) ? c.world.localOwner : 0;
  if (a.ai.owner < 0 || a.ai.owner >= 8 || a.ai.owner == localOwner)
    return;
  if (b.selectedCreatureSlots.count(slot) != 0u)
    return;
  const std::uint32_t markerColor = b.ownerMarkerColors[static_cast<std::size_t>(a.ai.owner)];
  const std::uint32_t frame = 26u + markerColor;
  SceneLayerSource pin;
  pin.channel = 8u;
  pin.priority = 11;
  pin.attachment = b.overlayPoints.at(a.ai.type);
  pin.kind = 31;
  pin.lit = true;
  pin.shadeBoost = 32;
  pin.minVisibleShade = b.ownerMarkerMinShade;
  pin.livingOnly = true;
  pin.animation.resource = *b.ownerMarkerResource;
  pin.animation.fixedFrame = frame < b.ownerMarkerFrameCount ? frame : 0u;
  entity.layers.push_back(std::move(pin));
}

void appendCreatureEntities(const command_session::Continuation &c,
                            const NativeSceneSourceBindings &b, SceneSourceSnapshot &result) {
  const auto count = c.world.creatures.size();
  const auto dimensions = c.world.dimensions;
  const auto levitateWarmupElapsed = collectLevitateWarmupElapsed(c, b);
  const double clampedAlpha = std::clamp(b.interpolationAlpha, 0.0, 1.0);

  for (unsigned i = 0; i < count; ++i) {
    const auto &a = c.world.creatures[i];
    if (!a.ai.active)
      continue;
    if (b.suppressHermesCreatureEntity && a.ai.type == 27u)
      continue;
    // PE32 wizards vanish when WIZARD_DIE (Effect 22) erupts rather than freezing
    // in a standing pose if battle outcome stops simulation before deathBehavior tick+1.
    if (a.ai.health == 0 && !b.wizardDeathVisuals.empty() &&
        (a.ai.type == 0 || a.ai.type == 24 || a.ai.type == 25 || a.ai.type == 26))
      continue;
    if (a.ai.slot != i || a.ai.type >= 28 || !c.generations[i])
      throw std::invalid_argument("Native scene creature generation/type");

    const auto &animation = c.native.animation[i];
    const auto &execution = c.execution[i];
    SceneEntitySource entity;
    entity.identity = {game::Family::creature, i, c.generations[i]};
    entity.type = a.ai.type;
    entity.owner = a.ai.owner;
    entity.health = a.ai.health;
    entity.cell = point(a.ai.position);
    entity.fine = point(a.finePosition);

    // Apply PE32 root-motion residual compensation (actionRouteCounters[1..2]) so baked
    // .ani spriteOffset walk displacement cancels cleanly on every walk-cycle rewind
    // instead of moving at 2x speed and snapping backward. Because SceneSession projects
    // directly from entity.fine (not visit.anchor(nextCell)), no destination step offset
    // is added here: project(fine + residual) == visit.anchor(to) + projectDelta(fine - 32*from + residual + step).
    if (!b.crocodileViewZero || entity.type != 17) {
      const int residualX = signedWord(execution.actionRouteCounters[1]);
      const int residualY = signedWord(execution.actionRouteCounters[2]);
      entity.fine.x = signedWord(std::uint32_t(entity.fine.x) + std::uint32_t(residualX));
      entity.fine.y = signedWord(std::uint32_t(entity.fine.y) + std::uint32_t(residualY));
    }
    applyCreatureSubframeInterpolation(a, entity.identity, b, dimensions, clampedAlpha,
                                       entity.fine);

    entity.width = a.width;
    entity.visible = a.ai.visible;
    if (a.ai.owner >= 0 && a.ai.owner < 8 && entity.visible[unsigned(a.ai.owner)] == 0u)
      entity.visible[unsigned(a.ai.owner)] = 1u;

    int shadowOffsetY = 0;
    bool creatureFlying = false;
    const bool emitShadow = b.visualElevationAndShadows && a.ai.health > 0;
    if (emitShadow) {
      shadowOffsetY =
          applyCreatureElevationAndShadow(c, b, i, clampedAlpha, entity.fine, creatureFlying);
    }

    if (b.crocodileViewZero && entity.type == 17) {
      entity.viewZeroBody = crocodilePlacement(c, i);
    } else {
      entity.creatureDepth = buildCreatureDepthState(c, i, creatureFlying, entity.fine);
    }

    auto body = animation.body;
    if (!body.bound)
      body.asset = b.bodyAssets.at(a.ai.type);
    auto main = layer(body, 0, b);
    bool wizardResourceOverridden = false;
    if (a.ai.type == 0 && a.ai.owner >= 0 && a.ai.owner < 8 &&
        b.wizardOwnerResources[std::size_t(a.ai.owner)].has_value()) {
      const auto &overrideRes = *b.wizardOwnerResources[std::size_t(a.ai.owner)];
      if (overrideRes.kind != main.animation.resource.kind ||
          overrideRes.name != main.animation.resource.name) {
        main.animation.resource = overrideRes;
        // All wizard ANIs (wizard1..6.ani, celticwizard.ani, Medwizard01.ani) share the
        // exact 17-record walk cycle in seq 0..7 (12 frames + Event 2 at index 14).
        // Keeping the simulation's body.state continuation during walk sequences keeps
        // baked .ani spriteOffset lockstep-synchronized with actionRouteCounters[1..2]
        // (residualX/Y), preventing out-of-phase back-and-forth sprite jumping.
        // Non-walk sequences (cast/idle/death) still reset continuation because their
        // record counts differ across wizard ANIs.
        const bool compatibleWalkContinuation =
            body.bound && body.sequence < 8u && body.state.forward.active && !body.state.reverse &&
            body.state.forward.pc < 17u &&
            (!body.state.forward.displayedRecord || *body.state.forward.displayedRecord < 17u);
        if (!compatibleWalkContinuation) {
          main.animation.continuation.reset();
          wizardResourceOverridden = true;
        }
      }
    }
    main.animation.fallbackWhenEmpty = !wizardResourceOverridden;
    main.animation.fallbackSequence = b.fallbackBases.at(a.ai.type) + execution.animationFacing;
    if (!body.bound)
      main.animation.sequence = main.animation.fallbackSequence;
    if (emitShadow) {
      main.emitGroundShadow = true;
      main.shadowOffsetY = shadowOffsetY;
    }
    applyCreatureStatusPrintFx(c, b, i, entity.identity, main);
    entity.layers.push_back(std::move(main));

    appendLevitatePlatformLayer(c, b, i, levitateWarmupElapsed, emitShadow, shadowOffsetY, entity);
    appendBurningFlameLayer(c, b, i, entity);

    if (animation.overlay.bound && a.animationKind != 3u) {
      auto overlay = layer(animation.overlay, 4, b);
      overlay.attachment = b.overlayPoints.at(a.ai.type);
      overlay.priority = a.animationKind == 1 ? 8 : 7;
      if (a.animationKind == 1) {
        overlay.kind = 31;
        overlay.shadeBoost = 32;
        overlay.addChildOffset = true;
      }
      overlay.livingOnly = a.animationKind == 1;
      entity.layers.push_back(std::move(overlay));
    } else if (a.animationKind != 3u) {
      appendExcaliburOverlayLayer(c, b, i, entity);
    }
    appendOwnerMarkerLayer(c, b, i, entity);

    SceneCreatureView view;
    view.identity = entity.identity.token();
    view.active = true;
    view.position = {a.ai.position.x, a.ai.position.y, execution.animationFacing};
    view.state = {c.actions.motion[i].direction,
                  execution.animationFacing,
                  a.animationKind,
                  execution.animationOffset,
                  execution.block722 != 0,
                  false,
                  execution.block855 != 0};
    if (a.animationKind == 3) {
      const auto special = b.special.at(a.ai.type);
      if (!special || special->catalogIndex >= b.specialCatalog.size())
        throw std::invalid_argument("Native special ANI producer is unclassified");
      view.special = special;
      // Exact Chaos.exe 0x004fb150..0x004fb264 (mode 3 Ornithopter wings [ANI_22]):
      // priority +5 (behind body priority +6), printer kind 0x1f (31), shade +32,
      // child offset added; width==2 uses AttachmentPoint::second, width==1 uses
      // AttachmentPoint::first plus half wing sprite height (shr eax, 1).
      SceneLayerSource visual;
      visual.channel = 1;
      visual.animation.resource = b.specialCatalog[special->catalogIndex];
      visual.animation.sequence = special->sequenceBase + execution.animationFacing;
      if (animation.overlay.bound && animation.overlay.sequence == visual.animation.sequence)
        visual.animation.continuation = animation.overlay.state;
      visual.attachment = (a.width == 2u) ? reconstruction::AttachmentPoint::second
                                          : reconstruction::AttachmentPoint::first;
      visual.kind = 31;
      visual.shadeBoost = 32;
      visual.addChildOffset = true;
      visual.addHalfSpriteHeight = (a.width != 2u);
      visual.livingOnly = true;
      visual.priority = 5;
      entity.layers.push_back(std::move(visual));
    }
    if (view.state.secondary) {
      const auto index = b.secondaryAuxiliary.at(a.ai.type);
      if (!index || *index >= animation.auxiliary.size() || !animation.auxiliary[*index].bound)
        throw std::invalid_argument("Native secondary ANI producer is unclassified");
      auto visual = layer(animation.auxiliary[*index], 2, b);
      visual.attachment = reconstruction::AttachmentPoint::second;
      visual.priority = 7;
      entity.layers.push_back(std::move(visual));
    }
    if (auto linked = b.linkedEffects.find(entity.identity); linked != b.linkedEffects.end())
      view.linkedEffect = linked->second;
    else if (a.animationKind == 2)
      throw std::invalid_argument(
          "Native kind2 linked effect requires identified producer (including explicit absence)");
    entity.creatureView = view;
    result.entities.push_back(std::move(entity));
  }
}

bool hasEffectAniFrames(const NativeSceneSourceBindings::EffectAniVisual &vis) {
  return !vis.cycleFrames.empty() || !vis.cycleStates.empty();
}

void applyEffectAniFrame(SceneLayerSource &visual,
                         const NativeSceneSourceBindings::EffectAniVisual &vis,
                         std::size_t phase) {
  if (!vis.cycleFrames.empty()) {
    const auto &cf = vis.cycleFrames[phase % vis.cycleFrames.size()];
    visual.animation.fixedFrame = cf.frame;
    visual.animation.fixedFrameOffset = cf.offset;
  } else {
    visual.animation.continuation = vis.cycleStates[phase % vis.cycleStates.size()];
  }
}

bool atEntityBudget(const NativeSceneSourceBindings &b,
                    const SceneSourceSnapshot &result) {
  return b.maxEntities > 0u && result.entities.size() >= b.maxEntities;
}

void appendFireZoneEntities(const command_session::Continuation &c,
                            const NativeSceneSourceBindings &b, unsigned effectIndex,
                            const command_session::NativeWizardEffect &effect,
                            std::uint32_t &fireExtraCursor,
                            SceneSourceSnapshot &result) {
  // Exact Chaos.exe Effect::Init(0x0e) (0x004952be..0x0049534a):
  // Active SPELL_58 Fire renders [ANI_6] (EFFECTS3 seq 0..3, TRANSPARENT) on EVERY
  // burning cell in ex.trailCells (not just ex.aim), picking flame size by tile
  // flammability (>=48 -> seq 0, >=20 -> seq 1, >=5 -> seq 2, <5 -> seq 3).
  const auto dimensions = c.world.dimensions;
  const auto &ex = *effect.extended;
  const std::uint32_t gen = effect.generation ? effect.generation : 1u;
  const int spanFx = dimensions.x * 32;
  const int spanFy = dimensions.y * 32;

  std::vector<model::Cell> burnCells;
  if (!ex.trailCells.empty())
    burnCells = ex.trailCells;
  else
    burnCells.push_back(ex.aim);

  const std::uint8_t minVis = isAlliedToLocalOwner(c, ex.owner) ? 1u : 2u;
  for (std::size_t ci = 0; ci < burnCells.size(); ++ci) {
    if (atEntityBudget(b, result))
      break;
    const auto &bc = burnCells[ci];
    const int cx = std::clamp(bc.x, 0, std::max(0, dimensions.x - 1));
    const int cy = std::clamp(bc.y, 0, std::max(0, dimensions.y - 1));
    const int cz = std::clamp(bc.z, 0, std::max(0, dimensions.z - 1));
    if (cellVisibilityAt(b, dimensions, cx, cy) < minVis)
      continue;
    const std::size_t cIdx =
        (std::size_t(cz) * std::size_t(dimensions.y) + std::size_t(cy)) *
            std::size_t(dimensions.x) +
        std::size_t(cx);
    const std::uint16_t cellLinks = cIdx < c.native.cells.size() ? c.native.cells[cIdx].links : 0u;
    // Exact Chaos.exe 0x0049a600 (0x0049a73a..0x0049a76c Effect::IsCutByRoofPlane):
    // [FXA_14] ClippedToHeight=TRUE hides Fire flames on cells whose detail tier
    // (flags8 & 3) exceeds terrainDetailLevel (0x689995, e.g. concealed tree canopies at det=1).
    if (b.fireClippedToHeight && (cellLinks & 3u) > b.terrainDetailLevel)
      continue;
    const std::uint16_t tileKind = cIdx < c.native.cells.size() ? c.native.cells[cIdx].kind : 0u;
    // Exact Chaos.exe 0x004952ef..0x0049534a -> 0x004e1110: select EFFECTS3 seq 0..3
    // from tile voxel-mask max Z-slice popcount (>=48 -> 0, >=20 -> 1, >=5 -> 2, <5 -> 3).
    const std::size_t tier =
        tileKind < b.terrainFireTier.size() ? std::size_t(b.terrainFireTier[tileKind]) : 0u;

    const NativeSceneSourceBindings::EffectAniVisual *fireVis = nullptr;
    if (b.fireFlameVisuals[tier].has_value() && hasEffectAniFrames(*b.fireFlameVisuals[tier])) {
      fireVis = &*b.fireFlameVisuals[tier];
    } else if (const auto it58 = b.extendedSpellVisuals.find(58u);
               it58 != b.extendedSpellVisuals.end() && hasEffectAniFrames(it58->second)) {
      fireVis = &it58->second;
    }
    if (!fireVis || fireVis->resource.name.empty())
      continue;

    std::uint32_t slotId = 0u;
    if (ci == 0u) {
      if (effectIndex >= effect_slots::kPrimaryCap)
        continue;
      slotId = effect_slots::kPrimaryBase + effectIndex;
    } else {
      if (fireExtraCursor >= effect_slots::kFireExtraCap)
        break;
      slotId = effect_slots::kFireExtraBase + fireExtraCursor++;
    }
    const int fx = wrapFine(cx * 32 + 16, spanFx);
    const int fy = wrapFine(cy * 32 + 16, spanFy);
    // Exact Chaos.exe 0x00494ab0 case 0xe (fine.z = cz << 4) + 0x004f8960:359
    // (draws at visit.anchorY - (fine.z & 15) = visit.anchorY). Because
    // TerrainViewProjection::project(cx*32+16, cy*32+16, fz).y == visit.anchorY + 16*cz + 16 - fz,
    // fz = cz * 16 + 16 lands squarely on visit.anchorY regardless of tile surfaceH,
    // while entity.cell stays at exact layer cz for lighting and roof cutaway checks.
    const int fz = cz * 16 + 16;
    SceneEntitySource entity;
    entity.identity = {game::Family::missileEffect, slotId, gen};
    entity.type = 58u;
    entity.owner = int(ex.owner);
    entity.requiresLightAdmission = false;
    entity.projectEffectFromCell = false;
    entity.cell = {cx, cy, cz};
    entity.fine = {fx, fy, fz};
    entity.effectDraw = SceneEffectDrawState{fireVis->printer, fireVis->lit};

    SceneLayerSource visual;
    visual.channel = 3;
    visual.kind = int(fireVis->printer);
    visual.priority = 7;
    visual.lit = fireVis->lit;
    visual.animation.resource = fireVis->resource;
    visual.animation.sequence = fireVis->sequence;
    applyEffectAniFrame(visual, *fireVis, c.native.tick + effectIndex * 5u + ci * 3u);
    entity.layers.push_back(std::move(visual));
    result.entities.push_back(std::move(entity));
  }
}

unsigned resolveExtendedEffectPhase(const command_session::NativeWizardEffect &effect) {
  const auto &ex = *effect.extended;
  if (ex.kind == command_session::NativeExtendedEffectKind::castDelivery) {
    // PE32 THROWCAST (6) / STRAIGHTCAST (7) / AGENT3 (30) traveling cast orb.
    return 3u;
  }
  if (ex.kind == command_session::NativeExtendedEffectKind::terrainEdit &&
      effect.placement.active && effect.placement.type == 0x28u) {
    // Exact Chaos.exe 0x00496ea9 (ET 0x28, param 0x1f = 31): Tangle Seed [ANI_31] burst.
    return 4u;
  }
  if (effect.spell == 33u) {
    // Gooey Blob: ANI_41 start -> ANI_42 norm -> ANI_43 die
    return ex.appliedCount == 0u ? 1u : (ex.remainingTicks <= 8u ? 2u : 0u);
  }
  if (effect.spell == 75u) {
    // Tornado: ANI_9 spinup -> ANI_10 loop
    return ex.appliedCount == 0u ? 1u : 0u;
  }
  if (effect.spell == 34u) {
    // Meteor Shower: ANI_55 falling -> ANI_57 terrain hit
    return (ex.pulseInterval > 0u && ex.pulseCounter == 0u && ex.appliedCount > 0u) ? 2u : 1u;
  }
  if (effect.spell == 62u || effect.spell == 89u) {
    // Super Fireball: ANI_0 projectile in flight, ANI_59 lingering flame
    return effect.placement.active ? 0u : 2u;
  }
  return 0u;
}

void appendExtendedWizardEffectEntity(const command_session::Continuation &c,
                                      const NativeSceneSourceBindings &b, unsigned effectIndex,
                                      const command_session::NativeWizardEffect &effect,
                                      SceneSourceSnapshot &result) {
  const auto dimensions = c.world.dimensions;
  const auto &ex = *effect.extended;
  // Exact Chaos.exe 0x00495df2 (ET 0x2e Guardian bolt), 0x00495e47 (ET 0x2a Totem of Life
  // bolt), and 0x00495080 (ET 0x0b Holy Water): all call 0x464c80 to clear sprite animation
  // and render via the 3D fractal lightning pool / radial wave + particles instead.
  if (ex.kind == command_session::NativeExtendedEffectKind::terrainEdit &&
      effect.spell == 38u && ex.resolved &&
      (effect.placement.type == 47u || effect.placement.type == 22u ||
       ex.radius == 0x17u || ex.hopsRemaining == 8u ||
       ex.hopsRemaining == 22u ||
       ex.hopsRemaining == 0x3bu || ex.hopsRemaining == 0x3du)) {
    // Lifespan-expire creature bury sinks (ET 0x2f), saved wizard death slots
    // (ET 22), falling collapsed terrain blocks (ET 0x17), summon puffs (ET 8),
    // melee hit sparks (ET 0x3b), and falling world objects (ET 0x3d) reuse
    // spell=38 terrainEdit records and should not display Bury ANI_51 sparkles.
    return;
  }
  if (effect.placement.active &&
      ((ex.kind == command_session::NativeExtendedEffectKind::castDelivery &&
        (effect.placement.type == 0x2au || effect.placement.type == 0x2eu)) ||
       (ex.kind == command_session::NativeExtendedEffectKind::terrainEdit &&
        effect.placement.type == 0x0bu))) {
    return;
  }
  const unsigned phase = resolveExtendedEffectPhase(effect);
  auto visIt = b.extendedSpellVisuals.find(effect.spell | (phase << 16));
  if (visIt == b.extendedSpellVisuals.end() && phase != 0u)
    visIt = b.extendedSpellVisuals.find(effect.spell);
  if (visIt == b.extendedSpellVisuals.end())
    return;
  const auto &vis = visIt->second;
  if (vis.resource.name.empty() || !hasEffectAniFrames(vis))
    return;
  if (atEntityBudget(b, result))
    return;

  const int maxFz = std::max(0, dimensions.z * 16 - 1);
  int fx = ex.aim.x * 32 + 16;
  int fy = ex.aim.y * 32 + 16;
  int fz = ex.aim.z * 16 + vis.liftZ;
  const bool movingDelivery =
      ex.kind == command_session::NativeExtendedEffectKind::areaProjectile ||
      ex.kind == command_session::NativeExtendedEffectKind::summonThrow ||
      ex.kind == command_session::NativeExtendedEffectKind::castDelivery;
  if (movingDelivery && effect.placement.active) {
    fx = signedWord(effect.placement.units[0]);
    fy = signedWord(effect.placement.units[1]);
    fz = signedWord(effect.placement.units[2]) + vis.liftZ;
  } else if ((ex.kind == command_session::NativeExtendedEffectKind::targetedBuff ||
              ex.kind == command_session::NativeExtendedEffectKind::targetedDebuff) &&
             ex.target < c.world.creatures.size() && c.world.creatures[ex.target].ai.active) {
    const auto &tgt = c.world.creatures[ex.target];
    fx = tgt.finePosition.x + 16;
    fy = tgt.finePosition.y + 16;
    fz = tgt.finePosition.z + vis.liftZ;
  } else if (ex.kind == command_session::NativeExtendedEffectKind::bombardment &&
             effect.spell == 34u && phase == 1u) {
    const unsigned period = std::max(1u, ex.pulseInterval);
    const unsigned progress = (c.native.tick + effectIndex * 3u) % period;
    const int dropSteps = int(period - 1u - progress);
    fx -= dropSteps * 5;
    fy -= dropSteps * 3;
    fz += dropSteps * 9;
  }

  fx = wrapFine(fx, dimensions.x * 32);
  fy = wrapFine(fy, dimensions.y * 32);
  fz = std::clamp(fz, 0, maxFz);
  const game::Point cell{std::clamp(fx / 32, 0, std::max(0, dimensions.x - 1)),
                         std::clamp(fy / 32, 0, std::max(0, dimensions.y - 1)),
                         std::clamp(fz / 16, 0, std::max(0, dimensions.z - 1))};
  const std::uint8_t minVis = isAlliedToLocalOwner(c, ex.owner) ? 1u : 2u;
  if (cellVisibilityAt(b, dimensions, cell.x, cell.y) < minVis)
    return;

  if (effectIndex >= effect_slots::kPrimaryCap)
    return;
  const std::uint32_t gen = effect.generation ? effect.generation : 1u;
  SceneEntitySource entity;
  entity.identity = {game::Family::missileEffect, effect_slots::kPrimaryBase + effectIndex, gen};
  entity.type = effect.spell;
  entity.owner = int(ex.owner);
  entity.requiresLightAdmission = false;
  entity.projectEffectFromCell = false;
  entity.cell = cell;
  entity.fine = {fx, fy, fz};
  if (movingDelivery)
    interpolateEntityFine(entity.fine, entity.identity, b, dimensions, /*clampZ=*/true);

  entity.effectDraw = SceneEffectDrawState{vis.printer, vis.lit};
  SceneLayerSource visual;
  visual.channel = 3;
  visual.kind = int(vis.printer);
  visual.priority = 7;
  visual.lit = vis.lit;
  if (ex.kind == command_session::NativeExtendedEffectKind::summonThrow ||
      (ex.kind == command_session::NativeExtendedEffectKind::castDelivery &&
       ex.hopsRemaining == 6u)) {
    const double tFrac = double(std::min(ex.pulseCounter, std::max(1u, ex.pulseInterval))) /
                         double(std::max(1u, ex.pulseInterval));
    const int groundZ = int(std::lround(
        double(ex.origin.z * 16) + (double(ex.aim.z * 16) - double(ex.origin.z * 16)) * tFrac));
    visual.emitGroundShadow = true;
    visual.shadowOffsetY = std::max(0, entity.fine.z - groundZ);
  }
  visual.animation.resource = vis.resource;
  visual.animation.sequence = vis.sequence;
  applyEffectAniFrame(visual, vis, c.native.tick + effectIndex * 5u);
  entity.layers.push_back(std::move(visual));
  result.entities.push_back(std::move(entity));
}

void appendClassicWizardEffectEntity(const command_session::Continuation &c,
                                     const NativeSceneSourceBindings &b, unsigned effectIndex,
                                     const command_session::NativeWizardEffect &effect,
                                     SceneSourceSnapshot &result) {
  if (!effect.generation || effect.animationAsset >= b.animations.size())
    throw std::invalid_argument("Native scene effect generation/asset");
  if (effectIndex >= effect_slots::kPrimaryCap || atEntityBudget(b, result))
    return;
  const auto dimensions = c.world.dimensions;
  SceneEntitySource entity;
  entity.identity = {game::Family::missileEffect, effect_slots::kPrimaryBase + effectIndex,
                     effect.generation};
  entity.type = effect.placement.type;
  entity.owner = -1;
  entity.requiresLightAdmission = true;
  entity.cell = {int(effect.placement.position[0]), int(effect.placement.position[1]),
                 int(effect.placement.position[2])};
  entity.fine = {signedWord(effect.placement.units[0]), signedWord(effect.placement.units[1]),
                 signedWord(effect.placement.units[2])};
  if (effect.spell == 41 || effect.spell == 42) {
    // Cure and Blood Lust own a cast position, not a moving projectile record.
    // Track the live target creature while animating (PE32 0x004970e0 -> 0x004896b0).
    auto q = effect.cure.position;
    if (effect.cure.target < c.world.creatures.size()) {
      const auto &tgt = c.world.creatures[effect.cure.target];
      if (tgt.ai.active && tgt.ai.health > 0) {
        q = {std::clamp(tgt.finePosition.x + int(tgt.aimXY), 0, dimensions.x * 32 - 1),
             std::clamp(tgt.finePosition.y + int(tgt.aimXY), 0, dimensions.y * 32 - 1),
             std::clamp(tgt.finePosition.z + tgt.aimZ, 0, dimensions.z * 16 - 1)};
      }
    }
    if (q.x < 0 || q.y < 0 || q.z < 0 || q.x >= dimensions.x * 32 || q.y >= dimensions.y * 32 ||
        q.z >= dimensions.z * 16)
      throw std::out_of_range("Native Cure/Blood Lust coordinates");
    entity.type = effect.cure.type;
    entity.fine = {q.x, q.y, q.z};
    entity.cell = {q.x / 32, q.y / 32, q.z / 16};
  } else if (entity.cell.x < 0 || entity.cell.x >= dimensions.x || entity.cell.y < 0 ||
             entity.cell.y >= dimensions.y || entity.cell.z < 0 || entity.cell.z >= dimensions.z) {
    return;
  }

  SceneLayerSource visual;
  visual.channel = 3;
  // Exact PE32 effectani.cfg: [ANI_74] Cure (EFFECTS3 seq 14) uses SpritePrinter = TRANSPARENT (2),
  // and effects.cfg [FXA_77] (0x4d) has LightSourceAffected = TRUE.
  if (effect.spell == 41) {
    entity.effectDraw = SceneEffectDrawState{2u, true, true, false, false};
    visual.kind = 2;
    visual.lit = true;
    visual.priority = 7;
  } else {
    visual.kind = 0;
    visual.priority = 6;
  }
  visual.animation.resource = b.animations[effect.animationAsset];
  visual.animation.sequence = effect.animationSequence;
  visual.animation.continuation = effect.animation;
  entity.layers.push_back(std::move(visual));

  // Placement initializes both recount coordinates to -1. The first
  // movement refresh supplies them. Lit emitters still require admission
  // in SceneSession, while an unlit launch already has a valid position.
  if (effect.placement.initialized &&
      (effect.placement.sentinels[6] != UINT32_MAX ||
       effect.placement.sentinels[7] != UINT32_MAX)) {
    const auto x = effect.placement.sentinels[6];
    const auto y = effect.placement.sentinels[7];
    if (x >= unsigned(dimensions.x) || y >= unsigned(dimensions.y))
      throw std::out_of_range("Native effect light admission coordinates");
    entity.lightAdmission = game::Point{int(x), int(y), entity.cell.z};
  }

  SceneEffectView view;
  if (auto supplied = b.effectCamera.find(entity.identity); supplied != b.effectCamera.end()) {
    view = supplied->second;
    if (view.identity != entity.identity.token() || !view.active || view.state.type != entity.type)
      throw std::invalid_argument("Native effect camera producer identity/type");
  } else if (entity.type == 0 || entity.type == 4 || entity.type == 7 || entity.type == 20 ||
             entity.type == 63 || entity.type == 81 || entity.type == 51 || entity.type == 52) {
    throw std::invalid_argument(
        "Native effect camera branch requires identified metadata producer");
  }
  view.identity = entity.identity.token();
  view.active = true;
  view.state.type = entity.type;
  view.state.column = entity.cell.x;
  view.state.row = entity.cell.y;
  entity.effectView = view;
  result.entities.push_back(std::move(entity));
}

void appendMultiCellHazardEntities(const command_session::Continuation &c,
                                   const NativeSceneSourceBindings &b, unsigned effectIndex,
                                   const command_session::NativeWizardEffect &effect,
                                   std::uint32_t &hazardExtraCursor,
                                   SceneSourceSnapshot &result) {
  // Multi-cell spreading hazards: Gooey Blob (33 -> ANI_41/42/43) and
  // Tangle Vine (35 -> ANI_63) render on every cell in ex.trailCells.
  const auto dimensions = c.world.dimensions;
  const auto &ex = *effect.extended;
  const unsigned phase = resolveExtendedEffectPhase(effect);
  auto visIt = b.extendedSpellVisuals.find(effect.spell | (phase << 16));
  if (visIt == b.extendedSpellVisuals.end() && phase != 0u)
    visIt = b.extendedSpellVisuals.find(effect.spell);
  if (visIt == b.extendedSpellVisuals.end())
    return;
  const auto &vis = visIt->second;
  if (vis.resource.name.empty() || !hasEffectAniFrames(vis))
    return;

  std::vector<model::Cell> cells;
  if (!ex.trailCells.empty())
    cells = ex.trailCells;
  else
    cells.push_back(ex.aim);

  const std::uint32_t gen = effect.generation ? effect.generation : 1u;
  const int spanFx = dimensions.x * 32;
  const int spanFy = dimensions.y * 32;
  const int maxFz = std::max(0, dimensions.z * 16 - 1);
  const std::uint8_t minVis = isAlliedToLocalOwner(c, ex.owner) ? 1u : 2u;
  for (std::size_t ci = 0u; ci < cells.size(); ++ci) {
    if (atEntityBudget(b, result))
      break;
    const auto &hc = cells[ci];
    const int cx = std::clamp(hc.x, 0, std::max(0, dimensions.x - 1));
    const int cy = std::clamp(hc.y, 0, std::max(0, dimensions.y - 1));
    const int cz = std::clamp(hc.z, 0, std::max(0, dimensions.z - 1));
    if (cellVisibilityAt(b, dimensions, cx, cy) < minVis)
      continue;
    std::uint32_t slotId = 0u;
    if (ci == 0u) {
      if (effectIndex >= effect_slots::kPrimaryCap)
        continue;
      slotId = effect_slots::kPrimaryBase + effectIndex;
    } else {
      if (hazardExtraCursor >= effect_slots::kHazardExtraCap)
        break;
      slotId = effect_slots::kHazardExtraBase + hazardExtraCursor++;
    }
    const int fx = wrapFine(cx * 32 + 16, spanFx);
    const int fy = wrapFine(cy * 32 + 16, spanFy);
    const int fz = std::clamp(cz * 16 + vis.liftZ, 0, maxFz);
    SceneEntitySource entity;
    entity.identity = {game::Family::missileEffect, slotId, gen};
    entity.type = effect.spell;
    entity.owner = int(ex.owner);
    entity.requiresLightAdmission = false;
    entity.projectEffectFromCell = false;
    entity.cell = {cx, cy, std::clamp(fz / 16, 0, std::max(0, dimensions.z - 1))};
    entity.fine = {fx, fy, fz};
    entity.effectDraw = SceneEffectDrawState{vis.printer, vis.lit};
    SceneLayerSource visual;
    visual.channel = 3;
    visual.kind = int(vis.printer);
    visual.priority = 7;
    visual.lit = vis.lit;
    visual.animation.resource = vis.resource;
    visual.animation.sequence = vis.sequence;
    applyEffectAniFrame(visual, vis, c.native.tick + effectIndex * 5u + ci * 3u);
    entity.layers.push_back(std::move(visual));
    result.entities.push_back(std::move(entity));
  }
}

void appendTornadoFunnelEntities(const command_session::Continuation &c,
                                 const NativeSceneSourceBindings &b, unsigned effectIndex,
                                 const command_session::NativeWizardEffect &effect,
                                 std::uint32_t &tornadoCursor,
                                 SceneSourceSnapshot &result) {
  // Exact Chaos.exe 0x00492b40 -> ET 0x14 (ANI_64, EFFECTS4 seqs 2..17, TRANSPARENT50):
  // 9 vertically stacked spiraling cloud layers, each composed of 4 quadrant arcs
  // placed at cell offsets 0x005dfe38 = {(-1,-1), (-1,+1), (+1,+1), (+1,-1)} with
  // sequence table 0x005dfb38..0x005dfce8 rotated by camera view (0..3):
  //   layers 0..2 -> tier 0 (seqs 2..5), layers 3..4 -> tier 1 (seqs 6..9),
  //   layers 5..7 -> tier 2 (seqs 10..13), layer 8 -> tier 3 (seqs 14..17).
  const auto dimensions = c.world.dimensions;
  const auto &ex = *effect.extended;
  const int cx = std::clamp(ex.aim.x, 0, std::max(0, dimensions.x - 1));
  const int cy = std::clamp(ex.aim.y, 0, std::max(0, dimensions.y - 1));
  const int cz = std::clamp(ex.aim.z, 0, std::max(0, dimensions.z - 1));
  const std::uint8_t minVis = isAlliedToLocalOwner(c, ex.owner) ? 1u : 2u;
  if (cellVisibilityAt(b, dimensions, cx, cy) < minVis)
    return;

  static constexpr std::array<unsigned, 9> kLayerTier{{0u, 0u, 0u, 1u, 1u, 2u, 2u, 2u, 3u}};
  // Exact quadrant cell offsets matching Effects4.ani sequences 2..17:
  //   q=0 (+1,+1) -> screen (  0,+32) cancelled by ani (  0,-32) [seqs 6,10,14]
  //   q=1 (+1,-1) -> screen (+64,  0) cancelled by ani (-64,  0) [seqs 7,11,15]
  //   q=2 (-1,-1) -> screen (  0,-32) cancelled by ani (  0,+32) [seqs 8,12,16]
  //   q=3 (-1,+1) -> screen (-64,  0) cancelled by ani (+64,  0) [seqs 9,13,17]
  // Rotating slot by +camView keeps all 4 quadrants aligned to (0,0) across views 0..3
  // while preserving exact 4-corner back-to-front isometric Z-sorting around units inside.
  static constexpr std::array<int, 4> kQuadDx{{1, 1, -1, -1}};
  static constexpr std::array<int, 4> kQuadDy{{1, -1, -1, 1}};
  const unsigned camView = result.sourceView & 3u;
  const std::uint32_t gen = effect.generation ? effect.generation : 1u;
  const int maxFz = std::max(0, dimensions.z * 16 - 1);
  auto wrapCell = [](int v, int span) {
    if (span <= 0)
      return 0;
    int r = v % span;
    return r < 0 ? r + span : r;
  };

  // Exact Chaos.exe 0x00492b40 (Effect::SpinupTornado): grows 1 layer (4 quads) per tick
  // from cz + 1 up to 9 layers over the first 9 ticks (ex.appliedCount = 1..9).
  const unsigned activeLayers =
      std::clamp(ex.appliedCount == 0u ? 1u : ex.appliedCount, 1u, 9u);
  bool emittedAny = false;
  for (unsigned layer = 0u; layer < activeLayers; ++layer) {
    const unsigned tierBase = kLayerTier[layer] * 4u;
    // Exact 0x00492ba8..0x00492bb8: Tornado layer counter starts at 1 (cz + 1 .. cz + 9).
    const int fz = std::clamp((cz + 1 + int(layer)) * 16, 0, maxFz);
    const int cellZ = std::clamp(fz / 16, 0, std::max(0, dimensions.z - 1));
    for (unsigned quad = 0u; quad < 4u; ++quad) {
      if (atEntityBudget(b, result))
        break;
      const unsigned slot = tierBase + ((quad + camView) & 3u);
      if (slot >= b.tornadoFunnelVisuals.size() || !b.tornadoFunnelVisuals[slot].has_value())
        continue;
      const auto &vis = *b.tornadoFunnelVisuals[slot];
      if (vis.resource.name.empty() || !hasEffectAniFrames(vis))
        continue;
      const int dx = kQuadDx[quad];
      const int dy = kQuadDy[quad];
      const int qx = wrapCell(cx + dx, dimensions.x);
      const int qy = wrapCell(cy + dy, dimensions.y);
      if (tornadoCursor >= effect_slots::kTornadoCap)
        break;
      // Exact 0x00492cf8..0x00492d10 tie-break nudge: dx == +1 -> fx - 1, dy == -1 -> fy + 1.
      const int fx = qx * 32 + 16 - (dx == 1 ? 1 : 0);
      const int fy = qy * 32 + 16 + (dy == -1 ? 1 : 0);
      SceneEntitySource entity;
      entity.identity = {
          game::Family::missileEffect,
          effect_slots::kTornadoBase + tornadoCursor++, gen};
      entity.type = 75u;
      entity.owner = int(ex.owner);
      entity.requiresLightAdmission = false;
      entity.projectEffectFromCell = false;
      entity.cell = {qx, qy, cellZ};
      entity.fine = {fx, fy, fz};
      entity.effectDraw = SceneEffectDrawState{vis.printer, vis.lit};
      SceneLayerSource visual;
      visual.channel = 3;
      visual.kind = int(vis.printer);
      visual.priority = 7;
      visual.lit = vis.lit;
      visual.animation.resource = vis.resource;
      visual.animation.sequence = vis.sequence;
      applyEffectAniFrame(visual, vis, c.native.tick + layer);
      entity.layers.push_back(std::move(visual));
      result.entities.push_back(std::move(entity));
      emittedAny = true;
    }
  }
  if (!emittedAny)
    appendExtendedWizardEffectEntity(c, b, effectIndex, effect, result);
}

void appendWizardEffectEntities(const command_session::Continuation &c,
                                const NativeSceneSourceBindings &b, SceneSourceSnapshot &result) {
  if (!c.native.wizards)
    return;
  if (c.native.wizards->effects.size() > 65536)
    throw std::length_error("Native scene effect pool bound");

  std::uint32_t fireExtraCursor = 0u;
  std::uint32_t hazardExtraCursor = 0u;
  std::uint32_t tornadoCursor = 0u;
  for (unsigned i = 0; i < c.native.wizards->effects.size(); ++i) {
    const auto &effect = c.native.wizards->effects[i];
    if (!effect.active)
      continue;
    if (effect.extended.has_value()) {
      if (b.extendedSpellVisuals.empty())
        continue;
      if (effect.spell == 58u &&
          effect.extended->kind == command_session::NativeExtendedEffectKind::persistentZone) {
        appendFireZoneEntities(c, b, i, effect, fireExtraCursor, result);
      } else if ((effect.spell == 33u || effect.spell == 35u) &&
                 effect.extended->kind == command_session::NativeExtendedEffectKind::persistentZone) {
        appendMultiCellHazardEntities(c, b, i, effect, hazardExtraCursor, result);
      } else if (effect.spell == 75u &&
                 effect.extended->kind == command_session::NativeExtendedEffectKind::persistentZone) {
        appendTornadoFunnelEntities(c, b, i, effect, tornadoCursor, result);
      } else {
        appendExtendedWizardEffectEntity(c, b, i, effect, result);
      }
      continue;
    }
    appendClassicWizardEffectEntity(c, b, i, effect, result);
  }
}

std::uint32_t resolveProjectileSequence(
    const command_session::NativeCreatureProjectile &pr,
    const NativeSceneSourceBindings::CreatureProjectileVisual &vis, model::Extent dimensions,
    unsigned sourceView) {
  std::uint32_t seq = vis.sequence;
  if (!vis.directional16)
    return seq;

  float vx = 0.0f;
  float vy = 0.0f;
  if (pr.placement.type == 4u || pr.placement.type == 5u) {
    std::memcpy(&vx, &pr.placement.parameters[16], sizeof(vx));
    std::memcpy(&vy, &pr.placement.parameters[17], sizeof(vy));
  } else {
    vx = float(wrappedDelta(signedWord(pr.placement.parameters[3]),
                            signedWord(pr.placement.parameters[0]), dimensions.x * 32));
    vy = float(wrappedDelta(signedWord(pr.placement.parameters[4]),
                            signedWord(pr.placement.parameters[1]), dimensions.y * 32));
  }
  const std::uint32_t worldDir = reconstruction::effectViewDirection16(vx, vy);
  const std::uint32_t viewDir = (worldDir - 4u * (sourceView & 3u)) & 15u;
  const std::uint32_t pitchBand =
      (vis.pitch5 && (pr.placement.type == 4u || pr.placement.type == 5u))
          ? std::min<std::uint32_t>(pr.placement.parameters[11], 4u)
          : (vis.pitch5 ? 2u : 0u);
  const std::uint32_t offsetSeq = pitchBand * 16u + viewDir;
  if (!vis.animation || std::size_t(seq + offsetSeq) + 1u < vis.animation->starts.size())
    seq += offsetSeq;
  else if (!vis.animation || std::size_t(seq + viewDir) + 1u < vis.animation->starts.size())
    seq += viewDir;
  return seq;
}

void appendCreatureProjectileEntities(const command_session::Continuation &c,
                                      const NativeSceneSourceBindings &b, unsigned sourceView,
                                      SceneSourceSnapshot &result) {
  if (c.native.projectiles.empty() || b.creatureProjectileVisuals.empty())
    return;
  const auto dimensions = c.world.dimensions;
  const std::size_t projLimit =
      std::min<std::size_t>(c.native.projectiles.size(), effect_slots::kProjectileCap);

  for (unsigned pi = 0; pi < projLimit; ++pi) {
    if (atEntityBudget(b, result))
      break;
    const auto &pr = c.native.projectiles[pi];
    if (!pr.active || !pr.placement.active || !pr.generation)
      continue;
    const auto visIt = b.creatureProjectileVisuals.find(pr.spell);
    if (visIt == b.creatureProjectileVisuals.end())
      continue;
    const auto &vis = visIt->second;
    const game::Point cell{int(pr.placement.position[0]), int(pr.placement.position[1]),
                           int(pr.placement.position[2])};
    if (cell.x < 0 || cell.x >= dimensions.x || cell.y < 0 || cell.y >= dimensions.y ||
        cell.z < 0 || cell.z >= dimensions.z)
      continue;

    SceneEntitySource entity;
    entity.identity = {game::Family::missileEffect, effect_slots::kProjectileBase + pi,
                       pr.generation};
    entity.type = vis.effectType;
    entity.owner = -1;
    entity.requiresLightAdmission = false;
    entity.cell = cell;
    entity.fine = {signedWord(pr.placement.units[0]), signedWord(pr.placement.units[1]),
                   signedWord(pr.placement.units[2])};
    interpolateEntityFine(entity.fine, entity.identity, b, dimensions, /*clampZ=*/false);

    const std::uint32_t seq = resolveProjectileSequence(pr, vis, dimensions, sourceView);
    SceneLayerSource visual;
    visual.channel = 3;
    visual.kind = 0;
    visual.priority = 6;
    visual.lit = vis.lit;
    visual.animation.resource = vis.resource;
    visual.animation.sequence = seq;
    if (vis.animation && std::size_t(seq) + 1u < vis.animation->starts.size()) {
      const auto first = vis.animation->starts[seq];
      const auto end = vis.animation->starts[seq + 1u];
      if (end > first && end <= vis.animation->records.size()) {
        std::vector<assets::AnimationRecord> seqRecs(vis.animation->records.begin() + first,
                                                     vis.animation->records.begin() + end);
        reconstruction::NoCdAnimationController ctrl(std::move(seqRecs));
        ctrl.start(false);
        const unsigned steps = 1u + (pr.remaining <= 48u ? (48u - pr.remaining) : 0u);
        for (unsigned st = 0u; st < steps; ++st) {
          ctrl.tick();
          if (!ctrl.state().forward.active) {
            ctrl.start(false);
            ctrl.tick();
          }
        }
        if (ctrl.state().forward.displayedRecord.has_value()) {
          const auto recIdx = *ctrl.state().forward.displayedRecord;
          const auto &disp = vis.animation->records[first + recIdx];
          if (first + recIdx < end && disp.opcode == 0u && disp.argument >= 0) {
            visual.animation.fixedFrame = static_cast<std::uint32_t>(disp.argument);
            visual.animation.fixedFrameOffset = reconstruction::spriteOffset(disp, 1u, 0u);
          } else {
            visual.animation.continuation = ctrl.state();
          }
        }
      }
    }
    entity.layers.push_back(std::move(visual));
    result.entities.push_back(std::move(entity));
  }
}

void appendWizardDeathEntities(const command_session::Continuation &c,
                               const NativeSceneSourceBindings &b, SceneSourceSnapshot &result) {
  if (b.wizardDeathVisuals.empty())
    return;
  const auto dimensions = c.world.dimensions;
  std::set<std::uint32_t> usedDeathSlots;
  std::uint32_t fallbackCursor = 0u;

  for (const auto &dv : b.wizardDeathVisuals) {
    if (atEntityBudget(b, result))
      break;
    if (dv.resource.name.empty() || !dv.generation || !dv.continuation.has_value())
      continue;
    std::uint32_t localSlot = dv.slotId;
    if (localSlot >= effect_slots::kWizardDeathCap || !usedDeathSlots.insert(localSlot).second) {
      while (fallbackCursor < effect_slots::kWizardDeathCap &&
             !usedDeathSlots.insert(fallbackCursor).second) {
        ++fallbackCursor;
      }
      if (fallbackCursor >= effect_slots::kWizardDeathCap)
        break;
      localSlot = fallbackCursor++;
    }
    const int fx = std::clamp(dv.fine.x, 0, std::max(0, dimensions.x * 32 - 1));
    const int fy = std::clamp(dv.fine.y, 0, std::max(0, dimensions.y * 32 - 1));
    const int fz = std::clamp(dv.fine.z, 0, std::max(0, dimensions.z * 16 - 1));
    const game::Point cell{std::clamp(fx / 32, 0, std::max(0, dimensions.x - 1)),
                           std::clamp(fy / 32, 0, std::max(0, dimensions.y - 1)),
                           std::clamp(fz / 16, 0, std::max(0, dimensions.z - 1))};
    SceneEntitySource entity;
    entity.identity = {game::Family::missileEffect, effect_slots::kWizardDeathBase + localSlot,
                       dv.generation};
    entity.type = dv.effectType;
    entity.owner = -1;
    entity.requiresLightAdmission = false;
    entity.projectEffectFromCell = false;
    entity.cell = cell;
    entity.fine = {fx, fy, fz};
    interpolateEntityFine(entity.fine, entity.identity, b, dimensions, /*clampZ=*/false);

    entity.effectDraw = SceneEffectDrawState{2u, true};
    SceneLayerSource visual;
    visual.channel = 3;
    visual.kind = 2; // PE32 PRT_TRANSPARENT (0x57e8e0 4-pass alpha-banded sprite)
    visual.priority = 7;
    visual.lit = true; // [FXA_22] WIZARD_DIE LightSourceAffected = TRUE
    visual.animation.resource = dv.resource;
    visual.animation.sequence = dv.sequence;
    visual.animation.continuation = dv.continuation;
    entity.layers.push_back(std::move(visual));
    result.entities.push_back(std::move(entity));
  }
}

void appendTransientEffectEntities(const command_session::Continuation &c,
                                   const NativeSceneSourceBindings &b,
                                   SceneSourceSnapshot &result) {
  if (b.transientEffectVisuals.empty())
    return;
  const auto dimensions = c.world.dimensions;
  const int maxFx = std::max(0, dimensions.x * 32 - 1);
  const int maxFy = std::max(0, dimensions.y * 32 - 1);
  const int maxFz = std::max(0, dimensions.z * 16 - 1);
  std::set<std::uint32_t> usedTransientSlots;
  std::uint32_t fallbackCursor = 0u;

  for (const auto &tv : b.transientEffectVisuals) {
    if (atEntityBudget(b, result))
      break;
    if (tv.resource.name.empty() || !tv.generation ||
        (!tv.fixedFrame.has_value() && !tv.continuation.has_value()))
      continue;
    std::uint32_t localSlot = tv.slotId;
    if (localSlot >= effect_slots::kTransientCap || !usedTransientSlots.insert(localSlot).second) {
      while (fallbackCursor < effect_slots::kTransientCap &&
             !usedTransientSlots.insert(fallbackCursor).second) {
        ++fallbackCursor;
      }
      if (fallbackCursor >= effect_slots::kTransientCap)
        break;
      localSlot = fallbackCursor++;
    }
    const int fx = std::clamp(tv.fine.x, 0, maxFx);
    const int fy = std::clamp(tv.fine.y, 0, maxFy);
    const int fz = std::clamp(tv.fine.z, 0, maxFz);
    const game::Point cell{std::clamp(fx / 32, 0, std::max(0, dimensions.x - 1)),
                           std::clamp(fy / 32, 0, std::max(0, dimensions.y - 1)),
                           std::clamp(fz / 16, 0, std::max(0, dimensions.z - 1))};
    SceneEntitySource entity;
    entity.identity = {game::Family::missileEffect, effect_slots::kTransientBase + localSlot,
                       tv.generation};
    entity.type = tv.effectType;
    entity.owner = -1;
    entity.requiresLightAdmission = false;
    entity.projectEffectFromCell = false;
    entity.cell = cell;
    entity.fine = {fx, fy, fz};
    entity.effectDraw = SceneEffectDrawState{tv.printer, tv.lit};

    SceneLayerSource visual;
    visual.channel = 3;
    visual.kind = int(tv.printer);
    visual.priority = 7;
    visual.lit = tv.lit;
    visual.animation.resource = tv.resource;
    visual.animation.sequence = tv.sequence;
    if (tv.fixedFrame.has_value()) {
      visual.animation.fixedFrame = tv.fixedFrame;
      visual.animation.fixedFrameOffset = tv.fixedFrameOffset;
    } else {
      visual.animation.continuation = tv.continuation;
    }
    entity.layers.push_back(std::move(visual));
    result.entities.push_back(std::move(entity));
  }
}

void appendWorldObjectEntities(const command_session::Continuation &c,
                               const NativeSceneSourceBindings &b, SceneSourceSnapshot &result) {
  if (c.native.worldObjects.empty() || b.worldObjectVisuals.empty())
    return;
  const auto dimensions = c.world.dimensions;
  const bool hasVisMask =
      b.visibilityMask.size() == std::size_t(dimensions.x) * std::size_t(dimensions.y);
  const int maxFx = std::max(0, dimensions.x * 32 - 1);
  const int maxFy = std::max(0, dimensions.y * 32 - 1);
  const int maxFz = std::max(0, dimensions.z * 16 - 1);

  for (const auto &obj : c.native.worldObjects) {
    if (atEntityBudget(b, result))
      break;
    if (!obj.active)
      continue;
    // Generic destructible barriers with objectType == 0 do not map to OBJECT_0 (Meat).
    if (obj.category == command_session::NativeWorldObjectKind::destructible &&
        obj.objectType == 0u)
      continue;
    if (obj.position.x < 0 || obj.position.x >= dimensions.x || obj.position.y < 0 ||
        obj.position.y >= dimensions.y || obj.position.z < 0 || obj.position.z >= dimensions.z)
      continue;
    if (hasVisMask && b.visibilityMask[std::size_t(obj.position.y) * std::size_t(dimensions.x) +
                                       std::size_t(obj.position.x)] == 0u)
      continue;
    const auto visIt = b.worldObjectVisuals.find(obj.objectType);
    if (visIt == b.worldObjectVisuals.end())
      continue;
    const auto &vis = visIt->second;
    if (vis.resource.name.empty() || !hasEffectAniFrames(vis))
      continue;

    SceneEntitySource entity;
    entity.identity = {game::Family::mapLinked, 1024u + obj.id, 1u};
    entity.type = obj.objectType;
    entity.owner = obj.owner;
    entity.requiresLightAdmission = false;
    entity.projectEffectFromCell = false;
    entity.cell = {obj.position.x, obj.position.y, obj.position.z};
    entity.fine = {std::clamp(obj.position.x * 32 + 16, 0, maxFx),
                   std::clamp(obj.position.y * 32 + 16, 0, maxFy),
                   std::clamp(obj.position.z * 16 + vis.liftZ, 0, maxFz)};
    entity.effectDraw = SceneEffectDrawState{vis.printer, vis.lit};

    SceneLayerSource visual;
    visual.channel = 3;
    visual.kind = int(vis.printer);
    visual.priority = 5;
    visual.lit = vis.lit;
    visual.animation.resource = vis.resource;
    visual.animation.sequence = vis.sequence;
    applyEffectAniFrame(visual, vis, c.native.tick + b.savedWorldCounter + obj.id * 3u);
    entity.layers.push_back(std::move(visual));
    result.entities.push_back(std::move(entity));
  }
}

void appendActionObjectEntities(const command_session::Continuation &c,
                                const NativeSceneSourceBindings &b, SceneSourceSnapshot &result) {
  const auto &objects = c.actions.objects;
  if (objects.objects.empty() ||
      (b.objectGenerations.empty() &&
       !(c.native.worldObjects.empty() && b.extendedSpellVisuals.empty() &&
         b.worldObjectVisuals.empty())))
    return;

  const auto dimensions = c.world.dimensions;
  if (objects.objects.size() > 65536 || b.objectGenerations.size() != objects.objects.size() ||
      objects.heads.size() != c.native.cells.size())
    throw std::invalid_argument("Native action-object generation provider is unclassified");

  std::set<unsigned> emitted;
  for (std::size_t at = 0; at < objects.heads.size(); ++at) {
    std::set<unsigned> chain;
    auto id = objects.heads[at];
    while (id != 0xffff) {
      if (id >= objects.objects.size() || !chain.insert(id).second)
        throw std::invalid_argument("Native action-object chain bounds/cycle");
      const auto &object = objects.objects[id];
      if (emitted.insert(id).second) {
        const SceneTypeProfile *profile = nullptr;
        for (const auto &p : b.objectProfiles)
          if (p.family == game::Family::mapLinked && p.type == object.kind && !p.owner) {
            if (profile)
              throw std::invalid_argument("Duplicate native object scene profile");
            profile = &p;
          }
        if (!profile || !b.objectGenerations[id])
          throw std::invalid_argument("Native action-object resource/generation provider");
        SceneEntitySource entity;
        entity.identity = {game::Family::mapLinked, id, b.objectGenerations[id]};
        entity.type = object.kind;
        entity.owner = -1;
        entity.cell = {int(at % unsigned(dimensions.x)),
                       int(at / unsigned(dimensions.x) % unsigned(dimensions.y)),
                       int(at / unsigned(dimensions.x * dimensions.y))};
        entity.fine = {entity.cell.x * 32, entity.cell.y * 32, entity.cell.z * 16};
        entity.width = profile->width;
        entity.layers = profile->layers;
        result.entities.push_back(std::move(entity));
      }
      id = object.next;
    }
  }
}

} // namespace

NativeSceneSourceBindings
nativeSceneBindings(const command_session::NativeCreatureProfile &profile,
                    std::vector<assets::ResourceId> resources,
                    std::array<std::uint32_t, 2> stamp) {
  if (resources.size() != profile.animation.size() || resources.empty() || resources.size() > 1024)
    throw std::invalid_argument("Native scene animation registry/profile mismatch");
  NativeSceneSourceBindings result;
  result.profileStamp = stamp;
  result.animations = std::move(resources);
  for (unsigned i = 0; i < 28; ++i) {
    result.bodyAssets[i] = profile.types[i].bodyAsset;
    result.fallbackBases[i] = 288;
    result.flyingHeights[i] = profile.types[i].regionalFlightClearance;
    result.naturalFlyers[i] = profile.types[i].canFly;
    result.overlayPoints[i] = reconstruction::AttachmentPoint::first;
  }
  result.terrainHeights.resize(profile.terrain.size(), 0);
  result.terrainFlammability.resize(profile.terrain.size(), 0);
  result.terrainFireTier.resize(profile.terrain.size(), 0);
  for (std::size_t k = 0; k < profile.terrain.size(); ++k) {
    const int h = profile.terrain[k].classification_94;
    if (h > 0)
      result.terrainHeights[k] = std::int16_t(std::clamp(h, 0, 16));
    std::uint32_t flam = 0u;
    std::memcpy(&flam, profile.terrain[k].unknown_98.data() + 8, sizeof(flam));
    result.terrainFlammability[k] = std::uint16_t(std::min<std::uint32_t>(flam, 0xffffu));
    unsigned maxBits = 0u;
    const auto &td = profile.terrain[k];
    for (unsigned s = 0u; s < 4u; ++s) {
      unsigned bits = 0u;
      for (unsigned bi = 0u; bi < 8u && s * 8u + bi < td.unknown_00.size(); ++bi) {
        std::uint8_t v = std::to_integer<std::uint8_t>(td.unknown_00[s * 8u + bi]);
        while (v != 0u) {
          v &= std::uint8_t(v - 1u);
          ++bits;
        }
      }
      maxBits = std::max(maxBits, bits);
    }
    result.terrainFireTier[k] = static_cast<std::uint8_t>(
        (maxBits < 5u) ? 3u : (maxBits < 20u) ? 2u : (maxBits < 48u) ? 1u : 0u);
  }
  return result;
}

SceneSourceSnapshot
nativeSceneSnapshot(const command_session::Continuation &c, const NativeSceneSourceBindings &b,
                    std::uint64_t epoch, std::uint64_t revision, unsigned sourceView,
                    const std::shared_ptr<const assets::MapAsset> *sharedTerrain) {
  const auto count = c.world.creatures.size();
  const auto dimensions = c.world.dimensions;
  if (!epoch || !revision || !c.native.present || b.profileStamp != c.native.profileStamp ||
      count > 65536 || c.generations.size() != count || c.native.animation.size() != count ||
      c.execution.size() != count || c.actions.motion.size() != count ||
      (b.crocodileViewZero && sourceView != 0) || sourceView > 3 || dimensions.x < 1 ||
      dimensions.x > 128 || dimensions.y < 1 || dimensions.y > 128 || dimensions.z < 1 ||
      dimensions.z > 32 ||
      c.native.cells.size() != std::size_t(dimensions.x) * dimensions.y * dimensions.z)
    throw std::invalid_argument("Native scene continuation shape/profile ownership");

  SceneSourceSnapshot result;
  result.epoch = epoch;
  result.revision = revision;
  result.tick = c.native.tick;
  result.sourceView = sourceView;
  result.dimensions = {dimensions.x, dimensions.y, dimensions.z};
  result.relations = b.relations;
  result.effectViews = b.effectViews;
  result.effectViews.width = unsigned(dimensions.x);
  result.effectViews.height = unsigned(dimensions.y);
  result.specialCatalog = b.specialCatalog;
  result.colorLutConfig = b.colorLutConfig;

  populateSnapshotTerrain(c, b, sharedTerrain, result);
  appendCreatureEntities(c, b, result);
  appendWorldObjectEntities(c, b, result);
  appendCreatureProjectileEntities(c, b, sourceView, result);
  appendWizardDeathEntities(c, b, result);
  appendWizardEffectEntities(c, b, result);
  appendTransientEffectEntities(c, b, result);
  appendActionObjectEntities(c, b, result);

  return result;
}

} // namespace mnm::scene
