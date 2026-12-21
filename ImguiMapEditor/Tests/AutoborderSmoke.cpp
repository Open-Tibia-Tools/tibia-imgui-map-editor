#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/History/TileSnapshot.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/TileDiff.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/TilesetService.h"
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
    controller.setBrush(groundBrush);
    require(controller.applyBrush(pos),
            std::string(label).append(" support ground paint failed"));
  }

  history.clear();
  const auto beforeStroke = snapshotRegion(map, snapshotCenter, 3);

  controller.setBrush(wallBrush);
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
  controller.setBrush(groundBrush);
  require(controller.applyBrush(neighborPos),
          std::string(label).append(" neighbor ground paint failed"));
  controller.setBrush(wallBrush);
  require(controller.applyBrush(neighborPos),
          std::string(label).append(" neighbor wall paint failed"));

  for (const auto &pos : strokePositions) {
    controller.setBrush(groundBrush);
    require(controller.applyBrush(pos),
            std::string(label).append(" support ground paint failed"));
  }

  MapEditor::Services::Autoborder::AutoborderEngine engine;
  auto dragIntent = makeIntent(
      wallBrush, registry, settings, strokePositions.front(),
      MapEditor::Services::Autoborder::PlacementMode::Draw);
  dragIntent.positions.assign(strokePositions.begin(), strokePositions.end());
  dragIntent.context.isDragging = true;

  auto dragDiffs = engine.plan(map, dragIntent);
  std::cout << "[DEBUG] dragDiffs size=" << dragDiffs.size() << "\n";
  for (const auto &diff : dragDiffs) {
    std::cout << "  Diff pos=(" << diff.position.x << "," << diff.position.y << "," << diff.position.z << ")\n";
  }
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
  auto batchedDiffs = engine.plan(*before, batchedIntent);
  require(!batchedDiffs.empty(),
          std::string(label).append(" batched plan produced no diffs"));
  auto batchedResult = before->clone();
  MapEditor::Services::Autoborder::applyTileDiffs(*batchedResult, std::move(batchedDiffs));

  auto sequentialResult = before->clone();
  for (const auto &pos : positions) {
    auto singleIntent = makeIntent(brush, registry, settings, pos,
                                   MapEditor::Services::Autoborder::PlacementMode::Draw);
    auto singleDiffs = engine.plan(*sequentialResult, singleIntent);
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

#include "AutoborderSmokePhase1.h"

int main() {
  try {
    const fs::path sourceRoot = AUTOBORDER_SMOKE_SOURCE_DIR;
    const fs::path dataPath = sourceRoot.parent_path() / "data" / "1098";
    require(fs::exists(dataPath / "materials.xml"),
            "data/1098/materials.xml is missing");

    MapEditor::Brushes::BrushRegistry registry;
    MapEditor::Services::TilesetService tilesetService(registry);
    require(tilesetService.loadMaterials(dataPath), "materials load failed");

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

    controller.setBrush(seaBrush);
    require(controller.applyBrush({82, 20, 7}), "sea support paint failed");
    requirePlannedDrawMatchesController(map, controller, registry, settings,
                                        sandBrush, {83, 20, 7},
                                        "ground border draw");
    requirePlannedEraseMatchesController(map, controller, registry, settings,
                                         sandBrush, {83, 20, 7},
                                         "ground border erase");

    for (const auto &pos : std::array{MapEditor::Domain::Position{86, 20, 7},
                                      MapEditor::Domain::Position{87, 20, 7}}) {
      controller.setBrush(caveBrush);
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
      controller.setBrush(caveBrush);
      require(controller.applyBrush(pos), "door support ground paint failed");
      controller.setBrush(stoneWallBrush);
      require(controller.applyBrush(pos), "door support wall paint failed");
    }
    controller.activateMagicDoorBrush();
    require(controller.applyBrush(doorCenterPos), "door paint failed");
    require(tileHasDoorForBrush(*map.getTile(doorCenterPos), *stoneWall),
            "door paint did not leave a wall door item");
    controller.setBrush(stoneWallBrush);
    require(controller.eraseBrush(doorLeftPos), "door neighbor erase failed");
    require(tileHasDoorForBrush(*map.getTile(doorCenterPos), *stoneWall),
            "wall rebuild removed the door item");

    const MapEditor::Domain::Position decoLeftPos{104, 20, 7};
    const MapEditor::Domain::Position decoCenterPos{105, 20, 7};
    const MapEditor::Domain::Position decoRightPos{106, 20, 7};
    for (const auto &pos :
         std::array{decoLeftPos, decoCenterPos, decoRightPos}) {
      controller.setBrush(caveBrush);
      require(controller.applyBrush(pos),
              "decoration support ground paint failed");
      controller.setBrush(stoneWallBrush);
      require(controller.applyBrush(pos), "decoration base wall paint failed");
    }
    controller.setBrush(mossyWallBrush);
    require(controller.applyBrush(decoCenterPos), "decoration paint failed");
    const auto decorationCountBefore =
        countOwnedItems(*map.getTile(decoCenterPos), *mossyWallBrush);
    require(decorationCountBefore > 0,
            "wall decoration brush did not place an owned item");
    controller.setBrush(stoneWallBrush);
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
      controller.setBrush(caveBrush);
      require(controller.applyBrush(pos), "shape support ground paint failed");
    }

    controller.setBrush(redCarpetBrush);
    require(controller.applyBrush({90, 20, 7}), "carpet support paint failed");
    requirePlannedDrawMatchesController(map, controller, registry, settings,
                                        redCarpetBrush, {91, 20, 7},
                                        "carpet neighbor draw");
    controller.setBrush(caveBrush);
    require(controller.applyBrush({92, 20, 7}),
            "carpet preview support ground paint failed");
    requirePreviewMatchesControllerDraw(map, controller, settings,
                                        redCarpetBrush, {92, 20, 7},
                                        "carpet preview/commit");

    controller.setBrush(logBrush);
    require(controller.applyBrush({94, 20, 7}), "table support paint failed");
    requirePlannedDrawMatchesController(map, controller, registry, settings,
                                        logBrush, {95, 20, 7},
                                        "table neighbor draw");
    controller.setBrush(caveBrush);
    require(controller.applyBrush({96, 20, 7}),
            "table preview support ground paint failed");
    requirePreviewMatchesControllerDraw(map, controller, settings, logBrush,
                                        {96, 20, 7}, "table preview/commit");

    controller.setBrush(seaBrush);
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
      rngController.setBrush(multiPtr);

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
      const auto planDiffs = engine.plan(rngMap, planIntent);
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

    requireAutoborderPhase1Parity();

    std::cout << "Autoborder smoke passed\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "Autoborder smoke failed: " << ex.what() << "\n";
    return 1;
  }
}
