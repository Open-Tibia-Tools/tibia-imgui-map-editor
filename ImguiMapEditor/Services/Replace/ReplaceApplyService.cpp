#include "Services/Replace/ReplaceApplyService.h"

#include "Core/BrushId.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FluidColorMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Services/ItemFactory.h"
#include "Services/Replace/ReplacePlanService.h"
#include "Services/Selection/SelectionActions.h"
#include "Services/Selection/SelectionService.h"
#include "Utils/PositionUtils.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace MapEditor::Services::Replace {

using Domain::Item;
using Domain::ItemType;
using Domain::Position;
using Domain::Tile;
using Domain::Replace::ItemLocationKind;
using Domain::Replace::PlannedItemOp;
using Domain::Replace::PlannedItemTarget;
using Domain::Replace::PlannedOpKind;
using Domain::Replace::PlannedTileOps;
using Domain::Replace::ReplaceApplyResult;
using Domain::Replace::ReplaceApplyStatus;
using Domain::Replace::ReplacePlan;
using Domain::Selection::SelectionEntry;

namespace {

struct TileSelectionSnapshot {
  bool had_selection = false;
  bool creature_selected = false;
  bool spawn_selected = false;
  bool ground_selected_zero_id = false;
  std::unordered_set<uint64_t> selected_item_ids;
};

[[nodiscard]] bool supportsItemSubtype(const ItemType *type) noexcept {
  return type != nullptr &&
         (type->isStackable() || type->isFluidContainer() || type->isSplash());
}

[[nodiscard]] int itemStackTierRank(const ItemType *type) noexcept {
  const auto tier = Domain::getItemStackTier(type);
  if (tier.onBottom && !tier.onTop) return static_cast<int>(tier.order);
  if (tier.onTop) return 1000;
  return 500;
}

[[nodiscard]] TileSelectionSnapshot
captureTileSelection(const Services::Selection::SelectionService &selection,
                     const Position &pos, const Tile &tile) {
  TileSelectionSnapshot snap;
  if (!selection.hasSelectionAt(pos)) return snap;
  snap.had_selection = true;
  snap.creature_selected = selection.isCreatureSelected(pos);
  snap.spawn_selected = selection.isSpawnSelected(pos);

  if (selection.isGroundSelected(pos)) {
    if (const Item *ground = tile.getGround()) {
      if (const uint64_t id = ground->getInstanceId(); id != 0ULL) {
        snap.selected_item_ids.insert(id);
      } else {
        snap.ground_selected_zero_id = true;
      }
    }
  }
  const auto &items = tile.getItems();
  for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
    if (items[i] && selection.isItemSelected(pos, i)) {
      if (const uint64_t id = items[i]->getInstanceId(); id != 0ULL) {
        snap.selected_item_ids.insert(id);
      }
    }
  }
  return snap;
}

void reconcileTileSelection(Services::Selection::SelectionService &selection,
                            const Position &pos, const Tile *tile,
                            const TileSelectionSnapshot &snap) {
  if (!snap.had_selection) return;
  selection.removeAllAt(pos);
  if (!tile) return;

  if (const Item *ground = tile->getGround()) {
    const uint64_t id = ground->getInstanceId();
    if ((id != 0ULL && snap.selected_item_ids.contains(id)) ||
        (id == 0ULL && snap.ground_selected_zero_id)) {
      selection.addEntity(SelectionEntry::forGround(pos, ground->getServerId()));
    }
  }
  const auto &items = tile->getItems();
  for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
    if (const Item *item = items[i].get();
        item && item->getInstanceId() != 0ULL &&
        snap.selected_item_ids.contains(item->getInstanceId())) {
      selection.addEntity(SelectionEntry::forItem(pos, i, item->getServerId()));
    }
  }
  if (snap.creature_selected && tile->hasCreature()) {
    selection.addEntity(SelectionEntry::forCreature(pos));
  }
  if (snap.spawn_selected && tile->hasSpawn()) {
    selection.addEntity(SelectionEntry::forSpawn(pos));
  }
}

