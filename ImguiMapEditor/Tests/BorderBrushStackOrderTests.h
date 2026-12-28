#pragma once

#include "AlignedBrushTestFixtures.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushId.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"
#include "Services/Autoborder/TileDiff.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Map/GroundFloodFill.h"
#include "Services/Map/WallMaterialSwap.h"
#include <cstdint>
#include <iostream>
#include <memory>
#include <vector>

namespace BorderBrushStackOrderTests {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Services;
using namespace MapEditor::Tests::AlignedFixtures;

inline void testRawAndBorderBrushOrderAgainstMountain() {
  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeDef(100, ItemGroup::Ground),
      makeDef(4793, ItemGroup::None, true, 1), // dirt border (order 1)
      makeDef(4464, ItemGroup::None, true, 2), // mountain cliff (order 2)
      makeDef(4465, ItemGroup::None, true, 2), // alt mountain (order 2)
      makeDef(9999, ItemGroup::None),          // common prop
  });

  BrushRegistry reg;
  reg.setClientDataService(&cd);
  BrushSettingsService settings;
  settings.setRawLikeSimone(true);
  settings.setAutoBorder(false);

  // 1) RawBrush(4793) on [4464, 9999] -> [4793, 4464, 9999]
  ChunkedMap map;
  map.createNew(16, 16, 1525);
  const Position p{5, 5, 7};
  auto *tile = map.getOrCreateTile(p);
  tile->emplaceGround(100, cd.getItemTypeByServerId(100));
  tile->addItem(makeTyped(cd, 4464));
  tile->addItem(makeTyped(cd, 9999));

  auto *raw4793 = reg.getOrCreateRAWBrush(4793);
  auto *raw4465 = reg.getOrCreateRAWBrush(4465);
  auto *raw4464 = reg.getOrCreateRAWBrush(4464);

  DrawContext ctx{.brushSettings = &settings,
                  .clientData = &cd,
                  .brushRegistry = &reg};
  raw4793->draw(map, tile, ctx);
  require(tileItemIds(tile) == (std::vector<uint16_t>{4793, 4464, 9999}),
          "RawBrush(4793, ord=1) must insert UNDER mountain(4464, ord=2)");

  // rawLikeSimone (no Alt): placing order=2 replaces existing order=2 while keeping order=1 & prop.
  raw4465->draw(map, tile, ctx);
  require(tileItemIds(tile) == (std::vector<uint16_t>{4793, 4465, 9999}),
          "rawLikeSimone order=2 must replace 4464 without removing 4793 or prop");

  // With Alt held: stacks second order=2 item after first order=2 and still after 4793.
  DrawContext altCtx = ctx;
  altCtx.modifiers = Modifiers::Alt;
  raw4464->draw(map, tile, altCtx);
  require(tileItemIds(tile) == (std::vector<uint16_t>{4793, 4465, 4464, 9999}),
          "RawBrush Alt order=2 must stack after existing order=2 and after 4793");

  // 2) BorderBrush(id=7 containing 4793) on [4464, 9999] -> [4793, 4464, 9999]
  BorderBlock b7;
  b7.setTemplateId(7);
  b7.addItem(EdgeType::S, 4793, 10);
  b7.addItem(EdgeType::DNW, 4793, 10);
  reg.registerBorderTemplate(7, b7);
  auto *borderBrush = reg.getBorderBrush(7);
  require(borderBrush != nullptr, "BorderBrush 7 missing");

  const Position p2{6, 5, 7};
  auto *t2 = map.getOrCreateTile(p2);
  t2->emplaceGround(100, cd.getItemTypeByServerId(100));
  t2->addItem(makeTyped(cd, 4464));
  t2->addItem(makeTyped(cd, 9999));

  DrawContext bCtx = ctx;
  bCtx.ownerBrushId = reg.getBrushId(borderBrush);
  borderBrush->draw(map, t2, bCtx);
  require(t2->getGround() && t2->getGround()->getServerId() == 100,
          "BorderBrush must not modify ground");
  require(tileItemIds(t2) == (std::vector<uint16_t>{4793, 4464, 9999}),
          "BorderBrush(4793, ord=1) must insert UNDER mountain(4464, ord=2)");
}

