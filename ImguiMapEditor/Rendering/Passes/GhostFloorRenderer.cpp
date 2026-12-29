#include "Rendering/Passes/GhostFloorRenderer.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Map/TileRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Rendering/Visibility/FloorIterator.h"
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

  if (const auto ghost_higher = FloorIterator::getGhostHigherFloor(
          context.current_floor, context.view_settings->ghost_higher_floors)) {
    prepareSingleFloor(copy_pass, context, *ghost_higher,
                       FloorIterator::GHOST_ALPHA, view_key);
  }

  if (const auto ghost_lower = FloorIterator::getGhostLowerFloor(
          context.current_floor, context.view_settings->ghost_lower_floors)) {
    prepareSingleFloor(copy_pass, context, *ghost_lower,
                       FloorIterator::GHOST_ALPHA, view_key);
  }
}

void GhostFloorRenderer::prepareSingleFloor(SDL_GPUCopyPass *copy_pass,
                                            const RenderContext &context,
                                            int ghost_floor, float alpha,
                                            uint64_t view_key) {
  const float floor_offset =
      FloorIterator::getFloorOffset(context.current_floor, ghost_floor);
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
        tiles_rendered, ghost_floor, floor_offset, *chunk, view_key, false);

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
  if (ghost_floors_scratch_.empty() || cmd == nullptr ||
      render_pass == nullptr ||
      target_format == SDL_GPU_TEXTUREFORMAT_INVALID) {
    return;
  }

  const auto &cache = context.state.chunk_cache;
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

    uint32_t bound_slab = ChunkSpriteCache::INVALID_SLOT;
    uint32_t draw_calls = 0u;
    uint32_t total_instances = 0u;
    for (size_t i = 0; i < gf.range_count; ++i) {
      const TileDrawRange &r = ghost_ranges_scratch_[gf.first_range + i];
      if (r.instance_count == 0u) {
        continue;
      }
      if (r.slab_index != bound_slab) {
        SDL_GPUBuffer *slab_buf = cache.getSlabBuffer(r.slab_index);
        if (slab_buf == nullptr) {
          continue;
        }
        const SDL_GPUBufferBinding inst_binding{slab_buf, 0u};
        SDL_BindGPUVertexBuffers(render_pass, 1u, &inst_binding, 1u);
        bound_slab = r.slab_index;
      }
      SDL_DrawGPUIndexedPrimitives(render_pass, 6u, r.instance_count, 0u, 0,
                                   r.base_instance);
      ++draw_calls;
      total_instances += r.instance_count;
    }
    sprite_batch_.recordDrawStats(draw_calls, total_instances);
  }
}

} // namespace MapEditor::Rendering
