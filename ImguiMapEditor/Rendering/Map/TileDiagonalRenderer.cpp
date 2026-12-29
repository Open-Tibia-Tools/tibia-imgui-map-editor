#include "Rendering/Map/TileDiagonalRenderer.h"

#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Rendering/Map/TileRenderHelpers.h"
#include "Rendering/Overlays/OverlayCollector.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Tile/CreatureRenderer.h"
#include "Rendering/Tile/GroundRenderer.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Rendering/Tile/TileOcclusionRules.h"
#include "Services/ViewSettings.h"

namespace MapEditor::Rendering {
namespace {

auto makeDiagItemSelector(const TileDiagonalRenderer::Slot &slot, int floor_z,
                          const ISelectionDataProvider *selection_provider) {
  const Domain::Position pos{static_cast<int32_t>(slot.tile_x),
                             static_cast<int32_t>(slot.tile_y),
                             static_cast<int16_t>(floor_z)};
  const bool in_bounds = slot.in_selection_bounds;
  return [selection_provider, in_bounds, pos](uint32_t stack_index) {
    if (!in_bounds) {
      return false;
    }
    if (stack_index == ItemRenderer::kGroundStackIndex) {
      return selection_provider->isGroundSelected(pos);
    }
    return selection_provider->isItemSelected(pos, stack_index);
  };
}

[[nodiscard]] OverrideSlotStyle
resolveDiagItemStyle(const TileDiagonalRenderer::Slot &slot,
                     uint32_t stack_index, float base_alpha) noexcept {
  if (!slot.is_overridden) {
    return OverrideSlotStyle{slot.ground_color, base_alpha};
  }
  const bool trans = (stack_index == ItemRenderer::kGroundStackIndex)
                         ? slot.override_view.ground_translucent
                         : slot.override_view.isItemTranslucent(stack_index);
  return resolveOverrideSlotStyle(slot.override_view, slot.ground_color,
                                  base_alpha, trans);
}

[[nodiscard]] ItemRenderer::ItemRenderParams
makeSlotRenderParams(TileDiagonalRenderer::Slot &slot,
                     bool animate_creatures) noexcept {
  return ItemRenderer::ItemRenderParams{
      .tile_has_hook_south = slot.hook_south,
      .tile_has_hook_east = slot.hook_east,
      .check_tooltips = slot.check_tooltips,
      .out_has_tooltip = &slot.tile_needs_tooltip,
      .tile_meta = &slot.meta,
      .animate_podium_outfits = animate_creatures,
  };
}

} // namespace

bool TileDiagonalRenderer::collectDiagonal(const DiagonalCollectParams &params) {
  slots_.clear();

  constexpr int kSize = Domain::Chunk::SIZE;
  const auto floor_i16 = static_cast<int16_t>(params.floor_z);
  const float size = Config::Rendering::TILE_SIZE * params.zoom;
  const int advance =
      (params.diagonal >= kSize) ? (params.diagonal - kSize + 1) : 0;

  bool diag_has_creature = false;
  for (int ly = params.diagonal - advance, lx = advance;
       ly >= 0 && lx < kSize; --ly, ++lx) {
    const int tx = params.chunk_wx + lx;
    const int ty = params.chunk_wy + ly;
    const Domain::Tile *effective_tile = nullptr;
    Domain::TileOverrideView ov{};
    bool is_overridden = false;

    if (params.override_provider) {
      ov = params.override_provider->resolveOverride(tx, ty, floor_i16);
      if (ov.kind == Domain::TileOverrideKind::Delete) {
        continue;
      }
      if (ov.kind == Domain::TileOverrideKind::Replace) {
        effective_tile = ov.tile;
        is_overridden = true;
      } else {
        effective_tile =
            params.chunk ? params.chunk->getTileUnsafe(lx, ly) : nullptr;
      }
    } else {
      effective_tile =
          params.chunk ? params.chunk->getTileUnsafe(lx, ly) : nullptr;
    }

    if (!effective_tile) {
      continue;
    }
    if (effective_tile->hasCreature()) {
      diag_has_creature = true;
    }

    Slot slot;
    slot.tile = effective_tile;
    slot.tile_x = tx;
    slot.tile_y = ty;
    slot.screen_x = params.chunk_screen_x + static_cast<float>(lx) * size;
    slot.screen_y = params.chunk_screen_y + static_cast<float>(ly) * size;
    slot.override_view = ov;
    slot.is_overridden = is_overridden;
    slots_.push_back(slot);
  }
  return diag_has_creature;
}

void TileDiagonalRenderer::renderCreatureDiagonal(const RenderContext &ctx) {
  if (slots_.empty() || !ctx.view_settings) {
    return;
  }

  const float size = Config::Rendering::TILE_SIZE * ctx.zoom;
  const float base_item_alpha =
      (ctx.alpha >= 1.0f && ctx.view_settings->ghost_items)
          ? Config::Rendering::GHOST_ITEM_ALPHA
          : ctx.alpha;
  const bool animate_creatures =
      !ctx.is_lod_active && ctx.view_settings->animate_creatures &&
      ctx.current_zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;

  // Creature-bearing diagonal: 4-stage ordering matching IngamePreviewTilePass.
  // Blocking multi-tile common items (e.g. railings 1571/1573) occlude
  // creatures on the same diagonal while AlwaysOnBottom walls stay behind.
  prepareSlots(ctx, base_item_alpha);
  emitStageA(ctx, size, animate_creatures);
  emitStageB(ctx, size, animate_creatures);
  emitStageC(ctx, size, animate_creatures);
  emitStageD(ctx, size, animate_creatures);
}

void TileDiagonalRenderer::prepareSlots(const RenderContext &ctx,
                                        float base_item_alpha) {
  bottom_cache_.clear();
  common_cache_.clear();
  on_top_cache_.clear();

  for (Slot &slot : slots_) {
    const Domain::Tile &tile = *slot.tile;
    slot.ground_color =
        calculateTileGroundColor(tile, ctx.view_settings, ctx.client_data);
    slot.item_alpha = base_item_alpha;
    slot.meta = TileRenderMeta{
        tile.getHouseId(), tile.isHouseTile(),
        tileHasNonTechBlocking(tile, ctx.client_data, ctx.technical_items),
        tile.hasGround()};
    slot.in_selection_bounds =
        ctx.selection.contains(slot.tile_x, slot.tile_y, ctx.floor_z);

    OverlayCollector *effective_collector =
        slot.is_overridden ? nullptr : ctx.overlay_collector;
    collectTileOverlayPrecheck(tile, slot.screen_x, slot.screen_y,
                               ctx.view_settings, effective_collector,
                               slot.check_tooltips, slot.tile_needs_tooltip);

    classifySlotItems(slot, ctx);
  }
}

void TileDiagonalRenderer::classifySlotItems(Slot &slot,
                                             const RenderContext &ctx) {
  const Domain::Tile &tile = *slot.tile;
  const bool hide_ground =
      slot.is_overridden &&
      isOverrideSlotHidden(slot.override_view,
                           slot.override_view.ground_doomed);

  ResolvedTileHooks hooks;
  slot.bottom_begin = bottom_cache_.size();
  slot.common_begin = common_cache_.size();
  slot.on_top_begin = on_top_cache_.size();
  bool has_blocking_multi = false;

  if (tile.hasGround() && !hide_ground) {
    if (const auto *ground = tile.getGround()) {
      const auto *gtype = resolveTileItemType(ground, ctx.client_data);
      hooks.accumulate(gtype);
      // Defense-in-depth: if a non-ground blocking multi-tile common item
      // (e.g. railing 1571/1573) sits in slot.ground, route it through the
      // common-item path so it defers to Stage D after creatures.
      if (gtype && isBlockingMultiTileCommon(gtype, ctx.sprite_manager)) {
        common_cache_.push_back(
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
    const auto *type = resolveTileItemType(item.get(), ctx.client_data);
    hooks.accumulate(type);
    if (type && type->isOnTop()) {
      on_top_cache_.push_back({item.get(), type, idx});
    } else if (type && type->isOnBottom()) {
      bottom_cache_.push_back({item.get(), type, idx});
    } else {
      common_cache_.push_back({item.get(), type, idx});
      if (type && isBlockingMultiTileCommon(type, ctx.sprite_manager)) {
        has_blocking_multi = true;
      }
    }
  }

  slot.hook_south = hooks.hook_south;
  slot.hook_east = hooks.hook_east;
  slot.bottom_count = bottom_cache_.size() - slot.bottom_begin;
  slot.common_count = common_cache_.size() - slot.common_begin;
  slot.on_top_count = on_top_cache_.size() - slot.on_top_begin;
  slot.defer_common_after_creatures =
      has_blocking_multi && !tile.hasCreature();
}

void TileDiagonalRenderer::emitStageA(const RenderContext &ctx, float size,
                                      bool animate_creatures) {
  for (Slot &slot : slots_) {
    auto isItemSelected =
        makeDiagItemSelector(slot, ctx.floor_z, ctx.selection.provider);
    const bool hide_ground =
        slot.is_overridden &&
        isOverrideSlotHidden(slot.override_view,
                             slot.override_view.ground_doomed);
    if (slot.tile->hasGround() && !hide_ground) {
      const auto *ground = slot.tile->getGround();
      const bool ground_deferred_to_common =
          slot.common_count > 0 &&
          common_cache_[slot.common_begin].item == ground;
      if (!ground_deferred_to_common) {
        const Domain::Position ground_pos{static_cast<int32_t>(slot.tile_x),
                                          static_cast<int32_t>(slot.tile_y),
                                          static_cast<int16_t>(ctx.floor_z)};
        const bool is_ground_selected =
            slot.in_selection_bounds &&
            ctx.selection.provider->isGroundSelected(ground_pos);
        queueGroundSlot(
            ctx.ground_renderer,
            GroundSlotParams{
                .ground = ground,
                .screen_x = slot.screen_x,
                .screen_y = slot.screen_y,
                .size = size,
                .tile_x = slot.tile_x,
                .tile_y = slot.tile_y,
                .tile_z = ctx.floor_z,
                .anim_ticks = ctx.anim_ticks,
                .ground_color = slot.ground_color,
                .ground_alpha = ctx.alpha,
                .is_ground_selected = is_ground_selected,
                .view_settings = ctx.view_settings,
                .missing_sprites = ctx.missing_sprites,
                .accumulated_elevation = &slot.elevation,
                .tile_meta = slot.meta,
                .animate_podiums = animate_creatures,
                .override_view =
                    slot.is_overridden ? &slot.override_view : nullptr,
            });
      }
    }

    const auto render_params = makeSlotRenderParams(slot, animate_creatures);
    // Zero-allocation 2-pass: order == 1 (borders/clips) before != 1 (walls).
    for (const bool order_one : {true, false}) {
      for (size_t i = 0; i < slot.bottom_count; ++i) {
        const auto &entry = bottom_cache_[slot.bottom_begin + i];
        const bool is_order_one =
            entry.type && entry.type->always_on_top_order == 1;
        if (is_order_one == order_one) {
          const auto s =
              resolveDiagItemStyle(slot, entry.stack_index, slot.item_alpha);
          ctx.item_renderer.queueResolvedItem(
              entry, slot.screen_x, slot.screen_y, size, slot.tile_x,
              slot.tile_y, ctx.floor_z, ctx.anim_ticks, s.color, s.alpha,
              isItemSelected, ctx.view_settings, ctx.missing_sprites,
              &slot.elevation, render_params);
        }
      }
    }
  }
}

void TileDiagonalRenderer::emitSlotCommonItems(
    Slot &slot, const RenderContext &ctx, float size,
    const ItemRenderer::ItemRenderParams &render_params) {
  auto isItemSelected =
      makeDiagItemSelector(slot, ctx.floor_z, ctx.selection.provider);
  for (size_t i = 0; i < slot.common_count; ++i) {
    const auto &entry = common_cache_[slot.common_begin + i];
    // Preserve ground_alpha for non-ground blocking multi-tile item in ground slot.
    const float entry_base_alpha =
        (entry.stack_index == ItemRenderer::kGroundStackIndex)
            ? ctx.alpha
            : slot.item_alpha;
    const auto s =
        resolveDiagItemStyle(slot, entry.stack_index, entry_base_alpha);
    ctx.item_renderer.queueResolvedItem(
        entry, slot.screen_x, slot.screen_y, size, slot.tile_x, slot.tile_y,
        ctx.floor_z, ctx.anim_ticks, s.color, s.alpha, isItemSelected,
        ctx.view_settings, ctx.missing_sprites, &slot.elevation, render_params);
  }
}

void TileDiagonalRenderer::emitStageB(const RenderContext &ctx, float size,
                                      bool animate_creatures) {
  for (Slot &slot : slots_) {
    if (slot.defer_common_after_creatures) {
      continue;
    }
    const auto render_params = makeSlotRenderParams(slot, animate_creatures);
    emitSlotCommonItems(slot, ctx, size, render_params);
  }
}

void TileDiagonalRenderer::emitStageC(const RenderContext &ctx, float size,
                                      bool animate_creatures) {
  for (Slot &slot : slots_) {
    if (!slot.tile->hasCreature()) {
      continue;
    }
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
      ctx.creature_renderer.queue(
          &creature, slot.screen_x, slot.screen_y, size, slot.tile_x,
          slot.tile_y, ctx.floor_z, ctx.anim_ticks, cs.color, cs.alpha,
          static_cast<uint8_t>(creature.direction), animate_creatures,
          slot.elevation, ctx.missing_sprites,
          slot.in_selection_bounds ? ctx.selection.provider : nullptr);
    });
  }
}

void TileDiagonalRenderer::emitStageD(const RenderContext &ctx, float size,
                                      bool animate_creatures) {
  for (Slot &slot : slots_) {
    auto isItemSelected =
        makeDiagItemSelector(slot, ctx.floor_z, ctx.selection.provider);
    const auto stage_d_params = makeSlotRenderParams(slot, animate_creatures);
    if (slot.defer_common_after_creatures) {
      emitSlotCommonItems(slot, ctx, size, stage_d_params);
    }
    // Route OnTop items through queueResolvedItem for full parity with TileRenderer::queueTile.
    for (size_t i = 0; i < slot.on_top_count; ++i) {
      const auto &entry = on_top_cache_[slot.on_top_begin + i];
      const auto s =
          resolveDiagItemStyle(slot, entry.stack_index, slot.item_alpha);
      ctx.item_renderer.queueResolvedItem(
          entry, slot.screen_x, slot.screen_y, size, slot.tile_x, slot.tile_y,
          ctx.floor_z, ctx.anim_ticks, s.color, s.alpha, isItemSelected,
          ctx.view_settings, ctx.missing_sprites, nullptr, stage_d_params);
    }
    emitTilePostIndicators(ctx.emitter, *slot.tile, slot.screen_x,
                           slot.screen_y, size, ctx.alpha);
    if (!slot.is_overridden) {
      if (slot.tile_needs_tooltip && ctx.overlay_collector) {
        ctx.overlay_collector->addTooltip(slot.tile, slot.screen_x,
                                          slot.screen_y);
      }
      maybeRecordTooltipTile(*slot.tile, ctx.tooltip_tiles);
    }
  }
}

} // namespace MapEditor::Rendering
