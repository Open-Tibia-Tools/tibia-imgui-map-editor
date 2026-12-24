#include "CarpetBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Helpers/AlignedBrushHelpers.h"
#include "Brushes/Types/BrushUtils.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/Brushes/CarpetLookupService.h"
#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace MapEditor::Brushes {

namespace {

constexpr int32_t kMaxStraightRunWalkSteps = 64;

template <typename MaskFn>
void refineStraightRunEdgeTypes(std::vector<EdgeType> &types,
                                TileNeighbor neighborMask,
                                const Domain::Position &pos, MaskFn &&maskAt) {
  constexpr uint8_t NW = static_cast<uint8_t>(TileNeighbor::Northwest);
  constexpr uint8_t N = static_cast<uint8_t>(TileNeighbor::North);
  constexpr uint8_t NE = static_cast<uint8_t>(TileNeighbor::Northeast);
  constexpr uint8_t W = static_cast<uint8_t>(TileNeighbor::West);
  constexpr uint8_t E = static_cast<uint8_t>(TileNeighbor::East);
  constexpr uint8_t SW = static_cast<uint8_t>(TileNeighbor::Southwest);
  constexpr uint8_t S = static_cast<uint8_t>(TileNeighbor::South);
  constexpr uint8_t SE = static_cast<uint8_t>(TileNeighbor::Southeast);

  const uint8_t maskBits = static_cast<uint8_t>(neighborMask);
  auto walkEndpointMask = [&](int32_t dx, int32_t dy,
                              uint8_t runMask) -> uint8_t {
    for (int32_t step = 1; step <= kMaxStraightRunWalkSteps; ++step) {
      const Domain::Position p{pos.x + dx * step, pos.y + dy * step, pos.z};
      const auto optMask = maskAt(p);
      if (!optMask.has_value()) {
        return 0u;
      }
      if (*optMask != runMask) {
        return *optMask;
      }
    }
    return 0u;
  };

  if (maskBits == static_cast<uint8_t>(W | E)) {
    const uint8_t westMask =
        walkEndpointMask(-1, 0, static_cast<uint8_t>(W | E));
    const uint8_t eastMask =
        walkEndpointMask(1, 0, static_cast<uint8_t>(W | E));
    auto horizSide = [](uint8_t m) noexcept -> int {
      const bool hasN = (m & static_cast<uint8_t>(N | NW | NE)) != 0u;
      const bool hasS = (m & static_cast<uint8_t>(S | SW | SE)) != 0u;
      if (hasS && !hasN) {
        return 1;
      }
      if (hasN && !hasS) {
        return -1;
      }
      return 0;
    };
    const int ws = horizSide(westMask);
    const int es = horizSide(eastMask);
    if ((ws > 0 && es >= 0) || (es > 0 && ws >= 0)) {
      types = {EdgeType::S};
    } else if ((ws < 0 && es <= 0) || (es < 0 && ws <= 0)) {
      types = {EdgeType::N};
    }
  } else if (maskBits == static_cast<uint8_t>(N | S)) {
    const uint8_t northMask =
        walkEndpointMask(0, -1, static_cast<uint8_t>(N | S));
    const uint8_t southMask =
        walkEndpointMask(0, 1, static_cast<uint8_t>(N | S));
    auto vertSide = [](uint8_t m) noexcept -> int {
      const bool hasW = (m & static_cast<uint8_t>(W | NW | SW)) != 0u;
      const bool hasE = (m & static_cast<uint8_t>(E | NE | SE)) != 0u;
      if (hasE && !hasW) {
        return 1;
      }
      if (hasW && !hasE) {
        return -1;
      }
      return 0;
    };
    const int ns = vertSide(northMask);
    const int ss = vertSide(southMask);
    if ((ns > 0 && ss >= 0) || (ss > 0 && ns >= 0)) {
      types = {EdgeType::E};
    } else if ((ns < 0 && ss <= 0) || (ss < 0 && ns <= 0)) {
      types = {EdgeType::W};
    }
  }
}

template <typename MaskFn>
std::vector<EdgeType> resolveAlignedEdgeTypes(TileNeighbor neighborMask,
                                              const Domain::Position &pos,
                                              MaskFn &&maskAt) {
  const Services::Brushes::CarpetLookupService carpetLookupService;
  auto types = Services::Brushes::CarpetLookupService::unpack(
      carpetLookupService.getCarpetTypes(neighborMask));
  if (types.empty()) {
    types.push_back(EdgeType::Center);
  }
  refineStraightRunEdgeTypes(types, neighborMask, pos,
                             std::forward<MaskFn>(maskAt));
  return types;
}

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
  if (seedPositions.empty()) {
    return;
  }

