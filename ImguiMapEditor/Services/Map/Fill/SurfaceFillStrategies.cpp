#include "SurfaceFillStrategies.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <random>

namespace MapEditor::Services::Map::Fill {

namespace {
constexpr size_t kMaxSurfaceFillTiles = 2048;
constexpr size_t kMaxDecoFillTiles = 4096;
constexpr int32_t kMaxSurfaceRadius = 128;
constexpr int32_t kMaxDecoRadius = 256;

template <typename BrushT>
const BrushT *findBrushOnTile(
    const Domain::Tile *tile,
    const ::MapEditor::Brushes::BrushRegistry &registry) {
  if (!tile) {
    return nullptr;
  }
  const auto &items = tile->getItems();
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    if (!*it) {
      continue;
    }
    const auto ownerId = (*it)->getOwnerBrushId();
    if (ownerId != ::MapEditor::Brushes::InvalidBrushId) {
      if (const auto *b = dynamic_cast<const BrushT *>(
              registry.getBrushById(ownerId));
          b && b->ownsItem(it->get())) {
        return b;
      }
    }
    for (const auto *candidate : registry.getRegisteredBrushesForItem(
             static_cast<uint16_t>((*it)->getServerId()))) {
      if (const auto *b = dynamic_cast<const BrushT *>(candidate);
          b && b->ownsItem(it->get())) {
        return b;
      }
    }
  }
  return nullptr;
}

template <typename BrushT>
bool tileHasExactBrush(const Domain::Tile *tile, const BrushT &brush) {
  if (!tile) {
    return false;
  }
  for (const auto &item : tile->getItems()) {
    if (item && brush.ownsItem(item.get())) {
      return true;
    }
  }
  return false;
}

template <typename BrushT>
std::vector<Domain::Position>
collectConnectedBrushTiles(const Domain::ChunkedMap &map,
                           const BrushT &sourceBrush,
                           const Domain::Position &startPos, size_t maxTiles,
                           int32_t maxRadius, bool *outCapped) {
  return collectBoundedCardinalRegion(
      map, startPos, maxTiles, maxRadius,
      [&sourceBrush](const Domain::Tile *t) {
        return tileHasExactBrush(t, sourceBrush);
      },
      outCapped);
}

template <typename BrushT>
FillPlan planAlignedSurface(const FillContext &ctx, const BrushT &targetBrush,
                            const Domain::Position &cursorPos,
                            std::span<const Domain::Position> selectionMask) {
  FillPlan out;
  out.eraseMode = ctx.eraseMode;
  out.targetBrushName = targetBrush.getName();

  bool swappingSource = false;
  const BrushT *sourceBrush = nullptr;
  std::vector<Domain::Position> targets;

  if (!selectionMask.empty()) {
    out.selectionMasked = true;
    const auto normalized = normalizeSelectionMask(selectionMask);
    if (!isCursorInsideSelectionMask(cursorPos, normalized)) {
      return out;
    }
    for (const auto &p : normalized) {
      if (!withinMapBounds(*ctx.map, p.x, p.y, p.z)) {
        continue;
      }
      const auto *t = ctx.map->getTile(p);
      if (!t || (!ctx.eraseMode && !t->hasGround())) {
        continue;
      }
      if (targets.size() >= kMaxSurfaceFillTiles) {
        out.capped = true;
        break;
      }
      targets.push_back(p);
    }
  } else {
    const auto *startTile = ctx.map->getTile(cursorPos);
    sourceBrush = findBrushOnTile<BrushT>(startTile, *ctx.registry);
    if (ctx.eraseMode) {
      if (!sourceBrush) {
        return out;
      }
      targets = collectConnectedBrushTiles(*ctx.map, *sourceBrush, cursorPos,
                                           kMaxSurfaceFillTiles,
                                           kMaxSurfaceRadius, &out.capped);
    } else if (sourceBrush && sourceBrush != &targetBrush) {
      swappingSource = true;
      targets = collectConnectedBrushTiles(*ctx.map, *sourceBrush, cursorPos,
                                           kMaxSurfaceFillTiles,
                                           kMaxSurfaceRadius, &out.capped);
    } else if (sourceBrush == &targetBrush) {
      return out;
    } else {
      targets = collectRoomFloorRegion(
          *ctx.map, ctx.registry, ctx.clientData, cursorPos,
          kMaxSurfaceFillTiles, kMaxSurfaceRadius, true, &out.capped);
    }
  }

  if (targets.empty()) {
    return out;
  }

  // Clone a 2-tile Chebyshev halo so rebuilding the 1-tile perimeter sees real neighbors.
  const auto cloneHalo = gatherChebyshevHalo(*ctx.map, targets, 2);
  const auto rebuildHalo = gatherChebyshevHalo(*ctx.map, targets, 1);

  Domain::ChunkedMap scratch;
  for (const auto &p : cloneHalo) {
    if (const auto *existing = ctx.map->getTile(p)) {
      scratch.setTile(p, existing->clone());
    }
  }

  uint32_t seed = ctx.seed != 0u ? ctx.seed : Utils::kFnvOffsetBasis;
  Utils::mixSeed(seed, targetBrush.getName());
  std::mt19937 rng(seed);
  ::MapEditor::Brushes::DrawContext drawCtx;
  drawCtx.brushRegistry = ctx.registry;
  drawCtx.brushSettings = const_cast<BrushSettingsService *>(ctx.brushSettings);
  drawCtx.clientData = ctx.clientData;
  drawCtx.ownerBrushId = ctx.registry->getBrushId(&targetBrush);
  drawCtx.rng = &rng;
  drawCtx.experimentalConfig = ctx.experimentalConfig;

  std::vector<const BrushT *> touchedBrushes;
  auto trackBrush = [&](const BrushT *b) {
    if (b && std::find(touchedBrushes.begin(), touchedBrushes.end(), b) ==
                 touchedBrushes.end()) {
      touchedBrushes.push_back(b);
    }
  };
  if (!ctx.eraseMode || !sourceBrush || sourceBrush == &targetBrush) {
    trackBrush(&targetBrush);
  }
  if (sourceBrush) {
    trackBrush(sourceBrush);
  }

  for (const auto &pos : targets) {
    auto *tile = scratch.getTile(pos);
    if (!tile) {
      continue;
    }
    if (ctx.eraseMode) {
      if (sourceBrush) {
        sourceBrush->eraseFromTile(*tile);
      } else {
        // Masked erase: remove any brush of this surface type (bounded).
        while (const auto *existing =
                   findBrushOnTile<BrushT>(tile, *ctx.registry)) {
          const size_t beforeCount = tile->getItemCount();
          trackBrush(existing);
          existing->eraseFromTile(*tile);
          if (tile->getItemCount() == beforeCount) {
            break;
          }
        }
      }
    } else {
      if (swappingSource && sourceBrush) {
        sourceBrush->eraseFromTile(*tile);
      } else if (out.selectionMasked) {
        while (const auto *existing =
                   findBrushOnTile<BrushT>(tile, *ctx.registry)) {
          if (existing == &targetBrush) {
            break;
          }
          const size_t beforeCount = tile->getItemCount();
          trackBrush(existing);
          existing->eraseFromTile(*tile);
          if (tile->getItemCount() == beforeCount) {
            break;
          }
        }
      }
      if constexpr (std::is_same_v<BrushT, ::MapEditor::Brushes::CarpetBrush>) {
        targetBrush.placeCenterTile(*tile, drawCtx);
      } else {
        targetBrush.placeAloneTile(*tile, drawCtx);
      }
    }
  }

  if (ctx.autoBorder) {
    for (const auto &pos : rebuildHalo) {
      if (scratch.getTile(pos)) {
        for (const auto *b : touchedBrushes) {
          b->rebuildTile(scratch, pos, &rng);
        }
      }
    }
  }

  for (const auto &pos : rebuildHalo) {
    const auto *before = ctx.map->getTile(pos);
    const auto *after = scratch.getTile(pos);
    const bool differs =
        (before == nullptr) != (after == nullptr) ||
        (before && after && !before->hasSameState(after));
    if (differs) {
      out.diffs.push_back(
          {.position = pos, .after = after ? after->clone() : nullptr});
    }
  }

  out.affectedPositions = std::move(targets);
  out.valid = !out.diffs.empty();
  if (out.valid && out.capped) {
    out.capWarning =
        "Surface fill stopped at the safety limit (2,048 tiles / 128-tile radius).";
  }
  return out;
}

} // namespace

