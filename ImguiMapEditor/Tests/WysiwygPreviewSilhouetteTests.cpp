#include "Rendering/Selection/WysiwygPreviewSilhouetteBuilder.h"
#include "Domain/ChunkedMap.h"
#include "Domain/CompositeTileOverrideProvider.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/PreviewTileOverrideProvider.h"
#include "Services/ViewSettings.h"
#include "Tests/MockSpriteSource.h"
#include "Tests/SilhouetteTestHelpers.h"
#include "Tests/TestEntry.h"
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace MapEditor;
using Rendering::PreviewAlertKind;
using Rendering::UnifiedMaskData;
using Rendering::WysiwygPreviewSilhouetteBuilder;
using Rendering::WysiwygPreviewSilhouetteCache;
using Rendering::WysiwygPreviewSilhouetteRequest;
using Rendering::WysiwygPreviewSilhouetteResult;
using Domain::ChunkedMap;
using Domain::Item;
using Domain::ItemDefinition;
using Domain::ItemGroup;
using Domain::Position;
using Services::ClientDataService;
using Services::Preview::PreviewItemData;
using Services::Preview::PreviewItemRole;
using Services::Preview::PreviewTileData;
using Services::Preview::PreviewTileOverrideProvider;
using Services::SpriteManager;
using Services::ViewSettings;
using TestSupport::countMaskBits;
using TestSupport::makeDef;
using TestSupport::makePreviewTile;
using TestSupport::MockSpriteSource;
using TestSupport::require;
using TestSupport::sampleWorldRel;

auto makeTile(int dx, int dy, bool fp,
              std::initializer_list<std::pair<uint32_t, PreviewItemRole>> items,
              bool erase = false) {
  return makePreviewTile(dx, dy, fp, items, erase, false);
}

void testUnifiedGoldSeOverhangAnd25dOcclusion() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(1001, 32, 32);               // Primary Mountain / Lava (10,10)
  src->addSolid(2001, 32, 32);               // 64x64 Rock SE (11,10)
  src->addRect(2002, 32, 32, 16, 0, 32, 32); // 64x64 Rock SW overhang onto (10,10) [16..32)
  src->addSolid(2003, 32, 32);               // 64x64 Rock NE (11,9)
  src->addRect(2004, 32, 32, 16, 0, 32, 32); // 64x64 Rock NW (10,9)

  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(2001) && sm.ensureAlphaMaskLoaded(2002) &&
              sm.ensureAlphaMaskLoaded(2003) && sm.ensureAlphaMaskLoaded(2004),
          "preload 64x64 rock/wall masks failed");
  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeDef(100, ItemGroup::Ground, {1001}),
      makeDef(200, ItemGroup::None, {2001, 2002, 2003, 2004}, 2, 2),
      makeDef(201, ItemGroup::None, {2001, 2002, 2003, 2004}, 2, 2),
  });
  const auto *wallType = cd.getItemTypeByServerId(201);

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position anchor{10, 10, 7};

  // A) Unified Gold merge with 3-tier layer groups: 1x1 Primary Mountain ground
  //    (10,10, g=1) + 64x64 SE AutoBorderDelta rock (11,10, g=3) fuse into
  //    3584px Gold (0 occluded): 0 internal quadrant seam at x=32 (both g=3),
  //    crisp foreground rock silhouette edge at x=16 (g=3 > g=1, 0 duplicate on x=15)!
  PreviewTileData mountainTile = makeTile(0, 0, true, {{100, PreviewItemRole::Primary}});
  PreviewTileData rockTile = makeTile(1, 0, false, {{200, PreviewItemRole::AutoBorderDelta}});

  PreviewTileOverrideProvider overrides;
  require(overrides.rebuild(map, &cd, {mountainTile, rockTile}, anchor, false,
                            1u, 1u, map.getRevision()),
          "override rebuild must succeed");

  ViewSettings vs;
  WysiwygPreviewSilhouetteRequest req{.map = &map, .preview_overrides = &overrides,
                                      .client_data = &cd, .sprite_manager = &sm,
                                      .view_settings = &vs, .active_floor = 7, .zoom = 1.0f};

  WysiwygPreviewSilhouetteResult out;
  WysiwygPreviewSilhouetteBuilder::build(req, out);
  require(out.active && out.has_primary && !out.has_alert,
          "must produce unified Primary Gold mask");

  size_t p_vis = 0, p_occ = 0;
  countMaskBits(out.primary.mask, p_vis, p_occ);
  require(p_vis == 3584u && p_occ == 0u,
          "Primary ground + AutoBorderDelta 64x64 rock must fuse into 3584px Gold (vis=" +
              std::to_string(p_vis) + ", occ=" + std::to_string(p_occ) + ")");
  require((sampleWorldRel(out.primary.mask, 16, 16) & UnifiedMaskData::kBitEdgeLeft) != 0u &&
              (sampleWorldRel(out.primary.mask, 15, 16) & UnifiedMaskData::kBitEdgeRight) == 0u &&
              (sampleWorldRel(out.primary.mask, 32, 16) & UnifiedMaskData::kBitEdgeLeft) == 0u &&
              (sampleWorldRel(out.primary.mask, 31, 16) & UnifiedMaskData::kBitEdgeRight) == 0u &&
              (sampleWorldRel(out.primary.mask, 0, 16) & UnifiedMaskData::kBitEdgeLeft) != 0u &&
              (sampleWorldRel(out.primary.mask, 63, 16) & UnifiedMaskData::kBitEdgeRight) != 0u,
          "rock(g=3) over ground(g=1) must emit crisp rock edge at x=16, 0 quadrant seam at x=32");

  // B) 2.5D depth: real untouched ContextExisting Brick Wall at (11,10,7)
  //    overhangs BOTH Primary (10,10,7) and AutoBorderDelta (10,9,7), strictly
  //    occluding the hidden right half of both tiles (1024 vis / 1024 occ)!
  auto wallItem = std::make_unique<Item>(201);
  wallItem->setType(wallType);
  map.getOrCreateTile({11, 10, 7})->addItemDirect(std::move(wallItem));

  PreviewTileData neighborTile = makeTile(0, -1, false, {{100, PreviewItemRole::AutoBorderDelta}});

  require(overrides.rebuild(map, &cd, {mountainTile, neighborTile}, anchor,
                            false, 2u, 1u, map.getRevision()),
          "2.5D wall occlusion rebuild failed");
  WysiwygPreviewSilhouetteBuilder::build(req, out);
  countMaskBits(out.primary.mask, p_vis, p_occ);
  require(out.has_primary && p_vis == 1024u && p_occ == 1024u,
          "real untouched Brick Wall must occlude right halves of unified Gold (vis=" +
              std::to_string(p_vis) + ", occ=" + std::to_string(p_occ) + ")");
}

