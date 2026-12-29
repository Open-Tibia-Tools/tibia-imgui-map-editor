#pragma once

#include "AlignedBrushTestFixtures.h"
#include "BorderBrushTestsMore.h"
#include "Brushes/BrushController.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/BorderBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"
#include "Services/Autoborder/PlacementIntent.h"
#include "Services/Autoborder/TileDiff.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/Preview/PreviewService.h"
#include "UI/Helpers/BrushToolOptionsModel.h"
#include <array>
#include <cstdint>
#include <iostream>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace BorderBrushTestUtil {

inline BorderBrush *registerPartialBorder77(BrushRegistry &reg) {
  BorderBlock partialBlk;
  partialBlk.setTemplateId(77);
  partialBlk.addItem(EdgeType::S, 5203, 10);
  reg.registerBorderTemplate(77, partialBlk);
  BorderBrush *partialBorder = reg.getBorderBrush(77);
  require(partialBorder != nullptr, "Expected partial BorderBrush 77");
  return partialBorder;
}

inline void testExperimentalVisibilityAndSmartAutoFeathering() {
  BorderTestEnv env;
  auto &reg = env.bs.getRegistry();
  auto &settings = env.bs.getSettingsService();
  BorderBrush *partialBorder = registerPartialBorder77(reg);

  // 1) BrushToolOptionsModel visibility parity with CarpetBrush
  require(UI::BrushToolOptionsModel::hasExperimentalAutoborderControls(env.border1) &&
              UI::BrushToolOptionsModel::hasExperimentalFeatheringControls(env.border1) &&
              UI::BrushToolOptionsModel::hasExperimentalBorderArtControls(env.border1) &&
              !UI::BrushToolOptionsModel::hasExperimentalGroundOnlyControls(env.border1),
          "Diagonal BorderBrush must expose Experimental Smart-Auto & Raw-Shape (not Ground-only Z)");
  require(UI::BrushToolOptionsModel::hasExperimentalAutoborderControls(partialBorder) &&
              UI::BrushToolOptionsModel::hasExperimentalFeatheringControls(partialBorder) &&
              !UI::BrushToolOptionsModel::hasExperimentalBorderArtControls(partialBorder),
          "Partial BorderBrush without 4 diagonals must expose Smart-Auto only, not Raw-Shape");
  require(Services::Autoborder::supportsDualGridBorder(*env.border1) &&
              !Services::Autoborder::supportsDualGridBorder(*partialBorder),
          "supportsDualGridBorder must require all 4 diagonal edges");

  // 2) Smart-Auto (Organic Feathering) + BrushController::isSeedSteppingActive
  ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
  Domain::History::HistoryManager history;
  Services::Preview::PreviewService previewSvc;
  BrushController ctrl;
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&previewSvc);
  ctrl.initialize(&map, &history, &env.cd);

  settings.setAutoBorder(true);
  settings.setExactBrushSize(true);
  settings.setBrushSizeAxes(7, 7);
  settings.updateExperimentalAutoborder([](auto &exp) {
    exp.resetToStrictRmeParity();
    exp.setEdgeFeatheringEnabled(true);
    exp.edge_feathering_strength = 0.85f;
    exp.edge_feathering_scale = 2;
  });

  ::TestHarness::setTestBrush(ctrl, env.border1);
  require(ctrl.isSeedSteppingActive(),
          "Smart-Auto feathering must enable seed stepping (Z/X) for diagonal BorderBrush");
  ::TestHarness::setTestBrush(ctrl, partialBorder);
  require(ctrl.isSeedSteppingActive(),
          "Smart-Auto feathering must enable seed stepping (Z/X) for partial BorderBrush");

  Services::Autoborder::AutoborderEngine engine;
  Services::Autoborder::PlacementIntent intent;
  intent.brush = env.border1;
  intent.mode = Mode::Draw;
  intent.positions = settings.getBrushPositions({15, 15, 7}, false);
  intent.seed = 42u;
  intent.context.brushSettings = &settings;
  intent.context.brushRegistry = &reg;
  intent.context.clientData = &env.cd;

  Services::Autoborder::AutoborderScratch scratch;
  Services::Autoborder::TileDiffList featheredDiffs;
  engine.planInto(map, intent, scratch, featheredDiffs, false);
  require(!featheredDiffs.empty() && featheredDiffs.size() < intent.positions.size(),
          "Smart-Auto organic feathering must carve BorderBrush footprint");
}

