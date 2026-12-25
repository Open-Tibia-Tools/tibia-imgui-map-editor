#include "UI/Helpers/PaletteGridModel.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ItemType.h"
#include "Domain/Tileset/Tileset.h"
#include "Services/ClientDataService.h"
#include "Utils/AsciiStringUtils.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace MapEditor::UI {

JustifiedGridLayout computeJustifiedGridColumns(int viewportWidth,
                                                int cellWidth,
                                                int minSpacing) noexcept {
  const int safeViewport = std::max(0, viewportWidth);
  const int safeCellWidth = std::max(1, cellWidth);
  const int safeSpacing = std::max(0, minSpacing);

  const int stride = safeCellWidth + safeSpacing;
  const int columns = std::max(1, (safeViewport - safeSpacing) / stride);

  JustifiedGridLayout layout;
  layout.columns = columns;
  layout.cellWidth = safeCellWidth;

  if (columns == 1) {
    layout.marginX = std::max(safeSpacing, (safeViewport - safeCellWidth) / 2);
    layout.baseGap = 0;
    layout.extraPixels = 0;
    return layout;
  }

  layout.marginX = safeSpacing;
  const int gaps = columns - 1;
  const int totalInnerGap =
      std::max(gaps * safeSpacing,
               safeViewport - 2 * safeSpacing - columns * safeCellWidth);
  layout.baseGap = totalInnerGap / gaps;
  layout.extraPixels = totalInnerGap % gaps;
  return layout;
}

int justifiedColumnX(const JustifiedGridLayout &layout, int col) noexcept {
  const int clampedCol = std::max(0, col);
  return layout.marginX + clampedCol * (layout.cellWidth + layout.baseGap) +
         std::min(clampedCol, layout.extraPixels);
}

PaletteDogEarCategory
classifyBrushDogEarCategory(Brushes::BrushType type) noexcept {
  switch (type) {
  case Brushes::BrushType::Ground:
  case Brushes::BrushType::OptionalBorder:
    return PaletteDogEarCategory::Ground;
  case Brushes::BrushType::WallDecoration:
    return PaletteDogEarCategory::WallDecoration;
  case Brushes::BrushType::Wall:
    return PaletteDogEarCategory::Wall;
  case Brushes::BrushType::Door:
    return PaletteDogEarCategory::Door;
  case Brushes::BrushType::Doodad:
    return PaletteDogEarCategory::Doodad;
  case Brushes::BrushType::Table:
    return PaletteDogEarCategory::Table;
  case Brushes::BrushType::Carpet:
    return PaletteDogEarCategory::Carpet;
  case Brushes::BrushType::Border:
    return PaletteDogEarCategory::Border;
  case Brushes::BrushType::Raw:
  case Brushes::BrushType::Creature:
  case Brushes::BrushType::Spawn:
  case Brushes::BrushType::House:
  case Brushes::BrushType::HouseExit:
  case Brushes::BrushType::Waypoint:
  case Brushes::BrushType::TownTemple:
  case Brushes::BrushType::Flag:
  case Brushes::BrushType::Zone:
  case Brushes::BrushType::Eraser:
  case Brushes::BrushType::Placeholder:
  default:
    return PaletteDogEarCategory::DefaultRaw;
  }
}

float dogEarTriangleSize(float iconWidth) noexcept {
  return std::round(6.0f + std::max(0.0f, iconWidth - 32.0f) * (4.0f / 64.0f));
}

const char *brushCategoryLabel(Brushes::BrushType type) noexcept {
  switch (type) {
  case Brushes::BrushType::Raw:
    return "RAW Item";
  case Brushes::BrushType::Doodad:
    return "Doodad";
  case Brushes::BrushType::Ground:
    return "Ground";
  case Brushes::BrushType::Wall:
    return "Wall";
  case Brushes::BrushType::WallDecoration:
    return "Wall Decoration";
  case Brushes::BrushType::Table:
    return "Table";
  case Brushes::BrushType::Carpet:
    return "Carpet";
  case Brushes::BrushType::Border:
    return "Border";
  case Brushes::BrushType::Door:
    return "Door";
  case Brushes::BrushType::Creature:
    return "Creature";
  case Brushes::BrushType::Spawn:
    return "Spawn";
  case Brushes::BrushType::House:
    return "House";
  case Brushes::BrushType::HouseExit:
    return "House Exit";
  case Brushes::BrushType::Waypoint:
    return "Waypoint";
  case Brushes::BrushType::TownTemple:
    return "Town Temple";
  case Brushes::BrushType::Flag:
    return "Zone Flag";
  case Brushes::BrushType::Zone:
    return "Zone";
  case Brushes::BrushType::OptionalBorder:
    return "Optional Border";
  case Brushes::BrushType::Eraser:
    return "Eraser";
  case Brushes::BrushType::Placeholder:
    return "Placeholder";
  }
  return "Brush";
}

