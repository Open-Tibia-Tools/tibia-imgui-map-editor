#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Tests/TestEntry.h"
#include <iostream>
#include <memory>
#include <vector>
#include <stdexcept>
#include <string>

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;

void require(bool condition, const std::string &msg) {
  if (!condition) {
    throw std::runtime_error(msg);
  }
}

bool tileContains(const Domain::Tile *tile, uint16_t itemId) {
  if (!tile) return false;
  if (tile->hasGround() && tile->getGround()->getServerId() == itemId) return true;
  for (const auto &it : tile->getItems()) {
    if (it && it->getServerId() == itemId) return true;
  }
  return false;
}

void registerItemType(std::vector<Domain::ItemType> &items, uint16_t id,
                      Domain::ItemGroup group, bool isWall = false) {
  Domain::ItemType t;
  t.server_id = id;
  t.client_id = id;
  t.group = group;
  if (isWall) {
    t.flags = Domain::ItemFlag::Unpassable | Domain::ItemFlag::BlockMissiles;
    t.always_on_top_order = 2;
  }
  items.push_back(std::move(t));
}

void setupTypes(Services::ClientDataService &cd) {
  std::vector<Domain::ItemType> items;
  registerItemType(items, 100, Domain::ItemGroup::Ground);
  registerItemType(items, 101, Domain::ItemGroup::Ground);
  registerItemType(items, 150, Domain::ItemGroup::None);
  registerItemType(items, 200, Domain::ItemGroup::None, true);
  registerItemType(items, 201, Domain::ItemGroup::None, true);
  registerItemType(items, 202, Domain::ItemGroup::None, true);
  registerItemType(items, 250, Domain::ItemGroup::None, true);
  registerItemType(items, 300, Domain::ItemGroup::None);
  registerItemType(items, 301, Domain::ItemGroup::None);
  registerItemType(items, 400, Domain::ItemGroup::None);
  registerItemType(items, 500, Domain::ItemGroup::None, true);
  cd.setItems(std::move(items));
}

