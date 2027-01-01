#include "GroundRenderer.h"
#include "Core/Config.h"
#include "Services/ClientDataService.h"
#include "Services/SecondaryClientConstants.h"
#include "Services/SecondaryClientData.h"
#include "Rendering/ColorFilter.h"
#include "ItemRenderer.h"
namespace MapEditor {
namespace Rendering {

GroundRenderer::GroundRenderer(ItemRenderer &item_renderer,
                               const Services::ClientDataService *client_data)
    : item_renderer_(item_renderer), client_data_(client_data) {}

bool GroundRenderer::queue(const Domain::Item *ground, float screen_x,
                           float screen_y, float size, int tile_x, int tile_y,
                           int tile_z, const AnimationTicks &anim_ticks,
                           const TileColor &color, float alpha,
                           bool is_selected,
                           const Services::ViewSettings *view_settings,
                           std::vector<uint32_t> &missing_sprites,
                           float *accumulated_elevation,
                           const TileRenderMeta *tile_meta,
                           bool animate_podium_outfits) {
  if (!ground)
    return false;

  const auto *item_type = ground->getType();
  if (!item_type && client_data_) {
    item_type = client_data_->getItemTypeByServerId(ground->getServerId());
  }

  // Secondary client fallback - ONLY if show_invalid_items is enabled
  bool is_from_secondary = false;
  bool show_invalid = view_settings && view_settings->show_invalid_items;
  auto *sec_client = secondary_client_.get();

  if (!item_type && show_invalid && sec_client && sec_client->isActive()) {
    item_type = sec_client->getItemTypeByServerId(ground->getServerId());
    is_from_secondary = (item_type != nullptr);
  }

  // Ground is invalid if missing/unrenderable, malformed OTBM, or deprecated
  // under active parity rules (identical on cached & dynamic paths).
  const bool is_invalid = isItemRenderInvalid(
      ground, item_type,
      item_renderer_.getRenderParityFlags().disallow_deprecated_items);

  if (!is_from_secondary && is_invalid) {
    item_renderer_.queueIndicator(screen_x, screen_y, size,
                                  Core::TileIndicatorType::InvalidGround, alpha,
                                  is_selected);
    return true;
  }

  if (item_type) {
    const auto tech =
        classifyTechnicalItem(item_type, client_data_, technical_items_);
    if (tech != Core::TileIndicatorType::None) {
      item_renderer_.queueIndicator(screen_x, screen_y, size, tech, alpha,
                                    is_selected);
      return true;
    }
  }

  if (item_type && !item_type->sprite_ids.empty()) {
    // Check for blocking ground transparency
    float final_alpha = alpha;
    if (view_settings && view_settings->show_wall_outline) {
      if (item_type->isBlockingGround()) {
        final_alpha = 0.5f;
      }
    }

    // Calculate final color
    TileColor final_color = color;

    // Selection tinting (RME-style: halve all channels)
    if (is_selected) {
      final_color.r *= 0.5f;
      final_color.g *= 0.5f;
      final_color.b *= 0.5f;
    }

    // Secondary client tinting (red tint)
    if (is_from_secondary && sec_client) {
      float tint = sec_client->getTintIntensity();
      final_color.g *= (1.0f - tint);
      final_color.b *= (1.0f - tint);
      final_alpha *= sec_client->getAlphaMultiplier();
    }

    uint32_t sprite_offset =
        is_from_secondary ? Services::SECONDARY_SPRITE_OFFSET : 0;

    const bool is_blocking =
        item_type->isBlocking() || (tile_meta && tile_meta->is_tile_blocking);
    const bool is_house = tile_meta && tile_meta->is_house_tile;
    const uint32_t house_id = tile_meta ? tile_meta->house_id : 0u;
    const uint32_t render_flags = buildSpriteRenderFlags({
        .is_ground = true,
        .is_border = false,
        .is_blocking = is_blocking,
        .is_house_tile = is_house,
        .is_selected = is_selected,
    });

    // Delegate to ItemRenderer for actual sprite queueing
    item_renderer_.queueWithColor(
        item_type, screen_x, screen_y, size, tile_x, tile_y, tile_z, anim_ticks,
        missing_sprites, final_color.r, final_color.g, final_color.b,
        final_alpha, accumulated_elevation, ground,
        ItemRenderer::ItemDrawOptions{
            .sprite_id_offset = sprite_offset,
            .render_flags = render_flags,
            .house_id = house_id,
            .animate_podium_outfits = animate_podium_outfits,
        });
    return true;
  } else if (is_invalid) {
    item_renderer_.queueIndicator(screen_x, screen_y, size,
                                  Core::TileIndicatorType::InvalidGround, alpha,
                                  is_selected);
    return true;
  }

  return false;
}

} // namespace Rendering
} // namespace MapEditor
