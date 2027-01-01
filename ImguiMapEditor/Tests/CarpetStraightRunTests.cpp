#include "AlignedBrushTestFixtures.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/PlacementIntent.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Map/Fill/SurfaceFillStrategies.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/Selection/SelectionActions.h"
#include "Services/TilesetService.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Tests::AlignedFixtures;
using Mode = Services::Autoborder::PlacementMode;

struct Real1098Env {
  Services::ClientDataService cd;
  BrushSystem bs;
  CarpetBrush *red = nullptr;
  CarpetBrush *blue = nullptr;

  explicit Real1098Env(const std::filesystem::path &dataPath1098) {
    require(std::filesystem::exists(dataPath1098 / "materials.xml"),
            "1098 materials.xml missing");
    std::vector<ItemDefinition> defs = {makeDef(100, ItemGroup::Ground)};
    for (uint16_t id = 4394; id <= 4402; ++id)
      defs.push_back(makeDef(id, ItemGroup::None, true, 1));
    for (uint16_t id = 5569; id <= 5577; ++id)
      defs.push_back(makeDef(id, ItemGroup::None, true, 1));
    cd.getMutableItemDefinitionStore().setItems(std::move(defs));

    auto &reg = bs.getRegistry();
    reg.setClientDataService(&cd);
    Services::TilesetService ts(reg);
    require(ts.loadMaterials(dataPath1098).ok, "1098 materials.xml load failed");
    red = dynamic_cast<CarpetBrush *>(reg.getBrush("red carpet"));
    blue = dynamic_cast<CarpetBrush *>(reg.getBrush("blue carpet"));
    require(red != nullptr && blue != nullptr,
            "1098 red carpet / blue carpet missing");
  }

  uint16_t redId(EdgeType edge) const {
    const auto &b = red->getItemsForEdge(edge);
    require(!b.empty() && b.front().first != 0, "red carpet edge missing");
    return b.front().first;
  }

  void requireRedEdge(const ChunkedMap &map, const DrawContext &ctx,
                      const Position &pos, EdgeType expEdge,
                      const std::string &msg) const {
    const uint16_t expId = redId(expEdge);
    require(tileItemIds(map.getTile(pos)) == std::vector<uint16_t>{expId}, msg);
    const auto plan = red->planTile(map, pos, nullptr, &ctx);
    require(plan.size() == 1 && plan[0].alignment == expEdge &&
                plan[0].itemId == expId,
            msg + " (planTile mismatch)");
  }
};

void testHollowRectangle1098Alignment(Real1098Env &env) {
  ChunkedMap map = makeGroundMap(&env.cd, 100, 32, 32, 2, 24);
  auto &settings = env.bs.getSettingsService();
  settings.setStandardSize(0);
  settings.setAutoBorder(true);
  settings.setCarpetStackMode(false);
  DrawContext ctx{.brushSettings = &settings, .clientData = &env.cd,
                  .brushRegistry = &env.bs.getRegistry(),
                  .ownerBrushId = env.bs.getRegistry().getBrushId(env.red)};

  constexpr int32_t bx = 6, by = 6;
  std::vector<Position> rect;
  for (int32_t dx = 0; dx <= 8; ++dx) {
    rect.emplace_back(bx + dx, by, 7);
    rect.emplace_back(bx + dx, by + 5, 7);
  }
  for (int32_t dy = 1; dy <= 4; ++dy) {
    rect.emplace_back(bx, by + dy, 7);
    rect.emplace_back(bx + 8, by + dy, 7);
  }
  Services::Autoborder::AutoborderEngine engine;
  applyPlanned(engine, map, env.bs.getRegistry(), &env.cd, &settings, env.red,
               Mode::Draw, rect);

  for (int32_t dy = 1; dy <= 4; ++dy) {
    for (int32_t dx = 1; dx <= 7; ++dx) {
      require(tileItemIds(map.getTile({bx + dx, by + dy, 7})).empty(),
              "9x6 hollow rectangle interior 7x4 must remain empty");
    }
  }
  env.requireRedEdge(map, ctx, {bx, by, 7}, EdgeType::CSE, "top-left CSE");
  env.requireRedEdge(map, ctx, {bx + 8, by, 7}, EdgeType::CSW, "top-right CSW");
  env.requireRedEdge(map, ctx, {bx, by + 5, 7}, EdgeType::CNE, "bottom-left CNE");
  env.requireRedEdge(map, ctx, {bx + 8, by + 5, 7}, EdgeType::CNW, "bottom-right CNW");
  for (int32_t dx = 1; dx <= 7; ++dx) {
    env.requireRedEdge(map, ctx, {bx + dx, by, 7}, EdgeType::S, "top bar S");
    env.requireRedEdge(map, ctx, {bx + dx, by + 5, 7}, EdgeType::N, "bottom bar N");
  }
  for (int32_t dy = 1; dy <= 4; ++dy) {
    env.requireRedEdge(map, ctx, {bx, by + dy, 7}, EdgeType::E, "left bar E");
    env.requireRedEdge(map, ctx, {bx + 8, by + dy, 7}, EdgeType::W, "right bar W");
  }
}

