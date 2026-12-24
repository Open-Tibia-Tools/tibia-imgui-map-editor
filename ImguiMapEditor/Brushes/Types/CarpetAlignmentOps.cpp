#include "CarpetBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Helpers/AlignedBrushHelpers.h"
#include "Brushes/Helpers/AlignedRunHelpers.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor::Brushes {

namespace {

void rebuildAroundWithForeign(const CarpetBrush &self,
                              const BrushRegistry &registry,
                              Domain::ChunkedMap &map,
                              const Domain::Position &center,
                              const DrawContext *ctx) {
  std::mt19937 *rng = ctx ? ctx->rng : nullptr;

  std::vector<Domain::Position> baseSeeds;
  baseSeeds.reserve(9);
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      baseSeeds.emplace_back(center.x + dx, center.y + dy, center.z);
    }
  }

  std::vector<Domain::Position> affected = baseSeeds;
  expandCarpetStraightRunsForTiles(map, &registry, baseSeeds, &self, true,
                                   affected);

  std::vector<const CarpetBrush *> carpets;
  for (const auto &pos : affected) {
    const auto *tile = map.getTile(pos);
    if (!tile) {
      continue;
    }
    carpets.clear();
    carpets.push_back(&self);
    Helpers::collectAlignedBrushesOnTile<CarpetBrush>(
        *tile, registry, BrushType::Carpet, &self, carpets);
    for (const auto *cb : carpets) {
      cb->rebuildTile(map, pos, rng, ctx);
    }
  }
}

} // namespace

void expandCarpetStraightRunsForTiles(
    const Domain::ChunkedMap &map, const BrushRegistry *registry,
    std::span<const Domain::Position> seedPositions,
    const CarpetBrush *primaryBrush, bool includeForeignOnSeeds,
    std::vector<Domain::Position> &affected) {
  Helpers::expandStraightRunsForAlignedBrushes<CarpetBrush>(
      map, registry, BrushType::Carpet, seedPositions, primaryBrush,
      includeForeignOnSeeds, affected);
}

void CarpetBrush::expandStraightRunAffected(
    const Domain::ChunkedMap &map,
    std::vector<Domain::Position> &affected) const {
  Helpers::expandStraightRunPositions(
      affected,
      [this, &map](const Domain::Position &p) {
        return tileHasBrush(map.getTile(p));
      },
      [this, &map](const Domain::Position &p) {
        return Helpers::computeOwnedNeighborMask(map, *this, p);
      });
}

void CarpetBrush::rebuildAround(Domain::ChunkedMap &map,
                                const Domain::Position &center,
                                const DrawContext *ctx) const {
  if (ctx != nullptr && isEffectiveStackMode(*ctx)) {
    return;
  }
  rebuildAroundWithForeign(*this, registry_, map, center, ctx);
}

std::vector<CarpetBrush::PlannedItem>
CarpetBrush::planTile(const Domain::ChunkedMap &map,
                      const Domain::Position &pos, std::mt19937 *rng,
                      const DrawContext *ctx) const {
  const auto *tile = map.getTile(pos);
  if (!tile || !tileHasBrush(tile)) {
    return {};
  }

  std::mt19937 *activeRng = rng ? rng : (ctx ? ctx->rng : nullptr);
  const auto neighborMask =
      Helpers::computeOwnedNeighborMask(map, *this, pos);
  const auto types = Helpers::resolveAlignedEdgeTypes(
      neighborMask, pos,
      [this, &map](const Domain::Position &p) -> std::optional<uint8_t> {
        if (!tileHasBrush(map.getTile(p))) {
          return std::nullopt;
        }
        return static_cast<uint8_t>(
            Helpers::computeOwnedNeighborMask(map, *this, p));
      });

  std::vector<PlannedItem> plan;
  plan.reserve(types.size());
  for (const auto edge : types) {
    const uint16_t id = selectItem(edge, activeRng);
    if (id == 0) {
      continue;
    }
    plan.push_back(PlannedItem{.itemId = id, .alignment = edge});
  }

  // RME's fallback: if the lookup produced nothing useful, default to a
  // center item (or first non-empty slot) so the tile is never wiped.
  if (plan.empty()) {
    const uint16_t fallbackId =
        selectItemWithFallback(EdgeType::Center, activeRng);
    if (fallbackId != 0) {
      plan.push_back(
          PlannedItem{.itemId = fallbackId, .alignment = EdgeType::Center});
    }
  }

  return plan;
}

void CarpetBrush::applyTilePlan(Domain::Tile &tile,
                                const std::vector<PlannedItem> &plan) const {
  Helpers::applyAlignedTilePlan(tile, *this, registry_, plan,
                                Helpers::AlignedInsertLayer::Carpet,
                                /*eraseWhenEmpty=*/false,
                                /*requireOwnerMatch=*/false);
}

void CarpetBrush::rebuildTile(Domain::ChunkedMap &map,
                              const Domain::Position &pos, std::mt19937 *rng,
                              const DrawContext *ctx) const {
  auto *tile = map.getTile(pos);
  if (!tile || !tileHasBrush(tile)) {
    return;
  }

  applyTilePlan(*tile, planTile(map, pos, rng, ctx));
}

void CarpetBrush::rebuildStackedTile(
    Domain::ChunkedMap &map, const Domain::Position &pos,
    std::span<const Domain::Position> sortedScope, std::mt19937 *rng,
    const DrawContext *ctx) const {
  auto *tile = map.getTile(pos);
  if (!tile) {
    return;
  }

  Domain::Item *topOwned = nullptr;
  const auto &items = tile->getItems();
  for (size_t i = items.size(); i > 0; --i) {
    if (items[i - 1] && ownsItem(items[i - 1].get())) {
      topOwned = items[i - 1].get();
      break;
    }
  }
  if (!topOwned) {
    return;
  }

  auto inScope = [&sortedScope](const Domain::Position &p) -> bool {
    return std::binary_search(sortedScope.begin(), sortedScope.end(), p);
  };
  auto computeScopeMask =
      [&inScope](const Domain::Position &p) -> TileNeighbor {
    TileNeighbor mask = TileNeighbor::None;
    for (const auto &[dx, dy, bit] : Helpers::kAlignedNeighborOffsets) {
      if (inScope(Domain::Position{p.x + dx, p.y + dy, p.z})) {
        mask |= bit;
      }
    }
    return mask;
  };

  const TileNeighbor neighborMask = computeScopeMask(pos);
  const auto types = Helpers::resolveAlignedEdgeTypes(
      neighborMask, pos,
      [&inScope, &computeScopeMask](
          const Domain::Position &p) -> std::optional<uint8_t> {
        if (!inScope(p)) {
          return std::nullopt;
        }
        return static_cast<uint8_t>(computeScopeMask(p));
      });

  std::mt19937 *activeRng = rng ? rng : (ctx ? ctx->rng : nullptr);
  uint16_t targetId = 0;
  for (const auto edge : types) {
    if (const uint16_t id = selectItem(edge, activeRng); id != 0) {
      targetId = id;
      break;
    }
  }
  if (targetId == 0) {
    targetId = selectItemWithFallback(EdgeType::Center, activeRng);
  }
  if (targetId == 0 || topOwned->getServerId() == targetId) {
    return;
  }

  const BrushId ownerBrushId =
      (ctx && ctx->ownerBrushId != InvalidBrushId)
          ? ctx->ownerBrushId
          : registry_.getBrushId(this);
  Helpers::updateItemVisualsKeepingOrder(
      *tile, topOwned, registry_, targetId, ownerBrushId,
      Helpers::AlignedInsertLayer::Carpet);
}

} // namespace MapEditor::Brushes
