#include "BrushFloorBelowOps.h"

#include "BrushRegistry.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
#include "Domain/Zones/IZoneStore.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/BrushSettingsService.h"
#include "Services/TileMetadataTransfer.h"
#include "Types/GroundBrush.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <random>
#include <set>

namespace MapEditor::Brushes {

namespace {

bool isInMapBounds(const Domain::ChunkedMap &map, const Domain::Position &pos) {
  return pos.z >= Config::Map::MIN_FLOOR && pos.z <= Config::Map::MAX_FLOOR &&
         pos.x >= 0 && pos.y >= 0 &&
         pos.x < static_cast<int32_t>(map.getWidth()) &&
         pos.y < static_cast<int32_t>(map.getHeight());
}

void removeRegisteredBorders(Domain::Tile &tile, const BrushRegistry *registry) {
  if (!registry) {
    return;
  }
  tile.removeItemsIf([registry](const Domain::Item *item) {
    return item && registry->isRegisteredBorderItem(
                       static_cast<uint16_t>(item->getServerId()));
  });
}

void addWithNeighbors(const Domain::ChunkedMap &map,
                      const Domain::Position &pos,
                      std::set<Domain::Position> &out) {
  for (int32_t dy = -1; dy <= 1; ++dy) {
    for (int32_t dx = -1; dx <= 1; ++dx) {
      const Domain::Position n{pos.x + dx, pos.y + dy, pos.z};
      if (isInMapBounds(map, n)) {
        out.insert(n);
      }
    }
  }
}

void cloneTileIfMissing(Domain::ChunkedMap &scratchMap,
                        const Domain::ChunkedMap &sourceMap,
                        const Domain::Position &pos) {
  if (!scratchMap.getTile(pos)) {
    if (const auto *src = sourceMap.getTile(pos)) {
      scratchMap.setTile(pos, src->clone());
    }
  }
}

void cloneNeighborhood3x3(Domain::ChunkedMap &scratchMap,
                          const Domain::ChunkedMap &sourceMap,
                          const Domain::Position &center) {
  for (int32_t dy = -1; dy <= 1; ++dy) {
    for (int32_t dx = -1; dx <= 1; ++dx) {
      cloneTileIfMissing(scratchMap, sourceMap,
                         {center.x + dx, center.y + dy, center.z});
    }
  }
}

} // namespace

bool shouldDrawOnFloorBelow(const IBrush *brush,
                            const Services::BrushSettingsService *settings,
                            uint32_t modifiers, bool eraseMode) noexcept {
  return !eraseMode && (modifiers & Modifiers::Alt) == 0 && brush != nullptr &&
         brush->getType() == BrushType::Ground && settings != nullptr &&
         settings->isDrawOnFloorBelow();
}

uint32_t buildFloorBelowRngSeed(
    const IBrush &brush, const DrawContext &ctx,
    std::span<const Domain::Position> sortedBelowPositions,
    uint32_t seedNonce) noexcept {
  uint32_t seed = Utils::kFnvOffsetBasis;
  Utils::mixSeed(seed, seedNonce);
  Utils::mixSeed(seed, brush.getName());
  Utils::mixSeed(seed, static_cast<uint32_t>(brush.getType()));
  Utils::mixSeed(seed, ctx.modifiers);
  for (const auto &p : sortedBelowPositions) {
    Utils::mixSeed(seed, static_cast<uint32_t>(p.x));
    Utils::mixSeed(seed, static_cast<uint32_t>(p.y));
    Utils::mixSeed(seed, static_cast<uint32_t>(p.z));
  }
  return seed;
}

std::optional<FloorBelowPlan> planGroundFloorBelow(
    const Domain::ChunkedMap &map, const BrushRegistry *registry,
    const GroundBrush &brush,
    std::span<const Domain::Position> footprintTiles, const DrawContext &ctx,
    const FloorBelowPlanOptions &options) {
  if (footprintTiles.empty()) {
    return std::nullopt;
  }

  const int ox = std::clamp(options.offsetX, -1, 1);
  const int oy = std::clamp(options.offsetY, -1, 1);

  std::set<Domain::Position> currentSet;
  std::set<Domain::Position> belowSet;
  for (const auto &pos : footprintTiles) {
    if (!isInMapBounds(map, pos) || pos.z >= Config::Map::MAX_FLOOR) {
      continue;
    }
    const Domain::Position target{pos.x + ox, pos.y + oy,
                                  static_cast<int16_t>(pos.z + 1)};
    if (!isInMapBounds(map, target)) {
      continue;
    }
    currentSet.insert(pos);
    belowSet.insert(target);
  }
  if (belowSet.empty()) {
    return std::nullopt;
  }

  FloorBelowPlan plan;
  plan.currentPositions.assign(currentSet.begin(), currentSet.end());
  plan.belowPositions.assign(belowSet.begin(), belowSet.end());

  Services::Autoborder::AutoborderExperimentalConfig floorBelowExpCfg;
  DrawContext localCtx = ctx;
  if (ctx.experimentalConfig) {
    floorBelowExpCfg = *ctx.experimentalConfig;
    floorBelowExpCfg.enable_edge_feathering = false;
    floorBelowExpCfg.enable_border_art = false;
    localCtx.experimentalConfig = &floorBelowExpCfg;
  }
  if (!localCtx.activeStrokeBrush) {
    localCtx.activeStrokeBrush = &brush;
  }
  if (!localCtx.rng) {
    plan.rngAfterBelow.seed(buildFloorBelowRngSeed(
        brush, localCtx, plan.belowPositions, options.seedNonce));
    localCtx.rng = &plan.rngAfterBelow;
  }

  std::set<Domain::Position> belowTargets = belowSet;
  Domain::ChunkedMap scratchMap;
  if (options.autoBorder) {
    for (const auto &p : plan.belowPositions) {
      addWithNeighbors(map, p, belowTargets);
    }
    for (const auto &p : belowTargets) {
      cloneNeighborhood3x3(scratchMap, map, p);
    }
  } else {
    for (const auto &p : plan.belowPositions) {
      cloneTileIfMissing(scratchMap, map, p);
    }
  }

  for (const auto &belowPos : plan.belowPositions) {
    Domain::Tile *tile = scratchMap.getOrCreateTile(belowPos);
    if (!tile) {
      continue;
    }
    if (options.autoBorder) {
      removeRegisteredBorders(*tile, registry);
    }
    brush.placeGroundTile(*tile, localCtx);
  }

  if (options.autoBorder) {
    localCtx.autoApplyOptionalBorder =
        localCtx.brushSettings &&
        localCtx.brushSettings->getAlwaysApplyOptionalBorder();
    for (const auto &p : belowTargets) {
      const bool existedBefore = (scratchMap.getTile(p) != nullptr);
      brush.rebuildTile(scratchMap, p, localCtx);
      if (existedBefore && scratchMap.getTile(p) == nullptr &&
          map.getTile(p) != nullptr && Domain::hasMapMetadataAt(map, p)) {
        scratchMap.getOrCreateTile(p);
      }
    }
  }

  plan.belowDiffs.reserve(belowTargets.size());
  for (const auto &p : belowTargets) {
    const bool inFootprint = belowSet.contains(p);
    const Domain::Tile *after = scratchMap.getTile(p);
    const Domain::Tile *before = map.getTile(p);
    if (!inFootprint &&
        ((after == nullptr && before == nullptr) ||
         (after != nullptr && before != nullptr &&
          before->hasSameState(after)))) {
      continue;
    }
    plan.belowDiffs.push_back(FloorBelowTileDiff{
        .position = p,
        .after = after ? scratchMap.removeTile(p) : nullptr,
        .inFootprint = inFootprint,
    });
  }

  return plan;
}

bool applyGroundFloorBelow(Domain::ChunkedMap &map,
                           Domain::History::HistoryManager &history,
                           const BrushRegistry *registry,
                           const GroundBrush &brush,
                           std::span<const Domain::Position> footprintTiles,
                           const DrawContext &ctx, int offsetX, int offsetY,
                           bool autoBorder,
                           std::vector<Domain::Position> &mutatedOut,
                           uint32_t seedNonce) {
  auto plan = planGroundFloorBelow(
      map, registry, brush, footprintTiles, ctx,
      FloorBelowPlanOptions{.offsetX = offsetX,
                            .offsetY = offsetY,
                            .autoBorder = autoBorder,
                            .seedNonce = seedNonce});
  if (!plan.has_value()) {
    return false;
  }

  std::set<Domain::Position> recordSet;
  for (const auto &p : plan->belowPositions) {
    addWithNeighbors(map, p, recordSet);
  }
  for (const auto &p : plan->currentPositions) {
    addWithNeighbors(map, p, recordSet);
  }
  for (const auto &p : recordSet) {
    history.recordTileBefore(p, map.getTile(p));
  }

  std::vector<Domain::Position> punchCandidates;
  punchCandidates.reserve(plan->currentPositions.size());
  for (const auto &pos : plan->currentPositions) {
    if (const Domain::Tile *t = map.getTile(pos); t && t->hasGround()) {
      punchCandidates.push_back(pos);
    }
  }
  if (!punchCandidates.empty()) {
    history.recordZonePositionsBefore(&map, punchCandidates);
  }

  // 1. Apply planned ground & borders on floor below (z + 1).
  for (auto &diff : plan->belowDiffs) {
    if (diff.after) {
      map.setTile(diff.position, std::move(diff.after));
      map.markChanged();
    } else if (map.getTile(diff.position) != nullptr) {
      map.removeTile(diff.position);
      map.markChanged();
    }
  }

  // 2. Punch out ground, ground metadata, and borders on current floor (z).
  std::vector<Domain::Position> erasedCurrent;
  erasedCurrent.reserve(punchCandidates.size());
  for (const auto &pos : plan->currentPositions) {
    Domain::Tile *tile = map.getTile(pos);
    if (!tile || !tile->hasGround()) {
      continue;
    }
    removeRegisteredBorders(*tile, registry);
    Services::TileMetadata::clearGroundMetadata(map, *tile);
    tile->removeGround();
    tile->setGroundBrushId(InvalidBrushId);
    tile->setOptionalBorder(false);
    tile->setOptionalBorderBrushId(InvalidBrushId);
    tile->markDirty();
    map.markChanged();
    erasedCurrent.push_back(pos);
  }

  if (!erasedCurrent.empty()) {
    if (auto *zoneStore = map.getZoneStore()) {
      zoneStore->clearPositions(erasedCurrent);
    }
    for (const auto &pos : erasedCurrent) {
      if (const Domain::Tile *tile = map.getTile(pos);
          tile && Domain::canPruneEmptyTile(map, *tile)) {
        map.removeTile(pos);
      }
    }
  }

  // 3. Re-borderize affected area on current floor (z) continuing post-z+1 RNG.
  if (autoBorder) {
    Services::Autoborder::AutoborderExperimentalConfig floorBelowExpCfg;
    DrawContext currentCtx = ctx;
    if (ctx.experimentalConfig) {
      floorBelowExpCfg = *ctx.experimentalConfig;
      floorBelowExpCfg.enable_edge_feathering = false;
      floorBelowExpCfg.enable_border_art = false;
      currentCtx.experimentalConfig = &floorBelowExpCfg;
    }
    if (!currentCtx.activeStrokeBrush) {
      currentCtx.activeStrokeBrush = &brush;
    }
    if (!currentCtx.rng) {
      currentCtx.rng = &plan->rngAfterBelow;
    }
    currentCtx.autoApplyOptionalBorder = false;

    std::set<Domain::Position> currentBorderTargets;
    for (const auto &p : erasedCurrent) {
      addWithNeighbors(map, p, currentBorderTargets);
    }
    for (const auto &p : plan->currentPositions) {
      addWithNeighbors(map, p, currentBorderTargets);
    }
    for (const auto &p : currentBorderTargets) {
      brush.rebuildTile(map, p, currentCtx);
    }
  }

  mutatedOut.assign(recordSet.begin(), recordSet.end());
  return true;
}

} // namespace MapEditor::Brushes
