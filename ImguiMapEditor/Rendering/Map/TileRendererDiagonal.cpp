#include "Rendering/Map/TileRenderer.h"
#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ITileOverrideProvider.h"
#include "Rendering/ColorFilter.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Rendering/Tile/TileOcclusionRules.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <optional>

namespace MapEditor::Rendering {
namespace {

void maybeRecordTooltipTile(const Domain::Tile &tile,
                            std::vector<const Domain::Tile *> *tooltip_tiles) {
  if (!tooltip_tiles) return;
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

} // namespace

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
  queueOverriddenChunk(nullptr, chunk_x * Domain::Chunk::SIZE,
                       chunk_y * Domain::Chunk::SIZE, floor_z, chunk_screen_x,
                       chunk_screen_y, zoom, anim_ticks, missing_sprites,
                       overlay_collector, alpha, nullptr,
                       *tile_override_provider_);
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

  if (override_provider) {
    queueOverriddenChunk(&chunk, chunk.world_x, chunk.world_y, floor_z,
                         chunk_screen_x, chunk_screen_y, zoom, anim_ticks,
                         missing_sprites, overlay_collector, alpha,
                         tooltip_tiles, *override_provider);
    return;
  }

  if (chunk.isEmpty()) return;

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

  queueChunkDiagonals(&chunk, chunk.world_x, chunk.world_y, floor_z,
                      chunk_screen_x, chunk_screen_y, zoom, anim_ticks,
                      missing_sprites, overlay_collector, alpha, tooltip_tiles,
                      nullptr);
}

void TileRenderer::queueOverriddenChunk(
    const Domain::Chunk *chunk, int32_t chunk_wx, int32_t chunk_wy,
    int floor_z, float chunk_screen_x, float chunk_screen_y, float zoom,
    const AnimationTicks &anim_ticks, std::vector<uint32_t> &missing_sprites,
    OverlayCollector *overlay_collector, float alpha,
    std::vector<const Domain::Tile *> *tooltip_tiles,
    const Domain::ITileOverrideProvider &override_provider) {
  const auto floor_i16 = static_cast<int16_t>(floor_z);
  const bool has_creatures =
      view_settings_ && view_settings_->show_creatures &&
      !view_settings_->show_as_minimap &&
      ((chunk && chunk->getCreatureCount() > 0) ||
       override_provider.hasCreatureOverridesInChunk(chunk_wx >> 5,
                                                     chunk_wy >> 5, floor_i16));
  if (has_creatures) {
    queueChunkDiagonals(chunk, chunk_wx, chunk_wy, floor_z, chunk_screen_x,
                        chunk_screen_y, zoom, anim_ticks, missing_sprites,
                        overlay_collector, alpha, tooltip_tiles,
                        &override_provider);
    return;
  }

  constexpr int kSize = Domain::Chunk::SIZE;
  constexpr int kNumDiagonals = kSize + kSize - 1;
  const float size = TILE_SIZE * zoom;
  for (int diagonal = 0; diagonal < kNumDiagonals; ++diagonal) {
    const int advance = (diagonal >= kSize) ? (diagonal - kSize + 1) : 0;
    for (int ly = diagonal - advance, lx = advance; ly >= 0 && lx < kSize;
         --ly, ++lx) {
      const int tx = chunk_wx + lx;
      const int ty = chunk_wy + ly;
      const Domain::TileOverrideView ov =
          override_provider.resolveOverride(tx, ty, floor_i16);
      if (ov.kind == Domain::TileOverrideKind::Delete) {
        continue;
      }
      const float sx = chunk_screen_x + static_cast<float>(lx) * size;
      const float sy = chunk_screen_y + static_cast<float>(ly) * size;
      if (ov.kind == Domain::TileOverrideKind::Replace) {
        if (!ov.tile) {
          continue;
        }
        queueTileWithOverride(*ov.tile, tx, ty, floor_z, sx, sy, zoom,
                              anim_ticks, missing_sprites, nullptr, alpha, &ov);
      } else {
        const Domain::Tile *base_tile =
            chunk ? chunk->getTileUnsafe(lx, ly) : nullptr;
        if (!base_tile) {
          continue;
        }
        queueTile(*base_tile, tx, ty, floor_z, sx, sy, zoom, anim_ticks,
                  missing_sprites, overlay_collector, alpha);
        maybeRecordTooltipTile(*base_tile, tooltip_tiles);
      }
    }
  }
}

void TileRenderer::queueChunkDiagonals(
    const Domain::Chunk *chunk, int32_t chunk_wx, int32_t chunk_wy,
    int floor_z, float chunk_screen_x, float chunk_screen_y, float zoom,
    const AnimationTicks &anim_ticks, std::vector<uint32_t> &missing_sprites,
    OverlayCollector *overlay_collector, float alpha,
    std::vector<const Domain::Tile *> *tooltip_tiles,
    const Domain::ITileOverrideProvider *override_provider) {
  const auto floor_i16 = static_cast<int16_t>(floor_z);
  const float size = TILE_SIZE * zoom;
  const float base_item_alpha =
      (alpha >= 1.0f && view_settings_->ghost_items)
          ? Config::Rendering::GHOST_ITEM_ALPHA
          : alpha;
  const bool animate_creatures =
      !is_lod_active_ && view_settings_->animate_creatures &&
      current_zoom_ >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;

  constexpr int kSize = Domain::Chunk::SIZE;
  constexpr int kNumDiagonals = kSize + kSize - 1;

  for (int diagonal = 0; diagonal < kNumDiagonals; ++diagonal) {
    diag_slots_.clear();
    diag_bottom_cache_.clear();
    diag_common_cache_.clear();
    diag_on_top_cache_.clear();

    bool diag_has_creature = false;
    const int advance = (diagonal >= kSize) ? (diagonal - kSize + 1) : 0;
    for (int ly = diagonal - advance, lx = advance; ly >= 0 && lx < kSize;
         --ly, ++lx) {
      const int tx = chunk_wx + lx;
      const int ty = chunk_wy + ly;
      const Domain::Tile *effective_tile = nullptr;
      Domain::TileOverrideView ov{};
      bool is_overridden = false;
      if (override_provider) {
        ov = override_provider->resolveOverride(tx, ty, floor_i16);
        if (ov.kind == Domain::TileOverrideKind::Delete) {
          continue;
        }
        if (ov.kind == Domain::TileOverrideKind::Replace) {
          effective_tile = ov.tile;
          is_overridden = true;
        } else {
          effective_tile = chunk ? chunk->getTileUnsafe(lx, ly) : nullptr;
        }
      } else {
        effective_tile = chunk ? chunk->getTileUnsafe(lx, ly) : nullptr;
      }
      if (!effective_tile) continue;
      if (effective_tile->hasCreature()) diag_has_creature = true;

      ChunkDiagSlot slot;
      slot.tile = effective_tile;
      slot.tile_x = tx;
      slot.tile_y = ty;
      slot.screen_x = chunk_screen_x + static_cast<float>(lx) * size;
      slot.screen_y = chunk_screen_y + static_cast<float>(ly) * size;
      slot.override_view = ov;
      slot.is_overridden = is_overridden;
      diag_slots_.push_back(slot);
    }

    if (diag_slots_.empty()) continue;

    if (!diag_has_creature) {
      for (const ChunkDiagSlot &slot : diag_slots_) {
        if (slot.is_overridden) {
          queueTileWithOverride(*slot.tile, slot.tile_x, slot.tile_y, floor_z,
                                slot.screen_x, slot.screen_y, zoom, anim_ticks,
                                missing_sprites, nullptr, alpha,
                                &slot.override_view);
        } else {
          queueTile(*slot.tile, slot.tile_x, slot.tile_y, floor_z,
                    slot.screen_x, slot.screen_y, zoom, anim_ticks,
                    missing_sprites, overlay_collector, alpha);
          maybeRecordTooltipTile(*slot.tile, tooltip_tiles);
        }
      }
      continue;
    }

    // Creature-bearing diagonal: 4-stage ordering matching IngamePreviewTilePass.
    // Blocking multi-tile common items (e.g. railings 1571/1573) occlude
    // creatures on the same diagonal while AlwaysOnBottom walls stay behind.
    for (ChunkDiagSlot &slot : diag_slots_) {
      const Domain::Tile &tile = *slot.tile;
      slot.ground_color =
          ColorFilter::calculateGroundColor(tile, *view_settings_, 0);
      if (view_settings_->highlight_items) {
        const size_t item_count = tile.getItemCount();
        bool topmost_is_border = false;
        if (item_count > 0) {
          const auto *topmost = tile.getItems().back().get();
          const Domain::ItemType *top_type = topmost ? topmost->getType() : nullptr;
          if (!top_type && topmost && client_data_) {
            top_type = client_data_->getItemTypeByServerId(topmost->getServerId());
          }
          if (top_type) {
            topmost_is_border = top_type->isBorder();
          }
        }
        slot.ground_color = ColorFilter::applyItemHighlight(
            slot.ground_color, item_count, topmost_is_border);
      }
      slot.item_alpha = base_item_alpha;
      slot.meta = TileRenderMeta{
          tile.getHouseId(), tile.isHouseTile(),
          tileHasNonTechBlocking(tile, client_data_, technical_items_),
          tile.hasGround()};
      slot.in_selection_bounds =
          selection_provider_ && has_selection_ &&
          (slot.tile_x >= sel_min_x_ && slot.tile_x <= sel_max_x_ &&
           slot.tile_y >= sel_min_y_ && slot.tile_y <= sel_max_y_ &&
           floor_z >= sel_min_z_ && floor_z <= sel_max_z_);

      const bool hide_ground =
          slot.is_overridden &&
          isOverrideSlotHidden(slot.override_view,
                               slot.override_view.ground_doomed);
      ResolvedTileHooks hooks;
      if (tile.hasGround() && !hide_ground) {
        if (const auto *ground = tile.getGround()) {
          const auto *gtype = ground->getType();
          if (!gtype && client_data_) {
            gtype = client_data_->getItemTypeByServerId(ground->getServerId());
          }
          hooks.accumulate(gtype);
        }
      }

      if (!slot.is_overridden && overlay_collector &&
          tile.getZ() == view_settings_->current_floor) {
        if (tile.hasSpawn()) {
          overlay_collector->addSpawn(&tile, slot.screen_x, slot.screen_y);
        }
        if (view_settings_->show_tooltips) {
          slot.check_tooltips = true;
          if (OverlayCollector::needsTooltip(&tile)) {
            slot.tile_needs_tooltip = true;
          }
        }
      }

      slot.bottom_begin = diag_bottom_cache_.size();
      slot.common_begin = diag_common_cache_.size();
      slot.on_top_begin = diag_on_top_cache_.size();
      bool has_blocking_multi = false;
      // Defense-in-depth: if a non-ground blocking multi-tile common item
      // (e.g. railing 1571/1573) sits in slot.ground, route it through the
      // common-item path so it defers to Stage D after creatures.
      if (!hide_ground) {
        if (const auto *ground = tile.getGround()) {
          const auto *gtype = ground->getType();
          if (!gtype && client_data_) {
            gtype = client_data_->getItemTypeByServerId(ground->getServerId());
          }
          if (gtype && isBlockingMultiTileCommon(gtype, sprite_manager_)) {
            diag_common_cache_.push_back(
                {ground, gtype, ItemRenderer::kGroundStackIndex});
            has_blocking_multi = true;
          }
        }
      }
      const auto &items = tile.getItems();
      for (uint32_t idx = 0; idx < static_cast<uint32_t>(items.size()); ++idx) {
        if (slot.is_overridden &&
            isOverrideSlotHidden(slot.override_view,
                                 slot.override_view.isItemDoomed(idx))) {
          continue;
        }
        const auto &item = items[idx];
        const auto *type = item->getType();
        if (!type && client_data_) {
          type = client_data_->getItemTypeByServerId(item->getServerId());
        }
        hooks.accumulate(type);
        if (type && type->isOnTop()) {
          diag_on_top_cache_.push_back({item.get(), type, idx});
        } else if (type && type->isOnBottom()) {
          diag_bottom_cache_.push_back({item.get(), type, idx});
        } else {
          diag_common_cache_.push_back({item.get(), type, idx});
          if (type && isBlockingMultiTileCommon(type, sprite_manager_)) {
            has_blocking_multi = true;
          }
        }
      }
      slot.hook_south = hooks.hook_south;
      slot.hook_east = hooks.hook_east;
      slot.bottom_count = diag_bottom_cache_.size() - slot.bottom_begin;
      slot.common_count = diag_common_cache_.size() - slot.common_begin;
      slot.on_top_count = diag_on_top_cache_.size() - slot.on_top_begin;
      slot.defer_common_after_creatures =
          has_blocking_multi && !tile.hasCreature();
    }

    auto makeItemSelector = [&](const ChunkDiagSlot &slot) {
      const Domain::Position pos{static_cast<int32_t>(slot.tile_x),
                                 static_cast<int32_t>(slot.tile_y),
                                 static_cast<int16_t>(floor_z)};
      const bool in_bounds = slot.in_selection_bounds;
      return [this, in_bounds, pos](uint32_t stack_index) {
        if (!in_bounds) {
          return false;
        }
        if (stack_index == ItemRenderer::kGroundStackIndex) {
          return selection_provider_->isGroundSelected(pos);
        }
        return selection_provider_->isItemSelected(pos, stack_index);
      };
    };

    auto resolveDiagItemStyle = [](const ChunkDiagSlot &slot,
                                   uint32_t stack_index,
                                   float base_alpha) noexcept {
      if (!slot.is_overridden) {
        return OverrideSlotStyle{slot.ground_color, base_alpha};
      }
      const bool trans = (stack_index == ItemRenderer::kGroundStackIndex)
                             ? slot.override_view.ground_translucent
                             : slot.override_view.isItemTranslucent(stack_index);
      return resolveOverrideSlotStyle(slot.override_view, slot.ground_color,
                                      base_alpha, trans);
    };

    // Stage A: ground + AlwaysOnBottom items.
    for (ChunkDiagSlot &slot : diag_slots_) {
      auto isItemSelected = makeItemSelector(slot);
      const bool hide_ground =
          slot.is_overridden &&
          isOverrideSlotHidden(slot.override_view,
                               slot.override_view.ground_doomed);
      if (slot.tile->hasGround() && !hide_ground) {
        const auto *ground = slot.tile->getGround();
        const bool ground_deferred_to_common =
            slot.common_count > 0 &&
            diag_common_cache_[slot.common_begin].item == ground;
        if (!ground_deferred_to_common) {
          const Domain::Position ground_pos{static_cast<int32_t>(slot.tile_x),
                                            static_cast<int32_t>(slot.tile_y),
                                            static_cast<int16_t>(floor_z)};
          const bool is_ground_selected =
              slot.in_selection_bounds &&
              selection_provider_->isGroundSelected(ground_pos);
          if (slot.is_overridden) {
            const auto gs = resolveOverrideSlotStyle(
                slot.override_view, slot.ground_color, alpha,
                slot.override_view.ground_translucent);
            if (slot.override_view.ground_translucent && gs.alpha < 0.999f &&
                slot.override_view.underlay_ground != nullptr) {
              float underlay_elev = 0.0f;
              TileRenderMeta underlay_meta = slot.meta;
              ground_renderer_.queue(
                  slot.override_view.underlay_ground, slot.screen_x,
                  slot.screen_y, size, slot.tile_x, slot.tile_y, floor_z,
                  anim_ticks, slot.ground_color, alpha, false, view_settings_,
                  missing_sprites, &underlay_elev, &underlay_meta,
                  animate_creatures);
            }
            ground_renderer_.queue(ground, slot.screen_x, slot.screen_y, size,
                                   slot.tile_x, slot.tile_y, floor_z,
                                   anim_ticks, gs.color, gs.alpha,
                                   is_ground_selected, view_settings_,
                                   missing_sprites, &slot.elevation, &slot.meta,
                                   animate_creatures);
          } else {
            ground_renderer_.queue(ground, slot.screen_x, slot.screen_y, size,
                                   slot.tile_x, slot.tile_y, floor_z,
                                   anim_ticks, slot.ground_color, alpha,
                                   is_ground_selected, view_settings_,
                                   missing_sprites, &slot.elevation, &slot.meta,
                                   animate_creatures);
          }
        }
      }
      const ItemRenderer::ItemRenderParams render_params{
          .tile_has_hook_south = slot.hook_south,
          .tile_has_hook_east = slot.hook_east,
          .check_tooltips = slot.check_tooltips,
          .out_has_tooltip = &slot.tile_needs_tooltip,
          .tile_meta = &slot.meta,
          .animate_podium_outfits = animate_creatures,
      };
      // Zero-allocation 2-pass: order == 1 (borders/clips) before != 1 (walls).
      for (const bool order_one : {true, false}) {
        for (size_t i = 0; i < slot.bottom_count; ++i) {
          const auto &entry = diag_bottom_cache_[slot.bottom_begin + i];
          const bool is_order_one =
              entry.type && entry.type->always_on_top_order == 1;
          if (is_order_one == order_one) {
            const auto s =
                resolveDiagItemStyle(slot, entry.stack_index, slot.item_alpha);
            item_renderer_.queueResolvedItem(
                entry, slot.screen_x, slot.screen_y, size, slot.tile_x,
                slot.tile_y, floor_z, anim_ticks, s.color, s.alpha,
                isItemSelected, view_settings_, missing_sprites, &slot.elevation,
                render_params);
          }
        }
      }
    }

    // Stage B: non-deferred common items.
    for (ChunkDiagSlot &slot : diag_slots_) {
      if (slot.defer_common_after_creatures) continue;
      auto isItemSelected = makeItemSelector(slot);
      const ItemRenderer::ItemRenderParams render_params{
          .tile_has_hook_south = slot.hook_south,
          .tile_has_hook_east = slot.hook_east,
          .check_tooltips = slot.check_tooltips,
          .out_has_tooltip = &slot.tile_needs_tooltip,
          .tile_meta = &slot.meta,
          .animate_podium_outfits = animate_creatures,
      };
      for (size_t i = 0; i < slot.common_count; ++i) {
        const auto &entry = diag_common_cache_[slot.common_begin + i];
        // Preserve ground_alpha for non-ground blocking multi-tile item in ground slot.
        const float entry_base_alpha =
            (entry.stack_index == ItemRenderer::kGroundStackIndex)
                ? alpha
                : slot.item_alpha;
        const auto s =
            resolveDiagItemStyle(slot, entry.stack_index, entry_base_alpha);
        item_renderer_.queueResolvedItem(
            entry, slot.screen_x, slot.screen_y, size, slot.tile_x,
            slot.tile_y, floor_z, anim_ticks, s.color, s.alpha,
            isItemSelected, view_settings_, missing_sprites, &slot.elevation,
            render_params);
      }
    }

    // Stage C: creatures on diagonal.
    for (ChunkDiagSlot &slot : diag_slots_) {
      if (!slot.tile->hasCreature()) continue;
      if (slot.is_overridden &&
          isOverrideSlotHidden(slot.override_view,
                               slot.override_view.creature_doomed)) {
        continue;
      }
      const auto cs =
          slot.is_overridden
              ? resolveOverrideSlotStyle(slot.override_view, slot.ground_color,
                                         slot.item_alpha,
                                         slot.override_view.creature_translucent)
              : OverrideSlotStyle{slot.ground_color, slot.item_alpha};
      slot.tile->forEachCreature([&](const Domain::Creature &creature) {
        creature_renderer_.queue(
            &creature, slot.screen_x, slot.screen_y, size, slot.tile_x,
            slot.tile_y, floor_z, anim_ticks, cs.color, cs.alpha,
            static_cast<uint8_t>(creature.direction), animate_creatures,
            slot.elevation, missing_sprites,
            slot.in_selection_bounds ? selection_provider_ : nullptr);
      });
    }

    // Stage D: deferred blocking multi-tile common stacks + OnTop + tooltips.
    for (ChunkDiagSlot &slot : diag_slots_) {
      auto isItemSelected = makeItemSelector(slot);
      const ItemRenderer::ItemRenderParams stage_d_params{
          .tile_has_hook_south = slot.hook_south,
          .tile_has_hook_east = slot.hook_east,
          .check_tooltips = slot.check_tooltips,
          .out_has_tooltip = &slot.tile_needs_tooltip,
          .tile_meta = &slot.meta,
          .animate_podium_outfits = animate_creatures,
      };
      if (slot.defer_common_after_creatures) {
        for (size_t i = 0; i < slot.common_count; ++i) {
          const auto &entry = diag_common_cache_[slot.common_begin + i];
          const float entry_base_alpha =
              (entry.stack_index == ItemRenderer::kGroundStackIndex)
                  ? alpha
                  : slot.item_alpha;
          const auto s =
              resolveDiagItemStyle(slot, entry.stack_index, entry_base_alpha);
          item_renderer_.queueResolvedItem(
              entry, slot.screen_x, slot.screen_y, size, slot.tile_x,
              slot.tile_y, floor_z, anim_ticks, s.color, s.alpha,
              isItemSelected, view_settings_, missing_sprites, &slot.elevation,
              stage_d_params);
        }
      }
      // Route OnTop items through queueResolvedItem for full parity with TileRenderer::queueTile.
      for (size_t i = 0; i < slot.on_top_count; ++i) {
        const auto &entry = diag_on_top_cache_[slot.on_top_begin + i];
        const auto s =
            resolveDiagItemStyle(slot, entry.stack_index, slot.item_alpha);
        item_renderer_.queueResolvedItem(
            entry, slot.screen_x, slot.screen_y, size, slot.tile_x,
            slot.tile_y, floor_z, anim_ticks, s.color, s.alpha, isItemSelected,
            view_settings_, missing_sprites, nullptr, stage_d_params);
      }
      emitTilePostIndicators(emitter_, *slot.tile, slot.screen_x, slot.screen_y,
                             size, alpha);
      if (!slot.is_overridden) {
        if (slot.tile_needs_tooltip && overlay_collector) {
          overlay_collector->addTooltip(slot.tile, slot.screen_x, slot.screen_y);
        }
        maybeRecordTooltipTile(*slot.tile, tooltip_tiles);
      }
    }
  }
}

} // namespace MapEditor::Rendering
