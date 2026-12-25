#include "Presentation/Overlays/TooltipOverlay.h"
#include "Rendering/Utils/CoordUtils.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "UI/Core/Typography.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <iterator>

namespace MapEditor::Presentation {

namespace {

[[nodiscard]] std::string_view truncateUtf8Prefix(std::string_view text,
                                                  size_t max_bytes) noexcept {
  if (text.size() <= max_bytes) {
    return text;
  }
  size_t len = max_bytes;
  while (len > 0 &&
         (static_cast<unsigned char>(text[len]) & 0xC0u) == 0x80u) {
    --len;
  }
  return text.substr(0, len);
}

} // namespace

TooltipOverlay::TooltipOverlay() {
  scratch_text_.reserve(Config::Performance::TOOLTIP_TEXT_RESERVE);
}

void TooltipOverlay::renderFromCollector(
    ImDrawList *draw_list,
    const std::vector<Rendering::OverlayEntry> &entries,
    const glm::vec2 &camera_pos, const glm::vec2 &viewport_pos,
    const glm::vec2 &viewport_size, float zoom) {
  if (!draw_list || entries.empty()) {
    return;
  }

  // Controlled by LOD policy: if LOD is active, obey policy; otherwise show.
  const bool should_show =
      !is_lod_active_ || Rendering::LODPolicy::SHOW_TOOLTIPS;
  if (!should_show) {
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
      // Project world position to screen space with camera zoom and floor
      // parallax applied.
      const glm::vec2 screen_pos = Rendering::Utils::tileToScreen(
          tile_pos, camera_pos, viewport_pos, viewport_size, zoom);
      drawSpeechBubble(draw_list, screen_pos, scratch_text_, is_waypoint, zoom,
                       scale);
    }
  }
}