void testMultiFloorUpperRoofOcclusionOnBothPasses() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(1001, 32, 32);               // Primary ground
  src->addSolid(1002, 32, 32);               // Secondary neighbor ground
  src->addRect(1003, 32, 32, 0, 0, 32, 16);  // Upper-floor half-roof (top 16 rows)

  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(1003),
          "existing map roof occluder sprite must be decoded in SpriteManager");
  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeDef(100, ItemGroup::Ground, {1001}),
      makeDef(101, ItemGroup::Ground, {1002}),
      makeDef(102, ItemGroup::Ground, {1003}),
  });
  const auto *roofType = cd.getItemTypeByServerId(102);

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  // When viewing active_floor=6 (show_all_floors=true -> renders z=7 then z=6),
  // z=6 shifts (-32, -32) relative to z=7: (11,11,6) covers (10,10,7) and
  // (12,11,6) covers (11,10,7).
  auto placeRoof = [&](Position p) {
    auto it = std::make_unique<Item>(102);
    it->setType(roofType);
    map.getOrCreateTile(p)->setGround(std::move(it));
  };
  placeRoof({11, 11, 6});
  placeRoof({12, 11, 6});

  PreviewTileData primTile = makeTile(0, 0, true, {{100, PreviewItemRole::Primary}});
  PreviewTileData secTile = makeTile(1, 0, false, {{101, PreviewItemRole::AutoBorderDelta}});

  PreviewTileOverrideProvider overrides;
  require(overrides.rebuild(map, &cd, {primTile, secTile}, {10, 10, 7}, false,
                            1u, 1u, map.getRevision()),
          "roof test override rebuild failed");

  ViewSettings vs;
  vs.show_all_floors = true;
  WysiwygPreviewSilhouetteRequest req{.map = &map,
                                      .preview_overrides = &overrides,
                                      .client_data = &cd,
                                      .sprite_manager = &sm,
                                      .view_settings = &vs,
                                      .active_floor = 6};

  WysiwygPreviewSilhouetteResult out;
  WysiwygPreviewSilhouetteBuilder::build(req, out);
  require(out.has_primary && !out.has_alert, "unified pass must succeed");

  size_t p_vis = 0, p_occ = 0;
  countMaskBits(out.primary.mask, p_vis, p_occ);
  require(p_vis == 1024u && p_occ == 1024u,
          "z-1 half-roofs must occlude top halves of unified Primary + AutoBorderDelta mask");

  // Conversely, when active_floor=7, z=6 is above the viewer (not rendered in
  // TerrainPass), so z=6 roofs must NOT falsely occlude floor-7 previews.
  req.active_floor = 7;
  WysiwygPreviewSilhouetteBuilder::build(req, out);
  require(out.has_primary, "floor-7 view must still build unified pass");
  countMaskBits(out.primary.mask, p_vis, p_occ);
  require(p_vis == 2048u && p_occ == 0u,
          "hidden z=6 roof above active_floor=7 must not falsely occlude");
}

