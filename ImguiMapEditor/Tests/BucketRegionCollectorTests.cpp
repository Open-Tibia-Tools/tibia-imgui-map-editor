#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Application/Selection/BucketRegionPreview.h"
#include "Application/ZoneSystemSetup.h"
#include "BucketFillTestHelpers.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/HouseBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "Domain/Zones/TileZoneStoreBase.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Map/Fill/BucketRegionCollector.h"
#include "Services/Map/Fill/FillStrategyRegistry.h"
#include "Services/Map/GroundFloodFill.h"
#include "Services/Preview/PreviewService.h"
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>

namespace {

using namespace BucketFillTestHelpers;
using namespace MapEditor;
using namespace MapEditor::Services;
using MapEditor::Services::Map::Fill::BucketPlanarBitset;
using MapEditor::Services::Map::Fill::BucketRegionCollector;
using MapEditor::Services::Map::Fill::BucketRegionResult;
using MapEditor::Services::Map::Fill::BucketVisualKind;

void testCollectorVisualKindsAccentsAndMasks() {
  BrushRegistry reg;
  BorderBlock outerBlk;
  for (int e = 1; e <= 12; ++e) {
    outerBlk.addItem(static_cast<EdgeType>(e), static_cast<uint32_t>(5000 + e),
                     10);
  }
  reg.registerBorderTemplate(40, outerBlk);

  auto earthPtr = std::make_unique<GroundBrush>("bp_earth", 101, reg);
  earthPtr->addGroundItem(101, 10);
  earthPtr->setZOrder(10);
  auto *earth = earthPtr.get();
  reg.addBrush(std::move(earthPtr));

  auto greenPtr = std::make_unique<GroundBrush>("bp_green", 200, reg);
  greenPtr->addGroundItem(200, 10);
  greenPtr->setZOrder(20);
  greenPtr->addBorderRule(
      {.block = *reg.getBorderTemplate(40), .outer = true, .targetName = "all"});
  auto *green = greenPtr.get();
  reg.addBrush(std::move(greenPtr));

  auto grassPtr = std::make_unique<GroundBrush>("bp_grass", 4526, reg);
  grassPtr->addGroundItem(4526, 10);
  grassPtr->addBorderRule(
      {.block = *reg.getBorderTemplate(40), .outer = true, .targetName = "all"});
  reg.addBrush(std::move(grassPtr));

  auto carpetPtr = std::make_unique<CarpetBrush>("bp_carpet", 3300, reg);
  carpetPtr->addAlignedItem(EdgeType::Center, 3300, 10);
  auto *carpet = carpetPtr.get();
  reg.addBrush(std::move(carpetPtr));

  auto doodadPtr = std::make_unique<DoodadBrush>("bp_doodad", 4100, reg, true);
  DoodadAlternative alt;
  alt.addSingleItem(SingleItem{.itemId = 4100, .chance = 10});
  doodadPtr->addAlternative(std::move(alt));
  auto *doodad = doodadPtr.get();
  reg.addBrush(std::move(doodadPtr));

  ChunkedMap map;
  map.createNew(12, 12, 1098);
  for (int32_t y = 1; y <= 7; ++y) {
    for (int32_t x = 1; x <= 7; ++x) {
      map.getOrCreateTile({x, y, 7})->emplaceGround(101, nullptr);
    }
  }
  map.getTile({4, 4, 7})->emplaceGround(4526, nullptr);

  BrushSettingsService settings;
  check(settings.getCarpetStackMode(),
        "BrushSettingsService must default carpetStackMode to true");
  settings.setAutoBorder(true);
  {
    const Position defaultStackMask[1] = {{2, 2, 7}};
    BucketRegionResult stackCarpetRes;
    check(BucketRegionCollector::collect(
              {.map = &map,
               .registry = &reg,
               .brush_settings = &settings,
               .brush = carpet,
               .cursor_pos = {2, 2, 7},
               .viewport_bounds = {0, 0, 11, 11},
               .selection_mask = defaultStackMask},
              stackCarpetRes) &&
              stackCarpetRes.valid && stackCarpetRes.is_ground_like,
          "Selection-masked Carpet fill collector must succeed with default carpetStackMode=true");
  }
  settings.setCarpetStackMode(false);
  Map::Fill::FillStrategyRegistry fillReg;
  fillReg.registerDefaultStrategies();

  BucketRegionResult gRes;
  check(BucketRegionCollector::collect(
            {.map = &map,
             .registry = &reg,
             .brush_settings = &settings,
             .brush = green,
             .cursor_pos = {4, 4, 7},
             .viewport_bounds = {0, 0, 11, 11}},
            gRes) &&
            gRes.visual_kind == BucketVisualKind::NormalFill &&
            gRes.badge_accent_argb == 0xFF4AE8D8u,
        "Ground fill must use NormalFill and Mint-Cyan 0xFF4AE8D8 accent");

  // Border-only swap (amber) and clear (coral red) accents on collector & strategy.
  ChunkedMap bMap;
  bMap.createNew(8, 8, 1098);
  auto *bt = bMap.getOrCreateTile({3, 3, 7});
  bt->emplaceGround(101, nullptr);
  auto srcBorderBrush = std::make_unique<GroundBrush>("bp_srcb", 250, reg);
  srcBorderBrush->addGroundItem(250, 10);
  BorderBlock srcBlk;
  srcBlk.addItem(EdgeType::N, 5101, 10);
  srcBorderBrush->addBorderRule({.block = srcBlk, .outer = true});
  reg.addBrush(std::move(srcBorderBrush));
  bt->addItemDirect(std::make_unique<Item>(5101));

  BucketRegionResult swapRes, clearRes;
  check(BucketRegionCollector::collect(
            {.map = &bMap,
             .registry = &reg,
             .brush_settings = &settings,
             .brush = green,
             .cursor_pos = {3, 3, 7},
             .viewport_bounds = {0, 0, 7, 7},
             .hovered_item_id = 5101},
            swapRes) &&
            swapRes.border_only_swap &&
            swapRes.visual_kind == BucketVisualKind::BorderSwap &&
            swapRes.badge_accent_argb == 0xFFFFC857u,
        "Border Swap must use BorderSwap and amber 0xFFFFC857 accent");

  check(BucketRegionCollector::collect(
            {.map = &bMap,
             .registry = &reg,
             .brush_settings = &settings,
             .brush = earth,
             .cursor_pos = {3, 3, 7},
             .viewport_bounds = {0, 0, 7, 7},
             .hovered_item_id = 5101},
            clearRes) &&
            clearRes.border_only_swap &&
            clearRes.visual_kind == BucketVisualKind::EraseFill &&
            clearRes.badge_accent_argb == 0xFFFF6E6Eu,
        "Clear Borders must use EraseFill and coral red 0xFFFF6E6E accent");

  BucketRegionResult carpetRes, doodadRes;
  check(!BucketRegionCollector::collect(
            {.map = &map,
             .registry = &reg,
             .brush_settings = &settings,
             .brush = carpet,
             .cursor_pos = {2, 2, 7},
             .viewport_bounds = {0, 0, 11, 11}},
            carpetRes) &&
            !carpetRes.valid && carpetRes.badge_accent_argb != 0u &&
            carpetRes.badge_text.find("Carpet Swap") != std::string::npos &&
            carpetRes.badge_text.find("Click: Apply") == std::string::npos,
        "Unmasked Carpet collector on bare floor must refuse with Carpet Swap info badge");
  const Position singleCarpetMask[1] = {{2, 2, 7}};
  check(BucketRegionCollector::collect(
            {.map = &map,
             .registry = &reg,
             .brush_settings = &settings,
             .brush = carpet,
             .cursor_pos = {2, 2, 7},
             .viewport_bounds = {0, 0, 11, 11},
             .selection_mask = singleCarpetMask},
            carpetRes) &&
            carpetRes.valid && carpetRes.badge_accent_argb != 0u &&
            carpetRes.badge_text.find("Click: Apply") == std::string::npos,
        "Selection-masked Carpet fill collector must populate accent and concise badge");
  check(BucketRegionCollector::collect(
            {.map = &map,
             .registry = &reg,
             .brush_settings = &settings,
             .brush = doodad,
             .cursor_pos = {2, 2, 7},
             .viewport_bounds = {0, 0, 11, 11}},
            doodadRes) &&
            doodadRes.valid && doodadRes.badge_accent_argb != 0u &&
            doodadRes.badge_text.find("Z/X: Reroll") == std::string::npos &&
            doodadRes.badge_text.find("Click: Apply") == std::string::npos,
        "Doodad fill badge must omit obsolete Z/X: Reroll suffix");

  const auto swapPlan = fillReg.plan(
      {.map = &bMap,
       .registry = &reg,
       .brushSettings = &settings,
       .brush = green,
       .hoveredItemId = 5101},
      {3, 3, 7});
  const auto clearPlan = fillReg.plan(
      {.map = &bMap,
       .registry = &reg,
       .brushSettings = &settings,
       .brush = earth,
       .hoveredItemId = 5101},
      {3, 3, 7});
  check(swapPlan.valid && clearPlan.valid,
        "FillStrategyRegistry must produce valid swap and clear plans");

  // Wall, Flag (NoPvP blue & PZ green), and House erase accents.
  auto wallSrc = std::make_unique<WallBrush>("bp_ws", 1000, reg);
  registerBasicWall(*wallSrc);
  auto *wsP = wallSrc.get();
  reg.addBrush(std::move(wallSrc));
  auto wallDst = std::make_unique<WallBrush>("bp_wd", 2000, reg);
  wallDst->addWallItem(WallAlign::Pole, 2000, 10);
  auto *wdP = wallDst.get();
  reg.addBrush(std::move(wallDst));
  ChunkedMap wMap;
  wMap.createNew(6, 6, 1098);
  wMap.getOrCreateTile({2, 2, 7})->addItemDirect(makeOwned(reg, *wsP, 1000));
  const auto wPlan = fillReg.plan(
      {.map = &wMap, .registry = &reg, .brushSettings = &settings, .brush = wdP},
      {2, 2, 7});
  BucketRegionResult wRes;
  check(wPlan.valid &&
            BucketRegionCollector::collect(
                {.map = &wMap,
                 .registry = &reg,
                 .brush_settings = &settings,
                 .brush = wdP,
                 .cursor_pos = {2, 2, 7},
                 .viewport_bounds = {0, 0, 5, 5}},
                wRes) &&
            wRes.visual_kind == BucketVisualKind::NormalFill &&
            wRes.badge_accent_argb == 0xFF55D4FFu &&
            wRes.badge_text.find("Swap -> ") != std::string::npos,
        "Wall swap collector must produce NormalFill with 0xFF55D4FF accent and Swap badge");

  FlagBrush noPvp(TileFlag::NoPvp, "NoPvP");
  BucketRegionResult fRes;
  check(BucketRegionCollector::collect(
            {.map = &map,
             .registry = &reg,
             .brush_settings = &settings,
             .brush = &noPvp,
             .cursor_pos = {2, 2, 7},
             .viewport_bounds = {0, 0, 11, 11}},
            fRes) &&
            fRes.badge_accent_argb == 0xFF4499FFu,
        "NoPvp accent must be 0xFF4499FF");
  FlagBrush pzFlag(TileFlag::ProtectionZone, "PZ");
  const Position maskTile[1] = {{2, 2, 7}};
  check(BucketRegionCollector::collect(
            {.map = &map,
             .registry = &reg,
             .brush_settings = &settings,
             .brush = &pzFlag,
             .cursor_pos = {2, 2, 7},
             .viewport_bounds = {0, 0, 11, 11},
             .selection_mask = maskTile},
            fRes) &&
            fRes.badge_accent_argb == 0xFF22CC66u,
        "Selection-masked PZ accent must be 0xFF22CC66");

  // Selection-masked Carpet fill/erase & Eraser item/super-erase targeting.
  {
    ChunkedMap mMap;
    mMap.createNew(6, 6, 1098);
    auto *mt = mMap.getOrCreateTile({2, 2, 7});
    mt->emplaceGround(101, nullptr);
    mt->addItemDirect(makeOwned(reg, *carpet, 3300));
    auto uniq = std::make_unique<Item>(7777);
    uniq->setActionId(123);
    mt->addItemDirect(std::move(uniq));
    mt->addItemDirect(std::make_unique<Item>(5101));
    const Position mPos[1] = {{2, 2, 7}};
    BucketRegionResult mr;
    check(BucketRegionCollector::collect(
              {.map = &mMap,
               .registry = &reg,
               .brush_settings = &settings,
               .brush = carpet,
               .cursor_pos = {2, 2, 7},
               .viewport_bounds = {0, 0, 5, 5},
               .selection_mask = mPos},
              mr) &&
              mr.valid && mr.is_ground_like,
          "Masked Carpet fill must use is_ground_like=true");
    check(BucketRegionCollector::collect(
              {.map = &mMap,
               .registry = &reg,
               .brush_settings = &settings,
               .brush = carpet,
               .cursor_pos = {2, 2, 7},
               .viewport_bounds = {0, 0, 5, 5},
               .erase_mode = true,
               .selection_mask = mPos},
              mr) &&
              mr.valid && !mr.is_ground_like && mr.target_entities.size() == 1 &&
              mr.target_entities[0].stack_index == 0u,
          "Masked Carpet erase must target only carpet item (index 0)");
    EraserBrush er;
    check(BucketRegionCollector::collect(
              {.map = &mMap,
               .registry = &reg,
               .brush_settings = &settings,
               .brush = &er,
               .cursor_pos = {2, 2, 7},
               .viewport_bounds = {0, 0, 5, 5},
               .selection_mask = mPos},
              mr) &&
              mr.valid && mr.target_entities.size() == 1 &&
              mr.target_entities[0].stack_index == 0u,
          "Masked Eraser (leaveUnique) must skip unique and border items");
    check(BucketRegionCollector::collect(
              {.map = &mMap,
               .registry = &reg,
               .brush_settings = &settings,
               .brush = &er,
               .cursor_pos = {2, 2, 7},
               .viewport_bounds = {0, 0, 5, 5},
               .erase_mode = true,
               .selection_mask = mPos},
              mr) &&
              mr.valid && mr.super_erase && mr.target_entities.size() == 3,
          "Masked Super-Erase must target non-unique items + border + ground");
  }

  // Out-of-bounds non-Ground & BorderOnly seed clipping.
  {
    ChunkedMap oobMap;
    oobMap.createNew(10, 10, 1098);
    auto *ot = oobMap.getOrCreateTile({8, 8, 7});
    ot->emplaceGround(101, nullptr);
    ot->addItemDirect(std::make_unique<Item>(5101));
    BucketRegionResult oobRes;
    check(!BucketRegionCollector::collect(
              {.map = &oobMap,
               .registry = &reg,
               .brush_settings = &settings,
               .brush = &noPvp,
               .cursor_pos = {8, 8, 7},
               .viewport_bounds = {0, 0, 3, 3}},
              oobRes) &&
              oobRes.viewport_clipped && oobRes.tiles.empty() &&
              oobRes.target_entities.empty(),
          "Out-of-bounds non-Ground seed must clip cleanly");
    check(!BucketRegionCollector::collect(
              {.map = &oobMap,
               .registry = &reg,
               .brush_settings = &settings,
               .brush = green,
               .cursor_pos = {8, 8, 7},
               .viewport_bounds = {0, 0, 3, 3},
               .hovered_item_id = 5101},
              oobRes) &&
              oobRes.viewport_clipped && oobRes.tiles.empty() &&
              oobRes.target_entities.empty(),
          "Out-of-bounds BorderOnly seed must clip cleanly");
  }

  // ZoneBrush accents & House erase red accent.
  {
    ChunkedMap zMap;
    zMap.createNew(10, 10, 1310);
    MapFormatProfile prof;
    prof.zone_system_id = "tfs";
    zMap.setFormatProfile(prof);
    zMap.setZoneStore(std::make_unique<TfsZoneStore>());
    zMap.getOrCreateTile({2, 2, 7})->emplaceGround(101, nullptr);
    auto zoneSys = AppLogic::createDefaultZoneSystems();
    ZoneBrush zb;
    zb.setZoneToolRegistry(zoneSys.tools.get());
    zb.setZoneId(7, "Market");
    const auto zc = TileZoneStoreBase::colorForId(7);
    const uint32_t expectedZ = (0xFFu << 24) |
                               (static_cast<uint32_t>(zc.r) << 16) |
                               (static_cast<uint32_t>(zc.g) << 8) | zc.b;
    BucketRegionResult zRes;
    check(BucketRegionCollector::collect(
              {.map = &zMap,
               .registry = &reg,
               .brush_settings = &settings,
               .brush = &zb,
               .cursor_pos = {2, 2, 7},
               .viewport_bounds = {0, 0, 9, 9}},
              zRes) &&
              zRes.valid && !zRes.erase_mode &&
              zRes.badge_accent_argb == expectedZ,
          "ZoneBrush nonzero zoneId accent must match colorForId");
    const uint16_t zIds[1] = {7u};
    dynamic_cast<TfsZoneStore *>(zMap.getZoneStore())
        ->setZoneIds({2, 2, 7}, zIds);
    zb.setZoneId(0, "Clear");
    const Position zMask[1] = {{2, 2, 7}};
    check(BucketRegionCollector::collect(
              {.map = &zMap,
               .registry = &reg,
               .brush_settings = &settings,
               .brush = &zb,
               .cursor_pos = {2, 2, 7},
               .viewport_bounds = {0, 0, 9, 9},
               .selection_mask = zMask},
              zRes) &&
              zRes.valid && zRes.erase_mode &&
              zRes.visual_kind == BucketVisualKind::EraseFill &&
              zRes.badge_accent_argb == 0xFFFF6E6Eu &&
              zRes.badge_text.find("Clear Selection") != std::string::npos,
          "Selection-masked ZoneBrush zoneId==0 must set EraseFill and red accent");
  }

  HouseBrush house;
  house.setHouseId(1);
  ChunkedMap hEraseMap;
  hEraseMap.createNew(6, 6, 1098);
  auto *het = hEraseMap.getOrCreateTile({2, 2, 7});
  het->emplaceGround(101, nullptr);
  het->setHouseId(1);
  BucketRegionResult heRes;
  const auto hePlan = fillReg.plan(
      {.map = &hEraseMap,
       .registry = &reg,
       .brushSettings = &settings,
       .brush = &house,
       .eraseMode = true},
      {2, 2, 7});
  check(hePlan.valid && hePlan.eraseMode &&
            BucketRegionCollector::collect(
                {.map = &hEraseMap,
                 .registry = &reg,
                 .brush_settings = &settings,
                 .brush = &house,
                 .cursor_pos = {2, 2, 7},
                 .viewport_bounds = {0, 0, 5, 5},
                 .erase_mode = true},
                heRes) &&
            heRes.visual_kind == BucketVisualKind::EraseFill &&
            heRes.badge_accent_argb == 0xFFFF6E6Eu,
        "House erase fill must use EraseFill and coral red 0xFFFF6E6E");

  Outfit outfit;
  outfit.lookType = 101;
  CreatureBrush creature("bp_orc", outfit, false);
  HistoryManager hist;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ::TestHarness::setTestBrush(ctrl, &creature);
  check(!ctrl.canUseBucketForCurrentBrush(),
        "CreatureBrush must report unsupported for Bucket swatch gating");
}

void testPlanarBitsetInt32Extremes() {
  constexpr int32_t kMin = std::numeric_limits<int32_t>::min();
  constexpr int32_t kMax = std::numeric_limits<int32_t>::max();
  BucketPlanarBitset bitset;
  // Wide span triggers sparse mode; neighbor probing at extremes must not overflow.
  bitset.reset({kMin, kMin, kMax, kMax});
  check(bitset.insert(kMin, kMin), "Insert (INT32_MIN, INT32_MIN)");
  check(!bitset.hasNeighbor8(kMin, kMin),
        "Isolated INT32_MIN must not report neighbor via signed wraparound");
  check(bitset.insert(kMin + 1, kMin), "Insert neighbor next to INT32_MIN");
  check(bitset.hasNeighbor8(kMin, kMin),
        "Adjacent INT32_MIN+1 must be reported as neighbor");
  check(bitset.insert(kMax, kMax), "Insert (INT32_MAX, INT32_MAX)");
  check(!bitset.hasNeighbor8(kMax, kMax),
        "Isolated INT32_MAX must not report neighbor via signed wraparound");
  check(bitset.insert(kMax, kMax - 1), "Insert neighbor next to INT32_MAX");
  check(bitset.hasNeighbor8(kMax, kMax),
        "Adjacent INT32_MAX-1 must be reported as neighbor");
}

void testBorderOnlyReuseDiagonalCornersAndStartRadius() {
  BrushRegistry reg;
  ClientDataService cd;
  std::vector<ItemDefinition> defs;
  auto addDef = [&](uint16_t id, const char *name, ItemGroup grp,
                    bool isBorder = false) {
    ItemDefinition d;
    d.server_id = id;
    d.client_id = id;
    d.name = name;
    d.group = grp;
    if (isBorder) {
      d.flags = ItemFlag::AlwaysOnBottom;
      d.always_on_top_order = 1;
    }
    defs.push_back(std::move(d));
  };
  addDef(4526, "grass", ItemGroup::Ground);
  addDef(4542, "grass", ItemGroup::None, true);
  addDef(4543, "grass", ItemGroup::None, true);
  addDef(4608, "shallow water", ItemGroup::Ground);
  addDef(4650, "shallow water", ItemGroup::None, true);
  addDef(101, "earth", ItemGroup::Ground);
  addDef(231, "sand", ItemGroup::Ground);
  addDef(293, "pitfall", ItemGroup::Ground);
  addDef(670, "snow", ItemGroup::Ground);
  addDef(4737, "snow", ItemGroup::None, true);
  addDef(4738, "snow", ItemGroup::None, true);
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));

  BorderBlock gBlk;
  gBlk.addItem(EdgeType::N, 4542, 10);
  gBlk.addItem(EdgeType::E, 4543, 10);
  reg.registerBorderTemplate(2, gBlk);
  BorderBlock sBlk;
  sBlk.addItem(EdgeType::DSW, 4650, 10);
  reg.registerBorderTemplate(5, sBlk);
  BorderBlock snBlk;
  snBlk.addItem(EdgeType::N, 4737, 10);
  snBlk.addItem(EdgeType::E, 4738, 10);
  reg.registerBorderTemplate(6, snBlk);

  auto pitPtr = std::make_unique<GroundBrush>("grass pitfall", 293, reg);
  pitPtr->addGroundItem(293, 10);
  pitPtr->addBorderRule({.block = *reg.getBorderTemplate(2), .outer = true});
  reg.addBrush(std::move(pitPtr));

  auto grassPtr = std::make_unique<GroundBrush>("grass", 4526, reg);
  grassPtr->addGroundItem(4526, 10);
  grassPtr->addBorderRule({.block = *reg.getBorderTemplate(2), .outer = true});
  auto *grass = grassPtr.get();
  reg.addBrush(std::move(grassPtr));

  auto seaPtr = std::make_unique<GroundBrush>("sea", 4608, reg);
  seaPtr->addGroundItem(4608, 10);
  seaPtr->addBorderRule({.block = *reg.getBorderTemplate(5), .outer = true});
  reg.addBrush(std::move(seaPtr));

  auto snowPtr = std::make_unique<GroundBrush>("snow", 670, reg);
  snowPtr->addGroundItem(670, 10);
  snowPtr->addBorderRule({.block = *reg.getBorderTemplate(6), .outer = true});
  auto *snow = snowPtr.get();
  reg.addBrush(std::move(snowPtr));

  auto sandPtr = std::make_unique<GroundBrush>("sand", 231, reg);
  sandPtr->addGroundItem(231, 10);
  auto *sand = sandPtr.get();
  reg.addBrush(std::move(sandPtr));

  auto wallPtr = std::make_unique<WallBrush>("w4_wall", 1000, reg);
  registerBasicWall(*wallPtr);
  auto *wall = wallPtr.get();
  reg.addBrush(std::move(wallPtr));

  // Border-only reuse invalidation (Smart mode).
  {
    ChunkedMap map;
    map.createNew(12, 12, 1098);
    auto *tA = map.getOrCreateTile({2, 5, 7});
    tA->emplaceGround(670, nullptr);
    tA->addItemDirect(std::make_unique<Item>(4542));
    auto *tB = map.getOrCreateTile({3, 5, 7});
    tB->emplaceGround(4608, nullptr);
    tB->addItemDirect(std::make_unique<Item>(4542));
    auto *tC = map.getOrCreateTile({1, 5, 7});
    tC->emplaceGround(670, nullptr);
    tC->addItemDirect(std::make_unique<Item>(4542));
    tC->addItemDirect(std::make_unique<Item>(4650));

    BrushSettingsService settings;
    settings.setAutoBorder(false);
    AppLogic::BucketRegionPreviewCache bCache;
    AppLogic::BucketPreviewRequest bReq;
    bReq.map = &map;
    bReq.registry = &reg;
    bReq.brush_settings = &settings;
    bReq.client_data = &cd;
    bReq.brush = snow;
    bReq.viewport_bounds = {0, 0, 11, 11};
    bReq.cursor_pos = {2, 5, 7};
    AppLogic::BucketRegionPreview::update(bReq, bCache);
    check(bCache.preview.valid && bCache.region.border_only_swap &&
              bCache.region.total_matched_count == 3,
          "Tile A must produce borderOnlySwap preview across C, A, B");
    bReq.cursor_pos = {3, 5, 7};
    AppLogic::BucketRegionPreview::update(bReq, bCache);
    check(bCache.preview.valid && !bCache.region.border_only_swap,
          "Moving A -> B (sea+grass border) must replan and flood sea");
    bReq.cursor_pos = {2, 5, 7};
    AppLogic::BucketRegionPreview::update(bReq, bCache);
    check(bCache.region.border_only_swap, "Back on A is borderOnlySwap");
    bReq.cursor_pos = {1, 5, 7};
    AppLogic::BucketRegionPreview::update(bReq, bCache);
    check(bCache.preview.valid && bCache.region.border_only_swap &&
              bCache.region.total_matched_count == 1 &&
              bCache.region.tiles.front() == Position(1, 5, 7),
          "Moving A -> C (sea border on top) must replan for C only");
  }

  // Diagonal wall corners block both anchor search and border-only BFS.
  {
    ChunkedMap map;
    map.createNew(12, 12, 1098);
    auto *w1 = map.getOrCreateTile({5, 6, 7});
    w1->emplaceGround(101, nullptr);
    w1->addItemDirect(makeOwned(reg, *wall, 1000));
    auto *w2 = map.getOrCreateTile({6, 5, 7});
    w2->emplaceGround(101, nullptr);
    w2->addItemDirect(makeOwned(reg, *wall, 1000));
    auto *b1 = map.getOrCreateTile({5, 5, 7});
    b1->emplaceGround(101, nullptr);
    b1->addItemDirect(std::make_unique<Item>(4542));
    auto *g2 = map.getOrCreateTile({6, 6, 7});
    g2->emplaceGround(4526, nullptr);

    HistoryManager hist;
    BrushSettingsService settings;
    settings.setAutoBorder(false);
    Preview::PreviewService preview;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, &cd);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview);
    AppLogic::CanvasModeCoordinator mode(ctrl);
    ::TestHarness::setTestBrush(ctrl, snow);
    check(mode.toggleBucketMode() &&
              ctrl.confirmBucketAt({5, 5, 7}, 0, nullptr, {}, nullptr, 4542),
          "Border at (5,5) must run border-only swap without jumping to (6,6)");
    check(map.getTile({5, 5, 7})->getItem(0)->getServerId() == 4737 &&
              map.getTile({6, 6, 7})->getGround()->getServerId() == 4526,
          "Anchor search must NOT leak diagonally across wall corner");

    map.getOrCreateTile({5, 5, 7})->removeItem(0);
    map.getOrCreateTile({5, 5, 7})->addItemDirect(std::make_unique<Item>(4542));
    g2->emplaceGround(101, nullptr);
    g2->addItemDirect(std::make_unique<Item>(4542));
    check(ctrl.confirmBucketAt({5, 5, 7}, 0, nullptr, {}, nullptr, 4542) &&
              map.getTile({5, 5, 7})->getItem(0)->getServerId() == 4737 &&
              map.getTile({6, 6, 7})->getItem(0)->getServerId() == 4542,
          "Border-only BFS must NOT leak diagonally across wall corner");
  }

  // Shared-template border disambiguation.
  {
    ChunkedMap map;
    map.createNew(12, 12, 1098);
    auto *solo = map.getOrCreateTile({3, 3, 7});
    solo->emplaceGround(4526, nullptr);
    solo->addItemDirect(std::make_unique<Item>(4542));

    HistoryManager hist;
    BrushSettingsService settings;
    settings.setAutoBorder(false);
    Preview::PreviewService preview;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, &cd);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview);
    AppLogic::CanvasModeCoordinator mode(ctrl);
    ::TestHarness::setTestBrush(ctrl, grass);
    check(mode.toggleBucketMode(), "Enter grass Bucket");
    check(!ctrl.confirmBucketAt({3, 3, 7}, 0, nullptr, {}, nullptr, 4542) &&
              solo->getItem(0)->getServerId() == 4542,
          "Holding grass on its own shared-template border must be a no-op");

    auto *mid = map.getOrCreateTile({8, 8, 7});
    mid->emplaceGround(101, nullptr);
    mid->addItemDirect(std::make_unique<Item>(4542));
    map.getOrCreateTile({7, 7, 7})->emplaceGround(293, nullptr);
    map.getOrCreateTile({8, 7, 7})->emplaceGround(4526, nullptr);
    ::TestHarness::setTestBrush(ctrl, sand);
    check(ctrl.confirmBucketAt({8, 8, 7}, 0, nullptr, {}, nullptr, 4542) &&
              map.getTile({8, 7, 7})->getGround()->getServerId() == 231 &&
              map.getTile({7, 7, 7})->getGround()->getServerId() == 293,
          "Cardinal grass neighbor must beat diagonal grass pitfall neighbor");
  }

  // max_radius=2 relative to start_pos (2,2) jumping to anchor (3,2).
  {
    ChunkedMap map;
    map.createNew(12, 12, 1098);
    auto *start = map.getOrCreateTile({2, 2, 7});
    start->emplaceGround(101, nullptr);
    start->addItemDirect(std::make_unique<Item>(4542));
    for (int32_t x = 3; x <= 5; ++x) {
      map.getOrCreateTile({x, 2, 7})->emplaceGround(4526, nullptr);
    }
    Map::GroundFloodFillOptions opts;
    opts.max_radius = 2;
    opts.client_data = &cd;
    opts.hovered_item_id = 4542;
    bool capped = false;
    const auto pts = Map::collectGroundFloodFill(map, reg, {2, 2, 7}, *sand, 64,
                                                 &capped, &opts);
    check(capped && pts.size() == 2 &&
              std::find(pts.begin(), pts.end(), Position(3, 2, 7)) != pts.end() &&
              std::find(pts.begin(), pts.end(), Position(4, 2, 7)) != pts.end() &&
              std::find(pts.begin(), pts.end(), Position(5, 2, 7)) == pts.end(),
          "max_radius=2 from start_pos (2,2) must include only (3,2),(4,2)");
  }
}

} // namespace

int main() {
  try {
    testCollectorVisualKindsAccentsAndMasks();
    testPlanarBitsetInt32Extremes();
    testBorderOnlyReuseDiagonalCornersAndStartRadius();
    std::cout << "BucketRegionCollectorTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "BucketRegionCollectorTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