const ::MapEditor::Brushes::IBrush *resolveTopSurfaceBrush(
    const Domain::Tile *tile,
    const ::MapEditor::Brushes::BrushRegistry &registry,
    ::MapEditor::Brushes::BrushType brushType) {
  if (brushType == ::MapEditor::Brushes::BrushType::Carpet) {
    return findBrushOnTile<::MapEditor::Brushes::CarpetBrush>(tile, registry);
  }
  if (brushType == ::MapEditor::Brushes::BrushType::Table) {
    return findBrushOnTile<::MapEditor::Brushes::TableBrush>(tile, registry);
  }
  return nullptr;
}

bool CarpetTableFillStrategy::supports(
    const ::MapEditor::Brushes::IBrush &brush) const noexcept {
  const auto type = brush.getType();
  return type == ::MapEditor::Brushes::BrushType::Carpet ||
         type == ::MapEditor::Brushes::BrushType::Table;
}

FillPlan CarpetTableFillStrategy::plan(
    const FillContext &ctx, const Domain::Position &cursorPos,
    std::span<const Domain::Position> selectionMask) const {
  if (!ctx.map || !ctx.brush || !ctx.registry) {
    return {};
  }
  if (const auto *carpet =
          dynamic_cast<const ::MapEditor::Brushes::CarpetBrush *>(ctx.brush)) {
    return planAlignedSurface(ctx, *carpet, cursorPos, selectionMask);
  }
  if (const auto *table =
          dynamic_cast<const ::MapEditor::Brushes::TableBrush *>(ctx.brush)) {
    return planAlignedSurface(ctx, *table, cursorPos, selectionMask);
  }
  return {};
}