[[nodiscard]] Item *findItemByInstanceRecursive(Item &root,
                                                uint64_t instance_id) noexcept {
  if (root.getInstanceId() == instance_id) return &root;
  if (!root.isContainer()) return nullptr;
  std::vector<Item *> stack{&root};
  while (!stack.empty()) {
    Item *curr = stack.back();
    stack.pop_back();
    for (auto &child : curr->getContainerItems()) {
      if (!child) continue;
      if (child->getInstanceId() == instance_id) return child.get();
      if (child->isContainer()) stack.push_back(child.get());
    }
  }
  return nullptr;
}

[[nodiscard]] Item *walkContainerPath(Item *root,
                                      const std::vector<uint32_t> &path) noexcept {
  Item *curr = root;
  for (const uint32_t idx : path) {
    if (!curr || !curr->isContainer()) return nullptr;
    auto &children = curr->getContainerItems();
    if (idx >= children.size() || !children[idx]) return nullptr;
    curr = children[idx].get();
  }
  return curr;
}

[[nodiscard]] Item *locateTargetItem(Tile &tile,
                                     const PlannedItemTarget &loc) noexcept {
  const uint64_t wanted = loc.entity_instance_id;
  if (loc.kind == ItemLocationKind::Ground) {
    Item *g = tile.getGround();
    return (g && (wanted == 0ULL || g->getInstanceId() == wanted)) ? g : nullptr;
  }
  if (loc.kind == ItemLocationKind::Stack) {
    if (Item *d = tile.getItem(loc.stack_index);
        d && (wanted == 0ULL || d->getInstanceId() == wanted)) {
      return d;
    }
    if (wanted != 0ULL) {
      for (size_t i = 0; i < tile.getItemCount(); ++i) {
        if (Item *it = tile.getItem(i); it && it->getInstanceId() == wanted) return it;
      }
    }
    return nullptr;
  }

  Item *root = (loc.stack_index == ReplacePlanService::kGroundContainerSentinel)
                   ? tile.getGround()
                   : tile.getItem(loc.stack_index);
  if (Item *d = walkContainerPath(root, loc.container_path);
      d && (wanted == 0ULL || d->getInstanceId() == wanted)) {
    return d;
  }
  if (wanted != 0ULL) {
    if (Item *g = tile.getGround()) {
      if (Item *found = findItemByInstanceRecursive(*g, wanted)) return found;
    }
    for (size_t i = 0; i < tile.getItemCount(); ++i) {
      if (Item *it = tile.getItem(i)) {
        if (Item *found = findItemByInstanceRecursive(*it, wanted)) return found;
      }
    }
  }
  return nullptr;
}

void stableResortTileItems(Tile &tile) {
  const size_t count = tile.getItemCount();
  if (count < 2u) return;
  std::vector<std::pair<std::unique_ptr<Item>, uint64_t>> extracted;
  extracted.reserve(count);
  for (size_t i = count; i > 0u; --i) {
    auto item = tile.removeItem(i - 1u);
    const uint64_t saved_id = item ? item->getInstanceId() : 0ULL;
    extracted.emplace_back(std::move(item), saved_id);
  }
  std::reverse(extracted.begin(), extracted.end());
  std::stable_sort(extracted.begin(), extracted.end(),
                   [](const auto &a, const auto &b) {
                     return itemStackTierRank(a.first ? a.first->getType() : nullptr) <
                            itemStackTierRank(b.first ? b.first->getType() : nullptr);
                   });
  for (auto &[item, saved_id] : extracted) {
    if (!item) continue;
    Item *raw = item.get();
    tile.addItemDirect(std::move(item));
    if (saved_id != 0ULL) raw->setInstanceId(saved_id);
  }
}

