#include "Rendering/Passes/TerrainPass.h"
#include "Core/Config.h"
#include "Rendering/Frame/FrameDataCollector.h"
#include "Rendering/Map/TileRenderer.h"
#include "Rendering/Passes/ShadeRenderer.h"
#include "Rendering/Passes/SpawnTintPass.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Rendering/Visibility/ChunkVisibilityManager.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/ViewSettings.h"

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
  spawn_renderer_ =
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
      context.current_floor, show_all_floors);

  last_floor_ = context.current_floor;
  was_show_all_floors_ = show_all_floors;

  const AtlasRegion *white_pixel =
      sprite_manager_.getAtlasManager().getWhitePixel();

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

  const FloorRange floor_range = FloorIterator::calculateRangeWithToggle(
      context.current_floor, context.view_settings->show_all_floors);
  const int floor_diff_val = floor_range.start_z - floor;

  const VisibleBounds floor_bounds =
      context.visible_bounds.withFloorOffset(floor_diff_val);

  const float floor_offset =
      FloorIterator::getFloorOffset(context.current_floor, floor);

  const float zoom = context.camera.getZoom();
  tile_renderer_.setZoom(zoom);
  context.state.last_zoom = zoom;

  chunk_visibility_.update(context.map, floor_bounds,
                           static_cast<int8_t>(floor), floor_offset);

  const bool show_spawn_overlays =
      !is_lod_active_ || LODPolicy::SHOW_SPAWN_LABELS;
  if (show_spawn_overlays && context.view_settings->show_spawns) {
    frame_data_collector_.collectSpawns(context.map, floor, floor_bounds,
                                        context.state.overlay_collector,
                                        *context.view_settings);
  }

  const auto &visible_chunks = chunk_visibility_.getVisibleChunks();
  const uint64_t view_key = ChunkRenderingStrategy::computeViewKey(
      *context.view_settings, !tile_renderer_.canParallelPrewarm());
  const bool animate_items =
      !is_lod_active_ && context.view_settings->animate_items &&
      zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;
  const bool animate_creatures =
      !is_lod_active_ && context.view_settings->animate_creatures &&
      zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;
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

    // Flush any pending shade/overlay sprites before entering Tile Batch mode
    sprite_batch_.end(sprite_manager_.getAtlasManager());
    sprite_batch_.beginTileBatch(context.mvp_matrix,
                                 sprite_manager_.getAtlasManager(),
                                 sprite_manager_.getSpriteLUT(),
                                 floor_offset_vec);

    for (const VisibleChunk &vc : visible_chunks) {
      Domain::Chunk *chunk = vc.chunk;
      const bool needs_dynamic = tile_renderer_.hasSelectionOverlap(
          chunk->world_x, chunk->world_y, floor);

        ChunkRenderingStrategy::Context chunk_ctx(
            context.state, context.anim_ticks, context.missing_sprites_buffer,
            tiles_rendered, floor, floor_offset, *chunk, view_key,
            animate_items, animate_creatures);

      if (needs_dynamic) {
        // Flush cached MDI run, render this chunk dynamically in exact
        // Painter's Algorithm slot, then resume cached Tile Batch mode.
        sprite_batch_.endTileBatch();
        sprite_batch_.begin(context.mvp_matrix);
        chunk_strategy_->renderDynamic(*chunk, chunk_ctx);
        sprite_batch_.end(sprite_manager_.getAtlasManager());
        sprite_batch_.beginTileBatch(context.mvp_matrix,
                                     sprite_manager_.getAtlasManager(),
                                     sprite_manager_.getSpriteLUT(),
                                     floor_offset_vec);
      } else {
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

    sprite_batch_.endTileBatch();
    sprite_batch_.begin(context.mvp_matrix);
  }

  frame_data_collector_.collectWaypoints(context.map, floor, floor_bounds,
                                         context.state.overlay_collector,
                                         *context.view_settings, floor_offset);

  if (show_spawn_overlays && context.view_settings->show_spawns &&
      context.view_settings->show_spawn_radius && spawn_renderer_) {
    spawn_renderer_->renderFromCollector(context.state.overlay_collector, floor,
                                         floor_offset, 1.0f);
  }
}

} // namespace Rendering
} // namespace MapEditor
