#include "Rendering/Frame/FrameDataCollector.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Rendering/Overlays/OverlayCollector.h"
#include "Rendering/Passes/SpawnTintPass.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/ChunkVisibilityManager.h"
#include "Services/ViewSettings.h"
#include <algorithm>


namespace MapEditor {
namespace Rendering {

void FrameDataCollector::beginFrame() {
  missing_sprites_.clear();
  // Note: chunk_buffer_ is cleared by collectSpawns when needed
}

void FrameDataCollector::collectSpawns(const Domain::ChunkedMap &map,
                                       int floor_z, const VisibleBounds &bounds,
                                       OverlayCollector &collector,
                                       const Services::ViewSettings &settings) {
  SpawnTintPass::collectVisibleSpawns(map, floor_z, bounds, collector, settings,
                                      chunk_buffer_);
}

void FrameDataCollector::collectWaypoints(
    const Domain::ChunkedMap &map, int floor_z, const VisibleBounds &bounds,
    OverlayCollector &collector, const Services::ViewSettings &settings,
    float floor_offset) {
  if (!settings.show_tooltips || !settings.show_waypoints) {
    return;
  }

  for (const auto &wp : map.getWaypoints()) {
    const auto &pos = wp.position;
    if ((pos.x == 0 && pos.y == 0 && pos.z == 0) || pos.z != floor_z)
      continue;
    if (pos.x < bounds.start_x || pos.x >= bounds.end_x ||
        pos.y < bounds.start_y || pos.y >= bounds.end_y)
      continue;

    const Domain::Tile *tile = map.getTile(pos);
    if (!tile)
      continue;

    bool merged = false;
    for (auto &existing : collector.tooltips) {
      if (existing.tile == tile) {
        existing.waypoint_name = &wp.name;
        merged = true;
        break;
      }
    }
    if (!merged) {
      const float screen_x =
          pos.x * Config::Rendering::TILE_SIZE - floor_offset;
      const float screen_y =
          pos.y * Config::Rendering::TILE_SIZE - floor_offset;
      collector.tooltips.push_back(
          OverlayEntry{tile, {screen_x, screen_y}, &wp.name});
    }
  }
}

void FrameDataCollector::endFrame(Services::SpriteManager *sprites) {
  if (sprites && !missing_sprites_.empty()) {
    std::sort(missing_sprites_.begin(), missing_sprites_.end());
    missing_sprites_.erase(
        std::unique(missing_sprites_.begin(), missing_sprites_.end()),
        missing_sprites_.end());
    sprites->requestSpritesAsync(missing_sprites_);
  }
}

} // namespace Rendering
} // namespace MapEditor