inline void testExperimentalRawShapeParityAndXorInvert() {
  BorderTestEnv env;
  auto &reg = env.bs.getRegistry();
  auto &settings = env.bs.getSettingsService();

  // 1) SharpJagged & Clean45 preview/commit parity, Ctrl erase, AutoBorder=false
  for (auto style : {Services::Autoborder::BorderArtEdgeStyle::SharpJagged,
                     Services::Autoborder::BorderArtEdgeStyle::Clean45}) {
    ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
    const Position anchor{15, 15, 7};
    map.getTile(anchor)->addItemDirect(makeTyped(
        env.cd, BorderTestEnv::kForeignBorder.s, reg.getBrushId(env.border99)));
    map.getTile(anchor)->addItemDirect(makeTyped(
        env.cd, BorderTestEnv::kCarpetCenter, reg.getBrushId(env.carpet)));

    settings.setAutoBorder(false);
    settings.setStandardSize(0);
    settings.setBorderBrushInvertEdges(false);
    settings.updateExperimentalAutoborder([style](auto &exp) {
      exp.resetToStrictRmeParity();
      exp.setBorderArtEnabled(true);
      exp.border_art_edge_style = style;
    });

    Services::Autoborder::AutoborderEngine engine;
    Services::Autoborder::PlacementIntent probe;
    probe.brush = env.border1;
    probe.mode = Mode::Draw;
    probe.positions = {anchor};
    probe.anchorPos = anchor;
    probe.context.brushSettings = &settings;
    probe.context.brushRegistry = &reg;
    probe.context.clientData = &env.cd;
    require(engine.canPlan(probe),
            "AutoborderEngine::canPlan must allow Raw-Shape BorderBrush even with AutoBorder OFF");

    Services::Preview::AutoborderBrushPreviewProvider preview(
        env.border1, &settings, &map, &reg, &env.cd);
    preview.updateCursorPosition(anchor);
    const auto predicted = captureAbsPreview(preview, anchor);
    require(!predicted.empty(), "Raw-Shape BorderBrush preview must emit tiles");

    Domain::History::HistoryManager history;
    applyPlannedWithHistory(engine, map, history, env, env.border1, Mode::Draw,
                            {anchor}, "Raw-Shape Border", 0u,
                            Domain::History::ActionType::Draw, anchor);

    requirePreviewEqLive(
        map, predicted,
        "Raw-Shape BorderBrush live preview must match commit 1:1");
    require(tileHasServerId(map.getTile(anchor), BorderTestEnv::kForeignBorder.s) &&
                tileHasServerId(map.getTile(anchor), BorderTestEnv::kCarpetCenter),
            "Default Raw-Shape BorderBrush must preserve foreign border & carpet");

    applyPlannedWithHistory(engine, map, history, env, env.border1, Mode::Erase,
                            {anchor}, "Raw-Shape Border Erase", 0u,
                            Domain::History::ActionType::Other, anchor);

    require(tileHasServerId(map.getTile(anchor), BorderTestEnv::kForeignBorder.s) &&
                tileHasServerId(map.getTile(anchor), BorderTestEnv::kCarpetCenter) &&
                map.getTile(anchor)->getGround()->getServerId() == BorderTestEnv::kDirt,
            "Raw-Shape BorderBrush erase must preserve ground, carpet & foreign border");
  }

  // 2) Raw-Shape XOR invert & no unchanged solid-core tiles in preview
  const std::vector<Position> quadVerts{
      {10, 10, 7}, {11, 10, 7}, {10, 11, 7}, {11, 11, 7}};
  auto planSig = [&](bool brushInvert, bool artInvert) {
    ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
    settings.setAutoBorder(true);
    settings.setBorderBrushInvertEdges(brushInvert);
    settings.updateExperimentalAutoborder([artInvert](auto &exp) {
      exp.resetToStrictRmeParity();
      exp.setBorderArtEnabled(true);
      exp.border_art_edge_style = Services::Autoborder::BorderArtEdgeStyle::Clean45;
      exp.border_art_invert_inner_outer = artInvert;
      exp.border_art_allow_ground_core = true;
    });
    const auto &exp = settings.getExperimentalAutoborder();
    DrawContext ctx{.brushSettings = &settings,
                    .clientData = &env.cd,
                    .brushRegistry = &reg};
    const auto diffs = Services::Autoborder::planDualGridBorderBrushArtFromVertices(
        map, *env.border1, quadVerts, exp, ctx, 1u, true);
    std::map<Position, std::vector<uint16_t>> sig;
    for (const auto &d : diffs) {
      sig[d.position] = tileItemIds(d.after.get());
    }
    return sig;
  };

  const auto normalSig = planSig(false, false);
  const auto brushInvSig = planSig(true, false);
  const auto artInvSig = planSig(false, true);
  const auto doubleInvSig = planSig(true, true);

  require(normalSig != brushInvSig && brushInvSig == artInvSig &&
              doubleInvSig == normalSig,
          "Invert border edges and Raw-Shape Invert Inner/Outer must XOR cleanly");
  require(!normalSig.contains(Position{10, 10, 7}),
          "Raw-Shape BorderBrush preview must not emit unchanged solid-core tile (10,10)");
}

