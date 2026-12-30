#pragma once

#include "Core/IFileDialogService.h"
#include "IO/OtCreatureXmlReader.h"
#include "UI/Utils/UIUtils.h"
#include <filesystem>
#include <string>

namespace MapEditor::UI {

/**
 * Dialog for importing either OT/RME monster/NPC XML definitions (into the
 * Creature palette "Imported" tileset) or map spawns XML placements.
 */
class ImportMonstersDialog {
public:
  enum class ImportMode {
    Definitions, // Monster/NPC definitions (XML) -> ClientData + Imported tileset
    Spawns       // Map spawns (XML) -> spawn areas & creature placements
  };

  enum class MergeMode {
    ReplaceAll,    // Clear existing spawns and import
    Merge,         // Add to existing spawns
    SkipDuplicates // Only add spawns that do not conflict
  };

  struct ImportOptions {
    std::filesystem::path source_path;
    MergeMode merge_mode = MergeMode::Merge;
    ImportMode import_mode = ImportMode::Definitions;
  };

  enum class Result {
    None,
    Confirmed,
    Cancelled
  };

  void show();
  void close();
  Result render();

  void setOptions(const ImportOptions &options);
  void setSourcePath(const std::filesystem::path &path);
  void setInlineError(std::string error);
  void clearInlineError() noexcept { inline_error_.clear(); }
  [[nodiscard]] const std::string &getInlineError() const noexcept {
    return inline_error_;
  }

  [[nodiscard]] const ImportOptions &getOptions() const { return options_; }
  [[nodiscard]] bool isOpen() const { return is_open_; }
  void setFileDialogService(Core::IFileDialogService *service) noexcept {
    file_dialog_service_ = service;
  }

private:
  void renderImportModeSection();
  void renderFileSection(float frame_h);
  void renderMergeModeSection();
  Result renderFooter(float frame_h);

  bool is_open_ = false;
  bool should_open_ = false;
  Utils::DialogEscapeGuard escape_guard_{};
  ImportOptions options_;
  std::string path_buffer_;
  std::string last_checked_path_;
  std::string last_classified_path_;
  std::string inline_error_;
  bool source_file_exists_ = false;
  IO::CreatureXmlFileKind detected_kind_ = IO::CreatureXmlFileKind::Unknown;
  Core::IFileDialogService *file_dialog_service_ = nullptr;
  Core::ScopedFileDialogOwner file_dialog_owner_;
};

} // namespace MapEditor::UI
