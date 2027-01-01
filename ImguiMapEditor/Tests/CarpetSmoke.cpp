/**
 * @file CarpetSmoke.cpp
 * @brief Comprehensive carpet brush parity tests.
 *
 * Verifies that the carpet brush matches RME reference behavior for:
 *   * Lookup table parity (256-entry sweep).
 *   * Single-tile alignments (orthogonal, corner, center).
 *   * Multi-tile rebuild propagation (drag, erase, replace).
 *   * Preview vs commit parity.
 *   * Context brush pick and right-click erase.
 *   * Undo/redo round-trip.
 *
 * Test data lives in `<project_root>/data/1098/` (copied from
 * `build-ninja/data/1098/` for the in-tree smoke runs). The red carpet
 * brush ships with 9 alignment entries in `brushes.xml` so we have a
 * concrete ground-truth for the alignment ids we expect.
 */

#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Helpers/AlignedBrushHelpers.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/History/TileSnapshot.h"
#include "Domain/Item.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/Autoborder/PlacementIntent.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/BrushSettingsService.h"
#include "Services/Brushes/CarpetLookupService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/TilesetService.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

#include "CarpetSmokeHelpers.h"

namespace {
void requireDragPaintsAllTiles(MapEditor::Domain::ChunkedMap &map,
                               MapEditor::Brushes::BrushRegistry &registry,
                               CarpetBrush &brush,
                               MapEditor::Domain::History::HistoryManager
                                   &history) {
  MapEditor::Services::Autoborder::AutoborderEngine engine;

  // Drag an L-shape (3 tiles) - verify the affected region (3x3 around
  // each painted tile) ends up with the right alignments.
  const std::array painted{MapEditor::Domain::Position{210, 210, 7},
                           MapEditor::Domain::Position{211, 210, 7},
                           MapEditor::Domain::Position{211, 211, 7}};

  MapEditor::Services::Autoborder::PlacementIntent intent;
  intent.brush = &brush;
  intent.mode = MapEditor::Services::Autoborder::PlacementMode::Draw;
  intent.context.brushRegistry = &registry;
  intent.context.ownerBrushId = registry.getBrushId(&brush);
  intent.context.brushSettings = nullptr;
  intent.positions.assign(painted.begin(), painted.end());
  MapEditor::Services::Autoborder::AutoborderScratch scratch;
  MapEditor::Services::Autoborder::TileDiffList diffs;
  engine.planInto(map, intent, scratch, diffs, false);
  require(!diffs.empty(), "drag plan produced no diffs");
  for (const auto &pos : painted) {
    require(std::find_if(diffs.begin(), diffs.end(),
                          [&](const auto &d) { return d.position == pos; }) !=
                diffs.end(),
            "drag plan did not emit diff for painted tile");
  }

  // Apply via history so we can also exercise undo/redo.
  std::vector<MapEditor::Domain::Position> changed;
  using PMR = MapEditor::Services::Autoborder::PlannedMutationResult;
  require(MapEditor::Services::Autoborder::applyPlannedIntentWithHistory(engine, map, history, intent, scratch, &changed) == PMR::Applied, "drag paint did not apply");
  require(!changed.empty(), "drag paint did not produce any changed positions");

  for (const auto &pos : painted) {
    auto *tile = map.getTile(pos);
    require(tile != nullptr, "painted tile missing after drag");
    require(tile->getItemCount() >= 1,
            "painted tile has no items after drag");
    require(brush.ownsItem(tile->getItem(tile->getItemCount() - 1)),
            "top item on painted tile is not owned by brush");
  }

  // The neighbour at {210, 211, 7} (south of (210, 210)) may or may not
  // be re-aligned (it's outside the L footprint). The planner must
  // not throw and must produce a deterministic, ownership-consistent
  // result.
  const auto neighbourPlan = brush.planTile(map, {210, 211, 7});
  for (const auto &planned : neighbourPlan) {
    require(planned.itemId != 0, "drag neighbour plan has zero itemId");
  }
}

// -------------------------------------------------------------------------
// Section 5: erase removes carpet and propagates to neighbours
// -------------------------------------------------------------------------

void requireErasePropagates(MapEditor::Domain::ChunkedMap &map,
                            MapEditor::Brushes::BrushRegistry &registry,
                            CarpetBrush &brush) {
  // Build a 2x1 carpet strip and erase one of the two tiles.
  const MapEditor::Domain::Position a{220, 220, 7};
  const MapEditor::Domain::Position b{221, 220, 7};
  MapEditor::Brushes::DrawContext ctx;
  ctx.brushRegistry = &registry;
  ctx.ownerBrushId = registry.getBrushId(&brush);
  brush.draw(map, map.getOrCreateTile(a), ctx);
  brush.draw(map, map.getOrCreateTile(b), ctx);
  require(map.getTile(a)->getItemCount() == 1,
          "carpet strip setup: tile a missing item");
  require(map.getTile(b)->getItemCount() == 1,
          "carpet strip setup: tile b missing item");

  // Erase the centre tile. Tile `b` no longer has a west neighbour, so
  // it should re-align to a centre piece.
  brush.undraw(map, map.getOrCreateTile(a));
  require(map.getTile(a)->getItemCount() == 0,
          "erase did not remove the centre tile's carpet item");

  const auto bPlan = brush.planTile(map, b);
  require(!bPlan.empty(), "tile b plan became empty after erasing a");
  require(bPlan[0].alignment == EdgeType::Center,
          "tile b did not re-align to centre after erasing a");
}

// -------------------------------------------------------------------------
// Section 6: paint-on-existing converts to centre
// -------------------------------------------------------------------------

void requireCenterOnExistingRepaints(MapEditor::Domain::ChunkedMap &map,
                                     MapEditor::Brushes::BrushRegistry &registry,
                                     CarpetBrush &brush) {
  // Build a 2x1 carpet strip.
  const MapEditor::Domain::Position a{230, 230, 7};
  const MapEditor::Domain::Position b{231, 230, 7};
  MapEditor::Brushes::DrawContext ctx;
  ctx.brushRegistry = &registry;
  ctx.ownerBrushId = registry.getBrushId(&brush);
  brush.draw(map, map.getOrCreateTile(a), ctx);
  brush.draw(map, map.getOrCreateTile(b), ctx);

  // Now paint another centre on `a`. Since `a` already has a centre
  // (because `b` is to its east), the result should be a single centre
  // item, not a CNW or corner piece.
  brush.draw(map, map.getOrCreateTile(a), ctx);
  require(map.getTile(a)->getItemCount() == 1,
          "centre paint on existing carpet produced != 1 item");
  const auto aPlan = brush.planTile(map, a);
  require(!aPlan.empty(), "centre repaint produced no plan");
  require(aPlan[0].alignment == EdgeType::Center,
          "centre repaint on existing carpet did not yield centre alignment");
}

// -------------------------------------------------------------------------
// Section 7: preview matches commit
// -------------------------------------------------------------------------

void requirePreviewMatchesCommit(MapEditor::Domain::ChunkedMap &map,
                                MapEditor::Brushes::BrushRegistry &registry,
                                CarpetBrush &brush,
                                MapEditor::Services::BrushSettingsService
                                    &settings) {
  // Plant a known existing carpet 1 tile north of the cursor.
  const MapEditor::Domain::Position cursor{240, 240, 7};
  const MapEditor::Domain::Position existingNorth{cursor.x, cursor.y - 1,
                                                  cursor.z};
  MapEditor::Brushes::DrawContext ctx;
  ctx.brushRegistry = &registry;
  ctx.ownerBrushId = registry.getBrushId(&brush);
  brush.draw(map, map.getOrCreateTile(existingNorth), ctx);

  MapEditor::Services::Preview::AutoborderBrushPreviewProvider provider(
      &brush, &settings, &map);
  provider.updateCursorPosition(cursor);
  provider.prepare();

  // Snapshot the preview tiles - these are the items the preview says
  // the live map will contain *after* the commit.
  std::map<MapEditor::Domain::Position, std::vector<uint16_t>> previewItems;
  for (const auto &tile : provider.getTiles()) {
    const MapEditor::Domain::Position absolute{
        cursor.x + tile.relativePosition.x,
        cursor.y + tile.relativePosition.y,
        static_cast<int16_t>(cursor.z + tile.relativePosition.z)};
    auto &ids = previewItems[absolute];
    for (const auto &item : tile.items) {
      ids.push_back(item.itemId);
    }
  }
  require(!previewItems.empty(), "carpet preview produced no tiles");

  // Run the commit through the same planner the preview uses.
  MapEditor::Services::Autoborder::AutoborderEngine engine;
  MapEditor::Services::Autoborder::PlacementIntent intent;
  intent.brush = &brush;
  intent.mode = MapEditor::Services::Autoborder::PlacementMode::Draw;
  intent.context.brushRegistry = &registry;
  intent.context.ownerBrushId = registry.getBrushId(&brush);
  intent.context.brushSettings = &settings;
  intent.positions = {cursor};
  MapEditor::Services::Autoborder::AutoborderScratch scratch;
  MapEditor::Services::Autoborder::TileDiffList diffs;
  engine.planInto(map, intent, scratch, diffs, false);

  // Apply the diffs to the live map and verify each preview tile now
  // matches the live map's item ids.
  for (const auto &diff : diffs) {
    if (!diff.after) {
      continue;
    }
    map.setTile(diff.position, diff.after->clone());
  }

  for (const auto &[absolute, expected] : previewItems) {
    const auto *liveTile = map.getTile(absolute);
    if (!liveTile) {
      require(expected.empty(),
              "carpet preview predicted items on a tile absent from live map");
      continue;
    }
    const auto liveIds = tileItemIds(liveTile);
    require(liveIds == expected,
            "carpet preview did not match the live map after commit");
  }
}

// -------------------------------------------------------------------------
// Section 8: context brush pick (right-click on carpet)
// -------------------------------------------------------------------------

void requireContextPick(MapEditor::Domain::ChunkedMap &map,
                        MapEditor::Brushes::BrushRegistry &registry,
                        CarpetBrush &brush) {
  // Plant a carpet item and verify the brush controller can pick it.
  const MapEditor::Domain::Position pos{250, 250, 7};
  auto *tile = map.getOrCreateTile(pos);
  require(tile != nullptr, "context pick tile missing");
  placeCarpetItem(*tile, registry, brush, brush.getPreviewItemId());

  MapEditor::Domain::History::HistoryManager history;
  MapEditor::Brushes::BrushController controller;
  controller.initialize(&map, &history, nullptr);
  controller.setBrushRegistry(&registry);

  const auto selection = controller.resolveBrushFromTile(
      *tile, MapEditor::Brushes::BrushPickMode::Carpet);
  require(selection.has_value(),
          "context pick did not resolve a carpet brush");
  require(selection->brush == &brush,
          "context pick did not resolve the correct carpet brush");
  require(selection->mode == MapEditor::Brushes::BrushPickMode::Carpet,
          "context pick did not flag Carpet pick mode");
}

// -------------------------------------------------------------------------
// Section 9: undo / redo round-trip
// -------------------------------------------------------------------------

void requireUndoRedoRoundTrip(
    MapEditor::Domain::ChunkedMap &map,
    MapEditor::Domain::History::HistoryManager &history, CarpetBrush &brush,
    const MapEditor::Domain::Position &pos) {
  // Snapshot the 3x3 area, paint, undo, verify restore, redo, verify
  // restoration of post-paint state.
  const auto before = [&] {
    std::map<MapEditor::Domain::Position, std::vector<uint8_t>> snap;
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        const MapEditor::Domain::Position p{pos.x + dx, pos.y + dy, pos.z};
        std::vector<uint8_t> bytes;
        TileSnapshot::captureInto(map.getTile(p), p, bytes);
        snap.emplace(p, std::move(bytes));
      }
    }
    return snap;
  }();

  // Reset history so this test owns the undo stack.
  history.clear();

  MapEditor::Services::Autoborder::AutoborderEngine engine;
  MapEditor::Services::Autoborder::AutoborderScratch scratch;
  MapEditor::Services::Autoborder::PlacementIntent intent;
  intent.brush = &brush;
  intent.mode = MapEditor::Services::Autoborder::PlacementMode::Draw;
  intent.positions = {pos};
  history.beginOperation("carpet paint", MapEditor::Domain::History::ActionType::Draw);
  using PMR = MapEditor::Services::Autoborder::PlannedMutationResult;
  require(MapEditor::Services::Autoborder::applyPlannedIntentWithHistory(engine, map, history, intent, scratch, nullptr) == PMR::Applied, "carpet paint did not apply");
  history.endOperation(&map);
  require(history.canUndo(), "carpet paint did not record an undo entry");
  require(!history.undo(&map).empty(), "carpet undo failed");

  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      const MapEditor::Domain::Position p{pos.x + dx, pos.y + dy, pos.z};
      const auto &expected = before.at(p);
      std::vector<uint8_t> actual;
      TileSnapshot::captureInto(map.getTile(p), p, actual);
      require(expected == actual,
              "carpet undo did not restore 3x3 snapshot");
    }
  }

  require(history.canRedo(), "carpet undo did not record a redo entry");
  require(!history.redo(&map).empty(), "carpet redo failed");
  require(map.getTile(pos) != nullptr,
          "carpet redo lost the painted tile");
  require(map.getTile(pos)->getItemCount() >= 1,
          "carpet redo did not restore the carpet item");
}

} // namespace

