#pragma once

#include "Tileset.h"
#include "Utils/PathUtf8.h"
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace MapEditor::Domain::Tileset {

/**
 * Registry of all loaded tilesets.
 *
 * Tilesets are registered when loading from XML files.
 * The registry owns the Tileset objects.
 *
 * NOTE: This class is NOT a singleton. It should be owned by TilesetService
 * and injected where needed per project dependency injection rules.
 */
class TilesetRegistry {
public:
  TilesetRegistry() = default;
  ~TilesetRegistry() = default;

  // Non-copyable, movable
  TilesetRegistry(const TilesetRegistry &) = delete;
  TilesetRegistry &operator=(const TilesetRegistry &) = delete;
  TilesetRegistry(TilesetRegistry &&) = default;
  TilesetRegistry &operator=(TilesetRegistry &&) = default;

  void registerTileset(std::unique_ptr<Tileset> tileset) {
    if (tileset) {
      Tileset *ptr = tileset.get();
      tilesetOrder_.push_back(ptr->getName());
      tilesetsByName_.try_emplace(ptr->getName(), ptr);
      if (!ptr->getSourceKey().empty()) {
        tilesetsBySourceKey_.try_emplace(ptr->getSourceKey(), ptr);
      }
      tilesets_.push_back(std::move(tileset));
    }
  }

  void updateTilesetSourceFile(Tileset &tileset,
                               const std::filesystem::path &path) {
    const std::string oldKey = tileset.getSourceKey();
    tileset.setSourceFile(path);
    if (oldKey == tileset.getSourceKey()) {
      return;
    }
    if (!oldKey.empty()) {
      if (const auto it = tilesetsBySourceKey_.find(oldKey);
          it != tilesetsBySourceKey_.end() && it->second == &tileset) {
        tilesetsBySourceKey_.erase(it);
        for (const auto &existing : tilesets_) {
          if (existing && existing.get() != &tileset &&
              existing->getSourceKey() == oldKey) {
            tilesetsBySourceKey_.emplace(oldKey, existing.get());
            break;
          }
        }
      }
    }
    if (!tileset.getSourceKey().empty()) {
      tilesetsBySourceKey_.try_emplace(tileset.getSourceKey(), &tileset);
    }
  }

  void clear() {
    tilesets_.clear();
    tilesetOrder_.clear();
    tilesetsByName_.clear();
    tilesetsBySourceKey_.clear();
  }

  [[nodiscard]] std::vector<Tileset *> getAllTilesets() {
    std::vector<Tileset *> result;
    result.reserve(tilesets_.size());
    for (const auto &tileset : tilesets_) {
      if (tileset) {
        result.push_back(tileset.get());
      }
    }
    return result;
  }

  [[nodiscard]] std::vector<const Tileset *> getAllTilesets() const {
    std::vector<const Tileset *> result;
    result.reserve(tilesets_.size());
    for (const auto &tileset : tilesets_) {
      if (tileset) {
        result.push_back(tileset.get());
      }
    }
    return result;
  }

  [[nodiscard]] Tileset *getTileset(const std::string &name) {
    const auto it = tilesetsByName_.find(name);
    return it != tilesetsByName_.end() ? it->second : nullptr;
  }

  [[nodiscard]] const Tileset *getTileset(const std::string &name) const {
    const auto it = tilesetsByName_.find(name);
    return it != tilesetsByName_.end() ? it->second : nullptr;
  }

  [[nodiscard]] Tileset *
  getTilesetBySourceFile(const std::filesystem::path &path) {
    if (path.empty()) {
      return nullptr;
    }
    const std::string target_key = Utils::lexicalPathKey(path);
    if (target_key.empty()) {
      return nullptr;
    }
    const auto it = tilesetsBySourceKey_.find(target_key);
    return it != tilesetsBySourceKey_.end() ? it->second : nullptr;
  }

  [[nodiscard]] const Tileset *
  getTilesetBySourceFile(const std::filesystem::path &path) const {
    if (path.empty()) {
      return nullptr;
    }
    const std::string target_key = Utils::lexicalPathKey(path);
    if (target_key.empty()) {
      return nullptr;
    }
    const auto it = tilesetsBySourceKey_.find(target_key);
    return it != tilesetsBySourceKey_.end() ? it->second : nullptr;
  }

  /**
   * Get all tileset names in registration order.
   */
  const std::vector<std::string> &getTilesetNames() const {
    return tilesetOrder_;
  }

  size_t size() const { return tilesets_.size(); }
  bool empty() const { return tilesets_.empty(); }

private:
  std::vector<std::unique_ptr<Tileset>> tilesets_;
  std::vector<std::string> tilesetOrder_; // Maintain insertion order
  std::unordered_map<std::string, Tileset *> tilesetsByName_;
  std::unordered_map<std::string, Tileset *> tilesetsBySourceKey_;
};

} // namespace MapEditor::Domain::Tileset
