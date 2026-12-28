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
#include "Services/Properties/PropertyCommitHelpers.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Selection/SelectionService.h"
#include <algorithm>
#include <format>

namespace MapEditor::Services::Properties::TileActionService {

namespace {

using Detail::applyWithDocument;
using Detail::commitSingleTile;
using Detail::getItemStore;
using Detail::refreshSelectionServerId;
using Domain::History::ActionType;
using Domain::Selection::EntityId;
using Domain::Selection::EntityType;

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

[[nodiscard]] constexpr std::string_view stackBucketLabel(int bucket) noexcept {
  switch (bucket) {
  case 1: return "Bottom/Border (Order 1)";
  case 2: return "Bottom/Wall (Order 2)";
  case 3: return "Common (Order 0)";
  case 4: return "On-Top (Order 3)";
  default: return "Unknown";
  }
}

[[nodiscard]] std::pair<size_t, size_t> findContiguousBucketSpan(
    const std::vector<std::unique_ptr<Domain::Item>> &items, size_t index) noexcept {
  if (index >= items.size() || !items[index]) return {index, index};
  const int bucket = Domain::itemStackBucket(items[index]->getType());
  size_t begin = index, end = index + 1u;
  while (begin > 0u && items[begin - 1u] &&
         Domain::itemStackBucket(items[begin - 1u]->getType()) == bucket) --begin;
  while (end < items.size() && items[end] &&
         Domain::itemStackBucket(items[end]->getType()) == bucket) ++end;
  return {begin, end};
}

void repositionStackedItemIfTierChanged(Domain::Tile &tile,
                                        const Domain::Item *item) {
  const auto &stacked = tile.getItems();
  for (size_t i = 0; i < stacked.size(); ++i) {
    if (stacked[i].get() == item) {
      (void)tile.repositionItemIfTierChanged(i);
      break;
    }
  }
}

void clearConflictingPvpBrushIds(Domain::Tile &tile, Domain::TileFlag flag) {
  const Domain::TileFlag kept =
      Domain::resolveExclusivePvpFlag(flag & Domain::kExclusivePvpZoneFlags);
  if (kept == Domain::TileFlag::None) return;
  for (const Domain::TileFlag exclusive :
       {Domain::TileFlag::ProtectionZone, Domain::TileFlag::NoPvp, Domain::TileFlag::PvpZone}) {
    if (exclusive != kept) tile.setZoneBrushId(exclusive, Core::InvalidBrushId);
  }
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

PropertyTarget computeSurvivingTargetAfterDelete(
    const Domain::Tile *tile, const PropertyTarget &deleted) noexcept {
  if (!tile || !deleted.isValid()) {
    return {};
  }
  const Domain::Position pos = tile->getPosition();
  const auto &items = tile->getItems();
  auto makeItem = [&](const Domain::Item *it) noexcept -> PropertyTarget {
    return it ? PropertyTarget{PropertyTargetKind::Item, pos,
                               it->getInstanceId(), {}}
              : PropertyTarget{};
  };
  auto pickFallback = [&](bool skip_gnd, bool skip_cr,
                          bool skip_sp) noexcept -> PropertyTarget {
    for (size_t i = items.size(); i > 0u; --i) {
      if (items[i - 1u] &&
          (deleted.kind != PropertyTargetKind::Item ||
           items[i - 1u]->getInstanceId() != deleted.instance_id)) {
        return makeItem(items[i - 1u].get());
      }
    }
    if (!skip_gnd && tile->getGround()) {
      return makeItem(tile->getGround());
    }
    if (!skip_cr && tile->hasCreature()) {
      const Domain::Creature *fallback_cr = nullptr;
      tile->forEachCreature([&](const Domain::Creature &cr) {
        if (!fallback_cr &&
            (deleted.kind != PropertyTargetKind::Creature ||
             cr.getInstanceId() != deleted.instance_id)) {
          fallback_cr = &cr;
        }
      });
      if (fallback_cr) {
        return {PropertyTargetKind::Creature, pos,
                fallback_cr->getInstanceId(), {}};
      }
    }
    if (!skip_sp && tile->getSpawn()) {
      return {PropertyTargetKind::Spawn, pos,
              tile->getSpawn()->getInstanceId(), {}};
    }
    return {};
  };

  if (deleted.kind == PropertyTargetKind::Item) {
    if (tile->getGround() &&
        tile->getGround()->getInstanceId() == deleted.instance_id) {
      return pickFallback(true, false, false);
    }
    for (size_t i = 0; i < items.size(); ++i) {
      if (items[i] && items[i]->getInstanceId() == deleted.instance_id) {
        if (i + 1u < items.size() && items[i + 1u]) {
          return makeItem(items[i + 1u].get());
        }
        if (i > 0u && items[i - 1u]) {
          return makeItem(items[i - 1u].get());
        }
        return pickFallback(false, false, false);
      }
    }
  } else if (deleted.kind == PropertyTargetKind::Creature) {
    return pickFallback(false, true, false);
  } else if (deleted.kind == PropertyTargetKind::Spawn) {
    return pickFallback(false, false, true);
  }
  return {};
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
  const int bucket_a = Domain::itemStackBucket(a->getType());
  const int bucket_b = Domain::itemStackBucket(b->getType());
  if (bucket_a != bucket_b) {
    plan.blocked_by_stack_tier = true;
    plan.block_reason = std::format(
        "Cannot swap items across different stack tiers ({} vs {}).",
        stackBucketLabel(bucket_a), stackBucketLabel(bucket_b));
    return plan;
  }
  plan.instance_id_a = a->getInstanceId();
  plan.instance_id_b = b->getInstanceId();
  plan.has_changes = true;
  return plan;
}

TileStackMovePlan planTileStackMove(const Domain::ChunkedMap &map,
                                    const Domain::Position &pos,
                                    uint64_t item_instance_id, size_t target_index) {
  TileStackMovePlan plan{
      .pos = pos, .item_instance_id = item_instance_id, .target_index = target_index};
  const Domain::Tile *tile = map.getTile(pos);
  if (!tile || item_instance_id == 0u) { plan.target_missing = true; return plan; }
  if (const Domain::Item *ground = tile->getGround();
      ground && ground->getInstanceId() == item_instance_id) {
    plan.blocked_by_ground = true;
    return plan;
  }
  const auto &items = tile->getItems();
  size_t src_index = items.size();
  for (size_t i = 0; i < items.size(); ++i) {
    if (items[i] && items[i]->getInstanceId() == item_instance_id) { src_index = i; break; }
  }
  if (src_index >= items.size()) { plan.target_missing = true; return plan; }

  plan.from_index = src_index;
  const size_t clamped_target = std::min(target_index, items.size() - 1u);
  plan.target_index = clamped_target;
  const auto [bucket_begin, bucket_end] = findContiguousBucketSpan(items, src_index);
  if (clamped_target < bucket_begin || clamped_target >= bucket_end) {
    const int src_bucket = Domain::itemStackBucket(items[src_index]->getType());
    const int dst_bucket = Domain::itemStackBucket(
        items[clamped_target] ? items[clamped_target]->getType() : nullptr);
    plan.blocked_by_stack_tier = true;
    plan.block_reason = std::format(
        "Cannot move {} item into {} stack tier.",
        stackBucketLabel(src_bucket), stackBucketLabel(dst_bucket));
    return plan;
  }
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
  } else if (target.kind == PropertyTargetKind::Creature &&
             tile->findCreatureByInstanceId(target.instance_id) != nullptr) {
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
    plan.resulting_flags = cur & ~flag;
    plan.has_changes = true;
  } else if (!tile->hasGround()) {
    plan.blocked_missing_ground = true;
  } else {
    plan.enable = true;
    const Domain::TileFlag incoming_pvp = flag & Domain::kExclusivePvpZoneFlags;
    if (incoming_pvp != Domain::TileFlag::None) {
      plan.resulting_flags = (cur & ~Domain::kExclusivePvpZoneFlags) |
                             Domain::resolveExclusivePvpFlag(incoming_pvp) |
                             (flag & ~Domain::kExclusivePvpZoneFlags);
    } else {
      plan.resulting_flags = cur | flag;
    }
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
  if (!plan.has_changes || plan.blocked_by_stack_tier) {
    return {.applied = false, .target_missing = false};
  }
  Domain::Tile *tile = map.getTile(plan.pos);
  const Domain::Item *a = tile ? tile->getItem(plan.index_a) : nullptr;
  const Domain::Item *b = tile ? tile->getItem(plan.index_b) : nullptr;
  if (!tile || !a || !b ||
      (plan.instance_id_a != 0u && a->getInstanceId() != plan.instance_id_a) ||
      (plan.instance_id_b != 0u && b->getInstanceId() != plan.instance_id_b)) {
    return {.applied = false, .target_missing = true};
  }
  if (Domain::itemStackBucket(a->getType()) !=
      Domain::itemStackBucket(b->getType())) {
    return {.applied = false, .target_missing = false};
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
  if (!plan.has_changes || plan.blocked_by_ground || plan.blocked_by_stack_tier) {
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
  const auto [bucket_begin, bucket_end] =
      findContiguousBucketSpan(tile->getItems(), plan.from_index);
  if (plan.target_index < bucket_begin || plan.target_index >= bucket_end) {
    return {.applied = false, .target_missing = false};
  }

  return commitSingleTile(
      map, history, sel, *tile, plan.pos, "Reorder item",
      ActionType::Reorder, [&] {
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
      (plan.delete_kind == TileDeleteKind::Creature &&
       tile->findCreatureByInstanceId(id) != nullptr) ||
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
      (void)tile->removeCreatureByInstanceId(id);
      if (sel && !tile->hasCreature()) {
        sel->removeEntity(EntityId{plan.target.pos, EntityType::Creature, 0});
      }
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
    if (plan.enable) {
      tile->addFlag(plan.flag);
      clearConflictingPvpBrushIds(*tile, plan.flag);
    } else {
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
    repositionStackedItemIfTierChanged(*tile, item);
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
      repositionStackedItemIfTierChanged(*tile, item);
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

PropertyApplyResult applyDoorSwitch(
    Core::IMapDocumentView &doc, Core::ISessionHistoryView &hist,
    const DoorSwitchPlan &plan, Brushes::BrushRegistry *fallback_brushes,
    const Domain::ItemDefinitionStore *fallback_store) {
  return applyWithDocument(doc, [&](Domain::ChunkedMap &m) {
    auto *bs = doc.getBrushSystem();
    Brushes::BrushRegistry *reg = bs ? &bs->getRegistry() : fallback_brushes;
    const Domain::ItemDefinitionStore *store = getItemStore(doc);
    if (!store) store = fallback_store;
    return applyDoorSwitch(m, &hist.getHistoryManager(),
                           &hist.getSelectionService(), plan, reg, store);
  });
}

} // namespace MapEditor::Services::Properties::TileActionService
