#pragma once

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/Map/EntityPropertyService.h"
#include "Services/Selection/SelectionService.h"
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

namespace EntityPropertyBrowseTileTests {

inline void requireCheck(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

inline void testZeroAllocTraversalAndContainerChildStamping() {
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services::Map;

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  History::HistoryManager history;

  ItemType plainType{};
  plainType.server_id = 2148;
  plainType.group = ItemGroup::None;

  ItemType bagType{};
  bagType.server_id = 1988;
  bagType.group = ItemGroup::Container;
  bagType.volume = 20;

  ItemDefinitionStore store;
  store.setItems({plainType, bagType});

  const Position pos{4, 4, 7};
  auto *tile = map.getOrCreateTile(pos);
  auto plain = std::make_unique<Item>(2148);
  plain->setType(store.getItemTypeByServerId(2148));
  tile->addItemDirect(std::move(plain));

  auto bag = std::make_unique<Item>(1988);
  bag->setType(store.getItemTypeByServerId(1988));
  tile->addItemDirect(std::move(bag));

  const Item *plainItem = tile->getItem(0);
  const uint64_t plainId = plainItem->getInstanceId();
  requireCheck(plainId != 0u && !plainItem->hasExtendedAttributes(),
               "Fresh plain item must start without ExtendedAttributes");

  // Scanning, liveness checks, failed container removal, and non-door door_id
  // edits must NEVER allocate ExtendedAttributes on plain non-container items.
  requireCheck(EntityPropertyService::findItem(&map, pos, 999999ULL) == nullptr,
               "Lookup miss must return nullptr");
  requireCheck(!plainItem->hasExtendedAttributes(),
               "findItem miss must not allocate ExtendedAttributes on plain item");

  requireCheck(EntityPropertyService::findItem(&map, pos, plainId) == plainItem &&
                   EntityPropertyService::isItemAlive(&map, pos, plainId),
               "findItem/isItemAlive must locate live plain item");
  requireCheck(!plainItem->hasExtendedAttributes(),
               "findItem/isItemAlive must not allocate ExtendedAttributes on plain item");

  const auto nonContainerRm = EntityPropertyService::removeContainerItem(
      map, &history, pos, plainId, 0);
  requireCheck(!nonContainerRm.applied && !nonContainerRm.target_missing,
               "removeContainerItem on non-container must be a safe no-op");
  requireCheck(!plainItem->hasExtendedAttributes(),
               "removeContainerItem on non-container must not allocate ExtendedAttributes");

  const auto ignoredDoorEdit = EntityPropertyService::applyItemProperties(
      map, &history, pos, plainId, {.door_id = 42});
  requireCheck(!ignoredDoorEdit.applied && !ignoredDoorEdit.target_missing &&
                   plainItem->getDoorId() == 0 && !plainItem->hasExtendedAttributes(),
               "applyItemProperties must ignore door_id on non-door items without allocating ExtendedAttributes");

  // Adding a nested child subtree to an already-placed container via
  // Tile::addContainerItem must stamp fresh instance_ids across the whole tree.
  Item *placedBag = tile->getItem(1);
  auto subBag = std::make_unique<Item>(1988);
  subBag->setType(store.getItemTypeByServerId(1988));
  auto grandChild = std::make_unique<Item>(2148);
  grandChild->setType(store.getItemTypeByServerId(2148));
  subBag->addContainerItem(std::move(grandChild));

  Item *addedSubBag = tile->addContainerItem(*placedBag, std::move(subBag));
  requireCheck(addedSubBag != nullptr &&
                   addedSubBag->getContainerItems().size() == 1,
               "Tile::addContainerItem must append child subtree");
  const uint64_t subBagId = addedSubBag->getInstanceId();
  const uint64_t grandChildId =
      addedSubBag->getContainerItems()[0]->getInstanceId();
  requireCheck(subBagId != 0u && grandChildId != 0u && subBagId != grandChildId,
               "Tile::addContainerItem must stamp distinct non-zero instance_ids on child and grandchild");
  requireCheck(EntityPropertyService::isItemAlive(&map, pos, subBagId) &&
                   EntityPropertyService::findItem(&map, pos, grandChildId) != nullptr,
               "EntityPropertyService must locate newly stamped nested container children");
}

inline void testBrowseTileEntityPropertyServiceOps() {
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services::Map;
  using namespace MapEditor::Services::Selection;

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  History::HistoryManager history;
  SelectionService selection;

  ItemType groundType{};
  groundType.server_id = 100;
  groundType.group = ItemGroup::Ground;

  ItemType itemA{};
  itemA.server_id = 500;
  itemA.group = ItemGroup::None;

  ItemType itemB{};
  itemB.server_id = 501;
  itemB.group = ItemGroup::None;

  ItemDefinitionStore store;
  store.setItems({groundType, itemA, itemB});

  const Position pos{7, 7, 7};
  auto *tile = map.getOrCreateTile(pos);

  // 1) toggleTileFlag requires ground before adding a flag.
  requireCheck(!EntityPropertyService::toggleTileFlag(
                    map, &history, pos, TileFlag::ProtectionZone, "PZ")
                    .has_value(),
               "toggleTileFlag must reject adding PZ on a tile without ground");

  tile->emplaceGround(100, store.getItemTypeByServerId(100));
  auto a = std::make_unique<Item>(500);
  a->setType(store.getItemTypeByServerId(500));
  tile->addItemDirect(std::move(a));
  auto b = std::make_unique<Item>(501);
  b->setType(store.getItemTypeByServerId(501));
  tile->addItemDirect(std::move(b));
  tile->setSpawn(std::make_unique<Spawn>(pos, 3));
  tile->setCreature(std::make_unique<Creature>("Rat", 60, 2, false));

  // 2) toggleTileFlag add/remove + undo/redo + house-tile PZ lock.
  const auto addedPz = EntityPropertyService::toggleTileFlag(
      map, &history, pos, TileFlag::ProtectionZone, "PZ");
  requireCheck(addedPz.has_value() && hasFlag(*addedPz, TileFlag::ProtectionZone),
               "toggleTileFlag must add PZ on a tile with ground");
  requireCheck(!history.undo(&map, &store).empty() &&
                   !hasFlag(tile->getFlags(), TileFlag::ProtectionZone),
               "Undo toggleTileFlag failed");
  requireCheck(!history.redo(&map, &store).empty() &&
                   hasFlag(tile->getFlags(), TileFlag::ProtectionZone),
               "Redo toggleTileFlag failed");

  tile->setHouseId(10u);
  requireCheck(!EntityPropertyService::toggleTileFlag(
                    map, &history, pos, TileFlag::ProtectionZone, "PZ")
                    .has_value() &&
                   hasFlag(tile->getFlags(), TileFlag::ProtectionZone),
               "toggleTileFlag must refuse removing PZ from a house tile");
  tile->setHouseId(0u);
  const auto removedPz = EntityPropertyService::toggleTileFlag(
      map, &history, pos, TileFlag::ProtectionZone, "PZ");
  requireCheck(removedPz.has_value() &&
                   !hasFlag(*removedPz, TileFlag::ProtectionZone),
               "toggleTileFlag must remove PZ when tile is not a house");

  // 3) swapTileItems + out-of-range/same-index no-op + undo/redo.
  requireCheck(!EntityPropertyService::swapTileItems(map, &history, &selection,
                                                     pos, 0, 0) &&
                   !EntityPropertyService::swapTileItems(map, &history,
                                                         &selection, pos, 0, 9),
               "swapTileItems must reject same or out-of-range indices");
  requireCheck(EntityPropertyService::swapTileItems(map, &history, &selection,
                                                    pos, 0, 1) &&
                   tile->getItem(0)->getServerId() == 501 &&
                   tile->getItem(1)->getServerId() == 500,
               "swapTileItems must swap item stack positions");
  requireCheck(!history.undo(&map, &store, &selection).empty() &&
                   tile->getItem(0)->getServerId() == 500,
               "Undo swapTileItems failed");
  requireCheck(!history.redo(&map, &store, &selection).empty() &&
                   tile->getItem(0)->getServerId() == 501,
               "Redo swapTileItems failed");

  // 4) deleteTileItemAt + deleteTileEntity (Creature & Spawn) + deleteTileGround.
  requireCheck(!EntityPropertyService::deleteTileItemAt(map, &history,
                                                        &selection, pos, 99),
               "deleteTileItemAt must reject out-of-range index");
  requireCheck(EntityPropertyService::deleteTileItemAt(map, &history, &selection,
                                                       pos, 0) &&
                   tile->getItemCount() == 1 &&
                   tile->getItem(0)->getServerId() == 500,
               "deleteTileItemAt must remove item at index 0");
  requireCheck(!history.undo(&map, &store, &selection).empty() &&
                   tile->getItemCount() == 2,
               "Undo deleteTileItemAt failed");

  selection.selectCreature(&map, pos);
  requireCheck(EntityPropertyService::deleteTileEntity(
                   map, &history, &selection, pos, TileEntityKind::Creature) &&
                   !tile->hasCreature() && !selection.isCreatureSelected(pos),
               "deleteTileEntity(Creature) must remove creature and clear selection");
  requireCheck(!history.undo(&map, &store, &selection).empty() &&
                   tile->hasCreature(),
               "Undo deleteTileEntity(Creature) failed");

  selection.selectSpawn(&map, pos);
  requireCheck(EntityPropertyService::deleteTileEntity(
                   map, &history, &selection, pos, TileEntityKind::Spawn) &&
                   !tile->hasSpawn() && !selection.isSpawnSelected(pos),
               "deleteTileEntity(Spawn) must remove spawn and clear selection");
  requireCheck(!history.undo(&map, &store, &selection).empty() &&
                   tile->hasSpawn(),
               "Undo deleteTileEntity(Spawn) failed");

  selection.selectGround(&map, pos);
  requireCheck(EntityPropertyService::deleteTileGround(map, &history, &selection,
                                                       pos) &&
                   !tile->hasGround() && !selection.isGroundSelected(pos),
               "deleteTileGround must remove ground and clear selection");
  requireCheck(!history.undo(&map, &store, &selection).empty() &&
                   tile->hasGround(),
               "Undo deleteTileGround failed");

  // 5) ScopedTilePropertyTransaction commit + RAII auto-cancel.
  {
    EntityPropertyService::ScopedTilePropertyTransaction tx(&map, &history, pos);
    tx.begin("Edit inline tile item");
    tile->getItem(0)->setActionId(3333);
    requireCheck(tx.commit(), "ScopedTilePropertyTransaction::commit must succeed");
  }
  requireCheck(tile->getItem(0)->getActionId() == 3333,
               "Committed ScopedTilePropertyTransaction must retain mutation");
  requireCheck(!history.undo(&map, &store).empty() &&
                   tile->getItem(0)->getActionId() == 0,
               "Undo ScopedTilePropertyTransaction failed");

  {
    EntityPropertyService::ScopedTilePropertyTransaction cancelledTx(&map,
                                                                     &history,
                                                                     pos);
    cancelledTx.begin("Cancelled inline edit");
    requireCheck(history.isOperationActive(),
                 "ScopedTilePropertyTransaction::begin must open history op");
  }
  requireCheck(!history.isOperationActive(),
               "ScopedTilePropertyTransaction destructor must auto-cancel uncommitted op");
}

inline void testEntityPropertyServiceContainerAndItemAba() {
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services::Map;

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  History::HistoryManager history;

  ItemType stackType{};
  stackType.server_id = 2160;
  stackType.flags = ItemFlag::Stackable;

  ItemType bagType{};
  bagType.server_id = 1988;
  bagType.group = ItemGroup::Container;
  bagType.volume = 20;

  ItemDefinitionStore store;
  store.setItems({stackType, bagType});

  const Position pos{6, 6, 7};
  auto *tile = map.getOrCreateTile(pos);
  auto stackItem = std::make_unique<Item>(2160);
  stackItem->setType(store.getItemTypeByServerId(2160));
  stackItem->setCount(10);
  tile->addItemDirect(std::move(stackItem));

  auto bag = std::make_unique<Item>(1988);
  bag->setType(store.getItemTypeByServerId(1988));
  bag->addContainerItem(std::make_unique<Item>(2148));
  bag->addContainerItem(std::make_unique<Item>(2152));
  tile->addItemDirect(std::move(bag));

  const uint64_t liveBagId = tile->getItem(1)->getInstanceId();
  const auto badIdx = EntityPropertyService::removeContainerItem(
      map, &history, pos, liveBagId, 99);
  requireCheck(!badIdx.applied && !badIdx.target_missing,
               "removeContainerItem with out-of-range index must be a safe no-op");

  const auto rmRes = EntityPropertyService::removeContainerItem(
      map, &history, pos, liveBagId, 0);
  requireCheck(rmRes.applied && !rmRes.target_missing &&
                   tile->getItem(1)->getContainerItems().size() == 1 &&
                   tile->getItem(1)->getContainerItems()[0]->getServerId() == 2152,
               "removeContainerItem must remove child at index 0");
  requireCheck(!history.undo(&map, &store).empty() &&
                   tile->getItem(1)->getContainerItems().size() == 2 &&
                   tile->getItem(1)->getContainerItems()[0]->getServerId() == 2148,
               "Undo removeContainerItem must restore removed child");
  requireCheck(!history.redo(&map, &store).empty() &&
                   tile->getItem(1)->getContainerItems().size() == 1 &&
                   tile->getItem(1)->getContainerItems()[0]->getServerId() == 2152,
               "Redo removeContainerItem must remove child again");

  // ABA safety: deleting and recreating identical items invalidates stale IDs.
  const uint64_t staleItemId = tile->getItem(0)->getInstanceId();
  const uint64_t staleBagId = tile->getItem(1)->getInstanceId();
  tile->clearItems();

  auto newStack = std::make_unique<Item>(2160);
  newStack->setType(store.getItemTypeByServerId(2160));
  newStack->setCount(1);
  tile->addItemDirect(std::move(newStack));

  auto newBag = std::make_unique<Item>(1988);
  newBag->setType(store.getItemTypeByServerId(1988));
  newBag->addContainerItem(std::make_unique<Item>(2148));
  tile->addItemDirect(std::move(newBag));

  requireCheck(tile->getItem(0)->getInstanceId() != staleItemId &&
                   tile->getItem(1)->getInstanceId() != staleBagId,
               "Recreated items must receive fresh distinct instance_ids");
  requireCheck(!EntityPropertyService::isItemAlive(&map, pos, staleItemId) &&
                   !EntityPropertyService::isItemAlive(&map, pos, staleBagId),
               "isItemAlive must reject stale item instance_ids after ABA recreate");

  const auto staleApply = EntityPropertyService::applyItemProperties(
      map, &history, pos, staleItemId, {.action_id = 9999, .count = 50});
  requireCheck(!staleApply.applied && staleApply.target_missing &&
                   tile->getItem(0)->getActionId() == 0 &&
                   tile->getItem(0)->getCount() == 1,
               "Stale item apply must report target_missing without mutating recreated item");

  const auto staleRemove = EntityPropertyService::removeContainerItem(
      map, &history, pos, staleBagId, 0);
  requireCheck(!staleRemove.applied && staleRemove.target_missing &&
                   tile->getItem(1)->getContainerItems().size() == 1,
               "Stale container removal must report target_missing without mutating recreated bag");
}

} // namespace EntityPropertyBrowseTileTests
