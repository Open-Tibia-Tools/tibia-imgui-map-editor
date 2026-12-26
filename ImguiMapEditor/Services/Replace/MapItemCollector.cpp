#include "Services/Replace/MapItemCollector.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/Helpers/BrushCatalogHelpers.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Core/FlatHashMap.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/Selection/SelectionService.h"

#include <algorithm>
#include <limits>
#include <ranges>
#include <utility>
#include <vector>

namespace MapEditor::Services::Replace {

namespace {

using Brushes::BrushRegistry;
using Brushes::BrushType;
using Brushes::GroundBrush;
using Brushes::IBrush;
using Brushes::asBrush;
using Brushes::Helpers::compareCatalogBrushesCanonical;
using Brushes::Helpers::isUsableCatalogBrush;
using Brushes::Helpers::resolveNonRawOwner;
using Brushes::Helpers::tryGetServerId16;

struct CollectorState {
  Core::FlatHashSet<uint16_t> seen_items;
  Core::FlatHashSet<Core::BrushId> seen_brushes;
  MapItemCollector::CollectedMapScopeData data;
};

[[nodiscard]] bool hasDrawableGroundItem(const GroundBrush &gb,
                                         uint16_t sid) noexcept {
  return std::ranges::any_of(gb.getGroundItems(), [sid](const auto &entry) {
    return entry.first == sid && entry.second > 0u;
  });
}

void recordItemId(uint32_t raw_id, CollectorState &state) {
  if (raw_id == 0u ||
      raw_id > static_cast<uint32_t>(std::numeric_limits<uint16_t>::max())) {
    return;
  }
  const auto id = static_cast<uint16_t>(raw_id);
  if (state.seen_items.insert(id)) {
    state.data.item_ids.push_back(id);
  }
}

void recordCatalogBrush(const IBrush *brush, const BrushRegistry &registry,
                        CollectorState &state) {
  if (!brush || !isUsableCatalogBrush(brush, /*include_doors=*/false)) {
    return;
  }
  const Core::BrushId id = registry.getBrushId(brush);
  if (id != Core::InvalidBrushId && state.seen_brushes.insert(id)) {
    state.data.brush_ids.push_back(id);
  }
}

void collectGroundItem(const Domain::Tile &tile, const Domain::Item *ground,
                       const BrushRegistry *registry, CollectorState &state) {
  if (!ground) {
    return;
  }
  recordItemId(ground->getServerId(), state);
  if (!registry) {
    return;
  }
  const uint16_t sid = tryGetServerId16(ground);
  if (sid == 0u) {
    return;
  }

  const IBrush *owner = resolveNonRawOwner(ground, *registry);
  if (!owner && tile.getGroundBrushId() != Core::InvalidBrushId) {
    if (const IBrush *tile_owner =
            registry->getBrushById(tile.getGroundBrushId());
        tile_owner && tile_owner->getType() != BrushType::Raw) {
      owner = tile_owner;
    }
  }
  if (owner && isUsableCatalogBrush(owner, /*include_doors=*/false)) {
    recordCatalogBrush(owner, *registry, state);
    return;
  }

  bool matched_ground = false;
  for (const IBrush *brush : registry->getRegisteredBrushesForItem(sid)) {
    if (const auto *gb = asBrush<GroundBrush>(brush);
        gb && hasDrawableGroundItem(*gb, sid)) {
      recordCatalogBrush(gb, *registry, state);
      matched_ground = true;
    }
  }
  if (!matched_ground) {
    if (const auto *meta = registry->getBorderItemMetadata(sid);
        meta && meta->groundEquivalent != 0u && meta->primaryTemplateId != 0u) {
      recordCatalogBrush(registry->getBorderBrush(meta->primaryTemplateId),
                         *registry, state);
    }
  }
}

void collectStackItem(const Domain::Item *item, const BrushRegistry *registry,
                      CollectorState &state) {
  if (!item) {
    return;
  }
  recordItemId(item->getServerId(), state);
  if (!registry) {
    return;
  }
  const uint16_t sid = tryGetServerId16(item);
  if (sid == 0u) {
    return;
  }

  // (a) Explicit non-Raw usable catalog owner (disambiguates (tiny) CarpetBrush
  //     and BorderBrush collisions).
  if (const IBrush *owner = resolveNonRawOwner(item, *registry);
      owner && isUsableCatalogBrush(owner, /*include_doors=*/false)) {
    recordCatalogBrush(owner, *registry, state);
    return;
  }

  // (b) Legacy unowned OTBM border item: resolve its BorderBrush and never
  //     credit a phantom GroundBrush via shared border bindings.
  if (const auto *meta = registry->getBorderItemMetadata(sid)) {
    if (meta->primaryTemplateId != 0u) {
      recordCatalogBrush(registry->getBorderBrush(meta->primaryTemplateId),
                         *registry, state);
    }
    return;
  }

  // (c) Unowned non-border stack item: collect usable catalog brushes,
  //     skipping GroundBrush unless `sid` is a drawable base ground item.
  for (const IBrush *brush : registry->getRegisteredBrushesForItem(sid)) {
    if (!brush) {
      continue;
    }
    if (const auto *gb = asBrush<GroundBrush>(brush)) {
      if (!hasDrawableGroundItem(*gb, sid)) {
        continue;
      }
    }
    recordCatalogBrush(brush, *registry, state);
  }
}

void collectTileTopLevelScope(const Domain::Tile &tile,
                              const BrushRegistry *registry,
                              CollectorState &state) {
  collectGroundItem(tile, tile.getGround(), registry, state);
  for (const auto &item : tile.getItems()) {
    collectStackItem(item.get(), registry, state);
  }
}

void finalizeScopeData(MapItemCollector::CollectedMapScopeData &data,
                       const BrushRegistry *registry) {
  std::sort(data.item_ids.begin(), data.item_ids.end());
  if (registry != nullptr && !data.brush_ids.empty()) {
    std::sort(data.brush_ids.begin(), data.brush_ids.end(),
              [registry](Core::BrushId a, Core::BrushId b) {
                const IBrush *ba = registry->getBrushById(a);
                const IBrush *bb = registry->getBrushById(b);
                if (ba == bb) {
                  return a < b;
                }
                return compareCatalogBrushesCanonical(ba, bb);
              });
  }
}

} // namespace

MapItemCollector::CollectedMapScopeData MapItemCollector::collectViewportScope(
    const Domain::ChunkedMap &map,
    const Domain::Replace::ViewportRegion &viewport,
    const BrushRegistry *brush_registry) {
  CollectorState state;
  if (viewport.empty()) {
    return state.data;
  }

  std::vector<Domain::Chunk *> chunks;

  for (const auto &slice : viewport.floors) {
    if (slice.z < Domain::ChunkedMap::FLOOR_MIN ||
        slice.z > Domain::ChunkedMap::FLOOR_MAX) {
      continue;
    }

    int32_t min_x = slice.bounds.min_x;
    int32_t max_x = slice.bounds.max_x;
    int32_t min_y = slice.bounds.min_y;
    int32_t max_y = slice.bounds.max_y;
    if (min_x > max_x) {
      std::swap(min_x, max_x);
    }
    if (min_y > max_y) {
      std::swap(min_y, max_y);
    }

    chunks.clear();
    map.getVisibleChunks(min_x, min_y, max_x, max_y, slice.z, chunks);
    for (const Domain::Chunk *chunk : chunks) {
      if (!chunk || chunk->isEmpty()) {
        continue;
      }
      const int32_t lx0 = std::max<int32_t>(0, min_x - chunk->world_x);
      const int32_t ly0 = std::max<int32_t>(0, min_y - chunk->world_y);
      const int32_t lx1 =
          std::min<int32_t>(Domain::Chunk::SIZE, max_x - chunk->world_x + 1);
      const int32_t ly1 =
          std::min<int32_t>(Domain::Chunk::SIZE, max_y - chunk->world_y + 1);
      for (int32_t ly = ly0; ly < ly1; ++ly) {
        for (int32_t lx = lx0; lx < lx1; ++lx) {
          if (const Domain::Tile *tile = chunk->getTileUnsafe(lx, ly)) {
            collectTileTopLevelScope(*tile, brush_registry, state);
          }
        }
      }
    }
  }

  finalizeScopeData(state.data, brush_registry);
  return std::move(state.data);
}

MapItemCollector::CollectedMapScopeData MapItemCollector::collectSelectionScope(
    const Domain::ChunkedMap &map,
    const Services::Selection::SelectionService &selection,
    const BrushRegistry *brush_registry,
    Domain::Replace::SelectionTargetMode mode) {
  CollectorState state;
  if (selection.isEmpty()) {
    return state.data;
  }

  const auto positions = selection.getSelectedTiles();
  for (const Domain::Position &pos : positions) {
    const Domain::Tile *tile = map.getTile(pos);
    if (!tile) {
      continue;
    }
    if (mode == Domain::Replace::SelectionTargetMode::SelectedTiles) {
      collectTileTopLevelScope(*tile, brush_registry, state);
      continue;
    }

    if (selection.isGroundSelected(pos)) {
      collectGroundItem(*tile, tile->getGround(), brush_registry, state);
    }
    const auto &items = tile->getItems();
    for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
      if (items[i] && selection.isItemSelected(pos, i)) {
        collectStackItem(items[i].get(), brush_registry, state);
      }
    }
  }

  finalizeScopeData(state.data, brush_registry);
  return std::move(state.data);
}

std::vector<uint16_t> MapItemCollector::collectViewportItemIds(
    const Domain::ChunkedMap &map,
    const Domain::Replace::ViewportRegion &viewport) {
  return collectViewportScope(map, viewport, nullptr).item_ids;
}

std::vector<uint16_t> MapItemCollector::collectSelectionItemIds(
    const Domain::ChunkedMap &map,
    const Services::Selection::SelectionService &selection,
    Domain::Replace::SelectionTargetMode mode) {
  return collectSelectionScope(map, selection, nullptr, mode).item_ids;
}

} // namespace MapEditor::Services::Replace
