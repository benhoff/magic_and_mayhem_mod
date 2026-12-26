#include "session_internal.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace mnm::scene {

bool ScenePickSnapshot::MaskFrame::hit(std::int32_t anchorX, std::int32_t anchorY,
                                       std::int32_t pointX, std::int32_t pointY) const noexcept {
  if (!width || !height || opaque.size() != std::size_t(width) * height)
    return false;
  const auto left = std::uint32_t(anchorX) - std::uint32_t(originX);
  const auto top = std::uint32_t(anchorY) - std::uint32_t(originY);
  std::int32_t sLeft = 0, sRight = 0, sTop = 0, sBottom = 0;
  const auto right = left + width, bottom = top + height;
  std::memcpy(&sLeft, &left, 4);
  std::memcpy(&sRight, &right, 4);
  std::memcpy(&sTop, &top, 4);
  std::memcpy(&sBottom, &bottom, 4);
  if (pointX < sLeft || pointX >= sRight || pointY < sTop || pointY >= sBottom)
    return false;
  const auto lx = std::uint32_t(pointX) - left;
  const auto ly = std::uint32_t(pointY) - top;
  return opaque[std::size_t(ly) * width + lx] != 0;
}

bool ScenePickSnapshot::MaskFrame::overlapsRect(std::int32_t anchorX, std::int32_t anchorY,
                                                std::int32_t rectLeft, std::int32_t rectTop,
                                                std::int32_t rectRight, std::int32_t rectBottom) const noexcept {
  if (!width || !height)
    return false;
  const std::int64_t x0 = std::int64_t(anchorX) - originX;
  const std::int64_t y0 = std::int64_t(anchorY) - originY;
  const std::int64_t x1 = x0 + width;
  const std::int64_t y1 = y0 + height;
  return x0 < rectRight && x1 >= rectLeft && y0 < rectBottom && y1 >= rectTop;
}

ScenePickResult ScenePickSnapshot::pick(int x, int y,
                                        std::optional<reconstruction::TerrainViewport> boxRect,
                                        int proxRadius) const {
  ScenePickResult result;
  result.groundDepth = depthFloor;
  result.actorDepth = depthFloor;
  result.artifactDepth = depthFloor;
  bool proxActive = true;
  std::int64_t proxDx = proxRadius;
  std::int64_t proxDy = proxRadius;
  const auto distSq = [](std::int64_t dx, std::int64_t dy) -> std::uint64_t {
    const auto ax = std::uint64_t(dx < 0 ? -dx : dx);
    const auto ay = std::uint64_t(dy < 0 ? -dy : dy);
    return ax * ax + ay * ay;
  };
  std::array<bool, 256> boxSeen{};
  for (const auto &e : entries) {
    if (e.bankIndex >= maskBanks.size() || !maskBanks[e.bankIndex])
      continue;
    const auto &frames = maskBanks[e.bankIndex]->frames;
    if (e.kind == EntryKind::terrain) {
      const std::int64_t mdx = std::int64_t(x) - e.x, mdy = std::int64_t(y) - e.y;
      if (mdx < -128 || mdx > 128 || mdy < -128 || mdy > 128)
        continue;
      bool hit = e.frame0 < frames.size() && frames[e.frame0].hit(e.x, e.y, x, y);
      if (!hit && e.frame1 != ~0u && e.frame1 < frames.size())
        hit = frames[e.frame1].hit(e.x, e.y, x, y);
      if (!hit && e.frame2 != ~0u && e.frame2 < frames.size())
        hit = frames[e.frame2].hit(e.x, e.y, x, y);
      if (hit) {
        result.ground = reconstruction::PickedGround{e.a, e.b, e.c};
        if (e.depth > result.groundDepth)
          result.groundDepth = e.depth;
      }
    } else if (e.kind == EntryKind::artifact) {
      if (e.frame0 >= frames.size())
        continue;
      const auto &frame = frames[e.frame0];
      bool hit = false;
      if (e.flag) {
        const std::int64_t cx = std::int64_t(e.x) + std::int64_t(frame.width >> 1) - frame.originX;
        const std::int64_t cy = std::int64_t(e.y) + std::int64_t(frame.height >> 2) - frame.originY;
        hit = distSq(std::int64_t(x) - cx, std::int64_t(y) - cy) < 900ull;
      } else {
        hit = frame.hit(e.x, e.y, x, y);
      }
      if (hit) {
        result.artifactSlot = e.a;
        if (e.depth > result.groundDepth)
          result.artifactDepth = e.depth;
      }
    } else if (e.kind == EntryKind::creature) {
      if (!e.flag || e.frame0 >= frames.size())
        continue;
      const auto &frame = frames[e.frame0];
      if (boxRect) {
        if (frame.overlapsRect(e.x, e.y, boxRect->left, boxRect->top,
                               boxRect->right, boxRect->bottom)) {
          if (e.a < boxSeen.size() && !boxSeen[e.a]) {
            boxSeen[e.a] = true;
            result.boxSelectedActorSlots.push_back(e.a);
          } else if (e.a >= boxSeen.size()) {
            result.boxSelectedActorSlots.push_back(e.a);
          }
          continue;
        }
      }
      bool picked = false;
      if (frame.hit(e.x, e.y, x, y)) {
        picked = true;
        proxActive = false;
      } else if (proxActive) {
        const std::int64_t cx = std::int64_t(e.x) + std::int64_t(frame.width >> 1) - frame.originX;
        const std::int64_t cy = std::int64_t(e.y) + std::int64_t(frame.height >> 2) - frame.originY;
        const std::int64_t dx = std::abs(std::int64_t(x) - cx);
        const std::int64_t dy = std::abs(std::int64_t(y) - cy);
        if (distSq(dx, dy) < distSq(proxDx, proxDy)) {
          proxDx = dx;
          proxDy = dy;
          picked = true;
        }
      }
      if (picked && !boxRect) {
        result.actor = SceneIdentity{game::Family::creature, e.a, e.b};
        result.actorDepth = e.depth;
      }
    }
  }
  result.hoverKind = reconstruction::classifyWorldHit({
      result.actorDepth, result.artifactDepth, result.groundDepth,
      result.actor.has_value(), result.artifactSlot.has_value(), result.ground.has_value()});
  return result;
}

