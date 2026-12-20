#pragma once

#include "Core/Config.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Position.h"
#include "Presentation/NotificationHelper.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <glm/glm.hpp>
#include <imgui.h>
#include <string>


namespace MapEditor {
namespace Rendering {

/**
 * Renders the status information overlay (coordinates, selection count, FPS).
 */
class StatusOverlay {
public:
  StatusOverlay() = default;

  void render(ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
              size_t selection_count, bool is_hovered,
              float framerate, size_t unique_tile_count = 0);

  void clearBounds() noexcept { has_last_bounds_ = false; }

  [[nodiscard]] bool isPointOverOverlay(const glm::vec2 &screen_pos) const noexcept {
    return has_last_bounds_ && screen_pos.x >= last_min_.x &&
           screen_pos.x <= last_max_.x && screen_pos.y >= last_min_.y &&
           screen_pos.y <= last_max_.y;
  }

private:
  bool has_last_bounds_ = false;
  ImVec2 last_min_{0.0f, 0.0f};
  ImVec2 last_max_{0.0f, 0.0f};
};

} // namespace Rendering
} // namespace MapEditor
