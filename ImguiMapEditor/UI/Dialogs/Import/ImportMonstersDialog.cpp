#include "ImportMonstersDialog.h"

#include <imgui.h>

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/Import/ImportDialogHelpers.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor::UI {

namespace {

constexpr const char *kPopupTitle = "Import Monsters/NPC###ImportMonstersDialog";

} // namespace

void ImportMonstersDialog::show() {
  file_dialog_owner_.cancelPending();
  should_open_ = true;
  options_ = ImportOptions{};
  path_buffer_.clear();
  last_checked_path_.clear();
  last_classified_path_.clear();
  source_file_exists_ = false;
  detected_kind_ = IO::CreatureXmlFileKind::Unknown;
}

void ImportMonstersDialog::renderImportModeSection() {
  ImGui::TextUnformatted(ICON_FA_LIST_CHECK " Import Type");

  const bool isDefs = (options_.import_mode == ImportMode::Definitions);
  if (ImGui::RadioButton("Monster/NPC Definitions (XML)", isDefs)) {
    options_.import_mode = ImportMode::Definitions;
  }
  ImGui::SameLine();
  ImGui::TextDisabled("(?)");
  Utils::SetTooltipOnHover(
      "Import OT/Canary/RME monster.xml, npc.xml, monsters.xml, or creatures.xml "
      "definitions into the Creature palette ('Imported' tileset) and refresh open map outfits");

  if (ImGui::RadioButton("Map Spawns (XML)", !isDefs)) {
    options_.import_mode = ImportMode::Spawns;
  }
  ImGui::SameLine();
  ImGui::TextDisabled("(?)");
  Utils::SetTooltipOnHover(
      "Import map spawn areas and creature placements from -spawn.xml, "
      "-monster.xml, or -npc.xml into the active map");
}

void ImportMonstersDialog::renderFileSection(float frame_h) {
  const bool isDefs = (options_.import_mode == ImportMode::Definitions);
  ImGui::TextUnformatted(isDefs ? ICON_FA_FILE " Definition XML File"
                                : ICON_FA_FILE " Spawns XML File");
  {
    Typography::ScopedFont smallFont(Typography::Role::Small);
    ImGui::TextDisabled(
        isDefs
            ? "Select a monsters.xml index, standalone monster/npc XML, or creatures.xml"
            : "Select a spawns.xml, -monster.xml, or -npc.xml placement file");
  }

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
          .browse_tooltip = "Browse for a monster, NPC, or spawns XML file...",
          .filter_name = "XML Files",
          .filter_spec = "xml",
          .frame_height = frame_h,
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

  if (path_buffer_ != last_classified_path_) {
    last_classified_path_ = path_buffer_;
    if (source_file_exists_ && !options_.source_path.empty()) {
      detected_kind_ =
          IO::OtCreatureXmlReader::classifyXmlFile(options_.source_path);
      if (detected_kind_ == IO::CreatureXmlFileKind::SpawnPlacements) {
        options_.import_mode = ImportMode::Spawns;
      } else if (detected_kind_ ==
                 IO::CreatureXmlFileKind::CreatureDefinitions) {
        options_.import_mode = ImportMode::Definitions;
      }
    } else {
      detected_kind_ = IO::CreatureXmlFileKind::Unknown;
    }
  }

  if (source_file_exists_ &&
      detected_kind_ != IO::CreatureXmlFileKind::Unknown) {
    Typography::ScopedFont smallFont(Typography::Role::Small);
    const bool mismatch =
        (detected_kind_ == IO::CreatureXmlFileKind::SpawnPlacements &&
         options_.import_mode == ImportMode::Definitions) ||
        (detected_kind_ == IO::CreatureXmlFileKind::CreatureDefinitions &&
         options_.import_mode == ImportMode::Spawns);
    const char *hint =
        (detected_kind_ == IO::CreatureXmlFileKind::SpawnPlacements)
            ? (mismatch
                   ? "Hint: Selected XML looks like map spawns - consider switching to 'Map Spawns (XML)'."
                   : "Detected: Map spawn placement XML")
            : (mismatch
                   ? "Hint: Selected XML looks like monster/NPC definitions - consider switching to 'Monster/NPC Definitions (XML)'."
                   : "Detected: Monster/NPC definition XML");
    if (mismatch) {
      ImGui::TextColored(SemanticColors::WarningText(), "%s", hint);
    } else {
      ImGui::TextDisabled("%s", hint);
    }
  }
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
  const bool isDefs = (options_.import_mode == ImportMode::Definitions);
  const auto action = ImportDialogHelpers::renderImportDialogFooter({
      .primary_label = ICON_FA_FILE_IMPORT " Import",
      .cancel_label = ICON_FA_XMARK " Cancel",
      .primary_tooltip =
          isDefs ? "Import monster/NPC definitions into Creature palette (Enter)"
                 : "Import spawns into the active map (Enter)",
      .disabled_tooltip = "Select an existing XML file to import first",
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
  ImGui::SetNextWindowSize(ImVec2(500.0f, 0.0f), ImGuiCond_Appearing);

  if (ImGui::BeginPopupModal(kPopupTitle, nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize)) {
    const float frame_h = ImGui::GetFrameHeight();

    renderFileSection(frame_h);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    renderImportModeSection();

    if (options_.import_mode == ImportMode::Spawns) {
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();
      renderMergeModeSection();
    }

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