ScenePickResult SceneSession::pickScene(
    const SceneFramePlan &plan, int x, int y,
    std::optional<reconstruction::TerrainViewport> boxRect,
    int proxRadius) const {
  validatePlan(plan);
  if (!plan.pickSnapshot)
    throw std::invalid_argument("Scene frame plan lacks picking snapshot");
  return plan.pickSnapshot->pick(x, y, boxRect, proxRadius);
}

reconstruction::GroundPickingResult SceneSession::pickGround(
    const SceneFramePlan &plan, int x, int y) const {
  validatePlan(plan);
  const auto &input = *source_;
  const auto &map = input.committedTerrain ? *input.committedTerrain :
      input.terrain ? *input.terrain : map_->map();
  const auto &catalog = input.terrainCatalog ? *input.terrainCatalog : map_->catalog();
  const auto &sprite = std::get<assets::Sprite>(resources_.resident(manifest_.terrain).image);
  std::vector<reconstruction::GroundTile> cells;
  cells.reserve(map.cells.size());
  for (const auto &cell : map.cells)
    cells.push_back({cell.definition, cell.flags8, cell.flags10});
  std::vector<reconstruction::TerrainDefinition> definitions;
  definitions.reserve(catalog.records.size());
  for (const auto &record : catalog.records)
    definitions.push_back(reconstruction::decodeTerrainDefinition(record));
  std::vector<reconstruction::PickingMask> masks;
  masks.reserve(sprite.frames.size());
  for (const auto &frame : sprite.frames)
    masks.emplace_back(frame.width, frame.height, frame.originX, frame.originY, frame.opaqueMask);
  const auto *pubLight = input.effectivePublishedLight();
  const auto forceVisible = pubLight
      ? pubLight->forceVisible : manifest_.admission.forceVisible;
  return reconstruction::pickWorldGround(map.width, map.height, map.layers, plan.camera_,
      input.traversalViewport.value_or(manifest_.viewport),
      input.terrainPlayer.value_or(manifest_.admission.player), forceVisible,
      cells, definitions, masks, x, y);
}

