#include "WallHollowStroke.h"
#include "BrushController.h"
#include "BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/PreviewService.h"
#include "Types/WallBrush.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <cstdint>
#include <memory>
#include <random>
#include <unordered_map>

namespace MapEditor::Brushes {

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
            if (dx == 0 && dy == 0) {
              continue;
            }
            if (!hasTile(x + dx, y + dy)) {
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
        if (dx == 0 && dy == 0) {
          continue;
        }
        if (!filledSet.contains(Domain::Position{p.x + dx, p.y + dy, p.z})) {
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

struct BrushController::WallHollowStrokeState {
  WallHollowPosSet filledUnion;
  WallHollowPosSet activeBoundary;
  WallHollowPosSet placedBoundary;
  std::unordered_map<Domain::Position, std::unique_ptr<Domain::Tile>,
                     WallHollowPositionHash>
      preStrokeTiles;
};

void BrushController::WallHollowStrokeDeleter::operator()(
    WallHollowStrokeState *ptr) const noexcept {
  delete ptr;
}

void BrushController::resetWallHollowStrokeState() {
  wallHollowStroke_.reset();
}

bool BrushController::continueWallHollowUnionStroke(
    const std::vector<Domain::Position> &linePositions,
    const Domain::Position &pos) {
  if (!map_ || !historyManager_ || !currentBrush_ || !brushSettingsService_) {
    return false;
  }
  const auto *wallBrush = dynamic_cast<const WallBrush *>(currentBrush_);
  if (!wallBrush || wallBrush->getType() != BrushType::Wall) {
    return false;
  }

  if (!wallHollowStroke_) {
    wallHollowStroke_.reset(new WallHollowStrokeState());
  }
  auto &state = *wallHollowStroke_;

  // Expand full filled brush footprints along the drag line into the union.
  bool unionChanged = false;
  for (const auto &linePos : linePositions) {
    for (const auto &fp : brushSettingsService_->getBrushPositions(linePos, false)) {
      if (state.filledUnion.insert(fp).second) {
        unionChanged = true;
      }
    }
  }
  if (!unionChanged) {
    lastStrokePos_ = pos;
    return true;
  }

  std::vector<Domain::Position> filledVec;
  filledVec.reserve(state.filledUnion.size());
  for (const auto &p : state.filledUnion) {
    filledVec.push_back(p);
  }
  const auto newBoundary = computeOuterBoundary8(filledVec);
  const auto diff = diffWallHollowBoundary(state.activeBoundary, newBoundary);
  if (diff.removed.empty() && diff.added.empty()) {
    lastStrokePos_ = pos;
    return true;
  }

  // Restore only interior tiles that were placed or mutated by this stroke.
  bool removedAny = false;
  for (const auto &p : diff.removed) {
    const bool wasPlaced = (state.placedBoundary.erase(p) > 0);
    const auto it = state.preStrokeTiles.find(p);
    const Domain::Tile *cur = map_->getTile(p);
    const bool differsFromPreStroke =
        (it != state.preStrokeTiles.end()) &&
        ((cur == nullptr) != (it->second == nullptr) ||
         (cur && it->second && !cur->hasSameState(it->second.get())));
    if (!wasPlaced && !differsFromPreStroke) {
      continue;
    }
    historyManager_->recordTileAndNeighborsBefore(map_, p);
    if (it == state.preStrokeTiles.end() || !it->second) {
      map_->removeTile(p);
    } else {
      map_->setTile(p, it->second->clone());
    }
    removedAny = true;
  }

  for (const auto &p : diff.added) {
    historyManager_->recordTileAndNeighborsBefore(map_, p);
    if (!state.preStrokeTiles.contains(p)) {
      const auto *existing = map_->getTile(p);
      state.preStrokeTiles.emplace(p, existing ? existing->clone() : nullptr);
    }
  }

  uint32_t seed =
      (previewService_ && previewService_->getCurrentSeed().has_value())
          ? *previewService_->getCurrentSeed()
          : Utils::kFnvOffsetBasis;
  Utils::mixSeed(seed, wallBrush->getName());
  Utils::mixSeed(seed, static_cast<uint32_t>(wallBrush->getType()));
  Utils::mixSeed(seed, strokeModifiers_);
  std::mt19937 rng(seed);

  auto ctx = createDrawContext(strokeModifiers_, false);
  ctx.rng = &rng;
  ctx.isDragging = true;

  // Place walls on newly exposed outer boundary tiles.
  bool placedAny = false;
  for (const auto &p : diff.added) {
    uint32_t tileSeed = seed;
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(p.x));
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(p.y));
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(p.z));
    std::mt19937 tileRng(tileSeed);
    ctx.rng = &tileRng;
    if (auto *existingTile = map_->getTile(p)) {
      if (wallBrush->placeWallTile(*existingTile, ctx).changed) {
        state.placedBoundary.insert(p);
        placedAny = true;
      }
    } else {
      auto tempTile = std::make_unique<Domain::Tile>(p);
      if (wallBrush->placeWallTile(*tempTile, ctx).changed) {
        map_->setTile(p, std::move(tempTile));
        state.placedBoundary.insert(p);
        placedAny = true;
      }
    }
  }
  ctx.rng = &rng;

  if (!removedAny && !placedAny) {
    state.activeBoundary.clear();
    state.activeBoundary.reserve(newBoundary.size());
    for (const auto &p : newBoundary) {
      state.activeBoundary.insert(p);
    }
    lastStrokePos_ = pos;
    return true;
  }

  const bool autoBorder =
      !brushSettingsService_ || brushSettingsService_->getAutoBorder();
  std::vector<Domain::Position> affected;
  affected.reserve((diff.removed.size() + diff.added.size()) * 9);
  for (const auto &p : diff.removed) {
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        affected.emplace_back(p.x + dx, p.y + dy, p.z);
      }
    }
  }
  for (const auto &p : diff.added) {
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        affected.emplace_back(p.x + dx, p.y + dy, p.z);
      }
    }
  }
  std::sort(affected.begin(), affected.end());
  affected.erase(std::unique(affected.begin(), affected.end()), affected.end());

  if (autoBorder && !affected.empty()) {
    for (const auto &ap : affected) {
      if (!state.preStrokeTiles.contains(ap)) {
        const auto *existing = map_->getTile(ap);
        state.preStrokeTiles.emplace(ap, existing ? existing->clone() : nullptr);
      }
    }
    wallBrush->rebuildTiles(*map_, affected, &rng);
  }

  state.activeBoundary.clear();
  state.activeBoundary.reserve(newBoundary.size());
  for (const auto &p : newBoundary) {
    state.activeBoundary.insert(p);
  }
  paintedPositions_.clear();
  paintedPositions_.reserve(state.placedBoundary.size());
  for (const auto &p : state.placedBoundary) {
    paintedPositions_.insert(std::make_tuple(p.x, p.y, p.z));
  }

  map_->markChanged();
  notifyTilesMutated(affected);
  lastStrokePos_ = pos;
  return true;
}

} // namespace MapEditor::Brushes
