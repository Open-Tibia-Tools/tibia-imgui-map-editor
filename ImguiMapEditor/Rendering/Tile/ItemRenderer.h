#pragma once
#include "../../Core/Config.h"
#include "../ColorFilter.h"
#include "../Overlays/OverlayCollector.h"
#include "Domain/FormatRules.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/TileInstance.h"
#include "Rendering/Tile/TileColor.h"
#include "Rendering/Tile/TileIndicatorEmitter.h"
#include "Rendering/Utils/SpriteEmitter.h"
#include "Services/ClientDataService.h"
#include "Services/SecondaryClientConstants.h"
#include "Services/SecondaryClientData.h"
#include "Services/ViewSettings.h"
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <vector>

namespace MapEditor {

namespace Services {
class SpriteManager;
class ClientDataService;
class SecondaryClientData;
class TechnicalItemRegistry;
} // namespace Services

namespace Rendering {

class CreatureRenderer;

/**
 * Handles item sprite rendering with stacking, patterns, and animation.
 *
 * Extracted from TileRenderer to separate item-specific logic.
 * Handles both ground items (when delegated) and stacked items.
 */
class ItemRenderer {
public:
  static constexpr float TILE_SIZE = 32.0f;
  static constexpr uint32_t kGroundStackIndex =
      std::numeric_limits<uint32_t>::max();

  struct RenderItem {
    const Domain::Item *item;
    const Domain::ItemType *type;
    uint32_t stack_index = 0;
  };

  struct ItemRenderParams {
    bool tile_has_hook_south = false;
    bool tile_has_hook_east = false;
    bool check_tooltips = false;
    bool *out_has_tooltip = nullptr;
    const TileRenderMeta *tile_meta = nullptr;
    bool animate_podium_outfits = false;
  };

  struct ItemDrawOptions {
    uint32_t sprite_id_offset = 0;
    bool tile_has_hook_south = false;
    bool tile_has_hook_east = false;
    uint32_t render_flags = 0;
    uint32_t house_id = 0;
    bool animate_podium_outfits = false;
    bool clamp_empty_splash_to_water = false;
  };

  // NOTE: client_data is const - read-only access for item type lookup
  ItemRenderer(SpriteEmitter &emitter, Services::SpriteManager &sprites,
               const Services::ClientDataService *client_data);

  /**
   * Set secondary client provider for cross-version item lookup.
   */
  void setSecondaryClientProvider(Services::SecondaryClientProvider provider) {
    secondary_client_.setProvider(std::move(provider));
  }

  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *tech_items) noexcept {
    technical_items_ = tech_items;
  }

  void setCreatureRenderer(CreatureRenderer *creature_renderer) noexcept {
    creature_renderer_ = creature_renderer;
  }

  void setRenderParityFlags(const Domain::RenderParityFlags &flags) noexcept {
    parity_flags_ = flags;
  }

  [[nodiscard]] const Domain::RenderParityFlags &
  getRenderParityFlags() const noexcept {
    return parity_flags_;
  }

  void queueIndicator(float screen_x, float screen_y, float size,
                      Core::TileIndicatorType type, float alpha,
                      bool is_selected = false) {
    emitGpuTileIndicator(emitter_, screen_x, screen_y, size, type, alpha,
                         is_selected);
  }

  /**
   * Queue all items from a tile for rendering using pre-resolved types.
   *
   * @param items Span of items with resolved types
   * @param screen_x/y Screen position
   * @param size Tile size (TILE_SIZE * zoom)
   * @param tile_x/y/z Tile world coordinates
   * @param anim_ticks Pre-calculated animation ticks
   * @param ground_color Ground color for border inheritance
   * @param alpha Base alpha
   * @param isSelected Lambda to check if item is selected
   * @param view_settings View settings for locked door highlighting
   * @param missing_sprites Output: sprites not yet loaded
   * @param accumulated_elevation In/Out: elevation for item stacking
   */
  template <typename SelectFunc>
  void
  queueResolvedItem(const RenderItem &entry, float screen_x, float screen_y,
                    float size, int tile_x, int tile_y, int tile_z,
                    const AnimationTicks &anim_ticks,
                    const TileColor &ground_color, float alpha,
                    SelectFunc &&isSelected,
                    const Services::ViewSettings *view_settings,
                    std::vector<uint32_t> &missing_sprites,
                    float *accumulated_elevation,
                    const ItemRenderParams &params = {});

