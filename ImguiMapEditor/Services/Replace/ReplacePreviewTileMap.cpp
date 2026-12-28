#include "Services/Replace/ReplacePreviewTileMap.h"

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Position.h"
#include "Services/Replace/ReplaceApplyService.h"

#include <algorithm>
#include <utility>

namespace MapEditor::Services::Replace {

namespace {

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
  if (src.getMonster() && dst.getMonster()) {
    dst.getMonster()->setInstanceId(src.getMonster()->getInstanceId());
  }
  if (src.getNpc() && dst.getNpc()) {
    dst.getNpc()->setInstanceId(src.getNpc()->getInstanceId());
  }
}

} // namespace

std::shared_ptr<const ReplacePreviewTileMap>
ReplacePreviewTileMap::build(const Domain::ChunkedMap &map,
                             const Domain::ItemDefinitionStore &item_store,
                             const Domain::Replace::ReplacePlan &plan,
                             size_t max_override_tiles, uint64_t revision) {
  if (plan.tile_ops.empty() || max_override_tiles == 0u) {
    return nullptr;
  }

  auto result = std::make_shared<ReplacePreviewTileMap>();
  result->revision_ = (revision != 0u) ? revision : 1u;
  const size_t reserve_tiles = std::min(plan.tile_ops.size(), max_override_tiles);
  const size_t reserve_chunks = std::max<size_t>(16u, reserve_tiles / 16u);
  result->tiles_.reserve(reserve_tiles);
  result->chunk_keys_.reserve(reserve_chunks);
  result->chunk_positions_.reserve(reserve_chunks);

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

    const auto [slot_ptr, inserted] =
        result->tiles_.tryEmplace(entry.pos.pack(), std::move(*cloned));
    (void)slot_ptr;
    if (inserted) {
      const uint64_t ckey =
          Domain::packChunkKey(entry.pos.x >> 5, entry.pos.y >> 5, entry.pos.z);
      result->chunk_keys_.insert(ckey);
      result->chunk_positions_[ckey].push_back(entry.pos);
    }
  }

  return result->empty() ? nullptr : result;
}

bool ReplacePreviewTileMap::hasOverridesInChunk(
    int32_t chunk_x, int32_t chunk_y, int16_t floor_z) const noexcept {
  return chunk_keys_.contains(Domain::packChunkKey(chunk_x, chunk_y, floor_z));
}

const Domain::Tile *ReplacePreviewTileMap::findOverrideTile(
    int32_t x, int32_t y, int16_t z) const noexcept {
  return tiles_.find(Domain::Position(x, y, z).pack());
}

void ReplacePreviewTileMap::collectOverridePositionsInChunk(
    int32_t chunk_x, int32_t chunk_y, int16_t floor_z,
    std::vector<Domain::Position> &out_positions) const {
  if (const auto *list =
          chunk_positions_.find(Domain::packChunkKey(chunk_x, chunk_y, floor_z))) {
    out_positions.insert(out_positions.end(), list->begin(), list->end());
  }
}

} // namespace MapEditor::Services::Replace
