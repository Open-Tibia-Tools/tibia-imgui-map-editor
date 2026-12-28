#include "Application/Selection/SilhouetteTypes.h"
#include "Application/Selection/UnifiedSilhouetteMask.h"
#include "Application/Selection/WysiwygPreviewSilhouetteBuilder.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/Preview/PreviewTileOverrideProvider.h"
#include "Services/ViewSettings.h"
#include "Tests/MockSpriteSource.h"
#include "Tests/SilhouetteTestHelpers.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using AppLogic::SelectionPickContext;
using AppLogic::SilhouetteMaskRole;
using AppLogic::UnifiedMaskData;
using AppLogic::UnifiedSilhouetteInput;
using AppLogic::UnifiedSilhouetteMask;
using AppLogic::UnifiedSilhouetteResult;
using AppLogic::UnifiedSilhouetteScratch;
using AppLogic::WysiwygPreviewSilhouetteBuilder;
using AppLogic::WysiwygPreviewSilhouetteRequest;
using AppLogic::WysiwygPreviewSilhouetteResult;
using AppLogic::SilhouetteRaster::packTileDepthKey;
using AppLogic::SilhouetteRaster::resolveNonTargetMaskValue;
using Domain::ChunkedMap;
using Domain::Item;
using Domain::ItemDefinition;
using Domain::ItemGroup;
using Domain::Position;
using Domain::Selection::EntityId;
using Domain::Selection::EntityType;
using Services::ClientDataService;
using Services::Preview::PreviewItemRole;
using Services::Preview::PreviewTileData;
using Services::Preview::PreviewTileOverrideProvider;
using Services::SpriteManager;
using Services::ViewSettings;
using TestSupport::addItemToTile;
using TestSupport::countMaskBits;
using TestSupport::makeDef;
using TestSupport::makeSimpleDef;
using TestSupport::MockSpriteSource;
using TestSupport::require;
using TestSupport::sampleWorldRel;

void testDepthKeyPackingAndResolution() {
  const uint32_t base = packTileDepthKey(10, 10, 7);
  const uint32_t same_tile = packTileDepthKey(10, 10, 7);
  const uint32_t same_diag_ne = packTileDepthKey(11, 9, 7);
  const uint32_t south_fg = packTileDepthKey(10, 11, 7);
  const uint32_t east_fg = packTileDepthKey(11, 10, 7);
  const uint32_t upper_floor = packTileDepthKey(11, 9, 6);

  require(resolveNonTargetMaskValue(2u, base, same_diag_ne) == 0u,
          "Same-floor same-diagonal NE occluder must resolve to cutout (0)");
  require(resolveNonTargetMaskValue(2u, base, same_tile) == 2u,
          "Same-tile higher-stack occluder must stay occluded (2)");
  require(resolveNonTargetMaskValue(2u, base, south_fg) == 2u &&
              resolveNonTargetMaskValue(2u, base, east_fg) == 2u,
          "Strictly foreground South/East occluders must stay occluded (2)");
  require(resolveNonTargetMaskValue(2u, base, upper_floor) == 2u,
          "Upper-floor occluder must stay occluded (2)");
  require(resolveNonTargetMaskValue(0u, base, same_tile) == 0u,
          "SurfaceCutout (0) must always remain 0");

  // Regression: same-diagonal tiles separated by >= 16 tiles horizontally must
  // never alias in the 32-bit packed depth key (14-bit diag + 14-bit x).
  const uint32_t far_a = packTileDepthKey(10, 26, 7);
  const uint32_t far_b = packTileDepthKey(26, 10, 7); // same diag=36, dx=+16
  require(far_a != far_b,
          "Same-diagonal tiles 16 tiles apart must have distinct 32-bit keys");
  require(resolveNonTargetMaskValue(2u, far_a, far_b) == 0u,
          "Same-diagonal NE occluder 16 tiles apart must resolve to cutout (0)");
  const uint32_t far_c = packTileDepthKey(10, 276, 7);
  const uint32_t far_d = packTileDepthKey(266, 20, 7); // same diag=286, dx=+256
  require(far_c != far_d && resolveNonTargetMaskValue(2u, far_c, far_d) == 0u,
          "Same-diagonal NE occluder 256 tiles apart must resolve to cutout (0)");
  const uint32_t neg_a = packTileDepthKey(-5, 15, 7);
  const uint32_t neg_b = packTileDepthKey(-4, 14, 7); // same diag=10
  require(neg_a != neg_b && resolveNonTargetMaskValue(2u, neg_a, neg_b) == 0u,
          "Negative-coord same-diagonal NE occluder must resolve to cutout (0)");
}