void testGroundAndWallRebuildSkipTableAndDeco() {
  Services::ClientDataService cd;
  setupTypes(cd);
  BrushRegistry registry;
  registry.setClientDataService(&cd);

  auto gA = std::make_unique<GroundBrush>("grass", 100, registry);
  gA->setZOrder(10);
  gA->addGroundItem(100, 10);
  BorderBlock innerToB;
  innerToB.addItem(EdgeType::E, 150, 1);
  gA->addBorderRule({.block = std::move(innerToB), .outer = false, .superBorder = false, .targetName = "dirt"});

  auto gB = std::make_unique<GroundBrush>("dirt", 101, registry);
  gB->setZOrder(5);
  gB->addGroundItem(101, 10);

  auto wBrush = std::make_unique<WallBrush>("stone", 200, registry);
  wBrush->addWallItem(WallAlign::Horizontal, 200, 10);
  wBrush->addWallItem(WallAlign::EastEnd, 201, 10);
  wBrush->addWallItem(WallAlign::WestEnd, 202, 10);

  auto decoBrush = std::make_unique<WallDecorationBrush>("moss", 250, registry);
  decoBrush->addWallItem(WallAlign::Horizontal, 250, 10);
  decoBrush->addWallItem(WallAlign::WestEnd, 251, 10);

  auto tBrush = std::make_unique<TableBrush>("table", 300, registry);
  tBrush->addAlignedItem(TableAlign::Alone, 300, 10);
  tBrush->addAlignedItem(TableAlign::East, 301, 10);

  auto *gAPtr = gA.get();
  auto *gBPtr = gB.get();
  auto *wPtr = wBrush.get();
  auto *decoPtr = decoBrush.get();
  auto *tPtr = tBrush.get();
  registry.addBrush(std::move(gA));
  registry.addBrush(std::move(gB));
  registry.addBrush(std::move(wBrush));
  registry.addBrush(std::move(decoBrush));
  registry.addBrush(std::move(tBrush));

  auto dWall = std::make_unique<DoodadBrush>("d_wall", 200, registry, false);
  dWall->setRedoBorders(true);
  dWall->setOnBlocking(true);
  DoodadAlternative wAlt;
  wAlt.addSingleItem({.itemId = 200, .chance = 10});
  dWall->addAlternative(std::move(wAlt));
  auto *dWallPtr = dWall.get();
  registry.addBrush(std::move(dWall));

  Domain::ChunkedMap map;
  map.createNew(32, 32, 1098);
  const Domain::Position left{10, 10, 7};
  const Domain::Position right{11, 10, 7};

  DrawContext gCtx{.clientData = &cd, .brushRegistry = &registry, .ownerBrushId = registry.getBrushId(gAPtr)};
  gAPtr->draw(map, map.getOrCreateTile(left), gCtx);
  DrawContext wCtx{.clientData = &cd, .brushRegistry = &registry, .ownerBrushId = registry.getBrushId(wPtr)};
  wPtr->draw(map, map.getOrCreateTile(left), wCtx);

  // Place a deco item and a table item on left without calling rebuild.
  auto decoItem = std::make_unique<Domain::Item>(250);
  decoItem->setType(cd.getItemTypeByServerId(250));
  decoItem->setOwnerBrushId(registry.getBrushId(decoPtr));
  map.getTile(left)->addItem(std::move(decoItem));

  auto tableItem = std::make_unique<Domain::Item>(300);
  tableItem->setType(cd.getItemTypeByServerId(300));
  tableItem->setOwnerBrushId(registry.getBrushId(tPtr));
  map.getTile(left)->addItem(std::move(tableItem));

  // Place dirt ground on right (no rebuild), then doodad wall on right (triggers Wall rebuild).
  auto rightTile = map.getOrCreateTile(right);
  auto dirtItem = std::make_unique<Domain::Item>(101);
  dirtItem->setType(cd.getItemTypeByServerId(101));
  dirtItem->setOwnerBrushId(registry.getBrushId(gBPtr));
  rightTile->setGround(std::move(dirtItem));

  Services::BrushSettingsService settings;
  settings.setStandardSize(0);
  settings.setAutoBorder(true);

  DrawContext dCtx{
      .brushSettings = &settings,
      .clientData = &cd,
      .brushRegistry = &registry,
      .ownerBrushId = registry.getBrushId(dWallPtr),
  };
  const auto placePlan = dWallPtr->buildPlacementPlan(right, &settings, 0, &map, false, 1u);
  dWallPtr->applyPlacementPlan(map, right, placePlan, dCtx);

  // Neighbor wall at left must have been rebuilt from Horizontal(200) -> WestEnd(202),
  // and its consecutive WallDecoration realigned from 250 -> 251 by the base WallBrush.
  require(tileContains(map.getTile(left), 202),
          "redo_borders must rebuild neighboring WallBrush to WestEnd (202)");
  // Table must remain untouched; consecutive WallDecoration updates cleanly with its base wall.
  require(tileContains(map.getTile(left), 300) && !tileContains(map.getTile(left), 301),
          "redo_borders must NOT rebuild TableBrush");
  require(tileContains(map.getTile(left), 251),
          "base WallBrush rebuild must realign consecutive WallDecorationBrush to WestEnd (251)");

  // Ground doodad rebuild check: place ground doodad on (11,10,7) -> left grass gets east border 150.
  auto dGround = std::make_unique<DoodadBrush>("d_ground", 101, registry, false);
  dGround->setRedoBorders(true);
  dGround->setOnBlocking(true);
  DoodadAlternative gAlt;
  gAlt.addSingleItem({.itemId = 101, .chance = 10});
  dGround->addAlternative(std::move(gAlt));
  auto *dGroundPtr = dGround.get();
  registry.addBrush(std::move(dGround));

  DrawContext dgCtx{
      .brushSettings = &settings,
      .clientData = &cd,
      .brushRegistry = &registry,
      .ownerBrushId = registry.getBrushId(dGroundPtr),
  };
  const auto gPlan = dGroundPtr->buildPlacementPlan(right, &settings, 0, &map, false, 2u);
  dGroundPtr->applyPlacementPlan(map, right, gPlan, dgCtx);
  require(tileContains(map.getTile(left), 150),
          "redo_borders must rebuild neighboring GroundBrush with east border 150");

  // Erase wall doodad via applyErasePlan with autoBorder=false -> neighbor stays WestEnd (202).
  const auto erasePlan = dWallPtr->buildErasePlan(
      right, &settings, 0, &map, false, 1u, {.matchingBrushOnly = true, .preserveComplexItems = false});
  require(dWallPtr->applyErasePlan(map, erasePlan,
                                   {.matchingBrushOnly = true, .preserveComplexItems = false}, false),
          "applyErasePlan should erase doodad wall");
  require(tileContains(map.getTile(left), 202),
          "autoBorder=false must skip redo_borders on applyErasePlan");

  // Re-place with autoBorder=false -> no rebuild of newly placed wall neighbor.
  settings.setAutoBorder(false);
  const auto wallPos2 = Domain::Position{15, 10, 7};
  const auto wallPos3 = Domain::Position{16, 10, 7};
  wPtr->draw(map, map.getOrCreateTile(wallPos2), wCtx);
  const auto noAutoPlan = dWallPtr->buildPlacementPlan(wallPos3, &settings, 0, &map, false, 3u);
  dWallPtr->applyPlacementPlan(map, wallPos3, noAutoPlan, dCtx);
  require(tileContains(map.getTile(wallPos2), 200) && !tileContains(map.getTile(wallPos2), 202),
          "autoBorder=false must skip redo_borders on applyPlacementPlan");
}

