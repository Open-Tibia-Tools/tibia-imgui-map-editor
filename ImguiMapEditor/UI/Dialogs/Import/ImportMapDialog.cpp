#include "ImportMapDialog.h"

#include <algorithm>
#include <cstdint>

#include <imgui.h>

#include "UI/Dialogs/Import/ImportDialogHelpers.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor::UI {

namespace {

constexpr const char *kPopupTitle = "Import Map###ImportMapDialog";

} // namespace

void ImportMapDialog::show() {
  file_dialog_owner_.cancelPending();
  should_open_ = true;
  options_ = ImportOptions{};
  path_buffer_.clear();
  last_checked_path_.clear();
  source_file_exists_ = false;
}

void ImportMapDialog::renderFileSection(float frame_h) {
  ImGui::TextUnformatted(ICON_FA_FILE " Map File");

  ImportDialogHelpers::renderFilePathPickerRow(
      {
          .buffer = path_buffer_,
          .last_checked = last_checked_path_,
          .resolved_path = options_.source_path,
          .is_valid_file = source_file_exists_,
      },
      {
          .input_id = "##path",
          .browse_button_id = ICON_FA_FOLDER_OPEN "##BrowseMapFile",
          .browse_tooltip = "Select .otbm map file",
          .filter_name = "OTBM Files",
          .filter_spec = "otbm",
          .frame_height = frame_h,
          .custom_browse = &on_browse_,
          .file_dialog_service = file_dialog_service_,
          .owner_token = file_dialog_owner_.token(),
          .on_async_picked =
              [this](const std::filesystem::path &picked) {
                if (!is_open_) {
                  return;
                }
                path_buffer_ = MapEditor::Utils::fromUtf8Path(picked);
                last_checked_path_.clear();
              },
      });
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
  const auto action = ImportDialogHelpers::renderImportDialogFooter({
      .primary_label = ICON_FA_FILE_IMPORT " Import",
      .cancel_label = ICON_FA_XMARK " Cancel",
      .primary_tooltip = "Start map import (Enter)",
      .disabled_tooltip = "Select a map file first",
      .cancel_tooltip = "Cancel import (Esc)",
      .can_confirm = !options_.source_path.empty() && source_file_exists_,
      .frame_height = frame_h,
  });

  if (action == ImportDialogHelpers::FooterAction::Confirmed) {
    file_dialog_owner_.cancelPending();
    is_open_ = false;
    return Result::Confirmed;
  }
  if (action == ImportDialogHelpers::FooterAction::Cancelled) {
    file_dialog_owner_.cancelPending();
    is_open_ = false;
    return Result::Cancelled;
  }
  return Result::None;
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
    file_dialog_owner_.cancelPending();
    is_open_ = false;
    result = Result::Cancelled;
  }

  return result;
}

} // namespace MapEditor::UI
