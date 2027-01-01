#include "Rendering/Selection/ActiveStrokeSilhouetteBuilder.h"
#include "Rendering/Selection/StrokeAlertTileOverrideProvider.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Core/HighlightSettings.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Presentation/Overlays/PreviewOverlay.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/ActiveStrokeDiffTracker.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Preview/PreviewTileOverrideProvider.h"
#include "Services/ViewSettings.h"
#include "Tests/MockSpriteSource.h"
#include "Tests/SilhouetteTestHelpers.h"
#include "Tests/TestBrushModeHelper.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestEntry.h"
#include <array>
#include <cstdint>
#include <imgui.h>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using Rendering::ActiveStrokeSilhouetteBuilder;
using Rendering::ActiveStrokeSilhouetteCache;
using Rendering::ActiveStrokeSilhouetteRequest;
using Rendering::ActiveStrokeSilhouetteResult;
using Rendering::ActiveStrokeSilhouetteTier;
using Rendering::PreviewAlertKind;
using Rendering::UnifiedMaskData;
using Domain::ChunkedMap;
using Domain::History::HistoryManager;
using Domain::ItemDefinition;
using Domain::ItemGroup;
using Domain::Position;
using Presentation::PreviewOverlay;
using Presentation::PreviewRenderRequest;
using Services::BrushSettingsService;
using Services::ClientDataService;
using Services::SpriteManager;
using Services::ViewSettings;
using Services::Preview::ActiveStrokeDiffTracker;
using Services::Preview::PreviewItemRole;
using Services::Preview::PreviewService;
using Services::Preview::PreviewStyle;
using Services::Preview::PreviewTileData;
using Services::Preview::PreviewTileOverrideProvider;
using TestSupport::addItemToTile;
using TestSupport::countMaskBits;
using TestSupport::makeDef;
using TestSupport::makeSimpleDef;
using TestSupport::MockSpriteSource;
using TestSupport::require;
using TestSupport::sampleWorldRel;

struct StrokeTestRig {
  std::shared_ptr<MockSpriteSource> src = std::make_shared<MockSpriteSource>();
  std::unique_ptr<SpriteManager> sm;
  ClientDataService cd;
  ChunkedMap map;
  HistoryManager history;
  Brushes::BrushRegistry reg;
  BrushSettingsService bsettings;
  PreviewService preview_service;
  Brushes::BrushController controller;
  Brushes::GroundBrush *dirt = nullptr;
  Brushes::GroundBrush *grass = nullptr;

  StrokeTestRig() {
    src->addSolid(1001);               // Dirt ground (32x32)
    src->addSolid(1002);               // Grass ground (32x32)
    src->addRect(1011, 26, 0, 32, 32); // Grass border E (right 6x32)
    src->addRect(1012, 0, 0, 6, 32);   // Grass border W (left 6x32)
    src->addRect(1013, 0, 0, 32, 6);   // Grass border N (top 32x6)
    src->addRect(1014, 0, 26, 32, 32); // Grass border S (bottom 32x6)
    src->addRect(1004, 8, 8, 24, 24);  // Oak Tree / Bush (16x16 = 256px)
    src->addRect(1005, 16, 0, 32, 32); // Right-half Pillar (16x32 = 512px)

    sm = std::make_unique<SpriteManager>(src);
    for (uint32_t sid :
         {1001u, 1002u, 1011u, 1012u, 1013u, 1014u, 1004u, 1005u}) {
      require(sm->ensureAlphaMaskLoaded(sid), "preload stroke sprite failed");
    }

    ItemDefinition onBottomFull = makeSimpleDef(160, ItemGroup::None, 1001u, true);
    ItemDefinition onTopCanopy = makeSimpleDef(210, ItemGroup::None, 1004u);
    onTopCanopy.flags = Domain::ItemFlag::OnTop;
    ItemDefinition techDef{};
    techDef.server_id = techDef.client_id = 9999;
    techDef.group = ItemGroup::None; // empty sprite_ids -> synthetic indicator

    cd.getMutableItemDefinitionStore().setItems({
        makeSimpleDef(100, ItemGroup::Ground, 1001u),
        makeSimpleDef(101, ItemGroup::Ground, 1002u),
        makeSimpleDef(151, ItemGroup::None, 1011u, true),
        makeSimpleDef(152, ItemGroup::None, 1012u, true),
        makeSimpleDef(153, ItemGroup::None, 1013u, true),
        makeSimpleDef(154, ItemGroup::None, 1014u, true),
        onBottomFull,
        makeSimpleDef(200, ItemGroup::None, 1004u),
        makeSimpleDef(201, ItemGroup::None, 1005u),
        makeSimpleDef(202, ItemGroup::None, 1001u),
        onTopCanopy,
        techDef,
    });

    map.createNew(128, 128, 1098);
    reg.setClientDataService(&cd);

    auto dirtB = std::make_unique<Brushes::GroundBrush>("dirt", 100, reg);
    dirt = dirtB.get();
    dirt->addGroundItem(100, 10);
    dirt->setZOrder(100);
    reg.addBrush(std::move(dirtB));

    auto grassB = std::make_unique<Brushes::GroundBrush>("grass", 101, reg);
    grass = grassB.get();
    grass->addGroundItem(101, 10);
    grass->setZOrder(200);
    Brushes::BorderBlock gb;
    gb.setTemplateId(1u);
    gb.addItem(Brushes::EdgeType::E, 151u, 1u);
    gb.addItem(Brushes::EdgeType::W, 152u, 1u);
    gb.addItem(Brushes::EdgeType::N, 153u, 1u);
    gb.addItem(Brushes::EdgeType::S, 154u, 1u);
    reg.registerBorderTemplate(1u, gb);
    grass->addBorderRule({gb, true, false, "", "", false});
    reg.addBrush(std::move(grassB));

    bsettings.setStandardSize(0); // 1x1
    bsettings.setAutoBorder(true);
    controller.initialize(&map, &history, &cd);
    controller.setBrushRegistry(&reg);
    controller.setBrushSettingsService(&bsettings);
    controller.setPreviewService(&preview_service);
  }
};

