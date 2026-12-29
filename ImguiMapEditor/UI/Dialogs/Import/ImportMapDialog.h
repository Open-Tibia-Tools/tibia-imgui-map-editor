#pragma once

#include "Core/IFileDialogService.h"
#include "Domain/Position.h"
#include <filesystem>
#include <functional>
#include <string>

namespace MapEditor::UI {

/**
 * Dialog for importing another OTBM map into the current map.
 *
 * Allows setting an offset position and merge mode.
 */
class ImportMapDialog {
public:
  struct ImportOptions {
    std::filesystem::path source_path;
    Domain::Position offset{0, 0, 7};
    bool overwrite_existing = false; // If true, overwrite; if false, merge
  };

  enum class Result {
    None,      // Dialog still open
    Confirmed, // User confirmed import
    Cancelled  // User cancelled
  };

  using BrowseCallback = std::function<std::filesystem::path()>;

  void show();
  Result render();

  [[nodiscard]] const ImportOptions &getOptions() const { return options_; }
  [[nodiscard]] bool isOpen() const { return is_open_; }
  void setBrowseCallback(BrowseCallback cb) { on_browse_ = std::move(cb); }
  void setFileDialogService(Core::IFileDialogService *service) noexcept {
    file_dialog_service_ = service;
  }

private:
  void renderFileSection(float frame_h);
  void renderOffsetSection();
  void renderMergeModeSection();
  Result renderFooter(float frame_h);

  bool is_open_ = false;
  bool should_open_ = false;
  ImportOptions options_;
  std::string path_buffer_;
  std::string last_checked_path_;
  bool source_file_exists_ = false;
  BrowseCallback on_browse_;
  Core::IFileDialogService *file_dialog_service_ = nullptr;
  Core::ScopedFileDialogOwner file_dialog_owner_;
};

} // namespace MapEditor::UI
