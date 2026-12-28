#include "SelectionActions.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Helpers/DoorResolveUtils.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ItemRotationUtils.h"
#include "Services/Selection/SelectionService.h"
#include <unordered_set>
#include <vector>

namespace MapEditor::Services::Selection {

using Domain::Selection::EntityId;
using Domain::Selection::EntityType;
using Domain::Selection::SelectionEntry;

namespace {

enum class RotateKind { Item, Door, Ground, Creature };

struct RotateTarget {
  RotateKind kind = RotateKind::Item;
  Domain::Position pos;
  uint32_t stack_index = 0;
  uint16_t rotated_id = 0;
  const Domain::ItemType *rot_type = nullptr;
  ::MapEditor::Brushes::WallBrush *wall_brush = nullptr;
  Domain::Item *door_item = nullptr;
};

bool resolveItemRotate(const ClientDataService *client_data,
                       const Domain::Item *item, bool backwards,
                       RotateTarget &out) {
  const Domain::ItemType *type = item->getType();
  if (!type && client_data) {
    type = client_data->getItemTypeByServerId(
        static_cast<uint16_t>(item->getServerId()));
  }
  if (!type) {
    return false;
  }
  const uint16_t rot_id = Services::resolveRotateTarget(
      client_data, *type, static_cast<uint16_t>(item->getServerId()),
      backwards);
  if (rot_id == 0) {
    return false;
  }
  const Domain::ItemType *rot_type = nullptr;
  if (client_data) {
    rot_type = client_data->getItemTypeByServerId(rot_id);
    if (!rot_type) {
      return false;
    }
  } else if (item->getType() != nullptr || item->getClientId() != 0) {
    return false;
  }
  out.rotated_id = rot_id;
  out.rot_type = rot_type;
  return true;
}

std::vector<RotateTarget> collectRotateTargets(
    Domain::ChunkedMap &map, const std::vector<SelectionEntry> &entries,
    const ClientDataService *client_data, ::MapEditor::Brushes::BrushRegistry *registry,
    bool backwards, std::unordered_set<Domain::Position> &affected_set) {
  std::vector<RotateTarget> targets;
  for (const auto &entry : entries) {
    Domain::Tile *tile = map.getTile(entry.getPosition());
    if (!tile) {
      continue;
    }

    if (entry.getType() == EntityType::Item) {
      Domain::Item *item = tile->getItem(entry.getStackIndex());
      if (!item) {
        continue;
      }
      if (registry) {
        const auto door = ::MapEditor::Brushes::resolveDoorTarget(tile, registry, item);
        if (door.wallBrush && door.item == item) {
          targets.push_back({.kind = RotateKind::Door,
                             .pos = entry.getPosition(),
                             .stack_index = entry.getStackIndex(),
                             .wall_brush = door.wallBrush,
                             .door_item = door.item});
          affected_set.insert(entry.getPosition());
          continue;
        }
      }
      RotateTarget t{.kind = RotateKind::Item,
                     .pos = entry.getPosition(),
                     .stack_index = entry.getStackIndex()};
      if (resolveItemRotate(client_data, item, backwards, t)) {
        targets.push_back(t);
        affected_set.insert(entry.getPosition());
      }
    } else if (entry.getType() == EntityType::Ground) {
      if (const Domain::Item *ground = tile->getGround()) {
        RotateTarget t{.kind = RotateKind::Ground, .pos = entry.getPosition()};
        if (resolveItemRotate(client_data, ground, backwards, t)) {
          targets.push_back(t);
          affected_set.insert(entry.getPosition());
        }
      }
    } else if (entry.getType() == EntityType::Creature && tile->hasCreature()) {
      targets.push_back(
          {.kind = RotateKind::Creature, .pos = entry.getPosition()});
      affected_set.insert(entry.getPosition());
    }
  }
  return targets;
}

bool applyRotateTarget(Domain::ChunkedMap &map, SelectionService &selection,
                       const RotateTarget &target, bool clockwise,
                       bool prefer_locked) {
  Domain::Tile *tile = map.getTile(target.pos);
  if (!tile) {
    return false;
  }

  if (target.kind == RotateKind::Door) {
    if (!target.wall_brush ||
        !target.wall_brush->switchDoor(map, *tile, target.door_item,
                                       prefer_locked)) {
      return false;
    }
    const EntityId id{target.pos, EntityType::Item, target.stack_index};
    if (selection.isSelected(id)) {
      const bool was_whole = selection.isWholeTileSelected(target.pos);
      const auto new_id =
          static_cast<uint16_t>(target.door_item->getServerId());
      selection.removeEntity(id);
      selection.addEntity(
          SelectionEntry::forItem(target.pos, target.stack_index, new_id));
      if (was_whole) {
        selection.markWholeTile(target.pos);
      }
    }
    tile->markDirty();
    return true;
  }

  if (target.kind == RotateKind::Item) {
    Domain::Item *item = tile->getItem(target.stack_index);
    if (!item) {
      return false;
    }
    item->setServerId(target.rotated_id);
    if (target.rot_type) {
      item->setType(target.rot_type);
      item->setClientId(target.rot_type->client_id);
    }
    const size_t next_index =
        tile->repositionItemIfTierChanged(target.stack_index);
    tile->markDirty();
    const EntityId id{target.pos, EntityType::Item, target.stack_index};
    if (selection.isSelected(id)) {
      const bool was_whole = selection.isWholeTileSelected(target.pos);
      selection.removeEntity(id);
      selection.addEntity(SelectionEntry::forItem(
          target.pos, static_cast<uint32_t>(next_index), target.rotated_id));
      if (was_whole) {
        selection.markWholeTile(target.pos);
      }
    }
    return true;
  }

  if (target.kind == RotateKind::Ground) {
    Domain::Item *ground = tile->getGround();
    if (!ground) {
      return false;
    }
    ground->setServerId(target.rotated_id);
    if (target.rot_type) {
      ground->setType(target.rot_type);
      ground->setClientId(target.rot_type->client_id);
    }
    tile->markDirty();
    const EntityId id{target.pos, EntityType::Ground, 0};
    if (selection.isSelected(id)) {
      const bool was_whole = selection.isWholeTileSelected(target.pos);
      selection.removeEntity(id);
      selection.addEntity(
          SelectionEntry::forGround(target.pos, target.rotated_id));
      if (was_whole) {
        selection.markWholeTile(target.pos);
      }
    }
    return true;
  }

  if (target.kind == RotateKind::Creature) {
    if (!tile->hasCreature()) {
      return false;
    }
    bool rotated_any = false;
    tile->forEachCreatureMutable([&](Domain::Creature &creature) {
      const int32_t old_dir = ((creature.direction % 4) + 4) % 4;
      const int32_t new_dir = (old_dir + (clockwise ? 1 : 3)) % 4;
      if (new_dir != old_dir) {
        creature.direction = new_dir;
        rotated_any = true;
      }
    });
    if (rotated_any) {
      tile->markDirty();
    }
    return rotated_any;
  }

  return false;
}

} // namespace

size_t SelectionActions::rotateSelection(Core::IMapDocumentView &document,
                                         Core::ISessionHistoryView &history_view,
                                         bool clockwise) {
  auto *map = document.getMap();
  auto &selection = history_view.getSelectionService();
  if (!map || selection.isEmpty()) {
    return 0;
  }

  const auto *client_data = document.getClientData();
  auto *brush_system = document.getBrushSystem();
  auto *registry = brush_system ? &brush_system->getRegistry() : nullptr;
  const bool prefer_locked =
      brush_system && brush_system->getSettingsService().getLockDoors();
  const bool backwards = !clockwise;

  std::unordered_set<Domain::Position> affected_set;
  const auto targets = collectRotateTargets(
      *map, selection.getAllEntries(), client_data, registry, backwards,
      affected_set);
  if (targets.empty()) {
    return 0;
  }

  std::vector<Domain::Position> affected_positions(affected_set.begin(),
                                                   affected_set.end());
  auto &history = history_view.getHistoryManager();
  history.beginOperation("Rotate selection", Domain::History::ActionType::Other,
                         &selection);
  for (const auto &pos : affected_positions) {
    history.recordTileBefore(pos, map->getTile(pos));
  }

  size_t rotated_count = 0;
  SelectionService::BatchScope batch(selection);
  for (const auto &target : targets) {
    if (applyRotateTarget(*map, selection, target, clockwise, prefer_locked)) {
      ++rotated_count;
    }
  }

  if (rotated_count == 0) {
    history.cancelOperation();
    return 0;
  }

  history.endOperation(map, &selection);
  document.notifyTilesMutated(affected_positions);
  return rotated_count;
}

} // namespace MapEditor::Services::Selection