bool BrushDecayIndex::brushHasDecay(
    const Brushes::IBrush *brush,
    const Services::ClientDataService *clientData) {
  if (!brush || !clientData) {
    return false;
  }

  const size_t itemCount = clientData->getItemTypes().size();
  if (clientData != lastClientData_ || itemCount != lastItemCount_) {
    cache_.clear();
    lastClientData_ = clientData;
    lastItemCount_ = itemCount;
  }

  if (const auto it = cache_.find(brush); it != cache_.end()) {
    return it->second;
  }

  scratchIds_.clear();
  if (const auto *wallBrush = Brushes::asBrush<Brushes::WallBrush>(brush)) {
    for (const auto &node : wallBrush->getWallNodes()) {
      for (const auto &[itemId, _] : node.getItems()) {
        if (itemId > 0 && itemId <= 0xFFFFu) {
          scratchIds_.push_back(static_cast<uint16_t>(itemId));
        }
      }
    }
  } else {
    brush->collectOwnedItemIds(scratchIds_);
  }
  bool hasDecay = false;
  for (const uint16_t id : scratchIds_) {
    if (const auto *itemType = clientData->getItemTypeByServerId(id);
        itemType && itemType->decays()) {
      hasDecay = true;
      break;
    }
  }

  cache_.emplace(brush, hasDecay);
  return hasDecay;
}

void BrushDecayIndex::clear() noexcept {
  cache_.clear();
  lastClientData_ = nullptr;
  lastItemCount_ = 0;
}

void BrushDecayIndex::setGeneration(uint64_t generation) noexcept {
  if (generation != generation_) {
    generation_ = generation;
    clear();
  }
}

void PaletteGridModel::invalidateDecayCache() noexcept {
  decayIndex_.clear();
  dirty_ = true;
}

bool PaletteGridModel::needsRebuild(
    const PaletteGridInputs &inputs) const noexcept {
  if (dirty_) {
    return true;
  }
  if (inputs.filterAll != filterAll_ || inputs.sortKey != sortKey_ ||
      inputs.sortDir != sortDir_ ||
      inputs.showDecayMarkers != showDecayMarkers_ ||
      inputs.brushRegistry != lastBrushRegistry_ ||
      inputs.clientData != lastClientData_) {
    return true;
  }

  const size_t clientItemCount =
      inputs.clientData ? inputs.clientData->getItemTypes().size() : 0;
  if (clientItemCount != lastClientDataItemCount_) {
    return true;
  }
  if (inputs.filterText != lastFilterText_) {
    return true;
  }

  if (inputs.filterAll) {
    if (inputs.crossPaletteVersion != lastCrossPaletteVersion_ ||
        inputs.crossPaletteBrushes.size() != lastCrossPaletteCount_) {
      return true;
    }
    if (!inputs.crossPaletteBrushes.empty()) {
      return false;
    }
  }

  const size_t tilesetCount = inputs.tileset ? inputs.tileset->size() : 0;
  return inputs.tileset != lastTileset_ ||
         tilesetCount != lastTilesetEntryCount_ ||
         inputs.tilesetRevision != lastTilesetRevision_ ||
         inputs.currentPaletteName != lastPaletteName_;
}

bool PaletteGridModel::sync(const PaletteGridInputs &inputs) {
  if (!needsRebuild(inputs)) {
    return false;
  }

  const std::string_view trimmedQuery =
      MapEditor::Utils::trimAsciiWhitespace(inputs.filterText);
  dirty_ = false;
  filterAll_ = inputs.filterAll;
  isFiltering_ = !trimmedQuery.empty();
  sortKey_ = inputs.sortKey;
  sortDir_ = inputs.sortDir;
  showDecayMarkers_ = inputs.showDecayMarkers;

  lastTileset_ = inputs.tileset;
  lastTilesetEntryCount_ = inputs.tileset ? inputs.tileset->size() : 0;
  lastTilesetRevision_ = inputs.tilesetRevision;
  lastPaletteName_.assign(inputs.currentPaletteName.begin(),
                          inputs.currentPaletteName.end());
  lastFilterText_.assign(inputs.filterText.begin(), inputs.filterText.end());
  lastCrossPaletteVersion_ = inputs.crossPaletteVersion;
  lastCrossPaletteCount_ = inputs.crossPaletteBrushes.size();
  lastBrushRegistry_ = inputs.brushRegistry;
  lastClientData_ = inputs.clientData;
  lastClientDataItemCount_ =
      inputs.clientData ? inputs.clientData->getItemTypes().size() : 0;

  runs_.clear();
  totalBrushCount_ = 0;

  if (inputs.filterAll && !inputs.crossPaletteBrushes.empty()) {
    rebuildCrossPaletteMode(inputs, trimmedQuery);
  } else {
    rebuildNormalMode(inputs, trimmedQuery);
  }

  for (const auto &run : runs_) {
    totalBrushCount_ += run.entries.size();
  }
  return true;
}

