#pragma once

#include "Core/FlatHashMap.h"
#include "Domain/ITileOverrideProvider.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Domain/Tile.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class ItemDefinitionStore;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Replace {

/**
 * Strictly read-only virtual tile override map for non-destructive
 * Advanced Replace Live Preview.
 *
 * Deep-clones only the affected tiles from `ChunkedMap` (never mutating the
 * map or `HistoryManager`) and applies `PlannedTileOps` via the shared
 * `ReplaceApplyService::applyPlannedOpsToTile` helper so the in-pipeline
 * preview is guaranteed bit-identical to `Execute Replace`.
 */
class ReplacePreviewTileMap final : public Domain::ITileOverrideProvider {
public:
  static constexpr size_t kDefaultMaxOverrideTiles = 16384u;

  [[nodiscard]] static std::shared_ptr<const ReplacePreviewTileMap>
  build(const Domain::ChunkedMap &map,
        const Domain::ItemDefinitionStore &item_store,
        const Domain::Replace::ReplacePlan &plan,
        size_t max_override_tiles = kDefaultMaxOverrideTiles,
        uint64_t revision = 1u);

  [[nodiscard]] bool hasOverridesInChunk(int32_t chunk_x, int32_t chunk_y,
                                         int16_t floor_z) const noexcept override;

  [[nodiscard]] const Domain::Tile *
  findOverrideTile(int32_t x, int32_t y, int16_t z) const noexcept override;

  [[nodiscard]] uint64_t getOverrideRevision() const noexcept override {
    return revision_;
  }

  void collectOverridePositionsInChunk(
      int32_t chunk_x, int32_t chunk_y, int16_t floor_z,
      std::vector<Domain::Position> &out_positions) const override;

  [[nodiscard]] size_t tileCount() const noexcept { return tiles_.size(); }
  [[nodiscard]] bool empty() const noexcept { return tiles_.empty(); }

private:
  Core::FlatHashMap<uint64_t, Domain::Tile> tiles_;
  Core::FlatHashSet<uint64_t> chunk_keys_;
  Core::FlatHashMap<uint64_t, std::vector<Domain::Position>> chunk_positions_;
  uint64_t revision_ = 0u;
};

} // namespace MapEditor::Services::Replace
