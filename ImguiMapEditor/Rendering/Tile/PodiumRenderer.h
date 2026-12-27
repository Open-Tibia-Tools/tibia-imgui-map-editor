#pragma once

#include "Domain/FormatRules.h"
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
class ItemRenderer;

/**
 * Pure, zero-allocation helper rendering OTBM Podium outfits, mounts, and
 * look_type_ex item displays through CreatureRenderer / ItemRenderer so cached
 * (tile_batch) and dynamic (sprite_batch) paths remain pixel-identical.
 */
class PodiumRenderer {
public:
  static constexpr uint16_t kTantuglySourceLookTypeEx = 35105u;
  static constexpr uint16_t kTantuglyRemappedLookTypeEx = 39003u;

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
   * Resolve effective look_type_ex item ID when look_type == 0 and show_outfit
   * is enabled. Applies the Canary Tantugly's Head remap (35105 -> 39003) when
   * parity_flags.remap_tantugly_podium_ex is enabled.
   */
  [[nodiscard]] static uint16_t resolveEffectiveLookTypeEx(
      const Domain::PodiumData &podium,
      const Domain::RenderParityFlags &parity_flags = {}) noexcept;

  /**
   * Resolve the ItemType to display for a look_type_ex podium (returns nullptr
   * if look_type != 0, show_outfit is false, or item ID is unknown).
   */
  [[nodiscard]] static const Domain::ItemType *resolveDisplayItemType(
      const Domain::PodiumData &podium,
      const Services::ClientDataService *client_data,
      const Domain::RenderParityFlags &parity_flags = {}) noexcept;

  /**
   * Resolve effective facing direction (0..3), falling back to
   * parity_flags.default_podium_direction when podium.direction is unset (> 3).
   */
  [[nodiscard]] static uint8_t resolveEffectiveDirection(
      const Domain::PodiumData &podium,
      const Domain::RenderParityFlags &parity_flags = {}) noexcept;

  /**
   * Queue podium outfit/mount or look_type_ex item quads elevated by
   * prior_elevation + item elevation.
   */
  static void queue(const Domain::PodiumData &podium,
                    const Domain::ItemType *item_type,
                    CreatureRenderer *creature_renderer,
                    ItemRenderer *item_renderer,
                    const Services::ClientDataService *client_data,
                    float screen_x, float screen_y, float size,
                    int tile_x, int tile_y, int tile_z,
                    const TileColor &color, float alpha, float prior_elevation,
                    const AnimationTicks &anim_ticks, bool animate_podium,
                    const Domain::RenderParityFlags &parity_flags,
                    std::vector<uint32_t> &missing_sprites);
};

} // namespace Rendering
} // namespace MapEditor
