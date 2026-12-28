#include "Rendering/Map/TileRenderer.h"
#include "Domain/MinimapColorTable.h"
#include "Rendering/Backend/TileInstance.h"
#include "Rendering/ColorFilter.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Services/Map/MinimapTileColor.h"

#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Resources/TextureAtlas.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/ClientDataService.h"
#include "Services/SecondaryClientConstants.h"
#include "Services/SecondaryClientData.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/TileHookUtils.h"
#include <algorithm>
#include <cmath>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Rendering {

TileRenderer::TileRenderer(SpriteBatch &sprite_batch,
                           Services::SpriteManager &sprite_manager,
                           Services::ClientDataService *client_data,
                           Services::ViewSettings *view_settings)
    : sprite_batch_(sprite_batch), emitter_(sprite_batch),
      sprite_manager_(sprite_manager), client_data_(client_data),
      view_settings_(view_settings),
      item_renderer_(emitter_, sprite_manager, client_data),
      ground_renderer_(item_renderer_, client_data),
      creature_renderer_(emitter_, sprite_manager, client_data, &item_renderer_) {
  item_renderer_.setCreatureRenderer(&creature_renderer_);
}

void TileRenderer::queueTile(const Domain::Tile &tile, float screen_x,
                             float screen_y, float zoom,
                             const AnimationTicks &anim_ticks,
                             std::vector<uint32_t> &missing_sprites,
                             OverlayCollector *overlay_collector, float alpha) {
  // Delegate to explicit coordinate version (avoids code duplication)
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

void TileRenderer::queueTileWithOverride(
    const Domain::Tile &tile, int tile_x, int tile_y, int tile_z,
    float screen_x, float screen_y, float zoom,
    const AnimationTicks &anim_ticks, std::vector<uint32_t> &missing_sprites,
    OverlayCollector *overlay_collector, float alpha,
    const Domain::TileOverrideView *override_view) {
  const bool is_overridden =
      override_view != nullptr &&
      override_view->kind == Domain::TileOverrideKind::Replace;
  OverlayCollector *effective_collector =
      is_overridden ? nullptr : overlay_collector;

  float size = TILE_SIZE * zoom;

  // Determine alpha values
  float ground_alpha = alpha;
  float item_alpha = alpha;

  // Ghost items setting only affects non-ground items
  if (alpha >= 1.0f && view_settings_ && view_settings_->ghost_items) {
    item_alpha = Config::Rendering::GHOST_ITEM_ALPHA;
  }

  // Calculate ground color using ColorFilter (RME-style tinting)
  TileColor ground_color(1.0f, 1.0f, 1.0f);
  if (view_settings_) {
    ground_color = ColorFilter::calculateGroundColor(tile, *view_settings_, 0);

    // Apply item highlight tinting (RME-style density visualization)
    if (view_settings_->highlight_items) {
      size_t item_count = tile.getItemCount();
      bool topmost_is_border = false;

      // Check if topmost item is a border (excludes from highlighting)
      if (item_count > 0) {
        const auto &items = tile.getItems();
        const auto *topmost = items.back().get();
        const Domain::ItemType *top_type = topmost ? topmost->getType() : nullptr;
        if (!top_type && topmost && client_data_) {
          top_type = client_data_->getItemTypeByServerId(topmost->getServerId());
        }
        if (top_type) {
          topmost_is_border = top_type->isBorder();
        }
      }

      ground_color = ColorFilter::applyItemHighlight(ground_color, item_count,
                                                     topmost_is_border);
    }

    // Apply spawn radius tinting is now done as an overlay after ground
    // rendering This ensures spawn areas are visible above ground but below
    // items
  }

  // Track accumulated elevation for stacking
  float accumulated_elevation = 0.0f;

  // Selection check using interface (Option B: clean separation)
  Domain::Position tile_pos{static_cast<int32_t>(tile_x),
                            static_cast<int32_t>(tile_y),
                            static_cast<int16_t>(tile_z)};

  // Optimization: Pre-calculate selection bounds check
  const bool is_tile_in_selection_bounds =
      selection_provider_ && has_selection_ &&
      (tile_x >= sel_min_x_ && tile_x <= sel_max_x_ && tile_y >= sel_min_y_ &&
       tile_y <= sel_max_y_ && tile_z >= sel_min_z_ && tile_z <= sel_max_z_);

  if (view_settings_ && view_settings_->show_as_minimap) {
    const uint8_t color_idx =
        Services::resolveTileMinimapColor(tile, client_data_);
    if (Domain::MinimapColorTable::isVisible(color_idx)) {
      uint8_t r8 = 0, g8 = 0, b8 = 0;
      Domain::MinimapColorTable::getRGB(color_idx, r8, g8, b8);
      float r = static_cast<float>(r8) / 255.0f;
      float g = static_cast<float>(g8) / 255.0f;
      float b = static_cast<float>(b8) / 255.0f;
      if (is_tile_in_selection_bounds && selection_provider_ &&
          selection_provider_->hasSelectionAt(tile_pos)) {
        r *= 0.5f;
        g *= 0.5f;
        b *= 0.5f;
      }
      const auto *region = sprite_manager_.getAtlasManager().getWhitePixel();
      if (region) {
        if (emitter_.hasTileCache()) {
          emitter_.emitById(std::round(screen_x), std::round(screen_y), size,
                            size, SpriteAtlasLUT::WHITE_PIXEL_LUT_ID, r, g, b,
                            alpha);
        } else {
          emitter_.emit(std::round(screen_x), std::round(screen_y), size, size,
                        *region, r, g, b, alpha);
        }
      }
    }
    return;
  }

  // Helper to check item selection status via zero-alloc stack_index interface
  // Optimization: Bounds check is hoisted out of the lambda
  auto isItemSelected = [&](uint32_t stack_index) -> bool {
    if (!is_tile_in_selection_bounds)
      return false;

    return selection_provider_->isItemSelected(tile_pos, stack_index);
  };

  // SINGLE PASS ANALYSIS (Bolt Optimization)
  // We iterate items once to:
  // 1. Determine hooks (south/east)
  // 2. Identify OnTop items (to avoid re-scanning later)
  // 3. Check ground hooks first
  ResolvedTileHooks tile_hooks;
  const TileRenderMeta tile_meta{
      tile.getHouseId(), tile.isHouseTile(),
      tileHasNonTechBlocking(tile, client_data_, technical_items_),
      tile.hasGround()};
  const bool animate_podiums =
      !is_lod_active_ && view_settings_ && view_settings_->animate_creatures &&
      current_zoom_ >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;

  const bool hide_ground =
      is_overridden &&
      isOverrideSlotHidden(*override_view, override_view->ground_doomed);
  if (tile.hasGround() && !hide_ground) {
    const auto *ground = tile.getGround();
    if (ground) {
      const auto *type = ground->getType();
      if (!type && client_data_) {
        type = client_data_->getItemTypeByServerId(ground->getServerId());
      }
      tile_hooks.accumulate(type);
    }

    // Queue ground first - delegate to GroundRenderer
    const bool is_ground_selected =
        is_tile_in_selection_bounds &&
        selection_provider_->isGroundSelected(tile_pos);
    if (is_overridden) {
      const auto g_style = resolveOverrideSlotStyle(
          *override_view, ground_color, ground_alpha,
          override_view->ground_translucent);
      if (override_view->ground_translucent && g_style.alpha < 0.999f &&
          override_view->underlay_ground != nullptr) {
        float underlay_elev = 0.0f;
        TileRenderMeta underlay_meta = tile_meta;
        ground_renderer_.queue(override_view->underlay_ground, screen_x,
                               screen_y, size, tile_x, tile_y, tile_z,
                               anim_ticks, ground_color, ground_alpha, false,
                               view_settings_, missing_sprites, &underlay_elev,
                               &underlay_meta, animate_podiums);
      }
      ground_renderer_.queue(ground, screen_x, screen_y, size, tile_x, tile_y,
                             tile_z, anim_ticks, g_style.color, g_style.alpha,
                             is_ground_selected, view_settings_,
                             missing_sprites, &accumulated_elevation,
                             &tile_meta, animate_podiums);
    } else {
      ground_renderer_.queue(ground, screen_x, screen_y, size, tile_x, tile_y,
                             tile_z, anim_ticks, ground_color, ground_alpha,
                             is_ground_selected, view_settings_,
                             missing_sprites, &accumulated_elevation,
                             &tile_meta, animate_podiums);
    }
  }

  // Clear scratch buffers
  on_top_item_cache_.clear();
  render_cache_.clear();

  // Optimization: Check for tooltip eligibility during item pass to avoid re-iteration
  bool check_tooltips = false;
  bool tile_needs_tooltip = false;

  // Only check tooltips if collector is present and enabled
  // and we are on the main floor (overlays usually main floor only)
  if (effective_collector && view_settings_ &&
      tile.getZ() == view_settings_->current_floor) {

      // Spawns are always added to the collector for radius rendering,
      // regardless of tooltip visibility.
      if (tile.hasSpawn()) {
          effective_collector->addSpawn(&tile, screen_x, screen_y);
      }

      // If tooltips are enabled, perform eligibility checks.
      if (view_settings_->show_tooltips) {
          check_tooltips = true; // Enable checks for stacked and OnTop items.

          // A spawn or a ground item with attributes can trigger a tooltip for the tile.
          if (OverlayCollector::needsTooltip(&tile)) {
              tile_needs_tooltip = true;
          }
      }
  }

  // Iterate all items once (skip completely on ground-only tiles — ~75% of map)
  const auto &items = tile.getItems();
  if (!items.empty()) {
    on_top_item_cache_.clear();
    render_cache_.clear();
    if (render_cache_.capacity() < items.size()) {
      render_cache_.reserve(items.size());
    }

    for (uint32_t idx = 0; idx < static_cast<uint32_t>(items.size()); ++idx) {
      if (is_overridden &&
          isOverrideSlotHidden(*override_view,
                               override_view->isItemDoomed(idx))) {
        continue;
      }
      const auto &item = items[idx];
      const auto *type = item->getType();
      if (!type && client_data_) {
        type = client_data_->getItemTypeByServerId(item->getServerId());
      }

      render_cache_.push_back({item.get(), type, idx});

      if (type) {
        tile_hooks.accumulate(type);

        if (type->isOnTop()) {
          on_top_item_cache_.push_back({item.get(), type, idx});
        }
      }
    }

    const ItemRenderer::ItemRenderParams item_params{
        .tile_has_hook_south = tile_hooks.hook_south,
        .tile_has_hook_east = tile_hooks.hook_east,
        .check_tooltips = check_tooltips,
        .out_has_tooltip = &tile_needs_tooltip,
        .tile_meta = &tile_meta,
        .animate_podium_outfits = animate_podiums,
    };
    if (is_overridden && (override_view->tint_invalid ||
                          override_view->translucent_alpha < 0.999f)) {
      auto emitWithStyle = [&](const ItemRenderer::RenderItem &entry) {
        const auto s = resolveOverrideSlotStyle(
            *override_view, ground_color, item_alpha,
            override_view->isItemTranslucent(entry.stack_index));
        item_renderer_.queueResolvedItem(
            entry, screen_x, screen_y, size, tile_x, tile_y, tile_z, anim_ticks,
            s.color, s.alpha, isItemSelected, view_settings_, missing_sprites,
            &accumulated_elevation, item_params);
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
      item_renderer_.queueAll(render_cache_, screen_x, screen_y, size, tile_x,
                              tile_y, tile_z, anim_ticks, ground_color,
                              item_alpha, isItemSelected, view_settings_,
                              missing_sprites, &accumulated_elevation,
                              item_params);
    }
  } else {
    on_top_item_cache_.clear();
  }

  // Creature rendering (per-tile for correct isometric depth)
  // With diagonal tile iteration, creatures must be rendered PER-TILE to
  // maintain correct isometric depth. NW tiles (drawn first) should have
  // creatures that can be overlapped by SE tile items (drawn later). Deferring
  // per-floor would cause ALL creatures to appear on top of ALL items!
  const bool hide_creature =
      is_overridden &&
      isOverrideSlotHidden(*override_view, override_view->creature_doomed);
  if (tile.hasCreature() && !hide_creature && view_settings_ &&
      view_settings_->show_creatures) {
    const bool animate_creatures =
        !is_lod_active_ && view_settings_ &&
        view_settings_->animate_creatures &&
        current_zoom_ >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;
    const auto c_style =
        is_overridden
            ? resolveOverrideSlotStyle(*override_view, ground_color, item_alpha,
                                       override_view->creature_translucent)
            : OverrideSlotStyle{ground_color, item_alpha};

    // IMMEDIATE per-tile rendering (not deferred!) for both Monster and NPC slots
    tile.forEachCreature([&](const Domain::Creature &creature) {
      const uint8_t direction = static_cast<uint8_t>(creature.direction);
      creature_renderer_.queue(
          &creature, screen_x, screen_y, size, tile_x, tile_y, tile_z,
          anim_ticks, c_style.color, c_style.alpha, direction,
          animate_creatures, accumulated_elevation, missing_sprites,
          is_tile_in_selection_bounds ? selection_provider_ : nullptr);
    });
  }

  // ONTOP ITEM RENDERING - Per-tile immediate (OTClient parity: Tile::drawTop)
  // Routed through queueResolvedItem so invalid/deprecated checks, ColorFilter,
  // locked-door highlights, and tooltips stay identical across all layers.
  if (!on_top_item_cache_.empty()) {
    const ItemRenderer::ItemRenderParams on_top_params{
        .tile_has_hook_south = tile_hooks.hook_south,
        .tile_has_hook_east = tile_hooks.hook_east,
        .check_tooltips = check_tooltips,
        .out_has_tooltip = &tile_needs_tooltip,
        .tile_meta = &tile_meta,
        .animate_podium_outfits = animate_podiums,
    };
    for (const auto &entry : on_top_item_cache_) {
      const auto s =
          is_overridden
              ? resolveOverrideSlotStyle(
                    *override_view, ground_color, item_alpha,
                    override_view->isItemTranslucent(entry.stack_index))
              : OverrideSlotStyle{ground_color, item_alpha};
      item_renderer_.queueResolvedItem(
          entry, screen_x, screen_y, size, tile_x, tile_y, tile_z, anim_ticks,
          s.color, s.alpha, isItemSelected, view_settings_, missing_sprites,
          nullptr, on_top_params);
    }
  }
  emitTilePostIndicators(emitter_, tile, screen_x, screen_y, size, alpha);

  // Finalize Tooltip Collection
  if (tile_needs_tooltip && effective_collector) {
    effective_collector->addTooltip(&tile, screen_x, screen_y);
  }
}

void TileRenderer::queueItemWithColor(
    const Domain::ItemType *item_type, float screen_x, float screen_y,
    float size, int tile_x, int tile_y, int tile_z,
    const AnimationTicks &anim_ticks, std::vector<uint32_t> &missing_sprites,
    float r, float g, float b, float alpha, float *accumulated_elevation,
    const Domain::Item *item_inst, uint32_t sprite_id_offset) {
  // Delegate to ItemRenderer
  item_renderer_.queueWithColor(
      item_type, screen_x, screen_y, size, tile_x, tile_y, tile_z, anim_ticks,
      missing_sprites, r, g, b, alpha, accumulated_elevation, item_inst,
      ItemRenderer::ItemDrawOptions{.sprite_id_offset = sprite_id_offset});
}

void TileRenderer::queueItem(const Domain::ItemType *item_type, float screen_x,
                             float screen_y, float size, int tile_x, int tile_y,
                             int tile_z, const AnimationTicks &anim_ticks,
                             std::vector<uint32_t> &missing_sprites,
                             float alpha, float *accumulated_elevation,
                             const Domain::Item *item_inst) {
  // Forward to color version with white (1, 1, 1)
  queueItemWithColor(item_type, screen_x, screen_y, size, tile_x, tile_y,
                     tile_z, anim_ticks, missing_sprites, 1.0f, 1.0f, 1.0f,
                     alpha, accumulated_elevation, item_inst);
}

void TileRenderer::queueTileToCache(const Domain::Tile &tile, float screen_x,
                                    float screen_y,
                                    const AnimationTicks &anim_ticks,
                                    std::vector<uint32_t> &missing_sprites,
                                    std::vector<SpriteInstance> &output_sprites,
                                    float alpha) {
  // Delegate to explicit coordinate version
  queueTileToCache(tile, tile.getX(), tile.getY(), tile.getZ(), screen_x,
                   screen_y, anim_ticks, missing_sprites, output_sprites,
                   alpha);
}

void TileRenderer::queueTileToCache(const Domain::Tile &tile, int tile_x,
                                    int tile_y, int tile_z, float screen_x,
                                    float screen_y,
                                    const AnimationTicks &anim_ticks,
                                    std::vector<uint32_t> &missing_sprites,
                                    std::vector<SpriteInstance> &output_sprites,
                                    float alpha) {
  // Never bake selection darkening or preview tile overrides into cached static geometry
  ScopedSelectionClear selection_guard(*this);
  ScopedTileOverrideClear override_guard(*this);

  // Set output redirection for this renderer and sub-renderers
  emitter_.setCache(&output_sprites);

  // Always use full rendering (caching replaces LOD)
  queueTile(tile, tile_x, tile_y, tile_z, screen_x, screen_y, 1.0f, anim_ticks,
            missing_sprites, nullptr, alpha);

  // Clear redirect
  emitter_.setCache(nullptr);
}

void TileRenderer::queueTileToTileCache(const Domain::Tile &tile,
                                        float screen_x, float screen_y,
                                        const AnimationTicks &anim_ticks,
                                        std::vector<uint32_t> &missing_sprites,
                                        std::vector<TileInstance> &output_tiles,
                                        float alpha) {
  // Delegate to explicit coordinate version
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
  // Never bake selection darkening or preview tile overrides into cached static GPU chunk geometry
  ScopedSelectionClear selection_guard(*this);
  ScopedTileOverrideClear override_guard(*this);

  emitter_.setTileCache(&output_tiles);
  emitter_.setAnimatedPatches(anim_patches);
  emitter_.setCreatureAnimatedPatches(creature_anim_patches);

  queueTile(tile, tile_x, tile_y, tile_z, screen_x, screen_y, 1.0f, anim_ticks,
            missing_sprites, nullptr, alpha);

  if (tooltip_tiles) {
    bool needs_tt = OverlayCollector::needsTooltip(&tile);
    if (!needs_tt) {
      for (const auto &item : tile.getItems()) {
        if (OverlayCollector::needsTooltip(item.get())) {
          needs_tt = true;
          break;
        }
      }
    }
    if (needs_tt) {
      tooltip_tiles->push_back(&tile);
    }
  }

  emitter_.setCreatureAnimatedPatches(nullptr);
  emitter_.setAnimatedPatches(nullptr);
  emitter_.setTileCache(nullptr);
}

bool TileRenderer::hasSelectionOverlap(int32_t chunk_wx, int32_t chunk_wy,
                                       int floor_z) const {
  if (!has_selection_ || !selection_provider_) {
    return false;
  }
  return selection_provider_->hasSelectionInChunk(chunk_wx >> 5, chunk_wy >> 5,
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
  // Worker clones intentionally leave selection_provider_ and
  // tile_override_provider_ null so parallel prewarm never bakes transient
  // selection/preview state into static GPU chunk VBOs.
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
  selection_provider_ = provider;
  updateSelectionBounds();
}

void TileRenderer::refreshSelectionBounds() {
  updateSelectionBounds();
}

void TileRenderer::updateSelectionBounds() {
  if (!selection_provider_ || !selection_provider_->hasSelection()) {
    has_selection_ = false;
    return;
  }

  const Domain::Position lo = selection_provider_->getMinBound();
  const Domain::Position hi = selection_provider_->getMaxBound();
  sel_min_x_ = lo.x;
  sel_min_y_ = lo.y;
  sel_min_z_ = lo.z;
  sel_max_x_ = hi.x;
  sel_max_y_ = hi.y;
  sel_max_z_ = hi.z;
  has_selection_ = true;
}

} // namespace Rendering
} // namespace MapEditor