void testIncrementalLShapeUShapeSShapeAndCtrlEraseRevert(Real1098Env &env) {
  ChunkedMap map = makeGroundMap(&env.cd, 100, 32, 32, 2, 24);
  auto &reg = env.bs.getRegistry();
  auto &settings = env.bs.getSettingsService();
  settings.setStandardSize(0);
  settings.setAutoBorder(true);
  settings.setCarpetStackMode(false);
  DrawContext ctx{.brushSettings = &settings, .clientData = &env.cd,
                  .brushRegistry = &reg,
                  .ownerBrushId = reg.getBrushId(env.red)};

  constexpr int32_t ix = 6, iy = 14;
  const Position leg{ix, iy + 1, 7};
  Services::Autoborder::AutoborderEngine engine;
  auto requireBar = [&](int32_t dx0, int32_t dx1, EdgeType edge, const char *msg) {
    for (int32_t dx = dx0; dx <= dx1; ++dx) {
      env.requireRedEdge(map, ctx, {ix + dx, iy, 7}, edge, msg);
    }
  };
  auto requirePredBar = [&](const std::map<Position, std::vector<uint32_t>> &pred,
                            int32_t dx0, int32_t dx1, uint16_t id,
                            const char *msg) {
    for (int32_t dx = dx0; dx <= dx1; ++dx) {
      const Position p{ix + dx, iy, 7};
      require(pred.contains(p) && pred.at(p) == std::vector<uint32_t>{100u, id},
              msg);
    }
  };

  for (int32_t dx = 0; dx <= 6; ++dx) {
    applyPlanned(engine, map, reg, &env.cd, &settings, env.red, Mode::Draw,
                 {{ix + dx, iy, 7}});
  }
  requireBar(0, 6, EdgeType::Center, "Isolated line must start Center");

  std::vector<Position> runAffected{{ix, iy, 7}, {ix + 1, iy, 7}};
  env.red->expandStraightRunAffected(map, runAffected);
  for (int32_t dx = 2; dx <= 5; ++dx) {
    require(std::find(runAffected.begin(), runAffected.end(),
                      Position{ix + dx, iy, 7}) != runAffected.end(),
            "expandStraightRunAffected must walk interior straight-run tiles");
  }

  Services::Preview::AutoborderBrushPreviewProvider prev(
      env.red, &settings, &map, &reg, &env.cd);
  prev.updateCursorPosition(leg);
  const auto drawPred = captureAbsPreview(prev, leg);
  requirePredBar(drawPred, 0, 0, env.redId(EdgeType::CSE), "L-leg preview CSE");
  requirePredBar(drawPred, 1, 5, env.redId(EdgeType::S), "L-leg preview bar S");
  applyPlanned(engine, map, reg, &env.cd, &settings, env.red, Mode::Draw, {leg});
  requirePreviewEqLive(map, drawPred, "L-leg preview==commit mismatch");

  prev.updateModifiers(Modifiers::Ctrl);
  const auto erasePred = captureAbsPreview(prev, leg);
  require(erasePred.contains(leg) &&
              erasePred.at(leg) == std::vector<uint32_t>{100u},
          "Ctrl-erase preview must strip carpet leg");
  requirePredBar(erasePred, 0, 5, env.redId(EdgeType::Center),
                 "Ctrl-erase preview must revert bar to Center");
  applyPlanned(engine, map, reg, &env.cd, &settings, env.red, Mode::Erase, {leg});
  requireBar(0, 6, EdgeType::Center, "Ctrl-erase commit must revert bar to Center");
  requirePreviewEqLive(map, erasePred, "Ctrl-erase revert preview==commit mismatch");

  // U-shape vs S-shape conflicting endpoints
  applyPlanned(engine, map, reg, &env.cd, &settings, env.red, Mode::Draw,
               {leg, {ix + 6, iy + 1, 7}});
  requireBar(1, 5, EdgeType::S, "U-shape with two South legs must align S");
  applyPlanned(engine, map, reg, &env.cd, &settings, env.red, Mode::Erase,
               {{ix + 6, iy + 1, 7}});
  applyPlanned(engine, map, reg, &env.cd, &settings, env.red, Mode::Draw,
               {{ix + 6, iy - 1, 7}});
  env.requireRedEdge(map, ctx, {ix + 1, iy, 7}, EdgeType::S, "S-shape (1,0) S");
  env.requireRedEdge(map, ctx, {ix + 5, iy, 7}, EdgeType::N, "S-shape (5,0) N");
  requireBar(2, 4, EdgeType::Center, "S-shape conflicting middle stays Center");
  applyPlanned(engine, map, reg, &env.cd, &settings, env.red, Mode::Erase,
               {{ix + 6, iy - 1, 7}});
  requireBar(1, 5, EdgeType::S, "Erasing North leg restores L-shape S");
}