// Test 1 & Test 3: Same-diagonal NE 64x64 wall cutout vs default occluder mode.
void testSameDiagNeCutoutVsDefaultMode() {
  auto src = std::make_shared<MockSpriteSource>();
  // Solid 64x64 (tests rasterizeOpaquePart) + alpha-cut 64x64 (tests rasterizePartsRole).
  for (uint32_t sid : {2001u, 2002u, 2003u, 2004u}) src->addSolid(sid, 32, 32);
  for (uint32_t sid : {3001u, 3002u, 3003u, 3004u})
    src->addRect(sid, 32, 32, 0, 0, 31, 31); // non-all-opaque 31x31 per quadrant

  SpriteManager sm(src);
  for (uint32_t sid : {2001u, 2002u, 2003u, 2004u, 3001u, 3002u, 3003u, 3004u})
    require(sm.ensureAlphaMaskLoaded(sid), "preload 64x64 wall masks failed");

  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeDef(200, ItemGroup::None, {2001, 2002, 2003, 2004}, 2, 2),
      makeDef(300, ItemGroup::None, {3001, 3002, 3003, 3004}, 2, 2),
  });

  const Position targetPos{10, 10, 7};
  const Position nePos{11, 9, 7}; // exact same diagonal (10+10 == 11+9 == 20)

  // 1a) End-to-end WYSIWYG builder (solid 64x64 all-opaque wall):
  //     Target covers [-32..32)x[-32..32), NE wall overlaps [0..32)x[-32..0) (1024px).
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    addItemToTile(map, cd, nePos, 200);

    PreviewTileData wallPt(0, 0, 0);
    wallPt.is_primary_footprint = true;
    wallPt.replace_map_hooks = true;
    wallPt.addItem(200, 0, 0.0f, std::nullopt, PreviewItemRole::Primary);

    PreviewTileOverrideProvider overrides;
    require(overrides.rebuild(map, &cd, {wallPt}, targetPos, false, 1u, 1u,
                              map.getRevision()),
            "WYSIWYG NE wall rebuild failed");

    ViewSettings vs;
    WysiwygPreviewSilhouetteRequest req{.map = &map,
                                        .preview_overrides = &overrides,
                                        .client_data = &cd,
                                        .sprite_manager = &sm,
                                        .view_settings = &vs,
                                        .active_floor = 7,
                                        .zoom = 1.0f,
                                        .extract_cpu_segments = true};
    WysiwygPreviewSilhouetteResult out;
    WysiwygPreviewSilhouetteBuilder::build(req, out);
    require(out.active && out.has_primary && !out.has_alert,
            "WYSIWYG NE wall must emit Primary Gold");
    size_t vis = 0, occ = 0;
    countMaskBits(out.primary.mask, vis, occ);
    require(vis == 3072u && occ == 0u,
            "WYSIWYG same-diag NE overlap must cut out 1024px with 0 occluded (vis=" +
                std::to_string(vis) + ", occ=" + std::to_string(occ) + ")");
    require((sampleWorldRel(out.primary.mask, 16, -16) & 0x03u) == 0u,
            "Overlapped NE pixel must be 0u (cutout), not kBitOccluded");
    require((sampleWorldRel(out.primary.mask, -1, -16) &
             UnifiedMaskData::kBitEdgeRight) != 0u,
            "Left seam of NE cutout must emit closed kBitEdgeRight");
    require((sampleWorldRel(out.primary.mask, 16, 0) &
             UnifiedMaskData::kBitEdgeTop) != 0u,
            "Bottom seam of NE cutout must emit closed kBitEdgeTop");
    require(!out.primary.contour_segments.empty(),
            "Closed NE cutout must produce non-empty CPU contour segments");
  }

  // 1b + 3) Direct UnifiedSilhouetteMask: compare cutout=true vs default cutout=false
  //         on BOTH all-opaque (id 200) and partial-alpha (id 300) 64x64 sprites.
  for (uint16_t wallId : {uint16_t{200u}, uint16_t{300u}}) {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    addItemToTile(map, cd, targetPos, wallId);
    addItemToTile(map, cd, nePos, wallId);

    ViewSettings vs;
    SelectionPickContext pick_ctx{
        .view_settings = &vs, .sprite_manager = &sm, .current_floor = 7, .zoom = 1.0f};
    auto classifyFn = [](const EntityId &id, const ItemDefinition *, const Item *,
                         const void *ud) noexcept -> SilhouetteMaskRole {
      const Position tp = *static_cast<const Position *>(ud);
      return (id.position == tp) ? SilhouetteMaskRole::Target
                                 : SilhouetteMaskRole::Occluder;
    };
    const std::array<Position, 1> seeds{targetPos};
    UnifiedSilhouetteScratch scratch;
    UnifiedSilhouetteResult resCutout, resDefault;
    UnifiedSilhouetteInput in{.map = &map,
                              .client_data = &cd,
                              .pick_ctx = &pick_ctx,
                              .base_origin = targetPos,
                              .active_floor = 7,
                              .front_z = 7,
                              .back_z = 7,
                              .disallow_downsample = true,
                              .cutout_same_diag_ne_occluders = true,
                              .seed_tiles = seeds,
                              .classify_fn = classifyFn,
                              .user_data = &targetPos};

    require(UnifiedSilhouetteMask::build(in, resCutout, &scratch),
            "cutout_same_diag_ne_occluders=true build failed");
    size_t visCut = 0, occCut = 0;
    countMaskBits(resCutout.mask, visCut, occCut);
    const size_t expectedPart = (wallId == 200u) ? 1024u : 961u; // 32x32 vs 31x31
    require(visCut == 3u * expectedPart && occCut == 0u,
            "cutout=true must convert NE overlap to 0u with 0 occluded");
    require((sampleWorldRel(resCutout.mask, 10, -10) & 0x03u) == 0u,
            "cutout=true overlapped NE pixel must be 0u");
    if (wallId == 200u) {
      require((sampleWorldRel(resCutout.mask, -1, -16) &
               UnifiedMaskData::kBitEdgeRight) != 0u &&
                  (sampleWorldRel(resCutout.mask, 16, 0) &
                   UnifiedMaskData::kBitEdgeTop) != 0u,
              "cutout=true must close both seam edges");
    }

    // Test 3: default cutout_same_diag_ne_occluders == false preserves Selection behavior.
    in.cutout_same_diag_ne_occluders = false;
    require(UnifiedSilhouetteMask::build(in, resDefault, &scratch),
            "cutout_same_diag_ne_occluders=false build failed");
    size_t visDef = 0, occDef = 0;
    countMaskBits(resDefault.mask, visDef, occDef);
    require(visDef == 3u * expectedPart && occDef == expectedPart,
            "default cutout=false must still mark NE overlap as kBitOccluded");
    require((sampleWorldRel(resDefault.mask, 10, -10) & 0x03u) ==
                UnifiedMaskData::kBitOccluded,
            "default cutout=false overlapped NE pixel must be kBitOccluded");
    if (wallId == 200u) {
      require((sampleWorldRel(resDefault.mask, -1, -16) &
               UnifiedMaskData::kBitEdgeRight) == 0u &&
                  (sampleWorldRel(resDefault.mask, 16, 0) &
                   UnifiedMaskData::kBitEdgeTop) == 0u,
              "default cutout=false must suppress edges against kBitOccluded");
    }
  }
}

