#include "StatusOverlay.h"
#include "Core/Config.h"
#include "Utils/StackFormat.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <spdlog/spdlog.h>
#include <string_view>
#include <utility>

namespace MapEditor::Presentation {

namespace {

template <size_t N, typename... Args>
void appendToStack(std::array<char, N> &buf, size_t &len,
                   std::format_string<Args...> fmt, Args &&...args) {
  if (len + 1u >= N) {
    return;
  }
  const auto res = std::format_to_n(
      buf.data() + len, static_cast<std::ptrdiff_t>(N - 1u - len), fmt,
      std::forward<Args>(args)...);
  len = static_cast<size_t>(res.out - buf.data());
  buf[len] = '\0';
}

constexpr const char *kStatusTooltipNoSel =
    ICON_FA_ARROW_POINTER " Cursor Position (X, Y, Z)\n"
    ICON_FA_LOCATION_CROSSHAIRS " Camera Center (X, Y)\n"
    ICON_FA_MAGNIFYING_GLASS " Zoom Level\n"
    ICON_FA_GAUGE " Frames Per Second";

constexpr const char *kStatusTooltipWithSel =
    ICON_FA_SQUARE_CHECK " Selected Tiles and Items Count\n"
    ICON_FA_ARROW_POINTER " Cursor Position (X, Y, Z)\n"
    ICON_FA_LOCATION_CROSSHAIRS " Camera Center (X, Y)\n"
    ICON_FA_MAGNIFYING_GLASS " Zoom Level\n"
    ICON_FA_GAUGE " Frames Per Second";

} // namespace

void StatusOverlay::render(ImDrawList *draw_list,
                           const Domain::ICoordinateTransformer &camera,
                           size_t selection_count, bool is_hovered,
                           float framerate, size_t unique_tile_count) {
  if (!draw_list) {
    has_last_bounds_ = false;
    return;
  }

  // Calculate cursor tile position
  const ImGuiIO &io = ImGui::GetIO();
  const glm::vec2 mouse_pos(io.MousePos.x, io.MousePos.y);

  // Check if mouse is within viewport bounds
  // Note: we accept the passed in 'is_hovered' state from the panel
  const bool mouse_in_viewport = is_hovered;

  Domain::Position cursor_tile;
  if (mouse_in_viewport) {
    cursor_tile = camera.screenToTile(mouse_pos);
  }

  // Format FPS with color warning
  const char *fps_icon = ICON_FA_GAUGE;
  if (framerate < Config::UI::FPS_WARNING_THRESHOLD) {
    fps_icon = ICON_FA_TRIANGLE_EXCLAMATION;
  } else if (framerate > Config::UI::FPS_HIGH_PERF_THRESHOLD) {
    fps_icon = ICON_FA_GAUGE_HIGH;
  }

  // Build status text into a fixed stack buffer (zero heap allocations/frame)
  std::array<char, 256> status_buf{};
  size_t status_len = 0;

  if (selection_count > 0) {
    const size_t tile_count =
        (unique_tile_count > 0) ? unique_tile_count : selection_count;
    appendToStack(status_buf, status_len, "{} Selected: {} {} ({} {})   ",
                  ICON_FA_SQUARE_CHECK, tile_count,
                  tile_count == 1 ? "tile" : "tiles", selection_count,
                  selection_count == 1 ? "item" : "items");
  }

  const glm::vec2 cam_pos = camera.getCameraPosition();
  if (mouse_in_viewport) {
    appendToStack(status_buf, status_len, "{} {}, {}, {}   ",
                  ICON_FA_ARROW_POINTER, cursor_tile.x, cursor_tile.y,
                  cursor_tile.z);
    appendToStack(status_buf, status_len, "{} Cam: {:.0f}, {:.0f}   ",
                  ICON_FA_LOCATION_CROSSHAIRS, cam_pos.x, cam_pos.y);
  } else {
    appendToStack(status_buf, status_len, "{} Cam: {:.0f}, {:.0f}, {}   ",
                  ICON_FA_LOCATION_CROSSHAIRS, cam_pos.x, cam_pos.y,
                  camera.getCurrentFloor());
  }

  appendToStack(status_buf, status_len, "{} {:.0f}%   {} {:.1f} FPS",
                ICON_FA_MAGNIFYING_GLASS, camera.getZoom() * 100.0f, fps_icon,
                framerate);

  const char *pos_begin = status_buf.data();
  const char *pos_end = pos_begin + status_len;
  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  const ImVec2 text_pos(vp_pos.x + 10, vp_pos.y + vp_size.y - 25);

  const ImVec2 text_size = ImGui::CalcTextSize(pos_begin, pos_end);
  const ImVec2 pill_min(text_pos.x - 5.0f, text_pos.y - 2.0f);
  const ImVec2 pill_max(text_pos.x + text_size.x + 5.0f,
                        text_pos.y + text_size.y + 2.0f);
  draw_list->AddRectFilled(pill_min, pill_max, Config::Colors::INFO_TEXT_BG);
  draw_list->AddText(text_pos, Config::Colors::INFO_TEXT, pos_begin, pos_end);

  has_last_bounds_ = true;
  last_min_ = pill_min;
  last_max_ = pill_max;

  // Explicit copy button next to the text
  const auto now = std::chrono::steady_clock::now();
  const bool show_copied = (now < copied_feedback_until_);
  float feedback_x = text_pos.x + text_size.x + 8.0f;

  ImGui::SetCursorScreenPos(ImVec2(feedback_x, text_pos.y));
  if (mouse_in_viewport) {
    if (ImGui::SmallButton(ICON_FA_COPY "##CopyPos")) {
      std::array<char, 48> clip_buf{};
      const std::string_view clip_text = MapEditor::Utils::formatToStack(
          clip_buf, "{}, {}, {}", cursor_tile.x, cursor_tile.y, cursor_tile.z);
      ImGui::SetClipboardText(clip_buf.data());
      copied_feedback_until_ = now + std::chrono::milliseconds(1500);
      spdlog::debug("Position copied to clipboard: {}", clip_text);
    }
    const ImVec2 btn_min = ImGui::GetItemRectMin();
    const ImVec2 btn_max = ImGui::GetItemRectMax();
    last_min_.x = std::min(last_min_.x, btn_min.x);
    last_min_.y = std::min(last_min_.y, btn_min.y);
    last_max_.x = std::max(last_max_.x, btn_max.x);
    last_max_.y = std::max(last_max_.y, btn_max.y);
    feedback_x = btn_max.x + 6.0f;
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Copy cursor position (X, Y, Z)");
    }
  }

