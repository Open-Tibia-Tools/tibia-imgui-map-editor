#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Rendering/Selection/BucketRegionPreview.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Map/Fill/BucketRegionCollector.h"
#include "Services/Map/Fill/FillStrategyRegistry.h"
#include "Services/Map/GroundFloodFill.h"
#include "Services/Preview/PreviewService.h"
#include "Tests/BucketFillTestHelpers.h"
#include "Tests/BucketRegionRoomOverlayCases.h"
#include "Tests/TestBrushModeHelper.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <vector>

namespace {

using namespace BucketFillTestHelpers;
using namespace MapEditor;
using namespace MapEditor::Services;
using MapEditor::Services::Map::Fill::BucketPlanarBitset;
using MapEditor::Services::Map::Fill::BucketRegionCollector;
using MapEditor::Services::Map::Fill::BucketRegionResult;
using MapEditor::Services::Map::Fill::BucketVisualKind;

void testGroundAndBorderCollectorAccents() {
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

  ChunkedMap map;
  map.createNew(12, 12, 1098);
  for (int32_t y = 1; y <= 7; ++y) {
    for (int32_t x = 1; x <= 7; ++x) {
      map.getOrCreateTile({x, y, 7})->emplaceGround(101, nullptr);
    }
  }
  map.getTile({4, 4, 7})->emplaceGround(4526, nullptr);

  BrushSettingsService settings;
  settings.setAutoBorder(true);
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

  // Out-of-bounds BorderOnly seed clipping.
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
             .brush = green,
             .cursor_pos = {8, 8, 7},
             .viewport_bounds = {0, 0, 3, 3},
             .hovered_item_id = 5101},
            oobRes) &&
            oobRes.viewport_clipped && oobRes.tiles.empty() &&
            oobRes.target_entities.empty(),
        "Out-of-bounds BorderOnly seed must clip cleanly");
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

struct GroundBorderFixture {
  BrushRegistry reg;
  ClientDataService cd;
  GroundBrush *grass = nullptr;
  GroundBrush *snow = nullptr;
  GroundBrush *sand = nullptr;
  WallBrush *wall = nullptr;

  GroundBorderFixture() {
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
    grass = grassPtr.get();
    reg.addBrush(std::move(grassPtr));

    auto seaPtr = std::make_unique<GroundBrush>("sea", 4608, reg);
    seaPtr->addGroundItem(4608, 10);
    seaPtr->addBorderRule({.block = *reg.getBorderTemplate(5), .outer = true});
    reg.addBrush(std::move(seaPtr));

    auto snowPtr = std::make_unique<GroundBrush>("snow", 670, reg);
    snowPtr->addGroundItem(670, 10);
    snowPtr->addBorderRule({.block = *reg.getBorderTemplate(6), .outer = true});
    snow = snowPtr.get();
    reg.addBrush(std::move(snowPtr));

    auto sandPtr = std::make_unique<GroundBrush>("sand", 231, reg);
    sandPtr->addGroundItem(231, 10);
    sand = sandPtr.get();
    reg.addBrush(std::move(sandPtr));

    auto wallPtr = std::make_unique<WallBrush>("w4_wall", 1000, reg);
    registerBasicWall(*wallPtr);
    wall = wallPtr.get();
    reg.addBrush(std::move(wallPtr));
  }
};