// Test 2: Strictly foreground occluders STILL write kBitOccluded and suppress edges
//         even when cutout_same_diag_ne_occluders == true.
void testStrictlyForegroundOccludersStayOccluded() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(1001, 32, 32);               // 1x1 Ground target
  src->addRect(1002, 32, 32, 0, 0, 16, 32);  // Left-half occluder [0..16)x[0..32)
  src->addRect(1003, 32, 32, 0, 16, 32, 32); // Bottom-half occluder [0..32)x[16..32)
  src->addRect(1004, 32, 32, 16, 0, 32, 32); // Right-half occluder [16..32)x[0..32)
  src->addSolid(1005, 32, 32);               // Unused 64x64 quadrants

  SpriteManager sm(src);
  for (uint32_t sid : {1001u, 1002u, 1003u, 1004u, 1005u})
    require(sm.ensureAlphaMaskLoaded(sid), "preload foreground occluder masks failed");

  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeDef(100, ItemGroup::Ground, {1001}),
      makeDef(201, ItemGroup::None, {1002}),                              // same-tile left half
      makeDef(202, ItemGroup::None, {1005, 1005, 1003, 1005}, 2, 2),      // south (10,11) NE covers [0..32)x[16..32)
      makeDef(203, ItemGroup::None, {1005, 1004, 1005, 1005}, 2, 2),      // east  (11,10) SW covers [16..32)x[0..32)
      makeDef(300, ItemGroup::Ground, {1002}),                            // upper-floor z=6 left half
  });

  const Position targetPos{10, 10, 7};
  ViewSettings vs;
  SelectionPickContext pick_ctx{
      .view_settings = &vs, .sprite_manager = &sm, .current_floor = 7, .zoom = 1.0f};
  auto classifyGroundTarget = [](const EntityId &id, const ItemDefinition *,
                                 const Item *, const void *ud) noexcept
      -> SilhouetteMaskRole {
    const Position tp = *static_cast<const Position *>(ud);
    return (id.position == tp && id.type == EntityType::Ground)
               ? SilhouetteMaskRole::Target
               : SilhouetteMaskRole::Occluder;
  };
  const std::array<Position, 1> seeds{targetPos};
  UnifiedSilhouetteScratch scratch;

  auto runCase = [&](ChunkedMap &map, int16_t front_z) {
    UnifiedSilhouetteResult res;
    UnifiedSilhouetteInput in{.map = &map,
                              .client_data = &cd,
                              .pick_ctx = &pick_ctx,
                              .base_origin = targetPos,
                              .active_floor = 7,
                              .front_z = front_z,
                              .back_z = 7,
                              .disallow_downsample = true,
                              .cutout_same_diag_ne_occluders = true,
                              .seed_tiles = seeds,
                              .classify_fn = classifyGroundTarget,
                              .user_data = &targetPos};
    require(UnifiedSilhouetteMask::build(in, res, &scratch),
            "foreground occluder build failed");
    return res;
  };

  // (2a) Same-tile higher-stack item (target_key == occ_key)
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    addItemToTile(map, cd, targetPos, 100, true);
    addItemToTile(map, cd, targetPos, 201, false);
    const auto res = runCase(map, 7);
    size_t vis = 0, occ = 0;
    countMaskBits(res.mask, vis, occ);
    require(vis == 512u && occ == 512u &&
                (sampleWorldRel(res.mask, 16, 16) & UnifiedMaskData::kBitEdgeLeft) == 0u,
            "(2a) Same-tile higher-stack item must remain kBitOccluded and suppress edge");
  }

  // (2b-south) Strictly South (10, 11, z=7) -> diag + 1
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    addItemToTile(map, cd, targetPos, 100, true);
    addItemToTile(map, cd, {10, 11, 7}, 202, false);
    const auto res = runCase(map, 7);
    size_t vis = 0, occ = 0;
    countMaskBits(res.mask, vis, occ);
    require(vis == 512u && occ == 512u &&
                (sampleWorldRel(res.mask, 16, 15) & UnifiedMaskData::kBitEdgeBot) == 0u,
            "(2b) Strictly South (diag+1) occluder must remain kBitOccluded and suppress edge");
  }

  // (2b-east) Strictly East (11, 10, z=7) -> diag + 1
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    addItemToTile(map, cd, targetPos, 100, true);
    addItemToTile(map, cd, {11, 10, 7}, 203, false);
    const auto res = runCase(map, 7);
    size_t vis = 0, occ = 0;
    countMaskBits(res.mask, vis, occ);
    require(vis == 512u && occ == 512u &&
                (sampleWorldRel(res.mask, 15, 16) & UnifiedMaskData::kBitEdgeRight) == 0u,
            "(2b) Strictly East (diag+1) occluder must remain kBitOccluded and suppress edge");
  }

  // (2c) Upper floor z=6 roof at (11, 11, 6) (tz != oz)
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    addItemToTile(map, cd, targetPos, 100, true);
    addItemToTile(map, cd, {11, 11, 6}, 300, true);
    const auto res = runCase(map, 6);
    size_t vis = 0, occ = 0;
    countMaskBits(res.mask, vis, occ);
    require(vis == 512u && occ == 512u &&
                (sampleWorldRel(res.mask, 16, 16) & UnifiedMaskData::kBitEdgeLeft) == 0u,
            "(2c) Upper-floor z=6 roof must remain kBitOccluded and suppress edge");
  }
}

