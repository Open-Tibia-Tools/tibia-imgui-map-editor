#pragma once

#include "Domain/Tileset/Tileset.h"
#include "Utils/AsciiStringUtils.h"
#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace MapEditor::Domain::Palette {

/**
 * A Palette is a named collection of tilesets that appear in a single window.
 *
 * The palette name is shown as the window title (e.g., "Boss Encounters").
 * The tilesets within are shown in a dropdown (e.g., "Bosses", "Magic").
 *
 * Palettes are defined in palettes.xml and reference tilesets via includes.
 */
class Palette {
public:
  explicit Palette(const std::string &name) : name_(name) {}

  const std::string &getName() const { return name_; }

  void addTileset(Tileset::Tileset *tileset) {
    if (!tileset) {
      return;
    }
    if (containsSourceTileset(tileset)) {
      return;
    }
    for (size_t i = 0; i < tilesets_.size(); ++i) {
      Tileset::Tileset *existing = tilesets_[i];
      if (!existing ||
          !Utils::equalsIgnoreCaseAscii(existing->getName(),
                                        tileset->getName())) {
        continue;
      }
      // Merge same-named tilesets locally inside this palette without mutating
      // registry-owned Tileset instances shared with other palettes.
      MergedBinding *binding = findMergedBinding(existing);
      if (!binding) {
        auto merged = std::make_unique<Tileset::Tileset>(existing->getName());
        merged->setSourceFile(existing->getSourceFile());
        Tileset::Tileset *merged_ptr = merged.get();
        mergedBindings_.push_back(MergedBinding{
            .target = merged_ptr,
            .sources = {existing, tileset},
        });
        tilesets_[i] = merged_ptr;
        mergedTilesets_.push_back(std::move(merged));
        binding = &mergedBindings_.back();
      } else {
        binding->sources.push_back(tileset);
      }
      populateMergedTarget(*binding);
      return;
    }
    tilesets_.push_back(tileset);
  }

  [[nodiscard]] bool
  containsSourceTileset(const Tileset::Tileset *tileset) const {
    if (!tileset) {
      return false;
    }
    for (const auto *entry : tilesets_) {
      if (entry == tileset) {
        return true;
      }
    }
    for (const auto &binding : mergedBindings_) {
      if (std::find(binding.sources.begin(), binding.sources.end(), tileset) !=
          binding.sources.end()) {
        return true;
      }
    }
    return false;
  }

  void syncMergedTilesets() {
    for (auto &binding : mergedBindings_) {
      populateMergedTarget(binding);
    }
  }

  [[nodiscard]] std::span<Tileset::Tileset *const> getTilesets() noexcept {
    return {tilesets_.data(), tilesets_.size()};
  }

  [[nodiscard]] std::span<const Tileset::Tileset *const>
  getTilesets() const noexcept {
    return {tilesets_.data(), tilesets_.size()};
  }

  /**
   * Get tileset names for dropdown display.
   */
  std::vector<std::string> getTilesetNames() const {
    std::vector<std::string> names;
    names.reserve(tilesets_.size());
    for (const auto *tileset : tilesets_) {
      names.push_back(tileset->getName());
    }
    return names;
  }

  /**
   * Get tileset by index (for dropdown selection).
   */
  [[nodiscard]] Tileset::Tileset *getTilesetAt(size_t index) {
    if (index < tilesets_.size()) {
      return tilesets_[index];
    }
    return nullptr;
  }

  [[nodiscard]] const Tileset::Tileset *getTilesetAt(size_t index) const {
    if (index < tilesets_.size()) {
      return tilesets_[index];
    }
    return nullptr;
  }

  /**
   * Get tileset by name.
   */
  [[nodiscard]] Tileset::Tileset *getTileset(std::string_view name) {
    for (auto *tileset : tilesets_) {
      if (Utils::equalsIgnoreCaseAscii(tileset->getName(), name)) {
        return tileset;
      }
    }
    return nullptr;
  }

  [[nodiscard]] const Tileset::Tileset *
  getTileset(std::string_view name) const {
    for (const auto *tileset : tilesets_) {
      if (Utils::equalsIgnoreCaseAscii(tileset->getName(), name)) {
        return tileset;
      }
    }
    return nullptr;
  }

  size_t getTilesetCount() const { return tilesets_.size(); }
  bool isEmpty() const { return tilesets_.empty(); }