std::optional<SceneIdentity>
SceneSession::pickActor(const SceneFramePlan &plan, int x, int y) const {
  validatePlan(plan);
  if (plan.serial != state_.completedSerial)
    throw std::invalid_argument("Actor picking requires a rendered frame");
  const auto &viewport = manifest_.viewport;
  if (x < viewport.left || x >= viewport.right || y < viewport.top ||
      y >= viewport.bottom)
    return {};
  if (displayedPickDrawsFromPlan_) {
    bool hasCreature = false;
    for (const auto &entry : plan.queue) {
      if (entry.actor && entry.actor->family == game::Family::creature) {
        hasCreature = true;
        break;
      }
    }
    if (!hasCreature)
      return {};
    for (auto it = plan.queue.rbegin(); it != plan.queue.rend(); ++it) {
      const auto &draw = it->draw;
      if (!(it->rasterize && draw.visible && draw.composite.mode == render::CompositeMode::copy &&
            !draw.rowEffect && !draw.wholeOpaqueRunClipping &&
            !draw.additive && !draw.colourRectangle))
        continue;
      if (draw.viewport &&
          (x < draw.viewport->left || x >= draw.viewport->right ||
           y < draw.viewport->top || y >= draw.viewport->bottom))
        continue;
      const auto &img = resources_.resident(draw.resource).image;
      const auto *sprite = std::get_if<assets::Sprite>(&img);
      if (!sprite)
        continue;
      const auto &mask = sprite->frames.at(draw.frame);
      const auto column = std::int64_t(x) - draw.anchorX + mask.originX;
      const auto row = std::int64_t(y) - draw.anchorY + mask.originY;
      if (column >= 0 && column < mask.width && row >= 0 && row < mask.height &&
          mask.opaqueMask.at(std::size_t(row) * mask.width + column)) {
        if (it->actor && it->actor->family == game::Family::creature)
          return it->actor;
        return {};
      }
    }
    return {};
  }
  for (auto it = displayedPickDraws_.rbegin();
       it != displayedPickDraws_.rend(); ++it) {
    if (it->clip &&
        (x < it->clip->left || x >= it->clip->right || y < it->clip->top ||
         y >= it->clip->bottom))
      continue;
    const auto &sprite = std::get<assets::Sprite>(
        resources_.resident(it->resource).image);
    const auto &mask = sprite.frames.at(it->frame);
    const auto column = std::int64_t(x) - it->x + mask.originX;
    const auto row = std::int64_t(y) - it->y + mask.originY;
    if (column >= 0 && column < mask.width && row >= 0 && row < mask.height &&
        mask.opaqueMask.at(std::size_t(row) * mask.width + column)) {
      if (it->actor && it->actor->family == game::Family::creature)
        return it->actor;
      return {};
    }
  }
  return {};
}

void SceneSession::adoptGpuCanvas(const render::GpuFrame &frame) {
  checkThread();
  renderer_->adoptGpuCanvas(frame);
}

void SceneSession::renderDraws(const SceneFramePlan &plan,
                               std::vector<render::SceneDraw> &&draws,
                               std::vector<PickDraw> pickDraws,
                               render::SceneBatchBudget budget,
                               render::SceneStart start,
                               std::vector<render::SceneDraw> &reclaimTarget,
                               render::GpuFrame *presentOut) {
  auto camera = state_.camera;
  // Most frames only finish/decrement scheduling state. Copy controllers and
  // generation-bound view pools only when a queued turn has actual consumers.
  struct Turn {
    SceneAnimationBindings animation;
    SceneMinimapView minimap;
    std::vector<SceneCreatureView> creatures;
    std::vector<SceneEffectView> effects;
    Turn(SceneAnimationBindings &bindings, const State &state)
        : animation(bindings.stage()), minimap(state.minimap),
          creatures(state.creatures), effects(state.effects) {}
  };
  std::optional<Turn> turn;
  const bool complete = state_.completedSerial != plan.serial;
  if (complete) {
    reconstruction::beginTerrainCameraFrame(camera);
    if (camera.clockwise || camera.counterclockwise) {
      turn.emplace(animations_, state_);
      auto inputs = source_->effectViews;
      inputs.width = map_->map().width;
      inputs.height = map_->map().height;
      finishSceneCameraFrame(camera, turn->animation, turn->creatures,
                             turn->effects, turn->minimap, inputs,
                             source_->specialCatalog);
    } else {
      reconstruction::finishTerrainCameraFrame(camera, {}, {});
    }
  }
  bool completed = false;
  renderer_->batch([&] {
    renderer_->beginFrame(std::move(draws), start);
    renderer_->preuploadPending([&](const render::ResourceUploadRequest &req) {
      return render::prepareResourceUpload(resources_.resident(req.id), req);
    });
    for (std::size_t i = 0; i < 100000; ++i) {
      if (renderer_->drawNext(budget)) {
        renderer_->reclaimPendingBuffer(reclaimTarget);
        if (presentOut)
          *presentOut = renderer_->presentGpu();
        completed = true;
        return;
      }
      if (auto need = renderer_->uploadNeed())
        renderer_->supplyUpload(
            *need, render::prepareResourceUpload(
                       resources_.resident(need->request.id), need->request));
    }
  });
  if (completed) {
    if (complete) {
      if (turn) {
        animations_.publish(std::move(turn->animation));
        state_.minimap = turn->minimap;
        state_.creatures = std::move(turn->creatures);
        state_.effects = std::move(turn->effects);
      }
      state_.camera = camera;
      state_.appliedView = camera.camera.view;
      state_.completedSerial = plan.serial;
    }
    displayedPickDraws_ = std::move(pickDraws);
    displayedPickDrawsFromPlan_ = false;
    return;
  }
  throw std::length_error("Scene frame exceeded bounded submission iterations");
}

