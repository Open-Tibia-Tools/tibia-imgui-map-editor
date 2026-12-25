#pragma once
#include "ChunkedMap.h"
#include "History/HistoryManager.h"
#include <filesystem>
#include <functional>
#include <memory>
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
  explicit MapInstance(std::unique_ptr<ChunkedMap> map);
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

  const std::filesystem::path &getFilePath() const { return file_path_; }
  void setFilePath(const std::filesystem::path &path);
  std::string getDisplayName() const;

  bool isModified() const { return modified_; }
  void setModified(bool modified);

  using ModifiedCallback = std::function<void(bool)>;
  void setOnModifiedCallback(ModifiedCallback cb) {
    on_modified_callback_ = std::move(cb);
  }

  using TilesMutatedCallback = std::function<void(std::span<const Position>)>;
  void setOnTilesMutatedCallback(TilesMutatedCallback cb) {
    on_tiles_mutated_callback_ = std::move(cb);
  }

private:
  std::unique_ptr<ChunkedMap> map_;
  History::HistoryManager history_manager_;
  std::filesystem::path file_path_;
  bool modified_ = false;
  ModifiedCallback on_modified_callback_;
  TilesMutatedCallback on_tiles_mutated_callback_;
};

} // namespace MapEditor::Domain
