#pragma once
#include "Core/Config.h"
#include "Domain/FluidColorMap.h"
#include "Domain/Outfit.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/PreviewMultiCellLayout.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Visual/SpriteUtils.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>
#include <optional>

namespace MapEditor {
namespace Rendering {

struct OutfitRenderParams {
  ImDrawList *draw_list = nullptr;
  const Domain::Outfit *outfit = nullptr;
  const Services::ClientDataService *client_data = nullptr;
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
  Domain::FluidMapping fluid_mapping = Domain::FluidMapping::Tfs;
};

struct MountedDrawOrigins {
  glm::vec2 mount_origin{0.0f};
  glm::vec2 rider_origin{0.0f};
};

struct SnappedScreenRect {
  float x0 = 0.0f;
  float y0 = 0.0f;
  float x1 = 0.0f;
  float y1 = 0.0f;
};

/**
 * Snap a SE-anchored multi-cell sprite quad to integer pixel edges so adjacent
 * sub-tiles share exact boundaries with zero seams under fractional zoom.
 */
[[nodiscard]] inline SnappedScreenRect
computeEdgeSnappedCellRect(float cell_se_x, float cell_se_y, float tex_width,
                           float tex_height, float zoom) noexcept {
  const float w = tex_width * zoom;
  const float h = tex_height * zoom;
  const float draw_x = std::floor(cell_se_x - w);
  const float draw_y = std::floor(cell_se_y - h);
  const float snapped_w = std::max(1.0f, std::floor(cell_se_x) - draw_x);
  const float snapped_h = std::max(1.0f, std::floor(cell_se_y) - draw_y);
  return {draw_x, draw_y, draw_x + snapped_w, draw_y + snapped_h};
}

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
