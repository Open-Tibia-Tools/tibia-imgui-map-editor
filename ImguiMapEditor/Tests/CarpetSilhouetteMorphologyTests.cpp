#include "Rendering/Selection/UnifiedSilhouetteMask.h"
#include "Rendering/Selection/WysiwygPreviewSilhouetteBuilder.h"
#include "Domain/ChunkedMap.h"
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
#include <initializer_list>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace MapEditor;
using Rendering::UnifiedMaskData;
using Rendering::WysiwygPreviewSilhouetteBuilder;
using Rendering::WysiwygPreviewSilhouetteRequest;
using Rendering::WysiwygPreviewSilhouetteResult;
using Domain::ChunkedMap;
using Domain::Item;
using Domain::ItemDefinition;
using Domain::ItemGroup;
using Domain::Position;
using Services::ClientDataService;
using Services::Preview::PreviewItemRole;
using Services::Preview::PreviewTileData;
using Services::Preview::PreviewTileOverrideProvider;
using Services::SpriteManager;
using Services::ViewSettings;
using TestSupport::countMaskBits;
using TestSupport::makePreviewTile;
using TestSupport::makeSimpleDef;
using TestSupport::MockSpriteSource;
using TestSupport::require;
using TestSupport::sampleWorldRel;

PreviewTileData makeCarpetTile(
    int dx, int dy,
    std::initializer_list<std::pair<uint32_t, PreviewItemRole>> items) {
  return makePreviewTile(dx, dy, true, items, false, true);
}

constexpr uint8_t kAllEdges =
    UnifiedMaskData::kBitEdgeTop | UnifiedMaskData::kBitEdgeBot |
    UnifiedMaskData::kBitEdgeLeft | UnifiedMaskData::kBitEdgeRight;

// 1) Sparse inset gravel/debris carpet border (pebbles inset 12px from edge
//    with 6-8px internal gaps) -> tight outer contour hugging pebbles, zero
//    empty water margin, zero internal spaghetti holes.
void testSparseInsetGravelBorder() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(1001); // Water ground underneath
  // Four 4x4 pebble clusters forming corners of [12..32)x[12..32) with 8px gaps
  // plus mid-edge pebbles so gaps are 6-8px (<= 2*r = 10px):
  // Columns: [12..16), [22..26), [28..32) -> gaps 6px and 2px
  // Rows:    [12..16), [22..26), [28..32) -> gaps 6px and 2px
  for (int ry : {12, 22, 28}) {
    for (int rx : {12, 22, 28}) {
      src->fillRect(2001, rx, ry, rx + 4, ry + 4);
    }
  }
  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(1001) && sm.ensureAlphaMaskLoaded(2001),
          "preload inset gravel masks failed");
  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeSimpleDef(100, ItemGroup::Ground, 1001),
      makeSimpleDef(201, ItemGroup::None, 2001, true),
  });
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position anchor{10, 10, 7};
  PreviewTileOverrideProvider overrides;
  auto pt = makeCarpetTile(
      0, 0, {{100, PreviewItemRole::ContextExisting}, {201, PreviewItemRole::Primary}});
  require(overrides.rebuild(map, &cd, {pt}, anchor, false, 1u, 1u, map.getRevision()),
          "inset gravel rebuild failed");
  ViewSettings vs;
  WysiwygPreviewSilhouetteRequest req{.map = &map, .preview_overrides = &overrides,
                                      .client_data = &cd, .sprite_manager = &sm,
                                      .view_settings = &vs, .active_floor = 7};
  WysiwygPreviewSilhouetteResult out;
  WysiwygPreviewSilhouetteBuilder::build(req, out);
  require(out.active && out.has_primary && !out.has_alert,
          "inset gravel must emit Primary Gold");
  size_t vis = 0, occ = 0;
  countMaskBits(out.primary.mask, vis, occ);
  require(vis == 400u && occ == 0u,
          "inset [12..32)x[12..32) sparse gravel must seal cleanly to 400px (vis=" +
              std::to_string(vis) + ")");
  // Outer 12px water margin must stay completely empty (0u)
  for (int y = 0; y < 32; ++y) {
    for (int x = 0; x < 32; ++x) {
      const bool inside = (x >= 12 && y >= 12);
      const uint8_t px = sampleWorldRel(out.primary.mask, x, y);
      require(((px & 0x03u) == UnifiedMaskData::kBitVisible) == inside,
              "pixel (" + std::to_string(x) + "," + std::to_string(y) + ") mismatch");
    }
  }
  require((sampleWorldRel(out.primary.mask, 19, 19) & kAllEdges) == 0u,
          "sealed 6px interior gap must have 0 internal spaghetti edges");
  require((sampleWorldRel(out.primary.mask, 12, 19) & UnifiedMaskData::kBitEdgeLeft) != 0u &&
              (sampleWorldRel(out.primary.mask, 19, 12) & UnifiedMaskData::kBitEdgeTop) != 0u,
          "outer contour must hug the exact [12..32) pebble boundary");
}

