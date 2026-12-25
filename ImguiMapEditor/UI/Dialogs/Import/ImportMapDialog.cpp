#include "ImportMapDialog.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <system_error>

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <nfd.hpp>

#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor::UI {

namespace SC = SemanticColors;

namespace {

constexpr const char *kPopupTitle = "Import Map###ImportMapDialog";

} // namespace

void ImportMapDialog::show() {
  should_open_ = true;
  options_ = ImportOptions{};
  path_buffer_.clear();
  last_checked_path_.clear();
  source_file_exists_ = false;
}

void ImportMapDialog::updateSourcePathValidation() {
  if (path_buffer_ == last_checked_path_) {
    return;
  }
  last_checked_path_ = path_buffer_;
  options_.source_path = MapEditor::Utils::toUtf8Path(path_buffer_);
  if (options_.source_path.empty()) {
    source_file_exists_ = false;
    return;
  }
  std::error_code ec;
  source_file_exists_ =
      std::filesystem::exists(options_.source_path, ec) &&
      std::filesystem::is_regular_file(options_.source_path, ec) && !ec;
}

void ImportMapDialog::renderFileSection(float frame_h) {
  const ImGuiStyle &style = ImGui::GetStyle();

  ImGui::TextUnformatted(ICON_FA_FILE " Map File");
  ImGui::SetNextItemWidth(std::max(
      120.0f,
      ImGui::GetContentRegionAvail().x - frame_h - style.ItemSpacing.x));
  ImGui::InputText("##path", &path_buffer_);
  ImGui::SameLine();
  if (ImGui::Button(ICON_FA_FOLDER_OPEN "##BrowseMapFile",
                    ImVec2(frame_h, frame_h))) {
    if (on_browse_) {
      if (const auto picked = on_browse_(); !picked.empty()) {
        path_buffer_ = MapEditor::Utils::fromUtf8Path(picked);
        last_checked_path_.clear();
      }
    } else {
      NFD::UniquePath out_path;
      constexpr std::array<nfdfilteritem_t, 1> filters = {
          {{"OTBM Files", "otbm"}}};
      if (NFD::OpenDialog(out_path, filters.data(),
                          static_cast<nfdfiltersize_t>(filters.size())) ==
          NFD_OKAY) {
        path_buffer_ = out_path.get();
        last_checked_path_.clear();
      }
    }
  }
  Utils::SetTooltipOnHover("Select .otbm map file",
                           ImGuiHoveredFlags_AllowWhenDisabled);

  updateSourcePathValidation();
}

void ImportMapDialog::renderOffsetSection() {
  ImGui::TextUnformatted(ICON_FA_ARROWS_UP_DOWN_LEFT_RIGHT " Import Offset");
  ImGui::TextDisabled("Position offset for imported tiles");

  int offset_x = options_.offset.x;
  int offset_y = options_.offset.y;
  int offset_z = options_.offset.z;

  ImGui::PushItemWidth(100.0f);
  if (ImGui::InputInt("X", &offset_x)) {
    options_.offset.x = offset_x;
  }
  ImGui::SameLine();
  if (ImGui::InputInt("Y", &offset_y)) {
    options_.offset.y = offset_y;
  }
  ImGui::SameLine();
  if (ImGui::InputInt("Z", &offset_z)) {
    options_.offset.z = static_cast<int16_t>(std::clamp(offset_z, 0, 15));
  }
  ImGui::PopItemWidth();
}

void ImportMapDialog::renderMergeModeSection() {
  ImGui::TextUnformatted(ICON_FA_LAYER_GROUP " Merge Mode");
  if (ImGui::RadioButton("Merge with existing tiles",
                         !options_.overwrite_existing)) {
    options_.overwrite_existing = false;
  }
  if (ImGui::RadioButton("Overwrite existing tiles",
                         options_.overwrite_existing)) {
    options_.overwrite_existing = true;
  }
}

ImportMapDialog::Result ImportMapDialog::renderFooter(float frame_h) {
  Result result = Result::None;
  const ImGuiStyle &style = ImGui::GetStyle();

  // Pattern A right-aligned equal-width cluster: [Import] [Cancel]
  const char *import_label = ICON_FA_FILE_IMPORT " Import";
  const char *cancel_label = ICON_FA_XMARK " Cancel";
  const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
  const float button_width = std::max({
      100.0f,
      ImGui::CalcTextSize(import_label).x + pad_x,
      ImGui::CalcTextSize(cancel_label).x + pad_x,
  });
  const float total_width = button_width * 2.0f + style.ItemSpacing.x;
  ImGui::SetCursorPosX(
      ImGui::GetCursorPosX() +
      std::max(0.0f, ImGui::GetContentRegionAvail().x - total_width));

  const bool can_import = !options_.source_path.empty() && source_file_exists_;
  const bool window_focused =
      ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
  const bool enter_confirm =
      can_import && window_focused && !ImGui::IsAnyItemActive() &&
      (ImGui::IsKeyPressed(ImGuiKey_Enter) ||
       ImGui::IsKeyPressed(ImGuiKey_KeypadEnter));

  ImGui::BeginDisabled(!can_import);
  ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
  if (ImGui::Button(import_label, ImVec2(button_width, frame_h)) ||
      enter_confirm) {
    options_.source_path = MapEditor::Utils::toUtf8Path(path_buffer_);
    result = Result::Confirmed;
    ImGui::CloseCurrentPopup();
    is_open_ = false;
  }
  ImGui::PopStyleColor(4);
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      can_import ? "Start map import (Enter)" : "Select a map file first",
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine();
  if (ImGui::Button(cancel_label, ImVec2(button_width, frame_h)) ||
      (window_focused && !ImGui::IsAnyItemActive() &&
       ImGui::IsKeyPressed(ImGuiKey_Escape))) {
    result = Result::Cancelled;
    ImGui::CloseCurrentPopup();
    is_open_ = false;
  }
  Utils::SetTooltipOnHover("Cancel import (Esc)",
                           ImGuiHoveredFlags_AllowWhenDisabled);

  return result;
}

ImportMapDialog::Result ImportMapDialog::render() {
  if (!should_open_ && !is_open_) {
    return Result::None;
  }

  Result result = Result::None;

  if (should_open_) {
    ImGui::OpenPopup(kPopupTitle);
    should_open_ = false;
    is_open_ = true;
  }

  const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(500.0f, 0.0f), ImGuiCond_Appearing);

  if (ImGui::BeginPopupModal(kPopupTitle, nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize)) {
    const float frame_h = ImGui::GetFrameHeight();

    renderFileSection(frame_h);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    renderOffsetSection();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    renderMergeModeSection();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    result = renderFooter(frame_h);

    ImGui::EndPopup();
  } else if (is_open_) {
    is_open_ = false;
    result = Result::Cancelled;
  }

  return result;
}

} // namespace MapEditor::UI