void testDuplicateWallCleanupAndRemoveOptionalBorder() {
  Services::ClientDataService cd;
  setupTypes(cd);
  BrushRegistry registry;
  registry.setClientDataService(&cd);

  auto stone = std::make_unique<WallBrush>("stone", 200, registry);
  stone->addWallItem(WallAlign::Horizontal, 200, 10);
  stone->addWallItem(WallAlign::EastEnd, 201, 10);
  auto other = std::make_unique<WallBrush>("other", 500, registry);
  other->addWallItem(WallAlign::Horizontal, 500, 10);
  auto *stonePtr = stone.get();
  auto *otherPtr = other.get();
  registry.addBrush(std::move(stone));
  registry.addBrush(std::move(other));

  auto doodad = std::make_unique<DoodadBrush>("wall_arch", 201, registry, false);
  doodad->setOnBlocking(true);
  doodad->setRedoBorders(true);
  doodad->setRemoveOptionalBorder(true);
  DoodadAlternative alt;
  alt.addSingleItem({.itemId = 201, .chance = 10});
  doodad->addAlternative(std::move(alt));
  auto *doodadPtr = doodad.get();
  registry.addBrush(std::move(doodad));

  Domain::ChunkedMap map;
  map.createNew(16, 16, 1098);
  const Domain::Position pos{8, 8, 7};
  auto *tile = map.getOrCreateTile(pos);
  tile->setOptionalBorder(true);

  // Existing stone wall (200) with invalid ownerBrushId + unrelated other wall (500).
  auto oldStone = std::make_unique<Domain::Item>(200);
  oldStone->setType(cd.getItemTypeByServerId(200));
  tile->addItem(std::move(oldStone));
  auto unrelatedWall = std::make_unique<Domain::Item>(500);
  unrelatedWall->setType(cd.getItemTypeByServerId(500));
  unrelatedWall->setOwnerBrushId(registry.getBrushId(otherPtr));
  tile->addItem(std::move(unrelatedWall));

  Services::BrushSettingsService settings;
  settings.setAutoBorder(false);
  DrawContext ctx{
      .brushSettings = &settings,
      .clientData = &cd,
      .brushRegistry = &registry,
      .ownerBrushId = registry.getBrushId(doodadPtr),
  };
  const auto plan = doodadPtr->buildPlacementPlan(pos, &settings, 0, &map, false, 1u);
  doodadPtr->applyPlacementPlan(map, pos, plan, ctx);

  require(!tileContains(tile, 200),
          "duplicate-wall cleanup must remove old wall from same WallBrush");
  require(tileContains(tile, 201), "doodad wall 201 must be placed");
  require(tileContains(tile, 500),
          "duplicate-wall cleanup must preserve unrelated WallBrush item 500");
  require(!tile->hasOptionalBorder(),
          "removeOptionalBorder must clear optional_border when redoBorders_=true");

  // When redoBorders_=false, removeOptionalBorder must NOT clear optional_border.
  auto doodadNoRedo = std::make_unique<DoodadBrush>("no_redo_opt", 400, registry, false);
  doodadNoRedo->setOnBlocking(true);
  doodadNoRedo->setRedoBorders(false);
  doodadNoRedo->setRemoveOptionalBorder(true);
  DoodadAlternative nrAlt;
  nrAlt.addSingleItem({.itemId = 400, .chance = 10});
  doodadNoRedo->addAlternative(std::move(nrAlt));
  auto *nrPtr = doodadNoRedo.get();
  registry.addBrush(std::move(doodadNoRedo));

  const Domain::Position pos2{9, 8, 7};
  auto *tile2 = map.getOrCreateTile(pos2);
  tile2->setOptionalBorder(true);
  DrawContext nrCtx{.brushSettings = &settings, .clientData = &cd, .brushRegistry = &registry, .ownerBrushId = registry.getBrushId(nrPtr)};
  const auto nrPlan = nrPtr->buildPlacementPlan(pos2, &settings, 0, &map, false, 1u);
  nrPtr->applyPlacementPlan(map, pos2, nrPlan, nrCtx);
  require(tile2->hasOptionalBorder(),
          "removeOptionalBorder must NOT clear optional_border when redoBorders_=false");
  (void)stonePtr;
}

} // namespace

TME_TEST_MAIN(DoodadBorderSmoke) {
  try {
    testGroundAndWallRebuildSkipTableAndDeco();
    testDuplicateWallCleanupAndRemoveOptionalBorder();
    std::cout << "DoodadBorderSmoke passed\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "DoodadBorderSmoke failed: " << e.what() << "\n";
    return 1;
  }
}
