#include "Application/Coordination/CanvasModeCoordinator.h"
#include "BucketFillTestHelpers.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Map/Fill/BucketRegionCollector.h"
#include "Services/Map/Fill/FillStrategyRegistry.h"
#include "Services/Map/GroundFloodFill.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionService.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <iostream>
#include <memory>
#include <vector>

namespace {

using namespace BucketFillTestHelpers;
using namespace MapEditor;
using namespace MapEditor::Services;

void testGroundFloodFillParityRadiusAndExplicitMask() {
  // Fast interior+perimeter GroundFloodFill parity vs AutoborderEngine.
  {
    BrushRegistry reg;
    BorderBlock blk;
    for (int e = 1; e <= 12; ++e) {
      blk.addItem(static_cast<EdgeType>(e), static_cast<uint32_t>(5000 + e), 10);
    }
    reg.registerBorderTemplate(90, blk);
    auto g1 = std::make_unique<GroundBrush>("g1", 100, reg);
    g1->addGroundItem(100, 10);
    g1->setZOrder(10);
    auto g2 = std::make_unique<GroundBrush>("g2", 200, reg);
    g2->addGroundItem(200, 10);
    g2->setZOrder(20);
    g2->addBorderRule({.block = *reg.getBorderTemplate(90),
                       .outer = true,
                       .targetName = "all"});
    auto *g2p = g2.get();
    reg.addBrush(std::move(g1));
    reg.addBrush(std::move(g2));

    ChunkedMap map;
    map.createNew(24, 24, 1098);
    std::vector<Position> region;
    for (int32_t y = 0; y < 24; ++y) {
      for (int32_t x = 0; x < 24; ++x) {
        map.getOrCreateTile({x, y, 7})->emplaceGround(100, nullptr);
      }
    }
    for (int32_t y = 4; y < 20; ++y) {
      for (int32_t x = 4; x < 20; ++x) {
        region.push_back({x, y, 7});
      }
    }
    Autoborder::AutoborderEngine engine;
    BrushSettingsService settings;
    settings.setAutoBorder(true);
    DrawContext ctx{.brushSettings = &settings,
                    .brushRegistry = &reg,
                    .ownerBrushId = reg.getBrushId(g2p)};
    auto fastPlan = Map::planGroundFillForPositions(
        map, engine, *g2p, region, ctx, nullptr, false, true);
    Autoborder::PlacementIntent intent;
    intent.brush = g2p;
    intent.mode = Autoborder::PlacementMode::Draw;
    intent.context = ctx;
    intent.context.activeStrokeBrush = g2p;
    intent.skipFeathering = true;
    intent.positions = region;
    Autoborder::AutoborderScratch scratch;
    Autoborder::TileDiffList refDiffs;
    engine.planInto(map, intent, scratch, refDiffs, false);
    auto &fastDiffs = fastPlan.diffs;
    auto byPos = [](const auto &a, const auto &b) {
      return a.position < b.position;
    };
    std::sort(refDiffs.begin(), refDiffs.end(), byPos);
    std::sort(fastDiffs.begin(), fastDiffs.end(), byPos);
    check(fastPlan.valid && fastDiffs.size() == refDiffs.size(),
          "Fast ground fill diff count must match AutoborderEngine");
    for (size_t i = 0; i < refDiffs.size(); ++i) {
      check(fastDiffs[i].position == refDiffs[i].position &&
                fastDiffs[i].after && refDiffs[i].after &&
                fastDiffs[i].after->hasSameState(refDiffs[i].after.get()),
            "Fast ground fill tile diff must match AutoborderEngine::plan");
    }

    ChunkedMap big;
    big.createNew(64, 64, 1098);
    for (int32_t y = 0; y < 64; ++y) {
      for (int32_t x = 0; x < 64; ++x) {
        big.getOrCreateTile({x, y, 7})->emplaceGround(100, nullptr);
      }
    }
    const auto bigPlan = Map::planGroundFloodFill(
        big, engine, *g2p, {32, 32, 7}, ctx, 4096, nullptr, true);
    check(bigPlan.valid && bigPlan.diffs.size() == 4096,
          "64x64 GroundFloodFill plan must cover all 4096 tiles");
  }

  // Exact radius-256 non-matching neighbor does not set capped.
  {
    BrushRegistry reg;
    auto g1 = std::make_unique<GroundBrush>("g1", 100, reg);
    g1->addGroundItem(100, 10);
    auto g2 = std::make_unique<GroundBrush>("g2", 101, reg);
    g2->addGroundItem(101, 10);
    auto *g2p = g2.get();
    reg.addBrush(std::move(g1));
    reg.addBrush(std::move(g2));
    ChunkedMap map;
    map.createNew(300, 10, 1098);
    for (int32_t x = 10; x <= 266; ++x) {
      map.getOrCreateTile({x, 5, 7})->emplaceGround(100, nullptr);
    }
    map.getOrCreateTile({267, 5, 7})->emplaceGround(101, nullptr);
    Autoborder::AutoborderEngine engine;
    DrawContext ctx{.brushRegistry = &reg,
                    .ownerBrushId = reg.getBrushId(g2p)};
    const Map::GroundFloodFillOptions rOpts{.max_radius = 256};
    const auto plan1 = Map::planGroundFloodFill(
        map, engine, *g2p, {10, 5, 7}, ctx, 4096, nullptr, false, &rOpts);
    check(plan1.affected_positions.size() == 257 && !plan1.capped,
          "Non-matching neighbor beyond radius 256 must not set capped");
    map.getOrCreateTile({267, 5, 7})->emplaceGround(100, nullptr);
    const auto plan2 = Map::planGroundFloodFill(
        map, engine, *g2p, {10, 5, 7}, ctx, 4096, nullptr, false, &rOpts);
    check(plan2.capped, "Matching neighbor beyond radius 256 must set capped");
  }

  // Explicit mask outside-click clears explicit override cleanly.
  {
    BrushRegistry reg;
    auto g1 = std::make_unique<GroundBrush>("g1", 100, reg);
    g1->addGroundItem(100, 10);
    auto g2 = std::make_unique<GroundBrush>("g2", 101, reg);
    g2->addGroundItem(101, 10);
    auto *g2p = g2.get();
    reg.addBrush(std::move(g1));
    reg.addBrush(std::move(g2));
    ChunkedMap map;
    map.createNew(10, 10, 1098);
    map.getOrCreateTile({2, 2, 7})->emplaceGround(100, nullptr);
    map.getOrCreateTile({5, 5, 7})->emplaceGround(100, nullptr);
    HistoryManager hist;
    BrushSettingsService settings;
    settings.setAutoBorder(false);
    Preview::PreviewService preview;
    Services::Selection::SelectionService sel;
    sel.addEntity(Domain::Selection::SelectionEntry::forGround({5, 5, 7}, 100u));
    BrushController ctrl;
    ctrl.initialize(&map, &hist, nullptr);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview);
    ctrl.setSelectionService(&sel);
    AppLogic::CanvasModeCoordinator mode(ctrl);
    ::TestHarness::setTestBrush(ctrl, g2p);
    check(mode.toggleBucketMode(), "Enter Ground Bucket");
    const Position mask[1] = {{2, 2, 7}};
    check(!ctrl.confirmBucketAt({8, 8, 7}, 0, mask),
          "Outside explicit mask click must return false");
    const auto liveSel = sel.getPositions();
    Map::Fill::BucketRegionResult liveRes;
    check(Map::Fill::BucketRegionCollector::collect(
              {.map = &map,
               .registry = &reg,
               .brush_settings = &settings,
               .brush = g2p,
               .cursor_pos = {5, 5, 7},
               .viewport_bounds = {0, 0, 9, 9},
               .selection_mask = liveSel},
              liveRes) &&
              liveRes.selection_masked && liveRes.tiles.size() == 1 &&
              liveRes.tiles.front() == Position(5, 5, 7),
          "Failed explicit-mask confirm must leave live SelectionService intact");
    check(ctrl.confirmBucketAt({5, 5, 7}, Modifiers::Ctrl) &&
              map.getTile({5, 5, 7})->getGround()->getServerId() == 101,
          "Ground Ctrl-Bucket must still fill normally with eraseMode=false");
  }
}

