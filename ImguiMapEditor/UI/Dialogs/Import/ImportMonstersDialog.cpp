#include "ImportMonstersDialog.h"

#include <imgui.h>

#include "UI/Dialogs/Import/ImportDialogHelpers.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor::UI {

namespace {

constexpr const char *kPopupTitle = "Import Monsters/NPC###ImportMonstersDialog";

} // namespace

void ImportMonstersDialog::show() {
  should_open_ = true;
  options_ = ImportOptions{};
  path_buffer_.clear();
  last_checked_path_.clear();
  source_file_exists_ = false;
}

void ImportMonstersDialog::renderFileSection(float frame_h) {
  ImGui::TextUnformatted(ICON_FA_FILE " Spawns File");
  ImGui::TextDisabled(
      "Select a spawns.xml, monster.xml, or npc.xml file to import");

  ImportDialogHelpers::renderFilePathPickerRow(
      {
          .buffer = path_buffer_,
          .last_checked = last_checked_path_,
          .resolved_path = options_.source_path,
          .is_valid_file = source_file_exists_,
      },
      {
          .input_id = "##path",
          .browse_button_id = ICON_FA_FOLDER_OPEN "##BrowseSpawnsXml",
          .browse_tooltip = "Browse for a spawns XML file...",
          .filter_name = "XML Files",
          .filter_spec = "xml",
          .frame_height = frame_h,
      });
}

void ImportMonstersDialog::renderMergeModeSection() {
  ImGui::TextUnformatted(ICON_FA_CODE_MERGE " Merge Mode");

  const int mode = static_cast<int>(options_.merge_mode);
  if (ImGui::RadioButton("Replace all spawns", mode == 0)) {
    options_.merge_mode = MergeMode::ReplaceAll;
  }
  ImGui::SameLine();
  ImGui::TextDisabled("(?)");
  Utils::SetTooltipOnHover(
      "Clear all existing spawns and creatures and replace with imported ones");

  if (ImGui::RadioButton("Merge with existing", mode == 1)) {
    options_.merge_mode = MergeMode::Merge;
  }
  ImGui::SameLine();
  ImGui::TextDisabled("(?)");
  Utils::SetTooltipOnHover("Add imported spawns and creatures to existing ones");

  if (ImGui::RadioButton("Skip duplicates", mode == 2)) {
    options_.merge_mode = MergeMode::SkipDuplicates;
  }
  ImGui::SameLine();
  ImGui::TextDisabled("(?)");
  Utils::SetTooltipOnHover(
      "Only import spawns and creatures at positions without existing conflicts");
}

ImportMonstersDialog::Result ImportMonstersDialog::renderFooter(float frame_h) {
  const auto action = ImportDialogHelpers::renderImportDialogFooter({
      .primary_label = ICON_FA_FILE_IMPORT " Import",
      .cancel_label = ICON_FA_XMARK " Cancel",
      .primary_tooltip = "Import spawns into the active map (Enter)",
      .disabled_tooltip = "Select an existing XML file to import first",
      .cancel_tooltip = "Cancel import (Esc)",
      .can_confirm = !options_.source_path.empty() && source_file_exists_,
      .frame_height = frame_h,
  });

  if (action == ImportDialogHelpers::FooterAction::Confirmed) {
    options_.source_path = MapEditor::Utils::toUtf8Path(path_buffer_);
    is_open_ = false;
    return Result::Confirmed;
  }
  if (action == ImportDialogHelpers::FooterAction::Cancelled) {
    is_open_ = false;
    return Result::Cancelled;
  }
  return Result::None;
}

ImportMonstersDialog::Result ImportMonstersDialog::render() {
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
  ImGui::SetNextWindowSize(ImVec2(460.0f, 0.0f), ImGuiCond_Appearing);

  if (ImGui::BeginPopupModal(kPopupTitle, nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize)) {
    const float frame_h = ImGui::GetFrameHeight();

    renderFileSection(frame_h);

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