inline void testGroundBorderUpdaterPreservesTopOrderAndZOrder() {
  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeDef(100, ItemGroup::Ground),         // dirt base
      makeDef(101, ItemGroup::Ground),         // mountain ground
      makeDef(102, ItemGroup::Ground),         // low-z grass
      makeDef(103, ItemGroup::Ground),         // high-z sand
      makeDef(4793, ItemGroup::None, true, 1), // dirt border / tiny carpet (ord=1)
      makeDef(4701, ItemGroup::None, true, 1), // low-z border (ord=1)
      makeDef(4702, ItemGroup::None, true, 1), // high-z border (ord=1)
      makeDef(4464, ItemGroup::None, true, 2), // optional mountain border (ord=2)
      makeDef(9999, ItemGroup::None),          // common prop
  });

  BrushRegistry reg;
  reg.setClientDataService(&cd);
  BrushSettingsService settings;
  settings.setAutoBorder(true);
  settings.setBorderBrushMergeWithGround(true);

  auto makeSimpleBorder = [&](uint32_t id, uint16_t sid, bool opt = false) {
    BorderBlock blk;
    blk.setTemplateId(id);
    blk.setOptional(opt);
    for (int e = 1; e <= 12; ++e) {
      blk.addItem(static_cast<EdgeType>(e), sid, 10);
    }
    reg.registerBorderTemplate(id, blk);
    return blk;
  };
  makeSimpleBorder(7, 4793, false);
  const BorderBlock bLow = makeSimpleBorder(71, 4701, false);
  const BorderBlock bHigh = makeSimpleBorder(72, 4702, false);
  const BorderBlock bOpt29 = makeSimpleBorder(29, 4464, true);

  auto dirtPtr = std::make_unique<GroundBrush>("dirt", 100, reg);
  dirtPtr->addGroundItem(100, 10);
  dirtPtr->setZOrder(50);
  auto *dirt = dirtPtr.get();
  reg.addBrush(std::move(dirtPtr));

  auto mtnPtr = std::make_unique<GroundBrush>("mountain", 101, reg);
  mtnPtr->addGroundItem(101, 10);
  mtnPtr->setZOrder(500);
  mtnPtr->setOptionalBorder(bOpt29, true);
  auto *mtn = mtnPtr.get();
  reg.addBrush(std::move(mtnPtr));

  auto lowPtr = std::make_unique<GroundBrush>("low_grass", 102, reg);
  lowPtr->addGroundItem(102, 10);
  lowPtr->setZOrder(100);
  lowPtr->addBorderRule({.block = bLow, .outer = true, .targetName = "all"});
  reg.addBrush(std::move(lowPtr));

  auto highPtr = std::make_unique<GroundBrush>("high_sand", 103, reg);
  highPtr->addGroundItem(103, 10);
  highPtr->setZOrder(200);
  highPtr->addBorderRule({.block = bHigh, .outer = true, .targetName = "all"});
  reg.addBrush(std::move(highPtr));

  auto tinyPtr = std::make_unique<CarpetBrush>("cave ground (tiny)", 4793, reg);
  tinyPtr->addAlignedItem(EdgeType::Center, 4793, 10);
  auto *tinyCarpet = tinyPtr.get();
  reg.addBrush(std::move(tinyPtr));

  auto *border7 = reg.getBorderBrush(7);
  require(border7 != nullptr, "BorderBrush 7 missing");

  // Subtest A & B: emitting order=2 optional border 4464 over surviving CarpetBrush
  // or BorderBrush order=1 4793 must keep [4793, 4464, 9999] (never [4464, 4793, 9999]).
  for (const BrushId survivingOwner :
       {reg.getBrushId(tinyCarpet), reg.getBrushId(border7)}) {
    ChunkedMap map;
    map.createNew(16, 16, 1525);
    const Position pMtn{5, 4, 7};
    const Position pCenter{5, 5, 7};
    auto *tm = map.getOrCreateTile(pMtn);
    tm->emplaceGround(101, cd.getItemTypeByServerId(101));
    tm->setGroundBrushId(reg.getBrushId(mtn));

    auto *tc = map.getOrCreateTile(pCenter);
    tc->emplaceGround(100, cd.getItemTypeByServerId(100));
    tc->setGroundBrushId(reg.getBrushId(dirt));
    tc->setOptionalBorder(true);
    tc->addItem(makeTyped(cd, 4793, survivingOwner));
    tc->addItem(makeTyped(cd, 9999));

    DrawContext ctx{.brushSettings = &settings,
                    .clientData = &cd,
                    .brushRegistry = &reg};
    mtn->rebuildTile(map, pCenter, ctx);
    require(tileItemIds(tc) == (std::vector<uint16_t>{4793, 4464, 9999}),
            "GroundBorderUpdater must place ord=2 4464 AFTER surviving ord=1 4793");
  }

  // Subtest C: ascending zOrder among same-topOrder (ord=1) borders preserved alongside ord=2 4464.
  {
    ChunkedMap map;
    map.createNew(16, 16, 1525);
    map.getOrCreateTile({5, 4, 7})->emplaceGround(101, cd.getItemTypeByServerId(101));
    map.getOrCreateTile({4, 5, 7})->emplaceGround(102, cd.getItemTypeByServerId(102));
    map.getOrCreateTile({6, 5, 7})->emplaceGround(103, cd.getItemTypeByServerId(103));
    auto *tc = map.getOrCreateTile({5, 5, 7});
    tc->emplaceGround(100, cd.getItemTypeByServerId(100));
    tc->setOptionalBorder(true);
    tc->addItem(makeTyped(cd, 9999));

    DrawContext ctx{.brushSettings = &settings,
                    .clientData = &cd,
                    .brushRegistry = &reg};
    dirt->rebuildTile(map, {5, 5, 7}, ctx);
    require(tileItemIds(tc) == (std::vector<uint16_t>{4701, 4702, 4464, 9999}),
            "GroundBorderUpdater must keep ascending zOrder (4701 < 4702) under ord=2 4464");
  }
}

