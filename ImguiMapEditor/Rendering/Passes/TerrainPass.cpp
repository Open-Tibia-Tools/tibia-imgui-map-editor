#include "Rendering/Passes/TerrainPass.h"

#include "Core/Config.h"
#include "Core/TileIndicatorTypes.h"
#include "Domain/Chunk.h"
#include "Domain/ITileOverrideProvider.h"
#include "Rendering/Backend/MultiDrawIndirectRenderer.h"
#include "Rendering/Backend/SpriteBatch.h"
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
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>

namespace MapEditor::Rendering {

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

void TerrainPass::closeActiveSpriteSegment(bool &segment_open) {
  if (!segment_open) {
    return;
  }
  const uint32_t seg_id = sprite_batch_.endSegment();
  segment_open = false;
  if (seg_id != UINT32_MAX) {
    draw_ops_scratch_.push_back(DrawOp{DrawOp::Kind::SpriteSegment, seg_id});
  }
}

void TerrainPass::prepare(SDL_GPUCopyPass *copy_pass,
                          const RenderContext &context) {
  slab_runs_scratch_.clear();
  tile_batches_scratch_.clear();
  draw_ops_scratch_.clear();
  last_chunk_count_ = 0u;
  if (chunk_strategy_) {
    chunk_strategy_->getIndirectRenderer().clear();
  }

  if (!context.view_settings) {
    return;
  }

  // Advance chunk arena frame ring for safe deferred block recycling
  context.state.chunk_cache.advanceFrame();

  const bool show_all_floors = context.view_settings->show_all_floors;
  const FloorRange floor_range = FloorIterator::calculateRangeWithToggle(
      context.current_floor, show_all_floors,
      context.view_settings->floor_visibility_mode);

  last_floor_ = context.current_floor;
  was_show_all_floors_ = show_all_floors;

  const AtlasRegion *white_pixel =
      sprite_manager_.getAtlasManager().getWhitePixel(copy_pass);

  // In Classic mode, keep cached TileRenderer selection bounds synchronized.
  // In Modern mode, suppress selection darkening across both cached and dynamic
  // paths so selection edits cause zero chunk VBO rebuilds while preserving
  // exact renderCached == renderDynamic parity.
  std::optional<TileRenderer::ScopedSelectionClear> modern_selection_guard;
  if (!classic_selection_shade_) {
    modern_selection_guard.emplace(tile_renderer_);
  } else {
    tile_renderer_.refreshSelectionBounds();
  }

  bool segment_open = false;

  // RME-style multi-floor rendering: back to front (strict Painter's Algorithm)
  for (int map_z = floor_range.start_z; map_z >= floor_range.super_end_z;
       map_z--) {
    const bool show_shade = context.view_settings->show_shade;
    if (white_pixel && shade_renderer_ &&
        FloorIterator::shouldDrawShade(map_z, floor_range, show_shade)) {
      if (!segment_open) {
        sprite_batch_.beginSegment(context.mvp_matrix,
                                   AlphaBlendMode::PreserveDest);
        segment_open = true;
      }
      shade_renderer_->render(*context.sprite_batch, context.camera,
                              context.viewport_width, context.viewport_height,
                              *white_pixel);
    }

    if (FloorIterator::shouldRenderFloor(map_z, floor_range)) {
      prepareMainFloor(copy_pass, context, map_z, segment_open);
    }
  }

  closeActiveSpriteSegment(segment_open);

  if (chunk_strategy_) {
    auto &mdi = chunk_strategy_->getIndirectRenderer();
    if (mdi.getCommandCount() > 0u && copy_pass != nullptr &&
        context.gpu_device != nullptr) {
      if (!mdi.isInitialized()) {
        (void)mdi.initialize(*context.gpu_device);
      }
      (void)mdi.prepareIndirectDraws(copy_pass, context.staging_ring);
    }
  }
}

void TerrainPass::prepareMainFloor(SDL_GPUCopyPass *copy_pass,
                                   const RenderContext &context, int floor,
                                   bool &segment_open) {
  was_lod_active_ = is_lod_active_;

  const float floor_offset =
      FloorIterator::getFloorOffset(context.current_floor, floor);
  const int floor_diff_val = std::abs(static_cast<int>(
      std::lround(floor_offset / Config::Rendering::TILE_SIZE)));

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
      animate_items, animate_creatures);
  const bool is_main_floor = (floor == context.current_floor);
  const bool collect_tooltips =
      is_main_floor && !is_lod_active_ && context.view_settings->show_tooltips;

  const glm::vec2 floor_offset_vec(floor_offset, floor_offset);
  int tiles_rendered = 0;

  const Domain::ITileOverrideProvider *tile_overrides =
      tile_renderer_.getTileOverrideProvider();
  const auto floor_i16 = static_cast<int16_t>(floor);
  const int32_t min_cx = floor_bounds.start_x >> 5;
  const int32_t min_cy = floor_bounds.start_y >> 5;
  const int32_t max_cx = floor_bounds.end_x >> 5;
  const int32_t max_cy = floor_bounds.end_y >> 5;

