#include "MapInstance.h"

namespace MapEditor::Domain {

MapInstance::MapInstance(std::unique_ptr<ChunkedMap> map)
    : map_(std::move(map)) {}

MapInstance::~MapInstance() = default;

void MapInstance::setFilePath(const std::filesystem::path &path) {
  file_path_ = path;
}

std::string MapInstance::getDisplayName() const {
  if (file_path_.empty()) {
    return "Untitled";
  }

  std::string name = file_path_.stem().string();
  if (modified_) {
    name += "*";
  }
  return name;
}

void MapInstance::setModified(bool modified) {
  if (modified_ != modified) {
    modified_ = modified;
    if (on_modified_callback_) {
      on_modified_callback_(modified);
    }
  } else if (modified) {
    // Still fire callback if setting true explicitly (e.g. for forced UI update)
    if (on_modified_callback_) {
      on_modified_callback_(modified);
    }
  }
}

std::string MapInstance::undo(const ItemDefinitionStore *item_store,
                              Selection::ISelectionSnapshotProvider *selection) {
  std::string desc = history_manager_.undo(map_.get(), item_store, selection);
  if (!desc.empty()) {
    setModified(true);
  }
  return desc;
}

std::string MapInstance::redo(const ItemDefinitionStore *item_store,
                              Selection::ISelectionSnapshotProvider *selection) {
  std::string desc = history_manager_.redo(map_.get(), item_store, selection);
  if (!desc.empty()) {
    setModified(true);
  }
  return desc;
}

} // namespace MapEditor::Domain
