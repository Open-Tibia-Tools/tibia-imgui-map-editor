#include "Rendering/Passes/GhostFloorRenderer.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Rendering/Backend/MultiDrawIndirectRenderer.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Map/TileRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Core/FloorIterator.h"
#include "Services/ViewSettings.h"
#include <cmath>
#include <cstdlib>

namespace MapEditor::Rendering {

GhostFloorRenderer::GhostFloorRenderer(TileRenderer &tile_renderer,
                                       SpriteBatch &batch,
                                       ChunkVisibilityManager &visibility,
                                       Services::SpriteManager &sprites)
    : tile_renderer_(tile_renderer), sprite_batch_(batch),
      chunk_visibility_(visibility), sprite_manager_(sprites) {
  chunk_strategy_ = std::make_unique<ChunkRenderingStrategy>(
      tile_renderer_, sprite_batch_, sprite_manager_);
}

GhostFloorRenderer::~GhostFloorRenderer() = default;

void GhostFloorRenderer::prepare(SDL_GPUCopyPass *copy_pass,
                                 const RenderContext &context) {
  ghost_floors_scratch_.clear();
  ghost_ranges_scratch_.clear();
  if (chunk_strategy_) {
    chunk_strategy_->getIndirectRenderer().clear();
  }

  if (!context.view_settings) {
    return;
  }

  const float zoom = context.camera.getZoom();
  const bool animate_items =
      !tile_renderer_.isLODActive() && context.view_settings->animate_items &&
      zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;
  const bool animate_creatures =
      !tile_renderer_.isLODActive() &&
      context.view_settings->animate_creatures &&
      zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;
  const uint64_t view_key = ChunkRenderingStrategy::computeViewKey(
      *context.view_settings, !tile_renderer_.canParallelPrewarm(),
      tile_renderer_.getCatalogEpoch(), tile_renderer_.getRenderParityFlags(),
      animate_items, animate_creatures);

  if (const auto ghost_higher = Core::FloorIterator::getGhostHigherFloor(
          context.current_floor, context.view_settings->ghost_higher_floors)) {
    prepareSingleFloor(copy_pass, context, *ghost_higher,
                       Core::FloorIterator::GHOST_ALPHA, view_key,
                       animate_items, animate_creatures);
  }

  if (const auto ghost_lower = Core::FloorIterator::getGhostLowerFloor(
          context.current_floor, context.view_settings->ghost_lower_floors)) {
    prepareSingleFloor(copy_pass, context, *ghost_lower,
                       Core::FloorIterator::GHOST_ALPHA, view_key,
                       animate_items, animate_creatures);
  }

  if (chunk_strategy_ && !ghost_ranges_scratch_.empty()) {
    auto &mdi = chunk_strategy_->getIndirectRenderer();
    size_t write_idx = 0u;
    for (GhostFloorBatch &gf : ghost_floors_scratch_) {
      const size_t src_begin = gf.first_range;
      const size_t src_end = src_begin + gf.range_count;
      gf.first_range = write_idx;
      size_t merged_count = 0u;

      for (size_t i = src_begin; i < src_end; ++i) {
        const TileDrawRange src = ghost_ranges_scratch_[i];
        const uint32_t cmd_idx = static_cast<uint32_t>(mdi.getCommandCount());
        mdi.addDrawRange(src.base_instance, src.instance_count);

        if (merged_count > 0u &&
            ghost_ranges_scratch_[write_idx - 1u].slab_index ==
                src.slab_index) {
          ++ghost_ranges_scratch_[write_idx - 1u].instance_count;
        } else {
          ghost_ranges_scratch_[write_idx++] = TileDrawRange{
              .slab_index = src.slab_index,
              .base_instance = cmd_idx,
              .instance_count = 1u,
          };
          ++merged_count;
        }
      }
      gf.range_count = merged_count;
    }
    ghost_ranges_scratch_.resize(write_idx);

    if (mdi.getCommandCount() > 0u && copy_pass != nullptr &&
        context.gpu_device != nullptr) {
      if (!mdi.isInitialized()) {
        (void)mdi.initialize(*context.gpu_device);
      }
      (void)mdi.prepareIndirectDraws(copy_pass, context.staging_ring);
    }
  }
}

void GhostFloorRenderer::prepareSingleFloor(SDL_GPUCopyPass *copy_pass,
                                            const RenderContext &context,
                                            int ghost_floor, float alpha,
                                            uint64_t view_key,
                                            bool animate_items,
                                            bool animate_creatures) {
  const float floor_offset =
      Core::FloorIterator::getFloorOffset(context.current_floor, ghost_floor);
  const int floor_diff_val =
      std::abs(static_cast<int>(std::lround(floor_offset / TILE_SIZE)));
  const VisibleBounds floor_bounds =
      context.visible_bounds.withFloorOffset(floor_diff_val);

  chunk_visibility_.update(context.map, floor_bounds,
                           static_cast<int8_t>(ghost_floor), floor_offset);

  const auto &visible_chunks = chunk_visibility_.getVisibleChunks();
  if (visible_chunks.empty()) {
    return;
  }

  int tiles_rendered = 0;

  // Ghost floors always build/draw from static GPU chunk buffers; temporarily
  // clear selection tinting so 50% darkening can never bake into caches.
  TileRenderer::ScopedSelectionClear selection_guard(tile_renderer_);

  GhostFloorBatch pass{};
  pass.floor_offset = floor_offset;
  pass.alpha = alpha;
  pass.first_range = ghost_ranges_scratch_.size();

  for (const VisibleChunk &vc : visible_chunks) {
    Domain::Chunk *chunk = vc.chunk;
    if (!chunk) {
      continue;
    }

    ChunkRenderingStrategy::Context chunk_ctx(
        context.state, context.anim_ticks, context.missing_sprites_buffer,
        tiles_rendered, ghost_floor, floor_offset, *chunk, view_key,
        animate_items, animate_creatures);

    auto *cached = chunk_strategy_->renderCached(
        *chunk, chunk_ctx, copy_pass, context.staging_ring);
    if (cached && cached->instance_count > 0u &&
        cached->slab_index != ChunkSpriteCache::INVALID_SLOT &&
        context.state.chunk_cache.getSlabBuffer(cached->slab_index) !=
            nullptr) {
      ghost_ranges_scratch_.push_back(TileDrawRange{
          cached->slab_index, cached->base_instance, cached->instance_count});
      ++pass.range_count;
    }
  }

  if (pass.range_count > 0u) {
    ghost_floors_scratch_.push_back(pass);
  }
}

void GhostFloorRenderer::record(SDL_GPUCommandBuffer *cmd,
                                SDL_GPURenderPass *render_pass,
                                SDL_GPUTextureFormat target_format,
                                const RenderContext &context) {
  if (ghost_floors_scratch_.empty() || !chunk_strategy_ || cmd == nullptr ||
      render_pass == nullptr ||
      target_format == SDL_GPU_TEXTUREFORMAT_INVALID) {
    return;
  }

  const auto &cache = context.state.chunk_cache;
  const auto &mdi = chunk_strategy_->getIndirectRenderer();
  for (const GhostFloorBatch &gf : ghost_floors_scratch_) {
    if (gf.range_count == 0u) {
      continue;
    }

    sprite_batch_.beginTiles(context.mvp_matrix,
                             glm::vec2(gf.floor_offset, gf.floor_offset),
                             AlphaBlendMode::PreserveDest);
    sprite_batch_.setGlobalTint(1.0f, 1.0f, 1.0f, gf.alpha);
    sprite_batch_.recordTileSetup(
        cmd, render_pass, sprite_manager_.getAtlasManager(),
        sprite_manager_.getSpriteLUT(), target_format);

    for (size_t i = 0; i < gf.range_count; ++i) {
      const TileDrawRange &r = ghost_ranges_scratch_[gf.first_range + i];
      if (r.instance_count == 0u) {
        continue;
      }
      SDL_GPUBuffer *slab_buf = cache.getSlabBuffer(r.slab_index);
      if (slab_buf == nullptr) {
        continue;
      }
      const uint32_t draw_calls = mdi.drawIndirect(
          render_pass, slab_buf, r.base_instance, r.instance_count);
      const uint32_t total_instances =
          mdi.getTotalInstances(r.base_instance, r.instance_count);
      sprite_batch_.recordDrawStats(draw_calls, total_instances);
    }
  }
}

} // namespace MapEditor::Rendering