void testForeignCarpetPropagationAndBucketBorderize(Real1098Env &env) {
  ChunkedMap map = makeGroundMap(&env.cd, 100, 32, 32, 2, 24);
  auto &reg = env.bs.getRegistry();
  auto &settings = env.bs.getSettingsService();
  settings.setStandardSize(0);
  settings.setAutoBorder(true);
  settings.setCarpetStackMode(false);
  settings.setCarpetBrushEraseLike(false);
  DrawContext redCtx{.brushSettings = &settings, .clientData = &env.cd,
                     .brushRegistry = &reg,
                     .ownerBrushId = reg.getBrushId(env.red)};
  DrawContext blueCtx{.brushSettings = &settings, .clientData = &env.cd,
                      .brushRegistry = &reg,
                      .ownerBrushId = reg.getBrushId(env.blue)};

  constexpr int32_t ix = 6, iy = 14;
  const Position leg{ix, iy + 1, 7};
  Services::Autoborder::AutoborderEngine engine;
  auto requireBar = [&](int32_t dx0, int32_t dx1, EdgeType edge, const char *msg) {
    for (int32_t dx = dx0; dx <= dx1; ++dx) {
      env.requireRedEdge(map, redCtx, {ix + dx, iy, 7}, edge, msg);
    }
  };
  for (int32_t dx = 0; dx <= 6; ++dx) {
    applyPlanned(engine, map, reg, &env.cd, &settings, env.red, Mode::Draw,
                 {{ix + dx, iy, 7}});
  }
  applyPlanned(engine, map, reg, &env.cd, &settings, env.red, Mode::Draw, {leg});
  requireBar(1, 5, EdgeType::S, "L-shape precondition");

  // Foreign blue replace reverts red straight run (preview == commit)
  Services::Preview::AutoborderBrushPreviewProvider bluePrev(
      env.blue, &settings, &map, &reg, &env.cd);
  bluePrev.updateCursorPosition(leg);
  const auto repPred = captureAbsPreview(bluePrev, leg);
  applyPlanned(engine, map, reg, &env.cd, &settings, env.blue, Mode::Draw, {leg});
  require(env.blue->ownsItem(map.getTile(leg)->getItem(0)),
          "Foreign blue replace must overwrite red leg");
  requireBar(0, 6, EdgeType::Center, "Foreign replace must revert red straight run");
  requirePreviewEqLive(map, repPred, "Foreign replace preview==commit mismatch");

  // Foreign Ctrl-erase (eraseLike=false) + direct foreign undraw
  applyPlanned(engine, map, reg, &env.cd, &settings, env.red, Mode::Draw, {leg});
  bluePrev.updateModifiers(Modifiers::Ctrl);
  const auto erasePred = captureAbsPreview(bluePrev, leg);
  applyPlanned(engine, map, reg, &env.cd, &settings, env.blue, Mode::Erase, {leg});
  require(tileItemIds(map.getTile(leg)).empty(), "Foreign Ctrl-erase failed");
  requireBar(0, 6, EdgeType::Center, "Foreign Ctrl-erase must revert red run");
  requirePreviewEqLive(map, erasePred, "Foreign Ctrl-erase preview==commit mismatch");

  applyPlanned(engine, map, reg, &env.cd, &settings, env.red, Mode::Draw, {leg});
  env.blue->undraw(map, map.getTile(leg), blueCtx);
  require(tileItemIds(map.getTile(leg)).empty(), "Direct foreign undraw failed");
  requireBar(0, 6, EdgeType::Center, "Direct foreign undraw must revert red run");

  // Selection-masked CarpetTableFillStrategy + SelectionActions::borderizeTiles
  const std::array<Position, 1> singleMask{{leg}};
  Services::Map::Fill::CarpetTableFillStrategy fillStrategy;
  History::HistoryManager fillHist;
  const Services::Map::Fill::FillContext fillCtx{
      .map = &map, .registry = &reg, .brushSettings = &settings,
      .clientData = &env.cd, .brush = env.red, .seed = 19u,
      .autoBorder = true, .eraseMode = false};
  auto fillPlan = fillStrategy.plan(fillCtx, leg, singleMask);
  require(fillPlan.valid &&
              fillStrategy.apply(map, fillHist, fillCtx, std::move(fillPlan)).applied,
          "Selection-masked carpet fill must apply");
  requireBar(1, 5, EdgeType::S, "Selection-masked fill must propagate straight run");
  require(!fillHist.undo(&map, &env.cd.getItemDefinitionStore()).empty() &&
              tileItemIds(map.getTile(leg)).empty(),
          "Undo selection-masked fill failed");
  requireBar(0, 5, EdgeType::Center, "Undo fill must revert straight run");
  require(!fillHist.redo(&map, &env.cd.getItemDefinitionStore()).empty(),
          "Redo selection-masked fill failed");
  requireBar(1, 5, EdgeType::S, "Redo fill must restore straight run");

  map.getTile(leg)->clearItems();
  std::vector<Position> mutated;
  Services::Selection::SelectionActions::borderizeTiles(
      map, env.bs, singleMask, &mutated,
      {.expand_neighbors = true,
       .align_structures = true,
       .borderize_ground = false});
  requireBar(0, 5, EdgeType::Center, "borderizeTiles remove must revert run");
  map.getTile(leg)->addItem(
      makeTyped(env.cd, env.redId(EdgeType::Center), reg.getBrushId(env.red)));
  Services::Selection::SelectionActions::borderizeTiles(
      map, env.bs, singleMask, &mutated,
      {.expand_neighbors = true,
       .align_structures = true,
       .borderize_ground = false});
  requireBar(1, 5, EdgeType::S, "borderizeTiles add must propagate run");
}

