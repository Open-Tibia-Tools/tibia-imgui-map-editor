#include "SelectionActions.h"
#include "Application/EditorSession.h"
#include "Brushes/Behaviors/WeightedSelection.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Selection/SelectionService.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace MapEditor::AppLogic {

using namespace Domain::Selection;

namespace {

struct TrackedItemRef {
  const Domain::Item *ptr = nullptr;
  uint16_t server_id = 0;
};
struct TrackedTileItems {
  std::vector<TrackedItemRef> non_borders;
  std::unordered_map<uint16_t, uint32_t> border_counts;
};
bool isTrackedBorderItem(const Domain::Item *item, const Brushes::BrushRegistry &registry) {
  if (!item) return false;
  const uint16_t sid = item->getServerId();
  for (auto *b : registry.getBrushesForItem(sid))
    if (const auto *gb = dynamic_cast<const Brushes::GroundBrush *>(b); gb && gb->isBorderItem(sid)) return true;
  return Services::Selection::SelectionService::isBorderLayerItem(item);
}

bool isWithinMapBounds(const Domain::ChunkedMap &map, int64_t x, int64_t y, int64_t z) noexcept {
  if (x < 0 || y < 0 || z < Domain::ChunkedMap::FLOOR_MIN || z > Domain::ChunkedMap::FLOOR_MAX) return false;
  if (map.getWidth() > 0 && x >= static_cast<int64_t>(map.getWidth())) return false;
  if (map.getHeight() > 0 && y >= static_cast<int64_t>(map.getHeight())) return false;
  return true;
}

std::vector<Domain::Position>
expandNeighborhood(const Domain::ChunkedMap &map,
                   std::span<const Domain::Position> positions) {
  std::vector<Domain::Position> expanded;
  expanded.reserve(positions.size() * 9);
  for (const auto &c : positions) {
    for (int32_t dy = -1; dy <= 1; ++dy) {
      for (int32_t dx = -1; dx <= 1; ++dx) {
        const int64_t nx = static_cast<int64_t>(c.x) + dx;
        const int64_t ny = static_cast<int64_t>(c.y) + dy;
        if (isWithinMapBounds(map, nx, ny, c.z)) {
          expanded.emplace_back(static_cast<int32_t>(nx),
                                static_cast<int32_t>(ny), c.z);
        }
      }
    }
  }
  return Utils::dedupeAndSortPositions(std::move(expanded));
}

bool sameTileState(const Domain::Tile *lhs, const Domain::Tile *rhs) {
  if (lhs == rhs) {
    return true;
  }
  if (!lhs || !rhs) {
    return false;
  }
  return lhs->hasSameState(rhs);
}

const Brushes::GroundBrush *
findNeighborGroundBrush(const Domain::ChunkedMap &map,
                        const Brushes::BrushRegistry &registry,
                        const Domain::Position &pos) {
  for (int32_t dy = -1; dy <= 1; ++dy) {
    for (int32_t dx = -1; dx <= 1; ++dx) {
      if (dx == 0 && dy == 0) {
        continue;
      }
      if (const Domain::Tile *neighbor =
              map.getTile(pos.x + dx, pos.y + dy, pos.z)) {
        if (const auto *gb =
                Brushes::GroundBrush::resolveGroundBrush(registry, *neighbor)) {
          return gb;
        }
      }
    }
  }
  return nullptr;
}

void collectAlignedBrushesOnTile(
    const Domain::Tile &tile, const Brushes::BrushRegistry &registry,
    std::vector<const Brushes::WallBrush *> &walls,
    std::vector<const Brushes::CarpetBrush *> &carpets,
    std::vector<const Brushes::TableBrush *> &tables) {
  auto addBrush = [&](const Brushes::IBrush *brush) {
    if (!brush) {
      return;
    }
    if (const auto *wb = dynamic_cast<const Brushes::WallBrush *>(brush)) {
      if (std::find(walls.begin(), walls.end(), wb) == walls.end()) {
        walls.push_back(wb);
      }
    } else if (const auto *cb =
                   dynamic_cast<const Brushes::CarpetBrush *>(brush)) {
      if (std::find(carpets.begin(), carpets.end(), cb) == carpets.end()) {
        carpets.push_back(cb);
      }
    } else if (const auto *tb =
                   dynamic_cast<const Brushes::TableBrush *>(brush)) {
      if (std::find(tables.begin(), tables.end(), tb) == tables.end()) {
        tables.push_back(tb);
      }
    }
  };

  for (const auto &item : tile.getItems()) {
    if (!item) {
      continue;
    }
    if (item->getOwnerBrushId() != Brushes::InvalidBrushId) {
      addBrush(registry.getBrushById(item->getOwnerBrushId()));
    }
    for (const auto *b : registry.getBrushesForItem(item->getServerId())) {
      addBrush(b);
    }
  }
}

} // namespace

