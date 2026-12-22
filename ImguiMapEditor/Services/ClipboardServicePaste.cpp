#include "ClipboardService.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/Selection/SelectionService.h"
#include "Services/TileMetadataTransfer.h"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace MapEditor::AppLogic {

namespace {

struct TrackedItemRef {
  const Domain::Item *ptr = nullptr;
  uint16_t server_id = 0;
};

struct TrackedTileItems {
  std::vector<TrackedItemRef> non_borders;
  std::unordered_map<uint16_t, uint32_t> border_counts;
};

struct PastedEntities {
  std::vector<Domain::Position> grounds, creatures, spawns;
  std::unordered_map<Domain::Position, TrackedTileItems> items;
};

bool isTrackedBorderItem(const Domain::Item *item,
                         const ::MapEditor::Brushes::BrushRegistry *reg) {
  if (!item) return false;
  const uint16_t sid = item->getServerId();
  if (reg) {
    for (auto *b : reg->getBrushesForItem(sid)) {
      if (const auto *gb =
              dynamic_cast<const ::MapEditor::Brushes::GroundBrush *>(b);
          gb && gb->isBorderItem(sid)) {
        return true;
      }
    }
  }
  return Services::Selection::SelectionService::isBorderLayerItem(item);
}

bool isWithinMapBounds(const Domain::ChunkedMap &map, int64_t x, int64_t y,
                       int64_t z) noexcept {
  if (x < 0 || y < 0 || z < Domain::ChunkedMap::FLOOR_MIN ||
      z > Domain::ChunkedMap::FLOOR_MAX) {
    return false;
  }
  if (map.getWidth() > 0 && x >= static_cast<int64_t>(map.getWidth()))
    return false;
  if (map.getHeight() > 0 && y >= static_cast<int64_t>(map.getHeight()))
    return false;
  return true;
}

void appendNeighbors(const Domain::ChunkedMap &map,
                     const std::vector<Domain::Position> &centers,
                     std::vector<Domain::Position> &out) {
  std::unordered_set<Domain::Position> seen(out.begin(), out.end());
  for (const auto &c : centers) {
    for (int32_t ny = -1; ny <= 1; ++ny) {
      for (int32_t nx = -1; nx <= 1; ++nx) {
        const int64_t px = static_cast<int64_t>(c.x) + nx;
        const int64_t py = static_cast<int64_t>(c.y) + ny;
        if (!isWithinMapBounds(map, px, py, c.z))
          continue;
        const Domain::Position p{static_cast<int32_t>(px),
                                 static_cast<int32_t>(py), c.z};
        if (seen.insert(p).second)
          out.push_back(p);
      }
    }
  }
}

void selectPastedEntities(const Domain::ChunkedMap *map,
                          Services::Selection::SelectionService &selection,
                          const PastedEntities &pasted) {
  using Domain::Selection::SelectionEntry;
  Services::Selection::SelectionService::BatchScope batch(selection);
  selection.clear();

  for (const auto &pos : pasted.grounds) {
    if (const Domain::Tile *t = map->getTile(pos); t && t->hasGround()) {
      selection.addEntity(
          SelectionEntry::forGround(pos, t->getGround()->getServerId()));
    }
  }
  for (const auto &[pos, tracked_const] : pasted.items) {
    const Domain::Tile *t = map->getTile(pos);
    if (!t || (tracked_const.non_borders.empty() &&
               tracked_const.border_counts.empty())) {
      continue;
    }
    TrackedTileItems tracked = tracked_const;
    const auto &items = t->getItems();
    for (uint32_t idx = 0; idx < static_cast<uint32_t>(items.size()); ++idx) {
      const Domain::Item *item = items[idx].get();
      if (!item) continue;
      const uint16_t sid = item->getServerId();
      auto match = std::find_if(
          tracked.non_borders.begin(), tracked.non_borders.end(),
          [item, sid](const TrackedItemRef &ref) {
            return ref.ptr == item && ref.server_id == sid;
          });
      if (match != tracked.non_borders.end()) {
        selection.addEntity(SelectionEntry::forItem(pos, idx, sid));
        tracked.non_borders.erase(match);
      } else if (auto it = tracked.border_counts.find(sid);
                 it != tracked.border_counts.end() && it->second > 0) {
        selection.addEntity(SelectionEntry::forItem(pos, idx, sid));
        --it->second;
      }
    }
  }
  for (const auto &pos : pasted.creatures) {
    if (const Domain::Tile *t = map->getTile(pos); t && t->hasCreature()) {
      selection.addEntity(SelectionEntry::forCreature(pos));
    }
  }
  for (const auto &pos : pasted.spawns) {
    if (const Domain::Tile *t = map->getTile(pos); t && t->hasSpawn()) {
      selection.addEntity(SelectionEntry::forSpawn(pos));
    }
  }
}

} // namespace

