#include "AlignedBrushTestFixtures.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushPickTypes.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/Autoborder/PlacementIntent.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "UI/Helpers/BrushToolOptionsModel.h"
#include "UI/Helpers/BrushTooltipCollector.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "BorderBrushTestsMore.h"
#include "BorderBrushExperimentalTests.h"
#include "BorderBrushHollowAndPpmTests.h"
#include "BorderBrushStackOrderTests.h"
#include "Tests/TestEntry.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace BorderBrushTestUtil;

void testAutoRegistrationPreviewPriorityAndNoItemBinding() {
  BrushRegistry reg;

  // Template with S and CNW present -> preview prefers EdgeType::S.
  BorderBlock withSouth;
  withSouth.setTemplateId(5);
  withSouth.addItem(EdgeType::CNW, 7005, 10);
  withSouth.addItem(EdgeType::S, 7003, 10);
  reg.registerBorderTemplate(5, withSouth);

  BorderBrush *b5 = reg.getBorderBrush(5);
  require(b5 != nullptr, "BorderBrush 5 must be auto-created");
  require(b5->getType() == BrushType::Border, "Expected BrushType::Border");
  require(b5->getName() == "5", "BorderBrush name must equal decimal border ID");
  require(reg.getBrush("5") == b5, "Named lookup by ID string must resolve BorderBrush");
  require(b5->getPreviewItemId() == 7003, "Preview must prefer EdgeType::S");

  // Template WITHOUT S -> preview must be FIRST inserted item in XML order,
  // even when its EdgeType enum value is higher than later edges.
  BorderBlock noSouth;
  noSouth.setTemplateId(12);
  noSouth.addItem(EdgeType::DSE, 7112, 10); // inserted first in XML
  noSouth.addItem(EdgeType::N, 7101, 10);   // lower enum value, inserted second
  reg.registerBorderTemplate(12, noSouth);

  BorderBrush *b12 = reg.getBorderBrush(12);
  require(b12 != nullptr, "BorderBrush 12 must be auto-created");
  require(b12->getPreviewItemId() == 7112,
          "Without S, preview must fall back to first non-zero item in XML order");

  // BorderBrush must NEVER register into item_bindings_ (Smart Eyedropper untouched).
  for (uint16_t sid : {uint16_t{7003}, uint16_t{7005}, uint16_t{7112}, uint16_t{7101}}) {
    for (IBrush *bound : reg.getRegisteredBrushesForItem(sid)) {
      require(!bound || bound->getType() != BrushType::Border,
              "BorderBrush must not register into BrushRegistry item_bindings_");
    }
  }

  // Overwriting a brush named "5" must trigger unregisterAllBindingsForBrush()
  // and clear border_brushes_by_id_[5] so no dangling pointer remains.
  auto collider = std::make_unique<GroundBrush>("5", 7999, reg);
  collider->addGroundItem(7999, 10);
  reg.addBrush(std::move(collider));
  require(reg.getBorderBrush(5) == nullptr,
          "Overwriting named brush '5' must clear stale border_brushes_by_id_ entry");
  require(reg.getBorderBrush(12) == b12,
          "Unrelated BorderBrush 12 must remain intact");

  // clearMaterials() must drop border_brushes_by_id_ while keeping external brushes.
  EraserBrush extEraser;
  reg.registerExternalBrush(&extEraser);
  reg.clearMaterials();
  require(reg.getBorderBrush(12) == nullptr,
          "clearMaterials() must clear border_brushes_by_id_");
  require(reg.getBrushId(&extEraser) != InvalidBrushId,
          "clearMaterials() must preserve external brushes");

  // clear() must also drop border_brushes_by_id_.
  reg.registerBorderTemplate(5, withSouth);
  require(reg.getBorderBrush(5) != nullptr, "Re-registration after clearMaterials must succeed");
  reg.clear();
  require(reg.getBorderBrush(5) == nullptr,
          "clear() must clear border_brushes_by_id_");

  std::cout << "[PASS] BorderBrush auto-registration, preview fallback & lifecycle safety\n";
}

