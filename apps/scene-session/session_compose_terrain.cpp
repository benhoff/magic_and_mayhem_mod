#include "session_internal.hpp"
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace mnm::scene {

void SceneSession::ComposeContext::composeTerrainAndArtifacts() {
  const auto &terrain = session.load(session.manifest_.terrain);
  const auto &terrainSprite = std::get<assets::Sprite>(terrain.image);
  if (terrainSprite.storage == assets::SpriteStorage::indexed8)
    ensureRefreshedBlue(session.manifest_.terrain);

  const auto traversalVp = source.traversalViewport.value_or(session.manifest_.viewport);
  const bool fogEnabled = source.creatureCells ? source.creatureCells->fog
                                               : (source.artifactLightThreshold > -129);
  const bool terrainUsesBlue = detail::usesBlueTerrainPalette(session.manifest_);
  const unsigned terrainPlayerVal = source.terrainPlayer.value_or(session.manifest_.admission.player);
  const bool forceVisibleVal = published ? published->forceVisible : session.manifest_.admission.forceVisible;
  const bool canUseTerrainComposeCache =
      source.artifacts.empty() &&
      source.committedTerrain != nullptr &&
      source.committedTerrainRevision != 0u &&
      (source.sharedPublishedLight != nullptr || (!published && !session.manifest_.useLighting));
  TerrainComposeCacheKey composeKey{};
  if (canUseTerrainComposeCache) {
    composeKey.terrainContentRevision = source.committedTerrainRevision;
    composeKey.terrainResourceRevision = terrain.revision;
    composeKey.catalogPtr = &catalog;
    composeKey.catalogSize = catalog.records.size();
    composeKey.ownerMapRevision = owner.revision();
    composeKey.width = map.width;
    composeKey.height = map.height;
    composeKey.layers = map.layers;
    composeKey.camera = camera;
    composeKey.traversalViewport = traversalVp;
    composeKey.viewport = viewport;
    composeKey.terrainPlayer = terrainPlayerVal;
    composeKey.forceVisible = forceVisibleVal;
    composeKey.fogEnabled = fogEnabled;
    composeKey.mixedCellOrder = source.mixedCellOrder;
    composeKey.hasPublishedLight = (source.sharedPublishedLight != nullptr);
    composeKey.publishedLightPtr = source.sharedPublishedLight.get();
    composeKey.lightQuantum = published ? published->quantum : 0;
    composeKey.lightLayerRamp = published ? published->layerRamp : 0;
    composeKey.hasTerrainTint = source.terrainTint.has_value();
    if (source.terrainTint)
      composeKey.terrainTint = *source.terrainTint;
    composeKey.usesBlue = terrainUsesBlue;
    const std::uint32_t waterWavePhase =
        (published && camera.specialLayer > 0u)
            ? ((source.tick + source.waveTickOffset) & 15u)
            : 0u;
    const bool lightAliveMatch =
        !source.sharedPublishedLight ||
        (!session.cachedTerrainLightWeak_.expired() &&
         session.cachedTerrainLightWeak_.lock().get() == source.sharedPublishedLight.get());
    const bool catalogAliveMatch =
        !source.terrainCatalog ||
        (!session.cachedTerrainCatalogWeak_.expired() &&
         session.cachedTerrainCatalogWeak_.lock().get() == source.terrainCatalog.get());
    if (session.cachedTerrainComposeValid_ &&
        lightAliveMatch && catalogAliveMatch &&
        session.cachedTerrainComposeKey_ == composeKey &&
        session.cachedTerrainVisBankRevision_ == terrain.revision &&
        session.cachedTerrainDrawCount_ <= session.limits_.draws - drawCount) {
      if (waterWavePhase != session.cachedTerrainWaterWavePhase_) {
        const auto &waterWave = detail::waterWaveTable();
        for (const auto &w : session.cachedTerrainWaterEntries_) {
          auto &ro = session.cachedTerrainWaterRowOffsets_[w.waterIndex];
          const std::uint32_t base = (waterWavePhase + 1u - w.skip) & 15u;
          for (unsigned j = 0; j < 16; ++j)
            ro[j] = waterWave[(j + base) & 15u];
        }
        session.cachedTerrainWaterWavePhase_ = waterWavePhase;
      }
      visitsPtr = &session.cachedTerrainVisits_;
      plan.owners = session.cachedTerrainOwners_;
      (void)resolvePickBank(session.manifest_.terrain);
      pickSnapshot->entries = session.cachedTerrainPickEntries_;
      pickSnapshot->entries.reserve(pickSnapshot->entries.size() + source.entities.size());
      pickSnapshot->nonWaterCount = session.cachedTerrainNonWaterCount_;
      if (session.cachedTerrainHasRasterizedDraw_) {
        lastResourceId = session.manifest_.terrain;
        lastResourceRevision = terrain.revision;
        plan.resources[session.manifest_.terrain] = terrain.revision;
      }
      drawCount += session.cachedTerrainDrawCount_;
      cachedTerrainEntriesPtr = &session.cachedTerrainEntries_;
      cachedTerrainWaterRowOffsetsPtr = &session.cachedTerrainWaterRowOffsets_;
      cachedTerrainVisMetaPtr = &session.cachedTerrainVisMeta_;
      cachedTerrainCount = session.cachedTerrainEntries_.size();
      if (source.mixedCellOrder) {
        bucketCounts = session.cachedTerrainBucketCounts_;
        mixedBuckets = session.cachedTerrainMixedBuckets_;
        mixedBuckets.reserve(mixedBuckets.size() + source.entities.size() * 2u);
      } else {
        queue.reserve(session.cachedTerrainQueue_.size() + source.entities.size() * 2u);
        queue.assign(session.cachedTerrainQueue_.begin(), session.cachedTerrainQueue_.end());
      }
      return;
    }
  }

  const bool canUseVisitsCache =
      source.committedTerrain != nullptr && source.committedTerrainGeometryRevision != 0u;
  TerrainVisitsCacheKey visitsKey{};
  if (canUseVisitsCache) {
    visitsKey = {map.width, map.height, map.layers,
                 source.committedTerrainGeometryRevision, camera, traversalVp};
  }
  if (canUseVisitsCache && session.cachedTerrainVisitsValid_ &&
      session.cachedTerrainVisitsKey_ == visitsKey) {
    visitsPtr = &session.cachedTerrainVisits_;
  } else if (canUseVisitsCache) {
    session.cachedTerrainVisitsValid_ = false;
    reconstruction::traverseTerrainInto(
        map.width, map.height, map.layers, camera, traversalVp,
        [&](unsigned x, unsigned y, unsigned z) {
          const auto &c =
              map.cells[(std::size_t(z) * map.height + y) * map.width + x];
          return std::array<std::uint16_t, 2>{c.flags8, c.flags10};
        },
        session.cachedTerrainVisits_);
    session.cachedTerrainVisitsKey_ = visitsKey;
    session.cachedTerrainVisitsValid_ = true;
    visitsPtr = &session.cachedTerrainVisits_;
  } else {
    session.cachedTerrainVisitsValid_ = false;
    reconstruction::traverseTerrainInto(
        map.width, map.height, map.layers, camera, traversalVp,
        [&](unsigned x, unsigned y, unsigned z) {
          const auto &c =
              map.cells[(std::size_t(z) * map.height + y) * map.width + x];
          return std::array<std::uint16_t, 2>{c.flags8, c.flags10};
        },
        session.visitsScratch_);
    visitsPtr = &session.visitsScratch_;
  }
  const auto &visitList = visits();
  std::vector<std::vector<const SceneArtifact *>> artifactBuckets;
  auto &touchedArtifactCells = session.touchedArtifactCellsScratch_;
  touchedArtifactCells.clear();
  if (!source.artifacts.empty()) {
    if (!source.mixedCellOrder || !published || camera.view > 3)
      throw std::invalid_argument("Artifacts require a mixed World with published light");
    if (session.cellArtifactIndex_.size() < map.cells.size())
      session.cellArtifactIndex_.assign(map.cells.size(), ~0u);
    artifactBuckets.reserve(source.artifacts.size());
    touchedArtifactCells.reserve(source.artifacts.size());
    for (const auto &item : source.artifacts) {
      if (item.cell >= map.cells.size() || item.lift >= 16)
        throw std::invalid_argument("Artifact cell or fine height");
      auto &slot = session.cellArtifactIndex_[item.cell];
      if (slot == ~0u) {
        slot = std::uint32_t(artifactBuckets.size());
        artifactBuckets.emplace_back();
        touchedArtifactCells.push_back(item.cell);
      }
      artifactBuckets[slot].push_back(&item);
    }
  }
  struct ArtifactIndexReset {
    std::vector<std::uint32_t> &index;
    std::vector<std::uint32_t> &touched;
    ~ArtifactIndexReset() {
      for (const auto cell : touched)
        index[cell] = ~0u;
    }
  } artifactIndexReset{session.cellArtifactIndex_, touchedArtifactCells};
  const VisibilityBank *terrainVisBank = nullptr;
  bool cachedHasRasterizedDraw = false;
  if (canUseTerrainComposeCache) {
    session.cachedTerrainComposeValid_ = false;
    terrainVisBank = &resolveVisibilityBank(session.manifest_.terrain);
    session.cachedTerrainEntries_.clear();
    session.cachedTerrainEntries_.reserve(visitList.size() * 2u);
    session.cachedTerrainWaterRowOffsets_.clear();
    session.cachedTerrainWaterEntries_.clear();
    session.cachedTerrainVisMeta_.clear();
    session.cachedTerrainVisMeta_.reserve(visitList.size() * 2u);
    if (source.mixedCellOrder) {
      session.cachedTerrainBucketCounts_.assign(visitList.size() * phaseCount, 0u);
      session.cachedTerrainMixedBuckets_.clear();
      session.cachedTerrainMixedBuckets_.reserve(visitList.size() * 2u);
    } else {
      session.cachedTerrainQueue_.clear();
      session.cachedTerrainQueue_.reserve(visitList.size() * 2u);
    }
  } else {
    if (source.mixedCellOrder) {
      bucketCounts.assign(visitList.size() * phaseCount, 0u);
      mixedBuckets.reserve(visitList.size() * 2u);
    }
    entries.reserve(visitList.size() * 2u);
    owners.reserve(visitList.size() * 2u);
  }
  plan.owners.reserve(visitList.size());
  if (session.cellOwnerIndex_.size() < map.cells.size())
    session.cellOwnerIndex_.assign(map.cells.size(), ~0u);
  auto &touchedOwnerCells = session.touchedOwnerCellsScratch_;
  touchedOwnerCells.clear();
  touchedOwnerCells.reserve(visitList.size());
  struct OwnerIndexReset {
    std::vector<std::uint32_t> &index;
    std::vector<std::size_t> &touched;
    ~OwnerIndexReset() {
      for (const auto cell : touched)
        index[cell] = ~0u;
    }
  } ownerIndexReset{session.cellOwnerIndex_, touchedOwnerCells};
  // Pre-decode terrain catalog definitions once per catalog identity instead of
  // unpacking 170+ bytes per visited cell on every frame.
  if (session.decodedCatalogPtr_ != catalog.records.data() ||
      session.decodedCatalogSize_ != catalog.records.size()) {
    session.decodedTerrainDefs_.clear();
    session.decodedTerrainDefs_.reserve(catalog.records.size());
    for (const auto &rec : catalog.records)
      session.decodedTerrainDefs_.push_back(reconstruction::decodeTerrainDefinition(rec));
    session.decodedCatalogPtr_ = catalog.records.data();
    session.decodedCatalogSize_ = catalog.records.size();
  }
  const bool terrainIndexed =
      terrainSprite.storage == assets::SpriteStorage::indexed8 &&
      !session.manifest_.paletteModes.empty();
  const auto terrainPaletteResolved =
      terrainIndexed ? session.palettes_.resolve(session.manifest_.terrain)
                     : ScenePaletteBindings::Resolved{};
  const auto terrainDefaultOrdinal =
      terrainIndexed
          ? session.manifest_.paletteOrdinal.value_or(session.manifest_.paletteModes.size() - 1)
          : std::size_t(0);
  const bool hasArtifacts = !artifactBuckets.empty();
  const std::uint16_t terrainPickBank = resolvePickBank(session.manifest_.terrain);
  auto &cellPickEntries = pickSnapshot->entries;
  cellPickEntries.reserve(visitList.size() + source.entities.size());
  std::uint32_t waterFrameCached = 0;
  if (published && camera.specialLayer > 0 && catalog.records.size() > 1) {
    const auto &waterDef = catalog.records[1];
    waterFrameCached =
        std::uint32_t(waterDef[0x84]) | (std::uint32_t(waterDef[0x85]) << 8) |
        (std::uint32_t(waterDef[0x86]) << 16) | (std::uint32_t(waterDef[0x87]) << 24);
    if (waterFrameCached >= terrainSprite.frames.size())
      waterFrameCached = 0;
  }
  const auto &waterArtFrame = terrainSprite.frames.at(waterFrameCached);
  const auto &waterWave = detail::waterWaveTable();
  const auto highestTerrainFrame = std::uint32_t(terrain.frameCount() - 1);
  const auto terrainFrameCount = terrainSprite.frames.size();
  const auto *terrainFrames = terrainSprite.frames.data();
  auto baseAdmission = session.manifest_.admission;
  baseAdmission.view = camera.view;
  baseAdmission.player = source.terrainPlayer.value_or(baseAdmission.player);
  baseAdmission.cutLevel = camera.cutLevel;
  baseAdmission.mode = camera.mode;
  if (published)
    baseAdmission.forceVisible = published->forceVisible;
  std::array<reconstruction::TerrainDraw, 3> terrainDrawBuf{};
  std::vector<render::SceneDraw> passes;
  passes.reserve(4);
  auto pushCachedTerrainEntry = [&](CachedTerrainEntry &&entry, std::int32_t ownerIndex) {
    if (drawCount >= session.limits_.draws)
      throw std::length_error("Scene draw budget");
    ++drawCount;
    const auto slotIndex = std::uint32_t(session.cachedTerrainEntries_.size());
    const bool raster = (entry.flags & CachedTerrainEntry::kRasterize) != 0;
    if (raster)
      cachedHasRasterizedDraw = true;
    const reconstruction::SpriteVisibilityShape *shapePtr = nullptr;
    std::uint32_t visId = 0;
    if (raster && !terrainVisBank->shapes.empty()) {
      const auto &optShape = terrainVisBank->shapes.at(entry.frame);
      shapePtr = optShape ? &*optShape : nullptr;
      visId = terrainVisBank->identities[entry.frame];
    }
    session.cachedTerrainVisMeta_.push_back(
        {shapePtr, entry.anchorX, entry.anchorY, entry.kind, visId, ownerIndex});
    const reconstruction::SpriteQueueEntry qEntry{entry.key, slotIndex};
    if (source.mixedCellOrder) {
      const std::uint32_t b = *activeBucket;
      ++session.cachedTerrainBucketCounts_[b];
      session.cachedTerrainMixedBuckets_.emplace_back(b, qEntry);
    } else {
      session.cachedTerrainQueue_.push_back(qEntry);
    }
    session.cachedTerrainEntries_.push_back(std::move(entry));
  };

  render::SceneDraw scratchPalDraw{};
  for (std::size_t i = 0; i < visitList.size(); ++i) {
    const auto &visit = visitList[i];
    if (source.mixedCellOrder)
      activeBucket = std::uint32_t(i * phaseCount + terrainPhase);
    const auto &cell = map.cells[visit.cell];
    if (cell.definition >= session.decodedTerrainDefs_.size())
      throw std::out_of_range("Scene runtime TTD frame");
    const auto &definition = session.decodedTerrainDefs_[cell.definition];
    auto admission = baseAdmission;
    if (published) {
      // The recovered multiply keeps the low 32 bits before the signed clamp.
      const auto bits = (camera.specialLayer - visit.layer) * std::uint32_t(published->layerRamp);
      std::int32_t bias;
      std::memcpy(&bias, &bits, sizeof bias);
      admission.lightBias = std::max(0, bias);
    }
    const unsigned lightCol = visit.column < map.width ? visit.column : visit.column % map.width;
    const unsigned lightRow = visit.row < map.height ? visit.row : visit.row % map.height;
    const int shade = lightAt(lightCol, lightRow, visit.layer);
    reconstruction::TerrainTile tile{
        int(visit.row), int(visit.column), int(visit.layer),
        visit.anchorX,  visit.anchorY,     visit.priority,
        cell.flags8,    cell.flags10,      std::int8_t(shade)};
    const std::uint32_t existingOwner = session.cellOwnerIndex_[visit.cell];
    std::size_t index;
    if (existingOwner == ~0u) {
      index = plan.owners.size();
      session.cellOwnerIndex_[visit.cell] = std::uint32_t(index);
      touchedOwnerCells.push_back(visit.cell);
      const auto identity = [&](unsigned frame) {
        return terrainFrames[frame < terrainFrameCount ? frame : 0].sourceOffset;
      };
      plan.owners.push_back({identity(definition.body[admission.view]),
                             identity(definition.first[admission.view]),
                             identity(definition.second[admission.view]),
                             tile.flags8, tile.flags10});
    } else {
      index = existingOwner;
      tile.flags8 = plan.owners[index].flags8;
      tile.flags10 = plan.owners[index].flags10;
    }
    // Terrain can return above the fog test. In that case the cell stays
    // admitted for artifacts even when the terrain body is concealed.
    if (hasArtifacts) {
      const auto artSlot = session.cellArtifactIndex_[visit.cell];
      if (artSlot != ~0u && shade > source.artifactLightThreshold &&
          (admission.mode != 1 || (tile.flags8 & 3u) <= admission.player ||
           reconstruction::terrainBelowConcealmentCut(tile, admission))) {
        activeBucket = std::uint32_t(i * phaseCount + artifactPhase);
        for (const auto *item : artifactBuckets[artSlot]) {
          const auto &resource = session.load(item->resource);
          const auto &sprite = std::get<assets::Sprite>(resource.image);
          const auto &frame = sprite.frames.at(item->frame);
          const int ax = detail::narrow(std::int64_t(visit.anchorX) + item->offset.x);
          const int ay = detail::narrow(std::int64_t(visit.anchorY) + item->offset.y - item->lift);
          int light = shade + (item->pointerHit ? 32 : 0);
          if (light != -127)
            light = light / published->quantum * published->quantum;
          const bool belowWater = source.shadowClipLayer && visit.layer < *source.shadowClipLayer;
          const auto left = std::int64_t(ax) - frame.originX;
          const bool hClipped = !frame.empty() && (left < viewport.left || left + frame.width >= viewport.right);
          const bool isCreatureArt = item->resource.kind == assets::ResourceKind::creature;
          const bool isEffectArt = item->resource.kind == assets::ResourceKind::effect;
          const bool useBlueTerrain = belowWater && item->resource == session.manifest_.terrain &&
              detail::usesBlueTerrainPalette(session.manifest_) && published && light <= 0 &&
              (light != -127 || hClipped);
          if (sprite.storage == assets::SpriteStorage::indexed8 && !frame.empty()) {
            const bool hasBluePalette =
                useBlueTerrain ||
                (isCreatureArt && (session.manifest_.creatureFullPaletteChain || session.manifest_.creatureBlueTint)) ||
                (isEffectArt && session.manifest_.blueTerrainPalette.has_value());
            if (session.manifest_.paletteModes.empty() ||
                (belowWater && (light != -127 || hClipped) && !hasBluePalette))
              throw std::invalid_argument("Unbound artifact palette");
          }
          passes.clear();
          appendPrinterPasses(passes, item->resource, item->frame, ax, ay,
                              int(item->kind), light, belowWater ? 1u : 0u, viewport,
                              isCreatureArt, useBlueTerrain);
          // The original submits even offscreen anchors. Dropping one here
          // changes the order of equal-depth rows in the full queue.
          const auto plane = map.width * map.height;
          const auto key = reconstruction::spriteDepthKey(
              {int(item->cell % map.width) * 32 + 16, int(item->cell % plane / map.width) * 32 + 16,
               int(item->cell / plane) * 16, detail::narrow(std::int64_t(visit.priority) + 2)},
              camera.view);
          SceneFrameEntry entry{passes.empty() ? render::SceneDraw{item->resource, item->frame, ax, ay}
                                               : std::move(passes[0]),
                                key, int(item->kind), light, {}, {}, false, !passes.empty()};
          if (passes.size() > 1) {
            entry.continuations.reserve(passes.size() - 1);
            for (std::size_t p = 1; p < passes.size(); ++p)
              entry.continuations.push_back(std::move(passes[p]));
          }
          add(std::move(entry), {});
        }
        activeBucket = std::uint32_t(i * phaseCount + terrainPhase);
      }
    }
    const auto terrainDrawCount = reconstruction::submitTerrainInto(
        definition, tile, admission, highestTerrainFrame, terrainDrawBuf);
    if (terrainDrawCount > 0) {
      const auto clampFrame = [&](std::uint32_t f) -> std::uint32_t {
        return f < terrainFrameCount ? f : 0u;
      };
      const std::uint32_t f0 = clampFrame(definition.body[admission.view]);
      const std::uint32_t f1 = definition.first[admission.view] ? clampFrame(definition.first[admission.view]) : ~0u;
      const std::uint32_t f2 = definition.second[admission.view] ? clampFrame(definition.second[admission.view]) : ~0u;
      cellPickEntries.push_back({
          ScenePickSnapshot::EntryKind::terrain, false, terrainPickBank,
          std::uint32_t(i), f0, f1, f2,
          visit.anchorX, visit.anchorY, terrainDrawBuf[0].key,
          visit.column, visit.row, visit.layer});
    }
    if (hasArtifacts) {
      const auto artSlot = session.cellArtifactIndex_[visit.cell];
      if (artSlot != ~0u && shade > source.artifactLightThreshold &&
          (admission.mode != 1 || (tile.flags8 & 3u) <= admission.player ||
           reconstruction::terrainBelowConcealmentCut(tile, admission))) {
        const auto plane = map.width * map.height;
        bool isFirst = true;
        for (const auto *item : artifactBuckets[artSlot]) {
          const int pax = detail::narrow(std::int64_t(visit.anchorX) + item->offset.x);
          const int pay = detail::narrow(std::int64_t(visit.anchorY) + item->offset.y);
          const auto akey = reconstruction::spriteDepthKey(
              {int(item->cell % map.width) * 32 + 16,
               int(item->cell % plane / map.width) * 32 + 16,
               int(item->cell / plane) * 16, detail::narrow(std::int64_t(visit.priority) + 2)},
              camera.view);
          cellPickEntries.push_back({
              ScenePickSnapshot::EntryKind::artifact, isFirst, resolvePickBank(item->resource),
              std::uint32_t(i), item->frame, ~0u, ~0u,
              pax, pay, akey,
              item->slot, 0u, 0u});
          isFirst = false;
        }
      }
    }
    for (std::size_t td = 0; td < terrainDrawCount; ++td) {
      auto draw = terrainDrawBuf[td];
      if (published && (draw.kind == 33 || draw.kind == 31) && draw.shade != -127)
        draw.shade = draw.shade / published->quantum * published->quantum;
      const auto applyTerrainPalette = [&](render::SceneDraw &command) {
        if (terrainIndexed && !terrainFrames[draw.frame].empty()) {
          // Kinds 31 and 33 use the black fast copy at -127. A horizontal retry
          // passes the layer palette selector to clippedCopy, even at -127.
          const auto &frame = terrainFrames[draw.frame];
          const auto left = std::int64_t(draw.anchorX) - frame.originX;
          const bool clipped = left < viewport.left || left + frame.width >= viewport.right;
          if (terrainUsesBlue && published && visit.layer < camera.specialLayer &&
              (draw.kind == 33 || draw.kind == 31) && draw.shade <= 0 &&
              (draw.shade != -127 || clipped))
            session.palettes_.applyBlueTerrainResolved(command, terrainPaletteResolved, draw.shade);
          else
            session.palettes_.applyResolved(command, terrainPaletteResolved,
                                            terrainDefaultOrdinal, draw.shade);
        } else if (command.colours) {
          command.colours.reset();
        }
      };
      if (canUseTerrainComposeCache) {
        CachedTerrainEntry ce{};
        ce.cell = visit.cell;
        ce.frame = draw.frame;
        ce.anchorX = draw.anchorX;
        ce.anchorY = draw.anchorY;
        ce.key = draw.key;
        ce.kind = draw.kind;
        ce.shade = draw.shade;
        ce.waterIndex = -1;
        ce.flags = CachedTerrainEntry::kHasCell | CachedTerrainEntry::kRasterize |
                   CachedTerrainEntry::kHasViewport |
                   ((!draw.role && draw.kind == 33) ? CachedTerrainEntry::kOrdinaryBody : 0u);
        if (terrainIndexed && !terrainFrames[draw.frame].empty()) {
          scratchPalDraw.frame = draw.frame;
          applyTerrainPalette(scratchPalDraw);
          ce.colours = std::move(scratchPalDraw.colours);
        }
        pushCachedTerrainEntry(std::move(ce), std::int32_t(index));
      } else {
        render::SceneDraw command{session.manifest_.terrain, draw.frame, draw.anchorX,
                                  draw.anchorY};
        command.viewport = viewport;
        applyTerrainPalette(command);
        add({std::move(command), draw.key, draw.kind, draw.shade, {}, visit.cell,
             !draw.role && draw.kind == 33}, index);
      }
    }
    // Ambient water nonWaterCount (SM10 -> 0x4ff1d0): counts every visited
    // cell on the water layer whose terrain definition lacks the water-block
    // bit (def+0xa8 & 0x20), independent of fog or concealment.
    if (camera.specialLayer > 0 && visit.layer == camera.specialLayer &&
        cell.definition < catalog.records.size() &&
        (catalog.records[cell.definition][0xa8] & 0x20u) == 0u) {
      ++pickSnapshot->nonWaterCount;
    }
    // Water-surface ripple submission (0x4f8e94..0x4f8f88): at level == waterLevel (> 0),
    // submit kind-6 PRT_WATER using Terrain.ttd record 1 body[0] (offset 0x1e8) for open water.
    if (published && camera.specialLayer > 0 && visit.layer == camera.specialLayer &&
        catalog.records.size() > 1 &&
        !reconstruction::terrainBelowConcealmentCut(tile, admission) &&
        (shade > -70 || !fogEnabled)) {
      const bool blocksWater = (catalog.records[cell.definition][0xa8] & 0x20u) != 0;
      if (!cell.definition || !blocksWater) {
        const auto left = std::int64_t(visit.anchorX) - waterArtFrame.originX;
        const auto top = std::int64_t(visit.anchorY) - waterArtFrame.originY;
        const bool rasterizeWater =
            !(left < viewport.left || left + waterArtFrame.width >= viewport.right);
        const auto skip = top < viewport.top ? std::uint32_t(viewport.top - top) : 0u;
        const std::uint32_t waveTick = source.tick + source.waveTickOffset;
        // Submit even horizontally-clipped water tiles with rasterize=false so
        // sortSpriteQueue preserves exact equal-depth tie-breaking order.
        const auto key = reconstruction::spriteDepthKey(
            {int(visit.column) * 32 + 16, int(visit.row) * 32 + 16,
             int(visit.layer) * 16, detail::narrow(std::int64_t(visit.priority) - 1)},
            camera.view);
        const int qShade = shade != -127 ? shade / published->quantum * published->quantum : shade;
        if (canUseTerrainComposeCache) {
          CachedTerrainEntry ce{};
          ce.frame = waterFrameCached;
          ce.anchorX = visit.anchorX;
          ce.anchorY = visit.anchorY;
          ce.key = key;
          ce.kind = 6;
          ce.shade = qShade;
          if (rasterizeWater) {
            const auto waterIdx = std::uint32_t(session.cachedTerrainWaterRowOffsets_.size());
            std::array<int, 16> ro{};
            for (unsigned j = 0; j < 16; ++j)
              ro[j] = waterWave[(j + waveTick + 1u - skip) & 15u];
            session.cachedTerrainWaterRowOffsets_.push_back(ro);
            session.cachedTerrainWaterEntries_.push_back({waterIdx, skip});
            ce.waterIndex = std::int32_t(waterIdx);
            ce.flags = CachedTerrainEntry::kRasterize | CachedTerrainEntry::kHasViewport;
          } else {
            ce.waterIndex = -1;
            ce.flags = 0u;
          }
          pushCachedTerrainEntry(std::move(ce), -1);
        } else {
          render::SceneDraw waterDraw{session.manifest_.terrain, waterFrameCached,
                                      visit.anchorX, visit.anchorY};
          if (rasterizeWater) {
            waterDraw.viewport = viewport;
            waterDraw.composite.mode = render::CompositeMode::displace;
            waterDraw.composite.retainOutsideDisplacement = true;
            waterDraw.composite.rowPeriod = 16;
            for (unsigned j = 0; j < 16; ++j)
              waterDraw.composite.rowOffsets[j] = waterWave[(j + waveTick + 1u - skip) & 15u];
          }
          add(SceneFrameEntry{std::move(waterDraw), key, 6, qShade, {}, {}, false,
                              rasterizeWater},
              {});
        }
      }
    }
    plan.owners[index].flags8 = tile.flags8;
    plan.owners[index].flags10 = tile.flags10;
  }

  if (canUseTerrainComposeCache) {
    session.cachedTerrainHasRasterizedDraw_ = cachedHasRasterizedDraw;
    if (cachedHasRasterizedDraw) {
      lastResourceId = session.manifest_.terrain;
      lastResourceRevision = terrain.revision;
      plan.resources[session.manifest_.terrain] = terrain.revision;
    }
    session.cachedTerrainComposeKey_ = composeKey;
    session.cachedTerrainWaterWavePhase_ =
        (published && camera.specialLayer > 0u)
            ? ((source.tick + source.waveTickOffset) & 15u)
            : 0u;
    session.cachedTerrainVisBankRevision_ = terrain.revision;
    session.cachedTerrainLightWeak_ = source.sharedPublishedLight;
    session.cachedTerrainCatalogWeak_ = source.terrainCatalog;
    if (visitsPtr != &session.cachedTerrainVisits_) {
      session.cachedTerrainVisits_ = visitList;
      visitsPtr = &session.cachedTerrainVisits_;
    }
    session.cachedTerrainOwners_ = plan.owners;
    session.cachedTerrainPickEntries_ = pickSnapshot->entries;
    session.cachedTerrainNonWaterCount_ = pickSnapshot->nonWaterCount;
    session.cachedTerrainDrawCount_ = drawCount;
    session.cachedTerrainComposeValid_ = true;

    cachedTerrainEntriesPtr = &session.cachedTerrainEntries_;
    cachedTerrainWaterRowOffsetsPtr = &session.cachedTerrainWaterRowOffsets_;
    cachedTerrainVisMetaPtr = &session.cachedTerrainVisMeta_;
    cachedTerrainCount = session.cachedTerrainEntries_.size();
    if (source.mixedCellOrder) {
      bucketCounts = session.cachedTerrainBucketCounts_;
      mixedBuckets = session.cachedTerrainMixedBuckets_;
      mixedBuckets.reserve(mixedBuckets.size() + source.entities.size() * 2u);
    } else {
      queue.reserve(session.cachedTerrainQueue_.size() + source.entities.size() * 2u);
      queue.assign(session.cachedTerrainQueue_.begin(), session.cachedTerrainQueue_.end());
    }
  }
}

} // namespace mnm::scene
