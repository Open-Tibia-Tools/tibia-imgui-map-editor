#pragma once
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Rendering/Overlays/OverlayCollector.h"
#include <glm/glm.hpp>
#include <imgui.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Presentation {

struct ParchmentTooltipStyle {
  ImU32 bg_color = Config::Colors::PARCHMENT_BG;
  ImU32 border_color = Config::Colors::PARCHMENT_BORDER;
  ImU32 text_color = Config::Colors::PARCHMENT_TEXT;
  std::optional<ImU32> inner_border_color = IM_COL32(139, 69, 19, 100);
};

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
                           const std::vector<Rendering::OverlayEntry> &entries,
                           const glm::vec2 &camera_pos,
                           const glm::vec2 &viewport_pos,
                           const glm::vec2 &viewport_size, float zoom);

  /**
   * Render hover tooltip at mouse position (parchment style).
   */
  void renderHoverTooltip(ImDrawList *draw_list, Domain::ChunkedMap *map,
                          const glm::vec2 &mouse_pos_screen,
                          const glm::vec2 &mouse_pos_world, int floor,
                          const glm::vec2 &camera_pos,
                          const glm::vec2 &viewport_pos,
                          const glm::vec2 &viewport_size, float zoom);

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

  void drawParchmentTooltip(ImDrawList *draw_list, const glm::vec2 &pos,
                            std::string_view text,
                            const ParchmentTooltipStyle &style = {}) const;
};

} // namespace MapEditor::Presentation
