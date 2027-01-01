#include "Brushes/BrushController.h"
#include "Brushes/BrushTileResolver.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushFloorBelowOps.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/GroundBorderEnhancements.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/MapInstance.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Brushes/Xml/BrushXmlReader.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Brushes/Core/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"
#include "Services/Autoborder/PlacementIntent.h"
#include "Services/Autoborder/StructureBarrierFilter.h"
#include "Services/BrushSettingsService.h"
#include "Services/Brushes/BorderLookupService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Map/Fill/GroundFillStrategy.h"
#include "Services/Map/MapBorderizeService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/Preview/PreviewOcclusionCollector.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionActions.h"
#include "Services/TechnicalItemRegistry.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "GroundAutoborderFixesXml.h"
#include <array>
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/EditorSession.h"
#include "Application/MapLoadingService.h"
#include "Tests/TestEntry.h"
#include <chrono>
#include <iostream>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Services;
using namespace GroundFixesTestHelpers;

// 1. P0 #1: Optional-border OTBM round-trip reconstruction via MapLoadingService
void testOptionalBorderOtbmReconstruction(const fs::path &tempDir) {
  ClientDataService clientData;
  std::vector<ItemType> items;
  auto makeItem = [](uint32_t id, ItemGroup grp) {
    ItemType t;
    t.server_id = id;
    t.group = grp;
    t.name = "item_" + std::to_string(id);
    return t;
  };
  items.push_back(makeItem(100, ItemGroup::Ground));
  items.push_back(makeItem(101, ItemGroup::Ground));
  for (uint32_t id = 291; id <= 302; ++id) {
    items.push_back(makeItem(id, ItemGroup::None));
  }
  clientData.getMutableItemDefinitionStore().setItems(std::move(items));

  BrushRegistry reg;
  reg.setClientDataService(&clientData);
  reg.registerBorderTemplate(29, makeUniformBlock(290, 0, true));
  auto *grass = addSimpleGround(reg, "grass", 100, 100);
  auto *mountain = addSimpleGround(reg, "mountain", 101, 500);
  mountain->setOptionalBorder(*reg.getBorderTemplate(29), false);

  ChunkedMap original;
  original.createNew(32, 32, 1098);
  drawGround(original, reg, mountain, {5, 4, 7}, &clientData);
  drawGround(original, reg, grass, {5, 5, 7}, &clientData);

  OptionalBorderBrush optBrush;
  optBrush.setBrushRegistry(&reg);
  reg.registerExternalBrush(&optBrush);
  optBrush.draw(original, original.getTile({5, 5, 7}),
                {.clientData = &clientData,
                 .brushRegistry = &reg,
                 .ownerBrushId = reg.getBrushId(&optBrush)});
  require(original.getTile({5, 5, 7})->hasOptionalBorder() &&
              tileHasItem(original.getTile({5, 5, 7}), 291),
          "optional border flag and item 291 must exist before save");

  const fs::path otbmPath = tempDir / "opt_border_rt.otbm";
  require(IO::OtbmWriter::write(otbmPath, original, IO::OtbmVersion::V3,
                                &clientData.getItemDefinitionStore())
              .success,
          "OtbmWriter failed");
  const auto rawRead =
      IO::OtbmReader::read(otbmPath, &clientData.getItemDefinitionStore());
  require(rawRead.success && rawRead.map != nullptr, "raw OtbmReader failed");
  require(!rawRead.map->getTile({5, 5, 7})->hasOptionalBorder() &&
              tileHasItem(rawRead.map->getTile({5, 5, 7}), 291),
          "raw OTBM must omit wire flag while keeping optional border item 291");

  ClientVersionRegistry versions;
  ViewSettings viewSettings;
  TilesetService tilesets(reg);
  MapEditor::AppLogic::MapLoadingService loader(versions, reg, tilesets);
  auto plan = loader.prepareOtbmPlan(otbmPath, 0u, &clientData, false);
  require(plan.ok, ("prepareOtbmPlan failed: " + plan.error).c_str());
  MapEditor::Core::ScopedOwner owner;
  MapEditor::AppLogic::MapLoadingResult loaded;
  bool finished = false;
  MapEditor::AppLogic::OperationCoordinator coord;
  require(loader.startOtbmLoad(
              coord, owner.token(), nullptr, std::move(plan), &clientData,
              [&](MapEditor::AppLogic::MapLoadingResult r) {
                loaded = std::move(r);
                finished = true;
              }),
          "startOtbmLoad failed");
  for (int i = 0; i < 3000 && coord.isRunning(); ++i) {
    coord.tick();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  require(finished && !coord.isRunning() && loaded.success && loaded.map != nullptr,
          "Unified MapLoadingService OTBM load failed");
  auto *tile = loaded.map->getTile({5, 5, 7});
  require(tile && tile->hasOptionalBorder(),
          "MapLoadingService must reconstruct optional_border_ on OTBM load");

  drawGround(*loaded.map, reg, grass, {6, 5, 7}, &clientData);
  require(tile->hasOptionalBorder() && tileHasItem(tile, 291),
          "reconstructed optional border must survive adjacent ground edit");
}

// 2. Shared #1: -1000 void merge symmetry & isolated 1x1 outer-to-void symmetry
void testVoidMergeAndOuterSymmetry() {
  BrushRegistry reg;
  reg.registerBorderTemplate(3, makeUniformBlock(300));
  reg.registerBorderTemplate(4, makeUniformBlock(400));
  auto *mountain = addSimpleGround(reg, "mountain", 919, 9900);
  mountain->addBorderRule({.block = *reg.getBorderTemplate(3),
                           .outer = false,
                           .targetName = "none",
                           .targetNone = true});
  mountain->addBorderRule({.block = *reg.getBorderTemplate(4),
                           .outer = false,
                           .targetName = "dirt"});
  mountain->addBorderRule({.block = *reg.getBorderTemplate(3),
                           .outer = false,
                           .targetName = "all"});
  auto *grass = addSimpleGround(reg, "grass", 102, 3000);
  auto *dirt = addSimpleGround(reg, "dirt", 103, 1000);
  dirt->addBorderRule(
      {.block = *reg.getBorderTemplate(4), .outer = true, .targetName = "all"});

  auto runLayout = [&](bool voidFirst) {
    ChunkedMap map;
    map.createNew(24, 24, 1098);
    for (const Position p : {Position{10, 10, 7}, Position{10, 9, 7},
                             Position{11, 9, 7}, Position{9, 10, 7},
                             Position{9, 11, 7}, Position{11, 11, 7}}) {
      drawGround(map, reg, mountain, p);
    }
    drawGround(map, reg, grass,
               voidFirst ? Position{10, 11, 7} : Position{9, 9, 7});
    drawGround(map, reg, dirt, {11, 10, 7});
    mountain->rebuildTile(map, {10, 10, 7});
    const auto *t = map.getTile({10, 10, 7});
    const int dirtIdx = tileItemIndex(t, 402);
    const int mtnSIdx = tileItemIndex(t, 303);
    const int mtnCnwIdx = tileItemIndex(t, 305);
    require(dirtIdx >= 0 && mtnSIdx > dirtIdx && mtnCnwIdx > dirtIdx,
            "merged void+grass border must keep +3000 zOrder above dirt in both orientations");
  };
  runLayout(true);
  runLayout(false);

  reg.registerBorderTemplate(5, makeUniformBlock(500));
  auto *island = addSimpleGround(reg, "island", 105, 500);
  island->addBorderRule({.block = *reg.getBorderTemplate(5),
                         .outer = true,
                         .targetName = "none",
                         .targetNone = true});
  ChunkedMap map2;
  map2.createNew(16, 16, 1098);
  drawGround(map2, reg, island, {8, 8, 7});
  require(tileHasItem(map2.getTile({8, 7, 7}), 503) &&
              tileHasItem(map2.getTile({8, 9, 7}), 501) &&
              tileHasItem(map2.getTile({7, 8, 7}), 502) &&
              tileHasItem(map2.getTile({9, 8, 7}), 504),
          "isolated 1x1 outer-to-void cardinal edges must be symmetric");
  require(tileHasItem(map2.getTile({7, 7, 7}), 508) &&
              tileHasItem(map2.getTile({9, 7, 7}), 507) &&
              tileHasItem(map2.getTile({7, 9, 7}), 506) &&
              tileHasItem(map2.getTile({9, 9, 7}), 505),
          "isolated 1x1 outer-to-void corner edges must be symmetric");
}

// 4. Shared #3/#4 + Registry (friends/enemies, unbrushed cleanup, 4445 guard, smart-pick, unpackFast)
void testRelationsUnbrushedRegistryAndLookup() {
  const Services::Brushes::BorderLookupService lookup;
  for (uint32_t m = 0; m < 256; ++m) {
    const uint32_t packed = lookup.getBorderTypes(static_cast<TileNeighbor>(m));
    const auto vec = Services::Brushes::BorderLookupService::unpack(packed);
    const auto fast = Services::Brushes::BorderLookupService::unpackFast(packed);
    require(vec.size() == fast.size(), "unpackFast size mismatch");
    for (size_t i = 0; i < vec.size(); ++i) {
      require(vec[i] == fast[i], "unpackFast edge mismatch");
    }
  }

  BrushRegistry reg;
  BorderBlock tpl1, tpl10;
  tpl1.setGroup(0);
  tpl1.addItem(EdgeType::N, 4445, 1);
  tpl10.setGroup(1);
  tpl10.addItem(EdgeType::N, 4445, 1);
  reg.registerBorderTemplate(1, tpl1);
  reg.registerBorderTemplate(10, tpl10);
  const auto *md = reg.getBorderItemMetadata(4445);
  require(md && md->group == 0,
          "template id=10 group=1 must NOT hijack border id=1 group=0 on shared item 4445");

  reg.registerBorderTemplate(30, makeUniformBlock(3000));
  auto *mixed = addSimpleGround(reg, "mixed", 401, 50);
  mixed->addFriend("ally");
  mixed->addEnemy("foe");
  mixed->addBorderRule(
      {.block = *reg.getBorderTemplate(30), .outer = true, .targetName = "all"});
  auto *ally = addSimpleGround(reg, "ally", 402, 10);
  auto *foe = addSimpleGround(reg, "foe", 403, 10);
  auto *enemyOnly = addSimpleGround(reg, "enemy_only", 404, 50);
  enemyOnly->addEnemy("foe");
  enemyOnly->addBorderRule(
      {.block = *reg.getBorderTemplate(30), .outer = true, .targetName = "all"});
  auto *stairs = addSimpleGround(reg, "stairs", 405, 10);
  stairs->addEnemy("all");

  ChunkedMap map;
  map.createNew(24, 24, 1098);
  drawGround(map, reg, mixed, {5, 4, 7});
  drawGround(map, reg, ally, {5, 5, 7});
  require(!tileHasItem(map.getTile({5, 5, 7}), 3001),
          "mixed friend+enemy must connect to friend");
  drawGround(map, reg, mixed, {9, 4, 7});
  drawGround(map, reg, foe, {9, 5, 7});
  require(tileHasItem(map.getTile({9, 5, 7}), 3001),
          "mixed friend+enemy must border enemy");
  drawGround(map, reg, enemyOnly, {14, 4, 7});
  drawGround(map, reg, stairs, {14, 5, 7});
  require(tileHasItem(map.getTile({14, 5, 7}), 3001),
          "enemy-list must NOT override <enemy name=all/>");

  auto *staleTile = map.getTile({9, 5, 7});
  staleTile->setGround(std::make_unique<Item>(555));
  staleTile->setGroundBrushId(InvalidBrushId);
  mixed->rebuildTile(map, {9, 5, 7});
  require(!tileHasItem(staleTile, 3001) &&
              staleTile->getGround()->getServerId() == 555,
          "unbrushedGround must clean stale borders before early return");

  OptionalBorderBrush opt;
  reg.registerExternalBrush(&opt);
  auto *tSmart = map.getTile({5, 5, 7});
  tSmart->setOptionalBorder(true);
  tSmart->setOptionalBorderBrushId(reg.getBrushId(&opt));
  require(BrushTileResolver::resolveRegistryBrushForTile(reg, *tSmart) == ally,
          "resolveRegistryBrushForTile must pick ground over optional_border_brush_id");
  auto *tVoidOpt = map.getOrCreateTile({20, 20, 7});
  tVoidOpt->setOptionalBorder(true);
  tVoidOpt->setOptionalBorderBrushId(reg.getBrushId(&opt));
  require(BrushTileResolver::resolveRegistryBrushForTile(reg, *tVoidOpt) == &opt,
          "resolveRegistryBrushForTile must fall back to optional_border_brush_id on void tile");
}

// 5. OptionalBorder fixes: AutoBorder OFF, no 3x3 over-expansion, void orphan scrub
void testOptionalBorderFixes() {
  BrushRegistry reg;
  reg.registerBorderTemplate(40, makeUniformBlock(4000, 0, true));
  auto *grass = addSimpleGround(reg, "grass", 100, 10);
  auto *mtn = addSimpleGround(reg, "mtn", 101, 50);
  mtn->setOptionalBorder(*reg.getBorderTemplate(40), false);
  OptionalBorderBrush opt;
  opt.setBrushRegistry(&reg);
  reg.registerExternalBrush(&opt);

  BrushSettingsService settings;
  settings.setAutoBorder(false);
  Autoborder::AutoborderEngine engine;
  ChunkedMap map;
  map.createNew(16, 16, 1098);
  drawGround(map, reg, mtn, {5, 4, 7});
  drawGround(map, reg, grass, {5, 5, 7});
  drawGround(map, reg, grass, {6, 5, 7});

  Autoborder::PlacementIntent intent;
  intent.brush = &opt;
  intent.mode = Autoborder::PlacementMode::Draw;
  intent.positions = {{5, 5, 7}};
  intent.context.brushRegistry = &reg;
  intent.context.brushSettings = &settings;
  intent.context.ownerBrushId = reg.getBrushId(&opt);
  require(engine.canPlan(intent), "OptionalBorder must work when AutoBorder is OFF");
  Autoborder::AutoborderScratch scratch;
  Autoborder::TileDiffList diffs;
  engine.planInto(map, intent, scratch, diffs, false);
  require(diffs.size() == 1 && diffs[0].position == Position{5, 5, 7} &&
              diffs[0].after && diffs[0].after->hasOptionalBorder(),
          "OptionalBorder must not over-expand to 3x3 neighbors");

  auto *voidTile = map.getOrCreateTile({12, 12, 7});
  voidTile->addItemDirect(std::make_unique<Item>(4001));
  opt.undraw(map, voidTile);
  require(map.getTile({12, 12, 7}) == nullptr,
          "OptionalBorderBrush::undraw must scrub orphan optional item and prune void tile");
}

// 6. Floor-below, Shift-drag latch, RAW flood fill, MapBorderize, Selection, AutoBorder-OFF RNG parity
void testWorkflowAndServiceFixes() {
  { // (a) Floor-below clears house/PZ/zones and prunes via canPruneEmptyTile
    BrushRegistry reg;
    auto *gb = addSimpleGround(reg, "earth", 100, 10);
    ChunkedMap map;
    map.createNew(16, 16, 1098);
    MapFormatProfile profile;
    profile.otbm_version = OtbmVersion::V5;
    profile.zone_system_id = std::string(ZoneSystems::kCanary);
    map.setFormatProfile(profile);
    map.setZoneStore(std::make_unique<CanaryZoneStore>());
    auto *zones = map.getCanaryZoneStore();
    const uint16_t zoneId = zones->createZone("Hunt");
    auto *tClean = map.getOrCreateTile({5, 5, 7});
    tClean->setGround(std::make_unique<Item>(100));
    tClean->setHouseId(42);
    tClean->addFlag(TileFlag::ProtectionZone);
    zones->addZoneId({5, 5, 7}, zoneId);
    map.getOrCreateTile({6, 5, 7})->setGround(std::make_unique<Item>(100));
    map.addWaypoint("KeepMe", {6, 5, 7});

    Domain::History::HistoryManager hist;
    std::vector<Position> mutated;
    DrawContext ctx{.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(gb)};
    const std::array<Position, 2> fbPositions{{{5, 5, 7}, {6, 5, 7}}};
    require(applyGroundFloorBelow(map, hist, &reg, *gb, fbPositions,
                                  ctx, 0, 0, true, mutated),
            "applyGroundFloorBelow failed");
    require(map.getTile({5, 5, 7}) == nullptr && !zones->hasDataAt({5, 5, 7}),
            "punched upper tile must clear house/PZ/zones and prune");
    require(map.getTile({6, 5, 7}) && !map.getTile({6, 5, 7})->hasGround() &&
                map.getTile({5, 5, 8}) && map.getTile({5, 5, 8})->hasGround(),
            "waypoint shell must stay on floor z while ground lands on z+1");
  }

  { // (b) Shift-drag latches Ctrl erase + RAW ground flood fill
    BrushSystem sys;
    auto &reg = sys.getRegistry();
    auto *gb = addSimpleGround(reg, "grass", 100, 10);
    ChunkedMap map;
    map.createNew(24, 24, 1098);
    Domain::History::HistoryManager hist;
    auto &ctrl = sys.getController();
    ctrl.initialize(&map, &hist, nullptr);
    ::TestHarness::setTestBrush(ctrl, gb);
    ctrl.applyBrush({4, 4, 7});
    ctrl.applyBrush({5, 4, 7});
    ctrl.beginStroke(Modifiers::Shift | Modifiers::Ctrl, true);
    ctrl.continueStroke({4, 4, 7});
    ctrl.continueStroke({5, 4, 7});
    ctrl.endStroke(false);
    require(!map.getTile({4, 4, 7}) || !map.getTile({4, 4, 7})->hasGround(),
            "Shift-drag must honor stroke-start Ctrl erase even when released early");

    for (int x = 10; x <= 12; ++x)
      map.getOrCreateTile({x, 10, 7})->setGround(std::make_unique<Item>(777));
    Autoborder::AutoborderEngine engine;
    Map::Fill::GroundFillStrategy fillStrategy;
    Map::Fill::FillContext fillCtx{
        .map = &map,
        .registry = &reg,
        .autoborderEngine = &engine,
        .brush = gb,
    };
    auto ffPlan = fillStrategy.plan(fillCtx, {10, 10, 7}, {});
    const auto ffRes = fillStrategy.apply(map, hist, fillCtx, std::move(ffPlan));
    require(ffRes.applied && ffRes.affectedTiles == 3 &&
                map.getTile({12, 10, 7})->getGround()->getServerId() == 100,
            "GroundFillStrategy must fill contiguous identical RAW ground tiles");
  }

  { // (c) MapBorderizeService + SelectionActions (randomize=false & non-expanding selection)
    BrushSystem sys;
    auto &reg = sys.getRegistry();
    reg.registerBorderTemplate(60, makeUniformBlock(6000));
    auto *noRand = addSimpleGround(reg, "fixed", 200, 10);
    noRand->addGroundItem(201, 10);
    noRand->setRandomize(false);
    auto *randGb = addSimpleGround(reg, "varied", 210, 20);
    for (uint16_t id = 211; id <= 213; ++id) randGb->addGroundItem(id, 10);
    randGb->addBorderRule(
        {.block = *reg.getBorderTemplate(60), .outer = true, .targetName = "all"});

    auto mapPtr = std::make_unique<ChunkedMap>();
    mapPtr->createNew(24, 24, 1098);
    mapPtr->getOrCreateTile({5, 5, 7})->setGround(std::make_unique<Item>(200));
    mapPtr->getOrCreateTile({6, 5, 7})->setGround(std::make_unique<Item>(210));
    mapPtr->getOrCreateTile({7, 5, 7})->setGround(std::make_unique<Item>(200));

    AppLogic::EditorSession session(
        std::make_unique<MapInstance>(std::move(mapPtr)), 1);
    auto *map = session.getMap();
    auto &sel = session.getSelectionService();
    sel.addEntity(Domain::Selection::SelectionEntry::forGround({5, 5, 7}, 200u));
    Services::Selection::SelectionActions::borderizeSelection(session, &sys);
    require(tileHasItem(map->getTile({5, 5, 7}), 6002) &&
                !tileHasItem(map->getTile({7, 5, 7}), 6004),
            "borderizeSelection must mutate selected tile only");
    require(Services::Selection::SelectionActions::randomizeSelection(session, &sys) == 0,
            "randomizeSelection must skip randomize=false");

    auto &hist = session.getHistoryManager();
    require(MapBorderizeService::borderizeMap(*map, hist, reg) > 0 &&
                tileHasItem(map->getTile({7, 5, 7}), 6004),
            "borderizeMap must borderize entire map");
    require(!hist.undo(map, nullptr, &sel).empty() &&
                !tileHasItem(map->getTile({7, 5, 7}), 6004),
            "borderizeMap undo must restore tile");

    for (int x = 1; x <= 20; ++x)
      map->getOrCreateTile({x, 10, 7})->setGround(std::make_unique<Item>(210));
    require(MapBorderizeService::randomizeMap(*map, hist, reg) > 0 &&
                map->getTile({5, 5, 7})->getGround()->getServerId() == 200,
            "randomizeMap must randomize multi-item ground and skip randomize=false");
  }

  { // (d) AutoBorder-OFF deterministic RNG parity (preview == commit tile-for-tile)
    BrushSystem sys;
    auto &reg = sys.getRegistry();
    auto *gb = addSimpleGround(reg, "noisy", 300, 10);
    for (uint16_t id = 301; id <= 307; ++id) gb->addGroundItem(id, 10);
    sys.getSettingsService().setAutoBorder(false);
    sys.getSettingsService().setBrushSizeAxes(3, 3);

    ChunkedMap map;
    map.createNew(24, 24, 1098);
    Domain::History::HistoryManager hist;
    Services::Preview::PreviewService preview;
    auto &ctrl = sys.getController();
    ctrl.initialize(&map, &hist, nullptr);
    ctrl.setPreviewService(&preview);
    ::TestHarness::setTestBrush(ctrl, gb);

    const Position anchor{10, 10, 7};
    preview.updateCursor(anchor);
    preview.prepare();
    const auto previewTiles = preview.getPreviewTiles();
    require(previewTiles.size() >= 5, "expected multi-tile preview for 3x3 brush");
    ctrl.applyBrush(anchor);
    for (const auto &pt : previewTiles) {
      const Position w{anchor.x + pt.relativePosition.x,
                       anchor.y + pt.relativePosition.y,
                       static_cast<int16_t>(anchor.z + pt.relativePosition.z)};
      const auto *t = map.getTile(w);
      require(t && t->hasGround() && !pt.items.empty() &&
                  t->getGround()->getServerId() == pt.items.front().itemId,
              "AutoBorder-OFF commit must match deterministic preview tile-for-tile");
    }
  }
}

} // namespace

#include "CodeReviewFixRegressionTests.h"

TME_TEST_MAIN(GroundAutoborderFixesTests) {
  const fs::path tempDir = fs::temp_directory_path() / "tme_ground_fixes_tests";
  struct ScopedTempDir {
    const fs::path &dir;
    ~ScopedTempDir() {
      std::error_code ec;
      fs::remove_all(dir, ec);
    }
  } guard{tempDir};

  try {
    std::error_code ec;
    fs::remove_all(tempDir, ec);
    fs::create_directories(tempDir);

    testOptionalBorderOtbmReconstruction(tempDir);
    testVoidMergeAndOuterSymmetry();
    testXmlParserAndSpecificCaseFixes(tempDir);
    testRelationsUnbrushedRegistryAndLookup();
    testOptionalBorderFixes();
    testWorkflowAndServiceFixes();
    testWave2CAuditFixes();
    runCodeReviewFixRegressionTests(tempDir);

    std::cout << "GroundAutoborderFixesTests passed\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "GroundAutoborderFixesTests failed: " << ex.what() << "\n";
    return 1;
  }
}
