#pragma once
#include "ChunkedMap.h"
#include "History/HistoryConfig.h"
#include "History/HistoryManager.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>

namespace MapEditor::Domain {

class ItemDefinitionStore;

namespace Selection {
class ISelectionSnapshotProvider;
}

/**
 * Pure domain document of a map project.
 * Decoupled from rendering context (OpenGL), services, selection, and view state.
 */
class MapInstance {
public:
  explicit MapInstance(std::unique_ptr<ChunkedMap> map,
                       const History::HistoryConfig &history_config = {});
  ~MapInstance();

  MapInstance(const MapInstance &) = delete;
  MapInstance &operator=(const MapInstance &) = delete;
  MapInstance(MapInstance &&) = default;
  MapInstance &operator=(MapInstance &&) = default;

  ChunkedMap *getMap() { return map_.get(); }
  const ChunkedMap *getMap() const { return map_.get(); }

  bool canUndo() const { return history_manager_.canUndo(); }
  bool canRedo() const { return history_manager_.canRedo(); }
  std::string undo(const ItemDefinitionStore *item_store = nullptr,
                   Selection::ISelectionSnapshotProvider *selection = nullptr,
                   std::vector<Position> *out_affected = nullptr);
  std::string redo(const ItemDefinitionStore *item_store = nullptr,
                   Selection::ISelectionSnapshotProvider *selection = nullptr,
                   std::vector<Position> *out_affected = nullptr);
  History::HistoryManager &getHistoryManager() { return history_manager_; }
  const History::HistoryManager &getHistoryManager() const {
    return history_manager_;
  }

  const std::filesystem::path &getFilePath() const { return file_path_; }
  void setFilePath(const std::filesystem::path &path);
  std::string getDisplayName() const;

  // Last observed disk modification time (for external-change guard on Ctrl+S)
  [[nodiscard]] const std::optional<std::filesystem::file_time_type> &
  getDiskMtime() const noexcept {
    return disk_mtime_;
  }
  void setDiskMtime(
      std::optional<std::filesystem::file_time_type> mtime) noexcept {
    disk_mtime_ = mtime;
  }
  void refreshDiskMtimeFromPath() noexcept;

  bool isModified() const { return modified_; }
  void setModified(bool modified);
  void markDirtyWithoutHistory();

  using ModifiedCallback = std::function<void(bool)>;
  void setOnModifiedCallback(ModifiedCallback cb) {
    on_modified_callback_ = std::move(cb);
  }

  using TilesMutatedCallback = std::function<void(std::span<const Position>)>;
  void setOnTilesMutatedCallback(TilesMutatedCallback cb) {
    on_tiles_mutated_callback_ = std::move(cb);
  }

  using FormatProfileChangedCallback = std::function<void()>;
  void setOnFormatProfileChangedCallback(FormatProfileChangedCallback cb) {
    on_format_profile_changed_callback_ = std::move(cb);
  }
  void notifyFormatProfileChanged() {
    if (on_format_profile_changed_callback_) {
      on_format_profile_changed_callback_();
    }
  }

  using MapBoundsChangedCallback =
      std::function<void(uint16_t width, uint16_t height)>;
  void setOnMapBoundsChangedCallback(MapBoundsChangedCallback cb) {
    on_map_bounds_changed_callback_ = std::move(cb);
  }

private:
  std::string
  applyHistoryStep(bool is_undo, const ItemDefinitionStore *item_store,
                   Selection::ISelectionSnapshotProvider *selection,
                   std::vector<Position> *out_affected);

  std::unique_ptr<ChunkedMap> map_;
  History::HistoryManager history_manager_;
  std::filesystem::path file_path_;
  std::optional<std::filesystem::file_time_type> disk_mtime_;
  bool modified_ = false;
  ModifiedCallback on_modified_callback_;
  TilesMutatedCallback on_tiles_mutated_callback_;
  FormatProfileChangedCallback on_format_profile_changed_callback_;
  MapBoundsChangedCallback on_map_bounds_changed_callback_;
};

} // namespace MapEditor::Domain