void testAlertModesDeletedTileAndSilentNeighborRemoval() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(1001, 32, 32);               // Ground
  src->addRect(1002, 32, 32, 8, 8, 24, 24);  // 16x16 doomed/invalid prop (256 px)
  src->addRect(1005, 32, 32, 0, 0, 8, 32);   // 8x32 OldWBorder (256 px)
  src->addRect(1006, 32, 32, 0, 0, 8, 16);   // Upright boulder covering top half (128 px)
  src->addRect(1007, 32, 32, 0, 0, 32, 8);   // NewNWBorder top bar [0..32)x[0..8) = 256 px (64 px overlap with OldWBorder)
  src->addSolid(1008, 32, 32);               // Cold pruned void-border ground (1024 px)

  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(1006), "preload boulder occluder failed");
  ClientDataService cd;
  ItemDefinition oldBorderDef = makeDef(205, ItemGroup::None, {1005});
  oldBorderDef.flags = Domain::ItemFlag::AlwaysOnBottom;
  oldBorderDef.always_on_top_order = 1;
  ItemDefinition newBorderDef = makeDef(207, ItemGroup::None, {1007});
  newBorderDef.flags = Domain::ItemFlag::AlwaysOnBottom;
  newBorderDef.always_on_top_order = 1;
  cd.getMutableItemDefinitionStore().setItems({
      makeDef(100, ItemGroup::Ground, {1001}),
      makeDef(108, ItemGroup::Ground, {1008}),
      makeDef(200, ItemGroup::None, {1002}),
      oldBorderDef,
      makeDef(206, ItemGroup::None, {1006}),
      newBorderDef,
  });
  const auto *gt = cd.getItemTypeByServerId(100);
  const auto *pt = cd.getItemTypeByServerId(200);
  const auto *bt = cd.getItemTypeByServerId(205);
  const auto *ut = cd.getItemTypeByServerId(206);

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  auto *t0 = map.getOrCreateTile({10, 10, 7});
  {
    auto g = std::make_unique<Item>(100);
    g->setType(gt);
    t0->setGround(std::move(g));
    auto prop = std::make_unique<Item>(200);
    prop->setType(pt);
    t0->addItemDirect(std::move(prop));
  }
  auto *t1 = map.getOrCreateTile({11, 10, 7});
  {
    auto g = std::make_unique<Item>(100);
    g->setType(gt);
    t1->setGround(std::move(g));
    auto oldBorder = std::make_unique<Item>(205);
    oldBorder->setType(bt);
    t1->addItemDirect(std::move(oldBorder));
  }

  ViewSettings vs;
  PreviewTileOverrideProvider overrides;
  WysiwygPreviewSilhouetteRequest req{.map = &map,
                                      .preview_overrides = &overrides,
                                      .client_data = &cd,
                                      .sprite_manager = &sm,
                                      .view_settings = &vs,
                                      .active_floor = 7};

  // 3a) DoomedEntities (Ctrl+Erase Doodad)
  PreviewTileData doomedTile = makeTile(0, 0, true, {{200, PreviewItemRole::Doomed}});
  doomedTile.replace_map_hooks = false;
  require(overrides.rebuild(map, &cd, {doomedTile}, {10, 10, 7}, false, 1u, 1u,
                            map.getRevision()),
          "doomed rebuild failed");
  WysiwygPreviewSilhouetteResult res;
  WysiwygPreviewSilhouetteBuilder::build(req, res);
  size_t a_vis = 0, a_occ = 0;
  countMaskBits(res.alert.mask, a_vis, a_occ);
  require(res.has_alert && !res.has_primary &&
              res.alert_kind == PreviewAlertKind::DoomedEntities &&
              a_vis == 256u,
          "Doomed alert must emit outline-only 256px sprite mask");

  // 3b) LiveEraseAftermath (TileOverrideKind::Delete) + deleted neighbor
  PreviewTileData delPrimary = makeTile(0, 0, true, {}, true);
  PreviewTileData delNeighbor = makeTile(1, 0, false, {}, true);
  delPrimary.replace_map_hooks = delNeighbor.replace_map_hooks = false;
  require(overrides.rebuild(map, &cd, {delPrimary, delNeighbor}, {10, 10, 7},
                            false, 2u, 1u, map.getRevision()),
          "delete rebuild failed");
  WysiwygPreviewSilhouetteBuilder::build(req, res);
  countMaskBits(res.alert.mask, a_vis, a_occ);
  require(res.has_alert && !res.has_primary &&
              res.alert_kind == PreviewAlertKind::LiveEraseAftermath &&
              a_vis == 1024u,
          "Delete aftermath must highlight only primary 32x32 tile in Red Alert");

  // 3c-1) Removed neighbor border ghost ([Stone(ContextExisting), OldBorder(Doomed),
  //       Boulder(ContextExisting)]) + footprint [Dirt(Primary)]:
  //       Primary Gold = 1024px, Alert Red+hatch = exact 8x32 border (NOT 1024px box!),
  //       occluded in 2.5D by upright boulder (128 vis / 128 occ).
  {
    auto boulder = std::make_unique<Item>(206);
    boulder->setType(ut);
    t1->addItemDirect(std::move(boulder));
  }
  PreviewTileData drawPrimary = makeTile(0, 0, true, {{100, PreviewItemRole::Primary}});
  PreviewTileData removedNb = makeTile(
      1, 0, false,
      {{100, PreviewItemRole::ContextExisting},
       {205, PreviewItemRole::Doomed},
       {206, PreviewItemRole::ContextExisting}});
  require(overrides.rebuild(map, &cd, {drawPrimary, removedNb}, {10, 10, 7},
                            false, 3u, 1u, map.getRevision()),
          "doomed neighbor rebuild failed");
  WysiwygPreviewSilhouetteBuilder::build(req, res);
  size_t p_vis = 0, p_occ = 0;
  countMaskBits(res.primary.mask, p_vis, p_occ);
  countMaskBits(res.alert.mask, a_vis, a_occ);
  require(res.has_primary && res.has_alert &&
              res.alert_kind == PreviewAlertKind::DoomedEntities &&
              p_vis == 1024u && a_vis == 128u && a_occ == 128u,
          "removed neighbor border must emit boulder-occluded 128/128 Red outline mask");

  // 3c-2) Mixed footprint ([Dirt(Primary), OldFootprintBorder(Doomed, 8x32)])
  //       + neighbor ([Dirt(ContextExisting), OldWBorder(Doomed, 8x32),
  //       NewNWBorder(AutoBorderDelta, 32x8)], both order=1; overlap is 8x8=64px):
  //       Unified Gold = 1024 (footprint, invisible Doomed does NOT occlude!) + 256 (neighbor) = 1280 vis / 0 occ;
  //       Red Alert = 256 (footprint) + 192 (non-overlapped neighbor tail) = 448 vis / 64 occ!
  PreviewTileData mixedFp = makeTile(
      0, 0, true, {{100, PreviewItemRole::Primary}, {205, PreviewItemRole::Doomed}});
  PreviewTileData mixedNb = makeTile(
      1, 0, false,
      {{100, PreviewItemRole::ContextExisting},
       {205, PreviewItemRole::Doomed},
       {207, PreviewItemRole::AutoBorderDelta}});
  require(overrides.rebuild(map, &cd, {mixedFp, mixedNb}, {10, 10, 7}, false,
                            31u, 1u, map.getRevision()),
          "2-pass mixed rebuild failed");
  WysiwygPreviewSilhouetteBuilder::build(req, res);
  countMaskBits(res.primary.mask, p_vis, p_occ);
  countMaskBits(res.alert.mask, a_vis, a_occ);
  require(res.has_primary && res.has_alert &&
              res.alert_kind == PreviewAlertKind::DoomedEntities &&
              p_vis == 1280u && p_occ == 0u && a_vis == 448u &&
              a_occ == 64u,
          "2-pass Gold/Red must occlude cleanly (p=" + std::to_string(p_vis) + "/" +
              std::to_string(p_occ) + ", a=" + std::to_string(a_vis) + "/" +
              std::to_string(a_occ) + ")");

  // 3c-3) Pruned void-border neighbor (ground_role == Doomed, cold sprite 1008, no items)
  PreviewTileData prunedNb = makeTile(1, 0, false, {{108, PreviewItemRole::Doomed}});
  require(overrides.rebuild(map, &cd, {prunedNb}, {10, 10, 7}, false, 32u, 1u,
                            map.getRevision()),
          "pruned ground rebuild failed");
  WysiwygPreviewSilhouetteBuilder::build(req, res);
  countMaskBits(res.alert.mask, a_vis, a_occ);
  require(!res.has_primary && res.has_alert &&
              res.alert_kind == PreviewAlertKind::DoomedEntities &&
              a_vis == 1024u && a_occ == 0u &&
              sm.getAlphaMaskCache().hasMask(1008u),
          "pruned ground_role==Doomed must predecode and emit 1024px Red outline");

  // 3c-4) Unified isErase (Surviving + Doomed on footprint, Surviving + AutoBorderDelta on neighbor)
  PreviewTileData eraseFp = makeTile(
      0, 0, true, {{100, PreviewItemRole::Surviving}, {205, PreviewItemRole::Doomed}}, true);
  PreviewTileData eraseNb = makeTile(
      1, 0, false,
      {{100, PreviewItemRole::Surviving}, {207, PreviewItemRole::AutoBorderDelta}}, true);
  require(overrides.rebuild(map, &cd, {eraseFp, eraseNb}, {10, 10, 7}, false,
                            33u, 1u, map.getRevision()),
          "unified isErase rebuild failed");
  WysiwygPreviewSilhouetteBuilder::build(req, res);
  countMaskBits(res.primary.mask, p_vis, p_occ);
  countMaskBits(res.alert.mask, a_vis, a_occ);
  require(res.has_primary && res.has_alert &&
              res.alert_kind == PreviewAlertKind::DoomedEntities &&
              p_vis == 256u && p_occ == 0u && a_vis == 256u && a_occ == 0u,
          "unified isErase must emit Gold shoreline + sprite-exact Red Doomed");

  // 3d) InvalidPlacement
  PreviewTileData invalidTile = makeTile(0, 0, true, {{200, PreviewItemRole::Primary}});
  invalidTile.is_invalid = true;
  require(overrides.rebuild(map, &cd, {invalidTile}, {10, 10, 7}, false, 4u, 1u,
                            map.getRevision()),
          "invalid rebuild failed");
  WysiwygPreviewSilhouetteBuilder::build(req, res);
  countMaskBits(res.alert.mask, a_vis, a_occ);
  require(res.has_alert && !res.has_primary &&
              res.alert_kind == PreviewAlertKind::InvalidPlacement &&
              a_vis == 256u,
          "InvalidPlacement must emit unhatched 256px alert mask");
}

