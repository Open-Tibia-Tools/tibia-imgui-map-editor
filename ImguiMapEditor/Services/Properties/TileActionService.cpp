#include "Services/Properties/TileActionService.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/Helpers/DoorResolveUtils.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/BrushId.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Selection/SelectionService.h"
#include <algorithm>
#include <format>

namespace MapEditor::Services::Properties::TileActionService {

namespace {

using Domain::History::ActionType;
using Domain::Selection::EntityId;
using Domain::Selection::EntityType;
using Domain::Selection::SelectionEntry;

[[nodiscard]] uint16_t
resolveRotateTargetId(const Domain::ItemDefinitionStore *store,
                      const Domain::ItemType &type, uint16_t current_id,
                      bool backwards) noexcept {
  if (type.rotateTo == 0u || type.rotateTo == current_id) return 0u;
  if (!backwards || !store) return type.rotateTo;
  uint16_t cur = type.rotateTo;
  uint16_t prev = current_id;
  for (int steps = 0; steps < 16 && cur != 0u && cur != current_id; ++steps) {
    prev = cur;
    const Domain::ItemType *next = store->getItemTypeByServerId(cur);
    if (!next || next->rotateTo == 0u) break;
    cur = next->rotateTo;
  }
  return (cur == current_id && prev != current_id) ? prev : type.rotateTo;
}

void refreshSelectionServerId(Services::Selection::SelectionService *sel,
                              const Domain::Tile &tile,
                              const Domain::Item *item, uint16_t new_sid) {
  if (!sel || !item) return;
  const Domain::Position &pos = tile.getPosition();
  if (tile.getGround() == item) {
    const EntityId id{pos, EntityType::Ground, 0};
    if (sel->isSelected(id)) {
      sel->removeEntity(id);
      sel->addEntity(SelectionEntry::forGround(pos, new_sid));
    }
    return;
  }
  const auto &items = tile.getItems();
  for (size_t i = 0; i < items.size(); ++i) {
    if (items[i].get() == item) {
      const auto idx = static_cast<uint32_t>(i);
      const EntityId id{pos, EntityType::Item, idx};
      if (sel->isSelected(id)) {
        sel->removeEntity(id);
        sel->addEntity(SelectionEntry::forItem(pos, idx, new_sid));
      }
      return;
    }
  }
}

template <typename MutateFn>
PropertyApplyResult commitSingleTile(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *sel, Domain::Tile &tile,
    const Domain::Position &pos, const std::string &label, ActionType type,
    MutateFn &&mutate) {
  if (history) {
    history->beginOperation(label, type, sel);
    history->recordTileBefore(pos, &tile);
  }
  if (!mutate()) {
    if (history) history->cancelOperation();
    return {.applied = false, .target_missing = false};
  }
  tile.markDirty();
  map.markChanged();
  if (history) history->endOperation(&map, sel);
  return {.applied = true, .target_missing = false, .mutated_positions = {pos}};
}

template <typename Fn>
PropertyApplyResult applyWithDocument(Core::IMapDocumentView &doc, Fn &&fn) {
  Domain::ChunkedMap *map = doc.getMap();
  if (!map) return {.applied = false, .target_missing = true};
  PropertyApplyResult res = fn(*map);
  if (res.applied && !res.mutated_positions.empty()) {
    doc.notifyTilesMutated(res.mutated_positions);
  }
  return res;
}

} // namespace

bool isBorderItem(const Domain::Item &item,
                  const Domain::ItemDefinitionStore *item_store,
                  const Brushes::BrushRegistry *brushes) {
  const Domain::ItemType *type = item.getType();
  if (!type && item_store) {
    type = item_store->getItemTypeByServerId(item.getServerId());
  }
  if (!type && brushes && brushes->getClientDataService()) {
    type = brushes->getClientDataService()->getItemTypeByServerId(
        item.getServerId());
  }
  if (type && type->isGround()) {
    return false;
  }
  if (brushes) {
    if (Brushes::Helpers::isItemBorderBrushOwned(&item, *brushes) ||
        Brushes::Helpers::isItemGroundBorder(&item, *brushes)) {
      return true;
    }
    if (Brushes::Helpers::resolveNonRawOwner(&item, *brushes) != nullptr) {
      return false;
    }
  }
  return type != nullptr && type->isBorder();
}

TileStackSwapPlan planTileStackSwap(const Domain::ChunkedMap &map,
                                    const Domain::Position &pos, size_t index_a,
                                    size_t index_b) {
  TileStackSwapPlan plan{.pos = pos, .index_a = index_a, .index_b = index_b};
  const Domain::Tile *tile = map.getTile(pos);
  if (!tile || index_a >= tile->getItemCount() || index_b >= tile->getItemCount()) {
    plan.target_missing = true;
    return plan;
  }
  if (index_a == index_b) return plan;
  const Domain::Item *a = tile->getItem(index_a);
  const Domain::Item *b = tile->getItem(index_b);
  if (!a || !b) {
    plan.target_missing = true;
    return plan;
  }
  plan.instance_id_a = a->getInstanceId();
  plan.instance_id_b = b->getInstanceId();
  plan.has_changes = true;
  return plan;
}

TileStackMovePlan planTileStackMove(
    const Domain::ChunkedMap &map, const Domain::Position &pos,
    uint64_t item_instance_id, size_t target_index,
    const Domain::ItemDefinitionStore *item_store,
    const Brushes::BrushRegistry *brushes) {
  TileStackMovePlan plan{
      .pos = pos,
      .item_instance_id = item_instance_id,
      .target_index = target_index,
  };
  const Domain::Tile *tile = map.getTile(pos);
  if (!tile || item_instance_id == 0u) {
    plan.target_missing = true;
    return plan;
  }
  if (const Domain::Item *ground = tile->getGround();
      ground && ground->getInstanceId() == item_instance_id) {
    plan.blocked_by_ground = true;
    return plan;
  }

  const auto &items = tile->getItems();
  size_t src_index = items.size();
  for (size_t i = 0; i < items.size(); ++i) {
    if (items[i] && items[i]->getInstanceId() == item_instance_id) {
      src_index = i;
      break;
    }
  }
  if (src_index >= items.size()) {
    plan.target_missing = true;
    return plan;
  }

  plan.from_index = src_index;
  if (isBorderItem(*items[src_index], item_store, brushes)) {
    plan.blocked_by_border = true;
    plan.target_index = src_index;
    return plan;
  }

  // Clamp target_index inside the contiguous movable range containing src_index
  // so movable items never cross locked border items at the bottom (or top).
  size_t min_movable = src_index;
  while (min_movable > 0u && items[min_movable - 1u] &&
         !isBorderItem(*items[min_movable - 1u], item_store, brushes)) {
    --min_movable;
  }
  size_t max_movable = src_index;
  while (max_movable + 1u < items.size() && items[max_movable + 1u] &&
         !isBorderItem(*items[max_movable + 1u], item_store, brushes)) {
    ++max_movable;
  }

  const size_t clamped_target = std::clamp(target_index, min_movable, max_movable);
  plan.target_index = clamped_target;
  plan.has_changes = (clamped_target != src_index);
  return plan;
}

TileEntityDeletePlan planTileEntityDelete(const Domain::ChunkedMap &map,
                                          const PropertyTarget &target) {
  TileEntityDeletePlan plan{.target = target};
  const Domain::Tile *tile = target.isValid() ? map.getTile(target.pos) : nullptr;
  if (!tile) {
    plan.target_missing = true;
    return plan;
  }
  if (target.kind == PropertyTargetKind::Spawn && tile->getSpawn() &&
      tile->getSpawn()->getInstanceId() == target.instance_id) {
    plan.delete_kind = TileDeleteKind::Spawn;
  } else if (target.kind == PropertyTargetKind::Creature && tile->getCreature() &&
             tile->getCreature()->getInstanceId() == target.instance_id) {
    plan.delete_kind = TileDeleteKind::Creature;
  } else if (target.kind == PropertyTargetKind::Item) {
    if (tile->getGround() && tile->getGround()->getInstanceId() == target.instance_id) {
      plan.delete_kind = TileDeleteKind::Ground;
    } else {
      const auto &items = tile->getItems();
      for (size_t i = 0; i < items.size(); ++i) {
        if (items[i] && items[i]->getInstanceId() == target.instance_id) {
          plan.delete_kind = TileDeleteKind::StackedItem;
          plan.item_index = i;
          break;
        }
      }
    }
  }
  plan.has_changes = (plan.delete_kind != TileDeleteKind::None);
  plan.target_missing = !plan.has_changes;
  return plan;
}

TileFlagTogglePlan planTileFlagToggle(const Domain::ChunkedMap &map,
                                      const Domain::Position &pos,
                                      Domain::TileFlag flag,
                                      std::string_view flag_label) {
  TileFlagTogglePlan plan{.pos = pos, .flag = flag, .flag_label = std::string(flag_label)};
  const Domain::Tile *tile = map.getTile(pos);
  if (!tile) {
    plan.target_missing = true;
    return plan;
  }
  const Domain::TileFlag cur = tile->getFlags();
  plan.resulting_flags = cur;
  if (Domain::hasFlag(cur, flag)) {
    if (flag == Domain::TileFlag::ProtectionZone && tile->isHouseTile()) {
      plan.blocked_by_house_pz = true;
      return plan;
    }
    plan.enable = false;
    plan.resulting_flags = static_cast<Domain::TileFlag>(
        static_cast<uint16_t>(cur) & ~static_cast<uint16_t>(flag));
    plan.has_changes = true;
  } else if (!tile->hasGround()) {
    plan.blocked_missing_ground = true;
  } else {
    plan.enable = true;
    plan.resulting_flags = cur | flag;
    plan.has_changes = true;
  }
  return plan;
}

ItemRotatePlan planItemRotate(const Domain::ChunkedMap &map,
                              const PropertyTarget &target,
                              const Domain::ItemDefinitionStore *item_store,
                              bool backwards) {
  ItemRotatePlan plan{.target = target};
  const Domain::Item *item =
      (target.kind == PropertyTargetKind::Item && target.isValid())
          ? PropertyPlanner::findItemByInstanceId(map, target.pos, target.instance_id)
          : nullptr;
  if (!item) {
    plan.target_missing = true;
    return plan;
  }
  const Domain::ItemType *type =
      item->getType()
          ? item->getType()
          : (item_store ? item_store->getItemTypeByServerId(item->getServerId()) : nullptr);
  if (!type || item->getServerId() > 0xFFFFu) return plan;

  const uint16_t rot_id = resolveRotateTargetId(
      item_store, *type, static_cast<uint16_t>(item->getServerId()), backwards);
  if (rot_id == 0u || rot_id == item->getServerId()) return plan;

  const Domain::ItemType *rot_type =
      item_store ? item_store->getItemTypeByServerId(rot_id) : nullptr;
  if ((item_store && !rot_type) ||
      (!item_store && (item->getType() != nullptr || item->getClientId() != 0u))) {
    return plan;
  }
  plan.next_server_id = rot_id;
  plan.next_type = rot_type;
  plan.has_changes = true;
  return plan;
}

DoorSwitchPlan planDoorSwitch(const Domain::ChunkedMap &map,
                              const PropertyTarget &target,
                              const Brushes::BrushRegistry *brushes,
                              const Services::ClientDataService *client_data,
                              bool prefer_locked) {
  DoorSwitchPlan plan{.target = target, .prefer_locked = prefer_locked};
  const Domain::Tile *tile =
      (target.kind == PropertyTargetKind::Item && target.isValid()) ? map.getTile(target.pos)
                                                                    : nullptr;
  const Domain::Item *item =
      tile ? PropertyPlanner::findItemByInstanceId(*tile, target.instance_id) : nullptr;
  if (!tile || !item) {
    plan.target_missing = true;
    return plan;
  }
  if (item->getServerId() == 0u || item->getServerId() > 0xFFFFu) return plan;
  const uint16_t sid = static_cast<uint16_t>(item->getServerId());

  if (brushes) {
    if (const auto door = Brushes::resolveDoorTarget(tile, brushes, item);
        door.wallBrush && door.item == item) {
      if (const auto cur = door.wallBrush->findDoorForItem(sid)) {
        const auto align = door.wallBrush->getAlignmentForItem(sid).value_or(cur->alignment);
        const auto next = door.wallBrush->getDoorItemForAlign(
            align, cur->type, !cur->isOpen, prefer_locked);
        if (next && next->isOpen != cur->isOpen && next->getItem() != 0u && next->getItem() != sid) {
          plan.next_server_id = static_cast<uint16_t>(next->getItem());
          plan.use_wall_brush = true;
          plan.has_changes = true;
          return plan;
        }
      }
    }
  }
  if (client_data) {
    if (const uint16_t toggled = client_data->resolveToggledDoorId(sid);
        toggled != 0u && toggled != sid) {
      plan.next_server_id = toggled;
      plan.has_changes = true;
    }
  }
  return plan;
}

PropertyApplyResult applyTileStackSwap(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *sel, const TileStackSwapPlan &plan) {
  if (plan.target_missing) return {.applied = false, .target_missing = true};
  if (!plan.has_changes) return {.applied = false, .target_missing = false};
  Domain::Tile *tile = map.getTile(plan.pos);
  const Domain::Item *a = tile ? tile->getItem(plan.index_a) : nullptr;
  const Domain::Item *b = tile ? tile->getItem(plan.index_b) : nullptr;
  if (!tile || !a || !b ||
      (plan.instance_id_a != 0u && a->getInstanceId() != plan.instance_id_a) ||
      (plan.instance_id_b != 0u && b->getInstanceId() != plan.instance_id_b)) {
    return {.applied = false, .target_missing = true};
  }
  return commitSingleTile(map, history, sel, *tile, plan.pos, "Reorder item", ActionType::Reorder,
                          [&] {
    tile->swapItems(plan.index_a, plan.index_b);
    if (sel) {
      sel->onTileItemSwapped(plan.pos, static_cast<uint32_t>(plan.index_a),
                             static_cast<uint32_t>(plan.index_b));
    }
    return true;
  });
}

PropertyApplyResult applyTileStackMove(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *sel, const TileStackMovePlan &plan) {
  if (plan.target_missing) return {.applied = false, .target_missing = true};
  if (!plan.has_changes || plan.blocked_by_ground || plan.blocked_by_border) {
    return {.applied = false, .target_missing = false};
  }
  Domain::Tile *tile = map.getTile(plan.pos);
  const Domain::Item *src = tile ? tile->getItem(plan.from_index) : nullptr;
  if (!tile || !src || src->getInstanceId() != plan.item_instance_id ||
      plan.target_index >= tile->getItemCount()) {
    return {.applied = false, .target_missing = true};
  }
  if (plan.from_index == plan.target_index) {
    return {.applied = false, .target_missing = false};
  }

  return commitSingleTile(
      map, history, sel, *tile, plan.pos, "Reorder item",
      ActionType::Properties, [&] {
        auto moved = tile->removeItem(plan.from_index);
        if (!moved) {
          return false;
        }
        tile->insertItem(plan.target_index, std::move(moved));
        if (sel) {
          sel->onTileItemMoved(plan.pos,
                               static_cast<uint32_t>(plan.from_index),
                               static_cast<uint32_t>(plan.target_index));
        }
        return true;
      });
}

PropertyApplyResult applyTileEntityDelete(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *sel, const TileEntityDeletePlan &plan) {
  if (plan.target_missing || !plan.has_changes) {
    return {.applied = false, .target_missing = plan.target_missing};
  }
  Domain::Tile *tile = map.getTile(plan.target.pos);
  if (!tile) return {.applied = false, .target_missing = true};

  const uint64_t id = plan.target.instance_id;
  const bool alive =
      (plan.delete_kind == TileDeleteKind::Spawn && tile->getSpawn() &&
       tile->getSpawn()->getInstanceId() == id) ||
      (plan.delete_kind == TileDeleteKind::Creature && tile->getCreature() &&
       tile->getCreature()->getInstanceId() == id) ||
      (plan.delete_kind == TileDeleteKind::Ground && tile->getGround() &&
       tile->getGround()->getInstanceId() == id) ||
      (plan.delete_kind == TileDeleteKind::StackedItem && tile->getItem(plan.item_index) &&
       tile->getItem(plan.item_index)->getInstanceId() == id);
  if (!alive) return {.applied = false, .target_missing = true};

  const char *label = plan.delete_kind == TileDeleteKind::Spawn      ? "Delete spawn"
                      : plan.delete_kind == TileDeleteKind::Creature ? "Delete creature"
                                                                     : "Delete item";
  return commitSingleTile(map, history, sel, *tile, plan.target.pos, label, ActionType::Delete, [&] {
    if (plan.delete_kind == TileDeleteKind::Spawn) {
      tile->setSpawn(nullptr);
      if (auto *chunk = tile->getParentChunk()) chunk->invalidateSpawns();
      if (sel) sel->removeEntity(EntityId{plan.target.pos, EntityType::Spawn, 0});
    } else if (plan.delete_kind == TileDeleteKind::Creature) {
      tile->setCreature(nullptr);
      if (sel) sel->removeEntity(EntityId{plan.target.pos, EntityType::Creature, 0});
    } else if (plan.delete_kind == TileDeleteKind::Ground) {
      tile->setGround(nullptr);
      if (sel) sel->removeEntity(EntityId{plan.target.pos, EntityType::Ground, 0});
    } else if (plan.delete_kind == TileDeleteKind::StackedItem) {
      tile->removeItem(plan.item_index);
      if (sel) sel->onTileItemRemoved(plan.target.pos, static_cast<uint32_t>(plan.item_index));
    } else {
      return false;
    }
    return true;
  });
}

PropertyApplyResult applyTileFlagToggle(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *sel, const TileFlagTogglePlan &plan) {
  if (plan.target_missing) return {.applied = false, .target_missing = true};
  if (!plan.has_changes) return {.applied = false, .target_missing = false};
  Domain::Tile *tile = map.getTile(plan.pos);
  if (!tile) return {.applied = false, .target_missing = true};
  if ((plan.enable && !tile->hasGround()) ||
      (!plan.enable && plan.flag == Domain::TileFlag::ProtectionZone && tile->isHouseTile())) {
    return {.applied = false, .target_missing = false};
  }
  const std::string label = plan.flag_label.empty() ? std::string("Toggle tile flag")
                                                    : std::format("Toggle {}", plan.flag_label);
  return commitSingleTile(map, history, sel, *tile, plan.pos, label, ActionType::Properties, [&] {
    if (plan.enable) tile->addFlag(plan.flag);
    else {
      tile->removeFlag(plan.flag);
      tile->setZoneBrushId(plan.flag, Core::InvalidBrushId);
    }
    return true;
  });
}

PropertyApplyResult applyItemRotate(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *sel, const ItemRotatePlan &plan) {
  if (plan.target_missing || !plan.target.isValid()) return {.applied = false, .target_missing = true};
  if (!plan.has_changes) return {.applied = false, .target_missing = false};
  Domain::Tile *tile = map.getTile(plan.target.pos);
  Domain::Item *item =
      tile ? PropertyPlanner::findItemByInstanceIdMutable(*tile, plan.target.instance_id) : nullptr;
  if (!tile || !item) return {.applied = false, .target_missing = true};
  return commitSingleTile(map, history, sel, *tile, plan.target.pos, "Rotate item",
                          ActionType::Properties, [&] {
    item->setServerId(plan.next_server_id);
    if (plan.next_type) {
      item->setType(plan.next_type);
      item->setClientId(plan.next_type->client_id);
    }
    refreshSelectionServerId(sel, *tile, item, plan.next_server_id);
    return true;
  });
}

PropertyApplyResult applyDoorSwitch(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *sel, const DoorSwitchPlan &plan,
    Brushes::BrushRegistry *brushes, const Domain::ItemDefinitionStore *item_store) {
  if (plan.target_missing || !plan.target.isValid()) return {.applied = false, .target_missing = true};
  if (!plan.has_changes) return {.applied = false, .target_missing = false};
  Domain::Tile *tile = map.getTile(plan.target.pos);
  Domain::Item *item =
      tile ? PropertyPlanner::findItemByInstanceIdMutable(*tile, plan.target.instance_id) : nullptr;
  if (!tile || !item) return {.applied = false, .target_missing = true};

  return commitSingleTile(map, history, sel, *tile, plan.target.pos, "Switch door",
                          ActionType::Properties, [&] {
    bool switched = false;
    if (plan.use_wall_brush && brushes) {
      if (const auto d = Brushes::resolveDoorTarget(tile, brushes, item);
          d.wallBrush && d.item == item) {
        switched = d.wallBrush->switchDoor(map, *tile, item, plan.prefer_locked);
      }
    } else if (plan.next_server_id != 0u) {
      item->setServerId(plan.next_server_id);
      if (const auto *t = item_store ? item_store->getItemTypeByServerId(plan.next_server_id) : nullptr) {
        item->setType(t);
        item->setClientId(t->client_id);
      }
      switched = true;
    }
    if (switched) {
      refreshSelectionServerId(sel, *tile, item, static_cast<uint16_t>(item->getServerId()));
    }
    return switched;
  });
}

PropertyApplyResult applyTileStackSwap(Core::IMapDocumentView &doc, Core::ISessionHistoryView &hist,
                                       const TileStackSwapPlan &plan) {
  return applyWithDocument(doc, [&](Domain::ChunkedMap &m) { return applyTileStackSwap(m, &hist.getHistoryManager(), &hist.getSelectionService(), plan); });
}

PropertyApplyResult applyTileStackMove(Core::IMapDocumentView &doc, Core::ISessionHistoryView &hist,
                                       const TileStackMovePlan &plan) {
  return applyWithDocument(doc, [&](Domain::ChunkedMap &m) {
    return applyTileStackMove(m, &hist.getHistoryManager(),
                              &hist.getSelectionService(), plan);
  });
}

PropertyApplyResult applyTileEntityDelete(Core::IMapDocumentView &doc, Core::ISessionHistoryView &hist,
                                          const TileEntityDeletePlan &plan) {
  return applyWithDocument(doc, [&](Domain::ChunkedMap &m) { return applyTileEntityDelete(m, &hist.getHistoryManager(), &hist.getSelectionService(), plan); });
}

PropertyApplyResult applyTileFlagToggle(Core::IMapDocumentView &doc, Core::ISessionHistoryView &hist,
                                        const TileFlagTogglePlan &plan) {
  return applyWithDocument(doc, [&](Domain::ChunkedMap &m) { return applyTileFlagToggle(m, &hist.getHistoryManager(), &hist.getSelectionService(), plan); });
}

PropertyApplyResult applyItemRotate(Core::IMapDocumentView &doc, Core::ISessionHistoryView &hist,
                                    const ItemRotatePlan &plan) {
  return applyWithDocument(doc, [&](Domain::ChunkedMap &m) { return applyItemRotate(m, &hist.getHistoryManager(), &hist.getSelectionService(), plan); });
}

PropertyApplyResult applyDoorSwitch(Core::IMapDocumentView &doc, Core::ISessionHistoryView &hist,
                                    const DoorSwitchPlan &plan) {
  return applyWithDocument(doc, [&](Domain::ChunkedMap &m) {
    auto *bs = doc.getBrushSystem();
    const auto *cd = doc.getClientData();
    return applyDoorSwitch(m, &hist.getHistoryManager(), &hist.getSelectionService(), plan,
                           bs ? &bs->getRegistry() : nullptr, cd ? &cd->getItemDefinitionStore() : nullptr);
  });
}

} // namespace MapEditor::Services::Properties::TileActionService