size_t ClipboardService::commitTiles(
    const std::vector<Domain::CopyBuffer::CopiedTile> &tiles,
    Domain::ChunkedMap *map, Services::Selection::SelectionService *selection,
    Domain::History::HistoryManager *history,
    const Domain::Position &target_pos, const PasteOptions &options) {
  if (!map || tiles.empty())
    return 0;

  const bool effective_merge = options.merge_paste && !options.replace_mode;
  const bool will_borderize =
      options.borderize_paste && static_cast<bool>(options.on_borderize_tiles);

  if (history) {
    const std::string op_name =
        options.replace_mode ? "Paste (Replace)" : "Paste tiles";
    history->beginOperation(op_name, Domain::History::ActionType::Other,
                            selection);
  }

  std::vector<Domain::Position> affected_positions;
  std::vector<Domain::Position> zone_clear_positions;
  std::vector<Domain::Position> skipped_merge_positions;
  std::unordered_set<Domain::Position> affected_set;
  PastedEntities pasted;
  size_t pasted_tile_count = 0;

  if (history && map->getZoneStore()) {
    std::vector<Domain::Position> candidate_zone_positions;
    candidate_zone_positions.reserve(tiles.size());
    for (const auto &ct : tiles) {
      if (!ct.tile) continue;
      const int64_t wx = static_cast<int64_t>(target_pos.x) + ct.relative_pos.x;
      const int64_t wy = static_cast<int64_t>(target_pos.y) + ct.relative_pos.y;
      const int64_t wz = static_cast<int64_t>(target_pos.z) + ct.relative_pos.z;
      if (isWithinMapBounds(*map, wx, wy, wz)) {
        candidate_zone_positions.emplace_back(static_cast<int32_t>(wx),
                                              static_cast<int32_t>(wy),
                                              static_cast<int16_t>(wz));
      }
    }
    history->recordZonePositionsBefore(map, candidate_zone_positions);
    if (!candidate_zone_positions.empty() && options.zone_payload &&
        !options.zone_payload->empty()) {
      history->recordZoneMetadataBefore(map);
    }
  }

  for (const auto &ct : tiles) {
    if (!ct.tile)
      continue;

    const int64_t wx = static_cast<int64_t>(target_pos.x) + ct.relative_pos.x;
    const int64_t wy = static_cast<int64_t>(target_pos.y) + ct.relative_pos.y;
    const int64_t wz = static_cast<int64_t>(target_pos.z) + ct.relative_pos.z;
    if (!isWithinMapBounds(*map, wx, wy, wz))
      continue;

    const Domain::Position world_pos{static_cast<int32_t>(wx),
                                     static_cast<int32_t>(wy),
                                     static_cast<int16_t>(wz)};

    if (history) {
      if (will_borderize) {
        history->recordTileAndNeighborsBefore(map, world_pos);
      } else {
        history->recordTileBefore(world_pos, map->getTile(world_pos));
      }
    }

    Domain::Tile *target_tile = map->getOrCreateTile(world_pos);
    if (!target_tile)
      continue;

    if (options.replace_mode) {
      if (target_tile->hasSpawn()) {
        target_tile->removeSpawn();
        map->notifySpawnChange(world_pos, false);
      }
      target_tile->clearItems();
      target_tile->removeGround();
      target_tile->removeCreature();
    }

    bool ground_pasted = false;
    if (ct.tile->hasGround() &&
        (!effective_merge || !target_tile->hasGround())) {
      target_tile->setGround(ct.tile->getGround()->clone());
      pasted.grounds.push_back(world_pos);
      ground_pasted = true;
    }

    for (const auto &item : ct.tile->getItems()) {
      if (!item) continue;
      auto cloned = item->clone();
      const Domain::ItemType *type = cloned->getType();
      if (type && type->isGround()) {
        if (!effective_merge || !target_tile->hasGround()) {
          target_tile->setGround(std::move(cloned));
          pasted.grounds.push_back(world_pos);
          ground_pasted = true;
        }
      } else {
        auto &tracked = pasted.items[world_pos];
        const uint16_t sid = cloned->getServerId();
        if (isTrackedBorderItem(cloned.get(), options.brush_registry)) {
          ++tracked.border_counts[sid];
        } else {
          tracked.non_borders.push_back({cloned.get(), sid});
        }
        target_tile->addItem(std::move(cloned));
      }
    }

    Services::TileMetadata::applyGroundMetadataOnPaste(
        *map, *ct.tile, *target_tile, options.replace_mode, ground_pasted);
    if (options.replace_mode || ground_pasted) {
      zone_clear_positions.push_back(world_pos);
    } else if (effective_merge && ct.tile->hasGround()) {
      skipped_merge_positions.push_back(world_pos);
    }

    if (ct.tile->hasCreature() &&
        (!effective_merge || !target_tile->hasCreature())) {
      auto creature = std::make_unique<Domain::Creature>(*ct.tile->getCreature());
      creature->deselect();
      creature->setPosition(world_pos);
      target_tile->setCreature(std::move(creature));
      pasted.creatures.push_back(world_pos);
    }

    if (ct.tile->hasSpawn() && (!effective_merge || !target_tile->hasSpawn())) {
      if (target_tile->hasSpawn()) {
        map->notifySpawnChange(world_pos, false);
      }
      auto spawn = std::make_unique<Domain::Spawn>(*ct.tile->getSpawn());
      spawn->deselect();
      spawn->position = world_pos;
      target_tile->setSpawn(std::move(spawn));
      map->notifySpawnChange(world_pos, true);
      pasted.spawns.push_back(world_pos);
    }

    if (affected_set.insert(world_pos).second) {
      affected_positions.push_back(world_pos);
    }
    ++pasted_tile_count;
  }

  if (pasted_tile_count == 0) {
    if (history) {
      history->cancelOperation();
    }
    return 0;
  }

  if (auto *zone_store = map->getZoneStore()) {
    if (!zone_clear_positions.empty()) {
      zone_store->clearPositions(zone_clear_positions);
    }
    if (options.zone_payload && !options.zone_payload->empty() &&
        (!effective_merge || !pasted.grounds.empty())) {
      const int32_t max_x =
          map->getWidth() > 0 ? static_cast<int32_t>(map->getWidth()) - 1
                              : 65535;
      const int32_t max_y =
          map->getHeight() > 0 ? static_cast<int32_t>(map->getHeight()) - 1
                               : 65535;
      if (!skipped_merge_positions.empty()) {
        auto preserved = zone_store->extractClipboardPayload(
            skipped_merge_positions, target_pos);
        zone_store->applyClipboardPayload(*options.zone_payload, target_pos,
                                          true, max_x, max_y);
        zone_store->clearPositions(skipped_merge_positions);
        if (preserved && !preserved->empty()) {
          zone_store->applyClipboardPayload(*preserved, target_pos, true, max_x,
                                            max_y);
        }
      } else {
        zone_store->applyClipboardPayload(*options.zone_payload, target_pos,
                                          true, max_x, max_y);
      }
    }
  }

  if (will_borderize) {
    options.on_borderize_tiles(affected_positions);
  }

  if (selection && options.select_pasted) {
    selectPastedEntities(map, *selection, pasted);
  }

  if (history) {
    history->endOperation(map, selection);
  }

  if (options.out_affected_tiles) {
    if (will_borderize) {
      appendNeighbors(*map, affected_positions, *options.out_affected_tiles);
    } else {
      options.out_affected_tiles->insert(options.out_affected_tiles->end(),
                                         affected_positions.begin(),
                                         affected_positions.end());
    }
  }

  return pasted_tile_count;
}

} // namespace MapEditor::AppLogic
