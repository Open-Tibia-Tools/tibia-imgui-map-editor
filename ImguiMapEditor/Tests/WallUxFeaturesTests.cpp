#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Rendering/Selection/BucketRegionPreview.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushDragShapes.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Brushes/Xml/BrushXmlReader.h"
#include "Services/BrushSettingsService.h"
#include "Services/Map/Fill/WallFillStrategy.h"
#include "Services/Map/WallMaterialSwap.h"
#include "Services/Preview/PreviewService.h"
#include "WallUxTestHelpers.h"
#include "Tests/TestEntry.h"
#include <filesystem>
#include <iostream>

namespace {

using namespace WallUxTests;

void testShiftDragDimensionBadge() {
  BrushRegistry reg;
  auto wbPtr = makeFullWall("badge_wall", 1000, reg);
  auto *wb = wbPtr.get();
  reg.addBrush(std::move(wbPtr));

  const auto m1 = computeGeometricDragMetrics(*wb, Services::BrushShape::Square,
                                              {10, 10, 7}, {10, 10, 7});
  require(m1.width == 1 && m1.height == 1 && m1.tileCount == 1,
          "1x1 Shift-drag metric mismatch");

  const auto mLine = computeGeometricDragMetrics(
      *wb, Services::BrushShape::Square, {10, 10, 7}, {15, 10, 7});
  require(mLine.width == 6 && mLine.height == 1 && mLine.tileCount == 6,
          "6x1 line Shift-drag metric mismatch");

  const auto mRect = computeGeometricDragMetrics(
      *wb, Services::BrushShape::Square, {10, 10, 7}, {15, 13, 7});
  require(mRect.width == 6 && mRect.height == 4 && mRect.tileCount == 16,
          "6x4 hollow WallBrush rect must have 16 perimeter tiles");

  const auto mClamp = computeGeometricDragMetrics(
      *wb, Services::BrushShape::Square, {0, 0, 7}, {500, 0, 7});
  require(mClamp.width == 257 && mClamp.height == 1,
          "Shift-drag span must clamp at 256 offset (width 257)");

  ChunkedMap map;
  map.createNew(40, 40, 1098);
  HistoryManager hist;
  Services::BrushSettingsService settings;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ::TestHarness::setTestBrush(ctrl, wb);

  ctrl.beginStroke(Modifiers::Shift, false);
  ctrl.continueStroke({10, 10, 7});
  ctrl.continueStroke({15, 13, 7});
  const auto drawBadge = ctrl.getActiveCursorBadge();
  require(drawBadge.has_value() && drawBadge->text == "6x4 (16)",
          "WallBrush Shift-drag badge must read '6x4 (16)'");
  require(ctrl.endStroke(false),
          "Shift-drag WallBrush commit must succeed");
  require(!ctrl.getActiveCursorBadge().has_value(),
          "Cursor badge must clear after endStroke");
  require(map.getTile({12, 11, 7}) == nullptr,
          "Shift-drag WallBrush must NOT fill interior with ground or walls");

  ctrl.beginStroke(Modifiers::Shift | Modifiers::Ctrl, true);
  ctrl.continueStroke({10, 10, 7});
  ctrl.continueStroke({15, 13, 7});
  const auto eraseBadge = ctrl.getActiveCursorBadge();
  require(eraseBadge.has_value() && eraseBadge->text == "6x4 (16) [Erase]",
          "Erase Shift-drag badge must include [Erase]");
  ctrl.cancelStroke();
  require(!ctrl.getActiveCursorBadge().has_value(),
          "Cursor badge must clear after cancelStroke");
}

void testWallMaterialSwap() {
  BrushRegistry reg;
  auto srcPtr = makeFullWall("swap_src", 2000, reg, true);
  auto dstPtr = makeFullWall("swap_dst", 2100, reg, true);
  auto fencePtr = makeFullWall("swap_fence", 2200, reg, false);
  auto limitedPtr = makeFullWall("swap_limited", 2300, reg, false);
  auto decoPtr = std::make_unique<WallDecorationBrush>("swap_deco", 2400, reg);
  decoPtr->addWallItem(WallAlign::Horizontal, 2406, 10);
  srcPtr->addFriendName("swap_fence");
  fencePtr->addFriendName("swap_src");

  auto *src = srcPtr.get();
  auto *dst = dstPtr.get();
  auto *fence = fencePtr.get();
  auto *limited = limitedPtr.get();
  auto *deco = decoPtr.get();
  reg.addBrush(std::move(srcPtr));
  reg.addBrush(std::move(dstPtr));
  reg.addBrush(std::move(fencePtr));
  reg.addBrush(std::move(limitedPtr));
  reg.addBrush(std::move(decoPtr));

  ChunkedMap map;
  map.createNew(40, 40, 1098);
  buildRoom(map, reg, *src, 10, 10, 15, 14);
  map.getOrCreateTile({16, 12, 7})->addItemDirect(makeOwned(reg, *fence, 2206));
  fence->rebuildTile(map, {16, 12, 7});

  ItemType groundType;
  groundType.group = ItemGroup::Ground;
  ItemType hangType;
  hangType.flags = ItemFlag::IsHangable;

  auto *tNorm = map.getTile({11, 10, 7});
  tNorm->clearItems();
  auto dNorm = makeOwned(reg, *src, 2050);
  dNorm->setDoorId(2);
  dNorm->setActionId(123);
  dNorm->setUniqueId(456);
  dNorm->setText("hello");
  dNorm->setDescription("desc");
  tNorm->addItemDirect(std::move(dNorm));
  tNorm->addItemDirect(makeOwned(reg, *deco, 2406));
  auto hang = std::make_unique<Item>(888);
  hang->setType(&hangType);
  tNorm->addItemDirect(std::move(hang));
  tNorm->emplaceGround(101, &groundType);
  tNorm->addItemDirect(std::make_unique<Item>(998));

  auto *tLock = map.getTile({12, 10, 7});
  tLock->clearItems();
  tLock->addItemDirect(makeOwned(reg, *src, 2052));

  auto *tArch1 = map.getTile({13, 10, 7});
  tArch1->clearItems();
  tArch1->addItemDirect(makeOwned(reg, *src, 2057));
  auto *tArch2 = map.getTile({14, 10, 7});
  tArch2->clearItems();
  tArch2->addItemDirect(makeOwned(reg, *src, 2058));

  require(!Services::Map::planWallMaterialSwap(map, reg, {10, 10, 7}, *src).valid,
          "Same-material wall swap must be invalid/no-op");

  const auto limitedPlan =
      Services::Map::planWallMaterialSwap(map, reg, {10, 10, 7}, *limited);
  require(limitedPlan.valid && limitedPlan.preservedUnmappedDoors >= 4,
          "Target without doors must preserve unmapped doors");

  HistoryManager hist;
  Services::BrushSettingsService settings;
  Services::Preview::PreviewService preview;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&preview);
  AppLogic::CanvasModeCoordinator mode(ctrl);
  ::TestHarness::setTestBrush(ctrl, dst);

