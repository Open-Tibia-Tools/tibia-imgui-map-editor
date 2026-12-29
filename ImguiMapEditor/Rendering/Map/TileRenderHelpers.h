#pragma once

#include "Domain/ITileOverrideProvider.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/ColorFilter.h"
#include "Rendering/Overlays/OverlayCollector.h"
#include "Rendering/Tile/GroundRenderer.h"
#include "Rendering/Tile/TileColor.h"
#include "Rendering/Tile/TileIndicatorEmitter.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cstdint>
#include <vector>

namespace MapEditor::Rendering {

struct OverrideSlotStyle {
  TileColor color{1.0f, 1.0f, 1.0f};
  float alpha = 1.0f;
};

[[nodiscard]] constexpr bool
isOverrideSlotHidden(const Domain::TileOverrideView &ov,
                     bool slot_doomed) noexcept {
  return slot_doomed && ov.hide_doomed;
}

[[nodiscard]] inline OverrideSlotStyle resolveOverrideSlotStyle(
    const Domain::TileOverrideView &ov, const TileColor &base_color,
    float base_alpha, bool slot_translucent) noexcept {
  const bool any_flagged = ov.ground_translucent || ov.creature_translucent ||
                           ov.translucent_item_mask != 0u ||
                           ov.tail_items_translucent || ov.ground_doomed ||
                           ov.creature_doomed || ov.hasAnyDoomedItem();
  const bool apply_invalid =
      ov.tint_invalid && (slot_translucent || !any_flagged);
  TileColor col = base_color;
  if (apply_invalid) {
    col.g *= 0.38f;
    col.b *= 0.38f;
  }
  const float out_alpha =
      slot_translucent ? std::clamp(ov.translucent_alpha, 0.0f, 1.0f)
                       : base_alpha;
  return {col, out_alpha};
}

[[nodiscard]] inline const Domain::ItemType *
resolveTileItemType(const Domain::Item *item,
                    const Services::ClientDataService *client_data) {
  if (!item) {
    return nullptr;
  }
  const auto *type = item->getType();
  if (!type && client_data) {
    type = client_data->getItemTypeByServerId(item->getServerId());
  }
  return type;
}

[[nodiscard]] inline TileColor
calculateTileGroundColor(const Domain::Tile &tile,
                         const Services::ViewSettings *view_settings,
                         const Services::ClientDataService *client_data) {
  TileColor ground_color(1.0f, 1.0f, 1.0f);
  if (!view_settings) {
    return ground_color;
  }
  ground_color = ColorFilter::calculateGroundColor(tile, *view_settings, 0);

  if (view_settings->highlight_items) {
    const size_t item_count = tile.getItemCount();
    bool topmost_is_border = false;
    if (item_count > 0) {
      const auto *topmost = tile.getItems().back().get();
      const Domain::ItemType *top_type =
          resolveTileItemType(topmost, client_data);
      if (top_type) {
        topmost_is_border = top_type->isBorder();
      }
    }
    ground_color = ColorFilter::applyItemHighlight(ground_color, item_count,
                                                   topmost_is_border);
  }
  return ground_color;
}

inline void collectTileOverlayPrecheck(
    const Domain::Tile &tile, float screen_x, float screen_y,
    const Services::ViewSettings *view_settings,
    OverlayCollector *effective_collector, bool &check_tooltips,
    bool &tile_needs_tooltip) {
  if (!effective_collector || !view_settings ||
      tile.getZ() != view_settings->current_floor) {
    return;
  }
  if (tile.hasSpawn()) {
    effective_collector->addSpawn(&tile, screen_x, screen_y);
  }
  if (view_settings->show_tooltips) {
    check_tooltips = true;
    if (OverlayCollector::needsTooltip(&tile)) {
      tile_needs_tooltip = true;
    }
  }
}

inline void
maybeRecordTooltipTile(const Domain::Tile &tile,
                       std::vector<const Domain::Tile *> *tooltip_tiles) {
  if (!tooltip_tiles) {
    return;
  }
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

struct GroundSlotParams {
  const Domain::Item *ground = nullptr;
  float screen_x = 0.0f;
  float screen_y = 0.0f;
  float size = 0.0f;
  int tile_x = 0;
  int tile_y = 0;
  int tile_z = 0;
  const AnimationTicks &anim_ticks;
  TileColor ground_color{1.0f, 1.0f, 1.0f};
  float ground_alpha = 1.0f;
  bool is_ground_selected = false;
  const Services::ViewSettings *view_settings = nullptr;
  std::vector<uint32_t> &missing_sprites;
  float *accumulated_elevation = nullptr;
  const TileRenderMeta &tile_meta;
  bool animate_podiums = false;
  const Domain::TileOverrideView *override_view = nullptr;
};

inline void queueGroundSlot(GroundRenderer &ground_renderer,
                            const GroundSlotParams &p) {
  if (p.override_view != nullptr) {
    const auto g_style = resolveOverrideSlotStyle(
        *p.override_view, p.ground_color, p.ground_alpha,
        p.override_view->ground_translucent);
    if (p.override_view->ground_translucent && g_style.alpha < 0.999f &&
        p.override_view->underlay_ground != nullptr) {
      float underlay_elev = 0.0f;
      TileRenderMeta underlay_meta = p.tile_meta;
      ground_renderer.queue(p.override_view->underlay_ground, p.screen_x,
                            p.screen_y, p.size, p.tile_x, p.tile_y, p.tile_z,
                            p.anim_ticks, p.ground_color, p.ground_alpha, false,
                            p.view_settings, p.missing_sprites, &underlay_elev,
                            &underlay_meta, p.animate_podiums);
    }
    ground_renderer.queue(p.ground, p.screen_x, p.screen_y, p.size, p.tile_x,
                          p.tile_y, p.tile_z, p.anim_ticks, g_style.color,
                          g_style.alpha, p.is_ground_selected, p.view_settings,
                          p.missing_sprites, p.accumulated_elevation,
                          &p.tile_meta, p.animate_podiums);
    return;
  }

  ground_renderer.queue(p.ground, p.screen_x, p.screen_y, p.size, p.tile_x,
                        p.tile_y, p.tile_z, p.anim_ticks, p.ground_color,
                        p.ground_alpha, p.is_ground_selected, p.view_settings,
                        p.missing_sprites, p.accumulated_elevation,
                        &p.tile_meta, p.animate_podiums);
}

} // namespace MapEditor::Rendering
