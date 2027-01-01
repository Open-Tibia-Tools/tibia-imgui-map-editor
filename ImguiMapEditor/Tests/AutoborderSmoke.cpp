#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushFloorBelowOps.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/History/TileSnapshot.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/Autoborder/TileDiff.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/TilesetService.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <array>
#include <filesystem>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

#include "AutoborderSmokeHelpers.h"

namespace {
void requireWallStrokeAlignsRealTime(
    MapEditor::Domain::ChunkedMap &map,
    MapEditor::Domain::History::HistoryManager &history,
    MapEditor::Brushes::BrushController &controller,
    MapEditor::Brushes::IBrush *groundBrush,
    MapEditor::Brushes::IBrush *wallBrush,
    std::string_view label) {
  const std::array strokePositions{
      MapEditor::Domain::Position{124, 24, 7},
      MapEditor::Domain::Position{124, 25, 7},
      MapEditor::Domain::Position{125, 25, 7},
  };
  const MapEditor::Domain::Position snapshotCenter{124, 25, 7};

  for (const auto &pos : strokePositions) {
    ::TestHarness::setTestBrush(controller, groundBrush);
    require(controller.applyBrush(pos),
            std::string(label).append(" support ground paint failed"));
  }

  history.clear();
  const auto beforeStroke = snapshotRegion(map, snapshotCenter, 3);

  ::TestHarness::setTestBrush(controller, wallBrush);
  controller.beginStroke();
  for (const auto &pos : strokePositions) {
    controller.continueStroke(pos);
  }

  const auto beforeFinalize = snapshotRegion(map, snapshotCenter, 3);
  require(!snapshotsEqual(beforeStroke, beforeFinalize),
          std::string(label).append(" did not paint during active stroke"));

  controller.endStroke();

  const auto afterFinalize = snapshotRegion(map, snapshotCenter, 3);
  require(snapshotsEqual(beforeFinalize, afterFinalize),
          std::string(label).append(" wall rebuild was deferred instead of real-time"));
  require(history.canUndo(),
          std::string(label).append(" did not record undo"));
  require(!history.undo(&map).empty(),
          std::string(label).append(" undo failed"));
  requireRegionMatchesSnapshot(map, beforeStroke,
                               std::string(label).append(" undo"));
  require(history.canRedo(),
          std::string(label).append(" did not record redo"));
  require(!history.redo(&map).empty(),
          std::string(label).append(" redo failed"));
  requireRegionMatchesSnapshot(map, afterFinalize,
                               std::string(label).append(" redo"));
}

void requireWallDragPlanIncludesNeighborResolve(
    MapEditor::Domain::ChunkedMap &map,
    MapEditor::Brushes::BrushController &controller,
    MapEditor::Brushes::BrushRegistry &registry,
    MapEditor::Services::BrushSettingsService &settings,
    MapEditor::Brushes::IBrush *groundBrush,
    MapEditor::Brushes::IBrush *wallBrush,
    std::string_view label) {
  const std::array strokePositions{
      MapEditor::Domain::Position{118, 28, 7},
      MapEditor::Domain::Position{118, 29, 7},
      MapEditor::Domain::Position{119, 29, 7},
  };

  // Paint ground and wall at (120, 29, 7) as a neighbor to connect to
  const MapEditor::Domain::Position neighborPos{120, 29, 7};
  ::TestHarness::setTestBrush(controller, groundBrush);
  require(controller.applyBrush(neighborPos),
          std::string(label).append(" neighbor ground paint failed"));
  ::TestHarness::setTestBrush(controller, wallBrush);
  require(controller.applyBrush(neighborPos),
          std::string(label).append(" neighbor wall paint failed"));

  for (const auto &pos : strokePositions) {
    ::TestHarness::setTestBrush(controller, groundBrush);
    require(controller.applyBrush(pos),
            std::string(label).append(" support ground paint failed"));
  }

  MapEditor::Services::Autoborder::AutoborderEngine engine;
  auto dragIntent = makeIntent(
      wallBrush, registry, settings, strokePositions.front(),
      MapEditor::Services::Autoborder::PlacementMode::Draw);
  dragIntent.positions.assign(strokePositions.begin(), strokePositions.end());
  dragIntent.context.isDragging = true;

  MapEditor::Services::Autoborder::AutoborderScratch scratch;
  MapEditor::Services::Autoborder::TileDiffList dragDiffs;
  engine.planInto(map, dragIntent, scratch, dragDiffs, false);
  require(!dragDiffs.empty(),
          std::string(label).append(" active drag produced no diffs"));

  bool hasNeighborDiff = false;
  for (const auto &diff : dragDiffs) {
    const auto isStrokeTile =
        std::find(strokePositions.begin(), strokePositions.end(),
                  diff.position) != strokePositions.end();
    if (!isStrokeTile) {
      hasNeighborDiff = true;
      break;
    }
  }
  require(hasNeighborDiff,
          std::string(label).append(" active drag failed to emit neighbor diff"));
}

void requireBatchedVsSequentialPlanParity(
    MapEditor::Domain::ChunkedMap &map,
    MapEditor::Brushes::IBrush *brush,
    MapEditor::Brushes::BrushRegistry &registry,
    MapEditor::Services::BrushSettingsService &settings,
    std::span<const MapEditor::Domain::Position> positions,
    std::string_view label) {
  require(positions.size() >= 2,
          std::string(label).append(" needs at least two positions"));

  auto before = map.clone();

  MapEditor::Services::Autoborder::AutoborderEngine engine;

  auto batchedIntent = makeIntent(brush, registry, settings, positions.front(),
                                  MapEditor::Services::Autoborder::PlacementMode::Draw);
  batchedIntent.positions.assign(positions.begin(), positions.end());
  require(engine.canPlan(batchedIntent),
          std::string(label).append(" batched plan not available"));
  MapEditor::Services::Autoborder::AutoborderScratch scratch;
  MapEditor::Services::Autoborder::TileDiffList batchedDiffs;
  engine.planInto(*before, batchedIntent, scratch, batchedDiffs, false);
  require(!batchedDiffs.empty(),
          std::string(label).append(" batched plan produced no diffs"));
  auto batchedResult = before->clone();
  MapEditor::Services::Autoborder::applyTileDiffs(*batchedResult, std::move(batchedDiffs));

  auto sequentialResult = before->clone();
  for (const auto &pos : positions) {
    auto singleIntent = makeIntent(brush, registry, settings, pos,
                                   MapEditor::Services::Autoborder::PlacementMode::Draw);
    MapEditor::Services::Autoborder::TileDiffList singleDiffs;
    engine.planInto(*sequentialResult, singleIntent, scratch, singleDiffs, false);
    require(!singleDiffs.empty(),
            std::string(label).append(" single plan produced no diffs"));
    MapEditor::Services::Autoborder::applyTileDiffs(*sequentialResult,
                                                    std::move(singleDiffs));
  }

  for (const auto &pos : positions) {
    const auto *batchedTile = batchedResult->getTile(pos);
    const auto *sequentialTile = sequentialResult->getTile(pos);
    require(batchedTile != nullptr && sequentialTile != nullptr,
            std::string(label).append(" tile missing after paint"));
    require(batchedTile->hasGround() && sequentialTile->hasGround(),
            std::string(label).append(" ground missing after paint"));
  }
}

} // namespace
#include "AutoborderCoreCases.h"
#include "AutoborderSmokeGroundParity.h"