size_t removeFromContainerTree(Item &root,
                               const std::unordered_set<uint64_t> &remove_ids) {
  if (!root.isContainer() || remove_ids.empty()) return 0u;
  size_t removed = 0u;
  std::vector<Item *> stack{&root};
  while (!stack.empty()) {
    Item *curr = stack.back();
    stack.pop_back();
    auto &children = curr->getContainerItems();
    for (auto it = children.begin(); it != children.end();) {
      if (*it && (*it)->getInstanceId() != 0ULL &&
          remove_ids.contains((*it)->getInstanceId())) {
        it = children.erase(it);
        ++removed;
      } else {
        if (*it && (*it)->isContainer()) stack.push_back(it->get());
        ++it;
      }
    }
  }
  return removed;
}

bool removeZeroIdContainerChild(Tile &tile, const PlannedItemTarget &loc) {
  if (loc.container_path.empty()) return false;
  Item *parent = (loc.stack_index == ReplacePlanService::kGroundContainerSentinel)
                     ? tile.getGround()
                     : tile.getItem(loc.stack_index);
  for (size_t i = 0; i + 1u < loc.container_path.size(); ++i) {
    if (!parent || !parent->isContainer()) return false;
    auto &children = parent->getContainerItems();
    if (loc.container_path[i] >= children.size() || !children[loc.container_path[i]]) {
      return false;
    }
    parent = children[loc.container_path[i]].get();
  }
  if (!parent || !parent->isContainer()) return false;
  auto &children = parent->getContainerItems();
  if (loc.container_path.back() >= children.size()) return false;
  children.erase(children.begin() + static_cast<ptrdiff_t>(loc.container_path.back()));
  return true;
}

void applyTileOps(const ReplaceApplyContext &ctx, const PlannedTileOps &entry,
                  Tile &tile, ReplaceApplyResult &result) {
  TileSelectionSnapshot sel_snap;
  if (ctx.selection != nullptr) {
    sel_snap = captureTileSelection(*ctx.selection, entry.pos, tile);
  }

  const ReplaceApplyService::TileApplyOutcome outcome =
      ReplaceApplyService::applyPlannedOpsToTile(tile, entry, *ctx.item_store,
                                                 ctx.history);
  result.replaced_count += outcome.replaced_count;
  result.added_count += outcome.added_count;
  result.removed_count += outcome.removed_count;

  if (outcome.mutated) {
    tile.markDirty();
    result.mutated_positions.push_back(entry.pos);
    ++result.affected_tiles;
    if (ctx.selection != nullptr && sel_snap.had_selection) {
      reconcileTileSelection(*ctx.selection, entry.pos, &tile, sel_snap);
    }
  }
}

} // namespace