void PaletteGridModel::rebuildNormalMode(const PaletteGridInputs &inputs,
                                         std::string_view trimmedQuery) {
  if (!inputs.tileset) {
    return;
  }

  const auto &entries = inputs.tileset->getEntries();
  const std::string &tilesetName = inputs.tileset->getName();
  const bool preserveSeparators =
      trimmedQuery.empty() && !inputs.filterAll &&
      inputs.sortKey == Services::PaletteSortKey::Default;

  auto makeEntry = [&](Brushes::IBrush *brush, size_t originalIndex) {
    PaletteDisplayEntry display;
    display.brush = brush;
    display.originalTilesetIndex = originalIndex;
    display.sourcePalette = lastPaletteName_;
    display.sourceTileset = tilesetName;
    display.meta = resolveBrushDisplayMeta(brush, inputs.brushRegistry,
                                           inputs.clientData);
    display.hasDecay =
        inputs.showDecayMarkers &&
        decayIndex_.brushHasDecay(brush, inputs.clientData);
    return display;
  };

  if (preserveSeparators) {
    PaletteDisplayRun currentRun;
    bool hasStarted = false;

    for (size_t i = 0; i < entries.size(); ++i) {
      const auto &entry = entries[i];
      if (Domain::Tileset::isSeparator(entry)) {
        if (hasStarted &&
            (currentRun.hasSeparator || !currentRun.entries.empty())) {
          runs_.push_back(std::move(currentRun));
          currentRun = {};
        }
        currentRun.hasSeparator = true;
        currentRun.separatorTitle = Domain::Tileset::getSeparator(entry).name;
        currentRun.separatorEntryIndex = i;
        hasStarted = true;
      } else if (Domain::Tileset::isBrush(entry)) {
        auto *brush =
            inputs.brushRegistry
                ? inputs.brushRegistry->getBrushById(
                      Domain::Tileset::getBrushId(entry))
                : nullptr;
        if (!brush) {
          continue;
        }
        hasStarted = true;
        currentRun.entries.push_back(makeEntry(brush, i));
      }
    }

    if (hasStarted && (currentRun.hasSeparator || !currentRun.entries.empty())) {
      runs_.push_back(std::move(currentRun));
    }
    return;
  }

  std::vector<PaletteDisplayEntry> flat;
  flat.reserve(entries.size());
  for (size_t i = 0; i < entries.size(); ++i) {
    if (!Domain::Tileset::isBrush(entries[i])) {
      continue;
    }
    auto *brush =
        inputs.brushRegistry
            ? inputs.brushRegistry->getBrushById(
                  Domain::Tileset::getBrushId(entries[i]))
            : nullptr;
    if (!brush) {
      continue;
    }
    flat.push_back(makeEntry(brush, i));
  }

  applyFilterAndSort(flat, trimmedQuery, inputs.sortKey, inputs.sortDir);
  if (!flat.empty()) {
    PaletteDisplayRun run;
    run.entries = std::move(flat);
    runs_.push_back(std::move(run));
  }
}

void PaletteGridModel::rebuildCrossPaletteMode(const PaletteGridInputs &inputs,
                                               std::string_view trimmedQuery) {
  std::vector<PaletteDisplayEntry> flat;
  flat.reserve(inputs.crossPaletteBrushes.size());

  std::unordered_set<const Brushes::IBrush *> seen;
  seen.reserve(inputs.crossPaletteBrushes.size());

  for (size_t i = 0; i < inputs.crossPaletteBrushes.size(); ++i) {
    const auto &src = inputs.crossPaletteBrushes[i];
    if (!src.brush || !seen.insert(src.brush).second) {
      continue;
    }

    PaletteDisplayEntry display;
    display.brush = src.brush;
    display.originalTilesetIndex = i;
    display.sourcePalette = src.paletteName;
    display.sourceTileset = src.tilesetName;
    display.meta = resolveBrushDisplayMeta(src.brush, inputs.brushRegistry,
                                           inputs.clientData);
    display.hasDecay =
        inputs.showDecayMarkers &&
        decayIndex_.brushHasDecay(src.brush, inputs.clientData);
    flat.push_back(std::move(display));
  }

  applyFilterAndSort(flat, trimmedQuery, inputs.sortKey, inputs.sortDir);
  if (!flat.empty()) {
    PaletteDisplayRun run;
    run.entries = std::move(flat);
    runs_.push_back(std::move(run));
  }
}

const PaletteDisplayEntry *PaletteGridModel::firstEntry() const noexcept {
  for (const auto &run : runs_) {
    if (!run.entries.empty()) {
      return &run.entries.front();
    }
  }
  return nullptr;
}

const PaletteDisplayEntry *
PaletteGridModel::findEntry(const Brushes::IBrush *brush) const noexcept {
  if (!brush) {
    return nullptr;
  }
  for (const auto &run : runs_) {
    for (const auto &entry : run.entries) {
      if (entry.brush == brush) {
        return &entry;
      }
    }
  }
  return nullptr;
}

const PaletteDisplayEntry *
PaletteGridModel::findEntryByName(std::string_view brushName) const noexcept {
  if (brushName.empty()) {
    return nullptr;
  }
  for (const auto &run : runs_) {
    for (const auto &entry : run.entries) {
      if (entry.brush && entry.brush->getName() == brushName) {
        return &entry;
      }
    }
  }
  return nullptr;
}

} // namespace MapEditor::UI