FillApplyResult CarpetTableFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext & /*ctx*/, const FillPlan &plan) const {
  return applyTileDiffFillPlan(map, history,
                               "Bucket: " + plan.targetBrushName, plan);
}

FillApplyResult CarpetTableFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext & /*ctx*/, FillPlan &&plan) const {
  const std::string opName = "Bucket: " + plan.targetBrushName;
  return applyTileDiffFillPlan(map, history, opName, std::move(plan));
}

bool WallDecorationFillStrategy::supports(
    const ::MapEditor::Brushes::IBrush &brush) const noexcept {
  return brush.getType() == ::MapEditor::Brushes::BrushType::WallDecoration;
}

FillPlan WallDecorationFillStrategy::plan(
    const FillContext &ctx, const Domain::Position &cursorPos,
    std::span<const Domain::Position> selectionMask) const {
  FillPlan out;
  out.eraseMode = ctx.eraseMode;
  if (!ctx.map || !ctx.brush || !ctx.registry) {
    return out;
  }
  const auto *decoBrush =
      dynamic_cast<const ::MapEditor::Brushes::WallDecorationBrush *>(ctx.brush);
  if (!decoBrush) {
    return out;
  }
  out.targetBrushName = decoBrush->getName();

  std::vector<Domain::Position> targets;
  if (!selectionMask.empty()) {
    out.selectionMasked = true;
    const auto normalized = normalizeSelectionMask(selectionMask);
    if (!isCursorInsideSelectionMask(cursorPos, normalized)) {
      return out;
    }
    for (const auto &p : normalized) {
      if (!withinMapBounds(*ctx.map, p.x, p.y, p.z)) {
        continue;
      }
      const auto *tile = ctx.map->getTile(p);
      if (!tile || !tileHasBaseWall(*tile, ctx.registry)) {
        continue;
      }
      if (targets.size() >= kMaxDecoFillTiles) {
        out.capped = true;
        break;
      }
      targets.push_back(p);
    }
  } else {
    targets = collectConnectedWallTiles(*ctx.map, ctx.registry, cursorPos,
                                        kMaxDecoFillTiles, kMaxDecoRadius,
                                        &out.capped);
  }

  if (targets.empty()) {
    return out;
  }

  uint32_t baseSeed = ctx.seed != 0u ? ctx.seed : Utils::kFnvOffsetBasis;
  Utils::mixSeed(baseSeed, decoBrush->getName());
  ::MapEditor::Brushes::DrawContext drawCtx;
  drawCtx.brushRegistry = ctx.registry;
  drawCtx.brushSettings = const_cast<BrushSettingsService *>(ctx.brushSettings);
  drawCtx.clientData = ctx.clientData;
  drawCtx.ownerBrushId = ctx.registry->getBrushId(decoBrush);

  for (const auto &pos : targets) {
    const auto *before = ctx.map->getTile(pos);
    if (!before) {
      continue;
    }
    uint32_t tileSeed = baseSeed;
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(pos.x));
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(pos.y));
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(pos.z));
    std::mt19937 tileRng(tileSeed);
    drawCtx.rng = &tileRng;

    auto after = before->clone();
    const bool changed = ctx.eraseMode ? decoBrush->removeFromTile(*after)
                                       : decoBrush->applyToTile(*after, drawCtx);
    if (changed && !before->hasSameState(after.get())) {
      out.diffs.push_back({.position = pos, .after = std::move(after)});
      out.affectedPositions.push_back(pos);
    }
  }

  out.valid = !out.diffs.empty();
  if (out.valid && out.capped) {
    out.capWarning =
        "Wall decoration fill stopped at the safety limit (4,096 tiles / 256-tile radius).";
  }
  return out;
}

FillApplyResult WallDecorationFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext & /*ctx*/, const FillPlan &plan) const {
  return applyTileDiffFillPlan(map, history,
                               "Wall Deco Fill: " + plan.targetBrushName, plan);
}

FillApplyResult WallDecorationFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext & /*ctx*/, FillPlan &&plan) const {
  const std::string opName = "Wall Deco Fill: " + plan.targetBrushName;
  return applyTileDiffFillPlan(map, history, opName, std::move(plan));
}

} // namespace MapEditor::Services::Map::Fill