  virtual_override_chunks_scratch_.clear();
  if (tile_overrides) {
    tile_overrides->collectOverrideChunks(min_cx, min_cy, max_cx, max_cy,
                                          floor_i16,
                                          virtual_override_chunks_scratch_);
  }

  if (!visible_chunks.empty() || !virtual_override_chunks_scratch_.empty()) {
    if (!visible_chunks.empty()) {
      chunk_strategy_->prewarmColdChunks(
          visible_chunks, context.state, context.anim_ticks,
          context.missing_sprites_buffer, floor, view_key, animate_items,
          copy_pass, context.staging_ring);
    }

    render_chunks_scratch_.clear();
    render_chunks_scratch_.reserve(visible_chunks.size() +
                                   virtual_override_chunks_scratch_.size());
    for (const VisibleChunk &vc : visible_chunks) {
      if (vc.chunk) {
        render_chunks_scratch_.push_back(RenderChunkSlot{
            vc.chunk, vc.chunk->world_x >> 5, vc.chunk->world_y >> 5});
      }
    }
    bool added_virtual = false;
    for (const auto &[vcx, vcy] : virtual_override_chunks_scratch_) {
      if (vcx < min_cx || vcx > max_cx || vcy < min_cy || vcy > max_cy) {
        continue;
      }
      const bool already_present = std::any_of(
          render_chunks_scratch_.begin(), render_chunks_scratch_.end(),
          [vcx, vcy](const RenderChunkSlot &s) noexcept {
            return s.chunk_x == vcx && s.chunk_y == vcy;
          });
      if (!already_present) {
        render_chunks_scratch_.push_back(RenderChunkSlot{nullptr, vcx, vcy});
        added_virtual = true;
      }
    }
    if (added_virtual) {
      std::sort(render_chunks_scratch_.begin(), render_chunks_scratch_.end(),
                [](const RenderChunkSlot &a, const RenderChunkSlot &b) noexcept {
                  if (a.chunk_y != b.chunk_y) {
                    return a.chunk_y < b.chunk_y;
                  }
                  return a.chunk_x < b.chunk_x;
                });
    }

    enum class ChunkBatchMode { None, Tile, Sprite };
    ChunkBatchMode batch_mode =
        segment_open ? ChunkBatchMode::Sprite : ChunkBatchMode::None;
    size_t current_tile_batch = 0u;

    auto flushTileRun = [&]() {
      if (batch_mode == ChunkBatchMode::Tile) {
        if (tile_batches_scratch_[current_tile_batch].slab_run_count > 0u) {
          draw_ops_scratch_.push_back(
              DrawOp{DrawOp::Kind::TileBatch,
                     static_cast<uint32_t>(current_tile_batch)});
        }
        batch_mode = ChunkBatchMode::None;
      }
    };

    const ISelectionDataProvider *selection_provider =
        tile_renderer_.getSelectionProvider();
    const bool has_selection =
        selection_provider && selection_provider->hasSelection();
    const uint64_t sel_rev =
        has_selection ? selection_provider->getSelectionRevision() : 0u;
    const AnimationTicks effective_virtual_ticks = AnimationTicks::calculate(
        animate_items ? context.anim_ticks.global_ms : 0,
        animate_creatures ? context.anim_ticks.creature_ms : 0);

    for (const RenderChunkSlot &slot : render_chunks_scratch_) {
      if (!slot.chunk) {
        flushTileRun();
        if (batch_mode != ChunkBatchMode::Sprite) {
          sprite_batch_.beginSegment(context.mvp_matrix,
                                     AlphaBlendMode::PreserveDest);
          batch_mode = ChunkBatchMode::Sprite;
          segment_open = true;
        }
        const float cx_screen =
            static_cast<float>(slot.chunk_x * Domain::Chunk::SIZE) *
                Config::Rendering::TILE_SIZE -
            floor_offset;
        const float cy_screen =
            static_cast<float>(slot.chunk_y * Domain::Chunk::SIZE) *
                Config::Rendering::TILE_SIZE -
            floor_offset;
        tile_renderer_.queueVirtualOverrideChunk(
            slot.chunk_x, slot.chunk_y, floor, cx_screen, cy_screen, 1.0f,
            effective_virtual_ticks, context.missing_sprites_buffer,
            &context.state.overlay_collector, 1.0f);
        ++last_chunk_count_;
        continue;
      }

      Domain::Chunk *chunk = slot.chunk;
      const int32_t chunk_x = slot.chunk_x;
      const int32_t chunk_y = slot.chunk_y;
      const bool chunk_has_sel =
          has_selection &&
          selection_provider->hasSelectionInChunk(chunk_x, chunk_y, floor);
      const bool chunk_has_override =
          tile_overrides &&
          tile_overrides->hasOverridesInChunk(chunk_x, chunk_y, floor_i16);
      const bool needs_dynamic =
          (chunk_has_sel && (sel_rev == 0u)) || chunk_has_override;

      ChunkRenderingStrategy::Context chunk_ctx(
          context.state, context.anim_ticks, context.missing_sprites_buffer,
          tiles_rendered, floor, floor_offset, *chunk, view_key, animate_items,
          animate_creatures);
      chunk_ctx.selection_revision = chunk_has_sel ? sel_rev : 0u;

      if (needs_dynamic) {
        flushTileRun();
        if (batch_mode != ChunkBatchMode::Sprite) {
          sprite_batch_.beginSegment(context.mvp_matrix,
                                     AlphaBlendMode::PreserveDest);
          batch_mode = ChunkBatchMode::Sprite;
          segment_open = true;
        }
        chunk_strategy_->renderDynamic(*chunk, chunk_ctx);
        ++last_chunk_count_;
      } else {
        if (batch_mode == ChunkBatchMode::Sprite) {
          closeActiveSpriteSegment(segment_open);
          batch_mode = ChunkBatchMode::None;
        }
        auto *cached = chunk_strategy_->renderCached(
            *chunk, chunk_ctx, copy_pass, context.staging_ring);
        if (cached && cached->instance_count > 0u &&
            cached->slab_index != ChunkSpriteCache::INVALID_SLOT &&
            context.state.chunk_cache.getSlabBuffer(cached->slab_index) !=
                nullptr) {
          if (batch_mode != ChunkBatchMode::Tile) {
            current_tile_batch = tile_batches_scratch_.size();
            tile_batches_scratch_.push_back(TileBatchRun{
                floor_offset_vec, slab_runs_scratch_.size(), 0u});
            batch_mode = ChunkBatchMode::Tile;
          }
          auto &mdi = chunk_strategy_->getIndirectRenderer();
          const uint32_t cmd_idx = static_cast<uint32_t>(mdi.getCommandCount());
          mdi.addDrawRange(cached->base_instance, cached->instance_count);

          TileBatchRun &run = tile_batches_scratch_[current_tile_batch];
          if (run.slab_run_count > 0u &&
              slab_runs_scratch_.back().slab_index == cached->slab_index) {
            slab_runs_scratch_.back().cmd_count += 1u;
            slab_runs_scratch_.back().total_instances += cached->instance_count;
          } else {
            slab_runs_scratch_.push_back(SlabDrawRun{
                cached->slab_index, cmd_idx, 1u, cached->instance_count});
            ++run.slab_run_count;
          }
          ++last_chunk_count_;
        }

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

    flushTileRun();
  }

  auto ensureOverlaySegment = [&]() {
    if (!segment_open) {
      sprite_batch_.beginSegment(context.mvp_matrix,
                                 AlphaBlendMode::PreserveDest);
      segment_open = true;
    }
  };

  if (show_spawn_overlays && spawn_tint_pass_ &&
      !context.state.overlay_collector.spawn_radii.empty()) {
    ensureOverlaySegment();
    spawn_tint_pass_->renderFromCollector(
        context.state.overlay_collector, floor, floor_offset, 1.0f,
        context.view_settings->show_spawn_radius, copy_pass);
  }

  if (!context.view_settings->show_as_minimap &&
      context.view_settings->show_towns && !context.map.getTowns().empty()) {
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
      ensureOverlaySegment();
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
      context.view_settings->show_waypoints &&
      !context.map.getWaypoints().empty()) {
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
      ensureOverlaySegment();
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

void TerrainPass::record(SDL_GPUCommandBuffer *cmd,
                         SDL_GPURenderPass *render_pass,
                         SDL_GPUTextureFormat target_format,
                         const RenderContext &context) {
  if (cmd == nullptr || render_pass == nullptr ||
      target_format == SDL_GPU_TEXTUREFORMAT_INVALID) {
    return;
  }

  const auto &cache = context.state.chunk_cache;
  const auto &atlas = sprite_manager_.getAtlasManager();
  const auto &lut = sprite_manager_.getSpriteLUT();

  for (const DrawOp &op : draw_ops_scratch_) {
    if (op.kind == DrawOp::Kind::SpriteSegment) {
      sprite_batch_.recordSegment(op.index, cmd, render_pass, atlas,
                                  target_format);
      continue;
    }

    const TileBatchRun &run = tile_batches_scratch_[op.index];
    if (run.slab_run_count == 0u || !chunk_strategy_) {
      continue;
    }

    sprite_batch_.beginTiles(context.mvp_matrix, run.floor_offset,
                             AlphaBlendMode::PreserveDest);
    sprite_batch_.recordTileSetup(cmd, render_pass, atlas, lut, target_format);

    const auto &mdi = chunk_strategy_->getIndirectRenderer();
    for (size_t i = 0; i < run.slab_run_count; ++i) {
      const SlabDrawRun &sr = slab_runs_scratch_[run.first_slab_run + i];
      if (sr.cmd_count == 0u) {
        continue;
      }
      SDL_GPUBuffer *slab_buf = cache.getSlabBuffer(sr.slab_index);
      if (slab_buf == nullptr) {
        continue;
      }
      const uint32_t draw_calls =
          mdi.drawIndirect(render_pass, slab_buf, sr.offset_cmds, sr.cmd_count);
      sprite_batch_.recordDrawStats(draw_calls, sr.total_instances);
    }
  }
}

} // namespace MapEditor::Rendering
