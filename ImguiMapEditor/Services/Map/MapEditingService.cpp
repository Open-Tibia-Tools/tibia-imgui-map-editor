#include "MapEditingService.h"

#include <algorithm>
#include <unordered_set>

#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/Map/MapEditingMetadataHelper.h"
#include "Services/Map/MapEditingZones.h"
#include "Services/Selection/PostBorderizeSelectionTracker.h"
#include "Services/Selection/SelectionService.h"
#include "Domain/TileMetadataTransfer.h"
#include "Utils/PositionUtils.h"

namespace MapEditor::Services {

using namespace Domain::Selection;
using MapEditingDetail::isReverseDeltaBefore;
using MapEditingDetail::offsetPosition;
using MapEditingDetail::sortReverseDeltaOrder;

bool MapEditingService::moveItems(
    Domain::ChunkedMap *map,
    Services::Selection::SelectionService &selection_service,
    Domain::History::HistoryManager &history_manager,
    const Domain::Position &delta, const MoveOptions &options) {
  return moveItems(map, selection_service, history_manager, delta.x, delta.y,
                   delta.z, options);
}

bool MapEditingService::moveItems(
    Domain::ChunkedMap *map,
    Services::Selection::SelectionService &selection_service,
    Domain::History::HistoryManager &history_manager, int32_t dx, int32_t dy,
    int16_t dz, const MoveOptions &options) {
  if (!map || selection_service.isEmpty() || (dx == 0 && dy == 0 && dz == 0)) {
    return false;
  }

  const auto entries = selection_service.getAllEntries();
  MovePlan plan = buildMovePlan(*map, entries, dx, dy, dz);

  if (plan.ground_sources.empty() && plan.item_sources.empty() &&
      plan.creature_sources.empty() && plan.spawn_sources.empty()) {
    return false;
  }

  const bool will_borderize =
      options.borderize_drag && static_cast<bool>(options.on_borderize_tiles) &&
      options.borderize_drag_threshold > 0 &&
      plan.unique_source_tile_count <
          static_cast<size_t>(options.borderize_drag_threshold);

  history_manager.beginOperation("Move items",
                                 Domain::History::ActionType::Other,
                                 &selection_service);

  recordAffectedBefore(plan, map, history_manager, will_borderize);
  const auto all_ground_sources = MapEditingDetail::collectGroundMoveZoneSources(
      *map, plan.ground_sources, plan.item_sources);
  MapEditingZones::recordZoneMoveBefore(map, history_manager,
                                        all_ground_sources, dx, dy, dz);

  MoveResult result;
  result.kept_entries = std::move(plan.kept_entries);
  executeMoves(plan, dx, dy, dz, options.merge_move, options.brush_registry, map,
               result);
  MapEditingZones::transferMovedZones(map, result.moved_grounds, dx, dy, dz);

  if (!result.has_moves) {
    history_manager.cancelOperation();
    return false;
  }

  std::vector<Domain::Position> affected_vec(result.actual_affected.begin(),
                                             result.actual_affected.end());

  if (will_borderize && !affected_vec.empty()) {
    options.on_borderize_tiles(affected_vec);
  }

  // Update selection BEFORE endOperation so Undo/Redo AFTER snapshot captures
  // the final moved (and post-borderize) positions and stack indices.
  updateSelectionAfterMove(map, selection_service, result,
                           options.brush_registry);
  history_manager.endOperation(map, &selection_service);

  if (options.out_affected_tiles) {
    if (will_borderize) {
      Utils::appendNeighborhoodInBounds(*map, affected_vec,
                                        *options.out_affected_tiles);
    } else {
      options.out_affected_tiles->insert(options.out_affected_tiles->end(),
                                         affected_vec.begin(),
                                         affected_vec.end());
    }
  }

  return true;
}

MapEditingService::MovePlan MapEditingService::buildMovePlan(
    const Domain::ChunkedMap &map, const std::vector<SelectionEntry> &entries,
    int32_t dx, int32_t dy, int16_t dz) {
  MovePlan plan;
  std::unordered_set<Domain::Position> unique_sources;

  for (const auto &entry : entries) {
    if (!entry.isValid()) {
      continue;
    }

    const Domain::Position &from = entry.getPosition();
    const int64_t dest_x = static_cast<int64_t>(from.x) + dx;
    const int64_t dest_y = static_cast<int64_t>(from.y) + dy;
    const int64_t dest_z = static_cast<int64_t>(from.z) + dz;

    if (!Utils::isWithinMapBounds(map, dest_x, dest_y, dest_z)) {
      plan.kept_entries.push_back(entry);
      continue;
    }

    const Domain::Position to{static_cast<int32_t>(dest_x),
                              static_cast<int32_t>(dest_y),
                              static_cast<int16_t>(dest_z)};

    unique_sources.insert(from);
    plan.candidate_affected.insert(from);
    plan.candidate_affected.insert(to);

    switch (entry.getType()) {
    case EntityType::Ground:
      plan.ground_sources.push_back(from);
      break;
    case EntityType::Item:
      plan.item_sources[from].push_back(entry.getStackIndex());
      break;
    case EntityType::Creature:
      plan.creature_sources.push_back(from);
      break;
    case EntityType::Spawn:
      plan.spawn_sources.push_back(from);
      break;
    }
  }

  plan.unique_source_tile_count = unique_sources.size();
  sortReverseDeltaOrder(plan.ground_sources, dx, dy, dz);
  sortReverseDeltaOrder(plan.creature_sources, dx, dy, dz);
  sortReverseDeltaOrder(plan.spawn_sources, dx, dy, dz);
  return plan;
}

void MapEditingService::recordAffectedBefore(
    const MovePlan &plan, Domain::ChunkedMap *map,
    Domain::History::HistoryManager &history, bool include_neighbors) {
  for (const auto &pos : plan.candidate_affected) {
    if (include_neighbors) {
      history.recordTileAndNeighborsBefore(map, pos);
    } else {
      history.recordTileBefore(pos, map->getTile(pos));
    }
  }
}

void MapEditingService::moveGrounds(const MovePlan &plan, int32_t dx,
                                    int32_t dy, int16_t dz, bool merge_move,
                                    Domain::ChunkedMap *map,
                                    MoveResult &result) {
  for (const auto &from_pos : plan.ground_sources) {
    Domain::Tile *from_tile = map->getTile(from_pos);
    if (!from_tile || !from_tile->hasGround()) {
      continue;
    }
    const Domain::Position to_pos = offsetPosition(from_pos, dx, dy, dz);
    Domain::Tile *to_tile = map->getOrCreateTile(to_pos);
    if (!to_tile) {
      continue;
    }

    if (merge_move && to_tile->hasGround()) {
      result.kept_entries.push_back(SelectionEntry::forGround(
          from_pos, from_tile->getGround()->getServerId()));
      continue;
    }

    auto ground = from_tile->removeGround();
    if (ground) {
      to_tile->setGround(std::move(ground));
      Domain::TileMetadata::transferGroundMetadataOnMove(*map, *from_tile, *to_tile);
      result.moved_grounds.push_back(to_pos);
      result.actual_affected.insert(from_pos);
      result.actual_affected.insert(to_pos);
      result.has_moves = true;
    }
  }
}

void MapEditingService::moveStackedItems(
    const MovePlan &plan, int32_t dx, int32_t dy, int16_t dz, bool merge_move,
    const ::MapEditor::Brushes::BrushRegistry *brush_registry,
    Domain::ChunkedMap *map, MoveResult &result) {
  // Phase 1 extracts per tile (remove descending, store ascending to preserve
  // stack order); Phase 2 inserts ascending in reverse-delta tile order.
  std::vector<PendingItemMove> pending_items;
  for (const auto &[from_pos, raw_indices] : plan.item_sources) {
    Domain::Tile *from_tile = map->getTile(from_pos);
    if (!from_tile) {
      continue;
    }

    std::vector<uint32_t> indices = raw_indices;
    std::sort(indices.begin(), indices.end());
    indices.erase(std::unique(indices.begin(), indices.end()), indices.end());

    const size_t item_count = from_tile->getItemCount();
    indices.erase(
        std::remove_if(indices.begin(), indices.end(),
                       [item_count](uint32_t idx) { return idx >= item_count; }),
        indices.end());
    if (indices.empty()) {
      continue;
    }

    const Domain::Position to_pos = offsetPosition(from_pos, dx, dy, dz);
    Domain::Tile *to_tile = map->getOrCreateTile(to_pos);
    std::vector<uint32_t> movable_indices;
    movable_indices.reserve(indices.size());
    for (uint32_t idx : indices) {
      const Domain::Item *item = from_tile->getItem(idx);
      if (!item) {
        continue;
      }
      const Domain::ItemType *type = item->getType();
      const bool blocked_by_merge =
          type && type->isGround() && merge_move && to_tile &&
          to_tile->hasGround();
      if (!to_tile || blocked_by_merge) {
        Selection::recordTrackedItem(result.tracked_items[from_pos], item,
                                     brush_registry);
        continue;
      }
      movable_indices.push_back(idx);
    }
    if (movable_indices.empty()) {
      continue;
    }

    std::vector<std::unique_ptr<Domain::Item>> extracted(movable_indices.size());
    for (size_t j = movable_indices.size(); j-- > 0;) {
      extracted[j] = from_tile->removeItem(movable_indices[j]);
    }
    for (size_t j = 0; j < extracted.size(); ++j) {
      if (extracted[j]) {
        pending_items.push_back(
            {from_pos, to_pos, movable_indices[j], std::move(extracted[j])});
      }
    }
  }

  std::stable_sort(
      pending_items.begin(), pending_items.end(),
      [dx, dy, dz](const PendingItemMove &a, const PendingItemMove &b) {
        if (a.from == b.from) {
          return false;
        }
        return isReverseDeltaBefore(a.from, b.from, dx, dy, dz);
      });

  for (auto &pending : pending_items) {
    if (!pending.item) {
      continue;
    }
    Domain::Tile *to_tile = map->getOrCreateTile(pending.to);
    const Domain::ItemType *type = pending.item->getType();
    const bool blocked_by_merge =
        type && type->isGround() && merge_move && to_tile &&
        to_tile->hasGround();
    if (!to_tile || blocked_by_merge) {
      if (Domain::Tile *from_tile = map->getOrCreateTile(pending.from)) {
        const size_t insert_idx =
            std::min<size_t>(pending.original_index, from_tile->getItemCount());
        Selection::recordTrackedItem(result.tracked_items[pending.from],
                                     pending.item.get(), brush_registry);
        from_tile->insertItem(insert_idx, std::move(pending.item));
      }
      continue;
    }

    if (type && type->isGround()) {
      const uint16_t moved_sid = pending.item->getServerId();
      to_tile->setGround(std::move(pending.item));
      const bool already_transferred =
          std::find(result.moved_grounds.begin(), result.moved_grounds.end(),
                    pending.to) != result.moved_grounds.end();
      Domain::Tile *from_tile = map->getTile(pending.from);
      const bool source_ground_vacated = !from_tile || !from_tile->hasGround();
      if (!already_transferred && source_ground_vacated) {
        if (from_tile) {
          Domain::TileMetadata::transferGroundMetadataOnMove(*map, *from_tile, *to_tile);
        }
        result.moved_grounds.push_back(pending.to);
      } else if (!already_transferred) {
        result.kept_entries.push_back(
            SelectionEntry::forGround(pending.to, moved_sid));
      }
    } else {
      Selection::recordTrackedItem(result.tracked_items[pending.to],
                                   pending.item.get(), brush_registry);
      to_tile->addItem(std::move(pending.item));
    }

    result.actual_affected.insert(pending.from);
    result.actual_affected.insert(pending.to);
    result.has_moves = true;
  }
}

void MapEditingService::moveCreatures(const MovePlan &plan, int32_t dx,
                                      int32_t dy, int16_t dz, bool merge_move,
                                      Domain::ChunkedMap *map,
                                      MoveResult &result) {
  for (const auto &from_pos : plan.creature_sources) {
    Domain::Tile *from_tile = map->getTile(from_pos);
    if (!from_tile || !from_tile->hasCreature()) {
      continue;
    }
    const Domain::Position to_pos = offsetPosition(from_pos, dx, dy, dz);
    Domain::Tile *to_tile = map->getOrCreateTile(to_pos);
    if (!to_tile) {
      continue;
    }

    if (merge_move && to_tile->hasCreature()) {
      result.kept_entries.push_back(SelectionEntry::forCreature(from_pos));
      continue;
    }

    const auto monster_brush_id = from_tile->getCreatureBrushId(false);
    const auto npc_brush_id = from_tile->getCreatureBrushId(true);
    auto monster = from_tile->removeMonster();
    auto npc = from_tile->removeNpc();
    if (monster || npc) {
      if (monster) {
        monster->setPosition(to_pos);
        to_tile->setMonster(std::move(monster));
        to_tile->setCreatureBrushId(false, monster_brush_id);
      }
      if (npc) {
        npc->setPosition(to_pos);
        to_tile->setNpc(std::move(npc));
        to_tile->setCreatureBrushId(true, npc_brush_id);
      }
      result.moved_creatures.push_back(to_pos);
      result.actual_affected.insert(from_pos);
      result.actual_affected.insert(to_pos);
      result.has_moves = true;
    }
  }
}

void MapEditingService::moveSpawns(const MovePlan &plan, int32_t dx, int32_t dy,
                                   int16_t dz, bool merge_move,
                                   Domain::ChunkedMap *map,
                                   MoveResult &result) {
  for (const auto &from_pos : plan.spawn_sources) {
    Domain::Tile *from_tile = map->getTile(from_pos);
    if (!from_tile || !from_tile->hasSpawn()) {
      continue;
    }
    const Domain::Position to_pos = offsetPosition(from_pos, dx, dy, dz);
    Domain::Tile *to_tile = map->getOrCreateTile(to_pos);
    if (!to_tile) {
      continue;
    }

    if (merge_move && to_tile->hasSpawn()) {
      result.kept_entries.push_back(SelectionEntry::forSpawn(from_pos));
      continue;
    }

    const auto spawn_brush_id = from_tile->getSpawnBrushId();
    auto spawn = from_tile->removeSpawn();
    if (spawn) {
      spawn->position = to_pos;
      to_tile->setSpawn(std::move(spawn));
      to_tile->setSpawnBrushId(spawn_brush_id);
      result.moved_spawns.push_back(to_pos);
      result.actual_affected.insert(from_pos);
      result.actual_affected.insert(to_pos);
      result.has_moves = true;
    }
  }
}

void MapEditingService::executeMoves(
    const MovePlan &plan, int32_t dx, int32_t dy, int16_t dz, bool merge_move,
    const ::MapEditor::Brushes::BrushRegistry *brush_registry,
    Domain::ChunkedMap *map, MoveResult &result) {
  moveGrounds(plan, dx, dy, dz, merge_move, map, result);
  moveStackedItems(plan, dx, dy, dz, merge_move, brush_registry, map, result);
  moveCreatures(plan, dx, dy, dz, merge_move, map, result);
  moveSpawns(plan, dx, dy, dz, merge_move, map, result);
}

void MapEditingService::updateSelectionAfterMove(
    const Domain::ChunkedMap *map,
    Services::Selection::SelectionService &selection_service,
    MoveResult &result,
    const ::MapEditor::Brushes::BrushRegistry *brush_registry) {
  Services::Selection::SelectionService::BatchScope batch(selection_service);
  selection_service.clear();

  for (const auto &entry : result.kept_entries) {
    selection_service.addEntity(entry);
  }

  for (const auto &pos : result.moved_grounds) {
    if (const Domain::Tile *tile = map->getTile(pos);
        tile && tile->hasGround()) {
      selection_service.addEntity(
          SelectionEntry::forGround(pos, tile->getGround()->getServerId()));
    }
  }

  for (auto &[pos, tracked] : result.tracked_items) {
    if (const Domain::Tile *tile = map->getTile(pos)) {
      Selection::reselectTrackedTileItems(pos, *tile, tracked,
                                          selection_service, brush_registry);
    }
  }

  for (const auto &pos : result.moved_creatures) {
    if (const Domain::Tile *tile = map->getTile(pos);
        tile && tile->hasCreature()) {
      selection_service.addEntity(SelectionEntry::forCreature(pos));
    }
  }

  for (const auto &pos : result.moved_spawns) {
    if (const Domain::Tile *tile = map->getTile(pos);
        tile && tile->hasSpawn()) {
      selection_service.addEntity(SelectionEntry::forSpawn(pos));
    }
  }
}

} // namespace MapEditor::Services