// 2) Hollow 3x3 carpet ring with 1-tile (32x32) empty center -> outer edge
//    hugged AND inner 32x32 hole preserved (0u inside, inner contour emitted).
void testHollow3x3RingPreservesCenterHole() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(1001);
  src->addSolid(2002);
  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(1001) && sm.ensureAlphaMaskLoaded(2002),
          "preload 3x3 ring masks failed");
  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeSimpleDef(100, ItemGroup::Ground, 1001),
      makeSimpleDef(202, ItemGroup::None, 2002, true),
  });
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position anchor{10, 10, 7};
  std::vector<PreviewTileData> tiles;
  for (int dy = 0; dy < 3; ++dy) {
    for (int dx = 0; dx < 3; ++dx) {
      if (dx == 1 && dy == 1) continue; // 32x32 empty center hole
      tiles.push_back(makeCarpetTile(
          dx, dy, {{100, PreviewItemRole::ContextExisting}, {202, PreviewItemRole::Primary}}));
    }
  }
  PreviewTileOverrideProvider overrides;
  require(overrides.rebuild(map, &cd, tiles, anchor, false, 1u, 1u, map.getRevision()),
          "3x3 ring rebuild failed");
  ViewSettings vs;
  WysiwygPreviewSilhouetteRequest req{.map = &map, .preview_overrides = &overrides,
                                      .client_data = &cd, .sprite_manager = &sm,
                                      .view_settings = &vs, .active_floor = 7};
  WysiwygPreviewSilhouetteResult out;
  WysiwygPreviewSilhouetteBuilder::build(req, out);
  size_t vis = 0, occ = 0;
  countMaskBits(out.primary.mask, vis, occ);
  require(out.has_primary && vis == 8u * 1024u && occ == 0u,
          "3x3 hollow ring must preserve exact 8192px carpet and 1024px empty center");
  for (int y = 32; y < 64; ++y) {
    for (int x = 32; x < 64; ++x) {
      require((sampleWorldRel(out.primary.mask, x, y) & 0x03u) == 0u,
              "center 32x32 hole must remain completely empty (0u)");
    }
  }
  require((sampleWorldRel(out.primary.mask, 31, 48) & UnifiedMaskData::kBitEdgeRight) != 0u &&
              (sampleWorldRel(out.primary.mask, 64, 48) & UnifiedMaskData::kBitEdgeLeft) != 0u &&
              (sampleWorldRel(out.primary.mask, 48, 31) & UnifiedMaskData::kBitEdgeBot) != 0u &&
              (sampleWorldRel(out.primary.mask, 48, 64) & UnifiedMaskData::kBitEdgeTop) != 0u,
          "all 4 inner contour edges around the 32x32 center hole must be emitted");
}

