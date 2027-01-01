#include "Rendering/Map/TileRenderer.h"

#include "Domain/Chunk.h"
#include "Domain/MinimapColorTable.h"
#include "Rendering/Backend/TileInstance.h"
#include "Rendering/Map/TileRenderHelpers.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MinimapTileColor.h"
#include "Services/SecondaryClientData.h"
#include <cmath>
#include <optional>

namespace MapEditor::Rendering {

TileRenderer::TileRenderer(SpriteBatch &sprite_batch,
                           Services::SpriteManager &sprite_manager,
                           const Services::ClientDataService *client_data,
                           Services::ViewSettings *view_settings)
    : sprite_batch_(sprite_batch), emitter_(sprite_batch),
      sprite_manager_(sprite_manager), client_data_(client_data),
      view_settings_(view_settings),
      item_renderer_(emitter_, sprite_manager, client_data),
      ground_renderer_(item_renderer_, client_data),
      creature_renderer_(emitter_, sprite_manager, client_data,
                         &item_renderer_) {
  item_renderer_.setCreatureRenderer(&creature_renderer_);
}

void TileRenderer::queueTile(const Domain::Tile &tile, float screen_x,
                             float screen_y, float zoom,
                             const AnimationTicks &anim_ticks,
                             std::vector<uint32_t> &missing_sprites,
                             OverlayCollector *overlay_collector, float alpha) {
  queueTile(tile, tile.getX(), tile.getY(), tile.getZ(), screen_x, screen_y,
            zoom, anim_ticks, missing_sprites, overlay_collector, alpha);
}

void TileRenderer::queueTile(const Domain::Tile &tile, int tile_x, int tile_y,
                             int tile_z, float screen_x, float screen_y,
                             float zoom, const AnimationTicks &anim_ticks,
                             std::vector<uint32_t> &missing_sprites,
                             OverlayCollector *overlay_collector, float alpha) {
  queueTileWithOverride(tile, tile_x, tile_y, tile_z, screen_x, screen_y, zoom,
                        anim_ticks, missing_sprites, overlay_collector, alpha,
                        nullptr);
}

void TileRenderer::queueMinimapTile(const Domain::Tile &tile,
                                    const Domain::Position &tile_pos,
                                    bool is_in_selection_bounds,
                                    float screen_x, float screen_y, float size,
                                    float alpha) {
  const uint8_t color_idx =
      Services::resolveTileMinimapColor(tile, client_data_);
  if (!Domain::MinimapColorTable::isVisible(color_idx)) {
    return;
  }
  uint8_t r8 = 0, g8 = 0, b8 = 0;
  Domain::MinimapColorTable::getRGB(color_idx, r8, g8, b8);
  float r = static_cast<float>(r8) / 255.0f;
  float g = static_cast<float>(g8) / 255.0f;
  float b = static_cast<float>(b8) / 255.0f;
  if (is_in_selection_bounds && selection_.provider &&
      selection_.provider->hasSelectionAt(tile_pos)) {
    r *= 0.5f;
    g *= 0.5f;
    b *= 0.5f;
  }
  const auto *region = sprite_manager_.getAtlasManager().getWhitePixel();
  if (!region) {
    return;
  }
  if (emitter_.hasTileCache()) {
    emitter_.emitById(std::round(screen_x), std::round(screen_y), size, size,
                      SpriteAtlasLUT::WHITE_PIXEL_LUT_ID, r, g, b, alpha);
  } else {
    emitter_.emit(std::round(screen_x), std::round(screen_y), size, size,
                  *region, r, g, b, alpha);
  }
}

void TileRenderer::queueSingleTileGround(
    TilePassState &state, const AnimationTicks &anim_ticks,
    std::vector<uint32_t> &missing_sprites) {
  const bool hide_ground =
      state.active_override &&
      isOverrideSlotHidden(*state.active_override,
                           state.active_override->ground_doomed);
  if (!state.tile.hasGround() || hide_ground) {
    return;
  }
  const auto *ground = state.tile.getGround();
  if (ground) {
    state.tile_hooks.accumulate(resolveTileItemType(ground, client_data_));
  }

  const bool is_ground_selected =
      state.is_in_selection_bounds &&
      selection_.provider->isGroundSelected(state.tile_pos);
  queueGroundSlot(
      ground_renderer_,
      GroundSlotParams{
          .ground = ground,
          .screen_x = state.screen_x,
          .screen_y = state.screen_y,
          .size = state.size,
          .tile_x = state.tile_x,
          .tile_y = state.tile_y,
          .tile_z = state.tile_z,
          .anim_ticks = anim_ticks,
          .ground_color = state.ground_color,
          .ground_alpha = state.ground_alpha,
          .is_ground_selected = is_ground_selected,
          .view_settings = view_settings_,
          .missing_sprites = missing_sprites,
          .accumulated_elevation = &state.accumulated_elevation,
          .tile_meta = state.tile_meta,
          .animate_podiums = state.animate_creatures,
          .override_view = state.active_override,
      });
}

void TileRenderer::collectAndQueueTileItems(
    TilePassState &state, const AnimationTicks &anim_ticks,
    std::vector<uint32_t> &missing_sprites) {
  on_top_item_cache_.clear();
  render_cache_.clear();

  const auto &items = state.tile.getItems();
  if (items.empty()) {
    return;
  }
  if (render_cache_.capacity() < items.size()) {
    render_cache_.reserve(items.size());
  }

  for (uint32_t idx = 0; idx < static_cast<uint32_t>(items.size()); ++idx) {
    if (state.active_override &&
        isOverrideSlotHidden(*state.active_override,
                             state.active_override->isItemDoomed(idx))) {
      continue;
    }
    const auto &item = items[idx];
    const auto *type = resolveTileItemType(item.get(), client_data_);
    render_cache_.push_back({item.get(), type, idx});
    if (type) {
      state.tile_hooks.accumulate(type);
      if (type->isOnTop()) {
        on_top_item_cache_.push_back({item.get(), type, idx});
      }
    }
  }

  auto isItemSelected = [&](uint32_t stack_index) -> bool {
    if (!state.is_in_selection_bounds) {
      return false;
    }
    return selection_.provider->isItemSelected(state.tile_pos, stack_index);
  };

  const ItemRenderer::ItemRenderParams item_params{
      .tile_has_hook_south = state.tile_hooks.hook_south,
      .tile_has_hook_east = state.tile_hooks.hook_east,
      .check_tooltips = state.check_tooltips,
      .out_has_tooltip = &state.tile_needs_tooltip,
      .tile_meta = &state.tile_meta,
      .animate_podium_outfits = state.animate_creatures,
  };

  if (state.active_override &&
      (state.active_override->tint_invalid ||
       state.active_override->translucent_alpha < 0.999f)) {
    auto emitWithStyle = [&](const ItemRenderer::RenderItem &entry) {
      const auto s = resolveOverrideSlotStyle(
          *state.active_override, state.ground_color, state.item_alpha,
          state.active_override->isItemTranslucent(entry.stack_index));
      item_renderer_.queueResolvedItem(
          entry, state.screen_x, state.screen_y, state.size, state.tile_x,
          state.tile_y, state.tile_z, anim_ticks, s.color, s.alpha,
          isItemSelected, view_settings_, missing_sprites,
          &state.accumulated_elevation, item_params);
    };
    for (const bool order_one : {true, false}) {
      for (const auto &entry : render_cache_) {
        if (entry.type && entry.type->isOnBottom() && !entry.type->isOnTop() &&
            ((entry.type->always_on_top_order == 1) == order_one)) {
          emitWithStyle(entry);
        }
      }
    }
    for (const auto &entry : render_cache_) {
      if (entry.type && (entry.type->isOnBottom() || entry.type->isOnTop())) {
        continue;
      }
      emitWithStyle(entry);
    }
  } else {
    item_renderer_.queueAll(
        render_cache_, state.screen_x, state.screen_y, state.size, state.tile_x,
        state.tile_y, state.tile_z, anim_ticks, state.ground_color,
        state.item_alpha, isItemSelected, view_settings_, missing_sprites,
        &state.accumulated_elevation, item_params);
  }
}

void TileRenderer::queueSingleTileCreatures(
    const TilePassState &state, const AnimationTicks &anim_ticks,
    std::vector<uint32_t> &missing_sprites) {
  const bool hide_creature =
      state.active_override &&
      isOverrideSlotHidden(*state.active_override,
                           state.active_override->creature_doomed);
  if (!state.tile.hasCreature() || hide_creature || !view_settings_ ||
      !view_settings_->show_creatures) {
    return;
  }

  const auto c_style =
      state.active_override
          ? resolveOverrideSlotStyle(
                *state.active_override, state.ground_color, state.item_alpha,
                state.active_override->creature_translucent)
          : OverrideSlotStyle{state.ground_color, state.item_alpha};

  // Immediate per-tile rendering for both Monster and NPC slots.
  state.tile.forEachCreature([&](const Domain::Creature &creature) {
    creature_renderer_.queue(
        &creature, state.screen_x, state.screen_y, state.size, state.tile_x,
        state.tile_y, state.tile_z, anim_ticks, c_style.color, c_style.alpha,
        static_cast<uint8_t>(creature.direction), state.animate_creatures,
        state.accumulated_elevation, missing_sprites,
        state.is_in_selection_bounds ? selection_.provider : nullptr);
  });
}

void TileRenderer::queueSingleTileOnTopItems(
    TilePassState &state, const AnimationTicks &anim_ticks,
    std::vector<uint32_t> &missing_sprites) {
  if (on_top_item_cache_.empty()) {
    return;
  }
  auto isItemSelected = [&](uint32_t stack_index) -> bool {
    if (!state.is_in_selection_bounds) {
      return false;
    }
    return selection_.provider->isItemSelected(state.tile_pos, stack_index);
  };

  const ItemRenderer::ItemRenderParams on_top_params{
      .tile_has_hook_south = state.tile_hooks.hook_south,
      .tile_has_hook_east = state.tile_hooks.hook_east,
      .check_tooltips = state.check_tooltips,
      .out_has_tooltip = &state.tile_needs_tooltip,
      .tile_meta = &state.tile_meta,
      .animate_podium_outfits = state.animate_creatures,
  };
  for (const auto &entry : on_top_item_cache_) {
    const auto s =
        state.active_override
            ? resolveOverrideSlotStyle(
                  *state.active_override, state.ground_color, state.item_alpha,
                  state.active_override->isItemTranslucent(entry.stack_index))
            : OverrideSlotStyle{state.ground_color, state.item_alpha};
    item_renderer_.queueResolvedItem(
        entry, state.screen_x, state.screen_y, state.size, state.tile_x,
        state.tile_y, state.tile_z, anim_ticks, s.color, s.alpha,
        isItemSelected, view_settings_, missing_sprites, nullptr,
        on_top_params);
  }
}

void TileRenderer::queueTileWithOverride(
    const Domain::Tile &tile, int tile_x, int tile_y, int tile_z,
    float screen_x, float screen_y, float zoom,
    const AnimationTicks &anim_ticks, std::vector<uint32_t> &missing_sprites,
    OverlayCollector *overlay_collector, float alpha,
    const Domain::TileOverrideView *override_view) {
  const float size = TILE_SIZE * zoom;
  const Domain::Position tile_pos{static_cast<int32_t>(tile_x),
                                  static_cast<int32_t>(tile_y),
                                  static_cast<int16_t>(tile_z)};
  const bool is_in_selection_bounds =
      selection_.contains(tile_x, tile_y, tile_z);

  if (view_settings_ && view_settings_->show_as_minimap) {
    queueMinimapTile(tile, tile_pos, is_in_selection_bounds, screen_x, screen_y,
                     size, alpha);
    return;
  }

  const Domain::TileOverrideView *active_override =
      (override_view != nullptr &&
       override_view->kind == Domain::TileOverrideKind::Replace)
          ? override_view
          : nullptr;
  OverlayCollector *effective_collector =
      active_override ? nullptr : overlay_collector;

  TilePassState state{
      .tile = tile,
      .tile_pos = tile_pos,
      .tile_x = tile_x,
      .tile_y = tile_y,
      .tile_z = tile_z,
      .screen_x = screen_x,
      .screen_y = screen_y,
      .size = size,
      .ground_alpha = alpha,
      .item_alpha = (alpha >= 1.0f && view_settings_ &&
                     view_settings_->ghost_items)
                        ? Config::Rendering::GHOST_ITEM_ALPHA
                        : alpha,
      .ground_color =
          calculateTileGroundColor(tile, view_settings_, client_data_),
      .tile_meta =
          TileRenderMeta{
              tile.getHouseId(), tile.isHouseTile(),
              tileHasNonTechBlocking(tile, client_data_, technical_items_),
              tile.hasGround()},
      .is_in_selection_bounds = is_in_selection_bounds,
      .animate_creatures =
          !is_lod_active_ && view_settings_ &&
          view_settings_->animate_creatures &&
          current_zoom_ >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD,
      .active_override = active_override,
  };

  queueSingleTileGround(state, anim_ticks, missing_sprites);
  collectTileOverlayPrecheck(tile, screen_x, screen_y, view_settings_,
                             effective_collector, state.check_tooltips,
                             state.tile_needs_tooltip);
  collectAndQueueTileItems(state, anim_ticks, missing_sprites);
  queueSingleTileCreatures(state, anim_ticks, missing_sprites);
  queueSingleTileOnTopItems(state, anim_ticks, missing_sprites);

  emitTilePostIndicators(emitter_, tile, screen_x, screen_y, size, alpha);
  if (state.tile_needs_tooltip && effective_collector) {
    effective_collector->addTooltip(&tile, screen_x, screen_y);
  }
}

void TileRenderer::queueItemWithColor(
    const Domain::ItemType *item_type, float screen_x, float screen_y,
    float size, int tile_x, int tile_y, int tile_z,
    const AnimationTicks &anim_ticks, std::vector<uint32_t> &missing_sprites,
    float r, float g, float b, float alpha, float *accumulated_elevation,
    const Domain::Item *item_inst, uint32_t sprite_id_offset) {
  item_renderer_.queueWithColor(
      item_type, screen_x, screen_y, size, tile_x, tile_y, tile_z, anim_ticks,
      missing_sprites, r, g, b, alpha, accumulated_elevation, item_inst,
      ItemRenderer::ItemDrawOptions{.sprite_id_offset = sprite_id_offset});
}

void TileRenderer::queueTileToTileCache(const Domain::Tile &tile,
                                        float screen_x, float screen_y,
                                        const AnimationTicks &anim_ticks,
                                        std::vector<uint32_t> &missing_sprites,
                                        std::vector<TileInstance> &output_tiles,
                                        float alpha) {
  queueTileToTileCache(tile, tile.getX(), tile.getY(), tile.getZ(), screen_x,
                       screen_y, anim_ticks, missing_sprites, output_tiles,
                       alpha);
}

void TileRenderer::queueTileToTileCache(
    const Domain::Tile &tile, int tile_x, int tile_y, int tile_z,
    float screen_x, float screen_y, const AnimationTicks &anim_ticks,
    std::vector<uint32_t> &missing_sprites,
    std::vector<TileInstance> &output_tiles, float alpha,
    std::vector<AnimatedPatch> *anim_patches,
    std::vector<const Domain::Tile *> *tooltip_tiles,
    std::vector<CreatureAnimatedPatch> *creature_anim_patches) {
  // Never bake selection darkening or preview tile overrides into cached static GPU chunk geometry.
  ScopedSelectionClear selection_guard(*this);
  ScopedTileOverrideClear override_guard(*this);

  emitter_.setTileCache(&output_tiles);
  emitter_.setAnimatedPatches(anim_patches);
  emitter_.setCreatureAnimatedPatches(creature_anim_patches);

  queueTile(tile, tile_x, tile_y, tile_z, screen_x, screen_y, 1.0f, anim_ticks,
            missing_sprites, nullptr, alpha);
  maybeRecordTooltipTile(tile, tooltip_tiles);

  emitter_.setCreatureAnimatedPatches(nullptr);
  emitter_.setAnimatedPatches(nullptr);
  emitter_.setTileCache(nullptr);
}

void TileRenderer::queueChunkToTileCache(
    const Domain::Chunk &chunk, int floor_z, float chunk_world_x,
    float chunk_world_y, const AnimationTicks &anim_ticks,
    std::vector<uint32_t> &missing_sprites,
    std::vector<TileInstance> &output_tiles, float alpha,
    std::vector<AnimatedPatch> *anim_patches,
    std::vector<const Domain::Tile *> *tooltip_tiles,
    std::vector<CreatureAnimatedPatch> *creature_anim_patches,
    bool include_selection) {
  // Never bake non-destructive preview tile overrides into static GPU VBOs.
  ScopedTileOverrideClear override_guard(*this);
  // Guard static GPU chunk VBOs unless caching an explicit selection revision.
  std::optional<ScopedSelectionClear> selection_guard;
  if (!include_selection) {
    selection_guard.emplace(*this);
  }

  emitter_.setTileCache(&output_tiles);
  emitter_.setAnimatedPatches(anim_patches);
  emitter_.setCreatureAnimatedPatches(creature_anim_patches);

  queueChunk(chunk, floor_z, chunk_world_x, chunk_world_y, 1.0f, anim_ticks,
             missing_sprites, nullptr, alpha, tooltip_tiles);

  emitter_.setCreatureAnimatedPatches(nullptr);
  emitter_.setAnimatedPatches(nullptr);
  emitter_.setTileCache(nullptr);
}

TileDiagonalRenderer::RenderContext TileRenderer::makeDiagonalContext(
    int floor_z, float zoom, const AnimationTicks &anim_ticks,
    std::vector<uint32_t> &missing_sprites, OverlayCollector *overlay_collector,
    float alpha, std::vector<const Domain::Tile *> *tooltip_tiles) noexcept {
  return TileDiagonalRenderer::RenderContext{
      .emitter = emitter_,
      .sprite_manager = sprite_manager_,
      .client_data = client_data_,
      .view_settings = view_settings_,
      .technical_items = technical_items_,
      .item_renderer = item_renderer_,
      .ground_renderer = ground_renderer_,
      .creature_renderer = creature_renderer_,
      .selection = selection_,
      .floor_z = floor_z,
      .zoom = zoom,
      .alpha = alpha,
      .is_lod_active = is_lod_active_,
      .current_zoom = current_zoom_,
      .anim_ticks = anim_ticks,
      .missing_sprites = missing_sprites,
      .overlay_collector = overlay_collector,
      .tooltip_tiles = tooltip_tiles,
  };
}

void TileRenderer::queueVirtualOverrideChunk(
    int32_t chunk_x, int32_t chunk_y, int floor_z, float chunk_screen_x,
    float chunk_screen_y, float zoom, const AnimationTicks &anim_ticks,
    std::vector<uint32_t> &missing_sprites, OverlayCollector *overlay_collector,
    float alpha) {
  if (!tile_override_provider_) {
    return;
  }
  const auto floor_i16 = static_cast<int16_t>(floor_z);
  if (!tile_override_provider_->hasOverridesInChunk(chunk_x, chunk_y,
                                                    floor_i16)) {
    return;
  }
  const auto diag_ctx = makeDiagonalContext(
      floor_z, zoom, anim_ticks, missing_sprites, overlay_collector, alpha,
      nullptr);
  auto queue_single = [&](const Domain::Tile &tile, int tx, int ty, float sx,
                          float sy, const Domain::TileOverrideView *ov) {
    if (ov) {
      queueTileWithOverride(tile, tx, ty, floor_z, sx, sy, zoom, anim_ticks,
                            missing_sprites, nullptr, alpha, ov);
    } else {
      queueTile(tile, tx, ty, floor_z, sx, sy, zoom, anim_ticks,
                missing_sprites, overlay_collector, alpha);
    }
  };
  diagonal_renderer_.queueOverriddenChunk(
      diag_ctx, nullptr, chunk_x * Domain::Chunk::SIZE,
      chunk_y * Domain::Chunk::SIZE, chunk_screen_x, chunk_screen_y,
      *tile_override_provider_, queue_single);
}

void TileRenderer::queueChunk(
    const Domain::Chunk &chunk, int floor_z, float chunk_screen_x,
    float chunk_screen_y, float zoom, const AnimationTicks &anim_ticks,
    std::vector<uint32_t> &missing_sprites, OverlayCollector *overlay_collector,
    float alpha, std::vector<const Domain::Tile *> *tooltip_tiles) {
  const auto floor_i16 = static_cast<int16_t>(floor_z);
  const Domain::ITileOverrideProvider *override_provider =
      (tile_override_provider_ &&
       tile_override_provider_->hasOverridesInChunk(
           chunk.world_x >> 5, chunk.world_y >> 5, floor_i16))
          ? tile_override_provider_
          : nullptr;

  auto queue_single = [&](const Domain::Tile &tile, int tx, int ty, float sx,
                          float sy, const Domain::TileOverrideView *ov) {
    if (ov) {
      queueTileWithOverride(tile, tx, ty, floor_z, sx, sy, zoom, anim_ticks,
                            missing_sprites, nullptr, alpha, ov);
    } else {
      queueTile(tile, tx, ty, floor_z, sx, sy, zoom, anim_ticks,
                missing_sprites, overlay_collector, alpha);
      maybeRecordTooltipTile(tile, tooltip_tiles);
    }
  };

  if (override_provider) {
    const auto diag_ctx = makeDiagonalContext(
        floor_z, zoom, anim_ticks, missing_sprites, overlay_collector, alpha,
        tooltip_tiles);
    diagonal_renderer_.queueOverriddenChunk(
        diag_ctx, &chunk, chunk.world_x, chunk.world_y, chunk_screen_x,
        chunk_screen_y, *override_provider, queue_single);
    return;
  }

  if (chunk.isEmpty()) {
    return;
  }

  // Fast path: non-overridden chunks without visible creatures (or minimap
  // view) keep direct per-tile queuing with zero extra scratch work.
  if (chunk.getCreatureCount() == 0 || !view_settings_ ||
      !view_settings_->show_creatures || view_settings_->show_as_minimap) {
    chunk.forEachTileDiagonal([&](const Domain::Tile *tile, int lx, int ly) {
      const int tx = chunk.world_x + lx;
      const int ty = chunk.world_y + ly;
      queueTile(*tile, tx, ty, floor_z,
                chunk_screen_x + static_cast<float>(lx) * TILE_SIZE * zoom,
                chunk_screen_y + static_cast<float>(ly) * TILE_SIZE * zoom, zoom,
                anim_ticks, missing_sprites, overlay_collector, alpha);
      maybeRecordTooltipTile(*tile, tooltip_tiles);
    });
    return;
  }

  const auto diag_ctx = makeDiagonalContext(
      floor_z, zoom, anim_ticks, missing_sprites, overlay_collector, alpha,
      tooltip_tiles);
  diagonal_renderer_.queueChunkDiagonals(diag_ctx, &chunk, chunk.world_x,
                                         chunk.world_y, chunk_screen_x,
                                         chunk_screen_y, nullptr, queue_single);
}

bool TileRenderer::hasSelectionOverlap(int32_t chunk_wx, int32_t chunk_wy,
                                       int floor_z) const {
  if (!selection_.has_selection || !selection_.provider) {
    return false;
  }
  return selection_.provider->hasSelectionInChunk(chunk_wx >> 5, chunk_wy >> 5,
                                                  floor_z);
}

bool TileRenderer::canParallelPrewarm() const {
  auto *sec = secondary_client_.get();
  return !(sec && sec->isActive());
}

uint64_t TileRenderer::getCatalogEpoch() const noexcept {
  return client_data_ ? client_data_->getCatalogEpoch() : 0u;
}

TileRenderer TileRenderer::createWorkerClone() const {
  // Worker clones intentionally leave selection and tile_override_provider_
  // null so parallel prewarm never bakes transient selection/preview state
  // into static GPU chunk VBOs.
  TileRenderer worker(sprite_batch_, sprite_manager_, client_data_,
                      view_settings_);
  worker.setZoom(current_zoom_);
  worker.setLODMode(is_lod_active_);
  worker.setTechnicalItemRegistry(technical_items_);
  worker.setRenderParityFlags(parity_flags_);
  worker.item_renderer_.setReadOnlyLookup(true);
  return worker;
}

void TileRenderer::setSelectionProvider(
    const ISelectionDataProvider *provider) {
  selection_.provider = provider;
  updateSelectionBounds();
}

void TileRenderer::refreshSelectionBounds() { updateSelectionBounds(); }

void TileRenderer::updateSelectionBounds() {
  if (!selection_.provider || !selection_.provider->hasSelection()) {
    selection_.has_selection = false;
    return;
  }

  const Domain::Position lo = selection_.provider->getMinBound();
  const Domain::Position hi = selection_.provider->getMaxBound();
  selection_.min_x = lo.x;
  selection_.min_y = lo.y;
  selection_.min_z = lo.z;
  selection_.max_x = hi.x;
  selection_.max_y = hi.y;
  selection_.max_z = hi.z;
  selection_.has_selection = true;
}

} // namespace MapEditor::Rendering
