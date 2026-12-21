#include "SelectionActions.h"
#include "Application/EditorSession.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Helpers/DoorResolveUtils.h"
#include "Brushes/Types/WallBrush.h"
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

namespace MapEditor::AppLogic {

using namespace Domain::Selection;

size_t SelectionActions::rotateSelection(EditorSession &session,
                                         bool clockwise) {
  auto *map = session.getMap();
  auto &selection = session.getSelectionService();
  if (!map || selection.isEmpty()) {
    return 0;
  }

  const auto *client_data = session.getClientData();
  auto *brush_system = session.getBrushSystem();
  auto *registry = brush_system ? &brush_system->getRegistry() : nullptr;
  const bool prefer_locked =
      brush_system && brush_system->getSettingsService().getLockDoors();
  const auto entries = selection.getAllEntries();
  const bool backwards = !clockwise;

  enum class RotateKind { Item, Door, Ground, Creature };
  struct RotateTarget {
    RotateKind kind = RotateKind::Item;
    Domain::Position pos;
    uint32_t stack_index = 0;
    uint16_t rotated_id = 0;
    const Domain::ItemType *rot_type = nullptr;
    Brushes::WallBrush *wall_brush = nullptr;
    Domain::Item *door_item = nullptr;
  };

  std::vector<RotateTarget> targets;
  std::unordered_set<Domain::Position> affected_set;

  auto resolveItemRotate = [&](const Domain::Item *item,
                               RotateTarget &out) -> bool {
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
  };

  for (const auto &entry : entries) {
    Domain::Tile *tile = map->getTile(entry.getPosition());
    if (!tile) {
      continue;
    }

    if (entry.getType() == EntityType::Item) {
      Domain::Item *item = tile->getItem(entry.getStackIndex());
      if (!item) {
        continue;
      }
      if (registry) {
        const auto door = Brushes::resolveDoorTarget(tile, registry, item);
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
      if (resolveItemRotate(item, t)) {
        targets.push_back(t);
        affected_set.insert(entry.getPosition());
      }
    } else if (entry.getType() == EntityType::Ground) {
      if (const Domain::Item *ground = tile->getGround()) {
        RotateTarget t{.kind = RotateKind::Ground, .pos = entry.getPosition()};
        if (resolveItemRotate(ground, t)) {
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

  if (targets.empty()) {
    return 0;
  }

  std::vector<Domain::Position> affected_positions(affected_set.begin(),
                                                   affected_set.end());
  auto &history = session.getHistoryManager();
  history.beginOperation("Rotate selection", Domain::History::ActionType::Other,
                         &selection);
  for (const auto &pos : affected_positions) {
    history.recordTileBefore(pos, map->getTile(pos));
  }

  size_t rotated_count = 0;
  Services::Selection::SelectionService::BatchScope batch(selection);
  for (const auto &target : targets) {
    Domain::Tile *tile = map->getTile(target.pos);
    if (!tile) {
      continue;
    }

    if (target.kind == RotateKind::Door) {
      if (!target.wall_brush ||
          !target.wall_brush->switchDoor(*map, *tile, target.door_item,
                                         prefer_locked)) {
        continue;
      }
      const EntityId id{target.pos, EntityType::Item, target.stack_index};
      if (selection.isSelected(id)) {
        const auto new_id =
            static_cast<uint16_t>(target.door_item->getServerId());
        selection.removeEntity(id);
        selection.addEntity(
            SelectionEntry::forItem(target.pos, target.stack_index, new_id));
      }
      tile->markDirty();
      ++rotated_count;
    } else if (target.kind == RotateKind::Item) {
      Domain::Item *item = tile->getItem(target.stack_index);
      if (!item) {
        continue;
      }
      item->setServerId(target.rotated_id);
      if (target.rot_type) {
        item->setType(target.rot_type);
        item->setClientId(target.rot_type->client_id);
      }
      tile->markDirty();
      const EntityId id{target.pos, EntityType::Item, target.stack_index};
      if (selection.isSelected(id)) {
        selection.removeEntity(id);
        selection.addEntity(SelectionEntry::forItem(
            target.pos, target.stack_index, target.rotated_id));
      }
      ++rotated_count;
    } else if (target.kind == RotateKind::Ground) {
      Domain::Item *ground = tile->getGround();
      if (!ground) {
        continue;
      }
      ground->setServerId(target.rotated_id);
      if (target.rot_type) {
        ground->setType(target.rot_type);
        ground->setClientId(target.rot_type->client_id);
      }
      tile->markDirty();
      const EntityId id{target.pos, EntityType::Ground, 0};
      if (selection.isSelected(id)) {
        selection.removeEntity(id);
        selection.addEntity(
            SelectionEntry::forGround(target.pos, target.rotated_id));
      }
      ++rotated_count;
    } else if (target.kind == RotateKind::Creature) {
      Domain::Creature *creature = tile->getCreature();
      if (!creature) {
        continue;
      }
      const int32_t old_dir = ((creature->direction % 4) + 4) % 4;
      const int32_t new_dir = (old_dir + (clockwise ? 1 : 3)) % 4;
      if (new_dir == old_dir) {
        continue;
      }
      creature->direction = new_dir;
      tile->markDirty();
      ++rotated_count;
    }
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