void SceneSession::renderDrawsBorrowed(const SceneFramePlan &plan,
                                       const std::vector<const render::SceneDraw *> &draws,
                                       bool capturePickDraws,
                                       render::SceneBatchBudget budget,
                                       render::SceneStart start,
                                       render::GpuFrame *presentOut) {
  auto camera = state_.camera;
  struct Turn {
    SceneAnimationBindings animation;
    SceneMinimapView minimap;
    std::vector<SceneCreatureView> creatures;
    std::vector<SceneEffectView> effects;
    Turn(SceneAnimationBindings &bindings, const State &state)
        : animation(bindings.stage()), minimap(state.minimap),
          creatures(state.creatures), effects(state.effects) {}
  };
  std::optional<Turn> turn;
  const bool complete = state_.completedSerial != plan.serial;
  if (complete) {
    reconstruction::beginTerrainCameraFrame(camera);
    if (camera.clockwise || camera.counterclockwise) {
      turn.emplace(animations_, state_);
      auto inputs = source_->effectViews;
      inputs.width = map_->map().width;
      inputs.height = map_->map().height;
      finishSceneCameraFrame(camera, turn->animation, turn->creatures,
                             turn->effects, turn->minimap, inputs,
                             source_->specialCatalog);
    } else {
      reconstruction::finishTerrainCameraFrame(camera, {}, {});
    }
  }
  renderer_->drawSynchronous(
      draws, start, budget,
      [&](const render::ResourceUploadRequest &req) {
        return render::prepareResourceUpload(resources_.resident(req.id), req);
      },
      presentOut);
  if (complete) {
    if (turn) {
      animations_.publish(std::move(turn->animation));
      state_.minimap = turn->minimap;
      state_.creatures = std::move(turn->creatures);
      state_.effects = std::move(turn->effects);
    }
    state_.camera = camera;
    state_.appliedView = camera.camera.view;
    state_.completedSerial = plan.serial;
  }
  displayedPickDraws_.clear();
  displayedPickDrawsFromPlan_ = capturePickDraws;
}

void SceneSession::render(const SceneFramePlan &plan,
                          render::SceneBatchBudget budget,
                          bool capturePickDraws,
                          render::SceneStart start) {
  validatePlan(plan);
  if (plan.flatDrawsOnly_ && capturePickDraws)
    throw std::invalid_argument("Flat draw scene plan cannot capture pick draws");
  if (!budget.draws || budget.draws > limits_.draws ||
      budget.uploadBytes < 8192 || budget.time.count() <= 0)
    throw std::invalid_argument("Scene frame batch budget");
  auto &drawPtrs = renderDrawPtrsScratch_;
  drawPtrs.clear();
  if (plan.flatDrawsOnly_) {
    drawPtrs.reserve(plan.draws.size() + plan.postDraws.size());
    for (const auto &d : plan.draws)
      drawPtrs.push_back(&d);
  } else {
    drawPtrs.reserve(plan.queue.size() + plan.postDraws.size());
    for (const auto &p : plan.queue)
      p.forEachRaster([&](const auto &draw) { drawPtrs.push_back(&draw); });
  }
  for (const auto &post : plan.postDraws)
    drawPtrs.push_back(&post);
  renderDrawsBorrowed(plan, drawPtrs, capturePickDraws, budget, start);
}