void testMergedUnionContoursAndSameTileGroundBorder() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(1001, 32, 32);
  src->addRect(1002, 32, 32, 0, 0, 32, 8); // Top border (32x8 = 256px)
  src->addRect(1003, 32, 32, 0, 0, 8, 32); // Left grass border (8x32 = 256px)
  SpriteManager sm(src);
  ClientDataService cd;
  ItemDefinition bDef = makeDef(200, ItemGroup::None, {1002});
  ItemDefinition lDef = makeDef(201, ItemGroup::None, {1003});
  bDef.flags = lDef.flags = Domain::ItemFlag::AlwaysOnBottom;
  bDef.always_on_top_order = lDef.always_on_top_order = 1;
  cd.getMutableItemDefinitionStore().setItems(
      {makeDef(100, ItemGroup::Ground, {1001}), bDef, lDef});

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position anchor{10, 10, 7};
  PreviewTileOverrideProvider overrides;
  ViewSettings vs;
  WysiwygPreviewSilhouetteRequest req{.map = &map, .preview_overrides = &overrides,
                                      .client_data = &cd, .sprite_manager = &sm,
                                      .view_settings = &vs, .active_floor = 7};

  // 1) Same-layer adjacent Primary grounds (g=1), AutoBorderDelta borders (g=2),
  //    and Doomed borders (g=2) merge cleanly with 0 internal cross-seam edge bits.
  require(overrides.rebuild(
              map, &cd,
              {makeTile(0, 0, true, {{100, PreviewItemRole::Primary}}),
               makeTile(1, 0, true, {{100, PreviewItemRole::Primary}}),
               makeTile(0, 1, false, {{200, PreviewItemRole::AutoBorderDelta}}),
               makeTile(1, 1, false, {{200, PreviewItemRole::AutoBorderDelta}}),
               makeTile(0, 2, false, {{200, PreviewItemRole::Doomed}}),
               makeTile(1, 2, false, {{200, PreviewItemRole::Doomed}})},
              anchor, false, 1u, 1u, map.getRevision()),
          "adjacent merged rebuild failed");
  WysiwygPreviewSilhouetteResult out;
  WysiwygPreviewSilhouetteBuilder::build(req, out);
  require(out.has_primary && out.has_alert, "unified Gold and Alert passes must build");
  const auto isCleanMerged = [](const UnifiedMaskData &m, int y) {
    return (sampleWorldRel(m, 32, y) & UnifiedMaskData::kBitEdgeLeft) == 0u &&
           (sampleWorldRel(m, 31, y) & UnifiedMaskData::kBitEdgeRight) == 0u &&
           (sampleWorldRel(m, 0, y) & UnifiedMaskData::kBitEdgeLeft) != 0u &&
           (sampleWorldRel(m, 63, y) & UnifiedMaskData::kBitEdgeRight) != 0u;
  };
  require(isCleanMerged(out.primary.mask, 16) && isCleanMerged(out.primary.mask, 36) &&
              isCleanMerged(out.alert.mask, 68),
          "same-layer adjacent pairs must merge cleanly with 0 internal seams");

  // 2) Grass border (g=2, 8x32 on [0..8)) sitting ON TOP of Dirt ground (g=1, 32x32):
  //    BOTH outer left edge (x=0) AND inner grass-to-dirt seam (x=7 kBitEdgeRight) are
  //    outlined in the SAME Gold pass, with 0 duplicate on Dirt x=8!
  require(overrides.rebuild(
              map, &cd,
              {makeTile(0, 0, true,
                        {{100, PreviewItemRole::Primary},
                         {201, PreviewItemRole::AutoBorderDelta}})},
              anchor, false, 2u, 1u, map.getRevision()),
          "same-tile ground+border rebuild failed");
  WysiwygPreviewSilhouetteBuilder::build(req, out);
  size_t p_vis = 0, p_occ = 0;
  countMaskBits(out.primary.mask, p_vis, p_occ);
  require(out.has_primary && !out.has_alert && p_vis == 1024u && p_occ == 0u &&
              (sampleWorldRel(out.primary.mask, 0, 16) & UnifiedMaskData::kBitEdgeLeft) != 0u &&
              (sampleWorldRel(out.primary.mask, 7, 16) & UnifiedMaskData::kBitEdgeRight) != 0u &&
              (sampleWorldRel(out.primary.mask, 8, 16) & UnifiedMaskData::kBitEdgeLeft) == 0u,
          "border(g=2) over ground(g=1) must emit outer x=0 + inner x=7 seam (0 dup at x=8)");
}

