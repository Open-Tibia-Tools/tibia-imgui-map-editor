#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Position.h"
#include "Domain/Selection/SelectionFilter.h"
#include "Domain/Tile.h"
#include "Services/Selection/ISelectionObserver.h"
#include "Services/Selection/SelectionService.h"
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {

using MapEditor::Domain::ChunkedMap;
using MapEditor::Domain::Item;
using MapEditor::Domain::Position;
using MapEditor::Domain::Selection::SelectionFilter;
using MapEditor::Services::Selection::ISelectionObserver;
using MapEditor::Services::Selection::SelectionService;

void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

class CountingObserver final : public ISelectionObserver {
public:
  size_t changed = 0;
  size_t cleared = 0;

  void onSelectionChanged(
      const std::vector<MapEditor::Domain::Selection::SelectionEntry> &,
      const std::vector<MapEditor::Domain::Selection::SelectionEntry> &) override {
    ++changed;
  }
  void onSelectionCleared() override { ++cleared; }
};

void testSelectionRegionToggleSnapshotAndObservers() {
  ChunkedMap map;
  map.createNew(64, 64, 1098);

  const Position p1{5, 5, 7};
  const Position p2{6, 5, 7};
  const Position p3{5, 5, 6};

  map.getOrCreateTile(p1)->setGround(std::make_unique<Item>(100));
  map.getTile(p1)->addItem(std::make_unique<Item>(200));
  map.getOrCreateTile(p2)->setGround(std::make_unique<Item>(100));
  map.getOrCreateTile(p3)->setGround(std::make_unique<Item>(100));

  SelectionService sel;
  CountingObserver obs;
  sel.addObserver(&obs);

  require(sel.isEmpty(), "selection should start empty");

  sel.selectRegion(&map, 5, 5, 6, 5, 7, SelectionFilter::all());
  require(!sel.isEmpty(), "selection should not be empty");
  require(sel.hasSelectionAt(p1) && sel.hasSelectionAt(p2), "p1 and p2 should be selected");
  require(!sel.hasSelectionAt(p3), "p3 on floor 6 should not be selected");
  require(sel.getPositions().size() == 2, "expected 2 selected positions");
  require(sel.getEntriesOnFloor(7).size() == 3, "expected 3 entities (2 grounds + 1 item)");
  require(sel.getEntriesOnFloor(6).empty(), "floor 6 should have 0 selected entities");
  require(obs.changed >= 1, "observer should receive onSelectionChanged");

  // Snapshot & restore
  const auto snap = sel.createSnapshot();
  sel.clear();
  require(sel.isEmpty(), "clear should empty selection");
  require(obs.cleared == 1, "observer should receive onSelectionCleared");

  sel.restoreSnapshot(snap);
  require(!sel.isEmpty() && sel.getPositions().size() == 2,
          "restoreSnapshot should restore 2 positions");

  // Deselect single position
  sel.deselectAt(p2, SelectionFilter::all());
  require(sel.hasSelectionAt(p1) && !sel.hasSelectionAt(p2), "deselectAt(p2) failed");

  // Remove observer before clearing again
  const size_t cleared_before = obs.cleared;
  sel.removeObserver(&obs);
  sel.clear();
  require(obs.cleared == cleared_before, "removed observer should not be notified");
}

} // namespace

int main() {
  try {
    testSelectionRegionToggleSnapshotAndObservers();
    std::cout << "SelectionServiceTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "SelectionServiceTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