void testExpandStraightRunDoesNotInflateSolidCarpetToRadius2() {
  Services::ClientDataService cd;
  std::vector<ItemDefinition> defs = {makeDef(100, ItemGroup::Ground)};
  for (uint16_t id = 4394; id <= 4402; ++id) defs.push_back(makeDef(id));
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));
  BrushRegistry reg;
  reg.setClientDataService(&cd);
  auto rPtr = make1098CarpetBrush(reg, "solid_check_carpet", 4394);
  auto *carpet = rPtr.get();
  reg.addBrush(std::move(rPtr));

  ChunkedMap map = makeGroundMap(&cd, 100);
  const BrushId bid = reg.getBrushId(carpet);
  // Paint a solid 5x5 block at (5..9, 5..9).
  for (int32_t y = 5; y <= 9; ++y) {
    for (int32_t x = 5; x <= 9; ++x) {
      map.getTile({x, y, 7})->addItemDirect(makeTyped(cd, 4398, bid));
    }
  }
  // Seed at (5, 7) has N, S, E, NE, SE neighbors -> NOT a straight run (W|E or N|S).
  // Calling expandStraightRunAffected MUST NOT push (6,7) or radius-2 tile (7,7)!
  std::vector<Position> affected{{5, 7, 7}};
  carpet->expandStraightRunAffected(map, affected);
  require(affected == std::vector<Position>{{5, 7, 7}},
          "expandStraightRunAffected must not inflate solid carpets to radius 2");

  // Also test from a 3x3 halo around (5, 7): unrelated solid tile (7, 7) (2 steps away)
  // must NEVER be pulled into affected!
  std::vector<Position> halo;
  for (int32_t dy = -1; dy <= 1; ++dy) {
    for (int32_t dx = -1; dx <= 1; ++dx) {
      halo.emplace_back(5 + dx, 7 + dy, 7);
    }
  }
  const size_t haloSize = halo.size();
  carpet->expandStraightRunAffected(map, halo);
  require(halo.size() == haloSize &&
              std::find(halo.begin(), halo.end(), Position{7, 7, 7}) == halo.end(),
          "Solid carpet 3x3 halo must not pull unrelated tile 2 steps away");

  // And on a real straight run (5..10, 15), expandStraightRunAffected walks ONLY
  // tiles with mask == (W|E) (6..9, 15) and stops before endpoint (10, 15) (mask == W).
  for (int32_t x = 5; x <= 10; ++x) {
    map.getTile({x, 15, 7})->addItemDirect(makeTyped(cd, 4398, bid));
  }
  std::vector<Position> runSeeds{{5, 15, 7}};
  carpet->expandStraightRunAffected(map, runSeeds);
  require(std::find(runSeeds.begin(), runSeeds.end(), Position{7, 15, 7}) !=
                  runSeeds.end() &&
              std::find(runSeeds.begin(), runSeeds.end(), Position{9, 15, 7}) !=
                  runSeeds.end() &&
              std::find(runSeeds.begin(), runSeeds.end(), Position{10, 15, 7}) ==
                  runSeeds.end(),
          "Straight-run walk must include (6..9,15) and stop before non-run endpoint (10,15)");
}

