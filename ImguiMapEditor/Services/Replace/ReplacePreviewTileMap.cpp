#include "Services/Replace/ReplacePreviewTileMap.h"

#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Position.h"
#include "Services/Replace/ReplaceApplyService.h"

#include <algorithm>
#include <utility>

namespace MapEditor::Services::Replace {

namespace {

[[nodiscard]] uint64_t packChunkKey(int32_t cx, int32_t cy,
                                    int16_t z) noexcept {
  const uint64_t ux =
      static_cast<uint64_t>(static_cast<uint32_t>(cx)) & 0xFFFFFFFULL;
  const uint64_t uy =
      static_cast<uint64_t>(static_cast<uint32_t>(cy)) & 0xFFFFFFFULL;
  const uint64_t uz = static_cast<uint64_t>(static_cast<uint16_t>(z)) & 0xFFULL;
  return (ux << 36) | (uy << 8) | uz;
}

void copyItemInstanceIds(const Domain::Item &src, Domain::Item &dst) noexcept {
  dst.setInstanceId(src.getInstanceId());
  if (!src.isContainer() || !dst.isContainer()) {
    return;
  }
  const auto &src_children = src.getContainerItems();
  auto &dst_children = dst.getContainerItems();
  const size_t n = std::min(src_children.size(), dst_children.size());
  for (size_t i = 0; i < n; ++i) {
    if (src_children[i] && dst_children[i]) {
      copyItemInstanceIds(*src_children[i], *dst_children[i]);
    }
  }
}

void copyTileEntityIds(const Domain::Tile &src, Domain::Tile &dst) noexcept {
  if (src.getGround() && dst.getGround()) {
    copyItemInstanceIds(*src.getGround(), *dst.getGround());
  }
  const size_t item_count = std::min(src.getItemCount(), dst.getItemCount());
  for (size_t i = 0; i < item_count; ++i) {
    if (const Domain::Item *si = src.getItem(i)) {
      if (Domain::Item *di = dst.getItem(i)) {
        copyItemInstanceIds(*si, *di);
      }
    }
  }
  if (src.getSpawn() && dst.getSpawn()) {
    dst.getSpawn()->setInstanceId(src.getSpawn()->getInstanceId());
  }
  if (src.getCreature() && dst.getCreature()) {
    dst.getCreature()->setInstanceId(src.getCreature()->getInstanceId());
  }
}

} // namespace

std::shared_ptr<const ReplacePreviewTileMap>
ReplacePreviewTileMap::build(const Domain::ChunkedMap &map,
                             const Domain::ItemDefinitionStore &item_store,
                             const Domain::Replace::ReplacePlan &plan,
                             size_t max_override_tiles) {
  if (plan.tile_ops.empty() || max_override_tiles == 0u) {
    return nullptr;
  }

  auto result = std::make_shared<ReplacePreviewTileMap>();
  const size_t reserve_tiles = std::min(plan.tile_ops.size(), max_override_tiles);
  result->tiles_.reserve(reserve_tiles);
  result->chunk_keys_.reserve(std::max<size_t>(16u, reserve_tiles / 16u));

  for (const Domain::Replace::PlannedTileOps &entry : plan.tile_ops) {
    if (result->tiles_.size() >= max_override_tiles) {
      break;
    }
    if (entry.ops.empty()) {
      continue;
    }
    const Domain::Tile *src = map.getTile(entry.pos);
    if (!src) {
      continue;
    }

    auto cloned = src->clone();
    if (!cloned) {
      continue;
    }
    // Use a disjoint high epoch for any newly added items in Phase 2 so they
    // can never collide with copied source item instance IDs removed in Phase 3.
    cloned->assignEntityEpoch(0xFFFFFFFFu);
    copyTileEntityIds(*src, *cloned);

    const auto outcome = ReplaceApplyService::applyPlannedOpsToTile(
        *cloned, entry, item_store, /*history=*/nullptr);
    if (!outcome.mutated) {
      continue;
    }

    result->tiles_.tryEmplace(entry.pos.pack(), std::move(*cloned));
    result->chunk_keys_.insert(
        packChunkKey(entry.pos.x >> 5, entry.pos.y >> 5, entry.pos.z));
  }

  return result->empty() ? nullptr : result;
}

bool ReplacePreviewTileMap::hasOverridesInChunk(
    int32_t chunk_x, int32_t chunk_y, int16_t floor_z) const noexcept {
  return chunk_keys_.contains(packChunkKey(chunk_x, chunk_y, floor_z));
}

const Domain::Tile *ReplacePreviewTileMap::findOverrideTile(
    int32_t x, int32_t y, int16_t z) const noexcept {
  return tiles_.find(Domain::Position(x, y, z).pack());
}

} // namespace MapEditor::Services::Replace