  // Copy seeds up front so aliasing `seedPositions` with `affected` is safe.
  const std::vector<Domain::Position> seeds(seedPositions.begin(),
                                            seedPositions.end());
  std::vector<const CarpetBrush *> carpets;
  if (primaryBrush) {
    carpets.push_back(primaryBrush);
  }
  if (includeForeignOnSeeds && registry) {
    for (const auto &pos : seeds) {
      if (const auto *tile = map.getTile(pos)) {
        Helpers::collectAlignedBrushesOnTile<CarpetBrush>(
            *tile, *registry, BrushType::Carpet, primaryBrush, carpets);
      }
    }
  }
  if (carpets.empty()) {
    return;
  }

  const std::vector<Domain::Position> baseAffected =
      affected.empty() ? seeds : affected;
  for (const auto *cb : carpets) {
    auto expanded = baseAffected;
    cb->expandStraightRunAffected(map, expanded);
    affected.insert(affected.end(), expanded.begin(), expanded.end());
  }
  std::sort(affected.begin(), affected.end());
  affected.erase(std::unique(affected.begin(), affected.end()), affected.end());
}

void CarpetBrush::expandStraightRunAffected(
    const Domain::ChunkedMap &map,
    std::vector<Domain::Position> &affected) const {
  if (affected.empty()) {
    return;
  }
  constexpr uint8_t kHorizRunMask =
      static_cast<uint8_t>(TileNeighbor::West) |
      static_cast<uint8_t>(TileNeighbor::East);
  constexpr uint8_t kVertRunMask =
      static_cast<uint8_t>(TileNeighbor::North) |
      static_cast<uint8_t>(TileNeighbor::South);

  const std::vector<Domain::Position> seeds = affected;
  auto walk = [&](const Domain::Position &seed, int32_t dx, int32_t dy,
                  uint8_t runMask) {
    for (int32_t step = 1; step <= kMaxStraightRunWalkSteps; ++step) {
      const Domain::Position p{seed.x + dx * step, seed.y + dy * step, seed.z};
      if (!tileHasBrush(map.getTile(p))) {
        break;
      }
      const uint8_t mask = static_cast<uint8_t>(
          Helpers::computeOwnedNeighborMask(map, *this, p));
      if (mask != runMask) {
        break;
      }
      affected.push_back(p);
    }
  };

  for (const auto &seed : seeds) {
    walk(seed, -1, 0, kHorizRunMask);
    walk(seed, 1, 0, kHorizRunMask);
    walk(seed, 0, -1, kVertRunMask);
    walk(seed, 0, 1, kVertRunMask);
  }

  std::sort(affected.begin(), affected.end());
  affected.erase(std::unique(affected.begin(), affected.end()), affected.end());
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
  const auto types = resolveAlignedEdgeTypes(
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
  if (plan.empty()) {
    return;
  }
  auto ownedItems = Helpers::collectOwnedItems(tile, *this);
  const auto ownerBrushId = registry_.getBrushId(this);

  for (size_t i = 0; i < plan.size(); ++i) {
    if (i < ownedItems.size()) {
      if (ownedItems[i]->getServerId() == plan[i].itemId) {
        continue;
      }
      Helpers::updateItemVisualsKeepingOrder(
          tile, ownedItems[i], registry_, plan[i].itemId, ownerBrushId, true);
    } else {
      const DrawContext borderCtx =
          Helpers::resolveAlignedDrawContext(registry_, this, DrawContext{});
      auto newItem = Types::createTypedItem(borderCtx, plan[i].itemId);
      Helpers::insertItemRespectingProps(tile, std::move(newItem), true,
                                         &registry_);
    }
  }

  if (plan.size() < ownedItems.size()) {
    const auto keep = plan.size();
    tile.removeItemsIf([this, &ownedItems, keep](const Domain::Item *item) {
      if (!ownsItem(item)) {
        return false;
      }
      const auto it = std::find(ownedItems.begin(), ownedItems.end(), item);
      if (it == ownedItems.end()) {
        return true;
      }
      const auto index =
          static_cast<size_t>(std::distance(ownedItems.begin(), it));
      return index >= keep;
    });
  }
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
  const auto types = resolveAlignedEdgeTypes(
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
      *tile, topOwned, registry_, targetId, ownerBrushId, true);
}

} // namespace MapEditor::Brushes
