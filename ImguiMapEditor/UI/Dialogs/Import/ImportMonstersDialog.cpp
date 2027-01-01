#include "ImportMonstersDialog.h"

#include <imgui.h>

#include "Core/Feedback/IFeedbackSink.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/Import/ImportDialogHelpers.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <array>
#include <string_view>
#include <utility>

namespace MapEditor::UI {

namespace {

constexpr const char *kImportMonstersPopupTitle = "Import Monsters/NPC###ImportMonstersDialog";

} // namespace

void ImportMonstersDialog::show() {
  file_dialog_owner_.cancelPending();
  should_open_ = true;
  is_open_ = true;
  escape_guard_.reset();
  options_ = ImportOptions{};
  path_buffer_.clear();
  last_checked_path_.clear();
  last_classified_path_.clear();
  inline_error_.clear();
  source_file_exists_ = false;
  detected_kind_ = IO::CreatureXmlFileKind::Unknown;
}

void ImportMonstersDialog::close() {
  file_dialog_owner_.cancelPending();
  should_open_ = false;
  is_open_ = false;
  escape_guard_.reset();
}

void ImportMonstersDialog::setInlineError(std::string error) {
  inline_error_ = std::move(error);
}

void ImportMonstersDialog::setOptions(const ImportOptions &options) {
  options_ = options;
  setSourcePath(options_.source_path);
}

void ImportMonstersDialog::setSourcePath(const std::filesystem::path &path) {
  path_buffer_ = MapEditor::Utils::fromUtf8Path(path);
  last_checked_path_.clear();
  inline_error_.clear();
  if (path_buffer_.empty()) {
    options_.source_path.clear();
    last_classified_path_.clear();
    source_file_exists_ = false;
    detected_kind_ = IO::CreatureXmlFileKind::Unknown;
    return;
  }
  ImportDialogHelpers::updateCachedFilePathValidation({
      .buffer = path_buffer_,
      .last_checked = last_checked_path_,
      .resolved_path = options_.source_path,
      .is_valid_file = source_file_exists_,
      .allow_directory = (options_.import_mode == ImportMode::Definitions),
  });
  last_classified_path_ = path_buffer_;
  if (!options_.source_path.empty()) {
    detected_kind_ =
        IO::OtCreatureXmlReader::classifyXmlFile(options_.source_path);
    if (detected_kind_ == IO::CreatureXmlFileKind::SpawnPlacements) {
      options_.import_mode = ImportMode::Spawns;
    } else if (detected_kind_ ==
               IO::CreatureXmlFileKind::CreatureDefinitions) {
      options_.import_mode = ImportMode::Definitions;
    }
    last_checked_path_.clear();
    ImportDialogHelpers::updateCachedFilePathValidation({
        .buffer = path_buffer_,
        .last_checked = last_checked_path_,
        .resolved_path = options_.source_path,
        .is_valid_file = source_file_exists_,
        .allow_directory = (options_.import_mode == ImportMode::Definitions),
    });
  } else {
    detected_kind_ = IO::CreatureXmlFileKind::Unknown;
  }
}

void ImportMonstersDialog::renderImportModeSection() {
  ImGui::TextUnformatted(ICON_FA_LIST_CHECK " Import Type");

  const bool isDefs = (options_.import_mode == ImportMode::Definitions);
  if (ImGui::RadioButton("Monster/NPC Definitions (XML)", isDefs)) {
    options_.import_mode = ImportMode::Definitions;
    last_checked_path_.clear();
  }
  ImGui::SameLine();
  ImGui::TextDisabled("(?)");
  Utils::SetTooltipOnHover(
      "Import OT/Canary/RME monster.xml, npc.xml, monsters.xml, creatures.xml, "
      "or a monster/npc folder into the Creature palette ('Imported' tileset)");

  if (ImGui::RadioButton("Map Spawns (XML)", !isDefs)) {
    options_.import_mode = ImportMode::Spawns;
    last_checked_path_.clear();
  }
  ImGui::SameLine();
  ImGui::TextDisabled("(?)");
  Utils::SetTooltipOnHover(
      "Import map spawn areas and creature placements from -spawn.xml, "
      "-monster.xml, or -npc.xml into the active map");
}

void ImportMonstersDialog::renderFileSection(float frame_h) {
  const bool isDefs = (options_.import_mode == ImportMode::Definitions);
  ImGui::TextUnformatted(isDefs ? ICON_FA_FILE " Definition XML / Folder"
                                : ICON_FA_FILE " Spawns XML File");
  {
    Typography::ScopedFont smallFont(Typography::Role::Small);
    ImGui::TextDisabled(
        isDefs
            ? "Select a monsters.xml index, standalone monster/npc XML, creatures.xml, or folder"
            : "Select a spawns.xml, -monster.xml, or -npc.xml placement file");
  }

  const std::string prev_buffer = path_buffer_;
  ImportDialogHelpers::renderFilePathPickerRow(
      {
          .buffer = path_buffer_,
          .last_checked = last_checked_path_,
          .resolved_path = options_.source_path,
          .is_valid_file = source_file_exists_,
          .allow_directory = isDefs,
      },
      {
          .input_id = "##path",
          .browse_button_id = ICON_FA_FOLDER_OPEN "##BrowseSpawnsXml",
          .browse_tooltip = "Browse for a monster, NPC, or spawns XML file...",
          .browse_folder_button_id =
              isDefs ? ICON_FA_FOLDER_TREE "##BrowseDefsFolder" : nullptr,
          .browse_folder_tooltip =
              "Browse for a monster/ or npc/ definitions folder...",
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
                inline_error_.clear();
              },
          .on_async_error =
              [this](const std::string &err) {
                if (!is_open_) {
                  return;
                }
                setInlineError(err);
              },
      });
  if (path_buffer_ != prev_buffer) {
    inline_error_.clear();
  }