void testBorderOnlyReuseAndDiagonalCorners() {
  GroundBorderFixture fx;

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
    Rendering::BucketRegionPreviewCache bCache;
    Rendering::BucketPreviewRequest bReq;
    bReq.map = &map;
    bReq.registry = &fx.reg;
    bReq.brush_settings = &settings;
    bReq.client_data = &fx.cd;
    bReq.brush = fx.snow;
    bReq.viewport_bounds = {0, 0, 11, 11};
    bReq.cursor_pos = {2, 5, 7};
    Rendering::BucketRegionPreview::update(bReq, bCache);
    check(bCache.preview.valid && bCache.region.border_only_swap &&
              bCache.region.total_matched_count == 3,
          "Tile A must produce borderOnlySwap preview across C, A, B");
    bReq.cursor_pos = {3, 5, 7};
    Rendering::BucketRegionPreview::update(bReq, bCache);
    check(bCache.preview.valid && !bCache.region.border_only_swap,
          "Moving A -> B (sea+grass border) must replan and flood sea");
    bReq.cursor_pos = {2, 5, 7};
    Rendering::BucketRegionPreview::update(bReq, bCache);
    check(bCache.region.border_only_swap, "Back on A is borderOnlySwap");
    bReq.cursor_pos = {1, 5, 7};
    Rendering::BucketRegionPreview::update(bReq, bCache);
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
    w1->addItemDirect(makeOwned(fx.reg, *fx.wall, 1000));
    auto *w2 = map.getOrCreateTile({6, 5, 7});
    w2->emplaceGround(101, nullptr);
    w2->addItemDirect(makeOwned(fx.reg, *fx.wall, 1000));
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
    ctrl.initialize(&map, &hist, &fx.cd);
    ctrl.setBrushRegistry(&fx.reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview);
    AppLogic::CanvasModeCoordinator mode(ctrl);
    ::TestHarness::setTestBrush(ctrl, fx.snow);
    check(mode.toggleBucketMode() &&
              ctrl.confirmBucketAt({5, 5, 7}, 0, {}, 4542),
          "Border at (5,5) must run border-only swap without jumping to (6,6)");
    check(map.getTile({5, 5, 7})->getItem(0)->getServerId() == 4737 &&
              map.getTile({6, 6, 7})->getGround()->getServerId() == 4526,
          "Anchor search must NOT leak diagonally across wall corner");

    map.getOrCreateTile({5, 5, 7})->removeItem(0);
    map.getOrCreateTile({5, 5, 7})->addItemDirect(std::make_unique<Item>(4542));
    g2->emplaceGround(101, nullptr);
    g2->addItemDirect(std::make_unique<Item>(4542));
    check(ctrl.confirmBucketAt({5, 5, 7}, 0, {}, 4542) &&
              map.getTile({5, 5, 7})->getItem(0)->getServerId() == 4737 &&
              map.getTile({6, 6, 7})->getItem(0)->getServerId() == 4542,
          "Border-only BFS must NOT leak diagonally across wall corner");
  }
}

void testSharedTemplateDisambiguationAndStartRadius() {
  GroundBorderFixture fx;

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
    ctrl.initialize(&map, &hist, &fx.cd);
    ctrl.setBrushRegistry(&fx.reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview);
    AppLogic::CanvasModeCoordinator mode(ctrl);
    ::TestHarness::setTestBrush(ctrl, fx.grass);
    check(mode.toggleBucketMode(), "Enter grass Bucket");
    check(!ctrl.confirmBucketAt({3, 3, 7}, 0, {}, 4542) &&
              solo->getItem(0)->getServerId() == 4542,
          "Holding grass on its own shared-template border must be a no-op");

    auto *mid = map.getOrCreateTile({8, 8, 7});
    mid->emplaceGround(101, nullptr);
    mid->addItemDirect(std::make_unique<Item>(4542));
    map.getOrCreateTile({7, 7, 7})->emplaceGround(293, nullptr);
    map.getOrCreateTile({8, 7, 7})->emplaceGround(4526, nullptr);
    ::TestHarness::setTestBrush(ctrl, fx.sand);
    check(ctrl.confirmBucketAt({8, 8, 7}, 0, {}, 4542) &&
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
    Autoborder::AutoborderEngine engine;
    DrawContext ctx{.clientData = &fx.cd,
                    .brushRegistry = &fx.reg,
                    .ownerBrushId = fx.reg.getBrushId(fx.sand)};
    Map::GroundFloodFillOptions opts;
    opts.max_radius = 2;
    opts.client_data = &fx.cd;
    opts.hovered_item_id = 4542;
    const auto plan = Map::planGroundFloodFill(
        map, engine, *fx.sand, {2, 2, 7}, ctx, 64, nullptr, false, &opts);
    const auto &pts = plan.affected_positions;
    check(plan.capped && pts.size() == 2 &&
              std::find(pts.begin(), pts.end(), Position(3, 2, 7)) != pts.end() &&
              std::find(pts.begin(), pts.end(), Position(4, 2, 7)) != pts.end() &&
              std::find(pts.begin(), pts.end(), Position(5, 2, 7)) == pts.end(),
          "max_radius=2 from start_pos (2,2) must include only (3,2),(4,2)");
  }
}

} // namespace

TME_TEST_MAIN(BucketRegionCollectorTests) {
  try {
    testGroundAndBorderCollectorAccents();
    BucketRegionRoomOverlayCases::runAll();
    testPlanarBitsetInt32Extremes();
    testBorderOnlyReuseAndDiagonalCorners();
    testSharedTemplateDisambiguationAndStartRadius();
    std::cout << "BucketRegionCollectorTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "BucketRegionCollectorTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
