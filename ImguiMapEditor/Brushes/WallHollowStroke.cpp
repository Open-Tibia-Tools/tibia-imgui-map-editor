#include "WallHollowStroke.h"

#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/PreviewService.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <random>
#include <utility>

namespace MapEditor::Brushes {

namespace {

void append3x3(const Domain::Position &p, std::vector<Domain::Position> &out) {
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      out.emplace_back(p.x + dx, p.y + dy, p.z);
    }
  }
}

} // namespace

std::vector<Domain::Position>
computeOuterBoundary8(std::span<const Domain::Position> filledPositions) {
  if (filledPositions.empty()) {
    return {};
  }

  int32_t minX = filledPositions.front().x;
  int32_t maxX = minX;
  int32_t minY = filledPositions.front().y;
  int32_t maxY = minY;
  const int16_t z = filledPositions.front().z;
  bool sameFloor = true;

  for (const auto &p : filledPositions) {
    minX = std::min(minX, p.x);
    maxX = std::max(maxX, p.x);
    minY = std::min(minY, p.y);
    maxY = std::max(maxY, p.y);
    if (p.z != z) {
      sameFloor = false;
    }
  }

  std::vector<Domain::Position> boundary;
  boundary.reserve(filledPositions.size());

  const int64_t spanX = static_cast<int64_t>(maxX) - minX + 1;
  const int64_t spanY = static_cast<int64_t>(maxY) - minY + 1;
  constexpr int64_t kDenseLimit = 1'048'576;

  if (sameFloor && spanX > 0 && spanY > 0 && spanX * spanY <= kDenseLimit) {
    const size_t w = static_cast<size_t>(spanX);
    const size_t h = static_cast<size_t>(spanY);
    std::vector<uint8_t> mask(w * h, 0u);
    for (const auto &p : filledPositions) {
      mask[static_cast<size_t>(p.y - minY) * w +
           static_cast<size_t>(p.x - minX)] = 1u;
    }
    auto hasTile = [&](int32_t x, int32_t y) noexcept -> bool {
      if (x < minX || x > maxX || y < minY || y > maxY) {
        return false;
      }
      return mask[static_cast<size_t>(y - minY) * w +
                  static_cast<size_t>(x - minX)] != 0u;
    };
    for (size_t iy = 0; iy < h; ++iy) {
      const int32_t y = minY + static_cast<int32_t>(iy);
      for (size_t ix = 0; ix < w; ++ix) {
        if (mask[iy * w + ix] == 0u) {
          continue;
        }
        const int32_t x = minX + static_cast<int32_t>(ix);
        bool isEdge = false;
        for (int dy = -1; dy <= 1 && !isEdge; ++dy) {
          for (int dx = -1; dx <= 1; ++dx) {
            if ((dx != 0 || dy != 0) && !hasTile(x + dx, y + dy)) {
              isEdge = true;
              break;
            }
          }
        }
        if (isEdge) {
          boundary.emplace_back(x, y, z);
        }
      }
    }
    std::sort(boundary.begin(), boundary.end());
    return boundary;
  }

  WallHollowPosSet filledSet;
  filledSet.reserve(filledPositions.size());
  for (const auto &p : filledPositions) {
    filledSet.insert(p);
  }
  for (const auto &p : filledSet) {
    bool isEdge = false;
    for (int dy = -1; dy <= 1 && !isEdge; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        if ((dx != 0 || dy != 0) &&
            !filledSet.contains(Domain::Position{p.x + dx, p.y + dy, p.z})) {
          isEdge = true;
          break;
        }
      }
    }
    if (isEdge) {
      boundary.push_back(p);
    }
  }
  std::sort(boundary.begin(), boundary.end());
  return boundary;
}

std::vector<Domain::Position> computeOuterBoundary8FromOffsets(
    const Domain::Position &center,
    std::span<const std::pair<int, int>> offsets) {
  if (offsets.empty()) {
    return {center};
  }
  std::vector<Domain::Position> filled;
  filled.reserve(offsets.size());
  for (const auto &[dx, dy] : offsets) {
    filled.emplace_back(center.x + dx, center.y + dy, center.z);
  }
  auto boundary = computeOuterBoundary8(filled);
  if (boundary.empty()) {
    boundary.push_back(center);
  }
  return boundary;
}

WallHollowBoundaryDiff
diffWallHollowBoundary(const WallHollowPosSet &activeBoundary,
                       std::span<const Domain::Position> newBoundary) {
  WallHollowBoundaryDiff diff;
  WallHollowPosSet newSet;
  newSet.reserve(newBoundary.size());
  for (const auto &p : newBoundary) {
    newSet.insert(p);
    if (!activeBoundary.contains(p)) {
      diff.added.push_back(p);
    }
  }
  for (const auto &p : activeBoundary) {
    if (!newSet.contains(p)) {
      diff.removed.push_back(p);
    }
  }
  return diff;
}

void WallHollowUnionStroke::reset() noexcept {
  filledUnion_.clear();
  activeBoundary_.clear();
  placedBoundary_.clear();
  preStrokeTiles_.clear();
}