// Test A: Symmetric Ground (g=1) <-> Doomed Border (g=2) cross-tile seam suppression.
void testGroundDoomedBorderSeamSuppression() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(4001, 32, 32);               // Ground 400 (g=1)
  src->addRect(4002, 32, 32, 0, 0, 16, 32);  // Left-half border 401 (g=2)
  src->addRect(4003, 32, 32, 16, 0, 32, 32); // Right-half border 402 (g=2)
  src->addRect(4004, 32, 32, 0, 0, 16, 32);  // Left-half upright 403 (g=3)
  SpriteManager sm(src);
  for (uint32_t sid : {4001u, 4002u, 4003u, 4004u})
    require(sm.ensureAlphaMaskLoaded(sid), "preload seam test masks failed");

  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeSimpleDef(400, ItemGroup::Ground, 4001, false),
      makeSimpleDef(401, ItemGroup::None, 4002, true),  // isBorder() -> g=2
      makeSimpleDef(402, ItemGroup::None, 4003, true),  // isBorder() -> g=2
      makeSimpleDef(403, ItemGroup::None, 4004, false), // Upright -> g=3
  });

  const Position westPos{10, 10, 7};
  const Position eastPos{11, 10, 7};
  ViewSettings vs;
  auto hasVertSegAtX = [](const std::vector<AppLogic::ContourSegment> &segs,
                          float targetX) {
    return std::any_of(segs.begin(), segs.end(), [targetX](const auto &s) {
      return std::abs(s.x0 - targetX) < 0.01f &&
             std::abs(s.x1 - targetX) < 0.01f &&
             std::abs(s.y0 - s.y1) > 0.5f;
    });
  };

  // (A1) Positive: (10,10) new Ground (g=1) touching (11,10) Doomed border (g=2).
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    addItemToTile(map, cd, westPos, 400, true);
    addItemToTile(map, cd, eastPos, 400, true);
    addItemToTile(map, cd, eastPos, 401, false);

    PreviewTileData pt0(0, 0, 0), pt1(1, 0, 0);
    pt0.is_primary_footprint = true;
    pt0.replace_map_hooks = true;
    pt0.addItem(400, 0, 0.0f, std::nullopt, PreviewItemRole::Primary);

    pt1.is_primary_footprint = true;
    pt1.replace_map_hooks = true;
    pt1.addItem(400, 0, 0.0f, std::nullopt, PreviewItemRole::ContextExisting);
    pt1.addRemovedItem(401, 0);

    PreviewTileOverrideProvider overrides;
    require(overrides.rebuild(map, &cd, {pt0, pt1}, westPos, false, 1u, 1u,
                              map.getRevision()),
            "(A1) seam suppression rebuild failed");
    WysiwygPreviewSilhouetteRequest req{.map = &map,
                                        .preview_overrides = &overrides,
                                        .client_data = &cd,
                                        .sprite_manager = &sm,
                                        .view_settings = &vs,
                                        .active_floor = 7,
                                        .zoom = 1.0f,
                                        .extract_cpu_segments = true};
    WysiwygPreviewSilhouetteResult out;
    WysiwygPreviewSilhouetteBuilder::build(req, out);
    require(out.active && out.has_primary && out.has_alert &&
                out.alert_kind == AppLogic::PreviewAlertKind::DoomedEntities,
            "(A1) must emit Primary Gold + DoomedEntities Red");
    for (int y = 0; y < 32; ++y) {
      require((sampleWorldRel(out.primary.mask, 31, y) &
               UnifiedMaskData::kBitEdgeRight) == 0u,
              "(A1) Primary right edge at shared seam x=31 must be suppressed");
      require((sampleWorldRel(out.alert.mask, 32, y) &
               UnifiedMaskData::kBitEdgeLeft) == 0u,
              "(A1) Alert left edge at shared seam x=32 must be suppressed");
    }
    require((sampleWorldRel(out.alert.mask, 47, 16) &
             UnifiedMaskData::kBitEdgeRight) != 0u,
            "(A1) Outer edge of Doomed border at x=47 must remain intact");
    require((sampleWorldRel(out.primary.mask, 0, 16) &
             UnifiedMaskData::kBitEdgeLeft) != 0u,
            "(A1) Outer edge of Primary ground at x=0 must remain intact");
    require(!hasVertSegAtX(out.primary.contour_segments, 32.0f) &&
                !hasVertSegAtX(out.alert.contour_segments, 32.0f) &&
                hasVertSegAtX(out.alert.contour_segments, 48.0f),
            "(A1) CPU contour_segments must stay in parity with suppressed packed_r8");
  }

  // (A2) Negative: (10,10) AutoBorderDelta Border (g=2) touching (11,10) Doomed border (g=2).
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    addItemToTile(map, cd, westPos, 400, true);
    addItemToTile(map, cd, eastPos, 400, true);
    addItemToTile(map, cd, eastPos, 401, false);

    PreviewTileData pt0(0, 0, 0), pt1(1, 0, 0);
    pt0.is_primary_footprint = true;
    pt0.replace_map_hooks = true;
    pt0.addItem(400, 0, 0.0f, std::nullopt, PreviewItemRole::Primary);
    pt0.addItem(402, 0, 0.0f, std::nullopt, PreviewItemRole::AutoBorderDelta);

    pt1.is_primary_footprint = true;
    pt1.replace_map_hooks = true;
    pt1.addItem(400, 0, 0.0f, std::nullopt, PreviewItemRole::ContextExisting);
    pt1.addRemovedItem(401, 0);

    PreviewTileOverrideProvider overrides;
    require(overrides.rebuild(map, &cd, {pt0, pt1}, westPos, false, 2u, 2u,
                              map.getRevision()),
            "(A2) g=2 border touch rebuild failed");
    WysiwygPreviewSilhouetteRequest req{.map = &map,
                                        .preview_overrides = &overrides,
                                        .client_data = &cd,
                                        .sprite_manager = &sm,
                                        .view_settings = &vs,
                                        .active_floor = 7,
                                        .zoom = 1.0f,
                                        .extract_cpu_segments = true};
    WysiwygPreviewSilhouetteResult out;
    WysiwygPreviewSilhouetteBuilder::build(req, out);
    require(out.has_primary && out.has_alert, "(A2) must emit Primary + Alert");
    require((sampleWorldRel(out.primary.mask, 31, 16) &
             UnifiedMaskData::kBitEdgeRight) != 0u &&
                (sampleWorldRel(out.alert.mask, 32, 16) &
                 UnifiedMaskData::kBitEdgeLeft) != 0u,
            "(A2) New g=2 Border touching Doomed border must NOT be suppressed");
  }

  // (A3) Negative: Upright Doomed item (g=3) touching new Ground (g=1).
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    addItemToTile(map, cd, westPos, 400, true);
    addItemToTile(map, cd, eastPos, 400, true);
    addItemToTile(map, cd, eastPos, 403, false);

    PreviewTileData pt0(0, 0, 0), pt1(1, 0, 0);
    pt0.is_primary_footprint = true;
    pt0.replace_map_hooks = true;
    pt0.addItem(400, 0, 0.0f, std::nullopt, PreviewItemRole::Primary);

    pt1.is_primary_footprint = true;
    pt1.replace_map_hooks = true;
    pt1.addItem(400, 0, 0.0f, std::nullopt, PreviewItemRole::ContextExisting);
    pt1.addRemovedItem(403, 0);

    PreviewTileOverrideProvider overrides;
    require(overrides.rebuild(map, &cd, {pt0, pt1}, westPos, false, 3u, 3u,
                              map.getRevision()),
            "(A3) upright doomed rebuild failed");
    WysiwygPreviewSilhouetteRequest req{.map = &map,
                                        .preview_overrides = &overrides,
                                        .client_data = &cd,
                                        .sprite_manager = &sm,
                                        .view_settings = &vs,
                                        .active_floor = 7,
                                        .zoom = 1.0f,
                                        .extract_cpu_segments = true};
    WysiwygPreviewSilhouetteResult out;
    WysiwygPreviewSilhouetteBuilder::build(req, out);
    require(out.has_primary && out.has_alert, "(A3) must emit Primary + Alert");
    require((sampleWorldRel(out.primary.mask, 31, 16) &
             UnifiedMaskData::kBitEdgeRight) != 0u &&
                (sampleWorldRel(out.alert.mask, 32, 16) &
                 UnifiedMaskData::kBitEdgeLeft) != 0u,
            "(A3) Upright g=3 Doomed item must keep full closed Red outline");
  }
}