void testCustomFillStrategyMoveAndCopyParity() {
  struct CustomRawFill final : Map::Fill::IFillStrategy {
    mutable int copy_calls = 0;
    mutable int move_calls = 0;
    bool supports(const IBrush &b) const noexcept override {
      return b.getType() == BrushType::Raw;
    }
    Map::Fill::FillPlan plan(const Map::Fill::FillContext &, const Position &p,
                             std::span<const Position>) const override {
      Map::Fill::FillPlan out;
      out.valid = true;
      out.targetBrushName = "CustomRaw";
      out.affectedPositions.push_back(p);
      return out;
    }
    Map::Fill::FillApplyResult apply(ChunkedMap &, HistoryManager &,
                                     const Map::Fill::FillContext &,
                                     const Map::Fill::FillPlan &p) const override {
      ++copy_calls;
      return {.applied = true, .affectedTiles = p.affectedPositions.size()};
    }
    Map::Fill::FillApplyResult apply(ChunkedMap &, HistoryManager &,
                                     const Map::Fill::FillContext &,
                                     Map::Fill::FillPlan &&p) const override {
      ++move_calls;
      return {.applied = true, .affectedTiles = p.affectedPositions.size()};
    }
  };
  Map::Fill::FillStrategyRegistry fillReg;
  auto custom = std::make_unique<CustomRawFill>();
  auto *customPtr = custom.get();
  fillReg.registerStrategy(std::move(custom));
  RawBrush raw(999);
  ChunkedMap map;
  map.createNew(4, 4, 1098);
  HistoryManager hist;
  Map::Fill::FillContext ctx{.map = &map, .brush = &raw};
  auto copyPlan = fillReg.plan(ctx, {1, 1, 7});
  check(fillReg.supportsBrush(raw) && copyPlan.valid &&
            copyPlan.targetBrushName == "CustomRaw" &&
            fillReg.apply(map, hist, ctx, copyPlan).applied &&
            customPtr->copy_calls == 1 && customPtr->move_calls == 0,
        "Lvalue FillStrategyRegistry::apply must invoke const-ref overload");
  auto movePlan = fillReg.plan(ctx, {1, 1, 7});
  check(fillReg.apply(map, hist, ctx, std::move(movePlan)).applied &&
            customPtr->copy_calls == 1 && customPtr->move_calls == 1,
        "Rvalue FillStrategyRegistry::apply must invoke move overload");
}

