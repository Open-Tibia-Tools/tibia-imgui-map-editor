#pragma once

#include "Domain/Position.h"
#include "Services/Preview/PreviewTypes.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class ItemDefinition;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
class TechnicalItemRegistry;
} // namespace MapEditor::Services

namespace MapEditor::Services::Preview {

// Maximum tile reach checked for SE overhanging occluders (covers 2x2, 3x3,
// and 2x2 sprites shifted by draw_offset or stacked elevation).
// Bounds: uses ItemDefinition::width/height (not raw sprite pixel overrides
// for oversized 1x1 sprites), clamps reach at kMaxOccluderReach, and skips
// creatures on untouched SE map tiles.
inline constexpr int32_t kMaxOccluderReach = 2;

// Upper bound on sprite-bearing preview tiles eligible for SE occlusion scan.
inline constexpr size_t kMaxOccluderPreviewTiles = 4096;

struct PreviewOccluderTile {
  Domain::Position worldPos{};
  const Domain::Tile *tile = nullptr;
};

struct ItemTileReach {
  int32_t reachX = 0;
  int32_t reachY = 0;
};

struct PreviewOcclusionScratch {
  struct CoveredCellSlot {
    uint64_t key = 0;
    uint32_t gen = 0;
    int32_t minDiag = 0;
    int32_t minX = 0;
  };

  struct VisitedKeySlot {
    uint64_t key = 0;
    uint32_t gen = 0;
  };

  void clear() noexcept;

  [[nodiscard]] bool hasCoveredCells() const noexcept {
    return !covered_cells_.empty();
  }

  [[nodiscard]] bool hasCoveredCell(int32_t x, int32_t y,
                                    int16_t z) const noexcept;

  [[nodiscard]] bool isCoveredCellOccludedBy(int32_t cellX, int32_t cellY,
                                             int16_t z, int32_t occluderX,
                                             int32_t occluderY) const noexcept;

  [[nodiscard]] const CoveredCellSlot *findCoveredSlot(int32_t x, int32_t y,
                                                       int16_t z) const noexcept;

  void ensureTableCapacities(size_t expectedPreviewTiles,
                             size_t expectedCoveredCells);
  void upsertCoveredCell(int32_t x, int32_t y, int16_t z, int32_t orderDiag,
                         int32_t orderX);
  void markPreviewTile(int32_t x, int32_t y, int16_t z);
  [[nodiscard]] bool isPreviewTile(int32_t x, int32_t y,
                                   int16_t z) const noexcept;
  [[nodiscard]] bool markVisitedIfNew(int32_t x, int32_t y, int16_t z);

  std::vector<CoveredCellSlot> covered_table_;
  std::vector<VisitedKeySlot> preview_table_;
  std::vector<VisitedKeySlot> visited_table_;
  uint32_t covered_gen_ = 1;
  uint32_t preview_gen_ = 1;
  uint32_t visited_gen_ = 1;
  size_t covered_count_ = 0;
  size_t preview_count_ = 0;
  size_t visited_count_ = 0;
  std::vector<Domain::Position> covered_cells_;
  std::vector<PreviewOccluderTile> occluders;
};

[[nodiscard]] ItemTileReach
computeItemTileReach(const Domain::ItemDefinition &type,
                     int32_t accumulatedElevPx) noexcept;

[[nodiscard]] float computeMapTileElevationPx(
    const Domain::ChunkedMap *map, const Domain::Position &worldPos,
    const ClientDataService *clientData,
    const TechnicalItemRegistry *technicalItems = nullptr);

[[nodiscard]] ItemTileReach
computeCreatureTileReach(const PreviewTileData &tile,
                         int32_t accumulatedElevPx,
                         const ClientDataService *clientData);

[[nodiscard]] bool
itemOverlapsCoveredCells(const Domain::ItemDefinition &type,
                         const Domain::Position &tilePos,
                         int32_t accumulatedElevPx,
                         const PreviewOcclusionScratch &scratch) noexcept;

void collectPreviewSeOccluders(
    const std::vector<PreviewTileData> &tiles,
    const Domain::Position &anchorWorldPos, const Domain::ChunkedMap *map,
    const ClientDataService *clientData, PreviewOcclusionScratch &scratch,
    const TechnicalItemRegistry *technicalItems = nullptr);

} // namespace MapEditor::Services::Preview
