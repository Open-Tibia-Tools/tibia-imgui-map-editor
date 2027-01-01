#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/TableBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/BrushSettingsService.h"
#include "Services/Brushes/TableLookupService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Tests/TestEntry.h"
#include <iostream>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;

void require(bool condition, const std::string &message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

std::unique_ptr<TableBrush> makeFullTableBrush(BrushRegistry &registry,
                                               const std::string &name = "Test Table") {
  auto brush = std::make_unique<TableBrush>(name, 0, registry);
  brush->addAlignedItem(TableAlign::Alone, 1001, 10);
  brush->addAlignedItem(TableAlign::North, 1002, 10);
  brush->addAlignedItem(TableAlign::South, 1003, 10);
  brush->addAlignedItem(TableAlign::East, 1004, 10);
  brush->addAlignedItem(TableAlign::West, 1005, 10);
  brush->addAlignedItem(TableAlign::Horizontal, 1006, 10);
  brush->addAlignedItem(TableAlign::Vertical, 1007, 10);
  return brush;
}

uint16_t getItemId(const Domain::ChunkedMap &map, const Domain::Position &pos) {
  const auto *tile = map.getTile(pos);
  if (!tile || tile->getItemCount() == 0) {
    return 0;
  }
  return static_cast<uint16_t>(tile->getItem(0)->getServerId());
}

void testLookupService() {
  const Services::Brushes::TableLookupService svc;
  require(svc.getTableType(TileNeighbor::None) == TableAlign::Alone,
          "No neighbors must resolve to Alone");
  require(svc.getTableType(TileNeighbor::East | TileNeighbor::West) ==
              TableAlign::Horizontal,
          "E+W must resolve to Horizontal");
  require(svc.getTableType(TileNeighbor::North | TileNeighbor::South) ==
              TableAlign::Vertical,
          "N+S must resolve to Vertical");
  require(svc.getTableType(TileNeighbor::South) == TableAlign::North,
          "South neighbor only must resolve to North end");
  require(svc.getTableType(TileNeighbor::North) == TableAlign::South,
          "North neighbor only must resolve to South end");
  require(svc.getTableType(TileNeighbor::West) == TableAlign::East,
          "West neighbor only must resolve to East end");
  require(svc.getTableType(TileNeighbor::East) == TableAlign::West,
          "East neighbor only must resolve to West end");
}

void testHorizontalAndVerticalChains() {
  BrushRegistry registry;
  auto owned = makeFullTableBrush(registry);
  auto *table = owned.get();
  registry.addBrush(std::move(owned));

  Domain::ChunkedMap map;
  DrawContext ctx;
  ctx.brushRegistry = &registry;
  ctx.ownerBrushId = registry.getBrushId(table);

  // Horizontal chain: (10,10) - (11,10) - (12,10)
  for (int x = 10; x <= 12; ++x) {
    table->draw(map, map.getOrCreateTile({x, 10, 7}), ctx);
  }
  require(getItemId(map, {10, 10, 7}) == 1005, "Left end should be West (1005)");
  require(getItemId(map, {11, 10, 7}) == 1006, "Middle should be Horizontal (1006)");
  require(getItemId(map, {12, 10, 7}) == 1004, "Right end should be East (1004)");

  // Vertical chain: (20,10) - (20,11) - (20,12)
  for (int y = 10; y <= 12; ++y) {
    table->draw(map, map.getOrCreateTile({20, y, 7}), ctx);
  }
  require(getItemId(map, {20, 10, 7}) == 1002, "Top end should be North (1002)");
  require(getItemId(map, {20, 11, 7}) == 1007, "Middle should be Vertical (1007)");
  require(getItemId(map, {20, 12, 7}) == 1003, "Bottom end should be South (1003)");
}

void testFallbackAndEmptyBucketPreservation() {
  BrushRegistry registry;
  auto owned = std::make_unique<TableBrush>("Partial Table", 0, registry);
  auto *table = owned.get();
  table->addAlignedItem(TableAlign::Alone, 2001, 10);
  registry.addBrush(std::move(owned));

  Domain::ChunkedMap map;
  DrawContext ctx;
  ctx.brushRegistry = &registry;
  ctx.ownerBrushId = registry.getBrushId(table);
  table->draw(map, map.getOrCreateTile({5, 5, 7}), ctx);
  table->draw(map, map.getOrCreateTile({6, 5, 7}), ctx);
  require(getItemId(map, {5, 5, 7}) == 2001,
          "Missing directional alignment must fall back to Alone");

  // All-zero chance bucket must preserve existing item during rebuild.
  BrushRegistry zeroReg;
  auto zeroOwned = std::make_unique<TableBrush>("Zero Table", 0, zeroReg);
  auto *zeroTable = zeroOwned.get();
  zeroTable->addAlignedItem(TableAlign::Alone, 3001, 0);
  zeroTable->addAlignedItem(TableAlign::Horizontal, 3002, 0);
  zeroReg.addBrush(std::move(zeroOwned));

  Domain::ChunkedMap zeroMap;
  auto *t = zeroMap.getOrCreateTile({5, 5, 7});
  t->addItem(std::make_unique<Domain::Item>(3001));
  zeroTable->rebuildTile(zeroMap, {5, 5, 7});
  require(getItemId(zeroMap, {5, 5, 7}) == 3001,
          "Empty/zero-chance rebuild must preserve existing table item");
}

void testTryParseTableAlign() {
  require(tryParseTableAlign("alone") == TableAlign::Alone, "alone");
  require(tryParseTableAlign("horizontal") == TableAlign::Horizontal, "horizontal");
  require(tryParseTableAlign("vertical") == TableAlign::Vertical, "vertical");
  require(!tryParseTableAlign("bogus").has_value(),
          "Invalid align must return nullopt");
  require(!tryParseTableAlign("").has_value(),
          "Empty align must return nullopt");
}

void testPreviewNonMutatingAndChanceZero() {
  BrushRegistry registry;
  auto owned = makeFullTableBrush(registry);
  auto *table = owned.get();
  table->addAlignedItem(TableAlign::Horizontal, 9999, 0);
  registry.addBrush(std::move(owned));

  const auto stateBefore = registry.getRng();
  const uint16_t preview1 = table->getPreviewItemId();
  const uint16_t preview2 = table->getPreviewItemId();
  const auto stateAfter = registry.getRng();
  require(preview1 == 1006 && preview2 == 1006,
          "Table preview should deterministically return first Horizontal item");
  require(stateBefore == stateAfter,
          "getPreviewItemId() must not mutate registry RNG state");
}

void testAutoBorderOffUndraw() {
  BrushRegistry registry;
  auto owned = makeFullTableBrush(registry);
  auto *table = owned.get();
  registry.addBrush(std::move(owned));

  Domain::ChunkedMap map;
  DrawContext ctx;
  ctx.brushRegistry = &registry;
  ctx.ownerBrushId = registry.getBrushId(table);
  table->draw(map, map.getOrCreateTile({10, 10, 7}), ctx);
  table->draw(map, map.getOrCreateTile({11, 10, 7}), ctx);
  require(getItemId(map, {10, 10, 7}) == 1005, "Precondition: West end");

  table->undraw(map, map.getTile({11, 10, 7}), false);
  require(getItemId(map, {10, 10, 7}) == 1005,
          "undraw(..., false) must not rebuild neighbor when autoBorder is off");

  // BrushController erase stroke with autoBorder == false must NOT rebuild neighbor
  Domain::History::HistoryManager hist;
  Services::BrushSettingsService settings;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&registry);
  ctrl.setBrushSettingsService(&settings);
  ::TestHarness::setTestBrush(ctrl, table);
  settings.setStandardSize(0);
  settings.setAutoBorder(true);
  require(ctrl.applyBrush({11, 10, 7}), "Table re-apply failed");
  require(getItemId(map, {10, 10, 7}) == 1005, "Neighbor must be West (1005)");
  settings.setAutoBorder(false);
  ctrl.beginStroke(Modifiers::Ctrl, true);
  ctrl.continueStroke({11, 10, 7});
  ctrl.endStroke();
  require(getItemId(map, {11, 10, 7}) == 0,
          "Table erase stroke with autoBorder=false must remove target table");
  require(getItemId(map, {10, 10, 7}) == 1005,
          "Table erase stroke with autoBorder=false must NOT rebuild neighbor");
}