size_t SelectionActions::borderizeTiles(
    Domain::ChunkedMap &map, Brushes::BrushSystem &brush_system,
    std::span<const Domain::Position> positions,
    std::vector<Domain::Position> *out_mutated_tiles) {
  return borderizeTiles(map, brush_system.getRegistry(), positions,
                        out_mutated_tiles);
}

size_t SelectionActions::borderizeTiles(
    Domain::ChunkedMap &map, Brushes::BrushRegistry &registry,
    std::span<const Domain::Position> positions,
    std::vector<Domain::Position> *out_mutated_tiles) {
  if (positions.empty()) {
    return 0;
  }

  const auto expanded = expandNeighborhood(map, positions);
  if (expanded.empty()) {
    return 0;
  }

  std::vector<const Brushes::WallBrush *> wall_brushes;
  std::vector<const Brushes::CarpetBrush *> carpet_brushes;
  std::vector<const Brushes::TableBrush *> table_brushes;
  size_t mutated_count = 0;

  for (const auto &pos : expanded) {
    const Domain::Tile *before_tile = map.getTile(pos);
    std::unique_ptr<Domain::Tile> before_clone =
        before_tile ? before_tile->clone() : nullptr;

    // 1) Ground borders
    const Brushes::GroundBrush *ground_brush =
        before_tile ? Brushes::GroundBrush::resolveGroundBrush(registry, *before_tile)
                    : nullptr;
    if (!ground_brush && (!before_tile || !before_tile->hasGround())) {
      ground_brush = findNeighborGroundBrush(map, registry, pos);
    }
    if (ground_brush) {
      ground_brush->rebuildTile(map, pos);
    }

    // 2) Wall, carpet, and table alignments
    if (const Domain::Tile *tile = map.getTile(pos)) {
      wall_brushes.clear();
      carpet_brushes.clear();
      table_brushes.clear();
      collectAlignedBrushesOnTile(*tile, registry, wall_brushes, carpet_brushes,
                                  table_brushes);
      for (const auto *wb : wall_brushes) {
        wb->rebuildTile(map, pos);
      }
      for (const auto *cb : carpet_brushes) {
        cb->rebuildTile(map, pos);
      }
      for (const auto *tb : table_brushes) {
        tb->rebuildTile(map, pos);
      }
    }

    const Domain::Tile *after_tile = map.getTile(pos);
    if (!sameTileState(before_clone.get(), after_tile)) {
      ++mutated_count;
      if (out_mutated_tiles) {
        out_mutated_tiles->push_back(pos);
      }
    }
  }

  return mutated_count;
}