void testCarpetClosedOuterSilhouetteWith25dOcclusion() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(1001, 32, 32);                 // Grass ground
  src->addRect(1002, 32, 32, 0, 0, 32, 8);     // Flat 1x1 grass border (order=1)
  src->addRect(1003, 32, 32, 12, 12, 18, 30);  // Inset carpet strips with 6px gap [18..24) -> 18x18=324px
  src->addRect(1003, 32, 32, 24, 12, 30, 30);
  src->addRect(1004, 32, 32, 16, 12, 26, 22);  // Pine tree over sealed gap [18..24) (10x10=100px)
  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(1001) && sm.ensureAlphaMaskLoaded(1002) &&
              sm.ensureAlphaMaskLoaded(1004),
          "preload carpet underlay/tree masks failed");
  ClientDataService cd;
  ItemDefinition bDef = makeDef(200, ItemGroup::None, {1002}), cDef = makeDef(201, ItemGroup::None, {1003});
  bDef.flags = cDef.flags = Domain::ItemFlag::AlwaysOnBottom;
  bDef.always_on_top_order = cDef.always_on_top_order = 1;
  cd.getMutableItemDefinitionStore().setItems(
      {makeDef(100, ItemGroup::Ground, {1001}), bDef, cDef, makeDef(202, ItemGroup::None, {1004})});
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position anchor{10, 10, 7};
  PreviewTileOverrideProvider overrides;
  ViewSettings vs;
  WysiwygPreviewSilhouetteRequest req{.map = &map, .preview_overrides = &overrides,
                                      .client_data = &cd, .sprite_manager = &sm,
                                      .view_settings = &vs, .active_floor = 7};
  constexpr uint8_t kAllEdges = UnifiedMaskData::kBitEdgeTop | UnifiedMaskData::kBitEdgeBot |
                                UnifiedMaskData::kBitEdgeLeft | UnifiedMaskData::kBitEdgeRight;
  auto checkClosed = [&](const UnifiedMaskData &m, const char *label) {
    size_t vis = 0, occ = 0;
    countMaskBits(m, vis, occ);
    require(vis == 224u && occ == 100u && (sampleWorldRel(m, 4, 4) & 0x03u) == 0u &&
                (sampleWorldRel(m, 20, 26) & 0x03u) == UnifiedMaskData::kBitVisible &&
                (sampleWorldRel(m, 20, 26) & kAllEdges) == 0u &&
                (sampleWorldRel(m, 20, 16) & 0x03u) == UnifiedMaskData::kBitOccluded,
            label);
  };
  PreviewTileData drawCarpet = makeTile(
      0, 0, true, {{100, PreviewItemRole::ContextExisting}, {200, PreviewItemRole::ContextExisting},
                   {201, PreviewItemRole::Primary}, {202, PreviewItemRole::ContextExisting}});
  drawCarpet.use_closed_outer_silhouette = true;
  require(overrides.rebuild(map, &cd, {drawCarpet}, anchor, false, 1u, 1u, map.getRevision()), "carpet draw failed");
  WysiwygPreviewSilhouetteResult out;
  WysiwygPreviewSilhouetteBuilder::build(req, out);
  require(out.has_primary && !out.has_alert, "carpet draw must emit Primary only");
  checkClosed(out.primary.mask, "carpet draw must hug inset pebbles, seal 6px gap & occlude under tree");

  PreviewTileData eraseCarpet = makeTile(
      0, 0, true, {{100, PreviewItemRole::Surviving}, {200, PreviewItemRole::Surviving},
                   {201, PreviewItemRole::Doomed}, {202, PreviewItemRole::Surviving}}, true);
  eraseCarpet.use_closed_outer_silhouette = true;
  require(overrides.rebuild(map, &cd, {eraseCarpet}, anchor, false, 2u, 1u, map.getRevision()), "carpet erase failed");
  WysiwygPreviewSilhouetteBuilder::build(req, out);
  require(!out.has_primary && out.has_alert &&
              out.alert_kind == PreviewAlertKind::DoomedEntities,
          "carpet Ctrl+Erase must emit outline-only Doomed alert");
  checkClosed(out.alert.mask, "carpet Ctrl+Erase must hug inset pebbles, seal gap & occlude under tree");
}