void testStackAltReplaceAndCtrlErase() {
  BorderTestEnv env;
  auto &reg = env.bs.getRegistry();
  auto &settings = env.bs.getSettingsService();
  settings.setStandardSize(0);
  settings.setAutoBorder(true);

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  const Position p0{10, 10, 7};
  const Position p1{11, 10, 7};
  const Position p2{10, 11, 7};
  const Position p3{11, 11, 7};
  for (Position p : {p0, p1, p2, p3}) {
    auto *tile = map.getOrCreateTile(p);
    tile->emplaceGround(BorderTestEnv::kDirt,
                        env.cd.getItemTypeByServerId(BorderTestEnv::kDirt));
  }
  map.getTile(p0)->addItemDirect(
      makeTyped(env.cd, BorderTestEnv::kCarpetCenter, reg.getBrushId(env.carpet)));

  Services::Autoborder::AutoborderEngine engine;
  Domain::History::HistoryManager history;

  auto runBorder = [&](BorderBrush *brush, Mode mode,
                       std::vector<Position> positions, uint32_t mods = 0) {
    applyPlannedWithHistory(engine, map, history, env, brush, mode,
                            std::move(positions), "Border op", mods);
  };

  // Place a 2x2 foreign border 99 quad on p0..p3:
  // p1 (11,10) has S+W neighbors -> CSW (5107).
  runBorder(env.border99, Mode::Draw, {p0, p1, p2, p3});
  require(tileHasServerId(map.getTile(p1), BorderTestEnv::kForeignBorder.csw),
          "Foreign border 99 quad must align p1 to CSW");

  // Default Draw (no Alt) with border 1 on (10,10) stacks alongside border 99, carpet & ground.
  runBorder(env.border1, Mode::Draw, {p0}, 0u);
  const Tile *t0 = map.getTile(p0);
  require(t0->getGround() && t0->getGround()->getServerId() == BorderTestEnv::kDirt,
          "Default BorderBrush draw must not touch ground");
  require(tileHasServerId(t0, BorderTestEnv::kCarpetCenter),
          "Default BorderBrush draw must not remove carpet");
  require(tileHasServerId(map.getTile(p1), BorderTestEnv::kForeignBorder.csw),
          "Default stacking must leave foreign neighbor p1 alignment unchanged");
  bool hasB1 = false;
  bool hasB99 = false;
  for (const auto &it : t0->getItems()) {
    if (env.border1->ownsItem(it.get())) hasB1 = true;
    if (env.border99->ownsItem(it.get())) hasB99 = true;
  }
  require(hasB1 && hasB99,
          "Default BorderBrush draw must stack alongside existing foreign border");

  // Ctrl Erase with border 1 removes ONLY border 1, preserving border 99 (and p1 CSW), carpet & ground.
  runBorder(env.border1, Mode::Erase, {p0}, Modifiers::Ctrl);
  t0 = map.getTile(p0);
  hasB1 = false;
  hasB99 = false;
  for (const auto &it : t0->getItems()) {
    if (env.border1->ownsItem(it.get())) hasB1 = true;
    if (env.border99->ownsItem(it.get())) hasB99 = true;
  }
  require(!hasB1 && hasB99 && tileHasServerId(t0, BorderTestEnv::kCarpetCenter) &&
              t0->getGround()->getServerId() == BorderTestEnv::kDirt &&
              tileHasServerId(map.getTile(p1), BorderTestEnv::kForeignBorder.csw),
          "Ctrl erase must remove only own BorderBrush items without disturbing foreign neighbor p1");

  // Alt replace strips foreign border 99 on p0 while keeping carpet & ground; replacing p2 too collapses p1 to fallback S.
  runBorder(env.border1, Mode::Draw, {p0}, Modifiers::Alt);
  t0 = map.getTile(p0);
  hasB1 = false;
  hasB99 = false;
  for (const auto &it : t0->getItems()) {
    if (env.border1->ownsItem(it.get())) hasB1 = true;
    if (env.border99->ownsItem(it.get())) hasB99 = true;
  }
  require(hasB1 && !hasB99 && tileHasServerId(t0, BorderTestEnv::kCarpetCenter) &&
              t0->getGround()->getServerId() == BorderTestEnv::kDirt,
          "Alt replace must remove foreign border while preserving carpet & ground");

  // Replace p2 as well via Alt: now border 99 only remains at p1=(11,10) & p3=(11,11).
  // p1 had CSW (5107) while p0/p2 existed; with only S=(11,11) left, CarpetLookup yields Center
  // -> fallback seed S (5103), proving Alt replace actually rebuilt foreign neighbor p1!
  runBorder(env.border1, Mode::Draw, {p2}, Modifiers::Alt);
  require(tileHasServerId(map.getTile(p1), BorderTestEnv::kForeignBorder.s),
          "Alt replace must rebuild affected foreign BorderBrush neighbor p1");

  std::cout << "[PASS] BorderBrush default stack, Alt replace (with neighbor rebuild) & Ctrl erase\n";
}

