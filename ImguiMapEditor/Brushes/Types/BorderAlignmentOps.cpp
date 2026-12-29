#include "BorderBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Helpers/AlignedBrushHelpers.h"
#include "Brushes/Helpers/AlignedRunHelpers.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace MapEditor::Brushes {

void expandBorderStraightRunsForTiles(
    const Domain::ChunkedMap &map, const BrushRegistry *registry,
    std::span<const Domain::Position> seedPositions,
    const BorderBrush *primaryBrush, bool includeForeignOnSeeds,
    std::vector<Domain::Position> &affected) {
  Helpers::expandStraightRunsForAlignedBrushes<BorderBrush>(
      map, registry, BrushType::Border, seedPositions, primaryBrush,
      includeForeignOnSeeds, affected);
}

void BorderBrush::expandStraightRunAffected(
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

bool BorderBrush::isHollowInteriorMask(TileNeighbor neighborMask) noexcept {
  constexpr uint8_t kCardinals =
      static_cast<uint8_t>(TileNeighbor::North) |
      static_cast<uint8_t>(TileNeighbor::East) |
      static_cast<uint8_t>(TileNeighbor::South) |
      static_cast<uint8_t>(TileNeighbor::West);
  const uint8_t bits = static_cast<uint8_t>(neighborMask);
  if ((bits & kCardinals) != kCardinals) {
    return false;
  }
  const int missingDiag =
      ((bits & static_cast<uint8_t>(TileNeighbor::Northwest)) == 0u ? 1 : 0) +
      ((bits & static_cast<uint8_t>(TileNeighbor::Northeast)) == 0u ? 1 : 0) +
      ((bits & static_cast<uint8_t>(TileNeighbor::Southwest)) == 0u ? 1 : 0) +
      ((bits & static_cast<uint8_t>(TileNeighbor::Southeast)) == 0u ? 1 : 0);
  return missingDiag != 1;
}

bool BorderBrush::hasPresenceAt(
    const Domain::ChunkedMap &map, const Domain::Position &pos,
    std::span<const Domain::Position> sortedVirtualPresence) const {
  return tileHasBrush(map.getTile(pos)) ||
         (!sortedVirtualPresence.empty() &&
          std::binary_search(sortedVirtualPresence.begin(),
                             sortedVirtualPresence.end(), pos));
}

TileNeighbor BorderBrush::computeNeighborMask(
    const Domain::ChunkedMap &map, const Domain::Position &pos,
    std::span<const Domain::Position> sortedVirtualPresence) const {
  uint8_t mask = 0u;
  for (const auto &[dx, dy, bit] : Helpers::kAlignedNeighborOffsets) {
    if (hasPresenceAt(map, Domain::Position{pos.x + dx, pos.y + dy, pos.z},
                      sortedVirtualPresence)) {
      mask |= static_cast<uint8_t>(bit);
    }
  }
  return static_cast<TileNeighbor>(mask);
}

bool BorderBrush::isHollowAt(
    const Domain::ChunkedMap &map, const Domain::Position &pos,
    std::span<const Domain::Position> sortedVirtualPresence) const {
  assert(std::is_sorted(sortedVirtualPresence.begin(),
                        sortedVirtualPresence.end()));
  return isHollowInteriorMask(
      computeNeighborMask(map, pos, sortedVirtualPresence));
}

void BorderBrush::rebuildAround(Domain::ChunkedMap &map,
                                const Domain::Position &center,
                                const DrawContext *ctx) const {
  std::mt19937 *rng = ctx ? ctx->rng : nullptr;
  const bool includeForeign = (ctx != nullptr && isReplaceMode(*ctx));

  std::vector<Domain::Position> baseSeeds;
  baseSeeds.reserve(9);
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      baseSeeds.emplace_back(center.x + dx, center.y + dy, center.z);
    }
  }

  std::vector<Domain::Position> affected = baseSeeds;
  expandBorderStraightRunsForTiles(map, &registry_, baseSeeds, this,
                                   includeForeign, affected);

  std::vector<const BorderBrush *> borders;
  borders.push_back(this);
  if (includeForeign) {
    for (const auto &pos : affected) {
      if (const auto *tile = map.getTile(pos)) {
        Helpers::collectAlignedBrushesOnTile<BorderBrush>(
            *tile, registry_, BrushType::Border, this, borders);
      }
    }
  }
  for (const auto *bb : borders) {
    bb->rebuildTilesSimultaneous(map, affected, rng, ctx);
  }
}

