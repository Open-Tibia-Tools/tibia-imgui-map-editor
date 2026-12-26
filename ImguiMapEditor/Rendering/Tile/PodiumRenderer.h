#pragma once

#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Tile/TileColor.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor {

namespace Services {
class ClientDataService;
} // namespace Services

namespace Rendering {

class CreatureRenderer;

/**
 * Pure, zero-allocation helper rendering OTBM Podium outfits and mounts
 * through CreatureRenderer so cached (tile_batch) and dynamic (sprite_batch)
 * paths remain pixel-identical.
 */
class PodiumRenderer {
public:
  /**
   * Convert typed PodiumData into an effective Domain::Outfit for rendering.
   * Returns std::nullopt when neither outfit nor mount is enabled/available.
   * Mount-only podiums (show_outfit=false or look_type=0 with show_mount=true)
   * promote look_mount + mount colors into the primary outfit slot.
   */
  [[nodiscard]] static std::optional<Domain::Outfit>
  resolveDisplayOutfit(const Domain::PodiumData &podium,
                       const Services::ClientDataService *client_data) noexcept;

  /**
   * Queue podium outfit/mount quads elevated by prior_elevation + item elevation.
   */
  static void queue(const Domain::PodiumData &podium,
                    const Domain::ItemType *item_type,
                    CreatureRenderer &creature_renderer,
                    const Services::ClientDataService *client_data,
                    float screen_x, float screen_y, float size,
                    const TileColor &color, float alpha, float prior_elevation,
                    const AnimationTicks &anim_ticks, bool animate_podium,
                    std::vector<uint32_t> &missing_sprites);
};

} // namespace Rendering
} // namespace MapEditor
