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
#include "Services/Replace/ReplaceTileHelpers.h"
#include "Services/Selection/SelectionActions.h"
#include "Services/Selection/SelectionService.h"
#include "Utils/PositionUtils.h"

#include <algorithm>
#include <cstdint>
#include <functional>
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
using Domain::Selection::SelectionEntry;
using namespace Domain::Replace;

namespace {

struct TileSelectionSnapshot {
  bool had_selection = false;
  bool creature_selected = false;
  bool spawn_selected = false;
  bool ground_selected_zero_id = false;
  std::unordered_set<uint64_t> selected_item_ids;
};

enum class SubtypeDomain : uint8_t {
  None = 0,
  Stackable = 1,
  FluidContainer = 2,
  Splash = 3,
};

[[nodiscard]] SubtypeDomain subtypeDomain(const ItemType *type) noexcept {
  if (type == nullptr) {
    return SubtypeDomain::None;
  }
  if (type->isStackable()) {
    return SubtypeDomain::Stackable;
  }
  if (type->isFluidContainer()) {
    return SubtypeDomain::FluidContainer;
  }
  if (type->isSplash()) {
    return SubtypeDomain::Splash;
  }
  return SubtypeDomain::None;
}

[[nodiscard]] TileSelectionSnapshot
captureTileSelection(const Services::Selection::SelectionService &selection,
                     const Position &pos, const Tile &tile) {
  TileSelectionSnapshot snap;
  if (!selection.hasSelectionAt(pos)) {
    return snap;
  }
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
  if (!snap.had_selection) {
    return;
  }
  selection.removeAllAt(pos);
  if (!tile) {
    return;
  }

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
        item != nullptr && item->getInstanceId() != 0ULL &&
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

void migrateGroundAndResortTile(Tile &tile, bool migrate_ground_to_stack,
                                const std::vector<uint64_t> &promoted_to_ground,
                                bool needs_stack_resort) {
  std::unique_ptr<Item> migrated_ground;
  if (migrate_ground_to_stack) {
    migrated_ground = tile.removeGround();
  }

  if (!promoted_to_ground.empty()) {
    std::vector<size_t> resolved_indices;
    resolved_indices.reserve(promoted_to_ground.size());
    std::optional<size_t> winner_idx;
    for (const uint64_t promoted_id : promoted_to_ground) {
      for (size_t i = 0; i < tile.getItemCount(); ++i) {
        if (const Item *it = tile.getItem(i);
            it != nullptr && it->getInstanceId() == promoted_id) {
          resolved_indices.push_back(i);
          winner_idx = i;
          break;
        }
      }
    }
    std::sort(resolved_indices.begin(), resolved_indices.end(),
              std::greater<size_t>{});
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
      if (saved_id != 0ULL && tile.getGround() != nullptr) {
        tile.getGround()->setInstanceId(saved_id);
      }
    }
  }

  if (migrated_ground) {
    const uint64_t saved_id = migrated_ground->getInstanceId();
    Item *raw = migrated_ground.get();
    tile.addStackedItem(std::move(migrated_ground));
    if (saved_id != 0ULL) {
      raw->setInstanceId(saved_id);
    }
    needs_stack_resort = true;
  }

  if (needs_stack_resort) {
    Detail::stableResortTileItems(tile);
  }
}

template <typename EnsureRecordedFn>
void applyPhase1Replace(Tile &tile, const PlannedTileOps &entry,
                        const Domain::ItemDefinitionStore &item_store,
                        const Detail::ScopedTempZeroIds &temp_zero_ids,
                        EnsureRecordedFn &&ensure_recorded,
                        ReplaceApplyService::TileApplyOutcome &outcome) {
  bool migrate_ground_to_stack = false;
  bool needs_stack_resort = false;
  std::vector<uint64_t> promoted_to_ground;

  for (size_t op_idx = 0; op_idx < entry.ops.size(); ++op_idx) {
    const PlannedItemOp &op = entry.ops[op_idx];
    if (op.kind != PlannedOpKind::Replace || op.target_id == 0u) {
      continue;
    }
    const uint64_t eff_id = temp_zero_ids.effectiveId(op_idx, op);
    if (eff_id == 0ULL) {
      continue;
    }
    PlannedItemTarget target = op.location;
    target.entity_instance_id = eff_id;
    Item *item = Detail::locateTargetItem(tile, target);
    if (item == nullptr) {
      continue;
    }

    ensure_recorded();
    const uint32_t old_id = item->getServerId();
    const ItemType *old_type =
        item->getType() ? item->getType()
                        : item_store.getItemTypeByServerId(old_id);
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

    const SubtypeDomain old_domain = subtypeDomain(old_type);
    const SubtypeDomain new_domain = subtypeDomain(new_type);
    if (old_domain != new_domain) {
      if (new_domain == SubtypeDomain::FluidContainer) {
        item->setCount(Domain::LIQUID_NONE);
      } else if (new_domain == SubtypeDomain::Splash) {
        item->setCount(Domain::LIQUID_WATER);
      } else {
        item->setCount(1u);
      }
    }
    if (op.target_id != old_id) {
      if (new_type && new_type->hasCharges()) {
        if (!old_type || !old_type->hasCharges()) {
          const uint16_t default_chg = static_cast<uint16_t>(
              std::min<uint32_t>(new_type->charges, 0xFFFFu));
          item->setCharges(default_chg);
          if (default_chg > 0u) {
            item->setSubtype(default_chg);
          }
        }
      } else if (item->getCharges() > 0u) {
        item->setCharges(0u);
      }
    }

    if (op.location.kind == ItemLocationKind::Ground) {
      if (new_type && !new_type->isGround()) {
        migrate_ground_to_stack = true;
      }
    } else if (op.location.kind == ItemLocationKind::Stack) {
      if (new_type && new_type->isGround()) {
        promoted_to_ground.push_back(eff_id);
      } else if (Domain::getItemStackTier(old_type) !=
                 Domain::getItemStackTier(new_type)) {
        needs_stack_resort = true;
      }
    }
    ++outcome.replaced_count;
  }

  migrateGroundAndResortTile(tile, migrate_ground_to_stack, promoted_to_ground,
                             needs_stack_resort);
}

template <typename EnsureRecordedFn>
void applyPhase2Add(Tile &tile, const PlannedTileOps &entry,
                    const Domain::ItemDefinitionStore &item_store,
                    EnsureRecordedFn &&ensure_recorded,
                    ReplaceApplyService::TileApplyOutcome &outcome) {
  for (const PlannedItemOp &op : entry.ops) {
    if (op.kind != PlannedOpKind::AddToTile || op.target_id == 0u) {
      continue;
    }
    const ItemType *new_type = item_store.getItemTypeByServerId(op.target_id);
    if (new_type != nullptr && new_type->isGround()) {
      continue;
    }
    ensure_recorded();
    tile.addStackedItem(
        Services::ItemFactory::create(op.target_id, new_type, {}));
    ++outcome.added_count;
  }
}

template <typename EnsureRecordedFn>
void applyPhase3Remove(Tile &tile, const PlannedTileOps &entry,
                       const Detail::ScopedTempZeroIds &temp_zero_ids,
                       EnsureRecordedFn &&ensure_recorded,
                       ReplaceApplyService::TileApplyOutcome &outcome) {
  std::unordered_set<uint64_t> remove_ids;
  for (size_t op_idx = 0; op_idx < entry.ops.size(); ++op_idx) {
    const PlannedItemOp &op = entry.ops[op_idx];
    if (op.kind != PlannedOpKind::Remove) {
      continue;
    }
    if (const uint64_t eff_id = temp_zero_ids.effectiveId(op_idx, op);
        eff_id != 0ULL) {
      remove_ids.insert(eff_id);
    }
  }
  if (remove_ids.empty()) {
    return;
  }

  if (const Item *g = tile.getGround()) {
    const uint64_t gid = g->getInstanceId();
    if (gid != 0ULL && remove_ids.contains(gid)) {
      ensure_recorded();
      tile.removeGround();
      ++outcome.removed_count;
    }
  }

  const bool any_stack = std::any_of(
      tile.getItems().begin(), tile.getItems().end(),
      [&remove_ids](const auto &it) {
        return it && it->getInstanceId() != 0ULL &&
               remove_ids.contains(it->getInstanceId());
      });
  if (any_stack) {
    ensure_recorded();
    outcome.removed_count += tile.removeItemsIf([&remove_ids](const Item *it) {
      return it != nullptr && it->getInstanceId() != 0ULL &&
             remove_ids.contains(it->getInstanceId());
    });
  }

  std::vector<Item *> dfs_stack;
  if (Item *g = tile.getGround(); g != nullptr && g->isContainer()) {
    outcome.removed_count += Detail::removeFromContainerTree(
        *g, remove_ids, dfs_stack, ensure_recorded);
  }
  for (size_t i = 0; i < tile.getItemCount(); ++i) {
    Item *it = tile.getItem(i);
    if (it != nullptr && it->isContainer()) {
      outcome.removed_count += Detail::removeFromContainerTree(
          *it, remove_ids, dfs_stack, ensure_recorded);
    }
  }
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
  Detail::ScopedTempZeroIds temp_zero_ids(tile, entry);

  const auto ensure_recorded = [&]() {
    if (!outcome.mutated) {
      if (history != nullptr) {
        temp_zero_ids.suspendForHistorySnapshot();
        history->recordTileBefore(entry.pos, &tile);
        temp_zero_ids.resumeAndDetachSnapshotRefs();
      }
      outcome.mutated = true;
    }
  };

  applyPhase1Replace(tile, entry, item_store, temp_zero_ids, ensure_recorded,
                     outcome);
  applyPhase2Add(tile, entry, item_store, ensure_recorded, outcome);
  applyPhase3Remove(tile, entry, temp_zero_ids, ensure_recorded, outcome);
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
    result.error =
        "Map revision changed since the replacement plan was computed.";
    return result;
  }
  if (ctx.expected_map_mutation_epoch.has_value() &&
      *ctx.expected_map_mutation_epoch != plan.map_mutation_epoch) {
    result.status = ReplaceApplyStatus::StalePlan;
    result.error =
        "Map mutation epoch changed since the replacement plan was computed.";
    return result;
  }
  if (plan.tile_ops.empty()) {
    result.status = ReplaceApplyStatus::EmptyPlan;
    return result;
  }

