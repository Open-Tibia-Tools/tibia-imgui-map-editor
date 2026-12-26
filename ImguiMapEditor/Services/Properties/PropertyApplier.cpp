#include "Services/Properties/PropertyApplier.h"

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/ItemFactory.h"
#include "Services/Selection/SelectionService.h"
#include <algorithm>
#include <utility>

namespace MapEditor::Services::Properties::PropertyApplier {

namespace {

using Domain::History::ActionType;
using Domain::Selection::EntityId;
using Domain::Selection::EntityType;
using Domain::Selection::SelectionEntry;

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

[[nodiscard]] bool itemContainsPointer(const Domain::Item *root,
                                       const Domain::Item *target) noexcept {
  if (!root || !target) return false;
  if (root == target) return true;
  if (!root->isContainer()) return false;
  for (const auto &child : root->getContainerItems()) {
    if (itemContainsPointer(child.get(), target)) return true;
  }
  return false;
}

template <typename MutateFn>
PropertyApplyResult commitSingleTile(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *selection, Domain::Tile &tile,
    const Domain::Position &pos, const std::string &label, ActionType type,
    MutateFn &&mutate) {
  if (history) {
    history->beginOperation(label, type, selection);
    history->recordTileBefore(pos, &tile);
  }
  if (!mutate()) {
    if (history) history->cancelOperation();
    return {.applied = false, .target_missing = false};
  }
  tile.markDirty();
  map.markChanged();
  if (history) history->endOperation(&map, selection);
  return {.applied = true, .target_missing = false, .mutated_positions = {pos}};
}

template <typename Fn>
PropertyApplyResult applyWithDocument(Core::IMapDocumentView &document,
                                      Fn &&fn) {
  Domain::ChunkedMap *map = document.getMap();
  if (!map) return {.applied = false, .target_missing = true};
  PropertyApplyResult result = fn(*map);
  if (result.applied && !result.mutated_positions.empty()) {
    document.notifyTilesMutated(result.mutated_positions);
  }
  return result;
}

const Domain::ItemDefinitionStore *
getItemStore(const Core::IMapDocumentView &document) noexcept {
  const auto *client = document.getClientData();
  return client ? &client->getItemDefinitionStore() : nullptr;
}

} // namespace

PropertyApplyResult applyItemEdit(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *selection,
    const ItemPropertyPlan &plan,
    const Domain::ItemDefinitionStore *item_store) {
  if (plan.target_missing || !plan.target.isValid() ||
      plan.target.kind != PropertyTargetKind::Item) {
    return {.applied = false, .target_missing = true};
  }
  Domain::Tile *tile = map.getTile(plan.target.pos);
  Domain::Item *item =
      tile ? PropertyPlanner::findItemByInstanceIdMutable(*tile, plan.target.instance_id)
           : nullptr;
  if (!tile || !item) return {.applied = false, .target_missing = true};
  if (!plan.has_changes) return {.applied = false, .target_missing = false};

  return commitSingleTile(
      map, history, selection, *tile, plan.target.pos, "Edit item properties",
      ActionType::Properties, [&] {
        if (!PropertyPlanner::applyItemPlanToItem(*item, plan, item_store)) {
          return false;
        }
        if (plan.update_server_id && plan.server_id != 0u) {
          refreshSelectionServerId(selection, *tile, item, plan.server_id);
        }
        return true;
      });
}

PropertyApplyResult applyCreatureEdit(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *selection,
    const CreaturePropertyPlan &plan) {
  if (plan.target_missing || !plan.target.isValid() ||
      plan.target.kind != PropertyTargetKind::Creature) {
    return {.applied = false, .target_missing = true};
  }
  Domain::Tile *tile = map.getTile(plan.target.pos);
  Domain::Creature *creature = tile ? tile->getCreature() : nullptr;
  if (!tile || !creature || creature->getInstanceId() != plan.target.instance_id) {
    return {.applied = false, .target_missing = true};
  }
  if (!plan.has_changes) return {.applied = false, .target_missing = false};

  return commitSingleTile(
      map, history, selection, *tile, plan.target.pos, "Edit creature properties",
      ActionType::Properties, [&] {
        creature->spawn_time = plan.spawn_time;
        creature->direction = plan.direction;
        return true;
      });
}

PropertyApplyResult applySpawnEdit(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *selection,
    const SpawnPropertyPlan &plan) {
  if (plan.target_missing || !plan.target.isValid() ||
      plan.target.kind != PropertyTargetKind::Spawn) {
    return {.applied = false, .target_missing = true};
  }
  Domain::Tile *tile = map.getTile(plan.target.pos);
  Domain::Spawn *spawn = tile ? tile->getSpawn() : nullptr;
  if (!tile || !spawn || spawn->getInstanceId() != plan.target.instance_id) {
    return {.applied = false, .target_missing = true};
  }
  if (!plan.has_changes) return {.applied = false, .target_missing = false};

  struct VerifiedCreatureDelete {
    Domain::Position pos{};
    Domain::Tile *tile = nullptr;
    uint64_t instance_id = 0;
  };
  std::vector<VerifiedCreatureDelete> verified_deletes;
  verified_deletes.reserve(plan.creature_deletes.size());
  for (const auto &del : plan.creature_deletes) {
    Domain::Tile *ctile = map.getTile(del.pos);
    Domain::Creature *creature = ctile ? ctile->getCreature() : nullptr;
    if (!ctile || !creature || creature->getInstanceId() != del.instance_id) {
      continue;
    }
    const bool duplicate = std::ranges::any_of(
        verified_deletes, [&](const VerifiedCreatureDelete &vd) noexcept {
          return vd.pos == del.pos && vd.instance_id == del.instance_id;
        });
    if (!duplicate) {
      verified_deletes.push_back(VerifiedCreatureDelete{
          .pos = del.pos,
          .tile = ctile,
          .instance_id = del.instance_id,
      });
    }
  }

  struct VerifiedCreatureEdit {
    Domain::Position pos{};
    Domain::Tile *tile = nullptr;
    Domain::Creature *creature = nullptr;
    int32_t spawn_time = Config::Spawn::DEFAULT_SPAWN_TIME;
  };
  std::vector<VerifiedCreatureEdit> verified_creatures;
  verified_creatures.reserve(plan.creature_changes.size());
  for (const auto &change : plan.creature_changes) {
    const bool deleted_in_same_plan = std::ranges::any_of(
        verified_deletes, [&](const VerifiedCreatureDelete &vd) noexcept {
          return vd.pos == change.pos && vd.instance_id == change.instance_id;
        });
    if (deleted_in_same_plan) {
      continue;
    }
    Domain::Tile *ctile = map.getTile(change.pos);
    Domain::Creature *creature = ctile ? ctile->getCreature() : nullptr;
    if (!ctile || !creature ||
        creature->getInstanceId() != change.instance_id) {
      continue;
    }
    const int32_t clamped_time = std::clamp(
        change.spawn_time, Config::Spawn::MIN_SPAWN_TIME,
        Config::Spawn::MAX_SPAWN_TIME);
    if (creature->spawn_time == clamped_time) {
      continue;
    }
    verified_creatures.push_back(VerifiedCreatureEdit{
        .pos = change.pos,
        .tile = ctile,
        .creature = creature,
        .spawn_time = clamped_time,
    });
  }

  const bool apply_spawn = plan.spawn_changed;
  if (!apply_spawn && verified_creatures.empty() && verified_deletes.empty()) {
    return {.applied = false, .target_missing = false};
  }

  std::vector<Domain::Position> mutated_positions;
  mutated_positions.reserve(verified_creatures.size() +
                            verified_deletes.size() +
                            (apply_spawn ? 1u : 0u));
  auto addMutatedPos = [&](const Domain::Position &pos) {
    if (std::ranges::find(mutated_positions, pos) == mutated_positions.end()) {
      mutated_positions.push_back(pos);
    }
  };

  if (history) {
    history->beginOperation("Edit spawn properties", ActionType::Properties,
                            selection);
    if (apply_spawn) {
      history->recordTileBefore(plan.target.pos, tile);
    }
    for (const auto &vc : verified_creatures) {
      history->recordTileBefore(vc.pos, vc.tile);
    }
    for (const auto &vd : verified_deletes) {
      history->recordTileBefore(vd.pos, vd.tile);
    }
  }

  if (apply_spawn) {
    spawn->radius = plan.radius;
    spawn->npc_radius = plan.npc_radius;
    if (auto *chunk = tile->getParentChunk()) chunk->invalidateSpawns();
    tile->markDirty();
    addMutatedPos(plan.target.pos);
  }
  for (const auto &vc : verified_creatures) {
    vc.creature->spawn_time = vc.spawn_time;
    vc.tile->markDirty();
    addMutatedPos(vc.pos);
  }
  for (const auto &vd : verified_deletes) {
    vd.tile->setCreature(nullptr);
    if (selection) {
      selection->removeEntity(EntityId{vd.pos, EntityType::Creature, 0});
    }
    vd.tile->markDirty();
    addMutatedPos(vd.pos);
  }

  map.markChanged();
  if (history) {
    history->endOperation(&map, selection);
  }
  return {.applied = true,
          .target_missing = false,
          .mutated_positions = std::move(mutated_positions)};
}

PropertyApplyResult addContainerItem(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, uint64_t container_instance_id,
    uint16_t server_id, const Domain::ItemDefinitionStore *item_store,
    std::optional<size_t> insert_index) {
  if (container_instance_id == 0u || server_id == 0u) {
    return {.applied = false, .target_missing = (container_instance_id == 0u)};
  }
  Domain::Tile *tile = map.getTile(pos);
  Domain::Item *container =
      tile ? PropertyPlanner::findItemByInstanceIdMutable(*tile, container_instance_id)
           : nullptr;
  if (!tile || !container) return {.applied = false, .target_missing = true};

  const Domain::ItemType *type =
      item_store ? item_store->getItemTypeByServerId(server_id) : nullptr;
  if (type != nullptr && !type->isPickupable()) {
    return {.applied = false,
            .target_missing = false,
            .rejected_not_pickupable = true};
  }
  const uint16_t cap = ContainerEditSession::resolveContainerCapacity(*container, item_store);
  if (std::as_const(*container).getContainerItems().size() >= cap) {
    return {.applied = false, .target_missing = false};
  }
  auto child = ItemFactory::create(server_id, type);
  if (!child) return {.applied = false, .target_missing = false};

  return commitSingleTile(
      map, history, nullptr, *tile, pos, "Add container item", ActionType::Properties, [&] {
        tile->addContainerItem(*container, std::move(child));
        auto &children = container->getContainerItems();
        if (insert_index.has_value() && *insert_index + 1u < children.size()) {
          std::rotate(children.begin() + static_cast<std::ptrdiff_t>(*insert_index),
                      children.end() - 1, children.end());
        }
        return true;
      });
}

PropertyApplyResult removeContainerItem(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, uint64_t container_instance_id,
    size_t child_index) {
  Domain::Tile *tile = container_instance_id != 0u ? map.getTile(pos) : nullptr;
  Domain::Item *container =
      tile ? PropertyPlanner::findItemByInstanceIdMutable(*tile, container_instance_id)
           : nullptr;
  if (!tile || !container) return {.applied = false, .target_missing = true};
  if (child_index >= std::as_const(*container).getContainerItems().size()) {
    return {.applied = false, .target_missing = false};
  }

  return commitSingleTile(
      map, history, nullptr, *tile, pos, "Remove container item", ActionType::Properties, [&] {
        auto &children = container->getContainerItems();
        children.erase(children.begin() + static_cast<std::ptrdiff_t>(child_index));
        return true;
      });
}

PropertyApplyResult moveContainerItem(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, uint64_t src_container_instance_id,
    size_t src_index, uint64_t dst_container_instance_id, size_t dst_index,
    const Domain::ItemDefinitionStore *item_store) {
  Domain::Tile *tile = (src_container_instance_id != 0u && dst_container_instance_id != 0u)
                           ? map.getTile(pos)
                           : nullptr;
  Domain::Item *src =
      tile ? PropertyPlanner::findItemByInstanceIdMutable(*tile, src_container_instance_id)
           : nullptr;
  Domain::Item *dst =
      tile ? PropertyPlanner::findItemByInstanceIdMutable(*tile, dst_container_instance_id)
           : nullptr;
  if (!tile || !src || !dst) return {.applied = false, .target_missing = true};

  const size_t src_size = std::as_const(*src).getContainerItems().size();
  if (src_index >= src_size) return {.applied = false, .target_missing = false};
  if (itemContainsPointer(std::as_const(*src).getContainerItems()[src_index].get(), dst)) {
    return {.applied = false, .target_missing = false};
  }

  size_t final_dst = 0u;
  if (src == dst) {
    final_dst = std::min(dst_index, src_size - 1u);
    if (final_dst == src_index) return {.applied = false, .target_missing = false};
  } else {
    const uint16_t cap = ContainerEditSession::resolveContainerCapacity(*dst, item_store);
    const size_t dst_size = std::as_const(*dst).getContainerItems().size();
    if (dst_size >= cap) return {.applied = false, .target_missing = false};
    final_dst = std::min(dst_index, dst_size);
  }

  return commitSingleTile(
      map, history, nullptr, *tile, pos, "Move container item", ActionType::Properties, [&] {
        auto &src_children = src->getContainerItems();
        auto moved = std::move(src_children[src_index]);
        src_children.erase(src_children.begin() + static_cast<std::ptrdiff_t>(src_index));
        auto &dst_children = dst->getContainerItems();
        dst_children.insert(dst_children.begin() + static_cast<std::ptrdiff_t>(final_dst),
                            std::move(moved));
        return true;
      });
}

PropertyApplyResult applyContainerSessionCommit(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const ContainerEditSession &session) {
  if (!session.isOpen() || session.getRootInstanceId() == 0u) {
    return {.applied = false, .target_missing = true};
  }
  const Domain::Position &pos = session.getTilePosition();
  Domain::Tile *tile = map.getTile(pos);
  Domain::Item *live_root =
      tile ? PropertyPlanner::findItemByInstanceIdMutable(*tile, session.getRootInstanceId())
           : nullptr;
  if (!tile || !live_root) return {.applied = false, .target_missing = true};
  if (!session.hasChanges(map)) return {.applied = false, .target_missing = false};

  auto cloned_root = session.cloneWorkingRootPreservingIds();
  if (!cloned_root) return {.applied = false, .target_missing = true};

  return commitSingleTile(
      map, history, nullptr, *tile, pos, "Edit container properties", ActionType::Properties, [&] {
        std::vector<std::unique_ptr<Domain::Item>> new_children;
        if (cloned_root->isContainer()) {
          new_children = std::move(cloned_root->getContainerItems());
          cloned_root->clearContainerItems();
        }
        const uint64_t saved_root_id = live_root->getInstanceId();
        *live_root = *cloned_root;
        live_root->setInstanceId(saved_root_id);
        for (auto &child : new_children) {
          if (child) tile->addContainerItem(*live_root, std::move(child));
        }
        return true;
      });
}

// === Session-View Overloads ===

PropertyApplyResult applyItemEdit(Core::IMapDocumentView &doc, Core::ISessionHistoryView &hist,
                                  const ItemPropertyPlan &plan) {
  return applyWithDocument(doc, [&](Domain::ChunkedMap &m) {
    return applyItemEdit(m, &hist.getHistoryManager(), &hist.getSelectionService(), plan,
                         getItemStore(doc));
  });
}

PropertyApplyResult applyCreatureEdit(Core::IMapDocumentView &doc, Core::ISessionHistoryView &hist,
                                      const CreaturePropertyPlan &plan) {
  return applyWithDocument(doc, [&](Domain::ChunkedMap &m) {
    return applyCreatureEdit(m, &hist.getHistoryManager(), &hist.getSelectionService(), plan);
  });
}

PropertyApplyResult applySpawnEdit(Core::IMapDocumentView &doc, Core::ISessionHistoryView &hist,
                                   const SpawnPropertyPlan &plan) {
  return applyWithDocument(doc, [&](Domain::ChunkedMap &m) {
    return applySpawnEdit(m, &hist.getHistoryManager(), &hist.getSelectionService(), plan);
  });
}

PropertyApplyResult addContainerItem(Core::IMapDocumentView &doc, Core::ISessionHistoryView &hist,
                                     const Domain::Position &pos, uint64_t container_id,
                                     uint16_t server_id, std::optional<size_t> insert_index) {
  return applyWithDocument(doc, [&](Domain::ChunkedMap &m) {
    return addContainerItem(m, &hist.getHistoryManager(), pos, container_id, server_id,
                            getItemStore(doc), insert_index);
  });
}

PropertyApplyResult removeContainerItem(Core::IMapDocumentView &doc, Core::ISessionHistoryView &hist,
                                        const Domain::Position &pos, uint64_t container_id,
                                        size_t child_index) {
  return applyWithDocument(doc, [&](Domain::ChunkedMap &m) {
    return removeContainerItem(m, &hist.getHistoryManager(), pos, container_id, child_index);
  });
}

PropertyApplyResult moveContainerItem(Core::IMapDocumentView &doc, Core::ISessionHistoryView &hist,
                                      const Domain::Position &pos, uint64_t src_container_id,
                                      size_t src_index, uint64_t dst_container_id,
                                      size_t dst_index) {
  return applyWithDocument(doc, [&](Domain::ChunkedMap &m) {
    return moveContainerItem(m, &hist.getHistoryManager(), pos, src_container_id, src_index,
                             dst_container_id, dst_index, getItemStore(doc));
  });
}

PropertyApplyResult applyContainerSessionCommit(Core::IMapDocumentView &doc,
                                                Core::ISessionHistoryView &hist,
                                                const ContainerEditSession &session) {
  return applyWithDocument(doc, [&](Domain::ChunkedMap &m) {
    return applyContainerSessionCommit(m, &hist.getHistoryManager(), session);
  });
}

} // namespace MapEditor::Services::Properties::PropertyApplier
