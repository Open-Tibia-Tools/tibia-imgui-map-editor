#pragma once

#include "Core/IFileDialogService.h"
#include "Domain/Position.h"
#include "Services/MapMergeService.h"
#include "UI/Utils/UIUtils.h"
#include <filesystem>
#include <string>

namespace MapEditor::UI {

/**
 * Dialog for importing another OTBM map into the current map with RME parity:
 * offset delta (default 0,0,0, Z clamped [-15, 15]), merge/overwrite mode,
 * House/Town/Spawn import behaviors, optional pre-import backup snapshot,
 * and inline error/warning banners.
 */
class ImportMapDialog {
public:
  struct ImportOptions {
    std::filesystem::path source_path;
    Domain::Position offset{0, 0, 0};
    bool overwrite_existing = false; // If true, overwrite; if false, merge
    Services::ImportBehavior house_mode = Services::ImportBehavior::SmartMerge;
    Services::ImportBehavior town_mode = Services::ImportBehavior::SmartMerge;
    Services::SpawnImportBehavior spawn_mode =
        Services::SpawnImportBehavior::Merge;
    bool create_backup_snapshot = false;
  };

  enum class Result {
    None,      // Dialog still open
    Confirmed, // User confirmed import (dialog stays open until close() is called)
    Cancelled  // User cancelled
  };

  void show();
  void close();
  Result render();

  void setInlineError(std::string error);
  void clearInlineError() noexcept { inline_error_.clear(); }
  [[nodiscard]] const std::string &getInlineError() const noexcept {
    return inline_error_;
  }

  void setOptions(const ImportOptions &options);
  void setSourcePath(const std::filesystem::path &path);

  [[nodiscard]] const ImportOptions &getOptions() const { return options_; }
  [[nodiscard]] bool isOpen() const { return is_open_; }
  void setFileDialogService(Core::IFileDialogService *service) noexcept {
    file_dialog_service_ = service;
  }

private:
  void renderFileSection(float frame_h);
  void renderOffsetSection();
  void renderMergeModeSection();
  void renderEntityBehaviourSection();
  Result renderFooter(float frame_h);

  bool is_open_ = false;
  bool should_open_ = false;
  Utils::DialogEscapeGuard escape_guard_{};
  ImportOptions options_;
  std::string path_buffer_;
  std::string last_checked_path_;
  std::string inline_error_;
  bool source_file_exists_ = false;
  Core::IFileDialogService *file_dialog_service_ = nullptr;
  Core::ScopedFileDialogOwner file_dialog_owner_;
};

} // namespace MapEditor::UI