// 1) U-shaped multi-step Ground stroke: continuous merged Gold contour, zero
//    internal tile '+' seams, crisp outer borders, and 2.5D upright occlusion.
void testUShapedGroundStrokeMergedContourAnd25dOcclusion() {
  StrokeTestRig rig;
  for (int32_t y = 8; y <= 16; ++y) {
    for (int32_t x = 8; x <= 16; ++x) {
      addItemToTile(rig.map, rig.cd, {x, y, 7}, 101u, true);
    }
  }
  // Upright 16x16 Oak Tree standing on (12, 12) in the middle of the U bar.
  addItemToTile(rig.map, rig.cd, {12, 12, 7}, 200u, false);

  TestHarness::setTestBrush(rig.controller, rig.dirt);
  rig.controller.beginStroke(0u, false);
  const std::array<Position, 7> u_path{{
      {10, 10, 7}, {10, 11, 7}, {10, 12, 7}, {11, 12, 7},
      {12, 12, 7}, {13, 12, 7}, {14, 12, 7},
  }};
  for (const Position &p : u_path) {
    rig.controller.continueStroke(p);
  }

  auto &tracker = rig.preview_service.getActiveStrokeTracker();
  require(tracker.isActive() && tracker.hasChanges() &&
              tracker.hasAnyPrimary() && !tracker.hasAnyAlert(),
          "U-shaped Ground drag must populate ActiveStrokeDiffTracker Primary");

  ViewSettings vs;
  ActiveStrokeSilhouetteRequest req{
      .map = &rig.map,
      .tracker = &tracker,
      .client_data = &rig.cd,
      .sprite_manager = rig.sm.get(),
      .view_settings = &vs,
      .active_floor = 7,
      .zoom = 1.0f,
  };
  ActiveStrokeSilhouetteResult out;
  ActiveStrokeSilhouetteBuilder::build(req, out);

  require(out.active && out.has_primary && !out.has_alert &&
              out.tier == ActiveStrokeSilhouetteTier::UnclippedSprite &&
              out.primary.mask.step == 1 && out.primary.mask.isValid(),
          "U-shaped stroke must emit crisp step=1 UnclippedSprite Gold mask");

  size_t vis = 0, occ = 0;
  countMaskBits(out.primary.mask, vis, occ);
  // 7 Dirt tiles (7*1024 = 7168px) minus 16x16 Oak Tree (256px) occluded = 6912 vis / 256 occ.
  require(vis == 6912u && occ == 256u,
          "U-shaped stroke must yield 6912 visible / 256 tree-occluded px (got " +
              std::to_string(vis) + "/" + std::to_string(occ) + ")");

  // Origin is first touched tile (10, 10, 7):
  // Adjacent tiles (10,12) [x=0..31, y=64..95] and (11,12) [x=32..63, y=64..95]
  // share boundary x=31|32 -> ZERO internal seam edge bits!
  require((sampleWorldRel(out.primary.mask, 31, 80) &
           UnifiedMaskData::kBitEdgeRight) == 0u &&
              (sampleWorldRel(out.primary.mask, 32, 80) &
               UnifiedMaskData::kBitEdgeLeft) == 0u,
          "Adjacent painted tiles in U-shape must merge with 0 internal seam");
  // Vertical leg seam between (10,10) [y=0..31] and (10,11) [y=32..63]: 0 seam!
  require((sampleWorldRel(out.primary.mask, 16, 31) &
           UnifiedMaskData::kBitEdgeBot) == 0u &&
              (sampleWorldRel(out.primary.mask, 16, 32) &
               UnifiedMaskData::kBitEdgeTop) == 0u,
          "Vertical leg tiles in U-shape must merge with 0 internal seam");
  // Exterior left edge of (10,10) must emit kBitEdgeLeft; tree center at (12,12)
  // [x=64+16=80, y=64+16=80] must be strictly kBitOccluded!
  require((sampleWorldRel(out.primary.mask, 0, 16) &
           UnifiedMaskData::kBitEdgeLeft) != 0u,
          "Outer edge of U-shape must emit crisp Gold contour");
  require((sampleWorldRel(out.primary.mask, 80, 80) & 0x03u) ==
              UnifiedMaskData::kBitOccluded,
          "Oak Tree on (12,12) must strictly occlude Dirt beneath it");

  rig.controller.endStroke();
}

