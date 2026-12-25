#include "Services/Map/ItemPropertyClearService.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>

#include "Core/FlatHashMap.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"

namespace MapEditor::Services::Map {
namespace {

constexpr int kMaxContainerDepth = 64;

constexpr std::array<std::string_view, 4> kClearedGenericAttrKeys = {
    "aid",
    "uid",
    "text",
    "desc",
};

[[nodiscard]] Domain::Item *findItemRecursive(Domain::Item *item,
                                              uint64_t instance_id,
                                              int depth) noexcept {
  if (!item || depth > kMaxContainerDepth) {
    return nullptr;
  }
  if (item->getInstanceId() == instance_id) {
    return item;
  }
  if (!item->isContainer()) {
    return nullptr;
  }
  const auto &children = std::as_const(*item).getContainerItems();
  for (const auto &child : children) {
    if (auto *found = findItemRecursive(child.get(), instance_id, depth + 1)) {
      return found;
    }
  }
  return nullptr;
}

[[nodiscard]] Domain::Item *findItemOnTile(Domain::Tile &tile,
                                           uint64_t instance_id) noexcept {
  if (instance_id == 0) {
    return nullptr;
  }
  if (auto *found = findItemRecursive(tile.getGround(), instance_id, 0)) {
    return found;
  }
  for (const auto &item : tile.getItems()) {
    if (auto *found = findItemRecursive(item.get(), instance_id, 0)) {
      return found;
    }
  }
  return nullptr;
}

void clearItemPropertiesInPlace(Domain::Item &item) {
  item.setActionId(0);
  item.setUniqueId(0);
  item.setText("");
  item.setDescription("");
  item.clearContainerItems();
  for (std::string_view key : kClearedGenericAttrKeys) {
    item.eraseGenericAttribute(key);
  }
}

struct TileTargetGroup {
  Domain::Position pos{};
  Core::FlatHashSet<uint64_t> entity_ids;
};

[[nodiscard]] std::vector<TileTargetGroup> groupTargetsByTile(
    std::span<const std::pair<Domain::Position, uint64_t>> targets) {
  Core::FlatHashMap<uint64_t, size_t> index_by_pos;
  std::vector<TileTargetGroup> groups;
  groups.reserve(std::min<size_t>(targets.size(), 64u));

  for (const auto &[pos, entity_id] : targets) {
    if (entity_id == 0) {
      continue;
    }
    const uint64_t packed = pos.pack();
    if (const size_t *existing_idx = index_by_pos.find(packed)) {
      groups[*existing_idx].entity_ids.insert(entity_id);
    } else {
      const size_t next_idx = groups.size();
      index_by_pos.tryEmplace(packed, next_idx);
      TileTargetGroup entry{};
      entry.pos = pos;
      entry.entity_ids.insert(entity_id);
      groups.push_back(std::move(entry));
    }
  }
  return groups;
}

void inspectItemTree(const Domain::Item *item,
                     const Core::FlatHashSet<uint64_t> &target_ids, int depth,
                     ClearablePropertiesSummary &summary,
                     bool &tile_has_clearable) noexcept {
  if (!item || depth > kMaxContainerDepth) {
    return;
  }

  if (target_ids.contains(item->getInstanceId())) {
    ++summary.live_items_found;
    if (hasClearableItemProperties(*item)) {
      ++summary.clearable_items;
      tile_has_clearable = true;
      const bool has_ext = item->hasExtendedAttributes();
      if (item->getActionId() != 0 ||
          (has_ext && item->hasGenericAttribute("aid"))) {
        ++summary.items_with_aid;
      }
      if (item->getUniqueId() != 0 ||
          (has_ext && item->hasGenericAttribute("uid"))) {
        ++summary.items_with_uid;
      }
      if (has_ext &&
          (!item->getText().empty() || !item->getDescription().empty() ||
           item->hasGenericAttribute("text") ||
           item->hasGenericAttribute("desc"))) {
        ++summary.items_with_text_or_desc;
      }
      if (item->isContainer()) {
        ++summary.non_empty_containers;
      }
      // Clearing a container removes all descendants, so do not double-count
      // any targeted child inside this item.
      return;
    }
  }

  if (!item->isContainer()) {
    return;
  }
  for (const auto &child : item->getContainerItems()) {
    inspectItemTree(child.get(), target_ids, depth + 1, summary,
                    tile_has_clearable);
  }
}

void clearItemTreeTopDown(Domain::Item *item,
                          const Core::FlatHashSet<uint64_t> &target_ids,
                          int depth, size_t &items_cleared,
                          bool &tile_mutated) {
  if (!item || depth > kMaxContainerDepth) {
    return;
  }

  if (target_ids.contains(item->getInstanceId()) &&
      hasClearableItemProperties(*item)) {
    clearItemPropertiesInPlace(*item);
    ++items_cleared;
    tile_mutated = true;
    // Container contents were emptied by clearItemPropertiesInPlace().
    return;
  }

  if (!item->isContainer()) {
    return;
  }
  const auto &children = std::as_const(*item).getContainerItems();
  for (const auto &child : children) {
    clearItemTreeTopDown(child.get(), target_ids, depth + 1, items_cleared,
                         tile_mutated);
  }
}

[[nodiscard]] bool tileHasAnyClearableTarget(
    const Domain::Tile &tile,
    const Core::FlatHashSet<uint64_t> &target_ids) noexcept {
  ClearablePropertiesSummary scratch{};
  bool has_clearable = false;
  inspectItemTree(tile.getGround(), target_ids, 0, scratch, has_clearable);
  if (has_clearable) {
    return true;
  }
  for (const auto &item : tile.getItems()) {
    inspectItemTree(item.get(), target_ids, 0, scratch, has_clearable);
    if (has_clearable) {
      return true;
    }
  }
  return false;
}

} // namespace

bool hasClearableItemProperties(const Domain::Item &item) noexcept {
  if (item.getActionId() != 0 || item.getUniqueId() != 0) {
    return true;
  }
  if (!item.hasExtendedAttributes()) {
    return false;
  }
  if (!item.getText().empty() || !item.getDescription().empty() ||
      item.isContainer()) {
    return true;
  }
  return std::ranges::any_of(
      kClearedGenericAttrKeys, [&item](std::string_view key) noexcept {
        return item.hasGenericAttribute(key);
      });
}

ClearablePropertiesSummary inspectClearableItemProperties(
    const Domain::ChunkedMap &map,
    std::span<const std::pair<Domain::Position, uint64_t>> targets) noexcept {
  ClearablePropertiesSummary summary{};
  if (targets.empty()) {
    return summary;
  }

  const std::vector<TileTargetGroup> grouped = groupTargetsByTile(targets);
  for (const TileTargetGroup &group : grouped) {
    const Domain::Tile *tile = map.getTile(group.pos);
    if (!tile) {
      continue;
    }
    bool tile_has_clearable = false;
    inspectItemTree(tile->getGround(), group.entity_ids, 0, summary,
                    tile_has_clearable);
    for (const auto &item : tile->getItems()) {
      inspectItemTree(item.get(), group.entity_ids, 0, summary,
                      tile_has_clearable);
    }
    if (tile_has_clearable) {
      ++summary.affected_tiles;
    }
  }
  return summary;
}

ItemPropertyClearResult clearSingleItemProperties(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, uint64_t entity_instance_id) {
  ItemPropertyClearResult result{};
  if (entity_instance_id == 0) {
    return result;
  }

  Domain::Tile *tile = map.getTile(pos);
  Domain::Item *item =
      tile ? findItemOnTile(*tile, entity_instance_id) : nullptr;
  if (!tile || !item || !hasClearableItemProperties(*item)) {
    return result;
  }

  if (history) {
    history->beginOperation("Clear Item Properties",
                            Domain::History::ActionType::Properties, nullptr);
    history->recordTileBefore(pos, tile);
  }

  clearItemPropertiesInPlace(*item);
  tile->markDirty();
  map.markChanged();

  if (history) {
    history->endOperation(&map, nullptr);
  }

  result.items_cleared = 1;
  result.mutated_positions.push_back(pos);
  return result;
}

ItemPropertyClearResult clearBatchItemProperties(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    std::span<const std::pair<Domain::Position, uint64_t>> targets,
    std::string_view operation_label) {
  ItemPropertyClearResult result{};
  if (targets.empty()) {
    return result;
  }

  std::vector<TileTargetGroup> grouped = groupTargetsByTile(targets);
  std::vector<TileTargetGroup> work_list;
  work_list.reserve(grouped.size());
  for (TileTargetGroup &group : grouped) {
    const Domain::Tile *tile = map.getTile(group.pos);
    if (tile && tileHasAnyClearableTarget(*tile, group.entity_ids)) {
      work_list.push_back(std::move(group));
    }
  }

  if (work_list.empty()) {
    return result;
  }

  const std::string_view label =
      operation_label.empty()
          ? std::string_view("Clear Group Item Properties")
          : operation_label;
  if (history) {
    history->beginOperation(std::string(label),
                            Domain::History::ActionType::Properties, nullptr);
    history->reserveTiles(work_list.size());
  }

  result.mutated_positions.reserve(work_list.size());

  for (const TileTargetGroup &work : work_list) {
    Domain::Tile *tile = map.getTile(work.pos);
    if (!tile) {
      continue;
    }
    if (history) {
      history->recordTileBefore(work.pos, tile);
    }

    bool tile_mutated = false;
    clearItemTreeTopDown(tile->getGround(), work.entity_ids, 0,
                         result.items_cleared, tile_mutated);
    for (const auto &item : tile->getItems()) {
      clearItemTreeTopDown(item.get(), work.entity_ids, 0, result.items_cleared,
                           tile_mutated);
    }

    if (tile_mutated) {
      tile->markDirty();
      result.mutated_positions.push_back(work.pos);
    }
  }

  if (result.items_cleared > 0) {
    map.markChanged();
    if (history) {
      history->endOperation(&map, nullptr);
    }
  } else if (history) {
    history->cancelOperation();
  }

  return result;
}

} // namespace MapEditor::Services::Map
