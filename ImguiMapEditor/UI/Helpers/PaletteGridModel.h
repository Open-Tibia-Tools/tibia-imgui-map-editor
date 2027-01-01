#pragma once

#include "Brushes/Core/IBrush.h"
#include "Services/AppSettings.h"
#include "UI/Helpers/PaletteGridFilterRunner.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
}

namespace MapEditor::Domain {
class ItemDefinition;
using ItemType = ItemDefinition;
}

namespace MapEditor::Domain::Tileset {
class Tileset;
}

namespace MapEditor::Services {
class ClientDataService;
}

namespace MapEditor::UI {

/**
 * Pixel-exact justified grid column geometry matching REDUX A1 layout.
 * Spreads remaining horizontal space evenly across inner column gaps so the
 * leftmost and rightmost slots keep symmetric `marginX` margins.
 */
struct JustifiedGridLayout {
  int columns = 1;
  int marginX = 0;
  int baseGap = 0;
  int extraPixels = 0;
  int cellWidth = 0;
};

[[nodiscard]] JustifiedGridLayout
computeJustifiedGridColumns(int viewportWidth, int cellWidth,
                            int minSpacing) noexcept;

[[nodiscard]] int justifiedColumnX(const JustifiedGridLayout &layout,
                                   int col) noexcept;

/**
 * Caches whether any item owned by a brush has ItemFlag::Decays.
 * Reuses internal scratch buffers and auto-invalidates when ClientDataService
 * changes.
 */
class BrushDecayIndex {
public:
  [[nodiscard]] bool
  brushHasDecay(const Brushes::IBrush *brush,
                const Services::ClientDataService *clientData);

  void clear() noexcept;

private:
  const Services::ClientDataService *lastClientData_ = nullptr;
  size_t lastItemCount_ = 0;
  std::unordered_map<const Brushes::IBrush *, bool> cache_;
  std::vector<uint16_t> scratchIds_;
};

/**
 * Source entry supplied for cross-palette "Filter all" searches.
 */
struct PaletteCrossBrushEntry {
  const Brushes::IBrush *brush = nullptr;
  std::string paletteName;
  std::string tilesetName;
};

/**
 * A contiguous run of entries, optionally headed by a tileset separator.
 * Separators are preserved only when unsorted and unfiltered in single-tileset mode.
 */
struct PaletteDisplayRun {
  std::string separatorTitle;
  size_t separatorEntryIndex = 0;
  bool hasSeparator = false;
  std::vector<PaletteDisplayEntry> entries;
};

/**
 * Inputs for PaletteGridModel::sync(). All strings are non-owning views so
 * unchanged frames perform zero heap allocations.
 */
struct PaletteGridInputs {
  const Domain::Tileset::Tileset *tileset = nullptr;
  std::string_view currentPaletteName;
  std::string_view filterText;
  bool filterAll = false;
  Services::PaletteSortKey sortKey = Services::PaletteSortKey::Default;
  Services::PaletteSortDirection sortDir =
      Services::PaletteSortDirection::Ascending;
  bool showDecayMarkers = true;
  std::span<const PaletteCrossBrushEntry> crossPaletteBrushes{};
  uint64_t crossPaletteVersion = 0;
  uint64_t tilesetRevision = 0;
  const Brushes::BrushRegistry *brushRegistry = nullptr;
  const Services::ClientDataService *clientData = nullptr;
};

/**
 * Pure, ImGui-free palette view model managing dirty-tracked filtering,
 * relevance ranking, stable sorting, separator grouping, and decay lookups.
 */
class PaletteGridModel {
public:
  /**
   * Rebuilds internal runs only when inputs changed or markDirty() was called.
   * Returns true if a rebuild occurred, false on clean cache hit.
   */
  bool sync(const PaletteGridInputs &inputs);

  void markDirty() noexcept { dirty_ = true; }
  void invalidateDecayCache() noexcept;

  [[nodiscard]] const std::vector<PaletteDisplayRun> &getRuns() const noexcept {
    return runs_;
  }
  [[nodiscard]] bool isEmpty() const noexcept { return totalBrushCount_ == 0; }
  [[nodiscard]] bool isFiltering() const noexcept { return isFiltering_; }
  [[nodiscard]] bool isFilterAll() const noexcept { return filterAll_; }
  [[nodiscard]] bool canDragReorder() const noexcept {
    return !isFiltering_ && !filterAll_ &&
           sortKey_ == Services::PaletteSortKey::Default;
  }

  [[nodiscard]] const PaletteDisplayEntry *firstEntry() const noexcept;
  [[nodiscard]] const PaletteDisplayEntry *
  findEntry(const Brushes::IBrush *brush) const noexcept;

  [[nodiscard]] BrushDecayIndex &decayIndex() noexcept { return decayIndex_; }
  [[nodiscard]] const BrushDecayIndex &decayIndex() const noexcept {
    return decayIndex_;
  }

private:
  bool needsRebuild(const PaletteGridInputs &inputs) const noexcept;
  void rebuildNormalMode(const PaletteGridInputs &inputs,
                         std::string_view trimmedQuery);
  void rebuildCrossPaletteMode(const PaletteGridInputs &inputs,
                               std::string_view trimmedQuery);

  bool dirty_ = true;
  bool isFiltering_ = false;
  bool filterAll_ = false;
  Services::PaletteSortKey sortKey_ = Services::PaletteSortKey::Default;
  Services::PaletteSortDirection sortDir_ =
      Services::PaletteSortDirection::Ascending;
  bool showDecayMarkers_ = true;

  // Cached input fingerprint for zero-allocation dirty detection
  const Domain::Tileset::Tileset *lastTileset_ = nullptr;
  size_t lastTilesetEntryCount_ = 0;
  uint64_t lastTilesetRevision_ = 0;
  std::string lastPaletteName_;
  std::string lastFilterText_;
  uint64_t lastCrossPaletteVersion_ = 0;
  size_t lastCrossPaletteCount_ = 0;
  const Brushes::BrushRegistry *lastBrushRegistry_ = nullptr;
  const Services::ClientDataService *lastClientData_ = nullptr;
  size_t lastClientDataItemCount_ = 0;

  std::vector<PaletteDisplayRun> runs_;
  size_t totalBrushCount_ = 0;
  BrushDecayIndex decayIndex_;
  PaletteGridFilterRunner filterRunner_;
};

} // namespace MapEditor::UI