// 2) Large viewport-clipped stroke (>32 tiles): step=1 inside viewport clip,
//    shared Pass 1 / Pass 2 grid alignment, plus Tier 3 far-zoom LOD.
void testLargeViewportClippedStrokeSharedAlignmentAndLod() {
  StrokeTestRig rig;
  // Populate 40-tile-wide strip [10..49] x [10..11] with Grass + borders so
  // Ctrl+Erase of row y=10 removes 40 Grass tiles (Alert) AND adds borders on
  // row y=11 (Primary) -> 1280px wide (> kUnclippedMaxWorldDim = 1024px)!
  for (int32_t y = 9; y <= 12; ++y) {
    for (int32_t x = 9; x <= 50; ++x) {
      addItemToTile(rig.map, rig.cd, {x, y, 7}, 101u, true);
    }
  }
  for (int32_t x = 10; x <= 49; ++x) {
    // Also place dirt ground on y=11 so borders are added on y=11 during erase.
    addItemToTile(rig.map, rig.cd, {x, 11, 7}, 100u, true);
  }

  TestHarness::setTestBrush(rig.controller, rig.grass);
  rig.controller.beginStroke(Brushes::Modifiers::Ctrl, true);
  for (int32_t x = 10; x <= 49; ++x) {
    rig.controller.continueStroke({x, 10, 7});
  }

  auto &tracker = rig.preview_service.getActiveStrokeTracker();
  require(tracker.isActive() && tracker.hasChanges() && tracker.hasAnyAlert(),
          "40-tile Ctrl+Erase must populate ActiveStrokeDiffTracker");

  // Also inject a Primary neighbor tile across y=11 in a second direct tracker
  // check to guarantee BOTH Pass 1 (Primary) and Pass 2 (Alert) are active
  // simultaneously across >32 tiles!
  ActiveStrokeDiffTracker dual_tracker;
  HistoryManager hist2;
  ChunkedMap map2;
  map2.createNew(128, 128, 1098);
  for (int32_t x = 10; x <= 49; ++x) {
    addItemToTile(map2, rig.cd, {x, 10, 7}, 101u, true);
    addItemToTile(map2, rig.cd, {x, 11, 7}, 100u, true);
  }
  hist2.beginOperation("DualErase", Domain::History::ActionType::Draw);
  dual_tracker.beginStroke(Brushes::BrushType::Ground, true, &map2, &hist2,
                           &rig.cd);
  std::vector<Position> changed;
  std::vector<Position> painted;
  for (int32_t x = 10; x <= 49; ++x) {
    const Position p0{x, 10, 7};
    const Position p1{x, 11, 7};
    hist2.recordTileBefore(p0, map2.getTile(p0));
    hist2.recordTileBefore(p1, map2.getTile(p1));
    map2.removeTile(p0); // erased ground -> Alert
    addItemToTile(map2, rig.cd, p1, 153u, false); // added repair border -> Primary
    changed.push_back(p0);
    changed.push_back(p1);
    painted.push_back(p0);
  }
  dual_tracker.onTilesMutated(changed, painted);
  require(dual_tracker.hasAnyPrimary() && dual_tracker.hasAnyAlert(),
          "Dual >32-tile erase tracker must have both Primary and Alert");

  ViewSettings vs;
  // Viewport clip covering tiles [16..27] (12 tiles = 384px wide)
  ActiveStrokeSilhouetteRequest req{
      .map = &map2,
      .tracker = &dual_tracker,
      .client_data = &rig.cd,
      .sprite_manager = rig.sm.get(),
      .view_settings = &vs,
      .active_floor = 7,
      .zoom = 1.0f,
      .has_viewport_clip_world_px = true,
      .vp_clip_min_x = 16 * 32,
      .vp_clip_min_y = 8 * 32,
      .vp_clip_max_x = 28 * 32,
      .vp_clip_max_y = 14 * 32,
  };
  ActiveStrokeSilhouetteResult out;
  ActiveStrokeSilhouetteBuilder::build(req, out);

  require(out.active &&
              out.tier == ActiveStrokeSilhouetteTier::ViewportClippedSprite &&
              out.has_primary && out.has_alert,
          "40-tile stroke with viewport clip must use Tier 2 ViewportClippedSprite");
  require(out.primary.mask.step == 1 && out.alert.mask.step == 1 &&
              out.primary.mask.origin == out.alert.mask.origin,
          "Viewport-clipped Pass 1 & Pass 2 must stay step=1 with shared origin");
  require(out.primary.mask.width <= 384 && out.alert.mask.width <= 384,
          "Viewport-clipped masks must be bounded by clip width (<=384px)");

  // Far zoom (tile_px = 6.4 < 8.0) -> Tier 3 PerimeterAndWashLod!
  req.zoom = 0.20f;
  ActiveStrokeSilhouetteBuilder::build(req, out);
  require(out.active &&
              out.tier == ActiveStrokeSilhouetteTier::PerimeterAndWashLod &&
              !out.has_primary && !out.has_alert,
          "Far zoom (tile_px < 8px) must drop cleanly to Tier 3 PerimeterAndWashLod");

  hist2.endOperation(&map2);
  rig.controller.endStroke();
}

