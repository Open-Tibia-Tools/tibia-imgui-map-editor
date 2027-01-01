#include "Rendering/Selection/PreviewSilhouetteBuilder.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Core/HighlightSettings.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Presentation/Overlays/PreviewOverlayTileRenderer.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/Preview/PreviewTypes.h"
#include "Services/Preview/RawBrushPreviewProvider.h"
#include "Tests/MockSpriteSource.h"
#include "Tests/SilhouetteTestHelpers.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestEntry.h"
#include <array>
#include <cstdint>
#include <iostream>
#include <memory>
#include <vector>

namespace {

using namespace MapEditor;
using Rendering::PreviewAlertKind;
using Rendering::PreviewSilhouetteBuilder;
using Rendering::PreviewSilhouetteCache;
using Rendering::PreviewSilhouettePartInput;
using Rendering::PreviewSilhouetteRequest;
using Rendering::PreviewSilhouetteResult;
using Services::Preview::AutoborderBrushPreviewProvider;
using Services::Preview::PreviewItemRole;
using Services::Preview::RawBrushPreviewProvider;
using Services::Selection::UnifiedMaskData;
using TestSupport::makeRectRgba;
using TestSupport::makeSolidRgba;
using TestSupport::MockSpriteSource;
using TestSupport::require;

void testRawBrushRoleClassification() {
  Domain::ChunkedMap map;
  map.createNew(32, 32, 1098);

  Services::ClientDataService cd;
  Domain::ItemDefinition groundDef{};
  groundDef.server_id = 100;
  groundDef.client_id = 100;
  groundDef.group = Domain::ItemGroup::Ground;
  groundDef.sprite_ids = {100};

  Domain::ItemDefinition tableDef{};
  tableDef.server_id = 200;
  tableDef.client_id = 200;
  tableDef.elevation = 8;
  tableDef.sprite_ids = {200};

  Domain::ItemDefinition candleDef{};
  candleDef.server_id = 300;
  candleDef.client_id = 300;
  candleDef.sprite_ids = {300};

  cd.getMutableItemDefinitionStore().setItems({groundDef, tableDef, candleDef});

  const Domain::Position pos{5, 5, 7};
  auto *tile = map.getOrCreateTile(pos);
  auto g = std::make_unique<Domain::Item>(100);
  g->setType(cd.getItemTypeByServerId(100));
  tile->setGround(std::move(g));
  auto tbl = std::make_unique<Domain::Item>(200);
  tbl->setType(cd.getItemTypeByServerId(200));
  tile->addItemDirect(std::move(tbl));

  Services::BrushSettingsService settings;
  settings.setBrushSizeAxes(1, 1);

  RawBrushPreviewProvider prov(300, 1, &settings, &map, nullptr, &cd);
  prov.updateCursorPosition(pos);
  prov.prepare();
  const auto &tiles = prov.getTiles();
  require(tiles.size() == 1u, "RawBrush must emit 1 preview tile");
  require(tiles[0].is_primary_footprint,
          "RawBrush tile must be marked is_primary_footprint");
  require(tiles[0].items.size() == 3u,
          "Simulated raw draw over elevated table must include ground+table+candle");
  require(tiles[0].items[0].itemId == 100 &&
              tiles[0].items[0].role == PreviewItemRole::ContextExisting,
          "Copied existing ground must be ContextExisting");
  require(tiles[0].items[1].itemId == 200 &&
              tiles[0].items[1].role == PreviewItemRole::ContextExisting,
          "Copied existing elevated table must be ContextExisting");
  require(tiles[0].items[2].itemId == 300 &&
              tiles[0].items[2].role == PreviewItemRole::Primary,
          "Newly placed candle must be Primary");

  // Ctrl+Erase of table (200) must tag surviving ground (100) as Surviving.
  RawBrushPreviewProvider eraseProv(200, 1, &settings, &map, nullptr, &cd);
  eraseProv.updateModifiers(Brushes::Modifiers::Ctrl);
  eraseProv.updateCursorPosition(pos);
  eraseProv.prepare();
  const auto &eraseTiles = eraseProv.getTiles();
  require(eraseTiles.size() == 1u && eraseTiles[0].is_erase_preview,
          "RawBrush Ctrl+Erase must emit erase preview tile");
  require(eraseTiles[0].items.size() == 1u &&
              eraseTiles[0].items[0].itemId == 100 &&
              eraseTiles[0].items[0].role == PreviewItemRole::Surviving,
          "Surviving ground in RawBrush Ctrl+Erase must be tagged Surviving");
}

void testAutoborderRolesAndNoOpFallback() {
  Domain::ChunkedMap map;
  map.createNew(32, 32, 1098);

  Services::ClientDataService cd;
  Domain::ItemDefinition grassDef{};
  grassDef.server_id = 100;
  grassDef.client_id = 100;
  grassDef.group = Domain::ItemGroup::Ground;
  grassDef.sprite_ids = {100};

  Domain::ItemDefinition dirtDef{};
  dirtDef.server_id = 101;
  dirtDef.client_id = 101;
  dirtDef.group = Domain::ItemGroup::Ground;
  dirtDef.sprite_ids = {101};

  Domain::ItemDefinition treeDef{};
  treeDef.server_id = 400;
  treeDef.client_id = 400;
  treeDef.sprite_ids = {400};

  Domain::ItemDefinition borderDef{};
  borderDef.server_id = 150;
  borderDef.client_id = 150;
  borderDef.flags = Domain::ItemFlag::AlwaysOnBottom;
  borderDef.always_on_top_order = 1;
  borderDef.sprite_ids = {150};

  cd.getMutableItemDefinitionStore().setItems(
      {grassDef, dirtDef, borderDef, treeDef});

  Brushes::BrushRegistry reg;
  reg.setClientDataService(&cd);
  auto grassBrush = std::make_unique<Brushes::GroundBrush>("grass", 100, reg);
  grassBrush->addGroundItem(100, 10);
  grassBrush->setZOrder(20);
  Brushes::BorderBlock borderBlock;
  borderBlock.setTemplateId(1u);
  for (uint8_t e = 1; e <= 12; ++e) {
    borderBlock.addItem(static_cast<Brushes::EdgeType>(e), 150, 10);
  }
  Brushes::GroundBrush::BorderRule rule{};
  rule.block = std::move(borderBlock);
  rule.outer = true;
  grassBrush->addBorderRule(std::move(rule));
  auto *grassPtr = grassBrush.get();
  reg.addBrush(std::move(grassBrush));

  auto dirtBrush = std::make_unique<Brushes::GroundBrush>("dirt", 101, reg);
  dirtBrush->addGroundItem(101, 10);
  dirtBrush->setZOrder(10);
  reg.addBrush(std::move(dirtBrush));

  const Domain::Position pos{10, 10, 7};
  auto *tile = map.getOrCreateTile(pos);
  auto g = std::make_unique<Domain::Item>(100);
  g->setType(cd.getItemTypeByServerId(100));
  tile->setGround(std::move(g));
  auto tree = std::make_unique<Domain::Item>(400);
  tree->setType(cd.getItemTypeByServerId(400));
  tile->addItemDirect(std::move(tree));

  // Neighbor tile with dirt + tree (when we paint grass at {10,10} over dirt,
  // or when we paint grass at {12,10} next to dirt+tree at {13,10}).
  const Domain::Position dirtCenter{12, 10, 7};
  auto *dirtTile = map.getOrCreateTile(dirtCenter);
  auto dg = std::make_unique<Domain::Item>(101);
  dg->setType(cd.getItemTypeByServerId(101));
  dirtTile->setGround(std::move(dg));
  const Domain::Position dirtNeighbor{13, 10, 7};
  auto *nbTile = map.getOrCreateTile(dirtNeighbor);
  auto nbg = std::make_unique<Domain::Item>(101);
  nbg->setType(cd.getItemTypeByServerId(101));
  nbTile->setGround(std::move(nbg));
  auto nbTree = std::make_unique<Domain::Item>(400);
  nbTree->setType(cd.getItemTypeByServerId(400));
  nbTile->addItemDirect(std::move(nbTree));

  Services::BrushSettingsService settings;
  settings.setBrushSizeAxes(1, 1);
  settings.setAutoBorder(true);

  // 1) Grass over Dirt adjacent to Dirt+Tree neighbor:
  //    center = Primary ground; neighbor = !is_primary_footprint, border = AutoBorderDelta,
  //    untouched dirt & tree = ContextExisting.
  AutoborderBrushPreviewProvider paintProv(grassPtr, &settings, &map, &reg,
                                           &cd);
  paintProv.updateCursorPosition(dirtCenter);
  paintProv.prepare();
  const auto &paintTiles = paintProv.getTiles();
  const Services::Preview::PreviewTileData *nbPreview = nullptr;
  for (const auto &t : paintTiles) {
    if (t.relativePosition == Domain::Position{1, 0, 0}) {
      nbPreview = &t;
      break;
    }
  }
  require(nbPreview != nullptr,
          "Neighbor tile receiving autoborder must be present in preview");
  require(!nbPreview->is_primary_footprint,
          "Autoborder neighbor tile must have is_primary_footprint == false");
  bool sawNbAutoBorder = false;
  bool sawNbContextTree = false;
  for (const auto &it : nbPreview->items) {
    if (it.itemId == 150) {
      require(it.role == PreviewItemRole::AutoBorderDelta,
              "Added border on neighbor tile must be AutoBorderDelta");
      sawNbAutoBorder = true;
    } else if (it.itemId == 400) {
      require(it.role == PreviewItemRole::ContextExisting,
              "Untouched tree on neighbor tile must be ContextExisting");
      sawNbContextTree = true;
    }
  }
  require(sawNbAutoBorder && sawNbContextTree,
          "Neighbor preview must include both AutoBorderDelta and ContextExisting tree");

  // 2) No-op hover: Grass brush hovering existing Grass + Oak Tree.
  AutoborderBrushPreviewProvider prov(grassPtr, &settings, &map, &reg, &cd);
  prov.updateCursorPosition(pos);
  prov.prepare();
  const auto &tiles = prov.getTiles();
  require(!tiles.empty(),
          "Autoborder no-op hover must still emit footprint tile");
  const Services::Preview::PreviewTileData *center = nullptr;
  for (const auto &t : tiles) {
    if (t.relativePosition == Domain::Position{0, 0, 0}) {
      center = &t;
      break;
    }
  }
  require(center != nullptr && center->is_primary_footprint,
          "Center no-op tile must be marked is_primary_footprint");
  require(center->items.size() == 2u,
          "Center no-op tile must contain grass + tree");
  require(center->items[0].itemId == 100 &&
              center->items[0].role == PreviewItemRole::Primary,
          "No-op hover fallback must promote owned grass ground to Primary");
  require(center->items[1].itemId == 400 &&
              center->items[1].role == PreviewItemRole::ContextExisting,
          "Unrelated tree on no-op footprint must remain ContextExisting");

  // 3) Live Eraser preview must tag surviving items Surviving.
  auto eraserBrush = std::make_unique<Brushes::EraserBrush>();
  eraserBrush->setBrushRegistry(&reg);
  eraserBrush->setSettingsService(&settings);
  settings.setPreviewBorder(true);
  AutoborderBrushPreviewProvider eraseProv(eraserBrush.get(), &settings, &map,
                                           &reg, &cd);
  eraseProv.updateCursorPosition(pos);
  eraseProv.prepare();
  const auto &eraseTiles = eraseProv.getTiles();
  require(!eraseTiles.empty(), "Eraser preview must emit footprint tile");
  bool sawSurvivingGround = false;
  for (const auto &t : eraseTiles) {
    if (t.relativePosition == Domain::Position{0, 0, 0}) {
      require(t.is_erase_preview, "Eraser tile must set is_erase_preview");
      for (const auto &it : t.items) {
        require(it.role == PreviewItemRole::Surviving,
                "All surviving items in Eraser preview must be Surviving");
        if (it.itemId == 100) {
          sawSurvivingGround = true;
        }
      }
    }
  }
  require(sawSurvivingGround,
          "Non-super Eraser must keep ground as Surviving");
}

void testPainterOrderedOcclusionUnderVsOver() {
  Rendering::SpriteAlphaMaskCache cache;
  cache.storeFromRgba(1u, 32, 32, makeSolidRgba(32, 32)); // Table / ground
  cache.storeFromRgba(2u, 32, 32,
                      makeRectRgba(32, 32, 8, 8, 24, 24)); // Candle
  cache.storeFromRgba(3u, 32, 32,
                      makeRectRgba(32, 32, 16, 0, 32, 32)); // Right half canopy

  // Case A: ContextExisting table drawn UNDER Primary candle -> candle stays visible!
  std::array<PreviewSilhouettePartInput, 2> underParts{{
      {.part = {1u, 0.0f, 0.0f, 32.0f, 32.0f, 32u, 32u},
       .role = PreviewItemRole::ContextExisting},
      {.part = {2u, 0.0f, 0.0f, 32.0f, 32.0f, 32u, 32u},
       .role = PreviewItemRole::Primary},
  }};
  PreviewSilhouetteRequest reqA{};
  reqA.origin = {10, 10, 7};
  reqA.parts = underParts;
  reqA.alpha_cache_override = &cache;
  reqA.primary_tile_count = 1u;
  reqA.content_revision = 1u;
  reqA.parts_revision = 1u;

  PreviewSilhouetteResult resA;
  PreviewSilhouetteBuilder::build(reqA, resA);
  require(resA.resolution == PreviewSilhouetteResult::Resolution::SpriteSilhouette,
          "Candle over ContextExisting table must produce SpriteSilhouette");
  require(resA.primary.mask.isValid(), "Primary mask must be valid");
  const int cx = 12 - resA.primary.mask.min_x;
  const int cy = 12 - resA.primary.mask.min_y;
  require((resA.primary.mask.at(cx, cy) & UnifiedMaskData::kBitVisible) != 0u,
          "ContextExisting drawn BEFORE Primary must NOT erase Primary pixels");

  // Case B: ContextExisting canopy drawn OVER Primary ground -> right half occluded!
  std::array<PreviewSilhouettePartInput, 2> overParts{{
      {.part = {1u, 0.0f, 0.0f, 32.0f, 32.0f, 32u, 32u},
       .role = PreviewItemRole::Primary},
      {.part = {3u, 0.0f, 0.0f, 32.0f, 32.0f, 32u, 32u},
       .role = PreviewItemRole::ContextExisting},
  }};
  PreviewSilhouetteRequest reqB = reqA;
  reqB.parts = overParts;
  PreviewSilhouetteResult resB;
  PreviewSilhouetteBuilder::build(reqB, resB);
  require(resB.primary.mask.isValid(), "Ground under canopy must be valid");
  const int leftX = 4 - resB.primary.mask.min_x;
  const int rightX = 24 - resB.primary.mask.min_x;
  const int midY = 16 - resB.primary.mask.min_y;
  require((resB.primary.mask.at(leftX, midY) & UnifiedMaskData::kBitVisible) !=
              0u,
          "Unoccluded left half of Primary ground must remain visible");
  require((resB.primary.mask.at(rightX, midY) &
           UnifiedMaskData::kBitOccluded) != 0u,
          "ContextExisting canopy drawn AFTER Primary must write kBitOccluded");

  // Case C: Mountain top (Primary) + rock border (AutoBorderDelta) over
  // untouched water (ContextExisting) merge into ONE organic silhouette while
  // untouched water stays un-silhouetted and no interior seam splits top/border.
  cache.storeFromRgba(4u, 32, 32, makeRectRgba(32, 32, 0, 0, 14, 32));
  std::array<PreviewSilhouettePartInput, 3> mtnParts{{
      {.part = {1u, 32.0f, 0.0f, 32.0f, 32.0f, 32u, 32u},
       .role = PreviewItemRole::ContextExisting}, // untouched water on neighbor
      {.part = {1u, 0.0f, 0.0f, 32.0f, 32.0f, 32u, 32u},
       .role = PreviewItemRole::Primary}, // mountain top
      {.part = {4u, 32.0f, 0.0f, 32.0f, 32.0f, 32u, 32u},
       .role = PreviewItemRole::AutoBorderDelta}, // adjacent organic rock border
  }};
  PreviewSilhouetteRequest reqC = reqA;
  reqC.parts = mtnParts;
  PreviewSilhouetteResult resC;
  PreviewSilhouetteBuilder::build(reqC, resC);
  require(resC.primary.mask.isValid(), "Mountain + rock border mask must build");
  const auto &cm = resC.primary.mask;
  require((cm.at(16 - cm.min_x, 16 - cm.min_y) & UnifiedMaskData::kBitVisible) !=
              0u &&
          (cm.at(38 - cm.min_x, 16 - cm.min_y) & UnifiedMaskData::kBitVisible) !=
              0u,
          "Primary top and AutoBorderDelta rock border must both be visible");
  require((cm.at(31 - cm.min_x, 16 - cm.min_y) & UnifiedMaskData::kBitEdgeRight) ==
              0u,
          "Merged Primary + AutoBorderDelta must have no internal seam edge");
  const int waterPx = 56 - cm.min_x;
  require(waterPx >= cm.width ||
              (cm.at(waterPx, 16 - cm.min_y) & UnifiedMaskData::kBitVisible) ==
                  0u,
          "Untouched ContextExisting water outside rock border must not glow");
}

void testPasteRigidTranslationCacheHit() {
  Rendering::SpriteAlphaMaskCache cache;
  cache.storeFromRgba(10u, 32, 32, makeSolidRgba(32, 32));

  std::array<PreviewSilhouettePartInput, 2> pasteParts{{
      {.part = {10u, 0.0f, 0.0f, 32.0f, 32.0f, 32u, 32u},
       .role = PreviewItemRole::Primary},
      {.part = {10u, 32.0f, 0.0f, 32.0f, 32.0f, 32u, 32u},
       .role = PreviewItemRole::Primary},
  }};

  PreviewSilhouetteCache silCache;
  PreviewSilhouetteRequest req{};
  req.origin = {100, 100, 7};
  req.parts = pasteParts;
  req.alpha_cache_override = &cache;
  req.primary_tile_count = 2u;
  req.provider_id = 7u;
  req.content_revision = 42u;
  req.parts_revision = 1u;
  req.anchor_invariant_rigid = true;
  req.has_occluders = false;

  const auto &first = PreviewSilhouetteBuilder::updateCached(req, silCache);
  require(first.resolution == PreviewSilhouetteResult::Resolution::SpriteSilhouette,
          "Initial paste silhouette must succeed");
  require(!first.reused_rigid_translation,
          "First build must not report rigid cache reuse");
  const uint64_t initialRev = first.primary.mask.revision;
  const auto initialBytes = first.primary.mask.packed_r8;
  require(initialRev > 0u, "Mask revision must be non-zero");

  // Translate cursor to a brand-new anchor without changing content/parts rev.
  req.origin = {135, 118, 7};
  const auto &moved = PreviewSilhouetteBuilder::updateCached(req, silCache);
  require(moved.reused_rigid_translation,
          "Moving anchor-invariant Paste must hit rigid translation cache");
  require(moved.primary.mask.origin == Domain::Position{135, 118, 7},
          "Rigid translation must update mask.origin to new anchor");
  require(moved.primary.mask.revision == initialRev,
          "Rigid translation must preserve mask.revision (zero rebuild)");
  require(moved.primary.mask.packed_r8 == initialBytes,
          "Rigid translation must preserve packed_r8 bytes");
}

void testLiveEraseAlertAndMixedValidInvalid() {
  Rendering::SpriteAlphaMaskCache cache;
  cache.storeFromRgba(1u, 32, 32, makeSolidRgba(32, 32));
  cache.storeFromRgba(2u, 32, 32,
                      makeRectRgba(32, 32, 4, 4, 28, 28));

  // 1) Live erase aftermath: Surviving sprites only + erase_footprint_rects.
  std::array<PreviewSilhouettePartInput, 1> survivingOnly{{
      {.part = {1u, 0.0f, 0.0f, 32.0f, 32.0f, 32u, 32u},
       .role = PreviewItemRole::Surviving,
       .is_erase_preview = true},
  }};
  std::array<Rendering::SpritePartRect, 2> eraseRects{{
      {0u, 0.0f, 0.0f, 32.0f, 32.0f, 32u, 32u},
      {0u, 32.0f, 0.0f, 32.0f, 32.0f, 32u, 32u},
  }};
  PreviewSilhouetteRequest eraseReq{};
  eraseReq.origin = {20, 20, 7};
  eraseReq.parts = survivingOnly;
  eraseReq.erase_footprint_rects = eraseRects;
  eraseReq.alpha_cache_override = &cache;
  eraseReq.primary_tile_count = 2u;
  eraseReq.content_revision = 1u;

  PreviewSilhouetteResult eraseRes;
  PreviewSilhouetteBuilder::build(eraseReq, eraseRes);
  require(eraseRes.resolution ==
              PreviewSilhouetteResult::Resolution::SpriteSilhouette,
          "Live erase footprint must produce silhouette");
  require(!eraseRes.primary.mask.isValid(),
          "Live erase must not emit primary mask");
  require(eraseRes.alert.mask.isValid(), "Live erase must emit alert mask");
  require(eraseRes.alert_kind == PreviewAlertKind::LiveEraseAftermath,
          "Live erase alert kind must be LiveEraseAftermath");
  require(eraseRes.alert_needs_hatch,
          "Live erase alert must mandate WCAG warning hatch");

  // 2) Doomed sprite erase (Doodad/Creature Ctrl+Erase).
  std::array<PreviewSilhouettePartInput, 1> doomedParts{{
      {.part = {2u, 0.0f, 0.0f, 32.0f, 32.0f, 32u, 32u},
       .role = PreviewItemRole::Doomed,
       .is_invalid = true},
  }};
  PreviewSilhouetteRequest doomedReq{};
  doomedReq.origin = {20, 20, 7};
  doomedReq.parts = doomedParts;
  doomedReq.alpha_cache_override = &cache;
  doomedReq.primary_tile_count = 1u;
  doomedReq.content_revision = 2u;

  PreviewSilhouetteResult doomedRes;
  PreviewSilhouetteBuilder::build(doomedReq, doomedRes);
  require(doomedRes.alert.mask.isValid() &&
              doomedRes.alert_kind == PreviewAlertKind::DoomedEntities &&
              doomedRes.alert_needs_hatch,
          "Doomed entity erase must emit DoomedEntities alert with hatch");

  // 3) Mixed valid Primary + invalid Primary (e.g. Doodad scatter).
  std::array<PreviewSilhouettePartInput, 2> mixedParts{{
      {.part = {1u, 0.0f, 0.0f, 32.0f, 32.0f, 32u, 32u},
       .role = PreviewItemRole::Primary,
       .is_invalid = false},
      {.part = {2u, 32.0f, 0.0f, 32.0f, 32.0f, 32u, 32u},
       .role = PreviewItemRole::Primary,
       .is_invalid = true},
  }};
  PreviewSilhouetteRequest mixedReq{};
  mixedReq.origin = {20, 20, 7};
  mixedReq.parts = mixedParts;
  mixedReq.alpha_cache_override = &cache;
  mixedReq.primary_tile_count = 2u;
  mixedReq.content_revision = 3u;

  PreviewSilhouetteResult mixedRes;
  PreviewSilhouetteBuilder::build(mixedReq, mixedRes);
  require(mixedRes.primary.mask.isValid() && mixedRes.alert.mask.isValid(),
          "Mixed valid+invalid preview must populate both primary and alert masks");
  require(mixedRes.alert_kind == PreviewAlertKind::InvalidPlacement &&
              !mixedRes.alert_needs_hatch,
          "InvalidPlacement alert must not force erase warning hatch");
}

void testBudgetsMotionCoarseSettleLodAndColdSprites() {
  Rendering::SpriteAlphaMaskCache cache;
  cache.storeFromRgba(1u, 32, 32, makeSolidRgba(32, 32));

  // Build 16x16 = 256 primary tiles (inside 129..512 motion-coarse window).
  std::vector<PreviewSilhouettePartInput> medParts;
  medParts.reserve(256u);
  for (int y = 0; y < 16; ++y) {
    for (int x = 0; x < 16; ++x) {
      medParts.push_back(PreviewSilhouettePartInput{
          .part = {1u, static_cast<float>(x * 32), static_cast<float>(y * 32),
                   32.0f, 32.0f, 32u, 32u},
          .role = PreviewItemRole::Primary,
      });
    }
  }

  PreviewSilhouetteCache silCache;
  PreviewSilhouetteRequest req{};
  req.origin = {50, 50, 7};
  req.parts = medParts;
  req.alpha_cache_override = &cache;
  req.zoom = 1.0f;
  req.primary_tile_count = 256u;
  req.provider_id = 1u;
  req.content_revision = 1u;
  req.parts_revision = 1u;

  // Frame 1 (initial stationary): full-res step=1.
  const auto &f1 = PreviewSilhouetteBuilder::updateCached(req, silCache);
  require(!f1.is_coarse_motion && f1.primary.mask.step == 1,
          "Initial stationary 256-tile build must be step=1");

  // Frame 2 (cursor moved): coarse motion step >= 2.
  req.origin = {51, 50, 7};
  req.content_revision = 2u;
  req.parts_revision = 2u;
  const auto &f2 = PreviewSilhouetteBuilder::updateCached(req, silCache);
  require(f2.is_coarse_motion && f2.primary.mask.step >= 2,
          "Moving 256-tile preview must drop to coarse step >= 2");

  // Frame 3 (stationary at {51, 50, 7}): 1-frame settle sharpen back to step=1.
  const auto &f3 = PreviewSilhouetteBuilder::updateCached(req, silCache);
  require(!f3.is_coarse_motion && f3.primary.mask.step == 1,
          "Stationary settle frame must sharpen back to step=1");

  // > 512 primary tiles -> PerimeterOnlyLod.
  PreviewSilhouetteRequest hugeReq = req;
  hugeReq.primary_tile_count = 513u;
  PreviewSilhouetteResult hugeRes;
  PreviewSilhouetteBuilder::build(hugeReq, hugeRes);
  require(hugeRes.resolution ==
              PreviewSilhouetteResult::Resolution::PerimeterOnlyLod &&
              !hugeRes.primary.mask.isValid(),
          ">512 primary tiles must fall back to PerimeterOnlyLod");

  // tile_px < 8.0f (zoom = 0.20 -> 6.4 px) -> PerimeterOnlyLod.
  PreviewSilhouetteRequest farReq = req;
  farReq.primary_tile_count = 4u;
  farReq.zoom = 0.20f;
  PreviewSilhouetteResult farRes;
  PreviewSilhouetteBuilder::build(farReq, farRes);
  require(farRes.resolution ==
              PreviewSilhouetteResult::Resolution::PerimeterOnlyLod,
          "Zoom with tile_px < 8.0f must fall back to PerimeterOnlyLod");

  // Progressive cold-sprite predecode (> 64 unique uncached sprites):
  // Frame 1 must still predecode the first 64 and flag had_missing_masks;
  // Frame 2 must progressively decode the remaining 6 and clear had_missing_masks.
  auto spriteSrc = std::make_shared<MockSpriteSource>();
  spriteSrc->addSolidRange(1000u, 70u);
  Services::SpriteManager spriteMgr(spriteSrc);
  std::vector<PreviewSilhouettePartInput> coldParts;
  coldParts.reserve(70u);
  for (uint32_t i = 0; i < 70u; ++i) {
    coldParts.push_back(PreviewSilhouettePartInput{
        .part = {1000u + i, static_cast<float>((i % 10u) * 32u),
                 static_cast<float>((i / 10u) * 32u), 32.0f, 32.0f, 32u, 32u},
        .role = PreviewItemRole::Primary,
    });
  }
  PreviewSilhouetteRequest coldReq{};
  coldReq.origin = {10, 10, 7};
  coldReq.parts = coldParts;
  coldReq.sprite_manager = &spriteMgr;
  coldReq.primary_tile_count = 70u;
  coldReq.content_revision = 99u;

  PreviewSilhouetteResult coldRes1;
  PreviewSilhouetteBuilder::build(coldReq, coldRes1);
  require(spriteMgr.getAlphaMaskCache().size() ==
              PreviewSilhouetteBuilder::kMaxSyncPredecodeSprites,
          ">64 cold sprites must still predecode the first 64 on frame 1");
  require(coldRes1.had_missing_masks && coldRes1.primary.mask.isValid(),
          ">64 cold sprites must set had_missing_masks and emit fallback mask");

  PreviewSilhouetteResult coldRes2;
  PreviewSilhouetteBuilder::build(coldReq, coldRes2);
  require(spriteMgr.getAlphaMaskCache().size() == 70u &&
              !coldRes2.had_missing_masks && coldRes2.primary.mask.isValid(),
          "Second build must progressively predecode remaining 6 cold sprites");
}

void testTileRendererModernHaloRectsSmoke() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(800.0f, 600.0f));
  ImGui::NewFrame();
  ImGui::Begin("preview_tile_renderer_smoke");
  ImDrawList *dl = ImGui::GetWindowDrawList();

  std::vector<Services::Preview::PreviewTileData> tiles(5);
  tiles[0].relativePosition = {0, 0, 0};
  tiles[0].has_spawn = true;
  tiles[0].spawn_radius = 1;
  tiles[1].relativePosition = {3, 0, 0};
  tiles[1].has_spawn = true;
  tiles[1].spawn_radius = 1;
  tiles[1].is_invalid = true;
  tiles[2].relativePosition = {0, 2, 0};
  tiles[2].indicator_type = Core::TileIndicatorType::TownTemple;
  tiles[3].relativePosition = {1, 2, 0};
  tiles[3].indicator_type = Core::TileIndicatorType::HouseEntry;
  tiles[3].is_invalid = true;
  tiles[4].relativePosition = {2, 2, 0};
  tiles[4].is_floor_below_punch = true;

  const std::vector<size_t> specialIndices = {0u, 1u, 2u, 3u, 4u};

  Core::HighlightSettings modernSettings{};
  modernSettings.mode = Core::HighlightMode::Modern;
  modernSettings.modern_pulse = true;

  Presentation::PreviewOverlayTileRenderer renderer;
  Presentation::PreviewOverlayTileRenderer::ZoneOverlayContext ctx{
      .drawList = dl,
      .tiles = tiles,
      .specialOverlayIndices = specialIndices,
      .anchorWorldPos = {10, 10, 7},
      .viewFloor = 7,
      .cameraPos = {10.0f, 10.0f},
      .viewportPos = {0.0f, 0.0f},
      .viewportSize = {800.0f, 600.0f},
      .zoom = 1.0f,
      .tileSizePx = 32.0f,
      .showSpecialTiles = true,
      .highlightSettings = &modernSettings,
  };
  const auto assertBoundedVertices = [dl](int fromIdx, const char *label) {
    require(dl->VtxBuffer.Size > fromIdx, label);
    for (int i = fromIdx; i < dl->VtxBuffer.Size; ++i) {
      const ImVec2 p = dl->VtxBuffer[i].pos;
      require(p.x >= 0.0f && p.x <= 800.0f && p.y >= 0.0f && p.y <= 600.0f,
              "Emitted rect vertex out of viewport bounds");
    }
  };
  const int vModern0 = dl->VtxBuffer.Size;
  renderer.renderZoneAndOverlayPasses(ctx);
  assertBoundedVertices(vModern0, "Modern pass must emit halo/core vertices");
  ctx.highlightSettings = nullptr;
  const int vClassic0 = dl->VtxBuffer.Size;
  renderer.renderZoneAndOverlayPasses(ctx);
  assertBoundedVertices(vClassic0, "Classic pass must emit border vertices");

  ImGui::End();
  ImGui::Render();
}