inline void testExperimentalRawShapeFusionAndAltReplace() {
  BorderTestEnv env;
  auto &reg = env.bs.getRegistry();
  auto &settings = env.bs.getSettingsService();

  ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
  const Position corePos{10, 10, 7};
  const Position edgePos{8, 10, 7};
  const Position foreignNeighbor{7, 10, 7};

  // Colliding (tiny) carpet on edgePos must be ignored by mask decode.
  map.getTile(edgePos)->addItemDirect(makeTyped(
      env.cd, BorderTestEnv::kGrassBorder.e, reg.getBrushId(env.tinyCarpet)));
  require(Services::Autoborder::decodeTileBorderBrushMask(
              *map.getTile(edgePos), *env.border1, false) == 0u,
          "decodeTileBorderBrushMask must ignore explicitly CarpetBrush-owned colliding (tiny) items");

  // 2x2 foreign border99 quad on (7..8, 10..11) + foreign border99 on solid corePos (10,10).
  Services::Autoborder::AutoborderEngine engine;
  Domain::History::HistoryManager history;
  settings.setAutoBorder(true);
  settings.setBorderBrushInvertEdges(false);
  settings.resetExperimentalAutoborder();
  applyPlannedWithHistory(engine, map, history, env, env.border99, Mode::Draw,
                          {{7, 10, 7}, {8, 10, 7}, {7, 11, 7}, {8, 11, 7}},
                          "Foreign quad");
  require(tileHasServerId(map.getTile(foreignNeighbor),
                          BorderTestEnv::kForeignBorder.cse),
          "Expected foreign neighbor (7,10) to start as CSE");
  map.getTile(corePos)->addItemDirect(makeTyped(
      env.cd, BorderTestEnv::kForeignBorder.s, reg.getBrushId(env.border99)));

  settings.updateExperimentalAutoborder([](auto &exp) {
    exp.setBorderArtEnabled(true);
    exp.border_art_edge_style = Services::Autoborder::BorderArtEdgeStyle::Clean45;
  });
  const auto &exp = settings.getExperimentalAutoborder();
  DrawContext ctx{.modifiers = Modifiers::Alt,
                  .brushSettings = &settings,
                  .clientData = &env.cd,
                  .brushRegistry = &reg};

  const std::vector<Position> quadVerts{
      {10, 10, 7}, {11, 10, 7}, {10, 11, 7}, {11, 11, 7}};
  auto diffs = Services::Autoborder::planDualGridBorderBrushArtFromVertices(
      map, *env.border1, quadVerts, exp, ctx, 1u, false);
  Services::Autoborder::applyTileDiffs(map, std::move(diffs));

  require(tileHasServerId(map.getTile(corePos), BorderTestEnv::kForeignBorder.s),
          "Raw-Shape Alt replace must NOT wipe foreign border on non-emitting solid-core tile");
  require(!tileHasServerId(map.getTile(edgePos), BorderTestEnv::kForeignBorder.csw) &&
              tileHasServerId(map.getTile(edgePos), BorderTestEnv::kGrassBorder.e),
          "Raw-Shape Alt replace must strip foreign border on emitted edge tile while keeping tinyCarpet");
  require(tileHasServerId(map.getTile(foreignNeighbor),
                          BorderTestEnv::kForeignBorder.s),
          "Raw-Shape Alt replace must rebuild surviving foreign BorderBrush neighbor (7,10)");

  // Overlapping second Raw-Shape stamp fuses 0x05|0x0A=0x0F with AutoBorder ON, writes E with OFF.
  ctx.modifiers = 0u;
  const Position overlapPos{12, 10, 7};
  require(Services::Autoborder::decodeTileBorderBrushMask(
              *map.getTile(overlapPos), *env.border1, false) == 0x05u,
          "Overlap tile (12,10) must hold decodable border1 W mask (0x05) before second stamp");
  const std::vector<Position> nextVerts{{14, 10, 7}, {14, 11, 7}};
  settings.setAutoBorder(true);
  const auto fusedDiffs = Services::Autoborder::planDualGridBorderBrushArtFromVertices(
      map, *env.border1, nextVerts, exp, ctx, 2u, false);
  settings.setAutoBorder(false);
  const auto unfusedDiffs = Services::Autoborder::planDualGridBorderBrushArtFromVertices(
      map, *env.border1, nextVerts, exp, ctx, 2u, false);
  settings.setAutoBorder(true);

  auto findDiffIds = [](const Services::Autoborder::TileDiffList &list,
                        const Position &p) -> std::optional<std::vector<uint16_t>> {
    for (const auto &d : list) {
      if (d.position == p) return tileItemIds(d.after.get());
    }
    return std::nullopt;
  };
  const auto fusedOverlap = findDiffIds(fusedDiffs, overlapPos);
  const auto unfusedOverlap = findDiffIds(unfusedDiffs, overlapPos);
  require(fusedOverlap.has_value() && fusedOverlap->empty() &&
              unfusedOverlap.has_value() && unfusedOverlap->size() == 1 &&
              unfusedOverlap->front() == BorderTestEnv::kGrassBorder.e,
          "Overlapping Raw-Shape stamp with AutoBorder ON must fuse 0x05|0x0A=0x0F, while OFF writes E");
}