// 3) Erase drag stroke: merged Red silhouettes across erased tiles, live
//    surviving upright occlusion, and is_deleted_to_void synthetic solid tiles.
void testEraseDragStrokeMergedRedOcclusionAndDeletedToVoid() {
  StrokeTestRig rig;
  // (10,10): Grass + Bush (erased) + Right-half Pillar (surviving occluder!)
  // Bush [8..24)x[8..24) overlaps Pillar [16..32)x[0..32) on [16..24)x[8..24) = 128px!
  addItemToTile(rig.map, rig.cd, {10, 10, 7}, 101u, true);
  addItemToTile(rig.map, rig.cd, {10, 10, 7}, 200u, false);
  addItemToTile(rig.map, rig.cd, {10, 10, 7}, 201u, false);
  // (11,10): Grass + Bush (erased, unoccluded = 256px)
  addItemToTile(rig.map, rig.cd, {11, 10, 7}, 101u, true);
  addItemToTile(rig.map, rig.cd, {11, 10, 7}, 200u, false);
  // (12,10): Technical/unknown item 9999 only -> erased to void (synthetic 1024px)
  addItemToTile(rig.map, rig.cd, {12, 10, 7}, 9999u, false);

  ActiveStrokeDiffTracker tracker;
  rig.history.beginOperation("EraseStroke", Domain::History::ActionType::Draw);
  tracker.beginStroke(Brushes::BrushType::Eraser, true, &rig.map, &rig.history,
                      &rig.cd);
  const std::array<Position, 3> positions{{
      {10, 10, 7}, {11, 10, 7}, {12, 10, 7},
  }};
  for (const Position &p : positions) {
    rig.history.recordTileBefore(p, rig.map.getTile(p));
  }
  // Remove Bush (index 0) from (10,10) leaving Grass + Pillar surviving:
  (void)rig.map.getTile({10, 10, 7})->removeItem(0u);
  // Remove Bush (index 0) from (11,10) leaving Grass surviving:
  (void)rig.map.getTile({11, 10, 7})->removeItem(0u);
  // Delete (12,10) completely to void:
  rig.map.removeTile({12, 10, 7});
  tracker.onTilesMutated(positions, positions);

  const auto *t12 = tracker.findTile({12, 10, 7});
  require(t12 != nullptr && t12->is_deleted_to_void && t12->has_alert,
          "(12,10) must be tracked as is_deleted_to_void alert");

  ViewSettings vs;
  ActiveStrokeSilhouetteRequest req{
      .map = &rig.map,
      .tracker = &tracker,
      .client_data = &rig.cd,
      .sprite_manager = rig.sm.get(),
      .view_settings = &vs,
      .active_floor = 7,
      .zoom = 1.0f,
  };
  ActiveStrokeSilhouetteResult out;
  ActiveStrokeSilhouetteBuilder::build(req, out);

  require(out.active && !out.has_primary && out.has_alert &&
              out.alert_kind == PreviewAlertKind::DoomedEntities,
          "Erase stroke must emit Red Alert DoomedEntities mask");
  size_t a_vis = 0, a_occ = 0;
  countMaskBits(out.alert.mask, a_vis, a_occ);
  // (10,10): 128 vis / 128 occ (pillar) + (11,10): 256 vis + (12,10): 1024 vis (synthetic)
  require(a_vis == (128u + 256u + 1024u) && a_occ == 128u,
          "Erase drag must yield 1408 vis / 128 pillar-occluded Red px (got " +
              std::to_string(a_vis) + "/" + std::to_string(a_occ) + ")");
  require((sampleWorldRel(out.alert.mask, 20, 16) & 0x03u) ==
              UnifiedMaskData::kBitOccluded,
          "Surviving right-half Pillar on (10,10) must occlude erased Bush");
  require((sampleWorldRel(out.alert.mask, 10, 16) & 0x03u) ==
              UnifiedMaskData::kBitVisible,
          "Unoccluded left half of erased Bush on (10,10) must be visible");
  require((sampleWorldRel(out.alert.mask, 70, 16) & 0x03u) ==
              UnifiedMaskData::kBitVisible,
          "Deleted-to-void synthetic tile (12,10) must emit solid 32x32 Red tile");

  rig.history.endOperation(&rig.map);
}

