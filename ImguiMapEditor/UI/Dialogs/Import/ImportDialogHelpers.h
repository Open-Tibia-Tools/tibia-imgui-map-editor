#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <system_error>

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include "Core/IFileDialogService.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor::UI::ImportDialogHelpers {

struct CachedFilePathRef {
  std::string &buffer;
  std::string &last_checked;
  std::filesystem::path &resolved_path;
  bool &is_valid_file;
};

struct FilePickerSpec {
  const char *input_id = "##path";
  const char *browse_button_id = ICON_FA_FOLDER_OPEN "##BrowseFile";
  const char *browse_tooltip = "Browse for a file...";
  const char *filter_name = "All Files";
  const char *filter_spec = "*";
  float frame_height = 0.0f;
  const std::function<std::filesystem::path()> *custom_browse = nullptr;
  Core::IFileDialogService *file_dialog_service = nullptr;
  Core::FileDialogOwnerToken owner_token{};
  std::function<void(const std::filesystem::path &)> on_async_picked;
};

enum class FooterAction : uint8_t {
  None,
  Confirmed,
  Cancelled
};

struct FooterSpec {
  const char *primary_label = ICON_FA_FILE_IMPORT " Import";
  const char *cancel_label = ICON_FA_XMARK " Cancel";
  const char *primary_tooltip = "Confirm import (Enter)";
  const char *disabled_tooltip = "Select an existing file first";
  const char *cancel_tooltip = "Cancel import (Esc)";
  bool can_confirm = false;
  float frame_height = 0.0f;
};

/**
 * Re-validate `path_state.buffer` only when changed, storing the UTF-8 decoded
 * path and regular-file status via a single filesystem stat call.
 */
inline void updateCachedFilePathValidation(CachedFilePathRef path_state) {
  if (path_state.buffer == path_state.last_checked) {
    return;
  }
  path_state.last_checked = path_state.buffer;
  path_state.resolved_path = MapEditor::Utils::toUtf8Path(path_state.buffer);
  if (path_state.resolved_path.empty()) {
    path_state.is_valid_file = false;
    return;
  }
  std::error_code ec;
  path_state.is_valid_file =
      std::filesystem::is_regular_file(path_state.resolved_path, ec) && !ec;
}

/**
 * Render a file-path input row with a compact square icon-only Browse button
 * (honoring an optional custom browse callback or async IFileDialogService)
 * and cached path validation.
 */
inline void renderFilePathPickerRow(CachedFilePathRef path_state,
                                    const FilePickerSpec &spec) {
  const ImGuiStyle &style = ImGui::GetStyle();
  const float frame_h =
      spec.frame_height > 0.0f ? spec.frame_height : ImGui::GetFrameHeight();

  ImGui::SetNextItemWidth(std::max(
      120.0f,
      ImGui::GetContentRegionAvail().x - frame_h - style.ItemSpacing.x));
  ImGui::InputText(spec.input_id, &path_state.buffer);
  ImGui::SameLine();
  if (ImGui::Button(spec.browse_button_id, ImVec2(frame_h, frame_h))) {
    if (spec.custom_browse && *spec.custom_browse) {
      const std::filesystem::path picked = (*spec.custom_browse)();
      if (!picked.empty()) {
        path_state.buffer = MapEditor::Utils::fromUtf8Path(picked);
        path_state.last_checked.clear();
      }
    } else if (spec.file_dialog_service && spec.on_async_picked) {
      Core::OpenFileDialogOptions opts;
      opts.filters = {{spec.filter_name ? spec.filter_name : "All Files",
                       spec.filter_spec ? spec.filter_spec : "*"}};
      spec.file_dialog_service->showOpenFileDialog(
          opts, spec.owner_token,
          [on_picked = spec.on_async_picked](
              const Core::FileDialogResult &res) {
            if (res.isSelected()) {
              on_picked(res.firstPath());
            }
          });
    }
  }
  Utils::SetTooltipOnHover(spec.browse_tooltip,
                           ImGuiHoveredFlags_AllowWhenDisabled);

  updateCachedFilePathValidation(path_state);
}

/**
 * Render a Pattern A right-aligned equal-width/height [Primary] [Cancel]
 * modal footer with primary SC::INFO accent, subtle Cancel, and Enter/Esc keys.
 */
[[nodiscard]] inline FooterAction
renderImportDialogFooter(const FooterSpec &spec) {
  namespace SC = SemanticColors;
  const ImGuiStyle &style = ImGui::GetStyle();
  const float frame_h =
      spec.frame_height > 0.0f ? spec.frame_height : ImGui::GetFrameHeight();

  const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
  const float button_width = std::max({
      100.0f,
      ImGui::CalcTextSize(spec.primary_label).x + pad_x,
      ImGui::CalcTextSize(spec.cancel_label).x + pad_x,
  });
  const float total_width = button_width * 2.0f + style.ItemSpacing.x;
  ImGui::SetCursorPosX(
      ImGui::GetCursorPosX() +
      std::max(0.0f, ImGui::GetContentRegionAvail().x - total_width));

  const bool window_focused =
      ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
  const bool enter_confirm =
      spec.can_confirm && window_focused && !ImGui::IsAnyItemActive() &&
      (ImGui::IsKeyPressed(ImGuiKey_Enter) ||
       ImGui::IsKeyPressed(ImGuiKey_KeypadEnter));

  FooterAction action = FooterAction::None;

  ImGui::BeginDisabled(!spec.can_confirm);
  ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
  if (ImGui::Button(spec.primary_label, ImVec2(button_width, frame_h)) ||
      enter_confirm) {
    action = FooterAction::Confirmed;
    ImGui::CloseCurrentPopup();
  }
  ImGui::PopStyleColor(4);
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      spec.can_confirm ? spec.primary_tooltip : spec.disabled_tooltip,
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine();
  const bool cancel_clicked =
      ImGui::Button(spec.cancel_label, ImVec2(button_width, frame_h));
  const bool escape_cancel =
      window_focused && !ImGui::IsAnyItemActive() &&
      ImGui::IsKeyPressed(ImGuiKey_Escape);
  if (action == FooterAction::None && (cancel_clicked || escape_cancel)) {
    action = FooterAction::Cancelled;
    ImGui::CloseCurrentPopup();
  }
  Utils::SetTooltipOnHover(spec.cancel_tooltip,
                           ImGuiHoveredFlags_AllowWhenDisabled);

  return action;
}

} // namespace MapEditor::UI::ImportDialogHelpers
