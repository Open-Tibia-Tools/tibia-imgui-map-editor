#pragma once
#include "Core/Config.h"
#include "Domain/Outfit.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/PreviewMultiCellLayout.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Utils/SpriteUtils.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>
#include <optional>
#include <string>

namespace MapEditor {
namespace Rendering {

struct OutfitRenderParams {
  ImDrawList *draw_list = nullptr;
  const Domain::Outfit *outfit = nullptr;
  Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  OverlaySpriteCache *overlay_cache = nullptr;
  glm::vec2 screen_pos{0.0f};
  float zoom = 1.0f;
  uint8_t direction = 2;
  int animation_frame = 0;
  ImU32 tint = IM_COL32(255, 255, 255, 255);
  bool animate_creatures = false;
  int64_t creature_elapsed_ms = 0;
  bool animate_items = false;
  int64_t item_elapsed_ms = 0;
  std::optional<Domain::Position> world_pos;
};

struct MountedDrawOrigins {
  glm::vec2 mount_origin{0.0f};
  glm::vec2 rider_origin{0.0f};
};

/**
 * Compute mount and rider screen origins matching CreatureRenderer / OTClient:
 *   mount renders at (screen_pos - mount_offset) - mount_offset
 *   rider renders at (screen_pos - mount_offset + outfit_offset) - outfit_offset
 */
[[nodiscard]] inline MountedDrawOrigins
computeMountedDrawOrigins(const glm::vec2 &screen_pos,
                          const glm::vec2 &mount_offset_px,
                          const glm::vec2 &outfit_offset_px) noexcept {
  const glm::vec2 mount_origin = screen_pos - mount_offset_px;
  const glm::vec2 rider_origin = mount_origin + outfit_offset_px;
  return {mount_origin, rider_origin};
}

/**
 * Renders creature outfits with proper sprite composition.
 * Handles:
 * - Multi-tile / multi-layer lookItem disguises
 * - Multi-layer outfit sprite rendering (base + addons + mounts)
 * - Direction-based sprite selection
 * - Name label rendering
 *
 * Single responsibility: outfit sprite composition and rendering.
 */
class OutfitOverlay {
public:
  OutfitOverlay() = default;

  /**
   * Render an outfit or lookItem disguise into an ImGui draw list.
   * @return true if at least one sprite quad was emitted.
   */
  bool render(const OutfitRenderParams &params);

  /**
   * Render creature name label above sprite.
   */
  void renderName(ImDrawList *draw_list, const std::string &name,
                  const glm::vec2 &center, float sprite_height, float zoom);

private:
  bool renderLookItem(const OutfitRenderParams &params, uint16_t look_item);

  bool renderOutfitLayer(ImDrawList *draw_list,
                         const IO::ClientItem *outfit_data,
                         const std::vector<uint32_t> &sprites,
                         bool use_walking_group, int dir, int frame,
                         int z_pattern, uint16_t addons, uint8_t head,
                         uint8_t body, uint8_t legs, uint8_t feet,
                         Services::SpriteManager *sprite_manager,
                         OverlaySpriteCache *overlay_cache,
                         const glm::vec2 &screen_pos, float zoom, ImU32 tint);

  Presentation::PreviewMultiCellScratch<Texture *> item_scratch_;

  static constexpr float TILE_SIZE = Config::Rendering::TILE_SIZE;
};

} // namespace Rendering
} // namespace MapEditor