// 4) Cache stability across unchanged stroke_diff_revision + pan-invariance +
//    clean revert to normal hover preview after endStroke().
void testCacheStabilityAndCleanRevertAfterEndStroke() {
  StrokeTestRig rig;
  for (int32_t y = 8; y <= 14; ++y) {
    for (int32_t x = 8; x <= 14; ++x) {
      addItemToTile(rig.map, rig.cd, {x, y, 7}, 101u, true);
    }
  }

  TestHarness::setTestBrush(rig.controller, rig.dirt);
  rig.controller.beginStroke(0u, false);
  rig.controller.continueStroke({10, 10, 7});
  rig.controller.continueStroke({11, 10, 7});

  auto &tracker = rig.preview_service.getActiveStrokeTracker();
  const uint64_t rev_after_paint = tracker.getRevision();
  ViewSettings vs;
  ActiveStrokeSilhouetteCache cache;
  ActiveStrokeSilhouetteRequest req{
      .map = &rig.map,
      .tracker = &tracker,
      .client_data = &rig.cd,
      .sprite_manager = rig.sm.get(),
      .view_settings = &vs,
      .active_floor = 7,
      .zoom = 1.0f,
      .has_viewport_clip_world_px = true,
      .vp_clip_min_x = 0,
      .vp_clip_min_y = 0,
      .vp_clip_max_x = 640,
      .vp_clip_max_y = 480,
      .map_mutation_epoch = 1u,
  };

  const auto &f1 = ActiveStrokeSilhouetteBuilder::updateCached(req, cache);
  require(f1.active && f1.has_primary &&
              f1.tier == ActiveStrokeSilhouetteTier::UnclippedSprite,
          "Initial cached active-stroke build must succeed");
  const uint64_t mask_rev_1 = f1.primary.mask.revision;

  // Looping brush back over already-painted (10,10) must not change tracker
  // revision, and panning in Tier 1 must hit cache with 0 rebuilds!
  rig.controller.continueStroke({10, 10, 7});
  require(tracker.getRevision() == rev_after_paint,
          "Loop-back over already-painted tile must not bump stroke revision");
  req.vp_clip_min_x = 128;
  req.vp_clip_max_x = 768;
  const auto &f2 = ActiveStrokeSilhouetteBuilder::updateCached(req, cache);
  require(f2.primary.mask.revision == mask_rev_1,
          "Steady revision + Tier 1 pan must hit cache with 0 rebuilds");

  // Headless PreviewOverlay::render smoke during active stroke with EMPTY
  // hover tiles (verifies activeStrokeMode runs safely without resetting
  // tracker/cache; GPU silhouette rendering is validated by SilhouetteOverlayGlTests).
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(640.0f, 480.0f));
  PreviewOverlay overlay;
  const std::vector<PreviewTileData> empty_tiles;
  Core::HighlightSettings hs{};
  hs.mode = Core::HighlightMode::Modern;
  hs.modern_pulse = false;
  TestHarness::runImGuiFrame([&]() {
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    PreviewRenderRequest preq{};
    preq.drawList = dl;
    preq.clientData = &rig.cd;
    preq.spriteManager = rig.sm.get();
    preq.tiles = &empty_tiles;
    preq.cameraPos = {10.0f, 10.0f};
    preq.viewportSize = {640.0f, 480.0f};
    preq.zoom = 1.0f;
    preq.style = PreviewStyle::Outline;
    preq.map = &rig.map;
    preq.currentFloor = 7;
    preq.highlightSettings = &hs;
    preq.viewSettings = &vs;
    preq.activeStrokeTracker = &tracker;
    overlay.render(preq);
  });
  require(f2.active && f2.has_primary && f2.primary.mask.isValid(),
          "Active stroke R8 silhouette mask must stay valid across empty hover tiles");

  // endStroke() cleanly deactivates tracker, clears silhouette cache, and
  // allows normal hover WYSIWYG preview to resume on the next frame!
  rig.controller.endStroke();
  require(!tracker.isActive() && !tracker.hasChanges(),
          "endStroke must clear ActiveStrokeDiffTracker");
  const auto &f3 = ActiveStrokeSilhouetteBuilder::updateCached(req, cache);
  require(!f3.active && !cache.has_key,
          "updateCached after endStroke must clear cache cleanly");

  PreviewTileData hoverPt(0, 0, 0);
  hoverPt.is_primary_footprint = true;
  hoverPt.replace_map_hooks = true;
  hoverPt.addItem(100u, 0, 0.0f, std::nullopt, PreviewItemRole::Primary);
  const std::vector<PreviewTileData> hover_tiles{hoverPt};
  PreviewTileOverrideProvider hover_overrides;
  require(hover_overrides.rebuild(rig.map, &rig.cd, hover_tiles, {12, 10, 7},
                                  false, 1u, 1u, rig.map.getRevision()),
          "post-stroke hover override rebuild failed");
  Rendering::WysiwygPreviewSilhouetteResult hover_sil;
  Rendering::WysiwygPreviewSilhouetteBuilder::build(
      Rendering::WysiwygPreviewSilhouetteRequest{
          .map = &rig.map,
          .preview_overrides = &hover_overrides,
          .client_data = &rig.cd,
          .sprite_manager = rig.sm.get(),
          .view_settings = &vs,
          .active_floor = 7,
          .zoom = 1.0f,
      },
      hover_sil);
  size_t hover_vis = 0, hover_occ = 0;
  countMaskBits(hover_sil.primary.mask, hover_vis, hover_occ);
  require(hover_sil.active && hover_sil.has_primary && hover_vis == 1024u &&
              hover_occ == 0u,
          "Post-stroke hover WYSIWYG must produce crisp 1024px R8 silhouette mask");
  TestHarness::runImGuiFrame([&]() {
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    PreviewRenderRequest preq{};
    preq.drawList = dl;
    preq.clientData = &rig.cd;
    preq.spriteManager = rig.sm.get();
    preq.tiles = &hover_tiles;
    preq.anchorWorldPos = {12, 10, 7};
    preq.cameraPos = {12.0f, 10.0f};
    preq.viewportSize = {640.0f, 480.0f};
    preq.zoom = 1.0f;
    preq.style = PreviewStyle::Outline;
    preq.map = &rig.map;
    preq.currentFloor = 7;
    preq.previewRevision = 1u;
    preq.providerId = 1u;
    preq.highlightSettings = &hs;
    preq.viewSettings = &vs;
    preq.previewTileOverrides = &hover_overrides;
    preq.activeStrokeTracker = &tracker;
    overlay.render(preq);
  });
}