size_t SelectionActions::borderizeSelection(EditorSession &session,
                                            Brushes::BrushSystem *brush_system) {
  auto *map = session.getMap();
  auto &selection = session.getSelectionService();
  if (!map || !brush_system || selection.isEmpty()) {
    return 0;
  }

  const auto selected_positions = selection.getPositions();
  if (selected_positions.empty()) {
    return 0;
  }

  // Snapshot non-border items by {ptr, server_id} and border items by (server_id, count)
  // so delete+reallocate in GroundBrush::updateBorderItems cannot ABA-match borders.
  const auto &registry = brush_system->getRegistry();
  const auto entries = selection.getAllEntries();
  std::unordered_map<Domain::Position, TrackedTileItems> tracked_items;
  std::vector<SelectionEntry> non_item_entries;
  non_item_entries.reserve(entries.size());
  for (const auto &entry : entries) {
    if (entry.getType() != EntityType::Item) { non_item_entries.push_back(entry); continue; }
    if (const Domain::Tile *tile = map->getTile(entry.getPosition())) {
      if (const Domain::Item *item = tile->getItem(entry.getStackIndex())) {
        auto &tracked = tracked_items[entry.getPosition()];
        const uint16_t sid = item->getServerId();
        if (isTrackedBorderItem(item, registry)) ++tracked.border_counts[sid];
        else tracked.non_borders.push_back({item, sid});
      }
    }
  }

  auto &history = session.getHistoryManager();
  history.beginOperation("Borderize selection", Domain::History::ActionType::Other, &selection);
  for (const auto &pos : selected_positions) history.recordTileAndNeighborsBefore(map, pos);

  std::vector<Domain::Position> mutated;
  const size_t changed = borderizeTiles(*map, *brush_system, selected_positions, &mutated);
  if (changed == 0) { history.cancelOperation(); return 0; }

  if (!tracked_items.empty()) {
    Services::Selection::SelectionService::BatchScope batch(selection);
    selection.clear();
    for (const auto &entry : non_item_entries) selection.addEntity(entry);
    for (auto &[pos, tracked] : tracked_items) {
      const Domain::Tile *tile = map->getTile(pos);
      if (!tile) continue;
      const auto &items = tile->getItems();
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
  }

  history.endOperation(map, &selection);
  session.notifyTilesMutated(mutated);
  return changed;
}

size_t SelectionActions::randomizeSelection(EditorSession &session,
                                            Brushes::BrushSystem *brush_system) {
  auto *map = session.getMap();
  auto &selection = session.getSelectionService();
  if (!map || !brush_system || selection.isEmpty()) {
    return 0;
  }

  auto &registry = brush_system->getRegistry();
  const auto *client_data = session.getClientData();
  const auto selected_positions = selection.getPositions();

  struct RandomizeTarget {
    Domain::Position pos;
    const Brushes::GroundBrush *brush = nullptr;
  };
  std::vector<RandomizeTarget> targets;
  targets.reserve(selected_positions.size());

  for (const auto &pos : selected_positions) {
    if (!selection.isGroundSelected(pos)) continue;
    const Domain::Tile *tile = map->getTile(pos);
    if (!tile || !tile->hasGround()) {
      continue;
    }
    const auto *gb = Brushes::GroundBrush::resolveGroundBrush(registry, *tile);
    if (!gb) {
      continue;
    }
    size_t drawable_count = 0;
    for (const auto &[id, chance] : gb->getGroundItems()) {
      if (id != 0 && chance > 0) {
        ++drawable_count;
      }
    }
    if (drawable_count > 1) {
      targets.push_back({pos, gb});
    }
  }

  if (targets.empty()) {
    return 0;
  }

  auto &history = session.getHistoryManager();
  history.beginOperation("Randomize selection",
                         Domain::History::ActionType::Other, &selection);
  for (const auto &target : targets) {
    history.recordTileBefore(target.pos, map->getTile(target.pos));
  }

  std::vector<Domain::Position> mutated;
  mutated.reserve(targets.size());
  std::vector<uint32_t> weights;
  std::vector<uint16_t> ids;

  Services::Selection::SelectionService::BatchScope batch(selection);
  for (const auto &target : targets) {
    Domain::Tile *tile = map->getTile(target.pos);
    Domain::Item *ground = tile ? tile->getGround() : nullptr;
    if (!tile || !ground) {
      continue;
    }

    weights.clear();
    ids.clear();
    for (const auto &[id, chance] : target.brush->getGroundItems()) {
      if (id != 0 && chance > 0) {
        ids.push_back(id);
        weights.push_back(chance);
      }
    }
    if (ids.empty()) {
      continue;
    }

    const auto picked =
        Brushes::WeightedSelection::select(registry.getRng(), weights);
    uint16_t new_id = picked ? ids[*picked] : ids.front();
    if (const auto *md = registry.getBorderItemMetadata(new_id);
        md && md->groundEquivalent != 0) {
      new_id = md->groundEquivalent;
    }

    if (new_id == 0 || new_id == ground->getServerId()) {
      continue;
    }

    if (client_data) {
      const auto *type = client_data->getItemTypeByServerId(new_id);
      if (!type) continue;
      ground->setServerId(new_id);
      ground->setType(type);
      ground->setClientId(type->client_id);
    } else if (ground->getType() == nullptr && ground->getClientId() == 0) {
      ground->setServerId(new_id);
    } else {
      continue;
    }
    tile->markDirty();

    if (selection.isGroundSelected(target.pos)) {
      selection.removeEntity(EntityId{target.pos, EntityType::Ground, 0});
      selection.addEntity(SelectionEntry::forGround(target.pos, new_id));
    }
    mutated.push_back(target.pos);
  }

  if (mutated.empty()) {
    history.cancelOperation();
    return 0;
  }

  history.endOperation(map, &selection);
  session.notifyTilesMutated(mutated);
  return mutated.size();
}

size_t SelectionActions::rotateSelection(EditorSession &session) {
  auto *map = session.getMap();
  auto &selection = session.getSelectionService();
  if (!map || selection.isEmpty()) {
    return 0;
  }

  const auto *client_data = session.getClientData();
  const auto entries = selection.getAllEntries();

  struct RotateTarget {
    Domain::Position pos;
    uint32_t stack_index = 0;
    uint16_t rotated_id = 0;
    const Domain::ItemType *rot_type = nullptr;
  };
  std::vector<RotateTarget> targets;
  std::unordered_set<Domain::Position> affected_set;

  for (const auto &entry : entries) {
    if (entry.getType() != EntityType::Item) continue;
    const Domain::Tile *tile = map->getTile(entry.getPosition());
    const Domain::Item *item = tile ? tile->getItem(entry.getStackIndex()) : nullptr;
    if (!item) continue;
    const Domain::ItemType *type = item->getType();
    if (!type && client_data) type = client_data->getItemTypeByServerId(item->getServerId());
    if (!type || type->rotateTo == 0 || type->rotateTo == item->getServerId()) continue;
    const Domain::ItemType *rot_type = nullptr;
    if (client_data) {
      rot_type = client_data->getItemTypeByServerId(type->rotateTo);
      if (!rot_type) continue;
    } else if (item->getType() != nullptr || item->getClientId() != 0) {
      continue;
    }
    targets.push_back({entry.getPosition(), entry.getStackIndex(), type->rotateTo, rot_type});
    affected_set.insert(entry.getPosition());
  }

  if (targets.empty()) return 0;

  std::vector<Domain::Position> affected_positions(affected_set.begin(), affected_set.end());
  auto &history = session.getHistoryManager();
  history.beginOperation("Rotate selection", Domain::History::ActionType::Other, &selection);
  for (const auto &pos : affected_positions) history.recordTileBefore(pos, map->getTile(pos));

  size_t rotated_count = 0;
  Services::Selection::SelectionService::BatchScope batch(selection);
  for (const auto &target : targets) {
    Domain::Tile *tile = map->getTile(target.pos);
    Domain::Item *item = tile ? tile->getItem(target.stack_index) : nullptr;
    if (!tile || !item) continue;

    item->setServerId(target.rotated_id);
    if (target.rot_type) {
      item->setType(target.rot_type);
      item->setClientId(target.rot_type->client_id);
    }
    tile->markDirty();

    const EntityId id{target.pos, EntityType::Item, target.stack_index};
    if (selection.isSelected(id)) {
      selection.removeEntity(id);
      selection.addEntity(
          SelectionEntry::forItem(target.pos, target.stack_index,
                                  target.rotated_id));
    }
    ++rotated_count;
  }

  if (rotated_count == 0) {
    history.cancelOperation();
    return 0;
  }

  history.endOperation(map, &selection);
  session.notifyTilesMutated(affected_positions);
  return rotated_count;
}

} // namespace MapEditor::AppLogic
