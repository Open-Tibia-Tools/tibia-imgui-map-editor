#pragma once

#include "AlignedBrushTestFixtures.h"
#include "BorderBrushTestsMore.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushPickTypes.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Brushes/Core/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"
#include "Services/Autoborder/PlacementIntent.h"
#include "Services/Autoborder/TileDiff.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/Selection/SelectionActions.h"
#include <cstdint>
#include <iostream>
#include <memory>
#include <vector>

namespace BorderBrushTestUtil {

inline void testHollowInteriorSquaresAndCircle() {
  BorderTestEnv env;
  auto &reg = env.bs.getRegistry();
  auto &settings = env.bs.getSettingsService();
  settings.setAutoBorder(true);
  settings.setBorderBrushInvertEdges(false);
  settings.resetExperimentalAutoborder();

  Services::Autoborder::AutoborderEngine engine;

  // 1) 3x3 square: hollow center (10,10), exact perimeter, preview == commit, undo clean.
  {
    ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
    settings.setExactBrushSize(true);
    settings.setBrushSizeAxes(3, 3);
    const Position center{10, 10, 7};
    const auto footprint = settings.getBrushPositions(center, false);
    require(footprint.size() == 9, "Expected 3x3 footprint");

    Services::Preview::AutoborderBrushPreviewProvider preview(
        env.border1, &settings, &map, &reg, &env.cd);
    preview.updateCursorPosition(center);
    const auto predicted = captureAbsPreview(preview, center);
    require(!predicted.contains(center) && predicted.size() == 8,
            "3x3 BorderBrush preview must omit hollow center and emit 8 perimeter tiles");

    Domain::History::HistoryManager history;
    applyPlannedWithHistory(engine, map, history, env, env.border1, Mode::Draw,
                            footprint, "Border 3x3");

    requirePreviewEqLive(map, predicted,
                         "3x3 hollow BorderBrush preview must match commit 1:1");
    require(map.getTile(center)->getItemCount() == 0,
            "3x3 BorderBrush center (10,10) must be hollow (0 border items)");
    require(tileHasServerId(map.getTile({9, 9, 7}), BorderTestEnv::kGrassBorder.cse) &&
                tileHasServerId(map.getTile({10, 9, 7}), BorderTestEnv::kGrassBorder.s) &&
                tileHasServerId(map.getTile({11, 9, 7}), BorderTestEnv::kGrassBorder.csw) &&
                tileHasServerId(map.getTile({9, 10, 7}), BorderTestEnv::kGrassBorder.e) &&
                tileHasServerId(map.getTile({11, 10, 7}), BorderTestEnv::kGrassBorder.w) &&
                tileHasServerId(map.getTile({9, 11, 7}), BorderTestEnv::kGrassBorder.cne) &&
                tileHasServerId(map.getTile({10, 11, 7}), BorderTestEnv::kGrassBorder.n) &&
                tileHasServerId(map.getTile({11, 11, 7}), BorderTestEnv::kGrassBorder.cnw),
            "3x3 BorderBrush perimeter edges must align cleanly around hollow center");

    require(!history.undo(&map).empty(), "Undo of 3x3 BorderBrush must succeed");
    for (const auto &p : footprint) {
      require(map.getTile(p)->getItemCount() == 0, "Undo must restore empty dirt tiles");
    }
  }

  // 2) 5x5 square (all 9 interior tiles hollow) & 3x3 circle '+' (missingDiag==4 hollow).
  {
    ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
    Domain::History::HistoryManager history;
    settings.setExactBrushSize(true);
    settings.setBrushSizeAxes(5, 5);
    applyPlannedWithHistory(engine, map, history, env, env.border1, Mode::Draw,
                            settings.getBrushPositions({10, 10, 7}, false),
                            "Border 5x5");
    for (int y = 8; y <= 12; ++y) {
      for (int x = 8; x <= 12; ++x) {
        const bool isInterior = (x >= 9 && x <= 11 && y >= 9 && y <= 11);
        const size_t cnt = map.getTile({x, y, 7})->getItemCount();
        require(isInterior ? (cnt == 0) : (cnt == 1),
                "5x5 BorderBrush must leave all 9 interior tiles hollow and 16 perimeter tiles filled");
      }
    }

    ChunkedMap circleMap = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
    applyPlannedWithHistory(
        engine, circleMap, history, env, env.border1, Mode::Draw,
        {{10, 9, 7}, {9, 10, 7}, {10, 10, 7}, {11, 10, 7}, {10, 11, 7}},
        "Border +");
    require(circleMap.getTile({10, 10, 7})->getItemCount() == 0,
            "3x3 circle '+' center (missingDiag==4) must be hollow");
    require(tileHasServerId(circleMap.getTile({10, 9, 7}), BorderTestEnv::kGrassBorder.s) &&
                tileHasServerId(circleMap.getTile({9, 10, 7}), BorderTestEnv::kGrassBorder.e) &&
                tileHasServerId(circleMap.getTile({11, 10, 7}), BorderTestEnv::kGrassBorder.w) &&
                tileHasServerId(circleMap.getTile({10, 11, 7}), BorderTestEnv::kGrassBorder.n),
            "3x3 circle '+' arms must align to S/E/W/N");
  }
}

inline void testHollowInteriorDragAltAndDirectDraw() {
  BorderTestEnv env;
  auto &reg = env.bs.getRegistry();
  auto &settings = env.bs.getSettingsService();
  settings.setAutoBorder(true);
  settings.setBorderBrushInvertEdges(false);
  settings.resetExperimentalAutoborder();
  Services::Autoborder::AutoborderEngine engine;

  // 1) Multi-step drag via BrushController (horizontal + bend): zero interior bars, inner diagonal preserved.
  {
    ChunkedMap map;
    map.createNew(32, 32, 1098);
    Domain::History::HistoryManager history;
    BrushController ctrl;
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.initialize(&map, &history, &env.cd);

    settings.setAutoBorder(true);
    settings.setExactBrushSize(true);
    settings.setBrushSizeAxes(3, 3);
    ::TestHarness::setTestBrush(ctrl, env.border1);
    ctrl.beginStroke(0u, false);
    for (Position p : {Position{10, 10, 7}, Position{11, 10, 7},
                       Position{12, 10, 7}, Position{13, 10, 7},
                       Position{13, 11, 7}}) {
      ctrl.continueStroke(p);
    }
    require(ctrl.endStroke(), "Multi-step 3x3 BorderBrush drag must commit");

    for (Position hollowPos : {Position{10, 10, 7}, Position{11, 10, 7},
                               Position{12, 10, 7}, Position{13, 10, 7},
                               Position{13, 11, 7}}) {
      const Tile *t = map.getTile(hollowPos);
      require(t == nullptr || t->getItemCount() == 0,
              "Multi-step 3x3 drag must carve all interior tiles hollow with no residual bars");
    }
    require(tileHasServerId(map.getTile({12, 11, 7}), BorderTestEnv::kGrassBorder.dne),
            "Inner concave corner (12,11) (missingDiag==1) must emit EdgeType::DNE, not hollow");
    require(tileHasServerId(map.getTile({9, 10, 7}), BorderTestEnv::kGrassBorder.e) &&
                tileHasServerId(map.getTile({14, 10, 7}), BorderTestEnv::kGrassBorder.w) &&
                tileHasServerId(map.getTile({14, 11, 7}), BorderTestEnv::kGrassBorder.w) &&
                tileHasServerId(map.getTile({11, 9, 7}), BorderTestEnv::kGrassBorder.s) &&
                tileHasServerId(map.getTile({11, 11, 7}), BorderTestEnv::kGrassBorder.n),
            "Multi-step drag perimeter must remain cleanly closed");
  }

  // 2) Alt replace preserves foreign border on hollow interior while stripping perimeter.
  {
    ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
    map.getTile({10, 10, 7})->addItemDirect(makeTyped(
        env.cd, BorderTestEnv::kForeignBorder.s, reg.getBrushId(env.border99)));
    map.getTile({9, 10, 7})->addItemDirect(makeTyped(
        env.cd, BorderTestEnv::kForeignBorder.s, reg.getBrushId(env.border99)));

    settings.setAutoBorder(true);
    settings.setExactBrushSize(true);
    settings.setBrushSizeAxes(3, 3);
    Domain::History::HistoryManager history;
    applyPlannedWithHistory(engine, map, history, env, env.border1, Mode::Draw,
                            settings.getBrushPositions({10, 10, 7}, false),
                            "Border 3x3 Alt", Modifiers::Alt);

    require(tileHasServerId(map.getTile({10, 10, 7}), BorderTestEnv::kForeignBorder.s) &&
                map.getTile({10, 10, 7})->getItemCount() == 1,
            "Alt replace on 3x3 BorderBrush must NOT strip foreign border on hollow center");
    require(!tileHasServerId(map.getTile({9, 10, 7}), BorderTestEnv::kForeignBorder.s) &&
                tileHasServerId(map.getTile({9, 10, 7}), BorderTestEnv::kGrassBorder.e),
            "Alt replace on 3x3 BorderBrush must strip foreign border on perimeter");
  }

  // 3) Isolated 1x1, unbent 1x3 strip, and AutoBorder OFF still place EdgeType::S.
  {
    ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
    Domain::History::HistoryManager history;
    BrushController ctrl;
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.initialize(&map, &history, &env.cd);

    settings.setAutoBorder(true);
    settings.setStandardSize(0);
    ::TestHarness::setTestBrush(ctrl, env.border1);
    require(ctrl.applyBrush({20, 20, 7}, 0u), "1x1 BorderBrush click must apply");
    require(tileHasServerId(map.getTile({20, 20, 7}), BorderTestEnv::kGrassBorder.s),
            "Isolated 1x1 BorderBrush click must still place EdgeType::S");

    applyPlannedWithHistory(engine, map, history, env, env.border1, Mode::Draw,
                            {{20, 22, 7}, {21, 22, 7}, {22, 22, 7}},
                            "Unbent strip");
    for (int x = 20; x <= 22; ++x) {
      require(tileHasServerId(map.getTile({x, 22, 7}), BorderTestEnv::kGrassBorder.s),
              "Unbent 1x3 BorderBrush strip must keep fallback EdgeType::S (never hollow)");
    }

    settings.setAutoBorder(false);
    settings.setExactBrushSize(true);
    settings.setBrushSizeAxes(3, 3);
    ctrl.beginStroke(0u, false);
    ctrl.continueStroke({21, 25, 7});
    require(ctrl.endStroke(), "AutoBorder OFF 3x3 BorderBrush must apply");
    for (int y = 24; y <= 26; ++y) {
      for (int x = 20; x <= 22; ++x) {
        require(tileHasServerId(map.getTile({x, y, 7}), BorderTestEnv::kGrassBorder.s),
                "AutoBorder OFF must stamp EdgeType::S on every tile including center");
      }
    }
  }
}

inline void testHollowInteriorOneByOnePreviewAndFeathering() {
  BorderTestEnv env;
  auto &reg = env.bs.getRegistry();
  auto &settings = env.bs.getSettingsService();
  settings.setBorderBrushInvertEdges(false);
  Services::Autoborder::AutoborderEngine engine;

  // 0) ChunkedMap move construction & assignment rebind both flat and overflow chunks.
  {
    ChunkedMap src;
    src.createNew(32, 32, 1098);
    (void)src.getOrCreateTile({5, 5, 7});
    (void)src.getOrCreateTile({-10, -10, 7});

    ChunkedMap movedCtor(std::move(src));
    require(src.getTile({5, 5, 7}) == nullptr &&
                src.getTile({-10, -10, 7}) == nullptr,
            "Moved-from ChunkedMap must report null for flat and overflow tiles");
    const uint64_t overflowVerCtor = movedCtor.getFloorOverflowContentVersion(7);
    Tile *movedCtorTile = movedCtor.getTile({-10, -10, 7});
    require(movedCtorTile != nullptr,
            "Move-constructed ChunkedMap must preserve overflow tile");
    movedCtorTile->emplaceGround(
        BorderTestEnv::kDirt,
        env.cd.getItemTypeByServerId(BorderTestEnv::kDirt));
    require(movedCtor.getFloorOverflowContentVersion(7) > overflowVerCtor,
            "Move-constructed ChunkedMap must rebind overflow Chunk::parent_floor_");

    ChunkedMap movedAssign;
    movedAssign = std::move(movedCtor);
    require(movedCtor.getTile({-10, -10, 7}) == nullptr,
            "Move-assigned source ChunkedMap must report null for overflow tiles");
    const uint64_t overflowVerAssign =
        movedAssign.getFloorOverflowContentVersion(7);
    Tile *movedAssignTile = movedAssign.getTile({-10, -10, 7});
    require(movedAssignTile != nullptr,
            "Move-assigned ChunkedMap must preserve overflow tile");
    movedAssignTile->emplaceGround(
        BorderTestEnv::kGrass,
        env.cd.getItemTypeByServerId(BorderTestEnv::kGrass));
    require(movedAssign.getFloorOverflowContentVersion(7) > overflowVerAssign,
            "Move-assigned ChunkedMap must rebind overflow Chunk::parent_floor_");
  }

  // 1) 1x1 hover over already-surrounded hollow center (empty & pre-existing own border, dirt & void) + direct draw() Alt safety.
  for (bool onVoid : {false, true}) {
    ChunkedMap map;
    if (onVoid) {
      map.createNew(32, 32, 1098);
    } else {
      map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
    }

    settings.setAutoBorder(true);
    settings.setExactBrushSize(true);
    settings.setBrushSizeAxes(3, 3);
    const Position center{10, 10, 7};
    const uint64_t floorVerBefore = map.getFloorContentVersion(7);
    applyPlanned(engine, map, reg, &env.cd, &settings, env.border1, Mode::Draw,
                 settings.getBrushPositions(center, false));
    if (!onVoid) {
      require(map.getFloorContentVersion(7) > floorVerBefore,
              "Moved ChunkedMap must rebind Chunk::parent_floor_ to destination floor");
    }
    require(map.getTile(center) == nullptr ||
                map.getTile(center)->getItemCount() == 0,
            "3x3 ring setup must leave center hollow");

    settings.setStandardSize(0);
    Services::Preview::AutoborderBrushPreviewProvider preview(
        env.border1, &settings, &map, &reg, &env.cd);
    preview.updateCursorPosition(center);
    preview.prepare();
    require(preview.getTiles().empty(),
            "1x1 BorderBrush hover over empty hollow center must NOT render phantom EdgeType::S");

    map.getOrCreateTile(center)->addItemDirect(makeTyped(
        env.cd, BorderTestEnv::kGrassBorder.s, reg.getBrushId(env.border1)));
    preview.invalidate();
    preview.updateCursorPosition(center);
    preview.prepare();
    const auto &erasePreviewTiles = preview.getTiles();
    require(erasePreviewTiles.size() == 1 &&
                erasePreviewTiles.front().replace_map_hooks,
            "1x1 hover over pre-existing own border in hollow center must preview replacement");
    for (const auto &it : erasePreviewTiles.front().items) {
      require(it.itemId != BorderTestEnv::kGrassBorder.s,
              "1x1 hover over pre-existing own border in hollow center must NOT emit phantom EdgeType::S");
    }
    if (onVoid) {
      require(erasePreviewTiles.front().items.empty() &&
                  erasePreviewTiles.front().is_erase_preview,
              "Void hollow center erasure preview must mark erase preview with empty items");
    }

    applyPlanned(engine, map, reg, &env.cd, &settings, env.border1, Mode::Draw,
                 {center});
    require(map.getTile(center) == nullptr ||
                map.getTile(center)->getItemCount() == 0,
            "BorderResolver must erase pre-existing own border on hollow interior position");

    if (!onVoid) {
      Tile *cTile = map.getTile(center);
      cTile->addItemDirect(makeTyped(env.cd, BorderTestEnv::kForeignBorder.s,
                                     reg.getBrushId(env.border99)));
      cTile->addItemDirect(makeTyped(env.cd, BorderTestEnv::kGrassBorder.s,
                                     reg.getBrushId(env.border1)));
      DrawContext directCtx;
      directCtx.brushSettings = &settings;
      directCtx.brushRegistry = &reg;
      directCtx.clientData = &env.cd;
      directCtx.modifiers = Modifiers::Alt;
      env.border1->draw(map, cTile, directCtx);
      require(tileHasServerId(cTile, BorderTestEnv::kForeignBorder.s) &&
                  !tileHasServerId(cTile, BorderTestEnv::kGrassBorder.s),
              "Direct BorderBrush::draw() with Alt on hollow center must erase own border and preserve foreign border");
    }
  }

  // 2) Multi-step Smart-Auto feathering drag via BrushController carves deep interior hollow.
  {
    ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
    Domain::History::HistoryManager history;
    BrushController ctrl;
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.initialize(&map, &history, &env.cd);

    settings.setAutoBorder(true);
    settings.setExactBrushSize(true);
    settings.setBrushSizeAxes(5, 5);
    settings.updateExperimentalAutoborder([](auto &exp) {
      exp.resetToStrictRmeParity();
      exp.setEdgeFeatheringEnabled(true);
      exp.edge_feathering_strength = 0.55f;
      exp.edge_feathering_scale = 2;
    });

    ::TestHarness::setTestBrush(ctrl, env.border1);
    ctrl.beginStroke(0u, false);
    ctrl.continueStroke({10, 10, 7});
    ctrl.continueStroke({11, 10, 7});
    ctrl.continueStroke({12, 10, 7});
    require(ctrl.endStroke(),
            "Multi-step Smart-Auto feathered BorderBrush drag must commit");

    size_t perimeterCount = 0;
    for (int y = 6; y <= 14; ++y) {
      for (int x = 6; x <= 16; ++x) {
        if (const Tile *t = map.getTile({x, y, 7}); t && t->getItemCount() > 0) {
          ++perimeterCount;
        }
      }
    }
    require(perimeterCount > 0,
            "Smart-Auto feathered drag must place perimeter border items");
    for (Position corePos : {Position{10, 10, 7}, Position{11, 10, 7},
                             Position{12, 10, 7}}) {
      require(map.getTile(corePos)->getItemCount() == 0,
              "Smart-Auto feathered multi-step BorderBrush drag must carve deep interior core hollow");
    }
    settings.resetExperimentalAutoborder();
  }

  std::cout << "[PASS] BorderBrush hollow interior (squares, circle, drag, Alt, 1x1 & feathering)\n";
}

inline void testSimultaneousBorderBrushHollowRebuild() {
  BorderTestEnv env;
  auto &reg = env.bs.getRegistry();
  auto &settings = env.bs.getSettingsService();
  settings.setAutoBorder(true);
  settings.setBorderBrushInvertEdges(false);
  settings.resetExperimentalAutoborder();
  Services::Autoborder::AutoborderEngine engine;

  // 1) SelectionActions::borderizeTiles on a 4x3 solid BorderBrush block must hollow BOTH
  //    adjacent interior tiles (10,10) & (11,10) simultaneously (sequential leaves (11,10) as a bar).
  {
    ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
    std::vector<Position> block4x3;
    for (int y = 9; y <= 11; ++y) {
      for (int x = 9; x <= 12; ++x) {
        const Position p{x, y, 7};
        block4x3.push_back(p);
        map.getTile(p)->addItemDirect(makeTyped(
            env.cd, BorderTestEnv::kGrassBorder.s, reg.getBrushId(env.border1)));
      }
    }

    Services::Selection::SelectionActions::borderizeTiles(
        map, env.bs, block4x3, nullptr,
        {.expand_neighbors = false,
         .align_structures = true,
         .borderize_ground = false});

    require(map.getTile({10, 10, 7})->getItemCount() == 0 &&
                map.getTile({11, 10, 7})->getItemCount() == 0,
            "SelectionActions::borderizeTiles must hollow both adjacent interior tiles simultaneously");
    require(tileHasServerId(map.getTile({9, 9, 7}), BorderTestEnv::kGrassBorder.cse) &&
                tileHasServerId(map.getTile({12, 9, 7}), BorderTestEnv::kGrassBorder.csw) &&
                tileHasServerId(map.getTile({9, 10, 7}), BorderTestEnv::kGrassBorder.e) &&
                tileHasServerId(map.getTile({12, 10, 7}), BorderTestEnv::kGrassBorder.w) &&
                tileHasServerId(map.getTile({9, 11, 7}), BorderTestEnv::kGrassBorder.cne) &&
                tileHasServerId(map.getTile({12, 11, 7}), BorderTestEnv::kGrassBorder.cnw),
            "SelectionActions::borderizeTiles must keep 4x3 perimeter cleanly aligned");
  }

  // 10-tile inner-corner shape where (11,11) misses only NW=(10,10) (holds DSE).
  // Removing NE=(12,10) flips (11,11) to hollow (missingDiag==2); simultaneous rebuild keeps
  // (12,11) as EdgeType::S whereas sequential mid-pass erasure corrupts (12,11) to EdgeType::CSE.
  const std::vector<Position> innerCornerShape{
      {11, 10, 7}, {12, 10, 7}, {13, 10, 7}, {10, 11, 7}, {11, 11, 7},
      {12, 11, 7}, {13, 11, 7}, {10, 12, 7}, {11, 12, 7}, {12, 12, 7}};

  // 2) EraserResolver simultaneous BorderBrush rebuild.
  {
    ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
    Domain::History::HistoryManager history;
    applyPlannedWithHistory(engine, map, history, env, env.border1, Mode::Draw,
                            innerCornerShape, "Inner corner setup");
    require(tileHasServerId(map.getTile({11, 11, 7}), BorderTestEnv::kGrassBorder.dse),
            "Expected inner corner (11,11) to start as DSE before erase");

    EraserBrush eraser;
    applyPlannedWithHistory(engine, map, history, env, &eraser, Mode::Draw,
                            {{12, 10, 7}}, "Erase NE diagonal", 0u,
                            Domain::History::ActionType::Other);
    require(map.getTile({12, 10, 7})->getItemCount() == 0 &&
                map.getTile({11, 11, 7})->getItemCount() == 0,
            "EraserResolver must erase (12,10) and hollow newly 2-missing-diag interior (11,11)");
    require(tileHasServerId(map.getTile({12, 11, 7}), BorderTestEnv::kGrassBorder.s),
            "EraserResolver simultaneous rebuild must keep (12,11) aligned to S (not corrupted CSE)");
  }

  // 3) DualGridBorderPlanner Alt-replace simultaneous foreign BorderBrush rebuild.
  {
    ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
    Domain::History::HistoryManager history;
    applyPlannedWithHistory(engine, map, history, env, env.border99, Mode::Draw,
                            innerCornerShape, "Foreign inner corner setup");
    require(tileHasServerId(map.getTile({11, 11, 7}), BorderTestEnv::kForeignBorder.dse),
            "Expected foreign inner corner (11,11) to start as DSE before Alt-replace");

    settings.updateExperimentalAutoborder([](auto &exp) {
      exp.resetToStrictRmeParity();
      exp.setBorderArtEnabled(true);
      exp.border_art_edge_style = Brushes::BorderArtEdgeStyle::Clean45;
    });
    const auto &exp = settings.getExperimentalAutoborder();
    DrawContext ctx;
    ctx.brushSettings = &settings;
    ctx.brushRegistry = &reg;
    ctx.clientData = &env.cd;
    ctx.modifiers = Modifiers::Alt;

    // Vertex (13,9) emits CNE at (12,10) and CNW at (13,10), stripping foreign border99 there
    // without touching y>=11, triggering simultaneous foreign-border rebuild of (11,11) & (12,11).
    const std::vector<Position> altVerts{{13, 9, 7}};
    auto diffs = Services::Autoborder::planDualGridBorderBrushArtFromVertices(
        map, *env.border1, altVerts, exp, ctx, 1u, false);
    Services::Autoborder::applyTileDiffs(map, std::move(diffs));
    settings.resetExperimentalAutoborder();

    require(tileHasServerId(map.getTile({12, 10, 7}), BorderTestEnv::kGrassBorder.cne) &&
                !tileHasServerId(map.getTile({12, 10, 7}), BorderTestEnv::kForeignBorder.s),
            "DualGrid Alt-replace must strip foreign border99 on (12,10)");
    require(map.getTile({11, 11, 7})->getItemCount() == 0,
            "DualGrid Alt-replace must hollow foreign (11,11) cleanly");
    require(tileHasServerId(map.getTile({12, 11, 7}), BorderTestEnv::kForeignBorder.s) &&
                tileHasServerId(map.getTile({13, 11, 7}), BorderTestEnv::kForeignBorder.csw),
            "DualGrid Alt-replace simultaneous rebuild must keep (12,11) as S (not corrupted CSE)");
  }

  std::cout << "[PASS] Simultaneous BorderBrush hollow rebuild (SelectionActions, EraserResolver, DualGrid Alt)\n";
}

inline void testPpmGroundBrushResolutionFromBorders() {
  BorderTestEnv env;
  auto &reg = env.bs.getRegistry();
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  Domain::History::HistoryManager history;
  BrushController ctrl;
  ctrl.setBrushRegistry(&reg);
  ctrl.initialize(&map, &history, &env.cd);

  // 1) Single-user border 1 (grass only) & standalone border 99 (none).
  const auto singleUsers = reg.getGroundBrushesUsingBorder(1);
  require(singleUsers.size() == 1 && singleUsers.front() == env.grass,
          "Border 1 must initially resolve to single GroundBrush 'grass'");
  require(reg.getGroundBrushesUsingBorder(99).empty(),
          "Standalone border 99 must return no GroundBrushes");

  Tile *voidSingle = map.getOrCreateTile({5, 5, 7});
  voidSingle->addItemDirect(makeTyped(
      env.cd, BorderTestEnv::kGrassBorder.s, reg.getBrushId(env.border1)));
  const auto singleResolved = ctrl.resolveGroundBrushesFromTile(*voidSingle);
  require(singleResolved.size() == 1 && singleResolved.front() == env.grass,
          "Void tile with BorderBrush(1) must resolve single GroundBrush 'grass'");
  const auto groundPickSingle =
      ctrl.resolveBrushFromTile(*voidSingle, BrushPickMode::Ground);
  require(groundPickSingle.has_value() && groundPickSingle->brush == env.grass,
          "BrushPickMode::Ground on void border tile must resolve 'grass'");

  const auto smartVoid =
      ctrl.resolveBrushFromTile(*voidSingle, BrushPickMode::Smart);
  require(smartVoid.has_value() && smartVoid->brush == env.grass &&
              smartVoid->brush->getType() == BrushType::Ground,
          "Smart Eyedropper on void BorderBrush(1) must resolve GroundBrush grass");

  Tile *voidStandalone = map.getOrCreateTile({4, 5, 7});
  voidStandalone->addItemDirect(makeTyped(
      env.cd, BorderTestEnv::kForeignBorder.s, reg.getBrushId(env.border99)));
  require(ctrl.resolveGroundBrushesFromTile(*voidStandalone).empty(),
          "Void tile with standalone BorderBrush(99) must return no GroundBrushes");
  const auto smartStandaloneVoid =
      ctrl.resolveBrushFromTile(*voidStandalone, BrushPickMode::Smart);
  require(smartStandaloneVoid.has_value() &&
              smartStandaloneVoid->mode == BrushPickMode::Raw,
          "Smart Eyedropper on void standalone BorderBrush(99) must resolve RAW");

  // 2) Add two more GroundBrushes sharing border 1: 'alpha grass' & 'moss' (optional border).
  const BorderBlock grassBlk =
      makeFullBorderBlock(1, BorderTestEnv::kGrassBorder);
  auto alphaG = std::make_unique<GroundBrush>("alpha grass", BorderTestEnv::kGrass, reg);
  alphaG->addGroundItem(BorderTestEnv::kGrass, 10);
  alphaG->addBorderRule({.block = grassBlk, .outer = true, .targetName = "all"});
  GroundBrush *alphaPtr = alphaG.get();
  reg.addBrush(std::move(alphaG));

  auto mossG = std::make_unique<GroundBrush>("moss", BorderTestEnv::kGrass, reg);
  mossG->addGroundItem(BorderTestEnv::kGrass, 10);
  mossG->setOptionalBorder(grassBlk, false);
  GroundBrush *mossPtr = mossG.get();
  reg.addBrush(std::move(mossG));

  const auto multiUsers = reg.getGroundBrushesUsingBorder(1);
  require(multiUsers.size() == 3 && multiUsers[0] == alphaPtr &&
              multiUsers[1] == env.grass && multiUsers[2] == mossPtr,
          "getGroundBrushesUsingBorder must include optional border users sorted case-insensitively");

  const auto voidMulti = ctrl.resolveGroundBrushesFromTile(*voidSingle);
  require(voidMulti.size() == 3 && voidMulti[0] == alphaPtr &&
              voidMulti[1] == env.grass && voidMulti[2] == mossPtr,
          "Void tile with multi-owner BorderBrush(1) must return sorted candidates");

  // 3) Dirt ground + BorderBrush(1): tile's own ground 'dirt' FIRST, then sorted border users.
  Tile *dirtAndBorder = map.getOrCreateTile({6, 5, 7});
  dirtAndBorder->emplaceGround(BorderTestEnv::kDirt,
                               env.cd.getItemTypeByServerId(BorderTestEnv::kDirt));
  dirtAndBorder->addItemDirect(makeTyped(
      env.cd, BorderTestEnv::kGrassBorder.s, reg.getBrushId(env.border1)));
  const auto dirtMulti = ctrl.resolveGroundBrushesFromTile(*dirtAndBorder);
  require(dirtMulti.size() == 4 && dirtMulti[0] == env.dirt &&
              dirtMulti[1] == alphaPtr && dirtMulti[2] == env.grass &&
              dirtMulti[3] == mossPtr,
          "Tile with ground + border must place tile's own ground first followed by sorted border GroundBrushes");
  const auto smartDirt =
      ctrl.resolveBrushFromTile(*dirtAndBorder, BrushPickMode::Smart);
  require(smartDirt.has_value() && smartDirt->brush == env.grass &&
              smartDirt->brush->getType() == BrushType::Ground,
          "Smart Eyedropper on dirt + BorderBrush(1) must resolve GroundBrush grass");

  // 4) Grass ground + BorderBrush(99) -> deduplicated {grass}.
  Tile *grassAndStandalone = map.getOrCreateTile({7, 5, 7});
  grassAndStandalone->emplaceGround(
      BorderTestEnv::kGrass, env.cd.getItemTypeByServerId(BorderTestEnv::kGrass));
  grassAndStandalone->addItemDirect(makeTyped(
      env.cd, BorderTestEnv::kForeignBorder.s, reg.getBrushId(env.border99)));
  const auto grassOnly = ctrl.resolveGroundBrushesFromTile(*grassAndStandalone);
  require(grassOnly.size() == 1 && grassOnly[0] == env.grass,
          "Grass ground + standalone border 99 must return only grass");

  // 5) Colliding (tiny) CarpetBrush item on dirt must NOT inject grass GroundBrushes.
  Tile *dirtAndTiny = map.getOrCreateTile({8, 5, 7});
  dirtAndTiny->emplaceGround(BorderTestEnv::kDirt,
                             env.cd.getItemTypeByServerId(BorderTestEnv::kDirt));
  dirtAndTiny->addItemDirect(makeTyped(
      env.cd, BorderTestEnv::kGrassBorder.e, reg.getBrushId(env.tinyCarpet)));
  const auto tinyResolved = ctrl.resolveGroundBrushesFromTile(*dirtAndTiny);
  require(tinyResolved.size() == 1 && tinyResolved[0] == env.dirt,
          "Explicitly CarpetBrush-owned (tiny) colliding item must not inject border GroundBrushes");

  // 6) Void tile + unowned legacy OTBM border item (5002) -> resolves all 3 GroundBrushes.
  Tile *voidUnowned = map.getOrCreateTile({9, 5, 7});
  voidUnowned->addItemDirect(makeTyped(env.cd, BorderTestEnv::kGrassBorder.e));
  const auto unownedResolved = ctrl.resolveGroundBrushesFromTile(*voidUnowned);
  require(unownedResolved.size() == 3 && unownedResolved[0] == alphaPtr &&
              unownedResolved[1] == env.grass && unownedResolved[2] == mossPtr,
          "Unowned legacy OTBM border item must resolve all matching GroundBrushes");

  std::cout << "[PASS] PPM Select Groundbrush resolution from borders & colliding-carpet safety\n";
}

inline void testPpmGroundBrushPreferredItemPriority() {
  BorderTestEnv env;
  auto &reg = env.bs.getRegistry();
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  Domain::History::HistoryManager history;
  BrushController ctrl;
  ctrl.setBrushRegistry(&reg);
  ctrl.initialize(&map, &history, &env.cd);

  // Register a second GroundBrush ("zebra sand") using border 99 (sorts AFTER "grass").
  const BorderBlock foreignBlk =
      makeFullBorderBlock(99, BorderTestEnv::kForeignBorder);
  auto sandPtr = std::make_unique<GroundBrush>("zebra sand", BorderTestEnv::kDirt, reg);
  sandPtr->addGroundItem(BorderTestEnv::kDirt, 10);
  sandPtr->addBorderRule({.block = foreignBlk, .outer = true, .targetName = "all"});
  GroundBrush *zebraSand = sandPtr.get();
  reg.addBrush(std::move(sandPtr));

  // Void tile with border1 (grass) and border99 (zebra sand).
  Tile *voidTwoBorders = map.getOrCreateTile({12, 5, 7});
  voidTwoBorders->addItemDirect(makeTyped(
      env.cd, BorderTestEnv::kGrassBorder.s, reg.getBrushId(env.border1)));
  voidTwoBorders->addItemDirect(makeTyped(
      env.cd, BorderTestEnv::kForeignBorder.s, reg.getBrushId(env.border99)));
  const Item *firstItem = voidTwoBorders->getItem(0);
  const Item *secondItem = voidTwoBorders->getItem(1);

  // Without preferredItem: alphabetical -> [grass, zebra sand].
  const auto defaultOrder = ctrl.resolveGroundBrushesFromTile(*voidTwoBorders);
  require(defaultOrder.size() == 2 && defaultOrder[0] == env.grass &&
              defaultOrder[1] == zebraSand,
          "Without preferredItem, two borders on void tile must sort alphabetically");

  // With preferredItem = secondItem (border99): zebra sand MUST come first ahead of grass!
  const auto preferredSecond =
      ctrl.resolveGroundBrushesFromTile(*voidTwoBorders, secondItem);
  require(preferredSecond.size() == 2 && preferredSecond[0] == zebraSand &&
              preferredSecond[1] == env.grass,
          "Passing preferredItem for second border must place its GroundBrush ahead of first border");
  const auto groundPickSecond =
      ctrl.resolveBrushFromTile(*voidTwoBorders, BrushPickMode::Ground, secondItem);
  require(groundPickSecond.has_value() && groundPickSecond->brush == zebraSand,
          "BrushPickMode::Ground with preferredItem must select preferred border's GroundBrush");

  // With preferredItem = firstItem (border1): grass comes first, no duplicates.
  const auto preferredFirst =
      ctrl.resolveGroundBrushesFromTile(*voidTwoBorders, firstItem);
  require(preferredFirst.size() == 2 && preferredFirst[0] == env.grass &&
              preferredFirst[1] == zebraSand,
          "Passing preferredItem for first border must preserve [grass, zebra sand] without duplicates");

  std::cout << "[PASS] resolveGroundBrushesFromTile preferredItem priority\n";
}

} // namespace BorderBrushTestUtil