  if (ctx.history != nullptr) {
    ctx.history->beginOperation("Replace Items",
                                Domain::History::ActionType::Other,
                                ctx.selection);
    ctx.history->reserveTiles(plan.tile_ops.size());
  }

  std::optional<Services::Selection::SelectionService::BatchScope> sel_batch;
  if (ctx.selection != nullptr) {
    sel_batch.emplace(*ctx.selection);
  }

  result.mutated_positions.reserve(plan.tile_ops.size());
  for (const PlannedTileOps &entry : plan.tile_ops) {
    if (entry.ops.empty()) {
      continue;
    }
    if (Tile *tile = ctx.map->getTile(entry.pos)) {
      applyTileOps(ctx, entry, *tile, result);
    }
  }

  if (result.mutated_positions.empty()) {
    sel_batch.reset();
    if (ctx.history != nullptr) {
      ctx.history->cancelOperation();
    }
    result.status = ReplaceApplyStatus::EmptyPlan;
    return result;
  }

  // Opt-in post_borderize inside the same single HistoryManager operation.
  if (ctx.options.post_borderize && ctx.brush_registry != nullptr) {
    if (result.mutated_positions.size() <=
        ctx.options.max_post_borderize_tiles) {
      std::unordered_map<Position, TileSelectionSnapshot> pre_border_sel;
      if (ctx.selection != nullptr && !ctx.selection->isEmpty()) {
        for (const Position &pos : Utils::expandNeighborhoodInBounds(
                 *ctx.map, result.mutated_positions)) {
          if (ctx.selection->hasSelectionAt(pos)) {
            if (const Tile *t = ctx.map->getTile(pos)) {
              pre_border_sel.emplace(
                  pos, captureTileSelection(*ctx.selection, pos, *t));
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
          if (const auto it = pre_border_sel.find(pos);
              it != pre_border_sel.end()) {
            reconcileTileSelection(*ctx.selection, pos, ctx.map->getTile(pos),
                                   it->second);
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
  if (ctx.history != nullptr) {
    ctx.history->endOperation(ctx.map, ctx.selection);
  }
  result.status = ReplaceApplyStatus::Ok;
  return result;
}

} // namespace MapEditor::Services::Replace