void SceneSession::render(SceneFramePlan &&plan,
                          render::SceneBatchBudget budget,
                          bool capturePickDraws,
                          render::SceneStart start) {
  validatePlan(plan);
  if (plan.flatDrawsOnly_ && capturePickDraws)
    throw std::invalid_argument("Flat draw scene plan cannot capture pick draws");
  if (!budget.draws || budget.draws > limits_.draws ||
      budget.uploadBytes < 8192 || budget.time.count() <= 0)
    throw std::invalid_argument("Scene frame batch budget");
  if (plan.flatDrawsOnly_) {
    if (!plan.postDraws.empty()) {
      plan.draws.reserve(plan.draws.size() + plan.postDraws.size());
      for (auto &post : plan.postDraws)
        plan.draws.push_back(std::move(post));
      plan.postDraws.clear();
    }
    renderDraws(plan, std::move(plan.draws), {}, budget, start,
                reclaimedPlanDraws_);
  } else {
    std::vector<PickDraw> pickDraws;
    if (capturePickDraws &&
        std::any_of(plan.queue.begin(), plan.queue.end(), [](const auto &entry) {
          return entry.actor && entry.actor->family == game::Family::creature;
        })) {
      for (const auto &entry : plan.queue) {
        const auto &draw = entry.draw;
        if (entry.rasterize && draw.visible && draw.composite.mode == render::CompositeMode::copy &&
            !draw.rowEffect && !draw.wholeOpaqueRunClipping &&
            !draw.additive && !draw.colourRectangle &&
            std::holds_alternative<assets::Sprite>(
                resources_.resident(draw.resource).image))
          pickDraws.push_back({draw.resource, draw.frame, draw.anchorX,
                               draw.anchorY, draw.viewport, entry.actor});
      }
    }
    auto &draws = renderDrawsScratch_;
    draws.clear();
    draws.reserve(plan.queue.size() + plan.postDraws.size());
    for (auto &p : plan.queue)
      p.forEachRasterMove([&](render::SceneDraw &&draw) {
        draws.push_back(std::move(draw));
      });
    for (auto &post : plan.postDraws)
      draws.push_back(std::move(post));
    plan.postDraws.clear();
    renderDraws(plan, std::move(draws), std::move(pickDraws), budget, start,
                renderDrawsScratch_);
    plan.queue.clear();
    if (plan.queue.capacity() > reclaimedPlanQueue_.capacity()) {
      reclaimedPlanQueue_.swap(plan.queue);
      reclaimedPlanSlotIsTerrain_.clear();
    }
  }
  plan.owners.clear();
  if (plan.owners.capacity() > reclaimedPlanOwners_.capacity())
    reclaimedPlanOwners_.swap(plan.owners);
}

render::GpuFrame SceneSession::renderAndPresentGpu(
    const SceneFramePlan &plan,
    render::SceneBatchBudget budget,
    bool capturePickDraws,
    render::SceneStart start) {
  validatePlan(plan);
  if (plan.flatDrawsOnly_ && capturePickDraws)
    throw std::invalid_argument("Flat draw scene plan cannot capture pick draws");
  if (!budget.draws || budget.draws > limits_.draws ||
      budget.uploadBytes < 8192 || budget.time.count() <= 0)
    throw std::invalid_argument("Scene frame batch budget");
  render::GpuFrame presented;
  auto &drawPtrs = renderDrawPtrsScratch_;
  drawPtrs.clear();
  if (plan.flatDrawsOnly_) {
    drawPtrs.reserve(plan.draws.size() + plan.postDraws.size());
    for (const auto &d : plan.draws)
      drawPtrs.push_back(&d);
  } else {
    drawPtrs.reserve(plan.queue.size() + plan.postDraws.size());
    for (const auto &p : plan.queue)
      p.forEachRaster([&](const render::SceneDraw &draw) {
        drawPtrs.push_back(&draw);
      });
  }
  for (const auto &post : plan.postDraws)
    drawPtrs.push_back(&post);
  renderDrawsBorrowed(plan, drawPtrs, capturePickDraws, budget, start, &presented);
  return presented;
}

void SceneSession::reclaimPlan(SceneFramePlan &&plan) {
  checkThread();
  if (plan.owner_.lock() != identity_)
    return;
  if (!plan.queue.empty() &&
      (reclaimedPlanQueue_.empty() ||
       plan.queue.capacity() > reclaimedPlanQueue_.capacity())) {
    reclaimedPlanQueue_.swap(plan.queue);
    reclaimedPlanTerrainResource_ = std::move(plan.queueTerrainResource_);
    reclaimedPlanSlotIsTerrain_.swap(plan.queueSlotIsTerrain_);
  }
  if (!plan.draws.empty() &&
      (reclaimedPlanDraws_.empty() ||
       plan.draws.capacity() > reclaimedPlanDraws_.capacity())) {
    reclaimedPlanDraws_.swap(plan.draws);
  }
  if (plan.owners.capacity() > reclaimedPlanOwners_.capacity()) {
    plan.owners.clear();
    reclaimedPlanOwners_.swap(plan.owners);
  }
}

render::Image SceneSession::read() {
  checkThread();
  return renderer_->read();
}

QImage SceneSession::present() {
  checkThread();
  return renderer_->present();
}

render::GpuFrame SceneSession::presentGpu() {
  checkThread();
  return renderer_->presentGpu();
}

} // namespace mnm::scene
