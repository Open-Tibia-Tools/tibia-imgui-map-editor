#pragma once

#include "Brushes/Core/IBrush.h"
#include "Services/AppSettings.h"
#include "UI/Helpers/RawItemFormatting.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
}

namespace MapEditor::Services {
class ClientDataService;
}

namespace MapEditor::UI {

/**
 * 9-category dog-ear brush indicator classification.
 */
enum class PaletteDogEarCategory : uint8_t {
  Ground = 0,
  WallDecoration = 1,
  Wall = 2,
  Door = 3,
  Doodad = 4,
  Table = 5,
  Carpet = 6,
  DefaultRaw = 7,
  Border = 8,
};

[[nodiscard]] PaletteDogEarCategory
classifyBrushDogEarCategory(Brushes::BrushType type) noexcept;

[[nodiscard]] float dogEarTriangleSize(float iconWidth) noexcept;

[[nodiscard]] std::string_view
brushCategoryLabel(Brushes::BrushType type) noexcept;

/**
 * Precomputed presentation, sorting, and search metadata for a single brush.
 */
struct BrushDisplayMeta {
  std::string displayName;
  std::string labelLine1;
  std::string labelLine2;
  std::string searchBlobLower;
  std::string_view typeLabel = "Brush";
  uint32_t sortId = 0;
  uint16_t serverId = 0;
  uint16_t clientId = 0;
  Brushes::BrushType type = Brushes::BrushType::Placeholder;
  PaletteDogEarCategory dogEarCategory = PaletteDogEarCategory::DefaultRaw;
  bool isRaw = false;
};

[[nodiscard]] BrushDisplayMeta
resolveBrushDisplayMeta(const Brushes::IBrush *brush,
                        const Brushes::BrushRegistry *registry = nullptr,
                        const Services::ClientDataService *clientData = nullptr);

/**
 * Evaluates tokenized AND wildcard search against BrushDisplayMeta.
 */
[[nodiscard]] bool matchesPaletteFilter(const BrushDisplayMeta &meta,
                                        std::string_view query);

/**
 * Single resolved entry ready for grid or list rendering.
 */
struct PaletteDisplayEntry {
  const Brushes::IBrush *brush = nullptr;
  size_t originalTilesetIndex = 0;
  std::string sourcePalette;
  std::string sourceTileset;
  BrushDisplayMeta meta;
  bool hasDecay = false;
};

/**
 * Runs tokenized relevance filtering and stable sorting over palette display
 * entries, reusing internal scratch storage across rebuilds.
 */
class PaletteGridFilterRunner {
public:
  void filterAndSort(std::vector<PaletteDisplayEntry> &entries,
                     std::string_view trimmedQuery,
                     Services::PaletteSortKey sortKey,
                     Services::PaletteSortDirection sortDir);

  void clearScratch() noexcept;

private:
  struct ScoredEntry {
    PaletteDisplayEntry entry;
    int score = 0;
  };

  static void sortEntries(std::vector<PaletteDisplayEntry> &entries,
                          Services::PaletteSortKey sortKey,
                          Services::PaletteSortDirection sortDir);

  std::vector<ScoredEntry> scratchScored_;
};

} // namespace MapEditor::UI
