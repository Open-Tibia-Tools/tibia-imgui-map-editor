#pragma once
#include "UI/DTOs/RecentMapEntry.h"
#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor {
namespace UI {

/**
 * Renders the Recent Maps list panel for the StartupDialog.
 * Extracted component for separation of concerns.
 */
class RecentMapsPanel {
public:
  using SelectionCallback =
      std::function<void(int index, const RecentMapEntry &entry)>;
  using DoubleClickCallback =
      std::function<void(int index, const RecentMapEntry &entry)>;
  using PathCallback = std::function<void(const std::filesystem::path &path)>;
  using VoidCallback = std::function<void()>;

  void setSelectedIndex(int index) { selected_index_ = index; }
  int getSelectedIndex() const { return selected_index_; }

  void setSelectionCallback(SelectionCallback callback) {
    on_selection_ = std::move(callback);
  }

  void setDoubleClickCallback(DoubleClickCallback callback) {
    on_double_click_ = std::move(callback);
  }

  void setRemoveCallback(PathCallback callback) {
    on_remove_ = std::move(callback);
  }

  void setClearMissingCallback(VoidCallback callback) {
    on_clear_missing_ = std::move(callback);
  }

  void setOpenFolderCallback(PathCallback callback) {
    on_open_folder_ = std::move(callback);
  }

  void setLoadEnabled(bool enabled) { load_enabled_ = enabled; }
  void setFilterText(std::string_view text);
  std::string_view getFilterText() const { return filter_buf_; }

  void render(const std::vector<RecentMapEntry> &entries);

  [[nodiscard]] static bool matchesFilter(const RecentMapEntry &entry,
                                          std::string_view query);
  [[nodiscard]] static std::vector<size_t>
  filterIndices(const std::vector<RecentMapEntry> &entries,
                std::string_view query);
  [[nodiscard]] static size_t
  countMissing(const std::vector<RecentMapEntry> &entries);
  [[nodiscard]] static std::string
  formatParentSubtitle(const RecentMapEntry &entry);

private:
  int selected_index_ = -1;
  bool load_enabled_ = false;
  char filter_buf_[128] = {};
  SelectionCallback on_selection_;
  DoubleClickCallback on_double_click_;
  PathCallback on_remove_;
  VoidCallback on_clear_missing_;
  PathCallback on_open_folder_;
};

} // namespace UI
} // namespace MapEditor