// 5) Dual Monster+NPC erase: StrokeAlertTileOverrideProvider preserves the
//    surviving opposite-kind creature, and 2.5D occlusion respects Monster(0)
//    behind NPC(1).
void testDualMonsterNpcStrokeEraseAndOcclusion() {
  StrokeTestRig rig;
  const Position pos{10, 10, 7};
  addItemToTile(rig.map, rig.cd, pos, 101u, true);

  auto makeLookItemCreature = [&](std::string name, bool is_npc,
                                  uint16_t look_item) {
    auto cr = std::make_unique<Domain::Creature>();
    cr->name = std::move(name);
    cr->is_npc = is_npc;
    cr->outfit.lookType = 0;
    cr->outfit.lookItem = look_item;
    return cr;
  };
  // Monster = 16x16 center [8..24)x[8..24); NPC = right half [16..32)x[0..32)
  rig.map.getTile(pos)->setMonster(makeLookItemCreature("Demon", false, 200u));
  rig.map.getTile(pos)->setNpc(makeLookItemCreature("Guide", true, 201u));

  ViewSettings vs;
  auto runEraseCase = [&](bool erase_npc) {
    ActiveStrokeDiffTracker tracker;
    rig.history.beginOperation(erase_npc ? "EraseNpc" : "EraseMonster",
                               Domain::History::ActionType::Draw);
    tracker.beginStroke(Brushes::BrushType::Eraser, true, &rig.map,
                        &rig.history, &rig.cd);
    rig.history.recordTileBefore(pos, rig.map.getTile(pos));
    if (erase_npc) {
      (void)rig.map.getTile(pos)->removeNpc();
    } else {
      (void)rig.map.getTile(pos)->removeMonster();
    }
    const std::array<Position, 1> pts{{pos}};
    tracker.onTilesMutated(pts, pts);

    Rendering::StrokeAlertTileOverrideProvider alert_ov;
    alert_ov.rebuild(rig.map, nullptr, &rig.cd, tracker, pts);
    const auto *e = alert_ov.findEntry(pos);
    require(e != nullptr && e->tile.hasMonster() && e->tile.hasNpc() &&
                e->monster_is_doomed == !erase_npc &&
                e->npc_is_doomed == erase_npc,
            "StrokeAlertTileOverrideProvider must preserve opposite-kind creature");

    ActiveStrokeSilhouetteRequest req{
        .map = &rig.map,
        .tracker = &tracker,
        .client_data = &rig.cd,
        .sprite_manager = rig.sm.get(),
        .view_settings = &vs,
        .active_floor = 7,
        .zoom = 1.0f,
    };
    ActiveStrokeSilhouetteResult out;
    ActiveStrokeSilhouetteBuilder::build(req, out);
    require(out.active && out.has_alert && !out.has_primary &&
                out.alert_kind == PreviewAlertKind::DoomedEntities,
            "Dual Monster+NPC erase must emit Red DoomedEntities mask");
    size_t vis = 0, occ = 0;
    countMaskBits(out.alert.mask, vis, occ);
    if (!erase_npc) {
      // Erased Monster [8..24)x[8..24) occluded on right half by surviving NPC!
      require(vis == 128u && occ == 128u,
              "Surviving NPC must occlude right half of erased Monster (got " +
                  std::to_string(vis) + "/" + std::to_string(occ) + ")");
    } else {
      // Erased NPC [16..32)x[0..32) draws on top of surviving Monster -> 0 occ!
      require(vis == 512u && occ == 0u,
              "Surviving Monster must NOT occlude erased NPC drawn on top (got " +
                  std::to_string(vis) + "/" + std::to_string(occ) + ")");
    }
    rig.history.endOperation(&rig.map);
  };

  runEraseCase(/*erase_npc=*/false);
  // Restore Monster, then erase NPC only
  rig.map.getTile(pos)->setMonster(makeLookItemCreature("Demon", false, 200u));
  runEraseCase(/*erase_npc=*/true);
}

