#pragma once

#include "Core/FlatHashMap.h"
#include "Domain/ITileOverrideProvider.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Domain/Tile.h"

#include <cstddef>
#include <cstdint>
#include <memory>

namespace MapEditor::Domain {
class ChunkedMap;
class ItemDefinitionStore;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Replace {

[[nodiscard]] constexpr uint64_t packChunkKey(int32_t cx, int32_t cy,
                                              int16_t z) noexcept {
  const uint64_t ux =
      static_cast<uint64_t>(static_cast<uint32_t>(cx)) & 0xFFFFFFFULL;
  const uint64_t uy =
      static_cast<uint64_t>(static_cast<uint32_t>(cy)) & 0xFFFFFFFULL;
  const uint64_t uz = static_cast<uint64_t>(static_cast<uint16_t>(z)) & 0xFFULL;
  return (ux << 36) | (uy << 8) | uz;
}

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
        size_t max_override_tiles = kDefaultMaxOverrideTiles);

  [[nodiscard]] bool hasOverridesInChunk(int32_t chunk_x, int32_t chunk_y,
                                         int16_t floor_z) const noexcept override;

  [[nodiscard]] const Domain::Tile *
  findOverrideTile(int32_t x, int32_t y, int16_t z) const noexcept override;

  [[nodiscard]] size_t tileCount() const noexcept { return tiles_.size(); }
  [[nodiscard]] bool empty() const noexcept { return tiles_.empty(); }

private:
  Core::FlatHashMap<uint64_t, Domain::Tile> tiles_;
  Core::FlatHashSet<uint64_t> chunk_keys_;
};

} // namespace MapEditor::Services::Replace