void testPreviewCommitParityAndUndoRedo() {
  BrushRegistry registry;
  auto owned = makeFullTableBrush(registry);
  auto *table = owned.get();
  registry.addBrush(std::move(owned));

  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;
  Services::BrushSettingsService settings;
  Services::Autoborder::AutoborderEngine engine;

  DrawContext baseCtx;
  baseCtx.brushRegistry = &registry;
  baseCtx.brushSettings = &settings;
  baseCtx.ownerBrushId = registry.getBrushId(table);
  table->draw(map, map.getOrCreateTile({10, 10, 7}), baseCtx);

  Services::Preview::AutoborderBrushPreviewProvider preview(
      table, &settings, &map, &registry, nullptr);
  preview.updateCursorPosition({11, 10, 7});
  preview.prepare();
  const auto &previewTiles = preview.getTiles();
  require(!previewTiles.empty(), "Table preview must not be empty");

  Services::Autoborder::PlacementIntent intent;
  intent.brush = table;
  intent.mode = Services::Autoborder::PlacementMode::Draw;
  intent.context = baseCtx;
  intent.positions = {{11, 10, 7}};

  Services::Autoborder::AutoborderScratch scratch;
  history.beginOperation("Draw table", Domain::History::ActionType::Draw, nullptr);
  const auto res = Services::Autoborder::applyPlannedIntentWithHistory(
      engine, map, history, intent, scratch);
  history.endOperation(&map, nullptr);
  require(res == Services::Autoborder::PlannedMutationResult::Applied,
          "Planned table draw must apply");
  require(getItemId(map, {10, 10, 7}) == 1005, "Neighbor realigned to West");
  require(getItemId(map, {11, 10, 7}) == 1004, "Placed tile aligned to East");

  // Preview parity check
  bool foundPlacedMatch = false;
  for (const auto &pt : previewTiles) {
    if (pt.relativePosition == Domain::Position{0, 0, 0} &&
        !pt.items.empty() && pt.items.front().itemId == 1004) {
      foundPlacedMatch = true;
    }
  }
  require(foundPlacedMatch, "Preview must match committed East table alignment");

  require(history.canUndo(), "Undo must be available after table draw");
  history.undo(&map, nullptr);
  require(getItemId(map, {10, 10, 7}) == 1001, "Undo must revert neighbor to Alone");
  require(getItemId(map, {11, 10, 7}) == 0, "Undo must remove placed table");

  require(history.canRedo(), "Redo must be available after undo");
  history.redo(&map, nullptr);
  require(getItemId(map, {10, 10, 7}) == 1005, "Redo must restore West neighbor");
  require(getItemId(map, {11, 10, 7}) == 1004, "Redo must restore East placed tile");
}

} // namespace

TME_TEST_MAIN(TableSmoke) {
  testLookupService();
  testHorizontalAndVerticalChains();
  testFallbackAndEmptyBucketPreservation();
  testTryParseTableAlign();
  testPreviewNonMutatingAndChanceZero();
  testAutoBorderOffUndraw();
  testPreviewCommitParityAndUndoRedo();
  std::cout << "[TableSmoke] All tests passed.\n";
  return 0;
}