void testDoorIndicatorCornerBadgeSmoke() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(800.0f, 600.0f));
  ImGui::NewFrame();
  ImGui::Begin("preview_door_badge_smoke");
  ImDrawList *dl = ImGui::GetWindowDrawList();

  std::vector<Services::Preview::PreviewTileData> tiles(2);
  tiles[0].relativePosition = {0, 0, 0};
  tiles[0].indicator_type = Core::TileIndicatorType::DoorNormal;
  tiles[0].is_invalid = false;
  tiles[1].relativePosition = {2, 0, 0};
  tiles[1].indicator_type = Core::TileIndicatorType::DoorArchway;
  tiles[1].is_invalid = true;
  const std::vector<size_t> specialIndices = {0u, 1u};

  Core::HighlightSettings modernSettings{};
  modernSettings.mode = Core::HighlightMode::Modern;
  Presentation::PreviewOverlayTileRenderer renderer;
  Presentation::PreviewOverlayTileRenderer::ZoneOverlayContext ctx{
      .drawList = dl,
      .tiles = tiles,
      .specialOverlayIndices = specialIndices,
      .anchorWorldPos = {10, 10, 7},
      .viewFloor = 7,
      .cameraPos = {10.0f, 10.0f},
      .viewportPos = {0.0f, 0.0f},
      .viewportSize = {800.0f, 600.0f},
      .zoom = 1.0f,
      .tileSizePx = 32.0f,
      .showSpecialTiles = true,
      .highlightSettings = &modernSettings,
      .silhouettePrimaryActive = true,
  };
  const int v0 = dl->VtxBuffer.Size;
  renderer.renderZoneAndOverlayPasses(ctx);
  require(dl->VtxBuffer.Size > v0,
          "Door preview tiles must emit corner badge vertices even without GPU icon cache");
  // Tile 0 sits at screen (400, 300)..(432, 332); badge must land in its bottom-right quadrant.
  bool sawBottomRightVertex = false;
  for (int i = v0; i < dl->VtxBuffer.Size; ++i) {
    const ImVec2 p = dl->VtxBuffer[i].pos;
    require(p.x >= 0.0f && p.x <= 800.0f && p.y >= 0.0f && p.y <= 600.0f,
            "Door badge vertex out of viewport bounds");
    if (p.x >= 414.0f && p.x <= 433.0f && p.y >= 314.0f && p.y <= 333.0f) {
      sawBottomRightVertex = true;
    }
  }
  require(sawBottomRightVertex,
          "Valid Door preview must anchor badge in bottom-right corner of tile");

  ImGui::End();
  ImGui::Render();
}

} // namespace

TME_TEST_MAIN(PreviewSilhouetteBuilderTests) {
  try {
    testRawBrushRoleClassification();
    testAutoborderRolesAndNoOpFallback();
    testPainterOrderedOcclusionUnderVsOver();
    testPasteRigidTranslationCacheHit();
    testLiveEraseAlertAndMixedValidInvalid();
    testBudgetsMotionCoarseSettleLodAndColdSprites();
    testTileRendererModernHaloRectsSmoke();
    testDoorIndicatorCornerBadgeSmoke();
    std::cout << "PreviewSilhouetteBuilderTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "PreviewSilhouetteBuilderTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