  require(mode.toggleBucketMode() && ctrl.isBucketMode(),
          "Ctrl+D on WallBrush must activate Bucket WallSwap mode");
  Rendering::BucketRegionPreviewCache wCache;
  Rendering::BucketPreviewRequest wReq;
  wReq.map = &map;
  wReq.registry = &reg;
  wReq.brush_settings = &settings;
  wReq.brush = dst;
  wReq.cursor_pos = {10, 10, 7};
  wReq.viewport_bounds = {0, 0, 39, 39};
  Rendering::BucketRegionPreview::update(wReq, wCache);
  const uint64_t revA = wCache.preview.revision;
  wReq.cursor_pos = {11, 10, 7};
  Rendering::BucketRegionPreview::update(wReq, wCache);
  require(wCache.preview.valid && wCache.preview.total_matched_count == 18 &&
              wCache.preview.revision == revA,
          "WallSwap component must cover 18 tiles without bleeding and reuse cache");
  ctrl.setBucketCursorHint(Core::CanvasCursorSpec{
      .kind = Core::CanvasCursorKind::Bucket,
      .badgeText = wCache.preview.badge_text,
      .badgeAccentArgb = wCache.preview.badge_accent_argb});
  const auto badge = ctrl.getActiveCursorBadge();
  require(badge.has_value() &&
              badge->text.find("Swap -> swap_dst") != std::string::npos,
          "WallSwap badge must display target brush");

  mode.toggleBucketMode();
  require(!ctrl.isBucketMode(),
          "Second Ctrl+D must toggle Bucket mode OFF");

