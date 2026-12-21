#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/Selection/ISelectionSnapshotProvider.h"
#include "Domain/Tile.h"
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
  require(!history.isOperationActive() && !history.canUndo(), "cancel should not push");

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
  map.getHouse(5)->entry_position = Position{31, 30, 7};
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

} // namespace

int main() {
  try {
    testUndoRedoDeduplicationAndItemStore();
    testCancelNoOpNeighborsAndSelection();
    testMetadataDeltasAndHouseTileSync();
    std::cout << "HistoryManagerTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "HistoryManagerTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
