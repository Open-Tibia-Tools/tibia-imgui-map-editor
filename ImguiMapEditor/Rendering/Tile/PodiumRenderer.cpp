#include "Rendering/Tile/PodiumRenderer.h"
#include "Core/Config.h"
#include "Rendering/Tile/CreatureRenderer.h"
#include "Rendering/Tile/ItemRenderer.h"
#include "Services/ClientDataService.h"
#include <algorithm>

namespace MapEditor::Rendering {

std::optional<Domain::Outfit> PodiumRenderer::resolveDisplayOutfit(
    const Domain::PodiumData &podium,
    const Services::ClientDataService *client_data) noexcept {
  const bool has_outfit_dat =
      podium.show_outfit && podium.look_type != 0 &&
      (!client_data || client_data->getOutfitData(podium.look_type) != nullptr);
  const bool has_mount_dat =
      podium.show_mount && podium.look_mount != 0 &&
      (!client_data ||
       client_data->getOutfitData(podium.look_mount) != nullptr);

  if (!has_outfit_dat && !has_mount_dat) {
    return std::nullopt;
  }

  Domain::Outfit outfit{};
  if (has_outfit_dat) {
    outfit.lookType = podium.look_type;
    outfit.lookHead = podium.look_head;
    outfit.lookBody = podium.look_body;
    outfit.lookLegs = podium.look_legs;
    outfit.lookFeet = podium.look_feet;
    outfit.lookAddons = static_cast<uint16_t>(podium.look_addon & 0x3u);
    if (has_mount_dat) {
      outfit.lookMount = podium.look_mount;
      outfit.lookMountHead = podium.mount_head;
      outfit.lookMountBody = podium.mount_body;
      outfit.lookMountLegs = podium.mount_legs;
      outfit.lookMountFeet = podium.mount_feet;
    }
    return outfit;
  }

  // Mount-only display (show_outfit=false or invalid/zero look_type)
  outfit.lookType = podium.look_mount;
  outfit.lookHead = podium.mount_head;
  outfit.lookBody = podium.mount_body;
  outfit.lookLegs = podium.mount_legs;
  outfit.lookFeet = podium.mount_feet;
  outfit.lookAddons = 0;
  outfit.lookMount = 0;
  return outfit;
}

uint16_t PodiumRenderer::resolveEffectiveLookTypeEx(
    const Domain::PodiumData &podium,
    const Domain::RenderParityFlags &parity_flags) noexcept {
  if (!podium.show_outfit || podium.look_type != 0u ||
      podium.look_type_ex == 0u) {
    return 0u;
  }
  if (parity_flags.remap_tantugly_podium_ex &&
      podium.look_type_ex == kTantuglySourceLookTypeEx) {
    return kTantuglyRemappedLookTypeEx;
  }
  return podium.look_type_ex;
}

const Domain::ItemType *PodiumRenderer::resolveDisplayItemType(
    const Domain::PodiumData &podium,
    const Services::ClientDataService *client_data,
    const Domain::RenderParityFlags &parity_flags) noexcept {
  if (!client_data) {
    return nullptr;
  }
  const uint16_t effective_id =
      resolveEffectiveLookTypeEx(podium, parity_flags);
  if (effective_id == 0u) {
    return nullptr;
  }
  // Canary/Protobuf and DAT-only catalogs address LookTypeEx in client
  // appearance ID space (canary-main protocolgame writes lookTypeEx directly
  // on the wire). OTB/SRV catalogs resolve strictly by server ID without
  // falling back across ID spaces on collision.
  const bool look_type_ex_is_client_id =
      (client_data->getDataSource() == Domain::ItemDataSource::Protobuf ||
       client_data->getDataSource() == Domain::ItemDataSource::DAT ||
       parity_flags.remap_tantugly_podium_ex);
  return look_type_ex_is_client_id
             ? client_data->getItemTypeByClientId(effective_id)
             : client_data->getItemTypeByServerId(effective_id);
}

uint8_t PodiumRenderer::resolveEffectiveDirection(
    const Domain::PodiumData &podium,
    const Domain::RenderParityFlags &parity_flags) noexcept {
  if (podium.direction <= 3u) {
    return podium.direction;
  }
  return static_cast<uint8_t>(parity_flags.default_podium_direction & 3u);
}

void PodiumRenderer::queue(const Domain::PodiumData &podium,
                           const Domain::ItemType *item_type,
                           CreatureRenderer *creature_renderer,
                           ItemRenderer *item_renderer,
                           const Services::ClientDataService *client_data,
                           float screen_x, float screen_y, float size,
                           int tile_x, int tile_y, int tile_z,
                           const TileColor &color, float alpha,
                           float prior_elevation,
                           const AnimationTicks &anim_ticks,
                           bool animate_podium,
                           const Domain::RenderParityFlags &parity_flags,
                           std::vector<uint32_t> &missing_sprites) {
  const float scale = size / Config::Rendering::TILE_SIZE;
  const float item_elev =
      item_type ? static_cast<float>(item_type->elevationPixels()) * scale
                : 0.0f;
  const float total_elevation = std::max(0.0f, prior_elevation + item_elev);

  if (const Domain::ItemType *display_item =
          resolveDisplayItemType(podium, client_data, parity_flags);
      display_item && !display_item->sprite_ids.empty() && item_renderer) {
    float item_elev_accum = total_elevation;
    item_renderer->queueWithColor(
        display_item, screen_x, screen_y, size, tile_x, tile_y, tile_z,
        anim_ticks, missing_sprites, color.r, color.g, color.b, alpha,
        &item_elev_accum, nullptr);
    return;
  }

  if (!creature_renderer) {
    return;
  }
  const auto resolved_outfit = resolveDisplayOutfit(podium, client_data);
  if (!resolved_outfit) {
    return;
  }

  const uint8_t direction = resolveEffectiveDirection(podium, parity_flags);
  creature_renderer->queueStandingOutfit(
      *resolved_outfit, direction, screen_x, screen_y, size, color, alpha,
      total_elevation, anim_ticks, animate_podium, missing_sprites);
}

} // namespace MapEditor::Rendering