TME_TEST_MAIN(AutoborderSmoke) {
  try {
    const fs::path sourceRoot = AUTOBORDER_SMOKE_SOURCE_DIR;
    const fs::path dataPath = sourceRoot.parent_path() / "data" / "1098";
    require(fs::exists(dataPath / "materials.xml"),
            "data/1098/materials.xml is missing");

    MapEditor::Brushes::BrushRegistry registry;
    MapEditor::Services::TilesetService tilesetService(registry);
    require(tilesetService.loadMaterials(dataPath).ok, "materials load failed");

    auto *caveBrush = findBrush(registry, "cave", BrushType::Ground);
    auto *seaBrush = findBrush(registry, "sea", BrushType::Ground);
    auto *sandBrush = findBrush(registry, "sand", BrushType::Ground);
    auto *stoneWallBrush = findBrush(registry, "stone wall", BrushType::Wall);
    const auto *stoneWall =
        dynamic_cast<const MapEditor::Brushes::WallBrush *>(stoneWallBrush);
    require(stoneWall != nullptr, "stone wall brush cast failed");
    auto *mossyWallBrush =
        findBrush(registry, "mossy wall", BrushType::WallDecoration);
    auto *redCarpetBrush = findBrush(registry, "red carpet", BrushType::Carpet);
    auto *logBrush = findBrush(registry, "log", BrushType::Table);

    MapEditor::Domain::ChunkedMap map;
    map.createNew(128, 128, 1098);

    MapEditor::Domain::History::HistoryManager history;
    MapEditor::Services::BrushSettingsService settings;
    settings.setStandardSize(0);
    settings.setCarpetStackMode(false);

    MapEditor::Brushes::BrushController controller;
    controller.initialize(&map, &history, nullptr);
    controller.setBrushRegistry(&registry);
    controller.setBrushSettingsService(&settings);
    std::vector<MapEditor::Domain::Position> notifiedMutations;
    controller.setTilesMutatedCallback(
        [&notifiedMutations](const auto &positions) {
          notifiedMutations = positions;
        });

    requirePlannedDrawMatchesController(map, controller, registry, settings,
                                        caveBrush, {80, 20, 7},
                                        "ground draw", &notifiedMutations);
    requirePreviewMatchesControllerDraw(map, controller, settings, caveBrush,
                                        {81, 20, 7}, "ground preview/commit");

    const std::array batchedPositions{
        MapEditor::Domain::Position{130, 20, 7},
        MapEditor::Domain::Position{131, 20, 7},
        MapEditor::Domain::Position{130, 21, 7},
        MapEditor::Domain::Position{131, 21, 7},
    };
    requireBatchedVsSequentialPlanParity(map, caveBrush, registry, settings,
                                         batchedPositions,
                                         "ground batched/sequential parity");

    ::TestHarness::setTestBrush(controller, seaBrush);
    require(controller.applyBrush({82, 20, 7}), "sea support paint failed");
    requirePlannedDrawMatchesController(map, controller, registry, settings,
                                        sandBrush, {83, 20, 7},
                                        "ground border draw");
    requirePlannedEraseMatchesController(map, controller, registry, settings,
                                         sandBrush, {83, 20, 7},
                                         "ground border erase");

    for (const auto &pos : std::array{MapEditor::Domain::Position{86, 20, 7},
                                      MapEditor::Domain::Position{87, 20, 7}}) {
      ::TestHarness::setTestBrush(controller, caveBrush);
      require(controller.applyBrush(pos), "wall support ground paint failed");
    }
    requirePlannedDrawMatchesController(map, controller, registry, settings,
                                        stoneWallBrush, {86, 20, 7},
                                        "wall draw", &notifiedMutations);
    requirePlannedDrawMatchesController(map, controller, registry, settings,
                                        stoneWallBrush, {87, 20, 7},
                                        "wall neighbor draw");
    requirePlannedEraseMatchesController(map, controller, registry, settings,
                                         stoneWallBrush, {86, 20, 7},
                                         "wall erase", &notifiedMutations);
    requirePreviewMatchesControllerDraw(map, controller, settings,
                                        stoneWallBrush, {88, 20, 7},
                                        "wall preview/commit");

    const MapEditor::Domain::Position doorLeftPos{100, 20, 7};
    const MapEditor::Domain::Position doorCenterPos{101, 20, 7};
    const MapEditor::Domain::Position doorRightPos{102, 20, 7};
    for (const auto &pos :
         std::array{doorLeftPos, doorCenterPos, doorRightPos}) {
      ::TestHarness::setTestBrush(controller, caveBrush);
      require(controller.applyBrush(pos), "door support ground paint failed");
      ::TestHarness::setTestBrush(controller, stoneWallBrush);
      require(controller.applyBrush(pos), "door support wall paint failed");
    }
    ::TestHarness::setTestBrush(controller, controller.getMagicDoorBrush());
    require(controller.applyBrush(doorCenterPos), "door paint failed");
    require(tileHasDoorForBrush(*map.getTile(doorCenterPos), *stoneWall),
            "door paint did not leave a wall door item");
    ::TestHarness::setTestBrush(controller, stoneWallBrush);
    require(controller.eraseBrush(doorLeftPos), "door neighbor erase failed");
    require(tileHasDoorForBrush(*map.getTile(doorCenterPos), *stoneWall),
            "wall rebuild removed the door item");

    const MapEditor::Domain::Position decoLeftPos{104, 20, 7};
    const MapEditor::Domain::Position decoCenterPos{105, 20, 7};
    const MapEditor::Domain::Position decoRightPos{106, 20, 7};
    for (const auto &pos :
         std::array{decoLeftPos, decoCenterPos, decoRightPos}) {
      ::TestHarness::setTestBrush(controller, caveBrush);
      require(controller.applyBrush(pos),
              "decoration support ground paint failed");
      ::TestHarness::setTestBrush(controller, stoneWallBrush);
      require(controller.applyBrush(pos), "decoration base wall paint failed");
    }
    ::TestHarness::setTestBrush(controller, mossyWallBrush);
    require(controller.applyBrush(decoCenterPos), "decoration paint failed");
    const auto decorationCountBefore =
        countOwnedItems(*map.getTile(decoCenterPos), *mossyWallBrush);
    require(decorationCountBefore > 0,
            "wall decoration brush did not place an owned item");
    ::TestHarness::setTestBrush(controller, stoneWallBrush);
    require(controller.eraseBrush(decoLeftPos),
            "decoration neighbor erase failed");
    const auto decorationCountAfter =
        countOwnedItems(*map.getTile(decoCenterPos), *mossyWallBrush);
    require(decorationCountAfter == decorationCountBefore,
            "wall rebuild removed the stacked wall decoration");

    for (const auto &pos : std::array{MapEditor::Domain::Position{90, 20, 7},
                                      MapEditor::Domain::Position{91, 20, 7},
                                      MapEditor::Domain::Position{94, 20, 7},
                                      MapEditor::Domain::Position{95, 20, 7}}) {
      ::TestHarness::setTestBrush(controller, caveBrush);
      require(controller.applyBrush(pos), "shape support ground paint failed");
    }

    ::TestHarness::setTestBrush(controller, redCarpetBrush);
    require(controller.applyBrush({90, 20, 7}), "carpet support paint failed");
    requirePlannedDrawMatchesController(map, controller, registry, settings,
                                        redCarpetBrush, {91, 20, 7},
                                        "carpet neighbor draw");
    ::TestHarness::setTestBrush(controller, caveBrush);
    require(controller.applyBrush({92, 20, 7}),
            "carpet preview support ground paint failed");
    requirePreviewMatchesControllerDraw(map, controller, settings,
                                        redCarpetBrush, {92, 20, 7},
                                        "carpet preview/commit");

    ::TestHarness::setTestBrush(controller, logBrush);
    require(controller.applyBrush({94, 20, 7}), "table support paint failed");
    requirePlannedDrawMatchesController(map, controller, registry, settings,
                                        logBrush, {95, 20, 7},
                                        "table neighbor draw");
    ::TestHarness::setTestBrush(controller, caveBrush);
    require(controller.applyBrush({96, 20, 7}),
            "table preview support ground paint failed");
    requirePreviewMatchesControllerDraw(map, controller, settings, logBrush,
                                        {96, 20, 7}, "table preview/commit");

    ::TestHarness::setTestBrush(controller, seaBrush);
    require(controller.applyBrush({112, 20, 7}),
            "undo ground border support paint failed");
    requireUndoRedoRoundTrip(map, history, controller, sandBrush, {113, 20, 7},
                             "ground autoborder undo/redo");
    requireUndoRedoRoundTrip(map, history, controller, stoneWallBrush,
                             {116, 20, 7}, "wall autoborder undo/redo");
    requireUndoRedoRoundTrip(map, history, controller, redCarpetBrush,
                             {119, 20, 7}, "carpet autoborder undo/redo");
    requireUndoRedoRoundTrip(map, history, controller, logBrush, {122, 20, 7},
                             "table autoborder undo/redo");
    requireWallStrokeAlignsRealTime(map, history, controller, caveBrush,
                                    stoneWallBrush,
                                    "wall drag real-time autoborder");
    requireWallDragPlanIncludesNeighborResolve(
        map, controller, registry, settings, caveBrush, stoneWallBrush,
        "wall drag planner");

    {
      // Pure AutoborderEngine::plan() must not mutate registry.getRng()
      // and preview must match commit across 10 positions on a 5-variant brush.
      MapEditor::Brushes::BrushRegistry rngRegistry;
      auto multiGround = std::make_unique<MapEditor::Brushes::GroundBrush>(
          "multi_var_ground", 5000, rngRegistry);
      for (uint16_t id = 5001; id <= 5005; ++id) {
        multiGround->addGroundItem(id, 1);
      }
      auto *multiPtr = multiGround.get();
      rngRegistry.addBrush(std::move(multiGround));

      MapEditor::Domain::ChunkedMap rngMap;
      rngMap.createNew(64, 64, 1098);
      MapEditor::Domain::History::HistoryManager rngHistory;
      MapEditor::Services::BrushSettingsService rngSettings;
      rngSettings.setStandardSize(0);
      rngSettings.setAutoBorder(true);

      MapEditor::Brushes::BrushController rngController;
      rngController.initialize(&rngMap, &rngHistory, nullptr);
      rngController.setBrushRegistry(&rngRegistry);
      rngController.setBrushSettingsService(&rngSettings);
      ::TestHarness::setTestBrush(rngController, multiPtr);

      rngRegistry.getRng().seed(123456u);
      const auto rngSnapshot = rngRegistry.getRng();
      MapEditor::Services::Autoborder::AutoborderEngine engine;
      MapEditor::Services::Autoborder::PlacementIntent planIntent;
      planIntent.brush = multiPtr;
      planIntent.mode = MapEditor::Services::Autoborder::PlacementMode::Draw;
      planIntent.context.brushRegistry = &rngRegistry;
      planIntent.context.brushSettings = &rngSettings;
      planIntent.context.ownerBrushId = rngRegistry.getBrushId(multiPtr);
      planIntent.positions.push_back({10, 10, 7});
      MapEditor::Services::Autoborder::AutoborderScratch scratch;
      MapEditor::Services::Autoborder::TileDiffList planDiffs;
      engine.planInto(rngMap, planIntent, scratch, planDiffs, false);
      require(!planDiffs.empty(), "pure RNG plan returned empty diff");
      require(rngRegistry.getRng() == rngSnapshot,
              "AutoborderEngine::plan() mutated registry.getRng() state");

      for (int i = 0; i < 10; ++i) {
        const MapEditor::Domain::Position pos{20 + i * 2, 20, 7};
        requirePreviewMatchesControllerDraw(
            rngMap, rngController, rngSettings, multiPtr, pos,
            "5-variant ground preview/commit");
      }
    }
    requireAutoborderCoreCases();
    requireAutoborderGroundParity();

    {
      using namespace MapEditor;
      auto hasItemId = [](const Domain::Tile *t, uint16_t id) {
        if (!t) return false;
        for (size_t i = 0; i < t->getItemCount(); ++i) {
          if (const auto *it = t->getItem(i); it && it->getServerId() == id) return true;
        }
        return false;
      };
      Brushes::BrushRegistry fbReg;
      auto earth = std::make_unique<Brushes::GroundBrush>("earth", 101, fbReg);
      earth->addGroundItem(101, 10);
      Brushes::BorderBlock b21;
      b21.addItem(Brushes::EdgeType::N, 5632, 10);
      b21.addItem(Brushes::EdgeType::S, 5638, 10);
      b21.addItem(Brushes::EdgeType::E, 5637, 10);
      b21.addItem(Brushes::EdgeType::W, 5631, 10);
      earth->addBorderRule({.block = b21, .outer = true, .targetNone = true});
      auto *earthPtr = earth.get(); fbReg.addBrush(std::move(earth));
      auto cave = std::make_unique<Brushes::GroundBrush>("cave", 351, fbReg);
      cave->addGroundItem(351, 10);
      auto *cavePtr = cave.get(); fbReg.addBrush(std::move(cave));
      Domain::ChunkedMap fbMap; fbMap.createNew(32, 32, 1098);
      for (int y = 10; y <= 14; ++y) for (int x = 10; x <= 14; ++x)
        fbMap.getOrCreateTile(x, y, 7)->setGround(std::make_unique<Domain::Item>(101));

      Domain::History::HistoryManager fbHist;
      Brushes::DrawContext fbCtx{.brushRegistry = &fbReg, .ownerBrushId = fbReg.getBrushId(cavePtr)};
      std::vector<Domain::Position> mutated;
      fbHist.beginOperation("Floor-below drag", Domain::History::ActionType::Draw, nullptr);
      for (int x = 11; x <= 13; ++x) {
        const std::array<Domain::Position, 3> colPositions{
            {{x, 11, 7}, {x, 12, 7}, {x, 13, 7}}};
        require(Brushes::applyGroundFloorBelow(fbMap, fbHist, &fbReg, *cavePtr,
                    colPositions, fbCtx, -1, -1, true, mutated),
                "floor-below drag step failed");
      }
      fbHist.endOperation(&fbMap, nullptr);

      require(fbMap.getTile(12, 12, 7) == nullptr,
              "floor-below interior empty tile shell must be removed");
      const auto *westEdge = fbMap.getTile(11, 12, 7);
      const auto *eastEdge = fbMap.getTile(13, 12, 7);
      require(hasItemId(westEdge, 5631) && !hasItemId(westEdge, 5637),
              "floor-below west edge must keep only west border 5631");
      require(hasItemId(eastEdge, 5637) && !hasItemId(eastEdge, 5631),
              "floor-below east edge must keep only east border 5637");
      for (int y = 10; y <= 12; ++y) for (int x = 10; x <= 12; ++x) {
        const auto *t = fbMap.getTile(x, y, 8);
        require(t && t->getGround() && t->getGround()->getServerId() == 351,
                "floor-below z+1 tile missing cave ground 351");
      }
      require(!fbHist.undo(&fbMap, nullptr).empty(), "floor-below drag undo failed");
      for (int y = 10; y <= 14; ++y) for (int x = 10; x <= 14; ++x)
        require(fbMap.getTile(x, y, 7) && fbMap.getTile(x, y, 7)->hasGround(),
                "undo failed to restore earth ground on z=7");
      for (int y = 10; y <= 12; ++y) for (int x = 10; x <= 12; ++x)
        require(!fbMap.getTile(x, y, 8) || !fbMap.getTile(x, y, 8)->hasGround(),
                "undo failed to clear cave ground on z=8");

      // Normal GroundBrush rebuildTile must drop orphan outer borders but keep non-border items
      Domain::ChunkedMap eMap;
      eMap.createNew(32, 32, 1098);
      auto *et = eMap.getOrCreateTile(12, 12, 7);
      et->addItem(std::make_unique<Domain::Item>(5631));
      et->addItem(std::make_unique<Domain::Item>(2148));
      earthPtr->rebuildTile(eMap, {12, 12, 7});
      et = eMap.getTile(12, 12, 7);
      require(et && et->getItemCount() == 1 && et->getItem(0)->getServerId() == 2148,
              "rebuildTile must strip orphan border and preserve non-border item");
      auto *pz = eMap.getOrCreateTile(14, 14, 7);
      pz->addFlag(Domain::TileFlag::ProtectionZone);
      pz->addItem(std::make_unique<Domain::Item>(5631));
      earthPtr->rebuildTile(eMap, {14, 14, 7});
      pz = eMap.getTile(14, 14, 7);
      require(pz && pz->hasFlag(Domain::TileFlag::ProtectionZone) && pz->getItemCount() == 0,
              "rebuildTile must strip border without deleting metadata tile");
    }

    std::cout << "Autoborder smoke passed\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "Autoborder smoke failed: " << ex.what() << "\n";
    return 1;
  }
}
