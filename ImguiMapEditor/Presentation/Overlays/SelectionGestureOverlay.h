#pragma once

#include "Core/HighlightSettings.h"
#include "Core/TextureHandle.h"
#include "Domain/ICoordinateTransformer.h"
#include "Services/Selection/FloorScopeHelper.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>
#include <string_view>
#include <vector>

namespace MapEditor::Presentation {

/**
 * Renders interactive selection gestures and cursor badges: drag selection
 * marquee boxes, lasso outlines, selection dimension labels, and cursor pills.
 *
 * Holds a hoisted scratch vector for lasso polyline points so steady-state
 * rendering performs zero per-frame allocations.
 */
class SelectionGestureOverlay {
public:
  SelectionGestureOverlay() = default;

  void renderDragBox(
      ImDrawList *draw_list, const glm::vec2 &start_screen,
      const glm::vec2 &current_screen,
      Services::Selection::SelectionOperationMode mode =
          Services::Selection::SelectionOperationMode::Replace,
      const Core::HighlightSettings *highlight_settings = nullptr) const;

  void renderLassoOverlay(
      ImDrawList *draw_list, const std::vector<glm::vec2> &points,
      const glm::vec2 &current_mouse,
      Services::Selection::SelectionOperationMode mode =
          Services::Selection::SelectionOperationMode::Replace,
      bool show_handles = true,
      const Core::HighlightSettings *highlight_settings = nullptr);

  void renderDragDimensions(
      ImDrawList *draw_list, const glm::vec2 &start_screen,
      const glm::vec2 &current_screen,
      const Domain::ICoordinateTransformer &camera,
      Services::Selection::SelectionOperationMode mode,
      const Core::HighlightSettings *highlight_settings = nullptr) const;

  void renderCursorBadge(ImDrawList *draw_list, const glm::vec2 &cursor_screen,
                         const Domain::ICoordinateTransformer &camera,
                         std::string_view text, uint32_t accent_color_argb,
                         const char *icon_glyph = nullptr,
                         Core::TextureHandle swatch_tex = {}) const;

  [[nodiscard]] static ImVec2
  clampBadgePos(const glm::vec2 &vp_pos, const glm::vec2 &vp_size,
                float desired_x, float desired_y, float box_w, float box_h,
                float flip_above_y) noexcept;

private:
  std::vector<ImVec2> lasso_scratch_points_;
};

} // namespace MapEditor::Presentation