void testSteadyCacheHitAndProgressivePredecode() {
  auto src = std::make_shared<MockSpriteSource>();
  std::vector<ItemDefinition> defs;
  for (uint16_t i = 0; i < 70u; ++i) {
    const uint32_t sid = 5000u + i;
    src->addSolid(sid, 32, 32);
    defs.push_back(makeDef(static_cast<uint16_t>(sid), ItemGroup::Ground, {sid}));
  }
  src->addSolid(6001, 32, 32);
  src->addRect(6002, 32, 32, 4, 4, 28, 28);
  defs.push_back(makeDef(6000, ItemGroup::Ground, {6001, 6002}, 1, 1, 2));

  SpriteManager sm(src);
  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));
  ChunkedMap map;
  map.createNew(128, 64, 1098);
  std::vector<PreviewTileData> coldTiles;
  coldTiles.reserve(70u);
  for (int i = 0; i < 70; ++i) {
    coldTiles.push_back(
        makeTile(i, 0, true, {{static_cast<uint32_t>(5000 + i), PreviewItemRole::Primary}}));
  }
  PreviewTileOverrideProvider overrides;
  require(overrides.rebuild(map, &cd, coldTiles, {0, 0, 7}, false, 1u, 1u, map.getRevision()),
          "70-tile rebuild failed");
  ViewSettings vs;
  WysiwygPreviewSilhouetteCache cache;
  WysiwygPreviewSilhouetteRequest req{.map = &map,
                                      .preview_overrides = &overrides,
                                      .client_data = &cd,
                                      .sprite_manager = &sm,
                                      .view_settings = &vs,
                                      .active_floor = 7};

  const auto &f1 = WysiwygPreviewSilhouetteBuilder::updateCached(req, cache);
  require(f1.has_primary && f1.had_missing_masks && sm.getAlphaMaskCache().size() == 64u,
          "Frame 1 must predecode 64 cold sprites and flag had_missing_masks");
  const uint64_t f1_rev = f1.primary.mask.revision;
  const auto &f2 = WysiwygPreviewSilhouetteBuilder::updateCached(req, cache);
  require(f2.has_primary && !f2.had_missing_masks && sm.getAlphaMaskCache().size() == 70u &&
              f2.primary.mask.revision > f1_rev,
          "Frame 2 must finish remaining 6 cold sprites and clear had_missing_masks");
  const uint64_t f2_rev = f2.primary.mask.revision;
  req.anim_item_ms = 500;
  req.anim_creature_ms = 500;
  require(WysiwygPreviewSilhouetteBuilder::updateCached(req, cache).primary.mask.revision == f2_rev,
          "steady frame on static targets must hit cache with 0 rebuilds");

  require(overrides.rebuild(map, &cd, {makeTile(0, 0, true, {{6000, PreviewItemRole::Primary}})},
                            {10, 10, 7}, false, 2u, 1u, map.getRevision()),
          "animated rebuild failed");
  req.anim_item_ms = 0;
  const auto &a0 = WysiwygPreviewSilhouetteBuilder::updateCached(req, cache);
  require(a0.has_primary && a0.has_animated_targets, "animated target must set has_animated_targets");
  const uint64_t a0_rev = a0.primary.mask.revision;
  req.anim_item_ms = 50;
  require(WysiwygPreviewSilhouetteBuilder::updateCached(req, cache).primary.mask.revision == a0_rev,
          "same 100ms bucket must hit cache");
  req.anim_item_ms = 250;
  require(WysiwygPreviewSilhouetteBuilder::updateCached(req, cache).primary.mask.revision > a0_rev,
          "new 100ms bucket on animated target must rebuild");
}

