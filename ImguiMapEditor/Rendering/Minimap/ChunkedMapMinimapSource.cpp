#include "ChunkedMapMinimapSource.h"
#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MinimapTileColor.h"
#include <algorithm>
#include <limits>

namespace MapEditor {
namespace Rendering {

ChunkedMapMinimapSource::ChunkedMapMinimapSource(
    const Domain::ChunkedMap *map,
    const Services::ClientDataService *client_data)
    : map_(map), client_data_(client_data) {}

uint8_t ChunkedMapMinimapSource::getTileColor(int32_t x, int32_t y,
                                              int16_t z) const {
  if (!map_) {
    return 0;
  }
  const Domain::Tile *tile = map_->getTile(x, y, z);
  if (!tile) {
    return 0;
  }
  return Services::resolveTileMinimapColor(*tile, client_data_);
}

MinimapBounds ChunkedMapMinimapSource::getMapBounds() const {
  MinimapBounds bounds;
  if (!map_) {
    return bounds;
  }

  constexpr int32_t kChunkSpan = Config::Performance::CHUNK_SIZE - 1;
  int32_t min_x = std::numeric_limits<int32_t>::max();
  int32_t min_y = std::numeric_limits<int32_t>::max();
  int32_t max_x = std::numeric_limits<int32_t>::min();
  int32_t max_y = std::numeric_limits<int32_t>::min();
  bool found_any = false;

  map_->forEachChunk([&](const Domain::Chunk *chunk, int16_t) {
    if (!chunk || chunk->getNonEmptyCount() == 0) {
      return;
    }
    min_x = std::min(min_x, chunk->world_x);
    min_y = std::min(min_y, chunk->world_y);
    max_x = std::max(max_x, chunk->world_x + kChunkSpan);
    max_y = std::max(max_y, chunk->world_y + kChunkSpan);
    found_any = true;
  });

  if (found_any) {
    bounds.min_x = min_x;
    bounds.min_y = min_y;
    bounds.max_x = max_x;
    bounds.max_y = max_y;
    return bounds;
  }

  // Fallback for empty maps: report nominal map dimensions [0..W-1, 0..H-1].
  const int32_t w = static_cast<int32_t>(map_->getWidth());
  const int32_t h = static_cast<int32_t>(map_->getHeight());
  bounds.min_x = 0;
  bounds.min_y = 0;
  bounds.max_x = std::max(0, w - 1);
  bounds.max_y = std::max(0, h - 1);
  return bounds;
}

uint64_t ChunkedMapMinimapSource::getMapKey() const {
  return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(map_));
}

void ChunkedMapMinimapSource::getNominalMapDimensions(int32_t &out_w,
                                                      int32_t &out_h) const {
  if (!map_) {
    out_w = 0;
    out_h = 0;
    return;
  }
  out_w = static_cast<int32_t>(map_->getWidth());
  out_h = static_cast<int32_t>(map_->getHeight());
}

} // namespace Rendering
} // namespace MapEditor
