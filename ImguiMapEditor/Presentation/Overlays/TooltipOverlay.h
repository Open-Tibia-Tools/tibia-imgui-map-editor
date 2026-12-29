#pragma once
#include "Core/Config.h"
#include "Domain/ICoordinateTransformer.h"
#include "Rendering/Overlays/OverlayCollector.h"
#include <glm/glm.hpp>
#include <imgui.h>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Presentation {

/**
 * Renders speech bubble tooltips on tiles with special attributes.
 * Single responsibility: tooltip visualization for action IDs, unique IDs,
 * door IDs, text, teleport destinations, and waypoints.
 */
class TooltipOverlay {
public:
  TooltipOverlay();

  /**
   * Optimized rendering using pre-collected overlay entries.
   */
  void renderFromCollector(ImDrawList *draw_list,
                           const Domain::ICoordinateTransformer &camera,
                           const std::vector<Rendering::OverlayEntry> &entries);

  /**
   * Set LOD mode to enable/disable simplified rendering.
   */
  void setLODMode(bool enabled) noexcept { is_lod_active_ = enabled; }

private:
  bool is_lod_active_ = false;
  std::string scratch_text_;

  void drawSpeechBubble(ImDrawList *draw_list, const glm::vec2 &tile_pos,
                        std::string_view text, bool is_waypoint, float zoom,
                        float scale) const;
};

} // namespace MapEditor::Presentation