void testCompositeSecondaryOverrideSwapInvalidatesCache() {
  class SingleRoofOverride final : public Domain::ITileOverrideProvider {
  public:
    SingleRoofOverride(Position pos, Domain::Tile tile, uint64_t rev)
        : pos_(pos), tile_(std::move(tile)), rev_(rev) {}
    bool hasOverridesInChunk(int32_t cx, int32_t cy, int16_t z) const noexcept override {
      return z == pos_.z && cx == (pos_.x >> 5) && cy == (pos_.y >> 5);
    }
    const Domain::Tile *findOverrideTile(int32_t x, int32_t y, int16_t z) const noexcept override {
      return (x == pos_.x && y == pos_.y && z == pos_.z) ? &tile_ : nullptr;
    }
    void collectOverrideChunks(int32_t min_cx, int32_t min_cy, int32_t max_cx, int32_t max_cy,
                               int16_t z, std::vector<std::pair<int32_t, int32_t>> &out) const override {
      const int32_t cx = pos_.x >> 5, cy = pos_.y >> 5;
      if (z == pos_.z && cx >= min_cx && cx <= max_cx && cy >= min_cy && cy <= max_cy)
        out.emplace_back(cx, cy);
    }
    void collectOverridePositionsInChunk(int32_t cx, int32_t cy, int16_t z,
                                         std::vector<Position> &out) const override {
      if (hasOverridesInChunk(cx, cy, z)) out.push_back(pos_);
    }
    uint64_t getOverrideRevision() const noexcept override { return rev_; }

  private:
    Position pos_{};
    Domain::Tile tile_;
    uint64_t rev_ = 1u;
  };

  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(1001, 32, 32);
  src->addRect(1003, 32, 32, 0, 0, 32, 16);
  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(1001) && sm.ensureAlphaMaskLoaded(1003), "preload failed");
  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeDef(100, ItemGroup::Ground, {1001}),
      makeDef(102, ItemGroup::Ground, {1003}),
  });
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  PreviewTileOverrideProvider preview;
  require(preview.rebuild(map, &cd, {makeTile(0, 0, true, {{100, PreviewItemRole::Primary}})},
                          {10, 10, 7}, false, 1u, 1u, map.getRevision()),
          "composite preview rebuild failed");
  const Position roofPos{11, 11, 6};
  Domain::Tile roofTile(roofPos);
  {
    auto g = std::make_unique<Item>(102);
    g->setType(cd.getItemTypeByServerId(102));
    roofTile.setGround(std::move(g));
  }
  SingleRoofOverride roofOverride(roofPos, std::move(roofTile), 42u);
  Domain::CompositeTileOverrideProvider composite(&preview, nullptr);
  ViewSettings vs;
  vs.show_all_floors = true;
  WysiwygPreviewSilhouetteCache cache;
  WysiwygPreviewSilhouetteRequest req{.map = &map,
                                      .preview_overrides = &preview,
                                      .effective_overrides = &composite,
                                      .client_data = &cd,
                                      .sprite_manager = &sm,
                                      .view_settings = &vs,
                                      .active_floor = 6};

  const auto &r1 = WysiwygPreviewSilhouetteBuilder::updateCached(req, cache);
  size_t vis = 0, occ = 0;
  countMaskBits(r1.primary.mask, vis, occ);
  require(r1.has_primary && vis == 1024u && occ == 0u, "without roof must be 1024px visible");
  const uint64_t rev1 = r1.primary.mask.revision;
  composite.setProviders(&preview, &roofOverride);
  const auto &r2 = WysiwygPreviewSilhouetteBuilder::updateCached(req, cache);
  countMaskBits(r2.primary.mask, vis, occ);
  require(r2.primary.mask.revision > rev1 && vis == 512u && occ == 512u,
          "swapping secondary roof override must invalidate cache and occlude top half");
  const uint64_t rev2 = r2.primary.mask.revision;
  composite.setProviders(&preview, nullptr);
  const auto &r3 = WysiwygPreviewSilhouetteBuilder::updateCached(req, cache);
  countMaskBits(r3.primary.mask, vis, occ);
  require(r3.primary.mask.revision > rev2 && vis == 1024u && occ == 0u,
          "removing secondary roof override must invalidate cache and restore 1024px");
}