  void setSourceFile(const std::filesystem::path &path) { sourceFile_ = path; }
  const std::filesystem::path &getSourceFile() const { return sourceFile_; }

private:
  struct MergedBinding {
    Tileset::Tileset *target = nullptr;
    std::vector<const Tileset::Tileset *> sources;
  };

  MergedBinding *findMergedBinding(const Tileset::Tileset *target) {
    for (auto &binding : mergedBindings_) {
      if (binding.target == target) {
        return &binding;
      }
    }
    return nullptr;
  }

  static void populateMergedTarget(MergedBinding &binding) {
    if (!binding.target) {
      return;
    }
    std::vector<Tileset::TilesetEntry> entries;
    std::unordered_set<Core::BrushId> seen_brushes;
    for (const Tileset::Tileset *src : binding.sources) {
      if (!src) {
        continue;
      }
      for (const auto &entry : src->getEntries()) {
        if (Tileset::isBrush(entry)) {
          const Core::BrushId bid = Tileset::getBrushId(entry);
          if (bid != Core::InvalidBrushId && seen_brushes.insert(bid).second) {
            entries.push_back(entry);
          }
        } else {
          entries.push_back(entry);
        }
      }
    }
    binding.target->replaceEntries(std::move(entries), /*markDirty=*/false);
  }

  std::string name_;
  std::vector<Tileset::Tileset *>
      tilesets_; // Non-owning pointers from TilesetRegistry or mergedTilesets_
  std::vector<std::unique_ptr<Tileset::Tileset>> mergedTilesets_;
  std::vector<MergedBinding> mergedBindings_;
  std::filesystem::path sourceFile_;
};

/**
 * Registry of all loaded palettes.
 *
 * Palettes are registered when loading palettes.xml.
 * The registry owns the Palette objects.
 *
 * NOTE: This class is NOT a singleton. It should be owned by TilesetService
 * and injected where needed per project dependency injection rules.
 */
class PaletteRegistry {
public:
  PaletteRegistry() = default;
  ~PaletteRegistry() = default;

  // Non-copyable, movable
  PaletteRegistry(const PaletteRegistry &) = delete;
  PaletteRegistry &operator=(const PaletteRegistry &) = delete;
  PaletteRegistry(PaletteRegistry &&) = default;
  PaletteRegistry &operator=(PaletteRegistry &&) = default;

  void registerPalette(std::unique_ptr<Palette> palette) {
    if (!palette) {
      return;
    }
    const std::string name = palette->getName();
    const std::string key = Utils::toLowerAscii(name);
    if (palettes_.find(key) == palettes_.end()) {
      paletteOrder_.push_back(name);
    }
    palettes_[key] = std::move(palette);
  }

  Palette *getPalette(std::string_view name) {
    auto it = palettes_.find(Utils::toLowerAscii(name));
    return it != palettes_.end() ? it->second.get() : nullptr;
  }

  const Palette *getPalette(std::string_view name) const {
    auto it = palettes_.find(Utils::toLowerAscii(name));
    return it != palettes_.end() ? it->second.get() : nullptr;
  }

  /**
   * Get all palette names in registration order.
   * Used for generating ribbon buttons.
   */
  const std::vector<std::string> &getPaletteNames() const {
    return paletteOrder_;
  }

  /**
   * Get all palettes.
   */
  [[nodiscard]] std::vector<Palette *> getAllPalettes() {
    std::vector<Palette *> result;
    result.reserve(paletteOrder_.size());
    for (const auto &name : paletteOrder_) {
      auto it = palettes_.find(Utils::toLowerAscii(name));
      if (it != palettes_.end()) {
        result.push_back(it->second.get());
      }
    }
    return result;
  }

  [[nodiscard]] std::vector<const Palette *> getAllPalettes() const {
    std::vector<const Palette *> result;
    result.reserve(paletteOrder_.size());
    for (const auto &name : paletteOrder_) {
      auto it = palettes_.find(Utils::toLowerAscii(name));
      if (it != palettes_.end()) {
        result.push_back(it->second.get());
      }
    }
    return result;
  }

  void clear() {
    palettes_.clear();
    paletteOrder_.clear();
  }

  size_t size() const { return palettes_.size(); }
  bool empty() const { return palettes_.empty(); }

private:
  std::map<std::string, std::unique_ptr<Palette>> palettes_;
  std::vector<std::string> paletteOrder_; // Maintain insertion order for UI
};

} // namespace MapEditor::Domain::Palette
