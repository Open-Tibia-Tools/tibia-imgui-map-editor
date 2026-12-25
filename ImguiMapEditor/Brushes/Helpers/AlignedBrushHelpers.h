#pragma once

/**
 * @file AlignedBrushHelpers.h
 * @brief Shared utilities for "aligned tile" brushes (carpet, table, wall).
 *
 * Two brushes (CarpetBrush, TableBrush -- and to a lesser extent WallBrush)
 * share the same mechanical pattern: each owns a small set of items indexed
 * by `EdgeType`/`TableAlign`, paints a center piece, and then re-aligns the
 * 3x3 neighbourhood so that border/corner pieces appear around the painted
 * tile based on the owned-neighbour bitmask.
 *
 * The functions in this header are deliberately *free functions* (not
 * member methods) so that the carpet and table brushes can share them
 * without an artificial base class, and so the autoborder engine and the
 * preview provider can both consume the same planner. See
 * `docs/carpet-parity-report.md` for the motivation.
 */

#include "Brushes/Behaviors/WeightedSelection.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <random>
#include <tuple>
#include <utility>
#include <vector>

namespace MapEditor::Brushes::Helpers {

/**
 * Neighbor offsets used by every alignment brush. Order matches the bit
 * positions in `TileNeighbor` (NW, N, NE, W, E, SW, S, SE).
 */
inline constexpr std::array<std::tuple<int, int, TileNeighbor>, 8>
kAlignedNeighborOffsets{{
    {-1, -1, TileNeighbor::Northwest},
    {0, -1, TileNeighbor::North},
    {1, -1, TileNeighbor::Northeast},
    {-1, 0, TileNeighbor::West},
    {1, 0, TileNeighbor::East},
    {-1, 1, TileNeighbor::Southwest},
    {0, 1, TileNeighbor::South},
    {1, 1, TileNeighbor::Southeast},
}};

/**
 * Build a `TileNeighbor` bitmask of all 8 neighbours that contain an item
 * "owned" by the given brush. The center tile itself is not consulted.
 */
[[nodiscard]] inline TileNeighbor
computeOwnedNeighborMask(const Domain::ChunkedMap &map,
                         const IBrush &brush, const Domain::Position &pos) {
  TileNeighbor mask = TileNeighbor::None;
  for (const auto &[dx, dy, bit] : kAlignedNeighborOffsets) {
    const auto *neighbor = map.getTile(pos.x + dx, pos.y + dy, pos.z);
    if (!neighbor) {
      continue;
    }
    bool owned = false;
    for (const auto &item : neighbor->getItems()) {
      if (item && brush.ownsItem(item.get())) {
        owned = true;
        break;
      }
    }
    if (owned) {
      mask |= bit;
    }
  }
  return mask;
}

/**
 * Collect pointers to every item in the tile that is owned by the given
 * brush. Returned pointers are raw, non-owning; the caller must not outlive
 * the tile.
 */
[[nodiscard]] inline std::vector<Domain::Item *>
collectOwnedItems(Domain::Tile &tile, const IBrush &brush) {
  std::vector<Domain::Item *> result;
  result.reserve(tile.getItemCount());
  for (const auto &item : tile.getItems()) {
    if (item && brush.ownsItem(item.get())) {
      result.push_back(item.get());
    }
  }
  return result;
}

/**
 * Pick a weighted-random item id from a list of (id, weight) pairs.
 * Entries with id 0 or weight 0 are skipped (returns 0 if none exist).
 */
[[nodiscard]] inline uint16_t
selectWeightedItem(const std::vector<std::pair<uint16_t, uint32_t>> &items,
                   std::mt19937 &rng) {
  if (items.empty()) {
    return 0;
  }
  std::vector<uint32_t> weights;
  std::vector<uint16_t> ids;
  weights.reserve(items.size());
  ids.reserve(items.size());
  for (const auto &[id, w] : items) {
    if (id == 0 || w == 0) {
      continue;
    }
    weights.push_back(w);
    ids.push_back(id);
  }
  if (weights.empty()) {
    return 0;
  }
  const auto index = WeightedSelection::select(rng, weights);
  return index ? ids[*index] : ids.front();
}

/**
 * Return the first item ID in `items` with both `id != 0` and `chance > 0`,
 * or 0 if none exists.
 */
[[nodiscard]] inline uint16_t selectFirstPositiveItem(
    const std::vector<std::pair<uint16_t, uint32_t>> &items) {
  for (const auto &[id, w] : items) {
    if (id != 0 && w > 0) {
      return id;
    }
  }
  return 0;
}

/**
 * Collect all distinct aligned brushes of type `BrushT` (matching
 * `expectedType`) present on `tile`, excluding `exclude`, appending into `out`.
 */
template <StaticTypedBrush BrushT>
void collectAlignedBrushesOnTile(const Domain::Tile &tile,
                                 const BrushRegistry &registry,
                                 BrushType expectedType, const BrushT *exclude,
                                 std::vector<const BrushT *> &out) {
  for (const auto &item : tile.getItems()) {
    if (!item) {
      continue;
    }
    const auto *resolved =
        resolveAlignedBrushForItem(item.get(), registry, expectedType);
    if (const auto *typed = asBrush<BrushT>(resolved);
        typed && typed != exclude &&
        std::find(out.begin(), out.end(), typed) == out.end()) {
      out.push_back(typed);
    }
  }
}

/**
 * Fill in default `brushRegistry`, `clientData`, and `ownerBrushId` fields
 * on a copy of `ctx` for aligned-brush item creation.
 */
[[nodiscard]] DrawContext
resolveAlignedDrawContext(const BrushRegistry &registry, const IBrush *brush,
                          const DrawContext &ctx) noexcept;

/**
 * Non-bottom insertion layer for aligned items placed underneath general props
 * and furniture (`Border < Carpet < Table < props < OnTop`).
 */
enum class AlignedInsertLayer : uint8_t {
  Border,
  Carpet,
  Table,
};

/**
 * Insert a border, carpet, or table item while keeping tabletop props and
 * furniture stacked above it.
 *
 * - `AlwaysOnBottom` and `OnTop` items delegate to `tile.addStackedItem(...)`
 *   (non-ground stack insertion preserving `Tile::items_` bottom-prefix sorting
 *   and `OnTop` tail placement).
 * - Non-bottom `AlignedInsertLayer::Border` items slide after the
 *   `isOnBottom()` prefix and any existing non-bottom borders, stopping before
 *   carpets, tables, props, and `OnTop` items.
 * - Non-bottom `AlignedInsertLayer::Carpet` items slide after the
 *   `isOnBottom()` prefix, non-bottom borders, and any existing carpets (FIFO
 *   for stacked carpets), stopping before tables, props, and `OnTop` items.
 * - Non-bottom `AlignedInsertLayer::Table` items slide after the
 *   `isOnBottom()` prefix, non-bottom borders, carpets, and tables, stopping
 *   before non-aligned props, moveable items, and `OnTop` items.
 */
void insertItemRespectingProps(Domain::Tile &tile,
                               std::unique_ptr<Domain::Item> item,
                               AlignedInsertLayer layer,
                               const BrushRegistry *registry);

/**
 * Update an item's visuals in place, re-sorting it within `tile` via
 * `addStackedItem` or `insertItemRespectingProps(..., layer, ...)` whenever its
 * `Domain::ItemStackTier` (`AlwaysOnBottom`, `OnTop`, `alwaysOnTopOrder`)
 * changes, and always marking the tile dirty. Refuses to morph a stacked item
 * into a ground-typed item so `tile.items_` never holds ground items and
 * `targetItem` never dangles.
 */
void updateItemVisualsKeepingOrder(Domain::Tile &tile,
                                   Domain::Item *targetItem,
                                   const BrushRegistry &registry,
                                   uint16_t newId, BrushId ownerBrushId,
                                   AlignedInsertLayer layer);

} // namespace MapEditor::Brushes::Helpers