void testDoomedBorderDoesNotOccludePrimaryOrSuppressInnerSeam() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(1001, 32, 32);               // New Ground (Primary, g=1)
  src->addRect(1002, 32, 32, 0, 0, 32, 24);  // Removed old cnw border (Doomed)
  src->addRect(1003, 32, 32, 0, 0, 12, 32);  // New w border (AutoBorderDelta, g=2)
  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(1001) && sm.ensureAlphaMaskLoaded(1002) &&
              sm.ensureAlphaMaskLoaded(1003),
          "preload doomed-border regression masks failed");

  ClientDataService cd;
  ItemDefinition cnwDef = makeDef(200, ItemGroup::None, {1002});
  ItemDefinition wDef = makeDef(201, ItemGroup::None, {1003});
  cnwDef.flags = wDef.flags = Domain::ItemFlag::AlwaysOnBottom;
  cnwDef.always_on_top_order = wDef.always_on_top_order = 1;
  cd.getMutableItemDefinitionStore().setItems(
      {makeDef(100, ItemGroup::Ground, {1001}), cnwDef, wDef});

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position anchor{10, 10, 7};
  PreviewTileOverrideProvider overrides;
  PreviewTileData tile = makeTile(
      0, 0, true,
      {{100, PreviewItemRole::Primary},
       {200, PreviewItemRole::Doomed},
       {201, PreviewItemRole::AutoBorderDelta}});
  require(overrides.rebuild(map, &cd, {tile}, anchor, false, 1u, 1u, map.getRevision()),
          "doomed-border regression rebuild failed");

  ViewSettings vs;
  WysiwygPreviewSilhouetteRequest req{.map = &map, .preview_overrides = &overrides,
                                      .client_data = &cd, .sprite_manager = &sm,
                                      .view_settings = &vs, .active_floor = 7};
  WysiwygPreviewSilhouetteResult res;
  WysiwygPreviewSilhouetteBuilder::build(req, res);

  size_t p_vis = 0, p_occ = 0, a_vis = 0, a_occ = 0;
  countMaskBits(res.primary.mask, p_vis, p_occ);
  countMaskBits(res.alert.mask, a_vis, a_occ);
  require(res.has_primary && p_vis == 1024u && p_occ == 0u,
          "hidden Doomed border must emit 0 kBitOccluded pixels in Primary pass (vis=" +
              std::to_string(p_vis) + ", occ=" + std::to_string(p_occ) + ")");
  require((sampleWorldRel(res.primary.mask, 20, 10) & 0x03u) ==
              UnifiedMaskData::kBitVisible,
          "ground under hidden Doomed border must stay kBitVisible in Primary pass");
  require((sampleWorldRel(res.primary.mask, 11, 10) &
           UnifiedMaskData::kBitEdgeRight) != 0u &&
              (sampleWorldRel(res.primary.mask, 12, 10) &
               UnifiedMaskData::kBitEdgeLeft) == 0u,
          "new w border (g=2) must emit inner kBitEdgeRight at x=11 against Ground (g=1)");
  require(res.has_alert && res.alert_kind == PreviewAlertKind::DoomedEntities &&
              a_vis == 480u && a_occ == 288u &&
              (sampleWorldRel(res.alert.mask, 20, 10) & 0x03u) ==
                  UnifiedMaskData::kBitVisible,
          "Doomed cnw border must still produce valid Red alert mask at (20,10)");
}

} // namespace

TME_TEST_MAIN(WysiwygPreviewSilhouetteTests) {
  try {
    testUnifiedGoldSeOverhangAnd25dOcclusion();
    testMultiFloorUpperRoofOcclusionOnBothPasses();
    testAlertModesDeletedTileAndSilentNeighborRemoval();
    testMergedUnionContoursAndSameTileGroundBorder();
    testCarpetClosedOuterSilhouetteWith25dOcclusion();
    testSteadyCacheHitAndProgressivePredecode();
    testCompositeSecondaryOverrideSwapInvalidatesCache();
    testDoomedBorderDoesNotOccludePrimaryOrSuppressInnerSeam();
    std::cout << "WysiwygPreviewSilhouetteTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "WysiwygPreviewSilhouetteTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