inline void populateStackOrderClientData(ClientDataService &cd) {
  auto makeGroundEquiv = [](uint16_t id, uint16_t base) {
    ItemDefinition d = makeDef(id, ItemGroup::Ground);
    d.border_base_ground_id = base;
    return d;
  };
  cd.getMutableItemDefinitionStore().setItems({
      makeDef(100, ItemGroup::Ground),
      makeDef(200, ItemGroup::Ground),
      makeDef(5100, ItemGroup::Ground),
      makeGroundEquiv(5101, 5100),
      makeDef(5103, ItemGroup::Ground),
      makeDef(4793, ItemGroup::None, true, 1),          // ord=1 border
      makeDef(4794, ItemGroup::None, true, 1),          // second ord=1 border
      makeDef(5050, ItemGroup::None, true, 1),          // ord=1 border
      makeDef(5299, ItemGroup::None, true, 1),          // ord=1 overlay border
      makeDef(4464, ItemGroup::None, true, 2),          // ord=2 mountain border
      makeDef(4465, ItemGroup::None, true, 2),          // second ord=2 border
      makeDef(1025, ItemGroup::None, true, 2),          // ord=2 wall
      makeDef(1026, ItemGroup::None, true, 2),          // ord=2 wall B
      makeDefFlags(1209, ItemGroup::Door, ItemFlag::OnTop, 3), // OnTop door (ord=3)
      makeDefFlags(1210, ItemGroup::Door, ItemFlag::OnTop, 3), // OnTop wall/door B (ord=3)
      makeDef(2406, ItemGroup::None),                   // wall decoration
      makeDef(8500, ItemGroup::None),                   // non-bottom carpet
      makeDef(9999, ItemGroup::None),                   // common prop
  });
}