  template <typename SelectFunc>
  void
  queueAll(std::span<const RenderItem> items,
           float screen_x, float screen_y, float size, int tile_x, int tile_y,
           int tile_z, const AnimationTicks &anim_ticks,
           const TileColor &ground_color, float alpha, SelectFunc &&isSelected,
           const Services::ViewSettings *view_settings,
           std::vector<uint32_t> &missing_sprites, float *accumulated_elevation,
           const ItemRenderParams &params = {});

  /**
   * Queue a single item with explicit color.
   * Core rendering logic for items with patterns, animation, stacking.
   */
  void queueWithColor(const Domain::ItemType *item_type, float screen_x,
                      float screen_y, float size, int tile_x, int tile_y,
                      int tile_z, const AnimationTicks &anim_ticks,
                      std::vector<uint32_t> &missing_sprites, float r, float g,
                      float b, float alpha,
                      float *accumulated_elevation = nullptr,
                      const Domain::Item *item_inst = nullptr,
                      const ItemDrawOptions &options = {});

  /**
   * Queue an invalid item placeholder (colored square).
   */
  void queueInvalidPlaceholder(float screen_x, float screen_y, float size,
                               float alpha, float r, float g, float b);

  void setReadOnlyLookup(bool enabled) { readonly_lookup_ = enabled; }

private:
  const AtlasRegion *lookupRegion(uint32_t sprite_id) const;
  void emitSingleQuad(float draw_x, float draw_y, float quad_w, float quad_h,
                      uint32_t sprite_id, const AtlasRegion &region, float r,
                      float g, float b, float alpha, uint32_t render_flags = 0,
                      uint32_t house_id = 0) const;
  void emitMultiSpriteGrid(const Domain::ItemType *item_type, float adjusted_x,
                           float adjusted_y, float scale, size_t pattern_offset,
                           uint32_t sprite_id_offset,
                           std::vector<uint32_t> &missing_sprites, float r,
                           float g, float b, float alpha,
                           int tile_x = 0, int tile_y = 0, int tile_z = 0,
                           uint16_t base_pattern_slot = 0,
                           uint32_t render_flags = 0, uint32_t house_id = 0);

