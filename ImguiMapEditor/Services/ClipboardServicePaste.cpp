#include "ClipboardService.h"
#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/Selection/PostBorderizeSelectionTracker.h"
#include "Services/Selection/SelectionService.h"
#include "Services/TileMetadataTransfer.h"
#include "Utils/PositionUtils.h"
#include <unordered_map>
#include <unordered_set>

namespace MapEditor::Services {

namespace {

struct PastedEntities {
  std::vector<Domain::Position> grounds;
  std::vector<Domain::Position> creatures;
  std::vector<Domain::Position> spawns;
  std::unordered_map<Domain::Position, Services::Selection::TrackedTileItems>
      items;
};

void recordPasteZoneHistory(
    const std::vector<Domain::CopyBuffer::CopiedTile> &tiles,
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const Domain::Position &target_pos,
    const ClipboardService::PasteOptions &options) {
  if (!map.getZoneStore()) {
    return;
  }
  std::vector<Domain::Position> candidate_zone_positions;
  candidate_zone_positions.reserve(tiles.size());
  for (const auto &ct : tiles) {
    if (!ct.tile) {
      continue;
    }
    const int64_t wx = static_cast<int64_t>(target_pos.x) + ct.relative_pos.x;
    const int64_t wy = static_cast<int64_t>(target_pos.y) + ct.relative_pos.y;
    const int64_t wz = static_cast<int64_t>(target_pos.z) + ct.relative_pos.z;
    if (Utils::isWithinMapBounds(map, wx, wy, wz)) {
      candidate_zone_positions.emplace_back(static_cast<int32_t>(wx),
                                            static_cast<int32_t>(wy),
                                            static_cast<int16_t>(wz));
    }
  }
  history.recordZonePositionsBefore(&map, candidate_zone_positions);
  if (!candidate_zone_positions.empty() && options.zone_payload &&
      !options.zone_payload->empty()) {
    history.recordZoneMetadataBefore(&map);
  }
}

void applyCopiedTileToMap(
    const Domain::CopyBuffer::CopiedTile &ct, const Domain::Position &world_pos,
    Domain::ChunkedMap &map, Domain::Tile &target_tile,
    const ClipboardService::PasteOptions &options, bool effective_merge,
    PastedEntities &pasted, std::vector<Domain::Position> &zone_clear_positions,
    std::vector<Domain::Position> &skipped_merge_positions) {
  if (options.replace_mode) {
    if (target_tile.hasSpawn()) {
      target_tile.removeSpawn();
    }
    target_tile.clearItems();
    target_tile.removeGround();
    target_tile.clearCreatures();
  }

  bool ground_pasted = false;
  if (ct.tile->hasGround() && (!effective_merge || !target_tile.hasGround())) {
    target_tile.setGround(ct.tile->getGround()->clone());
    pasted.grounds.push_back(world_pos);
    ground_pasted = true;
  }

  for (const auto &item : ct.tile->getItems()) {
    if (!item) {
      continue;
    }
    auto cloned = item->clone();
    const Domain::ItemType *type = cloned->getType();
    if (type && type->isGround()) {
      if (!effective_merge || !target_tile.hasGround()) {
        target_tile.setGround(std::move(cloned));
        pasted.grounds.push_back(world_pos);
        ground_pasted = true;
      }
    } else {
      Services::Selection::recordTrackedItem(
          pasted.items[world_pos], cloned.get(), options.brush_registry);
      target_tile.addItem(std::move(cloned));
    }
  }

  Services::TileMetadata::applyGroundMetadataOnPaste(
      map, *ct.tile, target_tile, options.replace_mode, ground_pasted);
  if (options.replace_mode || ground_pasted) {
    zone_clear_positions.push_back(world_pos);
  } else if (effective_merge && ct.tile->hasGround()) {
    skipped_merge_positions.push_back(world_pos);
  }

  if (ct.tile->hasCreature()) {
    bool pasted_any_creature = false;
    if (ct.tile->hasMonster() &&
        (!effective_merge || !target_tile.hasMonster())) {
      auto monster = std::make_unique<Domain::Creature>(*ct.tile->getMonster());
      monster->deselect();
      monster->setPosition(world_pos);
      target_tile.setMonster(std::move(monster));
      target_tile.setCreatureBrushId(false, ct.tile->getCreatureBrushId(false));
      pasted_any_creature = true;
    }
    if (ct.tile->hasNpc() && (!effective_merge || !target_tile.hasNpc())) {
      auto npc = std::make_unique<Domain::Creature>(*ct.tile->getNpc());
      npc->deselect();
      npc->setPosition(world_pos);
      target_tile.setNpc(std::move(npc));
      target_tile.setCreatureBrushId(true, ct.tile->getCreatureBrushId(true));
      pasted_any_creature = true;
    }
    if (pasted_any_creature) {
      pasted.creatures.push_back(world_pos);
    }
  }

  if (ct.tile->hasSpawn() && (!effective_merge || !target_tile.hasSpawn())) {
    auto spawn = std::make_unique<Domain::Spawn>(*ct.tile->getSpawn());
    spawn->deselect();
    spawn->position = world_pos;
    target_tile.setSpawn(std::move(spawn));
    target_tile.setSpawnBrushId(ct.tile->getSpawnBrushId());
    target_tile.setNpcSpawnBrushId(ct.tile->getNpcSpawnBrushId());
    pasted.spawns.push_back(world_pos);
  }
}

void applyPastedZones(
    Domain::ChunkedMap &map, const Domain::Position &target_pos,
    const ClipboardService::PasteOptions &options, bool effective_merge,
    const PastedEntities &pasted,
    const std::vector<Domain::Position> &zone_clear_positions,
    const std::vector<Domain::Position> &skipped_merge_positions) {
  auto *zone_store = map.getZoneStore();
  if (!zone_store) {
    return;
  }
  if (!zone_clear_positions.empty()) {
    zone_store->clearPositions(zone_clear_positions);
  }
  if (!options.zone_payload || options.zone_payload->empty() ||
      (effective_merge && pasted.grounds.empty())) {
    return;
  }
  const int32_t max_x =
      map.getWidth() > 0 ? static_cast<int32_t>(map.getWidth()) - 1 : 65535;
  const int32_t max_y =
      map.getHeight() > 0 ? static_cast<int32_t>(map.getHeight()) - 1 : 65535;
  if (!skipped_merge_positions.empty()) {
    auto preserved = zone_store->extractClipboardPayload(
        skipped_merge_positions, target_pos);
    zone_store->applyClipboardPayload(*options.zone_payload, target_pos, true,
                                      max_x, max_y);
    zone_store->clearPositions(skipped_merge_positions);
    if (preserved && !preserved->empty()) {
      zone_store->applyClipboardPayload(*preserved, target_pos, true, max_x,
                                        max_y);
    }
  } else {
    zone_store->applyClipboardPayload(*options.zone_payload, target_pos, true,
                                      max_x, max_y);
  }
}

void selectPastedEntities(
    const Domain::ChunkedMap *map,
    Services::Selection::SelectionService &selection, PastedEntities &pasted,
    const ::MapEditor::Brushes::BrushRegistry *brush_registry) {
  using Domain::Selection::SelectionEntry;
  Services::Selection::SelectionService::BatchScope batch(selection);
  selection.clear();

  for (const auto &pos : pasted.grounds) {
    if (const Domain::Tile *t = map->getTile(pos); t && t->hasGround()) {
      selection.addEntity(
          SelectionEntry::forGround(pos, t->getGround()->getServerId()));
    }
  }
  for (auto &[pos, tracked] : pasted.items) {
    if (const Domain::Tile *t = map->getTile(pos)) {
      Services::Selection::reselectTrackedTileItems(pos, *t, tracked, selection,
                                                    brush_registry);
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
  if (!map || tiles.empty()) {
    return 0;
  }

  const bool effective_merge = options.merge_paste && !options.replace_mode;
  const bool will_borderize =
      options.borderize_paste && static_cast<bool>(options.on_borderize_tiles);

  if (history) {
    const std::string op_name =
        options.replace_mode ? "Paste (Replace)" : "Paste tiles";
    history->beginOperation(op_name, Domain::History::ActionType::Other,
                            selection);
    recordPasteZoneHistory(tiles, *map, *history, target_pos, options);
  }

  std::vector<Domain::Position> affected_positions;
  std::vector<Domain::Position> zone_clear_positions;
  std::vector<Domain::Position> skipped_merge_positions;
  std::unordered_set<Domain::Position> affected_set;
  PastedEntities pasted;
  size_t pasted_tile_count = 0;

  for (const auto &ct : tiles) {
    if (!ct.tile) {
      continue;
    }

    const int64_t wx = static_cast<int64_t>(target_pos.x) + ct.relative_pos.x;
    const int64_t wy = static_cast<int64_t>(target_pos.y) + ct.relative_pos.y;
    const int64_t wz = static_cast<int64_t>(target_pos.z) + ct.relative_pos.z;
    if (!Utils::isWithinMapBounds(*map, wx, wy, wz)) {
      continue;
    }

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
    if (!target_tile) {
      continue;
    }

    applyCopiedTileToMap(ct, world_pos, *map, *target_tile, options,
                         effective_merge, pasted, zone_clear_positions,
                         skipped_merge_positions);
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

  applyPastedZones(*map, target_pos, options, effective_merge, pasted,
                   zone_clear_positions, skipped_merge_positions);

  if (will_borderize) {
    options.on_borderize_tiles(affected_positions);
  }

  if (selection && options.select_pasted) {
    selectPastedEntities(map, *selection, pasted, options.brush_registry);
  }

  if (history) {
    history->endOperation(map, selection);
  }

  if (options.out_affected_tiles) {
    if (will_borderize) {
      Utils::appendNeighborhoodInBounds(*map, affected_positions,
                                        *options.out_affected_tiles);
    } else {
      options.out_affected_tiles->insert(options.out_affected_tiles->end(),
                                         affected_positions.begin(),
                                         affected_positions.end());
    }
  }

  return pasted_tile_count;
}

} // namespace MapEditor::Services
