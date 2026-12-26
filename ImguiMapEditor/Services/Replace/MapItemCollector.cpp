#include "Services/Replace/MapItemCollector.h"

#include "Core/FlatHashMap.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/Selection/SelectionService.h"

#include <algorithm>
#include <limits>
#include <utility>
#include <vector>

namespace MapEditor::Services::Replace {

namespace {

void collectItemId(uint32_t raw_id, Core::FlatHashSet<uint16_t> &seen,
                   std::vector<uint16_t> &out) {
  if (raw_id == 0u ||
      raw_id > static_cast<uint32_t>(std::numeric_limits<uint16_t>::max())) {
    return;
  }
  const uint16_t id = static_cast<uint16_t>(raw_id);
  if (seen.insert(id)) {
    out.push_back(id);
  }
}

void collectTileTopLevelItems(const Domain::Tile &tile,
                              Core::FlatHashSet<uint16_t> &seen,
                              std::vector<uint16_t> &out) {
  if (const Domain::Item *ground = tile.getGround()) {
    collectItemId(ground->getServerId(), seen, out);
  }
  for (const auto &item : tile.getItems()) {
    if (item) {
      collectItemId(item->getServerId(), seen, out);
    }
  }
}

} // namespace

std::vector<uint16_t> MapItemCollector::collectViewportItemIds(
    const Domain::ChunkedMap &map,
    const Domain::Replace::ViewportRegion &viewport) {
  std::vector<uint16_t> result;
  if (viewport.empty()) {
    return result;
  }

  Core::FlatHashSet<uint16_t> seen;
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
            collectTileTopLevelItems(*tile, seen, result);
          }
        }
      }
    }
  }

  std::sort(result.begin(), result.end());
  return result;
}

std::vector<uint16_t> MapItemCollector::collectSelectionItemIds(
    const Domain::ChunkedMap &map,
    const Services::Selection::SelectionService &selection,
    Domain::Replace::SelectionTargetMode mode) {
  std::vector<uint16_t> result;
  if (selection.isEmpty()) {
    return result;
  }

  Core::FlatHashSet<uint16_t> seen;
  const auto positions = selection.getSelectedTiles();
  for (const Domain::Position &pos : positions) {
    const Domain::Tile *tile = map.getTile(pos);
    if (!tile) {
      continue;
    }
    if (mode == Domain::Replace::SelectionTargetMode::SelectedTiles) {
      collectTileTopLevelItems(*tile, seen, result);
      continue;
    }

    if (selection.isGroundSelected(pos)) {
      if (const Domain::Item *ground = tile->getGround()) {
        collectItemId(ground->getServerId(), seen, result);
      }
    }
    const auto &items = tile->getItems();
    for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
      if (items[i] && selection.isItemSelected(pos, i)) {
        collectItemId(items[i]->getServerId(), seen, result);
      }
    }
  }

  std::sort(result.begin(), result.end());
  return result;
}

} // namespace MapEditor::Services::Replace