void TooltipOverlay::renderHoverTooltip(
    ImDrawList *draw_list, Domain::ChunkedMap *map,
    const glm::vec2 &mouse_pos_screen, const glm::vec2 &mouse_pos_world,
    int floor, const glm::vec2 &camera_pos, const glm::vec2 &viewport_pos,
    const glm::vec2 &viewport_size, float zoom) {
  if (!draw_list || !map) {
    return;
  }

  const int tx = static_cast<int>(std::floor(mouse_pos_world.x));
  const int ty = static_cast<int>(std::floor(mouse_pos_world.y));

  const Domain::Position pos(tx, ty, floor);
  const auto *tile = map->getTile(pos);
  if (!tile) {
    return;
  }

  scratch_text_.clear();
  auto out = std::back_inserter(scratch_text_);
  bool has_content = false;
  bool has_waypoint = false;

  // Check for waypoint using O(1) lookup
  if (const auto *wp = map->getWaypointAt(pos)) {
    std::format_to(out, "wp: {}\n", wp->name);
    has_content = true;
    has_waypoint = true;
  }

  // Ground tile
  if (const auto *ground = tile->getGround()) {
    std::format_to(out, "id: {}\n", ground->getServerId());
    if (ground->getActionId() > 0) {
      std::format_to(out, "aid: {}\n", ground->getActionId());
    }
    if (ground->getUniqueId() > 0) {
      std::format_to(out, "uid: {}\n", ground->getUniqueId());
    }
    has_content = true;
  }

  // Items
  constexpr size_t kMaxHoverTextLength = 30;
  const auto &items = tile->getItems();
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    const auto *item = it->get();
    if (item->getCount() > 1) {
      std::format_to(out, "\nid: {} (x{})\n", item->getServerId(),
                     item->getCount());
    } else {
      std::format_to(out, "\nid: {}\n", item->getServerId());
    }

    if (item->getActionId() > 0) {
      std::format_to(out, "aid: {}\n", item->getActionId());
    }
    if (item->getUniqueId() > 0) {
      std::format_to(out, "uid: {}\n", item->getUniqueId());
    }
    if (item->getDoorId() > 0) {
      std::format_to(out, "door id: {}\n", item->getDoorId());
    }

    const std::string_view text = item->getText();
    if (!text.empty()) {
      if (text.size() > kMaxHoverTextLength) {
        std::format_to(out, "text: {}...\n",
                       truncateUtf8Prefix(text, kMaxHoverTextLength));
      } else {
        std::format_to(out, "text: {}\n", text);
      }
    }

    if (const Domain::Position *dest = item->getTeleportDestination()) {
      std::format_to(out, "dest: {}, {}, {}\n", dest->x, dest->y, dest->z);
    }

    has_content = true;
  }

  if (tile->hasSpawn()) {
    scratch_text_.append("[SPAWN]\n");
    has_content = true;
  }

  if (has_content) {
    if (has_waypoint) {
      drawParchmentTooltipColored(draw_list, mouse_pos_screen, scratch_text_,
                                  Config::Colors::TOOLTIP_WAYPOINT_BG,
                                  Config::Colors::TOOLTIP_WAYPOINT_TEXT);
    } else {
      drawParchmentTooltip(draw_list, mouse_pos_screen, scratch_text_);
    }

    // Draw hover tile outline
    const glm::vec2 tile_screen = Rendering::Utils::tileToScreen(
        pos, camera_pos, viewport_pos, viewport_size, zoom);
    const float size = Config::Rendering::TILE_SIZE * zoom;
    draw_list->AddRect(ImVec2(tile_screen.x, tile_screen.y),
                       ImVec2(tile_screen.x + size, tile_screen.y + size),
                       Config::Colors::PIXEL_SELECT_BORDER, 0, 0, 2.0f);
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

void TooltipOverlay::drawParchmentTooltip(ImDrawList *draw_list,
                                          const glm::vec2 &pos,
                                          std::string_view text) const {
  const ImVec2 padding(10.0f, 10.0f);
  const char *text_begin = text.empty() ? "" : text.data();
  const char *text_end = text_begin + text.size();
  const ImVec2 text_size = ImGui::CalcTextSize(text_begin, text_end);
  const ImVec2 size(text_size.x + padding.x * 2.0f,
                    text_size.y + padding.y * 2.0f);

  const ImVec2 top_left(pos.x + 15.0f, pos.y + 15.0f);
  const ImVec2 bottom_right(top_left.x + size.x, top_left.y + size.y);

  const ImU32 bg_color = Config::Colors::PARCHMENT_BG;
  const ImU32 border_color = Config::Colors::PARCHMENT_BORDER;
  const ImU32 text_color = Config::Colors::PARCHMENT_TEXT;

  draw_list->AddRectFilled(top_left, bottom_right, bg_color, 4.0f);
  draw_list->AddRect(top_left, bottom_right, border_color, 4.0f, 0, 2.0f);
  draw_list->AddRect(ImVec2(top_left.x + 3.0f, top_left.y + 3.0f),
                     ImVec2(bottom_right.x - 3.0f, bottom_right.y - 3.0f),
                     IM_COL32(139, 69, 19, 100), 2.0f, 0, 1.0f);

  draw_list->AddText(ImVec2(top_left.x + padding.x, top_left.y + padding.y),
                     text_color, text_begin, text_end);
}

void TooltipOverlay::drawParchmentTooltipColored(ImDrawList *draw_list,
                                                 const glm::vec2 &pos,
                                                 std::string_view text,
                                                 ImU32 bg_color,
                                                 ImU32 text_col) const {
  const ImVec2 padding(10.0f, 10.0f);
  const char *text_begin = text.empty() ? "" : text.data();
  const char *text_end = text_begin + text.size();
  const ImVec2 text_size = ImGui::CalcTextSize(text_begin, text_end);
  const ImVec2 size(text_size.x + padding.x * 2.0f,
                    text_size.y + padding.y * 2.0f);

  const ImVec2 top_left(pos.x + 15.0f, pos.y + 15.0f);
  const ImVec2 bottom_right(top_left.x + size.x, top_left.y + size.y);

  const ImU32 border_color = IM_COL32(0, 80, 0, 255);

  draw_list->AddRectFilled(top_left, bottom_right, bg_color, 4.0f);
  draw_list->AddRect(top_left, bottom_right, border_color, 4.0f, 0, 2.0f);

  draw_list->AddText(ImVec2(top_left.x + padding.x, top_left.y + padding.y),
                     text_col, text_begin, text_end);
}

} // namespace MapEditor::Presentation
