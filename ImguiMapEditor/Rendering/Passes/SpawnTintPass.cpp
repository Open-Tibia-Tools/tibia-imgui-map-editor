#include "SpawnTintPass.h"
#include "Core/Config.h"
#include "Core/TileIndicatorTypes.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Sprites/SpriteManager.h"
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace MapEditor {
namespace Rendering {

namespace {

int32_t countCreaturesInFiniteRadius(const Domain::ChunkedMap &map, int32_t cx,
                                     int32_t cy, int16_t cz, int32_t radius,
                                     bool split_spawns, bool count_npcs) {
  if (radius < 0) {
    return 0;
  }
  const int32_t min_chunk_x = (cx - radius) >> 5;
  const int32_t max_chunk_x = (cx + radius) >> 5;
  const int32_t min_chunk_y = (cy - radius) >> 5;
  const int32_t max_chunk_y = (cy + radius) >> 5;

  int32_t creature_count = 0;
  for (int32_t chunk_y = min_chunk_y; chunk_y <= max_chunk_y; ++chunk_y) {
    for (int32_t chunk_x = min_chunk_x; chunk_x <= max_chunk_x; ++chunk_x) {
      const auto *radius_chunk = map.getChunk(chunk_x, chunk_y, cz);
      if (!radius_chunk || !radius_chunk->hasCreatures()) {
        continue;
      }
      const int32_t base_x = chunk_x << 5;
      const int32_t base_y = chunk_y << 5;
      const int32_t local_min_x = std::max(0, (cx - radius) - base_x);
      const int32_t local_max_x = std::min(32, (cx + radius) - base_x + 1);
      const int32_t local_min_y = std::max(0, (cy - radius) - base_y);
      const int32_t local_max_y = std::min(32, (cy + radius) - base_y + 1);
      radius_chunk->forEachTileInRegion(
          local_min_x, local_min_y, local_max_x, local_max_y,
          [&](const Domain::Tile *t) {
            if (!t || !t->hasCreature()) {
              return;
            }
            if (split_spawns) {
              if (count_npcs ? t->hasNpc() : t->hasMonster()) {
                ++creature_count;
              }
            } else {
              creature_count += static_cast<int32_t>(t->getCreatureCount());
            }
          });
    }
  }
  return creature_count;
}

} // namespace

SpawnTintPass::SpawnTintPass(SpriteBatch &batch,
                             Services::SpriteManager &sprites)
    : sprite_batch_(batch), sprite_manager_(sprites) {}

void SpawnTintPass::queueCenterIndicator(float screen_x, float screen_y,
                                         float size, float alpha, bool is_npc) {
  const AtlasRegion dummy{};
  const uint32_t spawn_flag = static_cast<uint32_t>(
      is_npc ? Core::TileIndicatorType::NpcSpawn
             : Core::TileIndicatorType::Spawn);
  sprite_batch_.draw(std::round(screen_x), std::round(screen_y), size, size,
                     dummy, 1.0f, 1.0f, 1.0f, alpha, spawn_flag, 0u);
}

void SpawnTintPass::renderFromCollector(const OverlayCollector &collector,
                                        int floor_z, float floor_offset,
                                        float alpha, bool draw_radius_tint,
                                        SDL_GPUCopyPass *copy_pass) {
  if (collector.spawn_radii.empty()) {
    return;
  }

  // Use constant TILE_SIZE (32.0f) because the MVP matrix handles Zoom.
  constexpr float tile_size = Config::Rendering::TILE_SIZE;

  // 1. Render Radius Tints
  if (draw_radius_tint) {
    const AtlasRegion *white_pixel =
        sprite_manager_.getAtlasManager().getWhitePixel(copy_pass);
    if (white_pixel) {
      const float overlay_alpha =
          Config::Colors::SPAWN_RADIUS_TINT_FACTOR * alpha;
      for (const auto &entry : collector.spawn_radii) {
        if (entry.floor != floor_z || entry.radius < 1)
          continue;

        const float center_world_x = entry.center_x * tile_size - floor_offset;
        const float center_world_y = entry.center_y * tile_size - floor_offset;
        const float radius_px = (entry.radius * 2 + 1) * tile_size;
        const float top_left_x = center_world_x - entry.radius * tile_size;
        const float top_left_y = center_world_y - entry.radius * tile_size;

        const float r = entry.is_npc ? Config::Colors::NPC_SPAWN_RADIUS_TINT_R
                                     : Config::Colors::SPAWN_RADIUS_TINT_R;
        const float g = entry.is_npc ? Config::Colors::NPC_SPAWN_RADIUS_TINT_G
                                     : Config::Colors::SPAWN_RADIUS_TINT_G;
        const float b = entry.is_npc ? Config::Colors::NPC_SPAWN_RADIUS_TINT_B
                                     : Config::Colors::SPAWN_RADIUS_TINT_B;

        sprite_batch_.draw(top_left_x, top_left_y, radius_px, radius_px,
                           *white_pixel, r, g, b, overlay_alpha);
      }
    }
  }

  // 2. Render GPU Spawn Center Indicators (single source: spawn_radii)
  for (const auto &entry : collector.spawn_radii) {
    if (entry.floor != floor_z || !entry.draw_center_indicator)
      continue;

    const float world_x = entry.center_x * tile_size - floor_offset;
    const float world_y = entry.center_y * tile_size - floor_offset;

    queueCenterIndicator(world_x, world_y, tile_size, alpha, entry.is_npc);
  }
}

void SpawnTintPass::collectVisibleSpawns(const Domain::ChunkedMap &map,
                                         int floor_z,
                                         const VisibleBounds &bounds,
                                         OverlayCollector &collector,
                                         const Services::ViewSettings &settings,
                                         std::vector<Domain::Chunk *> &buffer) {
  if (!settings.show_spawns) {
    return;
  }

  const auto z16 = static_cast<int16_t>(floor_z);
  const Domain::FloorSpawnSummary &summary = map.getFloorSpawnSummary(z16);
  if (summary.max_finite_radius == 0) {
    return;
  }

  const bool split_spawns = map.getFormatProfile().usesSplitSpawns();

  // EXTENDED area for spawns whose radius extends into viewport (dynamic floor max)
  const int expand_radius = std::max(1, summary.max_finite_radius);
  VisibleBounds spawn_bounds = bounds.withFloorOffset(expand_radius);

  buffer.clear();
  map.getVisibleChunks(spawn_bounds.start_x, spawn_bounds.start_y,
                       spawn_bounds.end_x, spawn_bounds.end_y, z16, buffer);

  auto emitChunkSpawns = [&](const Domain::Chunk *chunk) {
    if (!chunk || !chunk->hasSpawns()) {
      return;
    }
    for (const Domain::Tile *tile : chunk->getSpawnTiles()) {
      if (!tile) {
        continue;
      }
      const Domain::Spawn *spawn = tile->getSpawn();
      if (!spawn) {
        continue;
      }
      const int32_t cx = tile->getX();
      const int32_t cy = tile->getY();
      const int16_t cz = tile->getZ();

      if (split_spawns) {
        bool center_drawn = false;
        if (spawn->hasMonsters()) {
          const int32_t mr = spawn->effectiveRadius(false, true);
          if (Domain::Spawn::isValidRadius(mr)) {
            const int32_t count =
                countCreaturesInFiniteRadius(map, cx, cy, cz, mr, true, false);
            collector.addSpawnRadius(cx, cy, cz, mr, count, false, true);
            center_drawn = true;
          }
        }
        if (spawn->hasNpcs()) {
          const int32_t nr = spawn->effectiveRadius(true, true);
          if (Domain::Spawn::isValidRadius(nr)) {
            const int32_t count =
                countCreaturesInFiniteRadius(map, cx, cy, cz, nr, true, true);
            collector.addSpawnRadius(cx, cy, cz, nr, count, true, !center_drawn);
          }
        }
      } else {
        const int32_t r = spawn->maxFiniteRadius();
        if (Domain::Spawn::isValidRadius(r)) {
          const int32_t count =
              countCreaturesInFiniteRadius(map, cx, cy, cz, r, false, false);
          collector.addSpawnRadius(cx, cy, cz, r, count, false, true);
        }
      }
    }
  };

  for (const Domain::Chunk *chunk : buffer) {
    emitChunkSpawns(chunk);
  }
}

} // namespace Rendering
} // namespace MapEditor