ReplaceApplyService::TileApplyOutcome
ReplaceApplyService::applyPlannedOpsToTile(
    Tile &tile, const PlannedTileOps &entry,
    const Domain::ItemDefinitionStore &item_store,
    Domain::History::HistoryManager *history) {
  TileApplyOutcome outcome;
  const auto ensureRecorded = [&]() {
    if (!outcome.mutated) {
      if (history != nullptr) history->recordTileBefore(entry.pos, &tile);
      outcome.mutated = true;
    }
  };

  // === Phase 1: Replace ===
  struct PromotedStackRef {
    uint64_t instance_id = 0ULL;
    size_t fallback_index = 0u;
  };
  bool migrate_ground_to_stack = false;
  bool needs_stack_resort = false;
  std::vector<PromotedStackRef> promoted_to_ground;

  for (const PlannedItemOp &op : entry.ops) {
    if (op.kind != PlannedOpKind::Replace || op.target_id == 0u) continue;
    Item *item = locateTargetItem(tile, op.location);
    if (!item) continue;

    ensureRecorded();
    const uint32_t old_id = item->getServerId();
    const ItemType *old_type =
        item->getType() ? item->getType() : item_store.getItemTypeByServerId(old_id);
    const ItemType *new_type = item_store.getItemTypeByServerId(op.target_id);

    item->setServerId(op.target_id);
    item->setType(new_type);
    item->setClientId(new_type ? new_type->client_id : 0u);
    if (op.target_id != old_id) {
      item->setOwnerBrushId(Core::InvalidBrushId);
      if (op.location.kind == ItemLocationKind::Ground) {
        tile.setGroundBrushId(Core::InvalidBrushId);
      }
    }
    if (item->isContainer() && (!new_type || !new_type->isContainer())) {
      item->clearContainerItems();
    }
    if (supportsItemSubtype(old_type) != supportsItemSubtype(new_type)) {
      if (new_type && new_type->isFluidContainer()) item->setCount(Domain::LIQUID_NONE);
      else if (new_type && new_type->isSplash()) item->setCount(Domain::LIQUID_WATER);
      else item->setCount(1u);
    }

    if (op.location.kind == ItemLocationKind::Ground) {
      if (new_type && !new_type->isGround()) migrate_ground_to_stack = true;
    } else if (op.location.kind == ItemLocationKind::Stack) {
      if (new_type && new_type->isGround()) {
        promoted_to_ground.push_back(PromotedStackRef{
            .instance_id = item->getInstanceId(),
            .fallback_index = op.location.stack_index,
        });
      } else if (Domain::getItemStackTier(old_type) != Domain::getItemStackTier(new_type)) {
        needs_stack_resort = true;
      }
    }
    ++outcome.replaced_count;
  }

  std::unique_ptr<Item> migrated_ground;
  if (migrate_ground_to_stack) {
    migrated_ground = tile.removeGround();
  }
  if (!promoted_to_ground.empty()) {
    std::vector<size_t> resolved_indices;
    resolved_indices.reserve(promoted_to_ground.size());
    std::optional<size_t> winner_idx;
    for (const PromotedStackRef &ref : promoted_to_ground) {
      std::optional<size_t> found_idx;
      if (ref.instance_id != 0ULL) {
        for (size_t i = 0; i < tile.getItemCount(); ++i) {
          if (const Item *it = tile.getItem(i);
              it && it->getInstanceId() == ref.instance_id) {
            found_idx = i;
            break;
          }
        }
      } else if (ref.fallback_index < tile.getItemCount()) {
        found_idx = ref.fallback_index;
      }
      if (found_idx) {
        resolved_indices.push_back(*found_idx);
        winner_idx = *found_idx;
      }
    }
    std::sort(resolved_indices.begin(), resolved_indices.end(), std::greater<size_t>{});
    resolved_indices.erase(
        std::unique(resolved_indices.begin(), resolved_indices.end()),
        resolved_indices.end());

    std::unique_ptr<Item> winner_ground;
    for (const size_t idx : resolved_indices) {
      auto removed = tile.removeItem(idx);
      if (winner_idx && idx == *winner_idx && removed) {
        winner_ground = std::move(removed);
      }
    }
    if (winner_ground) {
      const uint64_t saved_id = winner_ground->getInstanceId();
      tile.setGround(std::move(winner_ground));
      if (saved_id != 0ULL && tile.getGround()) {
        tile.getGround()->setInstanceId(saved_id);
      }
    }
  }
  if (migrated_ground) {
    const uint64_t saved_id = migrated_ground->getInstanceId();
    Item *raw = migrated_ground.get();
    tile.addStackedItem(std::move(migrated_ground));
    if (saved_id != 0ULL) raw->setInstanceId(saved_id);
    needs_stack_resort = true;
  }
  if (needs_stack_resort) stableResortTileItems(tile);

  // === Phase 2: AddToTile ===
  for (const PlannedItemOp &op : entry.ops) {
    if (op.kind != PlannedOpKind::AddToTile || op.target_id == 0u) continue;
    ensureRecorded();
    const ItemType *new_type = item_store.getItemTypeByServerId(op.target_id);
    tile.addItem(Services::ItemFactory::create(op.target_id, new_type, {}));
    ++outcome.added_count;
  }

  // === Phase 3: Remove ===
  std::unordered_set<uint64_t> remove_ids;
  bool remove_zero_ground = false;
  std::vector<uint32_t> remove_zero_stack;
  std::vector<PlannedItemTarget> remove_zero_children;
  for (const PlannedItemOp &op : entry.ops) {
    if (op.kind != PlannedOpKind::Remove) continue;
    if (op.location.entity_instance_id != 0ULL) {
      remove_ids.insert(op.location.entity_instance_id);
    } else if (op.location.kind == ItemLocationKind::Ground) {
      remove_zero_ground = true;
    } else if (op.location.kind == ItemLocationKind::Stack) {
      remove_zero_stack.push_back(op.location.stack_index);
    } else {
      remove_zero_children.push_back(op.location);
    }
  }

  if (const Item *g = tile.getGround()) {
    const uint64_t gid = g->getInstanceId();
    if ((gid != 0ULL && remove_ids.contains(gid)) || (gid == 0ULL && remove_zero_ground)) {
      ensureRecorded();
      tile.removeGround();
      ++outcome.removed_count;
    }
  }
  if (!remove_ids.empty()) {
    const bool any_stack = std::any_of(
        tile.getItems().begin(), tile.getItems().end(),
        [&remove_ids](const auto &it) {
          return it && it->getInstanceId() != 0ULL &&
                 remove_ids.contains(it->getInstanceId());
        });
    if (any_stack) {
      ensureRecorded();
      outcome.removed_count += tile.removeItemsIf([&remove_ids](const Item *it) {
        return it && it->getInstanceId() != 0ULL &&
               remove_ids.contains(it->getInstanceId());
      });
    }
    if (Item *g = tile.getGround(); g && g->isContainer()) {
      const bool has_match = std::any_of(
          remove_ids.begin(), remove_ids.end(),
          [g](uint64_t rid) { return findItemByInstanceRecursive(*g, rid) != nullptr; });
      if (has_match) {
        ensureRecorded();
        outcome.removed_count += removeFromContainerTree(*g, remove_ids);
      }
    }
    for (size_t i = 0; i < tile.getItemCount(); ++i) {
      Item *it = tile.getItem(i);
      if (!it || !it->isContainer()) continue;
      const bool has_match = std::any_of(
          remove_ids.begin(), remove_ids.end(),
          [it](uint64_t rid) { return findItemByInstanceRecursive(*it, rid) != nullptr; });
      if (has_match) {
        ensureRecorded();
        outcome.removed_count += removeFromContainerTree(*it, remove_ids);
      }
    }
  }
  if (!remove_zero_stack.empty()) {
    std::sort(remove_zero_stack.begin(), remove_zero_stack.end(), std::greater<uint32_t>{});
    remove_zero_stack.erase(
        std::unique(remove_zero_stack.begin(), remove_zero_stack.end()),
        remove_zero_stack.end());
    for (const uint32_t idx : remove_zero_stack) {
      if (idx < tile.getItemCount()) {
        ensureRecorded();
        tile.removeItem(idx);
        ++outcome.removed_count;
      }
    }
  }
  if (!remove_zero_children.empty()) {
    std::sort(remove_zero_children.begin(), remove_zero_children.end(),
              [](const PlannedItemTarget &a, const PlannedItemTarget &b) {
                return a.container_path.size() != b.container_path.size()
                           ? a.container_path.size() > b.container_path.size()
                           : a.container_path > b.container_path;
              });
    for (const auto &loc : remove_zero_children) {
      ensureRecorded();
      if (removeZeroIdContainerChild(tile, loc)) ++outcome.removed_count;
    }
  }

  return outcome;
}

