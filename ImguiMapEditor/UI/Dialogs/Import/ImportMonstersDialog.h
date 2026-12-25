#pragma once

#include <filesystem>
#include <string>

namespace MapEditor::UI {

/**
 * Dialog for importing spawns.xml (monsters/NPCs) into the current map.
 */
class ImportMonstersDialog {
public:
  enum class MergeMode {
    ReplaceAll,    // Clear existing spawns and import
    Merge,         // Add to existing spawns
    SkipDuplicates // Only add spawns that do not conflict
  };

  struct ImportOptions {
    std::filesystem::path source_path;
    MergeMode merge_mode = MergeMode::Merge;
  };

  enum class Result {
    None,
    Confirmed,
    Cancelled
  };

  void show();
  Result render();

  [[nodiscard]] const ImportOptions &getOptions() const { return options_; }
  [[nodiscard]] bool isOpen() const { return is_open_; }

private:
  void updateSourcePathValidation();
  void renderFileSection(float frame_h);
  void renderMergeModeSection();
  Result renderFooter(float frame_h);

  bool is_open_ = false;
  bool should_open_ = false;
  ImportOptions options_;
  std::string path_buffer_;
  std::string last_checked_path_;
  bool source_file_exists_ = false;
};

} // namespace MapEditor::UI