// 6) Stack-tier ordering in StrokeAlertTileOverrideProvider:
//    - Surviving OnBottom border never occludes removed Common item.
//    - Surviving Common item never occludes removed OnTop item.
void testAlertStackTierOrderingOnBottomAndOnTop() {
  StrokeTestRig rig;
  const Position p_bot{10, 10, 7};
  const Position p_top{12, 10, 7};
  // p_bot: Ground + surviving OnBottom full-32x32 (160) + removed Common 16x16 (200)
  addItemToTile(rig.map, rig.cd, p_bot, 101u, true);
  addItemToTile(rig.map, rig.cd, p_bot, 160u, false);
  addItemToTile(rig.map, rig.cd, p_bot, 200u, false);
  // p_top: Ground + surviving Common full-32x32 (202) + removed OnTop 16x16 (210)
  addItemToTile(rig.map, rig.cd, p_top, 101u, true);
  addItemToTile(rig.map, rig.cd, p_top, 202u, false);
  addItemToTile(rig.map, rig.cd, p_top, 210u, false);

  ActiveStrokeDiffTracker tracker;
  rig.history.beginOperation("StackTierErase", Domain::History::ActionType::Draw);
  tracker.beginStroke(Brushes::BrushType::Eraser, true, &rig.map, &rig.history,
                      &rig.cd);
  const std::array<Position, 2> pts{{p_bot, p_top}};
  for (const Position &p : pts) {
    rig.history.recordTileBefore(p, rig.map.getTile(p));
  }
  (void)rig.map.getTile(p_bot)->removeItem(1u); // remove Common 200; OnBottom 160 survives
  (void)rig.map.getTile(p_top)->removeItem(1u); // remove OnTop 210; Common 202 survives
  tracker.onTilesMutated(pts, pts);

  Rendering::StrokeAlertTileOverrideProvider alert_ov;
  alert_ov.rebuild(rig.map, nullptr, &rig.cd, tracker, pts);
  const auto *eb = alert_ov.findEntry(p_bot);
  const auto *et = alert_ov.findEntry(p_top);
  require(eb && eb->tile.getItemCount() == 2u &&
              eb->tile.getItem(0)->getServerId() == 160u &&
              !alert_ov.isItemDoomed(*eb, 0u) &&
              eb->tile.getItem(1)->getServerId() == 200u &&
              alert_ov.isItemDoomed(*eb, 1u),
          "Alert tile must bucket surviving OnBottom(0) ahead of removed Common(1)");
  require(et && et->tile.getItemCount() == 2u &&
              et->tile.getItem(0)->getServerId() == 202u &&
              !alert_ov.isItemDoomed(*et, 0u) &&
              et->tile.getItem(1)->getServerId() == 210u &&
              alert_ov.isItemDoomed(*et, 1u),
          "Alert tile must bucket surviving Common(0) ahead of removed OnTop(1)");

  ViewSettings vs;
  ActiveStrokeSilhouetteRequest req{
      .map = &rig.map,
      .tracker = &tracker,
      .client_data = &rig.cd,
      .sprite_manager = rig.sm.get(),
      .view_settings = &vs,
      .active_floor = 7,
      .zoom = 1.0f,
  };
  ActiveStrokeSilhouetteResult out;
  ActiveStrokeSilhouetteBuilder::build(req, out);
  size_t vis = 0, occ = 0;
  countMaskBits(out.alert.mask, vis, occ);
  // 256px on p_bot + 256px on p_top = 512px visible, ZERO occluded!
  require(out.active && out.has_alert && vis == 512u && occ == 0u,
          "OnBottom must not occlude Common, and Common must not occlude OnTop (got " +
              std::to_string(vis) + "/" + std::to_string(occ) + ")");

  rig.history.endOperation(&rig.map);
}

} // namespace

TME_TEST_MAIN(ActiveStrokeSilhouetteTests) {
  try {
    testUShapedGroundStrokeMergedContourAnd25dOcclusion();
    testLargeViewportClippedStrokeSharedAlignmentAndLod();
    testEraseDragStrokeMergedRedOcclusionAndDeletedToVoid();
    testCacheStabilityAndCleanRevertAfterEndStroke();
    testDualMonsterNpcStrokeEraseAndOcclusion();
    testAlertStackTierOrderingOnBottomAndOnTop();
    std::cout << "ActiveStrokeSilhouetteTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "ActiveStrokeSilhouetteTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