ReplaceApplyResult ReplaceApplyService::apply(const ReplaceApplyContext &ctx,
                                              const ReplacePlan &plan) {
  ReplaceApplyResult result;
  if (ctx.map == nullptr || ctx.item_store == nullptr) {
    result.status = ReplaceApplyStatus::InvalidContext;
    result.error = "ReplaceApplyService requires valid map and item_store.";
    return result;
  }
  if (static_cast<uint64_t>(ctx.map->getRevision()) != plan.map_revision) {
    result.status = ReplaceApplyStatus::StalePlan;
    result.error = "Map revision changed since the replacement plan was computed.";
    return result;
  }
  if (ctx.expected_map_mutation_epoch.has_value() &&
      *ctx.expected_map_mutation_epoch != plan.map_mutation_epoch) {
    result.status = ReplaceApplyStatus::StalePlan;
    result.error = "Map mutation epoch changed since the replacement plan was computed.";
    return result;
  }
  if (plan.tile_ops.empty()) {
    result.status = ReplaceApplyStatus::EmptyPlan;
    return result;
  }

  if (ctx.history != nullptr) {
    ctx.history->beginOperation("Replace Items",
                                Domain::History::ActionType::Other, ctx.selection);
    ctx.history->reserveTiles(plan.tile_ops.size());
  }

  std::optional<Services::Selection::SelectionService::BatchScope> sel_batch;
  if (ctx.selection != nullptr) sel_batch.emplace(*ctx.selection);

  result.mutated_positions.reserve(plan.tile_ops.size());
  for (const PlannedTileOps &entry : plan.tile_ops) {
    if (entry.ops.empty()) continue;
    if (Tile *tile = ctx.map->getTile(entry.pos)) {
      applyTileOps(ctx, entry, *tile, result);
    }
  }

  if (result.mutated_positions.empty()) {
    sel_batch.reset();
    if (ctx.history != nullptr) ctx.history->cancelOperation();
    result.status = ReplaceApplyStatus::EmptyPlan;
    return result;
  }

  // P10 Opt-in post_borderize inside the same single HistoryManager operation.
  if (ctx.options.post_borderize && ctx.brush_registry != nullptr) {
    if (result.mutated_positions.size() <= ctx.options.max_post_borderize_tiles) {
      std::unordered_map<Position, TileSelectionSnapshot> pre_border_sel;
      if (ctx.selection != nullptr && !ctx.selection->isEmpty()) {
        for (const Position &pos :
             Utils::expandNeighborhoodInBounds(*ctx.map, result.mutated_positions)) {
          if (ctx.selection->hasSelectionAt(pos)) {
            if (const Tile *t = ctx.map->getTile(pos)) {
              pre_border_sel.emplace(pos, captureTileSelection(*ctx.selection, pos, *t));
            }
          }
        }
      }

      std::vector<Position> borderized;
      Services::Selection::SelectionActions::borderizeTiles(
          *ctx.map, *ctx.brush_registry, result.mutated_positions, &borderized,
          Services::Selection::BorderizeOptions{
              .expand_neighbors = true,
              .align_structures = true,
              .borderize_ground = true,
          },
          nullptr, ctx.history);

      if (ctx.selection != nullptr && !pre_border_sel.empty()) {
        for (const Position &pos : borderized) {
          if (const auto it = pre_border_sel.find(pos); it != pre_border_sel.end()) {
            reconcileTileSelection(*ctx.selection, pos, ctx.map->getTile(pos), it->second);
          }
        }
      }
      if (!borderized.empty()) {
        result.mutated_positions.insert(result.mutated_positions.end(),
                                        borderized.begin(), borderized.end());
        result.mutated_positions =
            Utils::dedupeAndSortPositions(std::move(result.mutated_positions));
        result.affected_tiles = result.mutated_positions.size();
      }
      result.post_borderize_applied = true;
    } else {
      result.post_borderize_skipped_limit = true;
    }
  }

  sel_batch.reset();
  ctx.map->markChanged();
  if (ctx.history != nullptr) ctx.history->endOperation(ctx.map, ctx.selection);
  result.status = ReplaceApplyStatus::Ok;
  return result;
}

} // namespace MapEditor::Services::Replace