void testEraserBrushStraightRunOffVsStackedOn() {
  Services::ClientDataService cd;
  std::vector<ItemDefinition> defs = {makeDef(100, ItemGroup::Ground)};
  for (uint16_t id = 4394; id <= 4402; ++id) defs.push_back(makeDef(id));
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));
  BrushRegistry reg;
  reg.setClientDataService(&cd);
  auto rPtr = make1098CarpetBrush(reg, "eraser_run_carpet", 4394);
  auto *red = rPtr.get();
  reg.addBrush(std::move(rPtr));

  EraserBrush eraser;
  Services::Autoborder::AutoborderEngine engine;
  Services::BrushSettingsService settings;
  settings.setStandardSize(0);
  settings.setAutoBorder(true);

  // Case A: carpet_stack_mode = false -> EraserBrush expands & reverts straight run
  {
    settings.setCarpetStackMode(false);
    ChunkedMap map = makeGroundMap(&cd, 100);
    std::vector<Position> lShape;
    for (int32_t dx = 0; dx <= 6; ++dx) lShape.emplace_back(6 + dx, 6, 7);
    lShape.emplace_back(6, 7, 7);
    applyPlanned(engine, map, reg, &cd, &settings, red, Mode::Draw, lShape);
    require(tileItemIds(map.getTile({9, 6, 7})) == std::vector<uint16_t>{4395},
            "Precondition: L-shape bar (9,6) must be S (4395)");

    applyPlanned(engine, map, reg, &cd, &settings, &eraser, Mode::Draw,
                 {{6, 7, 7}});
    require(tileItemIds(map.getTile({6, 7, 7})).empty(),
            "EraserBrush must remove L-shape leg");
    for (int32_t dx = 0; dx <= 5; ++dx) {
      require(tileItemIds(map.getTile({6 + dx, 6, 7})) ==
                  std::vector<uint16_t>{4398},
              "EraserBrush with carpet_stack_mode=false must revert straight run to Center");
    }
  }

  // Case B: carpet_stack_mode = true -> EraserBrush preserves stacked neighbor carpets
  {
    settings.setCarpetStackMode(true);
    ChunkedMap map = makeGroundMap(&cd, 100);
    const BrushId redId = reg.getBrushId(red);
    map.getTile({6, 6, 7})->addItemDirect(makeTyped(cd, 4398, redId));
    auto *stackedNbr = map.getTile({7, 6, 7});
    stackedNbr->addItemDirect(makeTyped(cd, 4402, redId));
    stackedNbr->addItemDirect(makeTyped(cd, 4394, redId));

    applyPlanned(engine, map, reg, &cd, &settings, &eraser, Mode::Draw,
                 {{6, 6, 7}});
    require(tileItemIds(map.getTile({6, 6, 7})).empty() &&
                tileItemIds(stackedNbr) == std::vector<uint16_t>{4402, 4394},
            "EraserBrush with carpet_stack_mode=true must preserve stacked neighbor carpets");
  }
}

} // namespace

TME_TEST_MAIN(CarpetStraightRunTests) {
  try {
    const std::filesystem::path sourceRoot = CARPET_STRAIGHT_RUN_SOURCE_DIR;
    const std::filesystem::path dataPath1098 =
        sourceRoot.parent_path() / "data" / "1098";
    Real1098Env env(dataPath1098);
    testHollowRectangle1098Alignment(env);
    testIncrementalLShapeUShapeSShapeAndCtrlEraseRevert(env);
    testForeignCarpetPropagationAndBucketBorderize(env);
    testExpandStraightRunDoesNotInflateSolidCarpetToRadius2();
    testEraserBrushStraightRunOffVsStackedOn();
    std::cout << "CarpetStraightRunTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "CarpetStraightRunTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
