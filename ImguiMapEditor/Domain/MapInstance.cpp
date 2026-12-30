#include "MapInstance.h"

#include "Utils/PathUtf8.h"
#include <system_error>

namespace MapEditor::Domain {

MapInstance::MapInstance(std::unique_ptr<ChunkedMap> map,
                         const History::HistoryConfig &history_config)
    : map_(std::move(map)), history_manager_(history_config) {}

MapInstance::~MapInstance() = default;

void MapInstance::setFilePath(const std::filesystem::path &path) {
  file_path_ = path;
}

void MapInstance::refreshDiskMtimeFromPath() noexcept {
  if (file_path_.empty()) {
    disk_mtime_.reset();
    return;
  }
  std::error_code ec;
  const auto mtime = std::filesystem::last_write_time(file_path_, ec);
  if (!ec) {
    disk_mtime_ = mtime;
  } else {
    disk_mtime_.reset();
  }
}

std::string MapInstance::getDisplayName() const {
  if (file_path_.empty()) {
    return modified_ ? "Untitled*" : "Untitled";
  }

  std::string name = Utils::fromUtf8Path(file_path_.stem());
  if (modified_) {
    name += "*";
  }
  return name;
}

void MapInstance::setModified(bool modified) {
  if (!modified) {
    history_manager_.markSavePoint();
  } else if (history_manager_.isAtSavePoint()) {
    history_manager_.invalidateSavePoint();
  }
  if (modified_ != modified) {
    modified_ = modified;
    if (on_modified_callback_) {
      on_modified_callback_(modified);
    }
  }
}

void MapInstance::markDirtyWithoutHistory() {
  history_manager_.invalidateSavePoint();
  setModified(true);
}

std::string MapInstance::applyHistoryStep(
    bool is_undo, const ItemDefinitionStore *item_store,
    Selection::ISelectionSnapshotProvider *selection,
    std::vector<Position> *out_affected) {
  const uint64_t rev_before = history_manager_.currentRevisionId();
  const uint16_t width_before = map_ ? map_->getWidth() : 0u;
  const uint16_t height_before = map_ ? map_->getHeight() : 0u;
  const std::optional<MapFormatProfile> profile_before =
      map_ ? std::optional<MapFormatProfile>(map_->getFormatProfile())
           : std::nullopt;

  std::vector<Position> affected;
  std::string desc =
      is_undo
          ? history_manager_.undo(map_.get(), item_store, selection, &affected)
          : history_manager_.redo(map_.get(), item_store, selection, &affected);
  if (history_manager_.currentRevisionId() != rev_before) {
    if (out_affected) {
      *out_affected = affected;
    }
    const bool next_modified = !history_manager_.isAtSavePoint();
    if (modified_ != next_modified) {
      modified_ = next_modified;
      if (on_modified_callback_) {
        on_modified_callback_(modified_);
      }
    }
    if (on_tiles_mutated_callback_ && !affected.empty()) {
      on_tiles_mutated_callback_(affected);
    }
    if (map_ && (map_->getWidth() != width_before ||
                 map_->getHeight() != height_before)) {
      if (on_map_bounds_changed_callback_) {
        on_map_bounds_changed_callback_(map_->getWidth(), map_->getHeight());
      }
    }
    if (map_ && profile_before.has_value() &&
        map_->getFormatProfile() != *profile_before) {
      notifyFormatProfileChanged();
    }
  }
  return desc;
}

std::string MapInstance::undo(const ItemDefinitionStore *item_store,
                              Selection::ISelectionSnapshotProvider *selection,
                              std::vector<Position> *out_affected) {
  return applyHistoryStep(true, item_store, selection, out_affected);
}

std::string MapInstance::redo(const ItemDefinitionStore *item_store,
                              Selection::ISelectionSnapshotProvider *selection,
                              std::vector<Position> *out_affected) {
  return applyHistoryStep(false, item_store, selection, out_affected);
}

} // namespace MapEditor::Domain