bool WallHollowUnionStroke::continueStroke(
    const Context &ctx, std::span<const Domain::Position> linePositions,
    std::vector<Domain::Position> &outPlacedBoundary) {
  if (!ctx.map || !ctx.history || !ctx.activeBrush || !ctx.settings) {
    return false;
  }
  const auto *wallBrush = asBrush<WallBrush>(ctx.activeBrush);
  if (!wallBrush || wallBrush->getType() != BrushType::Wall) {
    return false;
  }

  bool unionChanged = false;
  for (const auto &linePos : linePositions) {
    for (const auto &fp : ctx.settings->getBrushPositions(linePos, false)) {
      if (filledUnion_.insert(fp).second) {
        unionChanged = true;
      }
    }
  }
  if (!unionChanged) {
    return true;
  }

  std::vector<Domain::Position> filledVec(filledUnion_.begin(),
                                          filledUnion_.end());
  const auto newBoundary = computeOuterBoundary8(filledVec);
  const auto diff = diffWallHollowBoundary(activeBoundary_, newBoundary);
  if (diff.removed.empty() && diff.added.empty()) {
    return true;
  }

  bool removedAny = false;
  for (const auto &p : diff.removed) {
    const bool wasPlaced = (placedBoundary_.erase(p) > 0);
    const auto it = preStrokeTiles_.find(p);
    const Domain::Tile *cur = ctx.map->getTile(p);
    const bool differsFromPreStroke =
        (it != preStrokeTiles_.end()) &&
        ((cur == nullptr) != (it->second == nullptr) ||
         (cur && it->second && !cur->hasSameState(it->second.get())));
    if (!wasPlaced && !differsFromPreStroke) {
      continue;
    }
    ctx.history->recordTileAndNeighborsBefore(ctx.map, p);
    if (it == preStrokeTiles_.end() || !it->second) {
      ctx.map->removeTile(p);
    } else {
      ctx.map->setTile(p, it->second->clone());
    }
    removedAny = true;
  }

  for (const auto &p : diff.added) {
    ctx.history->recordTileAndNeighborsBefore(ctx.map, p);
    if (!preStrokeTiles_.contains(p)) {
      const auto *existing = ctx.map->getTile(p);
      preStrokeTiles_.emplace(p, existing ? existing->clone() : nullptr);
    }
  }

  uint32_t seed =
      (ctx.previewService && ctx.previewService->getCurrentSeed().has_value())
          ? *ctx.previewService->getCurrentSeed()
          : Utils::kFnvOffsetBasis;
  Utils::mixSeed(seed, wallBrush->getName());
  Utils::mixSeed(seed, static_cast<uint32_t>(wallBrush->getType()));
  Utils::mixSeed(seed, ctx.strokeModifiers);
  std::mt19937 rng(seed);

  DrawContext drawCtx = ctx.drawContext;
  drawCtx.rng = &rng;
  drawCtx.isDragging = true;

  bool placedAny = false;
  for (const auto &p : diff.added) {
    uint32_t tileSeed = seed;
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(p.x));
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(p.y));
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(p.z));
    std::mt19937 tileRng(tileSeed);
    drawCtx.rng = &tileRng;
    if (auto *existingTile = ctx.map->getTile(p)) {
      if (wallBrush->placeWallTile(*existingTile, drawCtx).changed) {
        placedBoundary_.insert(p);
        placedAny = true;
      }
    } else {
      auto tempTile = std::make_unique<Domain::Tile>(p);
      if (wallBrush->placeWallTile(*tempTile, drawCtx).changed) {
        ctx.map->setTile(p, std::move(tempTile));
        placedBoundary_.insert(p);
        placedAny = true;
      }
    }
  }
  drawCtx.rng = &rng;

  activeBoundary_.clear();
  activeBoundary_.reserve(newBoundary.size());
  for (const auto &p : newBoundary) {
    activeBoundary_.insert(p);
  }
  if (!removedAny && !placedAny) {
    return true;
  }

  std::vector<Domain::Position> affected;
  affected.reserve((diff.removed.size() + diff.added.size()) * 9);
  for (const auto &p : diff.removed) {
    append3x3(p, affected);
  }
  for (const auto &p : diff.added) {
    append3x3(p, affected);
  }
  std::sort(affected.begin(), affected.end());
  affected.erase(std::unique(affected.begin(), affected.end()), affected.end());

  if ((!ctx.settings || ctx.settings->getAutoBorder()) && !affected.empty()) {
    for (const auto &ap : affected) {
      if (!preStrokeTiles_.contains(ap)) {
        const auto *existing = ctx.map->getTile(ap);
        preStrokeTiles_.emplace(ap, existing ? existing->clone() : nullptr);
      }
    }
    wallBrush->rebuildTiles(*ctx.map, affected, &rng);
  }

  outPlacedBoundary.assign(placedBoundary_.begin(), placedBoundary_.end());
  ctx.map->markChanged();
  if (ctx.onTilesMutated && !affected.empty()) {
    ctx.onTilesMutated(affected);
  }
  return true;
}

} // namespace MapEditor::Brushes