inline void testDualGridBorderAndCarpetStackOrder() {
  ClientDataService cd;
  populateStackOrderClientData(cd);
  BrushSettingsService settings;
  settings.setAutoBorder(true);

  BrushRegistry reg;
  reg.setClientDataService(&cd);
  BorderBlock dirtBlk;
  dirtBlk.setTemplateId(7);
  for (int e = 1; e <= 12; ++e) {
    dirtBlk.addItem(static_cast<EdgeType>(e), 4793, 10);
  }
  reg.registerBorderTemplate(7, dirtBlk);
  auto dirtPtr = std::make_unique<GroundBrush>("ba_dirt", 200, reg);
  dirtPtr->addGroundItem(200, 10);
  dirtPtr->setZOrder(20);
  dirtPtr->addBorderRule({.block = dirtBlk, .outer = true});
  auto *dirt = dirtPtr.get();
  reg.addBrush(std::move(dirtPtr));

  auto carpetPtr = std::make_unique<CarpetBrush>("ba_carpet", 8500, reg);
  for (int e = 1; e <= 13; ++e) {
    carpetPtr->addAlignedItem(static_cast<EdgeType>(e), 8500, 10);
  }
  auto *carpet = carpetPtr.get();
  reg.addBrush(std::move(carpetPtr));

  ChunkedMap map = makeGroundMap(&cd, 100, 16, 16, 0, 15);
  const Position p{6, 6, 7};
  auto *t = map.getTile(p);
  t->addItem(makeTyped(cd, 4464));
  t->addItem(makeTyped(cd, 9999));

  Autoborder::AutoborderExperimentalConfig expCfg;
  expCfg.enable_border_art = true;
  DrawContext ctx{.brushSettings = &settings,
                  .clientData = &cd,
                  .brushRegistry = &reg};
  const std::vector<Position> verts{p};
  auto diffs = Autoborder::planDualGridBorderArtFromVertices(
      map, *dirt, verts, expCfg, ctx, 42u, false);
  Autoborder::applyTileDiffs(map, std::move(diffs));
  require(tileItemIds(map.getTile(p)) == (std::vector<uint16_t>{4793, 4464, 9999}),
          "DualGrid Ground BorderArt must place ord=1 4793 under ord=2 4464");

  auto cDiffs = Autoborder::planDualGridCarpetArtFromVertices(
      map, *carpet, verts, expCfg, ctx, 42u, false);
  Autoborder::applyTileDiffs(map, std::move(cDiffs));
  require(tileItemIds(map.getTile(p)) ==
              (std::vector<uint16_t>{4793, 4464, 8500, 9999}),
          "DualGrid Carpet BorderArt must place non-bottom carpet under prop 9999");
}

inline void testGroundSpecificCasesStackOrder() {
  ClientDataService cd;
  populateStackOrderClientData(cd);
  BrushSettingsService settings;
  settings.setAutoBorder(true);

  BrushRegistry reg;
  reg.setClientDataService(&cd);
  BorderBlock bLow;
  bLow.setTemplateId(981);
  bLow.addItem(EdgeType::S, 5050, 10);
  reg.registerBorderTemplate(981, bLow);

  BorderBlock bMtn;
  bMtn.setTemplateId(983);
  bMtn.setOptional(true);
  bMtn.addItem(EdgeType::W, 4464, 10);
  reg.registerBorderTemplate(983, bMtn);

  BorderBlock bGe;
  bGe.setTemplateId(982);
  bGe.setGroundEquivalent(5100);
  bGe.addItem(EdgeType::N, 5101, 10);
  SpecificCaseBlock sc;
  sc.addMatchItem(5101);
  sc.addReplaceAction(5101, 5299);
  bGe.addSpecificCase(sc);
  reg.registerBorderTemplate(982, bGe);

  auto gBase = std::make_unique<GroundBrush>("sc_base", 5100, reg);
  gBase->addGroundItem(5100, 10);
  gBase->setZOrder(10);
  auto *gBaseP = gBase.get();
  reg.addBrush(std::move(gBase));

  auto gLow = std::make_unique<GroundBrush>("sc_low", 100, reg);
  gLow->addGroundItem(100, 10);
  gLow->setZOrder(15);
  gLow->addBorderRule({.block = bLow, .outer = true});
  auto *gLowP = gLow.get();
  reg.addBrush(std::move(gLow));

  auto gGe = std::make_unique<GroundBrush>("sc_ge", 5103, reg);
  gGe->addGroundItem(5103, 10);
  gGe->setZOrder(20);
  gGe->addBorderRule({.block = bGe, .outer = true});
  auto *gGeP = gGe.get();
  reg.addBrush(std::move(gGe));

  ChunkedMap map;
  map.createNew(16, 16, 1525);
  auto makeCtx = [&](const GroundBrush *b) {
    return DrawContext{.brushSettings = &settings,
                       .clientData = &cd,
                       .brushRegistry = &reg,
                       .ownerBrushId = reg.getBrushId(b)};
  };
  auto *tc = map.getOrCreateTile({8, 8, 7});
  gBaseP->draw(map, tc, makeCtx(gBaseP));
  tc->addItem(makeTyped(cd, 4464, reg.getBrushId(reg.getBorderBrush(983))));
  tc->addItem(makeTyped(cd, 9999));
  gLowP->draw(map, map.getOrCreateTile({8, 9, 7}), makeCtx(gLowP));
  gGeP->draw(map, map.getOrCreateTile({8, 7, 7}), makeCtx(gGeP));
  require(tileItemIds(tc) == (std::vector<uint16_t>{5050, 5299, 4464, 9999}),
          "GroundSpecificCases pendingOverlayBorder (5299, ord=1) must stay under ord=2 4464");
}