  require(mode.toggleBucketMode() && ctrl.confirmBucketAt({10, 10, 7}),
          "Confirming WallSwap preview must succeed");
  require(ctrl.isBucketMode(),
          "Persistent Bucket mode must remain active after confirm");
  mode.cancelBucketMode();
  require(!ctrl.isBucketMode(),
          "cancelBucketMode must exit back to Paint mode");
  const auto *swappedDoor = findItemById(map.getTile({11, 10, 7}), 2150);
  require(swappedDoor && swappedDoor->getDoorId() == 2 &&
              swappedDoor->getActionId() == 123 &&
              swappedDoor->getUniqueId() == 456 &&
              swappedDoor->getText() == "hello" &&
              swappedDoor->getDescription() == "desc",
          "WallSwap must preserve all door metadata");
  require(hasId(map.getTile({12, 10, 7}), 2152) &&
              hasId(map.getTile({13, 10, 7}), 2157) &&
              hasId(map.getTile({14, 10, 7}), 2158),
          "WallSwap must map locked door and both double-archway pillars");
  require(hasId(map.getTile({11, 10, 7}), 2406) &&
              hasId(map.getTile({11, 10, 7}), 888) &&
              hasId(map.getTile({11, 10, 7}), 998) &&
              map.getTile({11, 10, 7})->hasGround(),
          "WallSwap must preserve deco, hangable, ground, and furniture");
  require(hasAnyWallOfBrush(map.getTile({16, 12, 7}), *fence, reg),
          "WallSwap must not overwrite adjacent different-material fence");
  require(!hist.undo(&map).empty() && hasId(map.getTile({11, 10, 7}), 2050),
          "WallSwap undo must restore original building");

  // GroundBrush Ctrl+D enters persistent Bucket mode with live preview.
  auto g1 = std::make_unique<GroundBrush>("g_src", 500, reg);
  g1->addGroundItem(500, 10);
  auto g2 = std::make_unique<GroundBrush>("g_dst", 501, reg);
  g2->addGroundItem(501, 10);
  auto *g2p = g2.get();
  reg.addBrush(std::move(g1));
  reg.addBrush(std::move(g2));
  ChunkedMap gmap;
  gmap.createNew(16, 16, 1098);
  gmap.getOrCreateTile({5, 5, 7})->emplaceGround(500, nullptr);
  ctrl.initialize(&gmap, &hist, nullptr);
  ctrl.setBrushRegistry(&reg);
  ::TestHarness::setTestBrush(ctrl, g2p);
  require(mode.toggleBucketMode() && ctrl.isBucketMode(),
          "GroundBrush Ctrl+D must enter Bucket mode with live preview");
  require(ctrl.confirmBucketAt({5, 5, 7}) &&
              gmap.getTile({5, 5, 7})->getGround()->getServerId() == 501,
          "GroundBrush Bucket confirm must apply flood fill");
  require(ctrl.isBucketMode(),
          "GroundBrush Bucket must stay active after confirm");
  mode.cancelBucketMode();

  // Real data/1098/brushes/brushes.xml swap: stone wall -> brick wall.
  const std::filesystem::path xml1098 =
      std::filesystem::path(WALL_UX_SOURCE_DIR).parent_path() / "data" /
      "1098" / "brushes" / "brushes.xml";
  BrushRegistry r1098;
  Brushes::Xml::BrushXmlReader rd1098({.brushRegistry = &r1098});
  require(rd1098.loadFile(xml1098), "Failed to load 1098 brushes.xml");
  auto *stone = dynamic_cast<WallBrush *>(r1098.getBrush("stone wall"));
  auto *brick = dynamic_cast<WallBrush *>(r1098.getBrush("brick wall"));
  auto *plant = dynamic_cast<WallDecorationBrush *>(r1098.getBrush("plant wall"));
  require(stone && brick && plant, "1098 stone/brick/plant brushes missing");

  ChunkedMap realMap;
  realMap.createNew(32, 32, 1098);
  buildRoom(realMap, r1098, *stone, 10, 10, 13, 13);
  realMap.getTile({11, 10, 7})->clearItems();
  realMap.getTile({11, 10, 7})->addItemDirect(makeOwned(r1098, *stone, 6253));
  realMap.getTile({11, 10, 7})->addItemDirect(makeOwned(r1098, *plant, 6234));
  realMap.getTile({12, 10, 7})->clearItems();
  realMap.getTile({12, 10, 7})->addItemDirect(makeOwned(r1098, *stone, 6252));