// Test B: Preview-wide no-op fallback vs partial-change 3x3 Ground brush.
void testPartialAndFullNoOpGroundBrushFallback() {
  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeSimpleDef(100, ItemGroup::Ground, 1001, false), // Dirt
      makeSimpleDef(101, ItemGroup::Ground, 1002, false), // Grass
      makeSimpleDef(201, ItemGroup::None, 2001, true),    // Grass E border
      makeSimpleDef(202, ItemGroup::None, 2002, true),    // Grass W border
      makeSimpleDef(300, ItemGroup::None, 3001, false),   // Unrelated prop
  });

  Brushes::BrushRegistry reg;
  auto dirtB = std::make_unique<Brushes::GroundBrush>("dirt", 100, reg);
  auto *dirt = dirtB.get();
  dirt->addGroundItem(100, 10);
  dirt->setZOrder(100);
  reg.addBrush(std::move(dirtB));

  auto grassB = std::make_unique<Brushes::GroundBrush>("grass", 101, reg);
  auto *grass = grassB.get();
  grass->addGroundItem(101, 10);
  grass->setZOrder(200);
  Brushes::BorderBlock gb;
  gb.addItem(Brushes::EdgeType::E, 201u, 1u);
  gb.addItem(Brushes::EdgeType::W, 202u, 1u);
  reg.registerBorderTemplate(1u, gb);
  grass->addBorderRule({gb, true, false, "", "", false});
  grass->addBorderRule({gb, true, false, "", "", true});
  reg.addBrush(std::move(grassB));

  Services::BrushSettingsService bsettings;
  bsettings.setAutoBorder(true);
  bsettings.setPreviewBorder(true);

  auto make3x3 = [](Position c) {
    std::vector<Position> pts;
    for (int dy = -1; dy <= 1; ++dy)
      for (int dx = -1; dx <= 1; ++dx)
        pts.emplace_back(c.x + dx, c.y + dy, c.z);
    return pts;
  };

  // (B1) 3x3 Dirt overlapping 1 already-Dirt tile (with a removed border) + 8 Grass tiles.
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    const Position center{20, 20, 7};
    const Position existingDirt{19, 19, 7};
    for (int y = 18; y <= 22; ++y)
      for (int x = 18; x <= 22; ++x)
        addItemToTile(map, cd, {x, y, 7}, 101, true);
    addItemToTile(map, cd, existingDirt, 100, true);
    addItemToTile(map, cd, existingDirt, 201, false); // old E border to be removed

    Services::Preview::AutoborderBrushPreviewProvider ab(dirt, &bsettings, &map,
                                                         &reg, &cd);
    ab.setCustomFootprintOverride(make3x3(center));
    ab.updateCursorPosition(center);
    const auto &tiles = ab.getTiles();

    const PreviewTileData *unchangedDirtTile = nullptr;
    size_t primaryGroundCount = 0;
    for (const auto &pt : tiles) {
      const Position wp{center.x + pt.relativePosition.x,
                        center.y + pt.relativePosition.y, center.z};
      if (wp == existingDirt) {
        unchangedDirtTile = &pt;
      } else if (pt.is_primary_footprint) {
        require(!pt.items.empty() && pt.items[0].itemId == 100u &&
                    pt.items[0].role == PreviewItemRole::Primary,
                "(B1) Newly converted Grass->Dirt footprint tiles must be Primary");
        ++primaryGroundCount;
      }
    }
    require(primaryGroundCount == 8u && unchangedDirtTile != nullptr,
            "(B1) Must emit 8 Primary converted tiles + 1 existing Dirt tile");
    require(!unchangedDirtTile->items.empty() &&
                unchangedDirtTile->items[0].itemId == 100u &&
                unchangedDirtTile->items[0].role ==
                    PreviewItemRole::ContextExisting,
            "(B1) Already-Dirt tile ground must stay ContextExisting (NOT Primary)");
    require(unchangedDirtTile->removed_items.size() == 1u &&
                unchangedDirtTile->removed_items[0].itemId == 201u,
            "(B1) Old border on already-Dirt tile must be emitted in removed_items");
  }

  // (B2) 100% No-op: 3x3 Dirt hovering purely over 9 already-Dirt tiles (+ unrelated prop).
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    const Position center{40, 20, 7};
    for (int y = 18; y <= 22; ++y)
      for (int x = 38; x <= 42; ++x)
        addItemToTile(map, cd, {x, y, 7}, 100, true);
    addItemToTile(map, cd, center, 300, false); // unrelated prop stays ContextExisting

    Services::Preview::AutoborderBrushPreviewProvider ab(dirt, &bsettings, &map,
                                                         &reg, &cd);
    ab.setCustomFootprintOverride(make3x3(center));
    ab.updateCursorPosition(center);
    const auto &tiles = ab.getTiles();

    size_t promotedCount = 0;
    bool checkedProp = false;
    for (const auto &pt : tiles) {
      if (!pt.is_primary_footprint) continue;
      require(!pt.items.empty() && pt.items[0].itemId == 100u &&
                  pt.items[0].role == PreviewItemRole::Primary,
              "(B2) Pure no-op 3x3 Dirt must promote all 9 footprint tiles to Primary");
      ++promotedCount;
      if (pt.relativePosition == Position{0, 0, 0}) {
        require(pt.items.size() == 2u && pt.items[1].itemId == 300u &&
                    pt.items[1].role == PreviewItemRole::ContextExisting,
                "(B2) Unrelated prop on no-op footprint tile must stay ContextExisting");
        checkedProp = true;
      }
    }
    require(promotedCount == 9u && checkedProp,
            "(B2) Pure no-op 3x3 Dirt must promote all 9 tiles and preserve prop occluder");
  }
}

} // namespace

int main() {
  try {
    testDepthKeyPackingAndResolution();
    testSameDiagNeCutoutVsDefaultMode();
    testStrictlyForegroundOccludersStayOccluded();
    testGroundDoomedBorderSeamSuppression();
    testPartialAndFullNoOpGroundBrushFallback();
    std::cout << "SameDiagWallSilhouetteTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "SameDiagWallSilhouetteTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
