#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/History/TileSnapshot.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/Selection/ISelectionSnapshotProvider.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "Domain/Tile.h"
#include "Tests/TestEntry.h"
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {

using MapEditor::Domain::ChunkedMap;
using MapEditor::Domain::Item;
using MapEditor::Domain::ItemDefinitionStore;
using MapEditor::Domain::ItemType;
using MapEditor::Domain::Position;
using MapEditor::Domain::History::ActionType;
using MapEditor::Domain::History::HistoryManager;
using MapEditor::Domain::Selection::EntityId;
using MapEditor::Domain::Selection::ISelectionSnapshotProvider;
using MapEditor::Domain::Selection::SelectionSnapshot;

void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

class FakeSelectionProvider final : public ISelectionSnapshotProvider {
public:
  size_t restore_count = 0;
  SelectionSnapshot current;

  SelectionSnapshot createSnapshot() const override { return current; }
  void restoreSnapshot(const SelectionSnapshot &snapshot) override {
    current = snapshot;
    ++restore_count;
  }
};

void testUndoRedoDeduplicationAndItemStore() {
  ChunkedMap map;
  map.createNew(64, 64, 1098);

  ItemDefinitionStore store;
  ItemType grass;
  grass.server_id = 100;
  grass.name = "grass";
  ItemType dirt;
  dirt.server_id = 200;
  dirt.name = "dirt";
  store.setItems({grass, dirt});

  HistoryManager history;
  const Position pos{10, 10, 7};
  map.getOrCreateTile(pos)->setGround(std::make_unique<Item>(100));

  history.beginOperation("Paint dirt", ActionType::Draw);
  history.recordTileBefore(pos, map.getTile(pos));
  map.getTile(pos)->setGround(std::make_unique<Item>(200));
  // Duplicate recordTileBefore must NOT overwrite original BEFORE state (100)
  history.recordTileBefore(pos, map.getTile(pos));
  history.endOperation(&map);

  require(history.canUndo() && !history.canRedo(), "expected canUndo only");
  require(map.getTile(pos)->getGround()->getServerId() == 200, "expected dirt before undo");

  const std::string undone = history.undo(&map, &store);
  require(undone == "Paint dirt", "undo description mismatch");
  require(map.getTile(pos)->getGround()->getServerId() == 100, "undo did not restore grass");
  require(map.getTile(pos)->getGround()->getType() != nullptr &&
              map.getTile(pos)->getGround()->getType()->name == "grass",
          "undo did not resolve ItemType from ItemDefinitionStore");
  require(!history.canUndo() && history.canRedo(), "expected canRedo only");

  const std::string redone = history.redo(&map, &store);
  require(redone == "Paint dirt", "redo description mismatch");
  require(map.getTile(pos)->getGround()->getServerId() == 200, "redo did not restore dirt");
  require(map.getTile(pos)->getGround()->getType() != nullptr &&
              map.getTile(pos)->getGround()->getType()->name == "dirt",
          "redo did not resolve ItemType from ItemDefinitionStore");
}

void testCancelNoOpNeighborsAndSelection() {
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  HistoryManager history;
  FakeSelectionProvider sel;

  const Position center{20, 20, 7};

  // Cancelled operation pushes nothing
  history.beginOperation("Cancelled", ActionType::Other);
  history.recordTileBefore(center, map.getTile(center));
  history.cancelOperation();
  require(!history.findPendingBeforeBytes(center).has_value() && !history.canUndo(),
          "cancel should not push");

  // Selection snapshot + neighbors recording
  history.beginOperation("Fill with selection", ActionType::Draw, &sel);
  history.recordTileAndNeighborsBefore(&map, center);
  map.getOrCreateTile(center)->setGround(std::make_unique<Item>(100));
  map.getOrCreateTile(Position{21, 20, 7})->setGround(std::make_unique<Item>(101));
  MapEditor::Domain::Selection::SelectionBucket bucket;
  bucket.add(MapEditor::Domain::Selection::SelectionEntry{});
  sel.current = SelectionSnapshot::capture(bucket);
  history.endOperation(&map, &sel);

  require(history.canUndo(), "expected entry with selection");
  require(!history.undo(&map, nullptr, &sel).empty(), "undo failed");
  require(map.getTile(center) == nullptr && map.getTile(Position{21, 20, 7}) == nullptr,
          "neighbor tiles should be removed on undo");
  require(sel.restore_count == 1 && sel.current.empty(),
          "selection snapshot should be restored on undo");

  require(!history.redo(&map, nullptr, &sel).empty(), "redo failed");
  require(sel.restore_count == 2 && sel.current.size() == 1,
          "selection snapshot should be restored on redo");
}

void testMetadataDeltasAndHouseTileSync() {
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  HistoryManager history;

  // 1. Metadata-only Waypoint create / move / delete
  history.beginOperation("Create waypoint", ActionType::Other);
  history.recordWaypointBefore(&map, "Temple");
  map.upsertWaypoint("Temple", Position{10, 10, 7});
  history.endOperation(&map);
  require(history.canUndo(), "metadata-only waypoint op must push history");

  history.beginOperation("Move waypoint", ActionType::Other);
  history.recordWaypointBefore(&map, "Temple");
  map.upsertWaypoint("Temple", Position{12, 14, 7});
  history.endOperation(&map);

  history.beginOperation("Delete waypoint", ActionType::Other);
  history.recordWaypointBefore(&map, "Temple");
  map.removeWaypointByName("Temple");
  history.endOperation(&map);

  require(!history.undo(&map).empty(), "undo delete waypoint failed");
  require(map.getWaypointByName("Temple") &&
              map.getWaypointByName("Temple")->position == Position{12, 14, 7},
          "undo delete waypoint mismatch");
  require(!history.undo(&map).empty(), "undo move waypoint failed");
  require(map.getWaypointByName("Temple") &&
              map.getWaypointByName("Temple")->position == Position{10, 10, 7},
          "undo move waypoint mismatch");
  require(!history.undo(&map).empty(), "undo create waypoint failed");
  require(map.getWaypointByName("Temple") == nullptr, "undo create waypoint mismatch");
  require(!history.redo(&map).empty(), "redo create waypoint failed");
  require(map.getWaypointByName("Temple") != nullptr, "redo create waypoint mismatch");

  // 2. Town create / update / delete
  history.beginOperation("Create town", ActionType::Other);
  history.recordTownBefore(&map, 1);
  map.addTown(1, "Thais", Position{20, 20, 7});
  history.endOperation(&map);

  history.beginOperation("Update town", ActionType::Other);
  history.recordTownBefore(&map, 1);
  map.updateTown(1, "New Thais", Position{21, 22, 7});
  history.endOperation(&map);

  history.beginOperation("Delete town", ActionType::Other);
  history.recordTownBefore(&map, 1);
  map.removeTown(1);
  history.endOperation(&map);

  require(!history.undo(&map).empty(), "undo delete town failed");
  require(map.getTown(1) && map.getTown(1)->name == "New Thais", "undo delete town mismatch");
  require(!history.undo(&map).empty(), "undo update town failed");
  require(map.getTown(1) && map.getTown(1)->name == "Thais" &&
              map.getTown(1)->temple_position == Position{20, 20, 7},
          "undo update town mismatch");
  require(!history.undo(&map).empty(), "undo create town failed");
  require(map.getTown(1) == nullptr, "undo create town mismatch");

  // 3. House create + tile membership sync + exit move + delete
  const Position hPos{30, 30, 7};
  history.beginOperation("Create house and tile", ActionType::Other);
  history.recordHouseBefore(&map, 5);
  history.recordTileBefore(hPos, map.getTile(hPos));
  auto house = std::make_unique<MapEditor::Domain::House>(5);
  house->name = "Oak Hall";
  house->entry_position = Position{29, 30, 7};
  map.addHouse(std::move(house));
  map.getOrCreateTile(hPos)->setHouseId(5);
  map.addHouseTile(5, hPos);
  history.endOperation(&map);

  history.beginOperation("Move house exit", ActionType::Other);
  history.recordHouseExitBefore(&map, 5);
  map.getMutableHouse(5)->entry_position = Position{31, 30, 7};
  history.endOperation(&map);

  history.beginOperation("Delete house", ActionType::Other);
  history.recordHouseBefore(&map, 5);
  history.recordTileBefore(hPos, map.getTile(hPos));
  map.getTile(hPos)->setHouseId(0);
  map.removeHouseTile(5, hPos);
  map.removeHouse(5);
  history.endOperation(&map);

  require(!history.undo(&map).empty(), "undo delete house failed");
  require(map.getHouse(5) != nullptr && map.getHouse(5)->tiles.size() == 1 &&
              map.getHouse(5)->tiles.front() == hPos,
          "undo delete house must restore house and sync House::tiles");
  require(!history.undo(&map).empty(), "undo move house exit failed");
  require(map.getHouse(5)->entry_position == Position{29, 30, 7},
          "undo move house exit mismatch");
  require(!history.undo(&map).empty(), "undo create house failed");
  require(map.getHouse(5) == nullptr && map.getTile(hPos) == nullptr,
          "undo create house must remove house and tile");
  require(!history.redo(&map).empty(), "redo create house failed");
  require(map.getHouse(5) != nullptr && map.getHouse(5)->tiles.size() == 1 &&
              map.getTile(hPos) && map.getTile(hPos)->getHouseId() == 5,
          "redo create house must restore house, tile, and House::tiles");
}

void testMultiBlockLz4AndBatchChunkRecording() {
  ChunkedMap map;
  map.createNew(256, 256, 1098);

  ItemDefinitionStore store;
  ItemType grass;
  grass.server_id = 100;
  grass.name = "grass";
  ItemType dirt;
  dirt.server_id = 200;
  dirt.name = "dirt";
  ItemType stone;
  stone.server_id = 300;
  stone.name = "stone";
  store.setItems({grass, dirt, stone});

  // 64x64 = 4,096 tiles (~500 KiB uncompressed -> spans >=2 256 KiB LZ4 blocks).
  MapEditor::Domain::ChunkTileMask mask;
  for (int32_t y = 16; y < 80; ++y) {
    mask.stampRowSpan(y, 16, 79, 7);
    for (int32_t x = 16; x < 80; ++x) {
      auto *t = map.getOrCreateTile(Position{x, y, 7});
      t->setGround(std::make_unique<Item>(100));
      t->addItemDirect(std::make_unique<Item>(300, static_cast<uint16_t>((x + y) % 5 + 1)));
    }
  }

  HistoryManager history;
  history.beginOperation("Large multi-block stroke", ActionType::Draw);
  mask.forEachPosition([&](const Position &p) {
    history.recordTileBefore(p, map.getTile(p));
  });

  // Modify all 4,096 tiles.
  mask.forEachPosition([&](const Position &p) {
    auto *t = map.getTile(p);
    t->setGround(std::make_unique<Item>(200));
    t->clearItems();
  });
  history.endOperation(&map);

  require(history.canUndo() &&
              history.getUndoDescription() == "Large multi-block stroke",
          "multi-block history entry must commit cleanly");

  std::vector<Position> affected;
  require(!history.undo(&map, &store, nullptr, &affected).empty(),
          "multi-block undo failed");
  require(affected.size() == 4096u, "multi-block undo affected count mismatch");
  for (int32_t y = 16; y < 80; ++y) {
    for (int32_t x = 16; x < 80; ++x) {
      const auto *t = map.getTile(Position{x, y, 7});
      require(t && t->getGround() && t->getGround()->getServerId() == 100u &&
                  t->getGround()->getType() != nullptr &&
                  t->getItemCount() == 1u &&
                  t->getItem(0)->getServerId() == 300u &&
                  t->getItem(0)->getSubtype() == static_cast<uint16_t>((x + y) % 5 + 1),
              "multi-block undo tile state mismatch");
    }
  }

  require(!history.redo(&map, &store).empty(), "multi-block redo failed");
  for (const Position sample : {Position{16, 16, 7}, Position{47, 48, 7}, Position{79, 79, 7}}) {
    const auto *t = map.getTile(sample);
    require(t && t->getGround() && t->getGround()->getServerId() == 200u &&
                t->getItemCount() == 0u,
            "multi-block redo tile state mismatch");
  }
}

void testDirectRollbackAndZeroDomDiffSummary() {
  ChunkedMap map;
  map.createNew(64, 64, 1098);

  const Position occupied{10, 10, 7};
  const Position emptyPos{11, 10, 7};
  const Position unrecorded{12, 10, 7};

  auto *t = map.getOrCreateTile(occupied);
  t->setGround(std::make_unique<Item>(100, 1));
  auto stackItem = std::make_unique<Item>(400, 7);
  stackItem->setText("hello");
  stackItem->setDescription("desc");
  t->addItemDirect(std::move(stackItem));
  auto bag = std::make_unique<Item>(500, 1);
  bag->addContainerItem(std::make_unique<Item>(501, 3));
  t->addItemDirect(std::move(bag));
  auto mon = std::make_unique<MapEditor::Domain::Creature>("Rat", 60, 2, false);
  mon->setPosition(occupied);
  t->setMonster(std::move(mon));
  auto npc = std::make_unique<MapEditor::Domain::Creature>("Sam", 60, 1, true);
  npc->setPosition(occupied);
  t->setNpc(std::move(npc));

  HistoryManager history;
  history.beginOperation("Rollback test", ActionType::Draw);
  history.recordTileBefore(occupied, map.getTile(occupied));
  history.recordTileBefore(emptyPos, map.getTile(emptyPos));
  history.recordWaypointBefore(&map, "TempWP");

  // Pending byte lookups: unrecorded -> nullopt, empty -> empty span, occupied -> bytes.
  require(!history.findPendingBeforeBytes(unrecorded).has_value(),
          "unrecorded pos must return nullopt");
  const auto emptyBytes = history.findPendingBeforeBytes(emptyPos);
  require(emptyBytes.has_value() && emptyBytes->empty(),
          "void tile must return present empty span");
  const auto occBytes = history.findPendingBeforeBytes(occupied);
  require(occBytes.has_value() && !occBytes->empty(),
          "occupied tile must return serialized bytes");

  // restoreFromBytes + computeVisualContentHash must match exact serialized tile state.
  const auto decoded =
      MapEditor::Domain::History::TileSnapshot::restoreFromBytes(*occBytes);
  require(decoded != nullptr && decoded->getGround() != nullptr &&
              decoded->getGround()->getServerId() == 100u &&
              decoded->getItemCount() == 2u &&
              decoded->getItem(0)->getServerId() == 400u &&
              decoded->getItem(0)->getSubtype() == 7u &&
              decoded->getItem(1)->getServerId() == 500u &&
              decoded->getMonster() != nullptr &&
              decoded->getMonster()->name == "Rat" &&
              decoded->getNpc() != nullptr &&
              decoded->getNpc()->name == "Sam",
          "restoreFromBytes occupied tile mismatch");
  require(MapEditor::Domain::History::TileSnapshot::restoreFromBytes(
              *emptyBytes) == nullptr,
          "restoreFromBytes empty span must return nullptr");
  const auto pendingHash = history.findPendingBeforeVisualHash(occupied);
  require(pendingHash.has_value() &&
              *pendingHash ==
                  MapEditor::Domain::History::TileSnapshot::
                      computeVisualContentHash(decoded.get()),
          "pending visual content hash must match restored tile");
  require(history.findPendingBeforeVisualHash(emptyPos) ==
              MapEditor::Domain::History::TileSnapshot::
                  computeVisualContentHash(nullptr),
          "empty pending visual content hash must match nullptr");

  // Mutate map and waypoint, then verify direct rollback restores everything cleanly.
  map.removeTile(occupied);
  map.getOrCreateTile(emptyPos)->setGround(std::make_unique<Item>(200));
  map.upsertWaypoint("TempWP", occupied);

  std::vector<Position> restored;
  history.rollbackOperation(&map, nullptr, &restored);
  require(!history.findPendingBeforeBytes(occupied).has_value() && !history.canUndo(),
          "rollbackOperation must clear active op without pushing history");
  require(restored.size() == 2u, "rollbackOperation restored count mismatch");
  require(map.getTile(emptyPos) == nullptr, "rollback must prune newly created tile");
  require(map.getWaypointByName("TempWP") == nullptr, "rollback must undo waypoint");
  const auto *restoredTile = map.getTile(occupied);
  require(restoredTile && restoredTile->getGround() &&
              restoredTile->getGround()->getServerId() == 100u &&
              restoredTile->getItemCount() == 2u &&
              restoredTile->getMonster() && restoredTile->getMonster()->name == "Rat" &&
              restoredTile->getNpc() && restoredTile->getNpc()->name == "Sam",
          "rollback must restore full occupied tile");
}

} // namespace

TME_TEST_MAIN(HistoryManagerTests) {
  try {
    testUndoRedoDeduplicationAndItemStore();
    testCancelNoOpNeighborsAndSelection();
    testMetadataDeltasAndHouseTileSync();
    testMultiBlockLz4AndBatchChunkRecording();
    testDirectRollbackAndZeroDomDiffSummary();
    std::cout << "HistoryManagerTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "HistoryManagerTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