  Services::Map::Fill::WallFillStrategy wallFill;
  auto applyWallSwapViaStrategy =
      [&](ChunkedMap &targetMap, HistoryManager &targetHist,
          const WallBrush &targetBrush, const Position &startPos) {
        Services::Map::Fill::FillContext fillCtx{
            .map = &targetMap,
            .registry = &r1098,
            .brush = &targetBrush,
            .seed = 0u,
            .autoBorder = true,
        };
        auto fillPlan = wallFill.plan(fillCtx, startPos, {});
        return wallFill.apply(targetMap, targetHist, fillCtx,
                              std::move(fillPlan));
      };

  const auto realPlan =
      Services::Map::planWallMaterialSwap(realMap, r1098, {10, 10, 7}, *brick);
  require(realPlan.valid && realPlan.swappedDoors == 2,
          "1098 stone->brick swap must swap unlocked and locked doors");
  HistoryManager realHist;
  require(applyWallSwapViaStrategy(realMap, realHist, *brick, {10, 10, 7}).applied,
          "1098 swap apply failed");
  require(hasId(realMap.getTile({11, 10, 7}), 5099) &&
              hasId(realMap.getTile({11, 10, 7}), 6234) &&
              hasId(realMap.getTile({12, 10, 7}), 5098),
          "1098 swap must map 6253->5099, 6252->5098 and keep plant wall 6234");
  require(!realHist.undo(&realMap).empty() &&
              hasId(realMap.getTile({11, 10, 7}), 6253),
          "1098 swap undo must restore stone wall door 6253");

  // Redirect-based archway swap: brick wall <-> damaged plaster wall.
  auto *dmgPlaster =
      dynamic_cast<WallBrush *>(r1098.getBrush("damaged plaster wall"));
  require(dmgPlaster != nullptr, "1098 damaged plaster wall missing");
  ChunkedMap archMap;
  archMap.createNew(32, 32, 1098);
  buildRoom(archMap, r1098, *brick, 10, 10, 14, 13);
  archMap.getTile({11, 10, 7})->clearItems();
  archMap.getTile({11, 10, 7})->addItemDirect(makeOwned(r1098, *brick, 1207));
  archMap.getTile({12, 10, 7})->clearItems();
  archMap.getTile({12, 10, 7})->addItemDirect(makeOwned(r1098, *brick, 1208));
  const auto archPlan = Services::Map::planWallMaterialSwap(
      archMap, r1098, {10, 10, 7}, *dmgPlaster);
  require(archPlan.valid && archPlan.swappedDoors == 2 &&
              archPlan.preservedUnmappedDoors == 0,
          "Redirect swap into damaged plaster wall must map both archways");
  HistoryManager archHist;
  require(applyWallSwapViaStrategy(archMap, archHist, *dmgPlaster, {10, 10, 7}).applied &&
              hasId(archMap.getTile({11, 10, 7}), 1215) &&
              hasId(archMap.getTile({12, 10, 7}), 1216),
          "damaged plaster wall redirect must map 1207->1215 and 1208->1216");
  require(applyWallSwapViaStrategy(archMap, archHist, *brick, {10, 10, 7}).applied &&
              hasId(archMap.getTile({11, 10, 7}), 1207) &&
              hasId(archMap.getTile({12, 10, 7}), 1208),
          "Swap back from redirect brush must map 1215->1207 and 1216->1208");

  // Connected wall > 256-tile Chebyshev radius sets capped=true.
  ChunkedMap longMap;
  longMap.createNew(400, 32, 1098);
  for (int32_t x = 10; x < 310; ++x) {
    longMap.getOrCreateTile({x, 10, 7})->addItemDirect(
        makeOwned(r1098, *stone, 6241));
  }
  const auto radPlan =
      Services::Map::planWallMaterialSwap(longMap, r1098, {10, 10, 7}, *brick);
  require(radPlan.valid && radPlan.capped &&
              radPlan.componentPositions.size() == 257,
          "WallMaterialSwap beyond 256-tile radius must set capped=true");
}

} // namespace

TME_TEST_MAIN(WallUxFeaturesTests) {
  try {
    testShiftDragDimensionBadge();
    testWallMaterialSwap();
    std::cout << "WallUxFeaturesTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "WallUxFeaturesTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
