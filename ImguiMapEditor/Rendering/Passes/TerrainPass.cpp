#include "Rendering/Passes/TerrainPass.h"
#include "Core/Config.h"
#include "Core/TileIndicatorTypes.h"
#include "Domain/ITileOverrideProvider.h"
#include "Rendering/Frame/FrameDataCollector.h"
#include "Rendering/Map/TileRenderer.h"
#include "Rendering/Passes/ShadeRenderer.h"
#include "Rendering/Passes/SpawnTintPass.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Rendering/Visibility/ChunkVisibilityManager.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/ViewSettings.h"
#include <cmath>
#include <cstdlib>

namespace MapEditor {
namespace Rendering {

TerrainPass::TerrainPass(TileRenderer &tile_renderer,
                         ChunkVisibilityManager &visibility, SpriteBatch &batch,
                         Services::SpriteManager &sprite_manager,
                         FrameDataCollector &frame_data_collector)
    : tile_renderer_(tile_renderer), chunk_visibility_(visibility),
      sprite_batch_(batch), sprite_manager_(sprite_manager),
      frame_data_collector_(frame_data_collector) {
  shade_renderer_ = std::make_unique<ShadeRenderer>();
  spawn_tint_pass_ =
      std::make_unique<SpawnTintPass>(sprite_batch_, sprite_manager_);
  chunk_strategy_ = std::make_unique<ChunkRenderingStrategy>(
      tile_renderer_, sprite_batch_, sprite_manager);
  was_lod_active_ = false;
}

TerrainPass::~TerrainPass() = default;

void TerrainPass::setLODMode(bool enabled) {
  is_lod_active_ = enabled;
  tile_renderer_.setLODMode(enabled);
}

void TerrainPass::render(const RenderContext &context) {
  if (!context.view_settings)
    return;

  // Advance chunk arena frame ring for safe deferred block recycling
  context.state.chunk_cache.advanceFrame();

  const bool show_all_floors = context.view_settings->show_all_floors;
  const FloorRange floor_range = FloorIterator::calculateRangeWithToggle(
      context.current_floor, show_all_floors,
      context.view_settings->floor_visibility_mode);

  last_floor_ = context.current_floor;
  was_show_all_floors_ = show_all_floors;

  const AtlasRegion *white_pixel =
      sprite_manager_.getAtlasManager().getWhitePixel();

  // Keep cached TileRenderer selection bounds synchronized with live provider
  tile_renderer_.refreshSelectionBounds();

  sprite_batch_.begin(context.mvp_matrix);

  // RME-style multi-floor rendering: back to front (strict Painter's Algorithm)
  for (int map_z = floor_range.start_z; map_z >= floor_range.super_end_z;
       map_z--) {
    const bool show_shade = context.view_settings->show_shade;
    if (white_pixel && shade_renderer_ &&
        FloorIterator::shouldDrawShade(map_z, floor_range, show_shade)) {
      shade_renderer_->render(*context.sprite_batch, context.camera,
                              context.viewport_width, context.viewport_height,
                              *white_pixel);
    }

    if (FloorIterator::shouldRenderFloor(map_z, floor_range)) {
      renderMainFloor(context, map_z);
    }
  }

  sprite_batch_.end(sprite_manager_.getAtlasManager());
}

void TerrainPass::renderMainFloor(const RenderContext &context, int floor) {
  was_lod_active_ = is_lod_active_;

  const float floor_offset =
      FloorIterator::getFloorOffset(context.current_floor, floor);
  const int floor_diff_val = std::abs(
      static_cast<int>(std::lround(floor_offset / Config::Rendering::TILE_SIZE)));

  const VisibleBounds floor_bounds =
      context.visible_bounds.withFloorOffset(floor_diff_val);

  const float zoom = context.camera.getZoom();
  tile_renderer_.setZoom(zoom);
  context.state.last_zoom = zoom;

  chunk_visibility_.update(context.map, floor_bounds,
                           static_cast<int8_t>(floor), floor_offset);

  const bool show_spawn_overlays =
      !context.view_settings->show_as_minimap &&
      context.view_settings->show_spawns &&
      (!is_lod_active_ || LODPolicy::SHOW_SPAWN_LABELS);
  if (show_spawn_overlays) {
    frame_data_collector_.collectSpawns(context.map, floor, floor_bounds,
                                        context.state.overlay_collector,
                                        *context.view_settings);
  }

  const auto &visible_chunks = chunk_visibility_.getVisibleChunks();
  const bool animate_items =
      !is_lod_active_ && context.view_settings->animate_items &&
      zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;
  const bool animate_creatures =
      !is_lod_active_ && context.view_settings->animate_creatures &&
      zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;
  const uint64_t view_key = ChunkRenderingStrategy::computeViewKey(
      *context.view_settings, !tile_renderer_.canParallelPrewarm(),
      tile_renderer_.getCatalogEpoch(), tile_renderer_.getRenderParityFlags(),
      tile_renderer_.getUseWallHookFallback(), animate_items,
      animate_creatures);
  const bool is_main_floor = (floor == context.current_floor);
  const bool collect_tooltips =
      is_main_floor && !is_lod_active_ && context.view_settings->show_tooltips;

  // Apply floor_offset via uFloorOffset uniform before uMVP so cached chunk
  // geometry is independent of current_floor AND matches dynamic CPU float math.
  const glm::vec2 floor_offset_vec(floor_offset, floor_offset);

  int tiles_rendered = 0;

  if (!visible_chunks.empty()) {
    chunk_strategy_->prewarmColdChunks(
        visible_chunks, context.state, context.anim_ticks,
        context.missing_sprites_buffer, floor, view_key, animate_items);

    // Flush any pending shade/overlay sprites before entering chunk loop.
    // Switch lazily between TileBatch and SpriteBatch only when the next chunk
    // requires a different mode to collapse consecutive runs and skip trailing binds.
    sprite_batch_.end(sprite_manager_.getAtlasManager());
    enum class ChunkBatchMode { None, Tile, Sprite };
    ChunkBatchMode batch_mode = ChunkBatchMode::None;

    const ISelectionDataProvider *selection_provider =
        tile_renderer_.getSelectionProvider();
    const bool has_selection =
        selection_provider && selection_provider->hasSelection();
    const uint64_t sel_rev =
        has_selection ? selection_provider->getSelectionRevision() : 0u;
    const Domain::ITileOverrideProvider *tile_overrides =
        tile_renderer_.getTileOverrideProvider();
    const auto floor_i16 = static_cast<int16_t>(floor);

    for (const VisibleChunk &vc : visible_chunks) {
      Domain::Chunk *chunk = vc.chunk;
      const int32_t chunk_x = chunk->world_x >> 5;
      const int32_t chunk_y = chunk->world_y >> 5;
      const bool chunk_has_sel =
          has_selection &&
          selection_provider->hasSelectionInChunk(chunk_x, chunk_y, floor);
      const bool chunk_has_override =
          tile_overrides &&
          tile_overrides->hasOverridesInChunk(chunk_x, chunk_y, floor_i16);
      // Only revision-0 selection providers (e.g. ForceDynamic parity mocks)
      // or chunks with active virtual tile overrides bypass GPU MDI caching.
      const bool needs_dynamic =
          (chunk_has_sel && (sel_rev == 0u)) || chunk_has_override;

      ChunkRenderingStrategy::Context chunk_ctx(
          context.state, context.anim_ticks, context.missing_sprites_buffer,
          tiles_rendered, floor, floor_offset, *chunk, view_key,
          animate_items, animate_creatures);
      chunk_ctx.selection_revision = chunk_has_sel ? sel_rev : 0u;

      if (needs_dynamic) {
        if (batch_mode == ChunkBatchMode::Tile) {
          sprite_batch_.endTileBatch();
        }
        if (batch_mode != ChunkBatchMode::Sprite) {
          sprite_batch_.begin(context.mvp_matrix);
          batch_mode = ChunkBatchMode::Sprite;
        }
        chunk_strategy_->renderDynamic(*chunk, chunk_ctx);
      } else {
        if (batch_mode == ChunkBatchMode::Sprite) {
          sprite_batch_.end(sprite_manager_.getAtlasManager());
        }
        if (batch_mode != ChunkBatchMode::Tile) {
          sprite_batch_.beginTileBatch(context.mvp_matrix,
                                       sprite_manager_.getAtlasManager(),
                                       sprite_manager_.getSpriteLUT(),
                                       floor_offset_vec);
          batch_mode = ChunkBatchMode::Tile;
        }
        auto *cached = chunk_strategy_->renderCached(*chunk, chunk_ctx);

        // Lightweight O(spawns + tooltips) overlay collection for current floor
        if (is_main_floor) {
          if (chunk->hasSpawns()) {
            for (const Domain::Tile *st : chunk->getSpawnTiles()) {
              if (!st)
                continue;
              const float sx =
                  static_cast<float>(st->getX()) * Config::Rendering::TILE_SIZE -
                  floor_offset;
              const float sy =
                  static_cast<float>(st->getY()) * Config::Rendering::TILE_SIZE -
                  floor_offset;
              context.state.overlay_collector.addSpawn(st, sx, sy);
            }
          }
          if (collect_tooltips && cached && !cached->tooltip_tiles.empty()) {
            for (const Domain::Tile *tt : cached->tooltip_tiles) {
              const float sx =
                  static_cast<float>(tt->getX()) * Config::Rendering::TILE_SIZE -
                  floor_offset;
              const float sy =
                  static_cast<float>(tt->getY()) * Config::Rendering::TILE_SIZE -
                  floor_offset;
              context.state.overlay_collector.addTooltip(tt, sx, sy);
            }
          }
        }
      }
    }

    if (batch_mode == ChunkBatchMode::Tile) {
      sprite_batch_.endTileBatch();
    }
    if (batch_mode != ChunkBatchMode::Sprite) {
      sprite_batch_.begin(context.mvp_matrix);
    }
  }

  if (show_spawn_overlays && spawn_tint_pass_) {
    spawn_tint_pass_->renderFromCollector(
        context.state.overlay_collector, floor, floor_offset, 1.0f,
        context.view_settings->show_spawn_radius);
  }

  if (!context.view_settings->show_as_minimap &&
      context.view_settings->show_towns) {
    const AtlasRegion dummy{};
    const uint32_t town_flag =
        static_cast<uint32_t>(Core::TileIndicatorType::TownTemple);
    for (const auto &town : context.map.getTowns()) {
      const auto &tp = town.temple_position;
      if (tp.x <= 0 || tp.y <= 0 || tp.z != floor ||
          tp.x < floor_bounds.start_x || tp.x > floor_bounds.end_x ||
          tp.y < floor_bounds.start_y || tp.y > floor_bounds.end_y) {
        continue;
      }
      const float sx =
          std::round(static_cast<float>(tp.x) * Config::Rendering::TILE_SIZE -
                     floor_offset);
      const float sy =
          std::round(static_cast<float>(tp.y) * Config::Rendering::TILE_SIZE -
                     floor_offset);
      sprite_batch_.draw(sx, sy, Config::Rendering::TILE_SIZE,
                         Config::Rendering::TILE_SIZE, dummy, 1.0f, 1.0f, 1.0f,
                         1.0f, town_flag, 0u);
    }
  }

  if (!context.view_settings->show_as_minimap &&
      context.view_settings->show_waypoints) {
    const AtlasRegion dummy{};
    const uint32_t wp_flag =
        static_cast<uint32_t>(Core::TileIndicatorType::Waypoint);
    for (const auto &wp : context.map.getWaypoints()) {
      const auto &pos = wp.position;
      if (pos.x <= 0 || pos.y <= 0 || pos.z != floor ||
          pos.x < floor_bounds.start_x || pos.x > floor_bounds.end_x ||
          pos.y < floor_bounds.start_y || pos.y > floor_bounds.end_y) {
        continue;
      }
      const float sx =
          std::round(static_cast<float>(pos.x) * Config::Rendering::TILE_SIZE -
                     floor_offset);
      const float sy =
          std::round(static_cast<float>(pos.y) * Config::Rendering::TILE_SIZE -
                     floor_offset);
      sprite_batch_.draw(sx, sy, Config::Rendering::TILE_SIZE,
                         Config::Rendering::TILE_SIZE, dummy, 1.0f, 1.0f, 1.0f,
                         1.0f, wp_flag, 0u);
    }
  }

  if (is_main_floor) {
    frame_data_collector_.collectWaypoints(context.map, floor, floor_bounds,
                                           context.state.overlay_collector,
                                           *context.view_settings,
                                           floor_offset);
  }
}

} // namespace Rendering
} // namespace MapEditor
