#pragma once

/**
 * @file AlignedRunHelpers.h
 * @brief Stateless straight-run refinement, expansion, and tile-plan templates
 *        shared by `BorderBrush`, `CarpetBrush`, and aligned autoborder
 *        resolvers.
 */

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Helpers/AlignedBrushHelpers.h"
#include "Brushes/Types/BrushUtils.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Brushes/CarpetLookupService.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor::Brushes::Helpers {

inline constexpr int32_t kMaxStraightRunWalkSteps = 64;

/**
 * Refine straight 1-tile-wide horizontal (`W|E`) or vertical (`N|S`) runs by
 * walking up to `kMaxStraightRunWalkSteps` in both directions to inspect the
 * endpoint neighbor masks and pick a consistent edge orientation.
 */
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

/**
 * Look up D4-symmetric carpet/border edge types for `neighborMask`, defaulting
 * to `EdgeType::Center` when empty, then apply straight-run refinement.
 */
template <typename MaskFn>
[[nodiscard]] std::vector<EdgeType>
resolveAlignedEdgeTypes(TileNeighbor neighborMask, const Domain::Position &pos,
                        MaskFn &&maskAt) {
  const ::MapEditor::Services::Brushes::CarpetLookupService lookupService;
  auto types = ::MapEditor::Services::Brushes::CarpetLookupService::unpack(
      lookupService.getCarpetTypes(neighborMask));
  if (types.empty()) {
    types.push_back(EdgeType::Center);
  }
  refineStraightRunEdgeTypes(types, neighborMask, pos,
                             std::forward<MaskFn>(maskAt));
  return types;
}

/**
 * Expand `affected` along 4 cardinal straight runs (`W|E` horizontally, `N|S`
 * vertically) up to `kMaxStraightRunWalkSteps`, then sort and deduplicate.
 */
template <typename HasAtFn, typename MaskAtFn>
void expandStraightRunPositions(std::vector<Domain::Position> &affected,
                                HasAtFn &&hasAt, MaskAtFn &&maskAt) {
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
      if (!hasAt(p)) {
        break;
      }
      if (static_cast<uint8_t>(maskAt(p)) != runMask) {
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

/**
 * Expand `affected` for `primaryBrush` and optionally any foreign brushes of
 * `BrushT` (`brushType`) found on `seedPositions`, snapshotting both seeds and
 * base affected positions up front so aliasing and multi-brush runs stay linear.
 */
template <typename BrushT>
void expandStraightRunsForAlignedBrushes(
    const Domain::ChunkedMap &map, const BrushRegistry *registry,
    BrushType brushType, std::span<const Domain::Position> seedPositions,
    const BrushT *primaryBrush, bool includeForeignOnSeeds,
    std::vector<Domain::Position> &affected) {
  if (seedPositions.empty()) {
    return;
  }

  // Copy seeds up front so aliasing `seedPositions` with `affected` is safe.
  const std::vector<Domain::Position> seeds(seedPositions.begin(),
                                            seedPositions.end());
  std::vector<const BrushT *> brushes;
  if (primaryBrush) {
    brushes.push_back(primaryBrush);
  }
  if (includeForeignOnSeeds && registry) {
    for (const auto &pos : seeds) {
      if (const auto *tile = map.getTile(pos)) {
        collectAlignedBrushesOnTile<BrushT>(*tile, *registry, brushType,
                                            primaryBrush, brushes);
      }
    }
  }
  if (brushes.empty()) {
    return;
  }

  const std::vector<Domain::Position> baseAffected =
      affected.empty() ? seeds : affected;
  for (const auto *brush : brushes) {
    auto expanded = baseAffected;
    brush->expandStraightRunAffected(map, expanded);
    affected.insert(affected.end(), expanded.begin(), expanded.end());
  }
  std::sort(affected.begin(), affected.end());
  affected.erase(std::unique(affected.begin(), affected.end()), affected.end());
}

/**
 * Apply an aligned brush's per-tile item plan in place, preserving attributes
 * and container contents on surviving items, inserting new items according to
 * `layer`, and trimming excess owned items.
 *
 * - `eraseWhenEmpty`: when true (`BorderBrush`), an empty plan erases the
 *   brush's items from `tile`; when false (`CarpetBrush`), an empty plan is a
 *   no-op.
 * - `requireOwnerMatch`: when true (`BorderBrush`), an existing item with the
 *   planned server ID but a different `ownerBrushId` is refreshed so ownership
 *   is updated; when false (`CarpetBrush`), matching unowned legacy OTBM items
 *   are left untouched without dirtying the tile.
 */
template <typename BrushT, typename PlannedItemT>
void applyAlignedTilePlan(Domain::Tile &tile, const BrushT &brush,
                          const BrushRegistry &registry,
                          std::span<const PlannedItemT> plan,
                          AlignedInsertLayer layer, bool eraseWhenEmpty,
                          bool requireOwnerMatch = false) {
  if (plan.empty()) {
    if (eraseWhenEmpty) {
      brush.eraseFromTile(tile);
    }
    return;
  }
  auto ownedItems = collectOwnedItems(tile, brush);
  const auto ownerBrushId = registry.getBrushId(&brush);

  for (size_t i = 0; i < plan.size(); ++i) {
    if (i < ownedItems.size()) {
      const bool sameId = ownedItems[i]->getServerId() == plan[i].itemId;
      const bool sameOwner =
          !requireOwnerMatch ||
          ownedItems[i]->getOwnerBrushId() == ownerBrushId;
      if (sameId && sameOwner) {
        continue;
      }
      updateItemVisualsKeepingOrder(tile, ownedItems[i], registry,
                                    plan[i].itemId, ownerBrushId, layer);
    } else {
      const DrawContext itemCtx =
          resolveAlignedDrawContext(registry, &brush, DrawContext{});
      auto newItem = Types::createTypedItem(itemCtx, plan[i].itemId);
      insertItemRespectingProps(tile, std::move(newItem), layer, &registry);
    }
  }

  if (plan.size() < ownedItems.size()) {
    const auto keep = plan.size();
    tile.removeItemsIf([&brush, &ownedItems, keep](const Domain::Item *item) {
      if (!brush.ownsItem(item)) {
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

template <typename BrushT, typename PlannedItemT>
void applyAlignedTilePlan(Domain::Tile &tile, const BrushT &brush,
                          const BrushRegistry &registry,
                          const std::vector<PlannedItemT> &plan,
                          AlignedInsertLayer layer, bool eraseWhenEmpty,
                          bool requireOwnerMatch = false) {
  applyAlignedTilePlan<BrushT, PlannedItemT>(
      tile, brush, registry, std::span<const PlannedItemT>(plan), layer,
      eraseWhenEmpty, requireOwnerMatch);
}

} // namespace MapEditor::Brushes::Helpers