void testGroundBucketBorderChainingAndShoreline() {
  BrushRegistry reg;
  ClientDataService clientData;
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
  addDef(470, "grass", ItemGroup::Ground);
  addDef(4542, "grass", ItemGroup::None, true);
  addDef(4543, "grass", ItemGroup::None, true);
  addDef(4544, "grass", ItemGroup::None, true);
  addDef(4608, "shallow water", ItemGroup::Ground);
  addDef(4650, "shallow water", ItemGroup::None, true);
  addDef(101, "earth", ItemGroup::Ground);
  addDef(231, "sand", ItemGroup::Ground);
  addDef(293, "pitfall", ItemGroup::Ground);
  addDef(4737, "snow", ItemGroup::None, true);
  addDef(4738, "snow", ItemGroup::None, true);
  addDef(4739, "snow", ItemGroup::None, true);
  addDef(670, "snow", ItemGroup::Ground);
  clientData.getMutableItemDefinitionStore().setItems(std::move(defs));

  BorderBlock grassOuter;
  grassOuter.addItem(EdgeType::N, 4542, 10);
  grassOuter.addItem(EdgeType::E, 4543, 10);
  grassOuter.addItem(EdgeType::S, 4544, 10);
  reg.registerBorderTemplate(2, grassOuter);

  BorderBlock seaOuter;
  seaOuter.addItem(EdgeType::DSW, 4650, 10);
  reg.registerBorderTemplate(5, seaOuter);

  BorderBlock snowOuter;
  snowOuter.addItem(EdgeType::N, 4737, 10);
  snowOuter.addItem(EdgeType::E, 4738, 10);
  snowOuter.addItem(EdgeType::S, 4739, 10);
  reg.registerBorderTemplate(6, snowOuter);

  auto pitfallPtr = std::make_unique<GroundBrush>("grass pitfall", 293, reg);
  pitfallPtr->addGroundItem(293, 10);
  pitfallPtr->addBorderRule({.block = *reg.getBorderTemplate(2), .outer = true});
  reg.addBrush(std::move(pitfallPtr));

  auto grassPtr = std::make_unique<GroundBrush>("grass", 4526, reg);
  grassPtr->addGroundItem(4526, 2500);
  grassPtr->addGroundItem(470, 0);
  grassPtr->addBorderRule({.block = *reg.getBorderTemplate(2), .outer = true});
  auto *grass = grassPtr.get();
  reg.addBrush(std::move(grassPtr));

  auto seaPtr = std::make_unique<GroundBrush>("sea", 4608, reg);
  seaPtr->addGroundItem(4608, 10);
  seaPtr->addBorderRule({.block = *reg.getBorderTemplate(5), .outer = true});
  auto *sea = seaPtr.get();
  reg.addBrush(std::move(seaPtr));

  auto earthPtr = std::make_unique<GroundBrush>("earth", 101, reg);
  earthPtr->addGroundItem(101, 10);
  auto *earth = earthPtr.get();
  reg.addBrush(std::move(earthPtr));

  auto sandPtr = std::make_unique<GroundBrush>("sand", 231, reg);
  sandPtr->addGroundItem(231, 10);
  auto *sand = sandPtr.get();
  reg.addBrush(std::move(sandPtr));

  auto snowPtr = std::make_unique<GroundBrush>("snow", 670, reg);
  snowPtr->addGroundItem(670, 10);
  snowPtr->addBorderRule({.block = *reg.getBorderTemplate(6), .outer = true});
  auto *snow = snowPtr.get();
  reg.addBrush(std::move(snowPtr));

  auto wallPtr = std::make_unique<WallBrush>("corner_wall", 1000, reg);
  registerBasicWall(*wallPtr);
  auto *wall = wallPtr.get();
  reg.addBrush(std::move(wallPtr));

  // A. chance="0" ground item (470) & border-as-ground (4542) chain to grass.
  {
    ChunkedMap map;
    map.createNew(12, 12, 1098);
    map.getOrCreateTile({2, 2, 7})->emplaceGround(4526, nullptr);
    map.getOrCreateTile({3, 2, 7})->emplaceGround(470, nullptr);
    map.getOrCreateTile({4, 2, 7})->emplaceGround(4542, nullptr);
    HistoryManager hist;
    BrushSettingsService settings;
    settings.setAutoBorder(false);
    Preview::PreviewService preview;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, &clientData);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview);
    AppLogic::CanvasModeCoordinator mode(ctrl);
    ::TestHarness::setTestBrush(ctrl, sand);
    check(mode.toggleBucketMode() && ctrl.confirmBucketAt({3, 2, 7}),
          "Bucket on chance=0 grass tile 470 must flood grass patch");
    check(map.getTile({2, 2, 7})->getGround()->getServerId() == 231 &&
              map.getTile({3, 2, 7})->getGround()->getServerId() == 231 &&
              map.getTile({4, 2, 7})->getGround()->getServerId() == 231,
          "4526, chance=0 470, and border-as-ground 4542 must convert to sand");
  }

  // B. Hovering stacked sea border (4650) on grass.
  {
    ChunkedMap map;
    map.createNew(12, 12, 1098);
    auto *shore = map.getOrCreateTile({4, 4, 7});
    shore->emplaceGround(4526, nullptr);
    shore->addItemDirect(makeOwned(reg, *sea, 4650));
    map.getOrCreateTile({4, 3, 7})->emplaceGround(4608, nullptr);
    map.getOrCreateTile({5, 4, 7})->emplaceGround(4526, nullptr);

    HistoryManager hist;
    BrushSettingsService settings;
    settings.setAutoBorder(false);
    Preview::PreviewService preview;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, &clientData);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview);
    AppLogic::CanvasModeCoordinator mode(ctrl);

    ::TestHarness::setTestBrush(ctrl, grass);
    check(mode.toggleBucketMode() && ctrl.confirmBucketAt({4, 4, 7}),
          "Holding grass on grass tile with sea border must chain to sea");
    check(map.getTile({4, 3, 7})->getGround()->getServerId() == 4526,
          "Sea tile adjacent to hovered sea border must become grass");
    check(!hist.undo(&map).empty() &&
              map.getTile({4, 3, 7})->getGround()->getServerId() == 4608,
          "Undo must restore sea tile");

    ::TestHarness::setTestBrush(ctrl, sand);
    check(ctrl.confirmBucketAt({4, 4, 7}, 0, {}, 4650) &&
              map.getTile({4, 3, 7})->getGround()->getServerId() == 231 &&
              map.getTile({4, 4, 7})->getGround()->getServerId() == 4526,
          "Pixel-Perfect hoveredItemId=4650 with sand must replace sea only");
    check(!hist.undo(&map).empty(), "Undo sand-on-sea");
    check(ctrl.confirmBucketAt({4, 4, 7}, 0, {}, 0) &&
              map.getTile({4, 4, 7})->getGround()->getServerId() == 231 &&
              map.getTile({5, 4, 7})->getGround()->getServerId() == 231 &&
              map.getTile({4, 3, 7})->getGround()->getServerId() == 4608,
          "hoveredItemId=0 with sand must replace grass ground only");
  }

  // C. Diagonal 1-tile shoreline bridges; diagonal walls do NOT leak.
  {
    ChunkedMap map;
    map.createNew(12, 12, 1098);
    map.getOrCreateTile({0, 1, 7})->emplaceGround(4526, nullptr);
    map.getOrCreateTile({1, 2, 7})->emplaceGround(4526, nullptr);
    auto *corner = map.getOrCreateTile({0, 2, 7});
    corner->emplaceGround(101, nullptr);
    corner->addItemDirect(makeOwned(reg, *grass, 4543));
    map.getOrCreateTile({1, 1, 7})->emplaceGround(4608, nullptr);

    Autoborder::AutoborderEngine engine;
    DrawContext ctx{.clientData = &clientData,
                    .brushRegistry = &reg,
                    .ownerBrushId = reg.getBrushId(sand)};
    Map::GroundFloodFillOptions opts;
    opts.constrain_to_room = true;
    opts.client_data = &clientData;
    const auto plan = Map::planGroundFloodFill(
        map, engine, *sand, {0, 1, 7}, ctx, 64, nullptr, false, &opts);
    check(plan.affected_positions.size() == 2,
          "Diagonal 1-tile shoreline bridged by grass border must collect both tiles");

    map.getOrCreateTile({5, 5, 7})->emplaceGround(4526, nullptr);
    map.getOrCreateTile({6, 6, 7})->emplaceGround(4526, nullptr);
    auto *w1 = map.getOrCreateTile({5, 6, 7});
    w1->emplaceGround(101, nullptr);
    w1->addItemDirect(makeOwned(reg, *wall, 1000));
    w1->addItemDirect(makeOwned(reg, *grass, 4543));
    auto *w2 = map.getOrCreateTile({6, 5, 7});
    w2->emplaceGround(101, nullptr);
    w2->addItemDirect(makeOwned(reg, *wall, 1000));
    const auto roomPlan = Map::planGroundFloodFill(
        map, engine, *sand, {5, 5, 7}, ctx, 64, nullptr, false, &opts);
    check(roomPlan.affected_positions.size() == 1 &&
              roomPlan.affected_positions.front() == Position(5, 5, 7),
          "Constrained fill must never bridge diagonally across room wall corners");
  }

  // D. Pure border-only strip swap & clear.
  {
    ChunkedMap map;
    map.createNew(12, 12, 1098);
    auto putBorder = [&](int32_t x, uint16_t bid) {
      auto *t = map.getOrCreateTile({x, 5, 7});
      t->emplaceGround(101, nullptr);
      t->addItemDirect(std::make_unique<Item>(bid));
    };
    putBorder(2, 4542);
    putBorder(3, 4543);
    putBorder(4, 4544);

    HistoryManager hist;
    BrushSettingsService settings;
    settings.setAutoBorder(false);
    Preview::PreviewService preview;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, &clientData);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview);
    AppLogic::CanvasModeCoordinator mode(ctrl);

    ::TestHarness::setTestBrush(ctrl, snow);
    check(mode.toggleBucketMode(), "Enter Bucket for border-only swap");
    Map::Fill::BucketRegionResult swapRes;
    check(Map::Fill::BucketRegionCollector::collect(
              {.map = &map,
               .registry = &reg,
               .brush_settings = &settings,
               .client_data = &clientData,
               .brush = snow,
               .cursor_pos = {4, 5, 7},
               .viewport_bounds = {0, 0, 11, 11},
               .hovered_item_id = 4544},
              swapRes) &&
              swapRes.border_only_swap &&
              swapRes.visual_kind == Map::Fill::BucketVisualKind::BorderSwap &&
              swapRes.badge_accent_argb == 0xFFFFC857u &&
              swapRes.badge_text.find("Border Swap") != std::string::npos,
          "Pure border strip with snow brush must show Border Swap badge");
    check(ctrl.confirmBucketAt({4, 5, 7}, 0, {}, 4544).applied,
          "Border-only swap must apply");
    check(map.getTile({2, 5, 7})->getGround()->getServerId() == 101 &&
              map.getTile({2, 5, 7})->getItem(0)->getServerId() == 4737 &&
              map.getTile({3, 5, 7})->getItem(0)->getServerId() == 4738 &&
              map.getTile({4, 5, 7})->getItem(0)->getServerId() == 4739,
          "Border-only swap must map N/E/S borders while keeping earth ground");
    check(!hist.undo(&map).empty() &&
              map.getTile({2, 5, 7})->getItem(0)->getServerId() == 4542 &&
              map.getTile({4, 5, 7})->getItem(0)->getServerId() == 4544,
          "Border-only swap undo must restore grass borders");
    check(!hist.redo(&map).empty() &&
              map.getTile({3, 5, 7})->getItem(0)->getServerId() == 4738,
          "Border-only swap redo must reapply snow borders");
    check(!hist.undo(&map).empty(), "Undo back to grass borders");

    ::TestHarness::setTestBrush(ctrl, earth);
    Map::Fill::BucketRegionResult clearRes;
    check(Map::Fill::BucketRegionCollector::collect(
              {.map = &map,
               .registry = &reg,
               .brush_settings = &settings,
               .client_data = &clientData,
               .brush = earth,
               .cursor_pos = {4, 5, 7},
               .viewport_bounds = {0, 0, 11, 11}},
              clearRes) &&
              clearRes.border_only_swap &&
              clearRes.visual_kind == Map::Fill::BucketVisualKind::EraseFill &&
              clearRes.badge_accent_argb == 0xFFFF6E6Eu &&
              clearRes.badge_text.find("Clear Borders") != std::string::npos,
          "Pure border strip on matching earth ground must show Clear Borders");
    check(ctrl.confirmBucketAt({4, 5, 7}, 0, {}, 4544) &&
              map.getTile({2, 5, 7})->getItemCount() == 0 &&
              map.getTile({3, 5, 7})->getItemCount() == 0 &&
              map.getTile({4, 5, 7})->getItemCount() == 0 &&
              map.getTile({2, 5, 7})->getGround()->getServerId() == 101,
          "Clear Borders must remove stray grass borders and preserve ground");
    check(!hist.undo(&map).empty() &&
              map.getTile({3, 5, 7})->getItemCount() == 1 &&
              map.getTile({3, 5, 7})->getItem(0)->getServerId() == 4543,
          "Clear Borders undo must restore grass borders");
  }
}

} // namespace

TME_TEST_MAIN(BucketFillParityAndBorderTests) {
  try {
    testGroundFloodFillParityRadiusAndExplicitMask();
    testCustomFillStrategyMoveAndCopyParity();
    testGroundBucketBorderChainingAndShoreline();
    std::cout << "BucketFillParityAndBorderTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "BucketFillParityAndBorderTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