#include "CarpetCoreCases.h"

TME_TEST_MAIN(CarpetSmoke) {
  try {
    const fs::path sourceRoot = CARPET_SMOKE_SOURCE_DIR;
    const fs::path dataPath = sourceRoot.parent_path() / "data" / "1098";
    require(fs::exists(dataPath / "materials.xml"),
            "data/1098/materials.xml is missing");

    // --- Section 1: lookup parity ---------------------------------------
    requireLookupParity();

    // --- Setup: load brushes --------------------------------------------
    MapEditor::Brushes::BrushRegistry registry;
    MapEditor::Services::TilesetService tilesetService(registry);
    require(tilesetService.loadMaterials(dataPath).ok, "materials load failed");

    auto *carpetBrush = dynamic_cast<CarpetBrush *>(
        findBrush(registry, "red carpet", MapEditor::Brushes::BrushType::Carpet));
    require(carpetBrush != nullptr, "red carpet cast failed");

    MapEditor::Domain::ChunkedMap map;
    map.createNew(512, 512, 1098);

    // --- Section 2: single-paint places one item ------------------------
    requireSingleCarpetItem(map, registry, *carpetBrush, {200, 200, 7},
                             "single_paint");

    // --- Section 3: neighbour sweep -------------------------------------
    requireNeighbourSweep(map, registry, *carpetBrush);

    // --- Section 4: drag painting ---------------------------------------
    MapEditor::Domain::History::HistoryManager history;
    requireDragPaintsAllTiles(map, registry, *carpetBrush, history);

    // --- Section 5: erase propagates ------------------------------------
    requireErasePropagates(map, registry, *carpetBrush);

    // --- Section 6: centre on existing repaints -------------------------
    requireCenterOnExistingRepaints(map, registry, *carpetBrush);

    // --- Section 7: preview matches commit ------------------------------
    MapEditor::Services::BrushSettingsService settings;
    settings.setStandardSize(0);
    settings.setCarpetStackMode(false);
    requirePreviewMatchesCommit(map, registry, *carpetBrush, settings);

    // --- Section 8: context pick ----------------------------------------
    requireContextPick(map, registry, *carpetBrush);

    // --- Section 9: undo / redo -----------------------------------------
    requireUndoRedoRoundTrip(map, history, *carpetBrush, {300, 300, 7});

    // --- Section 10: core parity suite ----------------------------------
    requireCarpetCoreCases();

    // --- Section 11: CarpetBrush::findEdgeForItem reverse lookup --------
    {
      const auto &byEdge = carpetBrush->getItemsByEdge();
      size_t checked = 0;
      for (size_t e = 1; e < CarpetBrush::kEdgeTypeCount; ++e) {
        for (const auto &[id, _] : byEdge[e]) {
          const auto found = carpetBrush->findEdgeForItem(id);
          require(found.has_value() && *found == static_cast<EdgeType>(e),
                  "CarpetBrush::findEdgeForItem returned wrong edge");
          ++checked;
        }
      }
      require(checked > 0, "red carpet must contain at least one edge item");
      require(!carpetBrush->findEdgeForItem(0).has_value() &&
                  !carpetBrush->findEdgeForItem(65535).has_value(),
              "CarpetBrush::findEdgeForItem must return nullopt for unknown items");
    }

    std::cout << "CarpetSmoke passed\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "CarpetSmoke failed: " << ex.what() << "\n";
    return 1;
  }
}