// 3) 45-degree diagonal carpet edge -> preserved pixel-exact without corner bloat.
void testDiagonal45EdgePixelExact() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(1001);
  auto &diag = src->ensureSprite(2003);
  for (int y = 0; y < 32; ++y) {
    for (int x = 0; x < 32; ++x) {
      if (x + y >= 31) {
        const size_t idx = (static_cast<size_t>(y) * 32u + x) * 4u;
        diag.rgba_data[idx] = diag.rgba_data[idx + 1] = diag.rgba_data[idx + 2] =
            diag.rgba_data[idx + 3] = 255u;
      }
    }
  }
  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(1001) && sm.ensureAlphaMaskLoaded(2003),
          "preload 45-deg carpet failed");
  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeSimpleDef(100, ItemGroup::Ground, 1001),
      makeSimpleDef(203, ItemGroup::None, 2003, true),
  });
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position anchor{10, 10, 7};
  PreviewTileOverrideProvider overrides;
  auto pt = makeCarpetTile(
      0, 0, {{100, PreviewItemRole::ContextExisting}, {203, PreviewItemRole::Primary}});
  require(overrides.rebuild(map, &cd, {pt}, anchor, false, 1u, 1u, map.getRevision()),
          "45-deg carpet rebuild failed");
  ViewSettings vs;
  WysiwygPreviewSilhouetteRequest req{.map = &map, .preview_overrides = &overrides,
                                      .client_data = &cd, .sprite_manager = &sm,
                                      .view_settings = &vs, .active_floor = 7};
  WysiwygPreviewSilhouetteResult out;
  WysiwygPreviewSilhouetteBuilder::build(req, out);
  size_t vis = 0, occ = 0;
  countMaskBits(out.primary.mask, vis, occ);
  require(out.has_primary && vis == 528u && occ == 0u,
          "45-deg triangle carpet must stay pixel-exact 528px with zero corner bloat (vis=" +
              std::to_string(vis) + ")");
  for (int y = 0; y < 32; ++y) {
    for (int x = 0; x < 32; ++x) {
      const bool expected = (x + y >= 31);
      const bool actual =
          (sampleWorldRel(out.primary.mask, x, y) & 0x03u) == UnifiedMaskData::kBitVisible;
      require(actual == expected, "45-deg edge bloated or eroded at (" +
                                      std::to_string(x) + "," + std::to_string(y) + ")");
    }
  }
}