  SpriteEmitter &emitter_;
  Services::SpriteManager &sprite_manager_;
  const Services::ClientDataService *client_data_; // Non-owning, read-only
  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  CreatureRenderer *creature_renderer_ = nullptr; // Non-owning, for podiums
  Services::SecondaryClientHandle secondary_client_;
  Domain::RenderParityFlags parity_flags_{};
  bool readonly_lookup_ = false;
};

// Template implementation must be in header
template <typename SelectFunc>
void ItemRenderer::queueResolvedItem(
    const RenderItem &entry, float screen_x, float screen_y, float size,
    int tile_x, int tile_y, int tile_z, const AnimationTicks &anim_ticks,
    const TileColor &ground_color, float alpha, SelectFunc &&isSelected,
    const Services::ViewSettings *view_settings,
    std::vector<uint32_t> &missing_sprites, float *accumulated_elevation,
    const ItemRenderParams &params) {
  bool show_invalid = view_settings && view_settings->show_invalid_items;
  bool highlight_locked_doors =
      view_settings && view_settings->highlight_locked_doors;
  const auto *item = entry.item;
  const auto *item_type = entry.type;

  // Secondary client fallback
  bool is_from_secondary = false;
  auto *sec_client = secondary_client_.get();
  if (!item_type && show_invalid && sec_client && sec_client->isActive()) {
    item_type = sec_client->getItemTypeByServerId(item->getServerId());
    is_from_secondary = (item_type != nullptr);
  }

  // Integrated Tooltip Check (Bolt Optimization)
  if (params.check_tooltips && params.out_has_tooltip &&
      !(*params.out_has_tooltip)) {
    if (OverlayCollector::needsTooltip(item)) {
      *params.out_has_tooltip = true;
    }
  }

  // Item is invalid if missing/unrenderable, malformed OTBM, or deprecated under
  // active parity rules (P0-15: identical on cached & dynamic paths).
  const bool is_invalid = isItemRenderInvalid(
      item, item_type, parity_flags_.disallow_deprecated_items);
  const bool is_sel = isSelected(entry.stack_index);

  if (!is_from_secondary && is_invalid) {
    queueIndicator(screen_x, screen_y, size,
                   Core::TileIndicatorType::InvalidItem, alpha, is_sel);
    return;
  }
  if (item_type) {
    const auto tech =
        classifyTechnicalItem(item_type, client_data_, technical_items_);
    if (tech != Core::TileIndicatorType::None) {
      queueIndicator(screen_x, screen_y, size, tech, alpha, is_sel);
      return;
    }
  }

  if (item_type && !item_type->sprite_ids.empty()) {
    // Calculate item color (borders inherit ground color)
    const bool is_border = item_type->isBorder() && !item_type->isOnTop();
    TileColor item_color =
        ColorFilter::calculateItemColor(item_type, ground_color, is_border);

    // Locked door highlighting (type-level or instance-level)
    if (highlight_locked_doors && item_type->isDoor() &&
        (item_type->isLocked() || item->getActionId() != 0 ||
         item->getUniqueId() != 0 || item->getDoorId() != 0)) {
      item_color.g *= 0.5f;
      item_color.b *= 0.5f;
    }

    // Selection tinting (zero-alloc by stack_index)
    if (is_sel) {
      item_color.r *= 0.5f;
      item_color.g *= 0.5f;
      item_color.b *= 0.5f;
    }

    float use_alpha = alpha;
    uint32_t sprite_offset = 0;

    // Secondary client tinting (yellow for stacked items)
    if (is_from_secondary && sec_client) {
      float tint = sec_client->getTintIntensity();
      item_color.b *= (1.0f - tint);
      use_alpha *= sec_client->getAlphaMultiplier();
      sprite_offset = Services::SECONDARY_SPRITE_OFFSET;
    }

    // P1-29: groundless tiles with items are unwalkable on all servers; tag
    // items on groundless tiles so Show Blocking highlights them cleanly.
    const bool is_blocking =
        item_type->isBlocking() ||
        (params.tile_meta && !params.tile_meta->has_ground &&
         params.tile_meta->is_tile_blocking);
    const uint32_t render_flags = buildSpriteRenderFlags(
        false, is_border, is_blocking,
        params.tile_meta && params.tile_meta->is_house_tile, is_sel);
    const uint32_t house_id = params.tile_meta ? params.tile_meta->house_id : 0u;

    queueWithColor(item_type, screen_x, screen_y, size, tile_x, tile_y,
                   tile_z, anim_ticks, missing_sprites, item_color.r,
                   item_color.g, item_color.b, use_alpha,
                   accumulated_elevation, item,
                   ItemDrawOptions{
                       .sprite_id_offset = sprite_offset,
                       .tile_has_hook_south = params.tile_has_hook_south,
                       .tile_has_hook_east = params.tile_has_hook_east,
                       .render_flags = render_flags,
                       .house_id = house_id,
                       .animate_podium_outfits = params.animate_podium_outfits,
                   });
  } else if (is_invalid) {
    queueIndicator(screen_x, screen_y, size,
                   Core::TileIndicatorType::InvalidItem, alpha, is_sel);
  }
}

template <typename SelectFunc>
void ItemRenderer::queueAll(
    std::span<const RenderItem> items, float screen_x,
    float screen_y, float size, int tile_x, int tile_y, int tile_z,
    const AnimationTicks &anim_ticks, const TileColor &ground_color,
    float alpha, SelectFunc &&isSelected,
    const Services::ViewSettings *view_settings,
    std::vector<uint32_t> &missing_sprites, float *accumulated_elevation,
    const ItemRenderParams &params) {
  // PASS 1a: OnBottom order == 1 (borders/clips) — zero-allocation 2-pass (P1-03)
  for (const auto &entry : items) {
    if (entry.type && entry.type->isOnBottom() && !entry.type->isOnTop() &&
        entry.type->always_on_top_order == 1) {
      queueResolvedItem(entry, screen_x, screen_y, size, tile_x, tile_y, tile_z,
                        anim_ticks, ground_color, alpha, isSelected,
                        view_settings, missing_sprites, accumulated_elevation,
                        params);
    }
  }

  // PASS 1b: OnBottom order != 1 (walls/bottom) — zero-allocation 2-pass (P1-03)
  for (const auto &entry : items) {
    if (entry.type && entry.type->isOnBottom() && !entry.type->isOnTop() &&
        entry.type->always_on_top_order != 1) {
      queueResolvedItem(entry, screen_x, screen_y, size, tile_x, tile_y, tile_z,
                        anim_ticks, ground_color, alpha, isSelected,
                        view_settings, missing_sprites, accumulated_elevation,
                        params);
    }
  }

  // PASS 2: Common items — forward (painter's algorithm: draw bottom first)
  for (const auto &entry : items) {
    if (entry.type && entry.type->isOnBottom()) continue;
    if (entry.type && entry.type->isOnTop()) continue;
    queueResolvedItem(entry, screen_x, screen_y, size, tile_x, tile_y, tile_z,
                      anim_ticks, ground_color, alpha, isSelected,
                      view_settings, missing_sprites, accumulated_elevation,
                      params);
  }

  // NOTE: OnTop items rendered per-tile in TileRenderer::queueTile()
}

} // namespace Rendering
} // namespace MapEditor
