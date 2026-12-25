#pragma once

#include "Application/ZoneSystemSetup.h"
#include "Brushes/BrushController.h"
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
#include "Services/Map/Fill/BucketRegionCollector.h"
#include "Services/Map/Fill/FillStrategyRegistry.h"
#include "Tests/BucketFillTestHelpers.h"
#include "Tests/TestBrushModeHelper.h"
#include <array>
#include <cstdint>
#include <memory>
#include <string>

namespace BucketRegionRoomOverlayCases {

inline void testCarpetDoodadAndWallCollectors() {
  using namespace BucketFillTestHelpers;
  using namespace MapEditor;
  using namespace MapEditor::Services;
  using MapEditor::Services::Map::Fill::BucketRegionCollector;
  using MapEditor::Services::Map::Fill::BucketRegionResult;
  using MapEditor::Services::Map::Fill::BucketVisualKind;

  BrushRegistry reg;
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

  BrushSettingsService settings;
  check(settings.getCarpetStackMode(),
        "BrushSettingsService must default carpetStackMode to true");
  settings.setAutoBorder(true);
  {
    const std::array<Position, 1> defaultStackMask{{{2, 2, 7}}};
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
  const std::array<Position, 1> singleCarpetMask{{{2, 2, 7}}};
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

  Map::Fill::FillStrategyRegistry fillReg;
  fillReg.registerDefaultStrategies();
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
}

inline void testFlagEraserAndOutOfBoundsCollectors() {
  using namespace BucketFillTestHelpers;
  using namespace MapEditor;
  using namespace MapEditor::Services;
  using MapEditor::Services::Map::Fill::BucketRegionCollector;
  using MapEditor::Services::Map::Fill::BucketRegionResult;

  BrushRegistry reg;
  auto carpetPtr = std::make_unique<CarpetBrush>("bp_carpet_m", 3300, reg);
  carpetPtr->addAlignedItem(EdgeType::Center, 3300, 10);
  auto *carpet = carpetPtr.get();
  reg.addBrush(std::move(carpetPtr));

  // Register border item 5101 so Eraser leaveUnique skips it as a border item.
  auto srcBorderBrush = std::make_unique<GroundBrush>("bp_srcb_er", 250, reg);
  srcBorderBrush->addGroundItem(250, 10);
  BorderBlock srcBlk;
  srcBlk.addItem(EdgeType::N, 5101, 10);
  srcBorderBrush->addBorderRule({.block = srcBlk, .outer = true});
  reg.addBrush(std::move(srcBorderBrush));

  ChunkedMap map;
  map.createNew(12, 12, 1098);
  for (int32_t y = 1; y <= 7; ++y) {
    for (int32_t x = 1; x <= 7; ++x) {
      map.getOrCreateTile({x, y, 7})->emplaceGround(101, nullptr);
    }
  }

  BrushSettingsService settings;
  settings.setCarpetStackMode(false);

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
  const std::array<Position, 1> maskTile{{{2, 2, 7}}};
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
  ChunkedMap mMap;
  mMap.createNew(6, 6, 1098);
  auto *mt = mMap.getOrCreateTile({2, 2, 7});
  mt->emplaceGround(101, nullptr);
  mt->addItemDirect(makeOwned(reg, *carpet, 3300));
  auto uniq = std::make_unique<Item>(7777);
  uniq->setActionId(123);
  mt->addItemDirect(std::move(uniq));
  mt->addItemDirect(std::make_unique<Item>(5101));
  const std::array<Position, 1> mPos{{{2, 2, 7}}};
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

  // Out-of-bounds non-Ground seed clipping.
  ChunkedMap oobMap;
  oobMap.createNew(10, 10, 1098);
  oobMap.getOrCreateTile({8, 8, 7})->emplaceGround(101, nullptr);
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
}

inline void testZoneHouseAndCreatureCollectors() {
  using namespace BucketFillTestHelpers;
  using namespace MapEditor;
  using namespace MapEditor::Services;
  using MapEditor::Services::Map::Fill::BucketRegionCollector;
  using MapEditor::Services::Map::Fill::BucketRegionResult;
  using MapEditor::Services::Map::Fill::BucketVisualKind;

  BrushRegistry reg;
  BrushSettingsService settings;
  Map::Fill::FillStrategyRegistry fillReg;
  fillReg.registerDefaultStrategies();

  // ZoneBrush accents & Clear Selection erase accent.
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
    const std::array<uint16_t, 1> zIds{7u};
    dynamic_cast<TfsZoneStore *>(zMap.getZoneStore())
        ->setZoneIds({2, 2, 7}, zIds);
    zb.setZoneId(0, "Clear");
    const std::array<Position, 1> zMask{{{2, 2, 7}}};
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

  // HouseBrush erase accent.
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

  // CreatureBrush unsupported swatch gating.
  ChunkedMap cMap;
  cMap.createNew(8, 8, 1098);
  Outfit outfit;
  outfit.lookType = 101;
  CreatureBrush creature("bp_orc", outfit, false);
  HistoryManager hist;
  BrushController ctrl;
  ctrl.initialize(&cMap, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ::TestHarness::setTestBrush(ctrl, &creature);
  check(!ctrl.canUseBucketForCurrentBrush(),
        "CreatureBrush must report unsupported for Bucket swatch gating");
}

inline void runAll() {
  testCarpetDoodadAndWallCollectors();
  testFlagEraserAndOutOfBoundsCollectors();
  testZoneHouseAndCreatureCollectors();
}

} // namespace BucketRegionRoomOverlayCases
