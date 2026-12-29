#include "WallHollowStroke.h"

#include "Brushes/Core/BrushCast.h"
#include "Brushes/StrokeFootprintRasterizer.h"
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

[[nodiscard]] bool tilesMatchState(const Domain::Tile *a,
                                   const Domain::Tile *b) noexcept {
  if (a == b) return true;
  if (!a || !b) return false;
  return a->hasSameState(b);
}

} // namespace

std::vector<Domain::Position>
computeOuterBoundary8(std::span<const Domain::Position> filledPositions) {
  if (filledPositions.empty()) return {};

  Domain::ChunkTileMask filled;
  for (const auto &p : filledPositions) {
    (void)filled.set(p);
  }
  Domain::ChunkTileMask interior;
  filled.erode3x3(interior);

  std::vector<Domain::Position> boundary;
  filled.extractFresh(interior, boundary);
  std::sort(boundary.begin(), boundary.end());
  return boundary;
}

std::vector<Domain::Position> computeOuterBoundary8FromOffsets(
    const Domain::Position &center,
    std::span<const std::pair<int, int>> offsets) {
  if (offsets.empty()) return {center};
  std::vector<Domain::Position> filled;
  filled.reserve(offsets.size());
  for (const auto &[dx, dy] : offsets) {
    filled.emplace_back(center.x + dx, center.y + dy, center.z);
  }
  auto boundary = computeOuterBoundary8(filled);
  if (boundary.empty()) boundary.push_back(center);
  return boundary;
}

WallHollowBoundaryDiff
diffWallHollowBoundary(const Domain::ChunkTileMask &activeBoundary,
                       const Domain::ChunkTileMask &newBoundary) {
  WallHollowBoundaryDiff diff;
  newBoundary.extractFresh(activeBoundary, diff.added);
  activeBoundary.extractFresh(newBoundary, diff.removed);
  return diff;
}

void WallHollowUnionStroke::reset() noexcept {
  filledUnion_.clear();
  activeBoundary_.clear();
  placedBoundary_.clear();
  interiorScratch_.clear();
  newBoundaryScratch_.clear();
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

  const bool unionChanged = StrokeFootprintRasterizer::stampConvexLine(
      ctx.settings->getCachedRowSpans(false), linePositions, filledUnion_);
  if (!unionChanged) {
    return true;
  }

  filledUnion_.erode3x3(interiorScratch_);
  filledUnion_.extractFreshMask(interiorScratch_, newBoundaryScratch_);
  const auto diff = diffWallHollowBoundary(activeBoundary_, newBoundaryScratch_);
  if (diff.removed.empty() && diff.added.empty()) {
    return true;
  }

  bool removedAny = false;
  for (const auto &p : diff.removed) {
    const bool wasPlaced = placedBoundary_.clear(p);
    const auto *prePtr = preStrokeTiles_.find(p.pack());
    const Domain::Tile *preTile = prePtr ? prePtr->get() : nullptr;
    const Domain::Tile *cur = ctx.map->getTile(p);
    const bool differsFromPreStroke =
        (prePtr != nullptr) && !tilesMatchState(cur, preTile);
    if (!wasPlaced && !differsFromPreStroke) {
      continue;
    }
    ctx.history->recordTileAndNeighborsBefore(ctx.map, p);
    if (!preTile) {
      ctx.map->removeTile(p);
    } else {
      ctx.map->setTile(p, preTile->clone());
    }
    removedAny = true;
  }

  for (const auto &p : diff.added) {
    ctx.history->recordTileAndNeighborsBefore(ctx.map, p);
    const uint64_t pk = p.pack();
    if (!preStrokeTiles_.contains(pk)) {
      const auto *existing = ctx.map->getTile(p);
      preStrokeTiles_.tryEmplace(pk, existing ? existing->clone() : nullptr);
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
        (void)placedBoundary_.set(p);
        placedAny = true;
      }
    } else {
      auto tempTile = std::make_unique<Domain::Tile>(p);
      if (wallBrush->placeWallTile(*tempTile, drawCtx).changed) {
        ctx.map->setTile(p, std::move(tempTile));
        (void)placedBoundary_.set(p);
        placedAny = true;
      }
    }
  }
  drawCtx.rng = &rng;

  std::swap(activeBoundary_, newBoundaryScratch_);
  if (!removedAny && !placedAny) {
    return true;
  }

  std::vector<Domain::Position> affected;
  affected.reserve((diff.removed.size() + diff.added.size()) * 9u);
  for (const auto &p : diff.removed) append3x3(p, affected);
  for (const auto &p : diff.added) append3x3(p, affected);
  std::sort(affected.begin(), affected.end());
  affected.erase(std::unique(affected.begin(), affected.end()), affected.end());

  if ((!ctx.settings || ctx.settings->getAutoBorder()) && !affected.empty()) {
    for (const auto &ap : affected) {
      const uint64_t pk = ap.pack();
      if (!preStrokeTiles_.contains(pk)) {
        const auto *existing = ctx.map->getTile(ap);
        preStrokeTiles_.tryEmplace(pk, existing ? existing->clone() : nullptr);
      }
    }
    wallBrush->rebuildTiles(*ctx.map, affected, &rng);
  }

  outPlacedBoundary.clear();
  outPlacedBoundary.reserve(placedBoundary_.tileCount());
  placedBoundary_.forEachPosition(
      [&outPlacedBoundary](const Domain::Position &p) {
        outPlacedBoundary.push_back(p);
      });
  ctx.map->markChanged();

  // Separate tiles that fully reverted to their pre-stroke state so the active
  // stroke tracker drops them cleanly without needing eager full-tile diffing.
  std::vector<Domain::Position> reverted;
  std::vector<Domain::Position> mutated;
  mutated.reserve(affected.size());
  for (const auto &ap : affected) {
    const auto *prePtr = preStrokeTiles_.find(ap.pack());
    if (prePtr && tilesMatchState(ctx.map->getTile(ap), prePtr->get())) {
      reverted.push_back(ap);
    } else {
      mutated.push_back(ap);
    }
  }

  if (ctx.onTilesReverted && !reverted.empty()) {
    ctx.onTilesReverted(reverted);
  }
  if (ctx.onTilesMutated && !mutated.empty()) {
    ctx.onTilesMutated(mutated);
  }
  return true;
}

} // namespace MapEditor::Brushes