inline void testExperimentalRawShapeControllerDragAndErase() {
  BorderTestEnv env;
  auto &reg = env.bs.getRegistry();
  auto &settings = env.bs.getSettingsService();
  BorderBrush *partialBorder = registerPartialBorder77(reg);

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  map.getOrCreateTile({10, 10, 7})->emplaceGround(
      BorderTestEnv::kDirt, env.cd.getItemTypeByServerId(BorderTestEnv::kDirt));
  Domain::History::HistoryManager history;
  Services::Preview::PreviewService previewSvc;
  BrushController ctrl;
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&previewSvc);
  ctrl.initialize(&map, &history, &env.cd);

  settings.setAutoBorder(true);
  settings.setStandardSize(0);
  settings.updateExperimentalAutoborder([](auto &exp) {
    exp.resetToStrictRmeParity();
    exp.setBorderArtEnabled(true);
  });

  ::TestHarness::setTestBrush(ctrl, partialBorder);
  require(!ctrl.isSeedSteppingActive(),
          "Raw-Shape must NOT enable seed stepping for partial non-diagonal BorderBrush");
  ::TestHarness::setTestBrush(ctrl, env.border1);
  require(ctrl.isSeedSteppingActive(),
          "Raw-Shape must enable seed stepping (Z/X) for diagonal BorderBrush");

  auto countOwnedBorder1 = [&](int minX, int maxX, int minY, int maxY) {
    size_t count = 0;
    for (int y = minY; y <= maxY; ++y) {
      for (int x = minX; x <= maxX; ++x) {
        if (const Tile *t = map.getTile({x, y, 7})) {
          for (const auto &it : t->getItems()) {
            if (it && it->getOwnerBrushId() == reg.getBrushId(env.border1)) {
              ++count;
            }
          }
        }
      }
    }
    return count;
  };

  // Single-stamp drag commits border items around (10,10) only; distant (25,25) stays untouched.
  ctrl.beginStroke(0u, false);
  ctrl.continueStroke({10, 10, 7});
  ctrl.continueStroke({25, 25, 7});
  require(ctrl.endStroke(), "Raw-Shape BorderBrush stroke must commit");

  const size_t paintedNearAnchor = countOwnedBorder1(6, 14, 6, 14);
  require(paintedNearAnchor > 0,
          "Raw-Shape single-stamp drag must actually create BorderBrush items around (10,10)");
  require(countOwnedBorder1(22, 28, 22, 28) == 0 && map.getTile({25, 25, 7}) == nullptr,
          "Raw-Shape single-stamp drag must not paint distant drag position (25,25)");

  // Exact 12-tile dual-grid erase diamond centered at (11,11,7).
  static constexpr std::array<std::pair<int32_t, int32_t>, 12> kEraseDiamond{{
      {-1, -1}, {0, -1}, {-1, 0}, {0, 0}, {-1, -2}, {0, -2},
      {-2, -1}, {-2, 0}, {1, -1}, {1, 0}, {-1, 1}, {0, 1}}};
  auto countInEraseDiamond = [&]() {
    size_t count = 0;
    for (const auto &[dx, dy] : kEraseDiamond) {
      if (const Tile *t = map.getTile({11 + dx, 11 + dy, 7})) {
        for (const auto &it : t->getItems()) {
          if (it && it->getOwnerBrushId() == reg.getBrushId(env.border1)) {
            ++count;
          }
        }
      }
    }
    return count;
  };
  const size_t beforeEraseInDiamond = countInEraseDiamond();
  require(beforeEraseInDiamond > 0,
          "Expected painted BorderBrush items inside erase diamond before Ctrl erase");

  // Void-tile eraseBrush centered on empty (11,11,7) must remove own border items in the diamond.
  require(ctrl.eraseBrush({11, 11, 7}, Modifiers::Ctrl),
          "Raw-Shape BorderBrush eraseBrush must support void-tile diamond erase");
  require(countInEraseDiamond() == 0,
          "Ctrl eraseBrush({11,11,7}) must remove all border1 items in its erase diamond");
  require(countOwnedBorder1(6, 14, 6, 14) < paintedNearAnchor,
          "Total border1 item count around (10,10) must strictly decrease after eraseBrush");
  require(map.getTile({10, 10, 7}) && map.getTile({10, 10, 7})->getGround() &&
              map.getTile({10, 10, 7})->getGround()->getServerId() == BorderTestEnv::kDirt,
          "Ctrl eraseBrush must preserve dirt ground at (10,10,7)");
}

inline void testExperimentalFeatheringAndDualGridRawShape() {
  testExperimentalVisibilityAndSmartAutoFeathering();
  testExperimentalRawShapeParityAndXorInvert();
  testExperimentalRawShapeFusionAndAltReplace();
  testExperimentalRawShapeControllerDragAndErase();
  std::cout << "[PASS] BorderBrush Experimental Smart-Auto & Raw-Shape parity\n";
}

} // namespace BorderBrushTestUtil