// 4) Pine tree sitting directly over a sealed internal 8px gap + z-1 roof occlusion.
void testPineTreeOverSealedGapAndUpperRoofOcclusion() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(1001);                           // Grass ground
  src->fillRect(1002, 0, 0, 32, 10);             // Flat 1x1 grass border (order=1)
  src->fillRect(2004, 6, 6, 12, 26);             // Left gravel strip [6..12)x[6..26)
  src->fillRect(2004, 20, 6, 26, 26);            // Right gravel strip [20..26)x[6..26) -> 8px gap [12..20)
  src->fillRect(3001, 12, 6, 20, 26);            // Pine tree directly over sealed 8px gap (8x20 = 160px)
  src->fillRect(4001, 0, 0, 32, 16);             // z-1 roof covering top half [0..32)x[0..16)

  SpriteManager sm(src);
  for (uint32_t sid : {1001u, 1002u, 2004u, 3001u, 4001u})
    require(sm.ensureAlphaMaskLoaded(sid), "preload tree/roof masks failed");

  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeSimpleDef(100, ItemGroup::Ground, 1001),
      makeSimpleDef(200, ItemGroup::None, 1002, true),
      makeSimpleDef(204, ItemGroup::None, 2004, true),
      makeSimpleDef(301, ItemGroup::None, 3001, false),
      makeSimpleDef(401, ItemGroup::Ground, 4001),
  });

  const Position anchor{10, 10, 7};
  ViewSettings vs;
  vs.show_all_floors = true;

  // (4a) Without tree/roof: 8px gap seals to exact 20x20 = 400px; flat underlay stays ignored.
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    PreviewTileOverrideProvider overrides;
    auto pt = makeCarpetTile(
        0, 0,
        {{100, PreviewItemRole::ContextExisting},
         {200, PreviewItemRole::ContextExisting},
         {204, PreviewItemRole::Primary}});
    require(overrides.rebuild(map, &cd, {pt}, anchor, false, 1u, 1u, map.getRevision()),
            "(4a) rebuild failed");
    WysiwygPreviewSilhouetteRequest req{.map = &map, .preview_overrides = &overrides,
                                        .client_data = &cd, .sprite_manager = &sm,
                                        .view_settings = &vs, .active_floor = 7};
    WysiwygPreviewSilhouetteResult out;
    WysiwygPreviewSilhouetteBuilder::build(req, out);
    size_t vis = 0, occ = 0;
    countMaskBits(out.primary.mask, vis, occ);
    require(out.has_primary && vis == 400u && occ == 0u &&
                (sampleWorldRel(out.primary.mask, 16, 16) & 0x03u) ==
                    UnifiedMaskData::kBitVisible &&
                (sampleWorldRel(out.primary.mask, 16, 16) & kAllEdges) == 0u,
            "(4a) sealed 8px gap must yield 400/0 visible with 0 internal edges");
  }

  // (4b) Pine tree standing directly over the sealed 8px gap -> kBitOccluded everywhere under tree.
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    PreviewTileOverrideProvider overrides;
    auto pt = makeCarpetTile(
        0, 0,
        {{100, PreviewItemRole::ContextExisting},
         {200, PreviewItemRole::ContextExisting},
         {204, PreviewItemRole::Primary},
         {301, PreviewItemRole::ContextExisting}});
    require(overrides.rebuild(map, &cd, {pt}, anchor, false, 2u, 1u, map.getRevision()),
            "(4b) rebuild failed");
    WysiwygPreviewSilhouetteRequest req{.map = &map, .preview_overrides = &overrides,
                                        .client_data = &cd, .sprite_manager = &sm,
                                        .view_settings = &vs, .active_floor = 7};
    WysiwygPreviewSilhouetteResult out;
    WysiwygPreviewSilhouetteBuilder::build(req, out);
    size_t vis = 0, occ = 0;
    countMaskBits(out.primary.mask, vis, occ);
    require(out.has_primary && vis == 240u && occ == 160u,
            "(4b) pine tree over sealed gap must yield 240 vis / 160 occ");
    for (int y = 6; y < 26; ++y) {
      for (int x = 12; x < 20; ++x) {
        require((sampleWorldRel(out.primary.mask, x, y) & 0x03u) ==
                    UnifiedMaskData::kBitOccluded,
                "(4b) sealed gap under pine tree leaked gold at (" +
                    std::to_string(x) + "," + std::to_string(y) + ")");
      }
    }
  }

  // (4c) z-1 upper-floor roof at (11,11,6) covering top half [0..32)x[0..16) -> 200 vis / 200 occ.
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    auto *roofTile = map.getOrCreateTile({11, 11, 6});
    auto roofItem = std::make_unique<Item>(401);
    roofItem->setType(cd.getItemTypeByServerId(401));
    roofTile->setGround(std::move(roofItem));

    PreviewTileOverrideProvider overrides;
    auto pt = makeCarpetTile(
        0, 0,
        {{100, PreviewItemRole::ContextExisting},
         {200, PreviewItemRole::ContextExisting},
         {204, PreviewItemRole::Primary}});
    require(overrides.rebuild(map, &cd, {pt}, anchor, false, 3u, 1u, map.getRevision()),
            "(4c) rebuild failed");
    WysiwygPreviewSilhouetteRequest req{.map = &map, .preview_overrides = &overrides,
                                        .client_data = &cd, .sprite_manager = &sm,
                                        .view_settings = &vs, .active_floor = 6};
    WysiwygPreviewSilhouetteResult out;
    WysiwygPreviewSilhouetteBuilder::build(req, out);
    size_t vis = 0, occ = 0;
    countMaskBits(out.primary.mask, vis, occ);
    require(out.has_primary && vis == 200u && occ == 200u &&
                out.primary.mask.min_x == 32 && out.primary.mask.min_y == 32 &&
                (sampleWorldRel(out.primary.mask, 48, 42) & 0x03u) ==
                    UnifiedMaskData::kBitOccluded &&
                (sampleWorldRel(out.primary.mask, 48, 52) & 0x03u) ==
                    UnifiedMaskData::kBitVisible,
            "(4c) z-1 roof must occlude top half of closed carpet (including sealed gap)");
  }
}

} // namespace

TME_TEST_MAIN(CarpetSilhouetteMorphologyTests) {
  try {
    testSparseInsetGravelBorder();
    testHollow3x3RingPreservesCenterHole();
    testDiagonal45EdgePixelExact();
    testPineTreeOverSealedGapAndUpperRoofOcclusion();
    std::cout << "CarpetSilhouetteMorphologyTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "CarpetSilhouetteMorphologyTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