inline void testWallDoorAndMaterialSwapStackOrder() {
  ClientDataService cd;
  populateStackOrderClientData(cd);

  BrushRegistry reg;
  reg.setClientDataService(&cd);
  auto wallAPtr = std::make_unique<WallBrush>("wall_a", 1025, reg);
  wallAPtr->addWallItem(WallAlign::Horizontal, 1025, 10);
  DoorNode doorA;
  doorA.type = DoorType::Normal;
  doorA.isOpen = false;
  doorA.items.push_back(1209);
  wallAPtr->addDoorItem(WallAlign::Horizontal, doorA);
  auto *wallA = wallAPtr.get();
  reg.addBrush(std::move(wallAPtr));

  auto wallBPtr = std::make_unique<WallBrush>("wall_b", 1210, reg);
  wallBPtr->addWallItem(WallAlign::Horizontal, 1210, 10); // OnTop order=3 wall target
  auto *wallB = wallBPtr.get();
  reg.addBrush(std::move(wallBPtr));

  auto decoPtr = std::make_unique<WallDecorationBrush>("wall_deco", 2406, reg);
  decoPtr->addWallItem(WallAlign::Horizontal, 2406, 10);
  auto *deco = decoPtr.get();
  reg.addBrush(std::move(decoPtr));

  ChunkedMap map;
  map.createNew(16, 16, 1525);
  const Position pw{4, 4, 7};
  auto *tw = map.getOrCreateTile(pw);
  tw->emplaceGround(100, cd.getItemTypeByServerId(100));
  tw->addItem(makeTyped(cd, 4793));
  tw->addItem(makeTyped(cd, 1025, reg.getBrushId(wallA)));
  tw->insertItem(2, makeTyped(cd, 2406, reg.getBrushId(deco)));
  tw->addItem(makeTyped(cd, 9999));

  require(wallA->applyDoor(map, *tw, DoorType::Normal, false, false),
          "applyDoor must succeed");
  require(tileItemIds(tw) == (std::vector<uint16_t>{4793, 9999, 2406, 1209}),
          "P1-12: applyDoor morphing ord=2 wall to OnTop door must maintain strict [Order1 | Common | OnTop] order");

  require(wallA->removeDoor(map, *tw), "removeDoor must succeed");
  require(tileItemIds(tw) == (std::vector<uint16_t>{4793, 1025, 9999, 2406}),
          "removeDoor morphing OnTop door back to ord=2 wall keeps ord=0 deco in common tier (P2-03)");

  const auto swapPlan = Services::Map::planWallMaterialSwap(
      map, reg, pw, *wallB, 7u, false, 64);
  require(swapPlan.valid && swapPlan.diffs.size() == 1 && swapPlan.diffs[0].after,
          "WallMaterialSwap plan must succeed");
  require(tileItemIds(swapPlan.diffs[0].after.get()) ==
              (std::vector<uint16_t>{4793, 9999, 2406, 1210}),
          "WallMaterialSwap changing ord=2 wall to OnTop wall must preserve tier ordering");
}

