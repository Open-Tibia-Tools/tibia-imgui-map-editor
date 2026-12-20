#include "ClipboardService.h"
#include "Application/EditorSession.h"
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
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace MapEditor::AppLogic {

namespace {

struct TileEntityGroup {
  bool has_ground = false;
  std::vector<uint32_t> item_indices;
  bool has_creature = false;
  bool has_spawn = false;
};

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
bool isTrackedBorderItem(const Domain::Item *item, const ::MapEditor::Brushes::BrushRegistry *reg) {
  if (!item) return false;
  const uint16_t sid = item->getServerId();
  if (reg) {
    for (auto *b : reg->getBrushesForItem(sid))
      if (const auto *gb = dynamic_cast<const ::MapEditor::Brushes::GroundBrush *>(b); gb && gb->isBorderItem(sid)) return true;
  }
  return Services::Selection::SelectionService::isBorderLayerItem(item);
}

std::unordered_map<Domain::Position, TileEntityGroup> groupSelectionByTile(
    const std::vector<Domain::Selection::SelectionEntry> &entries) {
  using Domain::Selection::EntityType;
  std::unordered_map<Domain::Position, TileEntityGroup> groups;
  groups.reserve(entries.size());
  for (const auto &entry : entries) {
    if (!entry.isValid())
      continue;
    auto &g = groups[entry.getPosition()];
    switch (entry.getType()) {
    case EntityType::Ground: g.has_ground = true; break;
    case EntityType::Item: g.item_indices.push_back(entry.getStackIndex()); break;
    case EntityType::Creature: g.has_creature = true; break;
    case EntityType::Spawn: g.has_spawn = true; break;
    }
  }
  return groups;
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

  for (const auto &pos : pasted.grounds)
    if (const Domain::Tile *t = map->getTile(pos); t && t->hasGround())
      selection.addEntity(SelectionEntry::forGround(pos, t->getGround()->getServerId()));
  for (const auto &[pos, tracked_const] : pasted.items) {
    const Domain::Tile *t = map->getTile(pos);
    if (!t || (tracked_const.non_borders.empty() && tracked_const.border_counts.empty())) continue;
    TrackedTileItems tracked = tracked_const;
    const auto &items = t->getItems();
    for (uint32_t idx = 0; idx < static_cast<uint32_t>(items.size()); ++idx) {
      const Domain::Item *item = items[idx].get();
      if (!item) continue;
      const uint16_t sid = item->getServerId();
      auto match = std::find_if(tracked.non_borders.begin(), tracked.non_borders.end(),
          [item, sid](const TrackedItemRef &ref) { return ref.ptr == item && ref.server_id == sid; });
      if (match != tracked.non_borders.end()) {
        selection.addEntity(SelectionEntry::forItem(pos, idx, sid));
        tracked.non_borders.erase(match);
      } else if (auto it = tracked.border_counts.find(sid); it != tracked.border_counts.end() && it->second > 0) {
        selection.addEntity(SelectionEntry::forItem(pos, idx, sid));
        --it->second;
      }
    }
  }
  for (const auto &pos : pasted.creatures)
    if (const Domain::Tile *t = map->getTile(pos); t && t->hasCreature())
      selection.addEntity(SelectionEntry::forCreature(pos));
  for (const auto &pos : pasted.spawns)
    if (const Domain::Tile *t = map->getTile(pos); t && t->hasSpawn())
      selection.addEntity(SelectionEntry::forSpawn(pos));
}

} // namespace

ClipboardService::ClipboardService(Domain::CopyBuffer &buffer)
    : buffer_(buffer) {}

size_t ClipboardService::copy(const EditorSession &session) {
  return copy(session.getMap(), session.getSelectionService());
}

size_t ClipboardService::copy(
    const Domain::ChunkedMap *map,
    const Services::Selection::SelectionService &selection) {
  if (!map || selection.isEmpty())
    return 0;

  const Domain::Position origin = selection.getMinBound();
  auto groups = groupSelectionByTile(selection.getAllEntries());

  std::vector<Domain::CopyBuffer::CopiedTile> copied_tiles;
  copied_tiles.reserve(groups.size());

  for (auto &[pos, group] : groups) {
    const Domain::Tile *src_tile = map->getTile(pos);
    if (!src_tile)
      continue;

    auto partial_tile = std::make_unique<Domain::Tile>(pos);

    // Explicit setGround() ensures unresolved ground items stay in ground_.
    if (group.has_ground && src_tile->hasGround()) {
      if (const Domain::Item *ground = src_tile->getGround()) {
        partial_tile->setGround(ground->clone());
      }
    }

    // Collect items in ASCENDING stack_index order to preserve exact stack.
    if (!group.item_indices.empty()) {
      std::sort(group.item_indices.begin(), group.item_indices.end());
      group.item_indices.erase(
          std::unique(group.item_indices.begin(), group.item_indices.end()),
          group.item_indices.end());

      const size_t item_count = src_tile->getItemCount();
      for (uint32_t idx : group.item_indices) {
        if (idx >= item_count)
          continue;
        if (const Domain::Item *item = src_tile->getItem(idx)) {
          const Domain::ItemType *type = item->getType();
          if (type && type->isGround() && !partial_tile->hasGround()) partial_tile->setGround(item->clone());
          else partial_tile->addItemDirect(item->clone());
        }
      }
    }

    if (group.has_creature && src_tile->hasCreature()) {
      if (const Domain::Creature *creature = src_tile->getCreature()) {
        auto copy_c = std::make_unique<Domain::Creature>(*creature);
        copy_c->deselect();
        partial_tile->setCreature(std::move(copy_c));
      }
    }

    if (group.has_spawn && src_tile->hasSpawn()) {
      if (const Domain::Spawn *spawn = src_tile->getSpawn()) {
        auto copy_s = std::make_unique<Domain::Spawn>(*spawn);
        copy_s->deselect();
        partial_tile->setSpawn(std::move(copy_s));
      }
    }

    if (!partial_tile->isEmpty() || partial_tile->hasCreature() ||
        partial_tile->hasSpawn()) {
      const Domain::Position rel{pos.x - origin.x, pos.y - origin.y,
                                 static_cast<int16_t>(pos.z - origin.z)};
      copied_tiles.emplace_back(rel, std::move(partial_tile));
    }
  }

  buffer_.setTiles(std::move(copied_tiles));
  return buffer_.size();
}

size_t ClipboardService::cut(
    EditorSession &session,
    std::vector<Domain::Position> *out_affected_tiles) {
  std::vector<Domain::Position> local_affected;
  std::vector<Domain::Position> *affected_ptr =
      out_affected_tiles ? out_affected_tiles : &local_affected;
  const size_t count =
      cut(session.getMap(), session.getSelectionService(),
          &session.getHistoryManager(), affected_ptr);
  if (count > 0) {
    if (!affected_ptr->empty()) {
      session.notifyTilesMutated(*affected_ptr);
    } else {
      session.setModified(true);
    }
  }
  return count;
}

size_t ClipboardService::cut(
    Domain::ChunkedMap *map, Services::Selection::SelectionService &selection,
    Domain::History::HistoryManager *history,
    std::vector<Domain::Position> *out_affected_tiles) {
  if (!map || selection.isEmpty())
    return 0;

  const size_t copied_count = copy(map, selection);
  if (copied_count == 0)
    return 0;

  auto groups = groupSelectionByTile(selection.getAllEntries());
  if (groups.empty())
    return 0;

  if (history) {
    history->beginOperation("Cut Selection",
                            Domain::History::ActionType::Delete, &selection);
    for (const auto &[pos, group] : groups) {
      history->recordTileBefore(pos, map->getTile(pos));
    }
  }

  bool modified_any = false;
  for (auto &[pos, group] : groups) {
    Domain::Tile *tile = map->getTile(pos);
    if (!tile)
      continue;

    bool tile_modified = false;

    if (group.has_ground && tile->hasGround()) {
      tile->removeGround();
      tile_modified = true;
    }

    if (!group.item_indices.empty()) {
      std::sort(group.item_indices.begin(), group.item_indices.end());
      group.item_indices.erase(
          std::unique(group.item_indices.begin(), group.item_indices.end()),
          group.item_indices.end());
      // Remove items in DESCENDING stack_index order so lower indices hold.
      for (size_t i = group.item_indices.size(); i-- > 0;) {
        if (group.item_indices[i] < tile->getItemCount()) {
          tile->removeItem(group.item_indices[i]);
          tile_modified = true;
        }
      }
    }

    if (group.has_creature && tile->hasCreature()) {
      tile->removeCreature();
      tile_modified = true;
    }

    if (group.has_spawn && tile->hasSpawn()) {
      tile->removeSpawn();
      map->notifySpawnChange(pos, false);
      tile_modified = true;
    }

    if (tile_modified) {
      modified_any = true;
      if (out_affected_tiles) {
        out_affected_tiles->push_back(pos);
      }
    }
  }

  selection.clear();

  if (history) {
    if (modified_any) {
      history->endOperation(map, &selection);
    } else {
      history->cancelOperation();
    }
  }

  return copied_count;
}

size_t ClipboardService::paste(EditorSession &session,
                               const Domain::Position & /*target_pos*/) {
  if (buffer_.empty())
    return 0;

  session.startPaste(buffer_.getTiles());
  return buffer_.size();
}

size_t ClipboardService::pasteAt(
    Domain::ChunkedMap *map, Services::Selection::SelectionService *selection,
    Domain::History::HistoryManager *history,
    const Domain::Position &target_pos, const PasteOptions &options) const {
  return commitTiles(buffer_.getTiles(), map, selection, history, target_pos,
                     options);
}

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
  std::unordered_set<Domain::Position> affected_set;
  PastedEntities pasted;
  size_t pasted_tile_count = 0;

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

    if (ct.tile->hasGround() && (!effective_merge || !target_tile->hasGround())) {
      target_tile->setGround(ct.tile->getGround()->clone());
      pasted.grounds.push_back(world_pos);
    }

    for (const auto &item : ct.tile->getItems()) {
      if (!item) continue;
      auto cloned = item->clone();
      const Domain::ItemType *type = cloned->getType();
      if (type && type->isGround()) {
        if (!effective_merge || !target_tile->hasGround()) {
          target_tile->setGround(std::move(cloned));
          pasted.grounds.push_back(world_pos);
        }
      } else {
        auto &tracked = pasted.items[world_pos];
        const uint16_t sid = cloned->getServerId();
        if (isTrackedBorderItem(cloned.get(), options.brush_registry)) ++tracked.border_counts[sid];
        else tracked.non_borders.push_back({cloned.get(), sid});
        target_tile->addItem(std::move(cloned));
      }
    }

    if (ct.tile->hasCreature() && (!effective_merge || !target_tile->hasCreature())) {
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

bool ClipboardService::canPaste() const { return !buffer_.empty(); }

int32_t ClipboardService::getClipboardWidth() const {
  return buffer_.getWidth();
}

int32_t ClipboardService::getClipboardHeight() const {
  return buffer_.getHeight();
}

} // namespace MapEditor::AppLogic
