#include "MinimapWindow.h"
#include "Core/Config.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <format>
#include <string>

namespace MapEditor {
namespace UI {

namespace {

bool squareIconButton(const char *id, const char *icon, float size,
                      bool active = false, bool disabled = false,
                      const char *tooltip = nullptr) {
  ImGui::BeginDisabled(disabled);
  if (active) {
    ImGui::PushStyleColor(ImGuiCol_Button,
                          ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    ImGui::PushStyleColor(ImGuiCol_Text,
                          ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
  }
  ImGui::PushID(id);
  const bool pressed = ImGui::Button(icon, ImVec2(size, size));
  ImGui::PopID();
  if (active) {
    ImGui::PopStyleColor(2);
  }
  ImGui::EndDisabled();
  if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("%s", tooltip);
  }
  return pressed;
}

} // namespace

void MinimapWindow::renderToolbar() {
  const float btn = ImGui::GetFrameHeight();
  const float gap = 2.0f;
  const float group_gap = 6.0f;

  // Zoom group: [-] [step] [+]
  if (squareIconButton("zm_out", ICON_FA_MINUS, btn, false,
                       renderer_.getZoomStep() <= 0,
                       "Zoom Out (Scroll Down)")) {
    renderer_.zoomOut();
    sync_camera_zoom_ = false;
  }
  ImGui::SameLine(0.0f, gap);
  {
    const float label_w = ImGui::CalcTextSize("16").x + 6.0f;
    ImGui::AlignTextToFramePadding();
    const std::string zoom_lbl = renderer_.getZoomLabel();
    const float text_w = ImGui::CalcTextSize(zoom_lbl.c_str()).x;
    const float start_x = ImGui::GetCursorPosX();
    ImGui::SetCursorPosX(start_x + (label_w - text_w) * 0.5f);
    ImGui::TextUnformatted(zoom_lbl.c_str());
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Zoom %s/%d (%s)", zoom_lbl.c_str(),
                        Rendering::MinimapRenderer::NUM_ZOOM_STEPS,
                        renderer_.getZoomRatioString().c_str());
    }
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::SetCursorPosX(start_x + label_w + gap);
  }
  if (squareIconButton(
          "zm_in", ICON_FA_PLUS, btn, false,
          renderer_.getZoomStep() >=
              Rendering::MinimapRenderer::NUM_ZOOM_STEPS - 1,
          "Zoom In (Scroll Up)")) {
    renderer_.zoomIn();
    sync_camera_zoom_ = false;
  }

  ImGui::SameLine(0.0f, group_gap);

  // Floor group: [Up] [F:7] [Down]
  if (squareIconButton("fl_up", ICON_FA_ARROW_UP, btn, false,
                       renderer_.getFloor() <= Config::Map::MIN_FLOOR,
                       "Higher Floor (Ctrl+Scroll Down)")) {
    renderer_.setFloor(static_cast<int16_t>(renderer_.getFloor() - 1));
    tracking_main_camera_ = false;
  }
  ImGui::SameLine(0.0f, gap);
  {
    const float label_w = ImGui::CalcTextSize("F:15").x + 4.0f;
    ImGui::AlignTextToFramePadding();
    const std::string floor_lbl = std::format("F:{}", renderer_.getFloor());
    const float text_w = ImGui::CalcTextSize(floor_lbl.c_str()).x;
    const float start_x = ImGui::GetCursorPosX();
    ImGui::SetCursorPosX(start_x + (label_w - text_w) * 0.5f);
    ImGui::TextUnformatted(floor_lbl.c_str());
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Minimap floor (0 = highest, 15 = deepest)");
    }
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::SetCursorPosX(start_x + label_w + gap);
  }
  if (squareIconButton("fl_dn", ICON_FA_ARROW_DOWN, btn, false,
                       renderer_.getFloor() >= Config::Map::MAX_FLOOR,
                       "Deeper Floor (Ctrl+Scroll Up)")) {
    renderer_.setFloor(static_cast<int16_t>(renderer_.getFloor() + 1));
    tracking_main_camera_ = false;
  }

  ImGui::SameLine(0.0f, group_gap);

  // Toggles and actions
  if (squareIconButton("all_fl", ICON_FA_LAYER_GROUP, btn,
                       renderer_.isShowAllFloors(), false,
                       "Show All Visible Floors")) {
    renderer_.setShowAllFloors(!renderer_.isShowAllFloors());
  }
  ImGui::SameLine(0.0f, gap);
  if (squareIconButton("follow", ICON_FA_LOCATION_CROSSHAIRS, btn,
                       tracking_main_camera_, false,
                       tracking_main_camera_
                           ? "Following main camera (click to detach)"
                           : "Center on main camera and resume following")) {
    if (tracking_main_camera_) {
      tracking_main_camera_ = false;
    } else {
      centerOnCamera();
    }
  }
  ImGui::SameLine(0.0f, gap);
  if (squareIconButton(
          "sync_zm", ICON_FA_MAGNIFYING_GLASS_LOCATION, btn, sync_camera_zoom_,
          false,
          sync_camera_zoom_
              ? "Zoom synced with main camera (click to unlock manual zoom)"
              : "Sync minimap zoom with main camera viewport")) {
    sync_camera_zoom_ = !sync_camera_zoom_;
    if (sync_camera_zoom_ && main_vis_tiles_w_ > 0.0f &&
        main_vis_tiles_h_ > 0.0f) {
      renderer_.syncZoomToViewport(main_vis_tiles_w_, main_vis_tiles_h_,
                                   last_canvas_w_, last_canvas_h_);
    }
  }
  ImGui::SameLine(0.0f, gap);
  if (squareIconButton("snap", ICON_FA_CAMERA, btn, false, !current_map_,
                       "Save Clean PNG Snapshot...")) {
    savePngSnapshot();
  }
  ImGui::SameLine(0.0f, gap);
  squareIconButton(
      "help", ICON_FA_CIRCLE_QUESTION, btn, false, false,
      "Controls:\nLMB click: Jump main camera\nMMB drag: Pan minimap\n"
      "Wheel: Cursor-anchored zoom\nCtrl+Wheel: Step floor\nRMB: Menu");
}

} // namespace UI
} // namespace MapEditor