std::vector<BorderBrush::PlannedItem> BorderBrush::planTile(
    const Domain::ChunkedMap &map, const Domain::Position &pos,
    std::mt19937 *rng, const DrawContext *ctx,
    std::span<const Domain::Position> sortedVirtualPresence) const {
  const auto *tile = map.getTile(pos);
  if (!tile || !tileHasBrush(tile)) {
    return {};
  }

  std::mt19937 *activeRng = rng ? rng : (ctx ? ctx->rng : nullptr);
  const auto neighborMask =
      computeNeighborMask(map, pos, sortedVirtualPresence);
  if (isHollowInteriorMask(neighborMask)) {
    return {};
  }

  const auto types = Helpers::resolveAlignedEdgeTypes(
      neighborMask, pos,
      [this, &map, sortedVirtualPresence](
          const Domain::Position &p) -> std::optional<uint8_t> {
        if (!hasPresenceAt(map, p, sortedVirtualPresence)) {
          return std::nullopt;
        }
        return static_cast<uint8_t>(
            computeNeighborMask(map, p, sortedVirtualPresence));
      });

  const bool invert = (ctx != nullptr) && isInvertEdgesActive(*ctx);
  std::vector<PlannedItem> plan;
  plan.reserve(types.size());
  for (const auto rawEdge : types) {
    const EdgeType lookupEdge = invert ? invertEdge(rawEdge) : rawEdge;
    const uint16_t id = selectItem(lookupEdge, activeRng);
    if (id == 0) {
      continue;
    }
    plan.push_back(PlannedItem{.itemId = id, .alignment = lookupEdge});
  }

  if (plan.empty()) {
    const uint16_t fallbackId = selectSeedItem(ctx, activeRng);
    if (fallbackId != 0) {
      const EdgeType fallbackEdge =
          invert ? invertEdge(EdgeType::S) : EdgeType::S;
      plan.push_back(
          PlannedItem{.itemId = fallbackId, .alignment = fallbackEdge});
    }
  }

  return plan;
}

void BorderBrush::applyTilePlan(Domain::Tile &tile,
                                const std::vector<PlannedItem> &plan) const {
  Helpers::applyAlignedTilePlan(tile, *this, registry_, plan,
                                Helpers::AlignedInsertLayer::Border,
                                /*eraseWhenEmpty=*/true,
                                /*requireOwnerMatch=*/true);
}

void BorderBrush::rebuildTile(Domain::ChunkedMap &map,
                              const Domain::Position &pos, std::mt19937 *rng,
                              const DrawContext *ctx) const {
  auto *tile = map.getTile(pos);
  if (!tile || !tileHasBrush(tile)) {
    return;
  }

  applyTilePlan(*tile, planTile(map, pos, rng, ctx));
}

void BorderBrush::rebuildTilesSimultaneous(
    Domain::ChunkedMap &map, std::span<const Domain::Position> positions,
    std::mt19937 *rng, const DrawContext *ctx,
    std::span<const Domain::Position> sortedVirtualPresence,
    WorldTileSeedFn tileSeedFn, uint32_t worldSeedBase) const {
  assert(std::is_sorted(sortedVirtualPresence.begin(),
                        sortedVirtualPresence.end()));
  std::vector<std::pair<Domain::Position, std::vector<PlannedItem>>> planned;
  planned.reserve(positions.size());
  for (const auto &pos : positions) {
    const auto *tile = map.getTile(pos);
    if (!tile || !tileHasBrush(tile)) {
      continue;
    }
    if (tileSeedFn) {
      std::mt19937 tileRng(tileSeedFn(worldSeedBase, pos));
      planned.emplace_back(
          pos, planTile(map, pos, &tileRng, ctx, sortedVirtualPresence));
    } else {
      planned.emplace_back(
          pos, planTile(map, pos, rng, ctx, sortedVirtualPresence));
    }
  }
  for (const auto &[pos, plan] : planned) {
    if (auto *tile = map.getTile(pos)) {
      applyTilePlan(*tile, plan);
    }
  }
}

} // namespace MapEditor::Brushes
