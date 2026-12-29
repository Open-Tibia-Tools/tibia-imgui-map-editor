#include "Presentation/Overlays/TooltipOverlay.h"
#include "Domain/Tile.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "UI/Core/Typography.h"
#include <algorithm>
#include <format>
#include <iterator>

namespace MapEditor::Presentation {

TooltipOverlay::TooltipOverlay() {
  scratch_text_.reserve(Config::Performance::TOOLTIP_TEXT_RESERVE);
}

void TooltipOverlay::renderFromCollector(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const std::vector<Rendering::OverlayEntry> &entries) {
  if (!draw_list || entries.empty()) {
    return;
  }

  // Controlled by LOD policy: if LOD is active, obey policy; otherwise show.
  const bool should_show =
      !is_lod_active_ || Rendering::LODPolicy::SHOW_TOOLTIPS;
  if (!should_show) {
    return;
  }

  const float zoom = camera.getZoom();
  if (!(zoom > 0.0f)) {
    return;
  }
  const float scale = std::clamp(zoom, 0.75f, 1.0f);
  UI::Typography::ScopedFont tooltip_font(UI::Typography::Role::Small);

  for (const auto &entry : entries) {
    const auto *tile = entry.tile;
    if (!tile) {
      continue;
    }

    const auto &tile_pos = tile->getPosition();

    bool has_content = false;
    bool is_waypoint = false;

    scratch_text_.clear();
    auto out = std::back_inserter(scratch_text_);

    if (entry.waypoint_name) {
      has_content = true;
      is_waypoint = true;
      std::format_to(out, "wp: {}\n", *entry.waypoint_name);
    }

    // Ground attributes
    if (const auto *ground = tile->getGround()) {
      if (ground->getActionId() > 0 || ground->getUniqueId() > 0) {
        std::format_to(out, "id: {}\n", ground->getServerId());
        if (ground->getActionId() > 0) {
          std::format_to(out, "aid: {}\n", ground->getActionId());
        }
        if (ground->getUniqueId() > 0) {
          std::format_to(out, "uid: {}\n", ground->getUniqueId());
        }
        has_content = true;
      }
    }

    // Item attributes
    for (const auto &item_ptr : tile->getItems()) {
      const auto *item = item_ptr.get();
      const std::string_view item_text = item->getText();
      const auto *dest = item->getTeleportDestination();
      const bool item_has_attrs =
          (item->getActionId() > 0 || item->getUniqueId() > 0 ||
           item->getDoorId() > 0 || !item_text.empty() || dest != nullptr);

      if (item_has_attrs) {
        has_content = true;
        std::format_to(out, "id: {}\n", item->getServerId());
        if (item->getActionId() > 0) {
          std::format_to(out, "aid: {}\n", item->getActionId());
        }
        if (item->getUniqueId() > 0) {
          std::format_to(out, "uid: {}\n", item->getUniqueId());
        }
        if (item->getDoorId() > 0) {
          std::format_to(out, "door id: {}\n", item->getDoorId());
        }
        if (!item_text.empty()) {
          std::format_to(out, "text: {}\n", item_text);
        }
        if (dest) {
          std::format_to(out, "dest: {}, {}, {}\n", dest->x, dest->y, dest->z);
        }
      }
    }

    if (has_content) {
      // Project world position to screen space via camera SSoT parallax
      const glm::vec2 screen_pos = camera.tileToScreen(tile_pos);
      drawSpeechBubble(draw_list, screen_pos, scratch_text_, is_waypoint, zoom,
                       scale);
    }
  }
}

void TooltipOverlay::drawSpeechBubble(ImDrawList *draw_list,
                                      const glm::vec2 &tile_pos,
                                      std::string_view text, bool is_waypoint,
                                      float zoom, float scale) const {
  const float tile_size = Config::Rendering::TILE_SIZE * zoom;
  const float center_x = tile_pos.x + tile_size * 0.5f;
  const float tile_top_y = tile_pos.y;

  constexpr float kMaxTextWidth = 180.0f;
  const char *text_begin = text.empty() ? "" : text.data();
  const char *text_end = text_begin + text.size();
  const ImVec2 text_size =
      ImGui::CalcTextSize(text_begin, text_end, false, kMaxTextWidth);

  const ImVec2 padding(4.0f * scale, 2.0f * scale);
  const float bubble_width = text_size.x + padding.x * 2.0f;
  const float bubble_height = text_size.y + padding.y * 2.0f;

  const float pointer_size = 5.0f * scale;
  const float bubble_left = center_x - bubble_width * 0.5f;
  const float bubble_bottom = tile_top_y - pointer_size;
  const float bubble_top = bubble_bottom - bubble_height;

  const ImU32 bg_color = is_waypoint ? Config::Colors::TOOLTIP_WAYPOINT_BG
                                     : Config::Colors::TOOLTIP_NORMAL_BG;
  const ImU32 border_color = Config::Colors::TOOLTIP_BORDER;
  const ImU32 text_color = Config::Colors::TOOLTIP_TEXT;

  draw_list->AddRectFilled(ImVec2(bubble_left, bubble_top),
                           ImVec2(bubble_left + bubble_width, bubble_bottom),
                           bg_color, 2.0f * scale);

  const ImVec2 p1(center_x - pointer_size, bubble_bottom);
  const ImVec2 p2(center_x + pointer_size, bubble_bottom);
  const ImVec2 p3(center_x, tile_top_y);
  draw_list->AddTriangleFilled(p1, p2, p3, bg_color);

  draw_list->AddRect(ImVec2(bubble_left, bubble_top),
                     ImVec2(bubble_left + bubble_width, bubble_bottom),
                     border_color, 2.0f * scale, 0, 1.0f * scale);

  draw_list->AddLine(p1, p3, border_color, 1.0f * scale);
  draw_list->AddLine(p2, p3, border_color, 1.0f * scale);

  draw_list->AddText(nullptr, 0.0f,
                     ImVec2(bubble_left + padding.x, bubble_top + padding.y),
                     text_color, text_begin, text_end, kMaxTextWidth);
}

} // namespace MapEditor::Presentation