inline void testBorderOnlyFloodFillStackOrder() {
  ClientDataService cd;
  populateStackOrderClientData(cd);
  BrushSettingsService settings;
  settings.setAutoBorder(true);

  BrushRegistry reg;
  reg.setClientDataService(&cd);
  BorderBlock srcBlk;
  srcBlk.setTemplateId(991);
  srcBlk.addItem(EdgeType::N, 5050, 10);
  reg.registerBorderTemplate(991, srcBlk);
  auto gSrc = std::make_unique<GroundBrush>("ff_src", 100, reg);
  gSrc->addGroundItem(100, 10);
  gSrc->addBorderRule({.block = srcBlk, .outer = true});
  reg.addBrush(std::move(gSrc));

  BorderBlock dstBlk;
  dstBlk.setTemplateId(992);
  dstBlk.addItem(EdgeType::N, 4464, 10);
  reg.registerBorderTemplate(992, dstBlk);
  auto gDst = std::make_unique<GroundBrush>("ff_dst", 200, reg);
  gDst->addGroundItem(200, 10);
  gDst->addBorderRule({.block = dstBlk, .outer = true});
  auto *gDstP = gDst.get();
  reg.addBrush(std::move(gDst));

  ChunkedMap ffMap;
  ffMap.createNew(16, 16, 1525);
  const Position pf{7, 7, 7};
  auto *tf = ffMap.getOrCreateTile(pf);
  tf->emplaceGround(5100, cd.getItemTypeByServerId(5100));
  tf->addItem(makeTyped(cd, 5050)); // ord=1 -> will swap to 4464 (ord=2)
  tf->addItem(makeTyped(cd, 4793)); // ord=1 surviving border
  tf->addItem(makeTyped(cd, 9999)); // common prop

  Autoborder::AutoborderEngine engine;
  DrawContext ffCtx{.brushSettings = &settings,
                    .clientData = &cd,
                    .brushRegistry = &reg};
  Services::Map::GroundFloodFillOptions ffOpts;
  ffOpts.client_data = &cd;
  ffOpts.hovered_item_id = 5050;
  const auto ffPlan = Services::Map::planGroundFloodFill(
      ffMap, engine, *gDstP, pf, ffCtx, 64, nullptr, true, &ffOpts);
  require(ffPlan.valid && ffPlan.border_only_swap && ffPlan.diffs.size() == 1 &&
              ffPlan.diffs[0].after,
          "Border-only flood fill plan must succeed");
  require(tileItemIds(ffPlan.diffs[0].after.get()) ==
              (std::vector<uint16_t>{4793, 4464, 9999}),
          "Border-only flood fill swapping ord=1 -> ord=2 must re-sort 4464 after 4793");
}

inline void testTileAddBorderItemOnTopPlacement() {
  ClientDataService cd;
  populateStackOrderClientData(cd);

  Tile tile(Position{3, 3, 7});
  tile.emplaceGround(100, cd.getItemTypeByServerId(100));
  tile.addItem(makeTyped(cd, 4793)); // ord=1 AlwaysOnBottom
  tile.addItem(makeTyped(cd, 4464)); // ord=2 AlwaysOnBottom
  tile.addItem(makeTyped(cd, 9999)); // normal prop

  // addBorderItem with an isOnTop() item must append to the end (above normal props).
  tile.addBorderItem(makeTyped(cd, 1209));
  require(tileItemIds(&tile) == (std::vector<uint16_t>{4793, 4464, 9999, 1209}),
          "Tile::addBorderItem must place isOnTop() item at end of items_ above normal props");

  // Subsequent AlwaysOnBottom borders stay in their bottom tiers below props & isOnTop().
  tile.addBorderItem(makeTyped(cd, 4794));
  require(tileItemIds(&tile) == (std::vector<uint16_t>{4794, 4793, 4464, 9999, 1209}),
          "Tile::addBorderItem ord=1 must insert before existing ord=1 while leaving isOnTop() at end");

  // On a tile without normal props ([4793, 1209]), ord=2 addBorderItem must stop before isOnTop().
  Tile noPropTile(Position{4, 3, 7});
  noPropTile.addItem(makeTyped(cd, 4793));
  noPropTile.addBorderItem(makeTyped(cd, 1209));
  noPropTile.addBorderItem(makeTyped(cd, 4465));
  require(tileItemIds(&noPropTile) == (std::vector<uint16_t>{4793, 4465, 1209}),
          "Tile::addBorderItem ord=2 must insert before isOnTop() item");
}

inline void runAll() {
  testRawAndBorderBrushOrderAgainstMountain();
  testGroundBorderUpdaterPreservesTopOrderAndZOrder();
  testDualGridBorderAndCarpetStackOrder();
  testGroundSpecificCasesStackOrder();
  testWallDoorAndMaterialSwapStackOrder();
  testBorderOnlyFloodFillStackOrder();
  testTileAddBorderItemOnTopPlacement();
  std::cout << "[PASS] Stack order regression tests (Raw/Border/Ground/DualGrid/SpecificCases/WallDoor/FloodFill/AddBorderOnTop)\n";
}

} // namespace BorderBrushStackOrderTests