  if (show_copied) {
    const ImVec2 badge_pos(feedback_x, text_pos.y);
    const ImVec2 badge_sz = ImGui::CalcTextSize("Copied!");
    const ImVec2 badge_min(badge_pos.x - 4.0f, badge_pos.y - 2.0f);
    const ImVec2 badge_max(badge_pos.x + badge_sz.x + 4.0f,
                           badge_pos.y + badge_sz.y + 2.0f);
    draw_list->AddRectFilled(badge_min, badge_max, Config::Colors::INFO_TEXT_BG);
    draw_list->AddText(badge_pos, Config::Colors::INFO_TEXT, "Copied!");
    last_min_.x = std::min(last_min_.x, badge_min.x);
    last_min_.y = std::min(last_min_.y, badge_min.y);
    last_max_.x = std::max(last_max_.x, badge_max.x);
    last_max_.y = std::max(last_max_.y, badge_max.y);
  }

  // Tooltip for status text
  ImGui::SetCursorScreenPos(ImVec2(text_pos.x - 5, text_pos.y - 2));
  ImGui::InvisibleButton("##StatusOverlay",
                         ImVec2(text_size.x + 10, text_size.y + 4));
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("%s", selection_count > 0 ? kStatusTooltipWithSel
                                                : kStatusTooltipNoSel);
  }
}

} // namespace MapEditor::Presentation