void testInvertEdgesAndPreviewCommitParity() {
  BorderTestEnv env;
  auto &reg = env.bs.getRegistry();
  auto &settings = env.bs.getSettingsService();
  settings.setStandardSize(0);
  settings.setAutoBorder(true);

  const std::vector<Position> quad{
      {10, 10, 7}, {11, 10, 7}, {10, 11, 7}, {11, 11, 7}};

  auto runQuad = [&](bool invert) -> std::vector<uint16_t> {
    settings.setBorderBrushInvertEdges(invert);
    ChunkedMap map;
    map.createNew(32, 32, 1098);
    for (Position p : quad) {
      map.getOrCreateTile(p)->emplaceGround(
          BorderTestEnv::kDirt,
          env.cd.getItemTypeByServerId(BorderTestEnv::kDirt));
    }

    Services::Autoborder::AutoborderEngine engine;
    Services::Preview::AutoborderBrushPreviewProvider preview(
        env.border1, &settings, &map, &reg, &env.cd);
    preview.setCustomFootprintOverride(quad);
    preview.updateCursorPosition(quad.front());
    const auto predicted = captureAbsPreview(preview, quad.front());
    require(predicted.size() == quad.size(),
            "Preview must produce tiles for full 2x2 border quad");

    Domain::History::HistoryManager history;
    applyPlannedWithHistory(engine, map, history, env, env.border1, Mode::Draw,
                            quad, "Border 2x2");

    requirePreviewEqLive(
        map, predicted,
        "BorderBrush live preview must match committed tile item 1:1");

    std::vector<uint16_t> ids;
    for (Position p : quad) {
      const Tile *t = map.getTile(p);
      require(t && t->getItemCount() == 1, "Expected 1 border item per 2x2 tile");
      ids.push_back(static_cast<uint16_t>(t->getItem(0)->getServerId()));
    }

    // Verify Undo restores empty tiles (only dirt ground).
    require(!history.undo(&map).empty(),
            "Undo of BorderBrush placement must succeed");
    for (Position p : quad) {
      require(map.getTile(p)->getItemCount() == 0,
              "Undo must remove committed BorderBrush items");
    }
    return ids;
  };

  const auto normalIds = runQuad(false);
  const auto invertedIds = runQuad(true);

  require(normalIds[0] == BorderTestEnv::kGrassBorder.cse &&
              normalIds[1] == BorderTestEnv::kGrassBorder.csw &&
              normalIds[2] == BorderTestEnv::kGrassBorder.cne &&
              normalIds[3] == BorderTestEnv::kGrassBorder.cnw,
          "Normal 2x2 BorderBrush should place CSE/CSW/CNE/CNW");
  require(invertedIds[0] == BorderTestEnv::kGrassBorder.dnw &&
              invertedIds[1] == BorderTestEnv::kGrassBorder.dne &&
              invertedIds[2] == BorderTestEnv::kGrassBorder.dsw &&
              invertedIds[3] == BorderTestEnv::kGrassBorder.dse,
          "Inverted 2x2 BorderBrush should place DNW/DNE/DSW/DSE");

  std::cout << "[PASS] BorderBrush invert edges, preview/commit parity & undo\n";
}

