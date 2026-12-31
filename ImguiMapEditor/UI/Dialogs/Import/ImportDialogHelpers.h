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
#include "UI/Utils/UIUtils.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor::UI::ImportDialogHelpers {

struct CachedFilePathRef {
  std::string &buffer;
  std::string &last_checked;
  std::filesystem::path &resolved_path;
  bool &is_valid_file;
  bool allow_directory = false;
};

struct FilePickerSpec {
  const char *input_id = "##path";
  const char *browse_button_id = ICON_FA_FOLDER_OPEN "##BrowseFile";
  const char *browse_tooltip = "Browse for a file...";
  const char *browse_folder_button_id = nullptr;
  const char *browse_folder_tooltip = "Browse for a folder...";
  const char *filter_name = "All Files";
  const char *filter_spec = "*";
  float frame_height = 0.0f;
  Core::IFileDialogService *file_dialog_service = nullptr;
  Core::ScopedOwnerToken owner_token{};
  std::function<void(const std::filesystem::path &)> on_async_picked;
  std::function<void(const std::string &)> on_async_error;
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
  bool destructive_primary = false;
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
  path_state.resolved_path = MapEditor::Utils::toUtf8Path(
      MapEditor::Utils::stripSurroundingQuotes(path_state.buffer));
  if (path_state.resolved_path.empty()) {
    path_state.is_valid_file = false;
    return;
  }
  std::error_code ec;
  const bool is_file =
      std::filesystem::is_regular_file(path_state.resolved_path, ec) && !ec;
  ec.clear();
  const bool is_dir =
      path_state.allow_directory &&
      std::filesystem::is_directory(path_state.resolved_path, ec) && !ec;
  path_state.is_valid_file = is_file || is_dir;
}

/**
 * Render a file-path input row with a compact square icon-only Browse button
 * (using async IFileDialogService), optional folder-browse button, and cached
 * path validation.
 */
inline void renderFilePathPickerRow(CachedFilePathRef path_state,
                                    const FilePickerSpec &spec) {
  const ImGuiStyle &style = ImGui::GetStyle();
  const float frame_h =
      spec.frame_height > 0.0f ? spec.frame_height : ImGui::GetFrameHeight();
  const bool show_folder_btn = (spec.browse_folder_button_id != nullptr);
  const float buttons_w =
      show_folder_btn ? (frame_h * 2.0f + style.ItemSpacing.x * 2.0f)
                      : (frame_h + style.ItemSpacing.x);

  ImGui::SetNextItemWidth(
      std::max(120.0f, ImGui::GetContentRegionAvail().x - buttons_w));
  ImGui::InputText(spec.input_id, &path_state.buffer);
  ImGui::SameLine();
  const bool browse_enabled =
      (spec.file_dialog_service != nullptr && spec.on_async_picked != nullptr);
  ImGui::BeginDisabled(!browse_enabled);
  if (ImGui::Button(spec.browse_button_id, ImVec2(frame_h, frame_h)) &&
      browse_enabled) {
    Core::OpenFileDialogOptions opts;
    opts.filters = {{spec.filter_name ? spec.filter_name : "All Files",
                     spec.filter_spec ? spec.filter_spec : "*"}};
    spec.file_dialog_service->showOpenFileDialog(
        opts, spec.owner_token,
        [on_picked = spec.on_async_picked,
         on_error = spec.on_async_error](const Core::FileDialogResult &res) {
          if (res.isSelected()) {
            on_picked(res.firstPath());
          } else if (res.outcome == Core::FileDialogOutcome::Error &&
                     on_error) {
            on_error(res.error.empty()
                         ? std::string("Failed to open file dialog.")
                         : res.error);
          }
        });
  }
  ImGui::EndDisabled();
  Utils::SetActionTooltip(
      browse_enabled,
      spec.browse_tooltip ? std::string_view(spec.browse_tooltip)
                          : std::string_view("Browse for a file..."),
      "File dialog service is unavailable");
  if (show_folder_btn) {
    ImGui::SameLine();
    ImGui::BeginDisabled(!browse_enabled);
    if (ImGui::Button(spec.browse_folder_button_id, ImVec2(frame_h, frame_h)) &&
        browse_enabled) {
      Core::OpenFolderDialogOptions opts;
      spec.file_dialog_service->showOpenFolderDialog(
          opts, spec.owner_token,
          [on_picked = spec.on_async_picked,
           on_error = spec.on_async_error](const Core::FileDialogResult &res) {
            if (res.isSelected()) {
              on_picked(res.firstPath());
            } else if (res.outcome == Core::FileDialogOutcome::Error &&
                       on_error) {
              on_error(res.error.empty()
                           ? std::string("Failed to open folder dialog.")
                           : res.error);
            }
          });
    }
    ImGui::EndDisabled();
    Utils::SetActionTooltip(
        browse_enabled,
        spec.browse_folder_tooltip ? std::string_view(spec.browse_folder_tooltip)
                                   : std::string_view("Browse for a folder..."),
        "File dialog service is unavailable");
  }

  updateCachedFilePathValidation(path_state);
}

/**
 * Render a Pattern A right-aligned equal-width/height [Primary] [Cancel]
 * dialog footer with semantic primary/destructive accent, subtle Cancel,
 * and Enter/Esc keys guarded by DialogEscapeGuard.
 */
[[nodiscard]] inline FooterAction
renderImportDialogFooter(const FooterSpec &spec,
                         Utils::DialogEscapeGuard &escape_guard) {
  const bool popup_open =
      ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
  const bool window_focused =
      ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
  const bool enter_confirm =
      !spec.destructive_primary && spec.can_confirm &&
      !ImGui::IsWindowAppearing() && !popup_open &&
      !escape_guard.popup_or_active_prev_frame && window_focused &&
      !ImGui::IsAnyItemActive() &&
      (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
       ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false));

  const std::array<Utils::ModalButtonSpec, 2> buttons{{
      {
          .label = spec.primary_label ? spec.primary_label
                                      : ICON_FA_FILE_IMPORT " Import",
          .emphasis = spec.destructive_primary
                          ? Utils::ModalButtonEmphasis::DestructiveAccent
                          : Utils::ModalButtonEmphasis::PrimaryAccent,
          .disabled = !spec.can_confirm,
          .enabled_tooltip =
              spec.primary_tooltip ? std::string_view(spec.primary_tooltip)
                                   : std::string_view{},
          .disabled_tooltip =
              spec.disabled_tooltip ? std::string_view(spec.disabled_tooltip)
                                    : std::string_view{},
      },
      {
          .label = spec.cancel_label ? spec.cancel_label
                                     : ICON_FA_XMARK " Cancel",
          .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
          .enabled_tooltip =
              spec.cancel_tooltip ? std::string_view(spec.cancel_tooltip)
                                  : std::string_view{},
      },
  }};

  const int clicked = Utils::renderPatternAFooter(buttons, nullptr, 100.0f);
  const bool esc_cancel = escape_guard.consumeEscapeIfSafe();
  if (clicked == 0 || enter_confirm) {
    return FooterAction::Confirmed;
  }
  if (clicked == 1 || esc_cancel) {
    return FooterAction::Cancelled;
  }
  return FooterAction::None;
}

} // namespace MapEditor::UI::ImportDialogHelpers
