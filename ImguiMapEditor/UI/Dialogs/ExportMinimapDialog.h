#pragma once

#include "Core/IFileDialogService.h"
#include "Services/Map/MinimapExportService.h"
#include <array>
#include <cstdint>
#include <string>

namespace MapEditor::Domain {
class ChunkedMap;
}

namespace MapEditor::UI {

/**
 * Pure ImGui modal dialog for exporting minimaps matching RME Redux layout:
 * - Reserved live validation line at top
 * - 2-column body: left (Output Folder, File Name, PNG/JPG/OTMM tabs) | right (Area floors)
 * - Pattern A CTA-first footer: [Export] [Cancel]
 */
class ExportMinimapDialog {
public:
  enum class Result { None, Export, Cancelled };

  void show(const std::string &default_dir, const std::string &default_base,
            int16_t current_floor);
  void close();
  Result render(const Domain::ChunkedMap *map);

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }
  [[nodiscard]] const Services::MinimapExportOptions &
  getOptions() const noexcept {
    return options_;
  }
  void setStatus(const std::string &msg, bool is_error);
  void setFileDialogService(Core::IFileDialogService *service) noexcept {
    file_dialog_service_ = service;
  }

private:
  void renderLeftColumn();
  void renderAreaColumn(float body_h);
  void updateValidation();

  bool is_open_ = false;
  bool should_open_ = false;
  bool should_close_ = false;

  int image_size_idx_ = 1; // 0=512, 1=1024, ..., 5=16384
  std::array<char, 512> output_dir_buf_{};
  std::array<char, 128> base_name_buf_{'m', 'i', 'n', 'i', 'm', 'a', 'p', '\0'};

  std::string last_checked_dir_;
  bool output_dir_exists_ = false;
  std::string validation_error_;

  Services::MinimapExportOptions options_;

  std::string status_msg_;
  bool status_is_error_ = false;
  Core::IFileDialogService *file_dialog_service_ = nullptr;
  Core::ScopedFileDialogOwner file_dialog_owner_;
};

} // namespace MapEditor::UI