void testGroundIntegrationVariantBAndVariantAAndReverse() {
  // 1) Variant B (merge = ON, default)
  {
    BorderTestEnv env;
    auto &reg = env.bs.getRegistry();
    auto &settings = env.bs.getSettingsService();
    settings.setStandardSize(0);
    settings.setAutoBorder(true);
    settings.setBorderBrushMergeWithGround(true);

    ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
    const Position neighbor{10, 10, 7};
    const Position painted{11, 10, 7};
    const Position paintedOwn{12, 10, 7};
    map.getTile(neighbor)->addItemDirect(makeTyped(
        env.cd, BorderTestEnv::kGrassBorder.n, reg.getBrushId(env.border1)));
    map.getTile(neighbor)->addItemDirect(makeTyped(
        env.cd, BorderTestEnv::kForeignBorder.cnw, reg.getBrushId(env.border99)));
    map.getTile(paintedOwn)->addItemDirect(makeTyped(
        env.cd, BorderTestEnv::kGrassBorder.cnw, reg.getBrushId(env.border1)));
    map.getTile(paintedOwn)->addItemDirect(makeTyped(
        env.cd, BorderTestEnv::kForeignBorder.cnw, reg.getBrushId(env.border99)));

    Services::Autoborder::AutoborderEngine engine;
    Domain::History::HistoryManager history;
    applyPlannedWithHistory(engine, map, history, env, env.grass, Mode::Draw,
                            {painted, paintedOwn}, "Ground Variant B");

    const Tile *tNeighbor = map.getTile(neighbor);
    require(tileHasServerId(tNeighbor, BorderTestEnv::kGrassBorder.dne),
            "Variant B must merge existing BorderBrush N with Ground E into DNE");
    require(tileHasServerId(tNeighbor, BorderTestEnv::kForeignBorder.cnw),
            "Variant B must preserve foreign BorderBrush(99) on neighbor tile");

    const Tile *tOwn = map.getTile(paintedOwn);
    require(!tileHasServerId(tOwn, BorderTestEnv::kGrassBorder.cnw),
            "Variant B must clean matching BorderBrush(1) on newly painted grass tile");
    require(tileHasServerId(tOwn, BorderTestEnv::kForeignBorder.cnw),
            "Variant B must preserve foreign BorderBrush(99) on newly painted grass tile");
  }

  // 2) Variant A (merge = OFF)
  {
    BorderTestEnv env;
    auto &reg = env.bs.getRegistry();
    auto &settings = env.bs.getSettingsService();
    settings.setStandardSize(0);
    settings.setAutoBorder(true);
    settings.setBorderBrushMergeWithGround(false);

    ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
    const Position neighbor{10, 10, 7};
    const Position painted{11, 10, 7};
    map.getTile(neighbor)->addItemDirect(makeTyped(
        env.cd, BorderTestEnv::kGrassBorder.n, reg.getBrushId(env.border1)));
    map.getTile(neighbor)->addItemDirect(makeTyped(
        env.cd, BorderTestEnv::kForeignBorder.cnw, reg.getBrushId(env.border99)));

    Services::Autoborder::AutoborderEngine engine;
    Domain::History::HistoryManager history;
    applyPlannedWithHistory(engine, map, history, env, env.grass, Mode::Draw,
                            {painted}, "Ground Variant A");

    const Tile *tNeighbor = map.getTile(neighbor);
    require(tileHasServerId(tNeighbor, BorderTestEnv::kGrassBorder.e) &&
                !tileHasServerId(tNeighbor, BorderTestEnv::kGrassBorder.dne) &&
                !tileHasServerId(tNeighbor, BorderTestEnv::kForeignBorder.cnw),
            "Variant A must overwrite all BorderBrush items on affected neighbor tile");
  }

  // 3) Reverse direction (GroundBrush first, then BorderBrush on empty (9,10,7) connects with Grass's borders)
  {
    BorderTestEnv env;
    auto &reg = env.bs.getRegistry();
    auto &settings = env.bs.getSettingsService();
    settings.setStandardSize(0);
    settings.setAutoBorder(true);

    ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
    Services::Autoborder::AutoborderEngine engine;
    Domain::History::HistoryManager history;
    applyPlannedWithHistory(engine, map, history, env, env.grass, Mode::Draw,
                            {Position{11, 10, 7}}, "Grass first");
    require(tileHasServerId(map.getTile(Position{10, 10, 7}),
                            BorderTestEnv::kGrassBorder.e),
            "Expected grass E border at (10,10)");

    const Position emptyAdjacent{9, 10, 7};
    require(map.getTile(emptyAdjacent)->getItemCount() == 0,
            "Target (9,10,7) must be empty before reverse-connect BorderBrush draw");
    applyPlannedWithHistory(engine, map, history, env, env.border1, Mode::Draw,
                            {emptyAdjacent}, "Border connects");

    // (9,10,7) sees grass borders at NE=(10,9), E=(10,10), SE=(10,11) -> EdgeType::E owned by border1.
    const Tile *tWest = map.getTile(emptyAdjacent);
    require(tWest && tWest->getItemCount() == 1 &&
                tWest->getItem(0)->getServerId() == BorderTestEnv::kGrassBorder.e &&
                tWest->getItem(0)->getOwnerBrushId() == reg.getBrushId(env.border1),
            "BorderBrush painted on empty (9,10,7) next to grass E border must align to E owned by border1");
  }

  std::cout << "[PASS] GroundBrush Variant B merge, Variant A overwrite & reverse connect\n";
}

} // namespace

TME_TEST_MAIN(BorderBrushTests) {
  try {
    testAutoRegistrationPreviewPriorityAndNoItemBinding();
    testStackAltReplaceAndCtrlErase();
    testInvertEdgesAndPreviewCommitParity();
    testGroundIntegrationVariantBAndVariantAAndReverse();
    testHollowInteriorSquaresAndCircle();
    testHollowInteriorDragAltAndDirectDraw();
    testHollowInteriorOneByOnePreviewAndFeathering();
    testSimultaneousBorderBrushHollowRebuild();
    testPpmGroundBrushResolutionFromBorders();
    testPpmGroundBrushPreferredItemPriority();
    testPpmBorderModeAndSmartEyedropperUntouched();
    testSmartEyedropperTinyCarpetSafetyOnBorderBrush();
    testTooltipOptionsAndSettingsPersistence();
    testStraightRunEraserAndDirectDrawProtection();
    testSelectionAndMapBorderizeVariantAB();
    testExperimentalFeatheringAndDualGridRawShape();
    BorderBrushStackOrderTests::runAll();
    std::cout << "BorderBrushTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "BorderBrushTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