  if (path_buffer_ != last_classified_path_) {
    last_classified_path_ = path_buffer_;
    std::error_code dir_ec;
    const std::filesystem::path candidate_path =
        !options_.source_path.empty()
            ? options_.source_path
            : MapEditor::Utils::toUtf8Path(path_buffer_);
    const bool typed_is_dir =
        !candidate_path.empty() &&
        std::filesystem::is_directory(candidate_path, dir_ec) && !dir_ec;
    if (typed_is_dir) {
      options_.source_path = candidate_path;
      options_.import_mode = ImportMode::Definitions;
      detected_kind_ = IO::CreatureXmlFileKind::CreatureDefinitions;
      source_file_exists_ = true;
      last_checked_path_.clear();
    } else if (source_file_exists_ && !options_.source_path.empty()) {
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

  std::error_code hint_dir_ec;
  const bool is_dir =
      !options_.source_path.empty() &&
      std::filesystem::is_directory(options_.source_path, hint_dir_ec) &&
      !hint_dir_ec;
  if (is_dir || (source_file_exists_ &&
                 detected_kind_ != IO::CreatureXmlFileKind::Unknown)) {
    Typography::ScopedFont smallFont(Typography::Role::Small);
    const bool mismatch =
        is_dir
            ? (options_.import_mode == ImportMode::Spawns)
            : ((detected_kind_ == IO::CreatureXmlFileKind::SpawnPlacements &&
                options_.import_mode == ImportMode::Definitions) ||
               (detected_kind_ ==
                    IO::CreatureXmlFileKind::CreatureDefinitions &&
                options_.import_mode == ImportMode::Spawns));
    const char *hint =
        is_dir
            ? (mismatch
                   ? "Hint: Selected path is a folder - switch to 'Monster/NPC Definitions (XML)'."
                   : "Detected: Monster/NPC definitions folder")
            : ((detected_kind_ == IO::CreatureXmlFileKind::SpawnPlacements)
                   ? (mismatch
                          ? "Hint: Selected XML looks like map spawns - consider switching to 'Map Spawns (XML)'."
                          : "Detected: Map spawn placement XML")
                   : (mismatch
                          ? "Hint: Selected XML looks like monster/NPC definitions - consider switching to 'Monster/NPC Definitions (XML)'."
                          : "Detected: Monster/NPC definition XML"));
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

  if (options_.merge_mode == MergeMode::ReplaceAll) {
    ImGui::Spacing();
    (void)Utils::renderInlineNotice(
        Core::UserFeedback::Severity::Warning,
        "All existing spawns and creatures on the active map will be "
        "removed and replaced with the imported XML placements.",
        "Replace All Spawns");
  }
}

ImportMonstersDialog::Result ImportMonstersDialog::renderFooter() {
  const bool isDefs = (options_.import_mode == ImportMode::Definitions);
  const bool isDestructiveReplace =
      !isDefs && (options_.merge_mode == MergeMode::ReplaceAll);
  const auto action = ImportDialogHelpers::renderImportDialogFooter(
      {
          .primary_label = isDestructiveReplace
                               ? ICON_FA_TRIANGLE_EXCLAMATION " Replace & Import"
                               : ICON_FA_FILE_IMPORT " Import",
          .cancel_label = ICON_FA_XMARK " Cancel",
          .primary_tooltip =
              isDefs
                  ? "Import monster/NPC definitions into Creature palette (Enter)"
                  : (isDestructiveReplace
                         ? "Remove all existing spawns and import from XML"
                         : "Import spawns into the active map (Enter)"),
          .disabled_tooltip =
              isDefs ? "Select an existing XML file or folder to import first"
                     : "Select an existing spawns XML file to import first",
          .cancel_tooltip = "Cancel import (Esc)",
          .can_confirm = !options_.source_path.empty() && source_file_exists_,
          .destructive_primary = isDestructiveReplace,
      },
      escape_guard_);

  if (action == ImportDialogHelpers::FooterAction::Confirmed) {
    file_dialog_owner_.cancelPending();
    is_open_ = false;
    escape_guard_.reset();
    return Result::Confirmed;
  }
  if (action == ImportDialogHelpers::FooterAction::Cancelled) {
    file_dialog_owner_.cancelPending();
    is_open_ = false;
    escape_guard_.reset();
    return Result::Cancelled;
  }
  return Result::None;
}

ImportMonstersDialog::Result ImportMonstersDialog::render() {
  if (!should_open_ && !is_open_) {
    return Result::None;
  }

  Result result = Result::None;
  const bool focus_on_open = should_open_;
  should_open_ = false;
  is_open_ = true;

  Utils::prepareCenteredDialogWindow(ImVec2(500.0f, 0.0f), focus_on_open,
                                     ImGuiCond_Appearing, ImGuiCond_Appearing);

  constexpr ImGuiWindowFlags kFlags = Utils::kWorkDialogWindowFlags |
                                      ImGuiWindowFlags_AlwaysAutoResize |
                                      ImGuiWindowFlags_NoResize;
  bool keep_open = true;
  if (ImGui::Begin(kImportMonstersPopupTitle, &keep_open, kFlags)) {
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

    if (!inline_error_.empty()) {
      ImGui::Spacing();
      (void)Utils::renderInlineNotice(Core::UserFeedback::Severity::Error,
                                      inline_error_, "File Picker Error");
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    result = renderFooter();
  }
  ImGui::End();

  if (result == Result::None && is_open_ && !keep_open &&
      !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
    file_dialog_owner_.cancelPending();
    is_open_ = false;
    escape_guard_.reset();
    result = Result::Cancelled;
  }

  return result;
}

} // namespace MapEditor::UI
