#include "SpawnTintPass.h"
#include "Core/Config.h"
#include "Core/TileIndicatorTypes.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Sprites/SpriteManager.h"
#include <algorithm>
#include <cmath>

namespace MapEditor {
namespace Rendering {

SpawnTintPass::SpawnTintPass(SpriteBatch &batch,
                             Services::SpriteManager &sprites)
    : sprite_batch_(batch), sprite_manager_(sprites) {}

void SpawnTintPass::queueCenterIndicator(float screen_x, float screen_y,
                                         float size, float alpha) {
  const AtlasRegion dummy{};
  const uint32_t spawn_flag =
      static_cast<uint32_t>(Core::TileIndicatorType::Spawn);
  sprite_batch_.draw(std::round(screen_x), std::round(screen_y), size, size,
                     dummy, 1.0f, 1.0f, 1.0f, alpha, spawn_flag, 0u);
}

void SpawnTintPass::renderFromCollector(const OverlayCollector &collector,
                                        int floor_z, float floor_offset,
                                        float alpha, bool draw_radius_tint) {
  if (collector.spawn_radii.empty()) {
    return;
  }

  // Use constant TILE_SIZE (32.0f) because the MVP matrix handles Zoom.
  constexpr float tile_size = Config::Rendering::TILE_SIZE;

  // 1. Render Radius Tints
  if (draw_radius_tint) {
    const AtlasRegion *white_pixel =
        sprite_manager_.getAtlasManager().getWhitePixel();
    if (white_pixel) {
      const float overlay_alpha = Config::Colors::SPAWN_RADIUS_TINT_FACTOR * alpha;
      for (const auto &entry : collector.spawn_radii) {
        if (entry.floor != floor_z)
          continue;

        const int32_t radius = std::max(0, entry.radius);
        const float center_world_x = entry.center_x * tile_size - floor_offset;
        const float center_world_y = entry.center_y * tile_size - floor_offset;
        const float radius_px = (radius * 2 + 1) * tile_size;
        const float top_left_x = center_world_x - radius * tile_size;
        const float top_left_y = center_world_y - radius * tile_size;

        sprite_batch_.draw(top_left_x, top_left_y, radius_px, radius_px,
                           *white_pixel, Config::Colors::SPAWN_RADIUS_TINT_R,
                           Config::Colors::SPAWN_RADIUS_TINT_G,
                           Config::Colors::SPAWN_RADIUS_TINT_B, overlay_alpha);
      }
    }
  }

  // 2. Render GPU Spawn Center Indicators (single source: spawn_radii)
  for (const auto &entry : collector.spawn_radii) {
    if (entry.floor != floor_z)
      continue;

    const float world_x = entry.center_x * tile_size - floor_offset;
    const float world_y = entry.center_y * tile_size - floor_offset;

    queueCenterIndicator(world_x, world_y, tile_size, alpha);
  }
}

void SpawnTintPass::collectVisibleSpawns(const Domain::ChunkedMap &map,
                                         int floor_z,
                                         const VisibleBounds &bounds,
                                         OverlayCollector &collector,
                                         const Services::ViewSettings &settings,
                                         std::vector<Domain::Chunk *> &buffer) {
  // Check if spawn visualization is enabled
  // NOTE: We now link radius visibility directly to show_spawns for better UX
  // (ignoring show_spawn_radius flag)
  if (!settings.show_spawns) {
    return;
  }

  // EXTENDED area for spawns whose radius extends into viewport
  constexpr int kMaxSpawnRadius = Config::Spawn::MAX_RADIUS;
  VisibleBounds spawn_bounds = bounds.withFloorOffset(kMaxSpawnRadius);

  buffer.clear();
  map.getVisibleChunks(spawn_bounds.start_x, spawn_bounds.start_y,
                       spawn_bounds.end_x, spawn_bounds.end_y,
                       static_cast<int16_t>(floor_z), buffer);

  // Use optimized path: skip chunks without spawns, iterate only spawn tiles
  for (Domain::Chunk *chunk : buffer) {
    // Skip chunks with no spawns (O(1) check)
    if (!chunk->hasSpawns())
      continue;

    for (const Domain::Tile *tile : chunk->getSpawnTiles()) {
      if (!tile)
        continue;

      auto spawn = tile->getSpawn();
      if (spawn) {
        const int32_t r = std::max(spawn->radius, spawn->npc_radius);
        int32_t cx = tile->getX();
        int32_t cy = tile->getY();
        int16_t cz = tile->getZ();

        int32_t min_chunk_x = (cx - r) >> 5;
        int32_t max_chunk_x = (cx + r) >> 5;
        int32_t min_chunk_y = (cy - r) >> 5;
        int32_t max_chunk_y = (cy + r) >> 5;

        // Exact tile-bounded creature count inside [cx-r..cx+r] x [cy-r..cy+r]
        int32_t creature_count = 0;
        for (int32_t chunk_y = min_chunk_y; chunk_y <= max_chunk_y; ++chunk_y) {
          for (int32_t chunk_x = min_chunk_x; chunk_x <= max_chunk_x; ++chunk_x) {
            const auto radius_chunk = map.getChunk(chunk_x, chunk_y, cz);
            if (!radius_chunk) {
              continue;
            }
            const int32_t base_x = chunk_x << 5;
            const int32_t base_y = chunk_y << 5;
            const int32_t local_min_x = std::max(0, (cx - r) - base_x);
            const int32_t local_max_x = std::min(32, (cx + r) - base_x + 1);
            const int32_t local_min_y = std::max(0, (cy - r) - base_y);
            const int32_t local_max_y = std::min(32, (cy + r) - base_y + 1);
            radius_chunk->forEachTileInRegion(
                local_min_x, local_min_y, local_max_x, local_max_y,
                [&creature_count](const Domain::Tile *t) {
                  if (t && t->hasCreature()) {
                    ++creature_count;
                  }
                });
          }
        }

        collector.addSpawnRadius(cx, cy, cz, r, creature_count);
      }
    }
  }
}

} // namespace Rendering
} // namespace MapEditor
