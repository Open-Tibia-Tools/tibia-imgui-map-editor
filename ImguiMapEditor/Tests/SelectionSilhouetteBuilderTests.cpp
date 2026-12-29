#include "Application/Selection/SelectionSilhouetteBuilder.h"
#include "Application/Selection/TaggedPartsSilhouetteBuilder.h"
#include "Core/HighlightSettings.h"
#include "Core/TextureHandle.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionSnapshot.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Overlays/SelectionOverlay.h"
#include "Presentation/Overlays/SilhouetteImGuiBridge.h"
#include "Rendering/Overlays/SilhouetteMaskTexture.h"
#include "Rendering/Overlays/SilhouetteOverlayRenderer.h"
#include "Rendering/Selection/SelectionDataProviderAdapter.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Selection/FloorScopeHelper.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include "Tests/MockSpriteSource.h"
#include "Tests/SilhouetteTestHelpers.h"
#include "Tests/TestImGuiHarness.h"
#include <cmath>
#include <cstdint>
#include <imgui.h>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using AppLogic::SelectionSilhouetteBuilder;
using AppLogic::SelectionSilhouetteCache;
using AppLogic::SelectionSilhouetteRequest;
using AppLogic::SelectionSilhouetteResult;
using AppLogic::SelectionSilhouetteTier;
using AppLogic::SilhouetteMaskRole;
using AppLogic::UnifiedMaskData;
using AppLogic::UnifiedSilhouetteResult;
using AppLogic::UnifiedSilhouetteScratch;
using Domain::ChunkedMap;
using Domain::Item;
using Domain::ItemDefinition;
using Domain::ItemFlag;
using Domain::ItemGroup;
using Domain::Position;
using Domain::Selection::SelectionEntry;
using Domain::Selection::SelectionFilter;
using Domain::SelectionFloorScope;
using Domain::SelectionSettings;
using Rendering::SelectionDataProviderAdapter;
using Services::ClientDataService;
using Services::Selection::SelectionOperationMode;
using Services::Selection::SelectionService;
using Services::SpriteManager;
using Services::ViewSettings;
using TestSupport::countMaskBits;
using TestSupport::makeTypedItem;
using TestSupport::MockSpriteSource;
using TestSupport::require;
using TestSupport::TestCamera;

void testWholeTileAndAreaPredicateUndoRedo() {
  ChunkedMap map;
  map.createNew(64, 64, 1098);

  const Position grass_pos{5, 5, 7};
  const Position chair_groundless{6, 5, 7};
  const Position roof_groundless{7, 5, 6};
  const Position spawn_pos{8, 5, 7};

  map.getOrCreateTile(grass_pos)->setGround(std::make_unique<Item>(100));
  map.getOrCreateTile(chair_groundless)->addItem(std::make_unique<Item>(200));
  auto *roof_tile = map.getOrCreateTile(roof_groundless);
  roof_tile->addItem(std::make_unique<Item>(201));
  roof_tile->addItem(std::make_unique<Item>(202));
  auto *spawn_tile = map.getOrCreateTile(spawn_pos);
  spawn_tile->setSpawn(std::make_unique<Domain::Spawn>(spawn_pos, 2));

  SelectionService sel;
  SelectionDataProviderAdapter adapter(&sel);

  // 1) Grass selected + single Ctrl+Click chair on groundless tile -> chair MUST NOT be area tile.
  sel.selectGround(&map, grass_pos);
  sel.selectItem(&map, chair_groundless, 0u);
  require(adapter.isAreaTileSelected(grass_pos),
          "selected ground must be an area tile");
  require(!sel.isWholeTileSelected(chair_groundless),
          "single-item click must not set whole_tile");
  require(!adapter.isAreaTileSelected(chair_groundless),
          "lone Ctrl+Clicked chair on groundless tile must not be boxed");

  // 2) Single-tile Shift+Click on groundless roof -> whole_tile == true -> area tile!
  Services::Selection::selectTileStackAcrossFloors(
      &map, sel, roof_groundless, SelectionFloorScope::CurrentFloor,
      SelectionOperationMode::Add, true, true, nullptr, nullptr);
  require(sel.isWholeTileSelected(roof_groundless),
          "Shift+Click on groundless roof must set whole_tile");
  require(adapter.isAreaTileSelected(roof_groundless),
          "Shift+Click on groundless roof must be an area tile");

  // 3) Spawn selection -> area tile.
  sel.selectSpawn(&map, spawn_pos);
  require(adapter.isAreaTileSelected(spawn_pos),
          "selected spawn must be an area tile");

  // 4) Snapshot capture + clear + restore preserves whole_tile across Undo/Redo.
  const auto snap = sel.createSnapshot();
  sel.clear();
  require(!adapter.isAreaTileSelected(roof_groundless),
          "clear must drop whole_tile");
  sel.restoreSnapshot(snap);
  require(sel.isWholeTileSelected(roof_groundless) &&
              adapter.isAreaTileSelected(roof_groundless),
          "SelectionSnapshot restore must preserve whole_tile on groundless roof");
  require(!adapter.isAreaTileSelected(chair_groundless),
          "SelectionSnapshot restore must not fabricate whole_tile on lone chair");

  // 5) Stack index edits preserve whole_tile while tile remains non-empty.
  sel.onTileItemSwapped(roof_groundless, 0u, 1u);
  require(sel.isWholeTileSelected(roof_groundless),
          "onTileItemSwapped must preserve whole_tile");
  sel.onTileItemRemoved(roof_groundless, 0u);
  require(sel.isWholeTileSelected(roof_groundless),
          "onTileItemRemoved with remaining item must preserve whole_tile");
  sel.onTileItemRemoved(roof_groundless, 0u);
  require(!sel.isWholeTileSelected(roof_groundless),
          "removing final item must clear whole_tile");

  // 6) Box region on groundless tiles marks whole_tile; removing ground clears whole_tile.
  sel.clear();
  SelectionSettings ss;
  Services::Selection::selectBoxRegion(
      &map, sel, 5, 5, 6, 5, 7, &ss, SelectionOperationMode::Replace, nullptr);
  require(sel.isWholeTileSelected(grass_pos) &&
              sel.isWholeTileSelected(chair_groundless),
          "selectBoxRegion must mark whole_tile on both ground and groundless tiles");
  sel.removeEntity({grass_pos, Domain::Selection::EntityType::Ground, 0u});
  require(!sel.isWholeTileSelected(grass_pos),
          "deselecting ground must clear whole_tile");
}

void testThreeTierLodAndPanHysteresis() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(1001, 32, 32);
  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(1001), "preload 1001 failed");

  ClientDataService cd;
  ItemDefinition gdef;
  gdef.server_id = 100;
  gdef.client_id = 100;
  gdef.group = ItemGroup::Ground;
  gdef.sprite_ids = {1001};
  cd.getMutableItemDefinitionStore().setItems({gdef});
  const auto *gt = cd.getItemTypeByServerId(100);

  ChunkedMap map;
  map.createNew(128, 128, 1098);
  for (int32_t y = 10; y < 70; ++y) {
    for (int32_t x = 10; x < 70; ++x) {
      map.getOrCreateTile({x, y, 7})->setGround(makeTypedItem(100, gt));
    }
  }

  ViewSettings vs;
  vs.show_all_floors = false;
  vs.show_as_minimap = false;

  // --- Tier 1: small selection (5x5), unclipped, pan never rebuilds ---
  SelectionService small_sel;
  small_sel.selectRegion(&map, 10, 10, 14, 14, 7, SelectionFilter::all());
  SelectionDataProviderAdapter small_prov(&small_sel);
  SelectionSilhouetteCache cache;

  SelectionSilhouetteRequest req;
  req.map = &map;
  req.selection_provider = &small_prov;
  req.client_data = &cd;
  req.sprite_manager = &sm;
  req.view_settings = &vs;
  req.active_floor = 7;
  req.zoom = 1.0f;
  req.has_viewport_bounds = true;
  req.viewport_tiles = {5, 5, 30, 30};

  const auto &t1_a = SelectionSilhouetteBuilder::updateCached(req, cache);
  require(t1_a.tier == SelectionSilhouetteTier::UnclippedSprite &&
              t1_a.resolution == SelectionSilhouetteResult::Resolution::SpriteSilhouette &&
              t1_a.mask.isValid(),
          "5x5 selection must use Tier 1 UnclippedSprite");
  const uint64_t t1_rev = t1_a.mask.revision;

  req.viewport_tiles = {8, 8, 33, 33};
  req.camera_moving = true;
  const auto &t1_b = SelectionSilhouetteBuilder::updateCached(req, cache);
  require(t1_b.mask.revision == t1_rev,
          "Tier 1 panning must reuse exact cached mask without rebuilding");

  // --- Tier 2: large selection (60x60 = 3600 tiles), 10x10 visible -> hysteresis + motion coarse + 1-frame settle ---
  SelectionService large_sel;
  large_sel.selectRegion(&map, 10, 10, 69, 69, 7, SelectionFilter::all());
  SelectionDataProviderAdapter large_prov(&large_sel);
  cache.clear();

  req.selection_provider = &large_prov;
  req.camera_moving = false;
  req.viewport_tiles = {20, 20, 29, 29}; // 10x10 = 100 visible <= 1024
  const auto &t2_a = SelectionSilhouetteBuilder::updateCached(req, cache);
  require(t2_a.tier == SelectionSilhouetteTier::ViewportClippedSprite &&
              t2_a.resolution == SelectionSilhouetteResult::Resolution::SpriteSilhouette &&
              t2_a.mask.isValid() && !t2_a.is_coarse_motion &&
              t2_a.mask.step == 1,
          "60x60 selection with 100 visible tiles must use crisp Tier 2");
  const uint64_t t2_rev = t2_a.mask.revision;

  // Pan 3 tiles within 6-tile hysteresis margin -> 0 rebuilds!
  req.viewport_tiles = {23, 22, 32, 31};
  req.camera_moving = true;
  const auto &t2_hyst = SelectionSilhouetteBuilder::updateCached(req, cache);
  require(t2_hyst.mask.revision == t2_rev,
          "Tier 2 micro-pan within 6-tile hysteresis must reuse cached mask");

  // Pan 10 tiles past 6-tile margin while moving -> coarse step >= 4!
  req.viewport_tiles = {32, 30, 41, 39};
  req.camera_moving = true;
  const auto &t2_coarse = SelectionSilhouetteBuilder::updateCached(req, cache);
  require(t2_coarse.tier == SelectionSilhouetteTier::ViewportClippedSprite &&
              t2_coarse.is_coarse_motion && t2_coarse.mask.step >= 4 &&
              t2_coarse.mask.revision != t2_rev,
          "Tier 2 active pan past margin must use coarse step >= 4");
  const uint64_t coarse_rev = t2_coarse.mask.revision;

  // Stop camera -> 1-frame settle sharpen back to step == 1!
  req.camera_moving = false;
  const auto &t2_sharp = SelectionSilhouetteBuilder::updateCached(req, cache);
  require(!t2_sharp.is_coarse_motion && t2_sharp.mask.step == 1 &&
              t2_sharp.mask.revision != coarse_rev,
          "Tier 2 must sharpen on first stationary frame");

  // --- Tier 3: >1024 visible tiles, far zoom, and minimap mode ---
  req.viewport_tiles = {10, 10, 49, 49}; // 40x40 = 1600 > 1024
  const auto &t3_vis = SelectionSilhouetteBuilder::updateCached(req, cache);
  require(t3_vis.tier == SelectionSilhouetteTier::PerimeterAndWashLod &&
              t3_vis.resolution ==
                  SelectionSilhouetteResult::Resolution::PerimeterAndWashLod,
          ">1024 visible selected tiles must drop to Tier 3 PerimeterAndWashLod");

  req.viewport_tiles = {20, 20, 29, 29};
  req.zoom = 0.20f;
  const auto &t3_zoom = SelectionSilhouetteBuilder::updateCached(req, cache);
  require(t3_zoom.tier == SelectionSilhouetteTier::PerimeterAndWashLod,
          "far zoom <= 0.25 with >=65 tiles must use Tier 3 LOD");

  req.zoom = 1.0f;
  vs.show_as_minimap = true;
  const auto &t3_mini = SelectionSilhouetteBuilder::updateCached(req, cache);
  require(t3_mini.tier == SelectionSilhouetteTier::PerimeterAndWashLod,
          "show_as_minimap must use Tier 3 LOD");
}

void testMultiFloorOcclusionAndXrayAndAnimation() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(2001, 32, 32);                 // full 32x32 ground / wall
  src->addRect(2002, 32, 32, 0, 0, 16, 32);    // left-half 16x32 roof occluder
  src->addRect(2003, 32, 32, 8, 8, 24, 24);    // 16x16 buried target
  src->addRect(2004, 32, 32, 4, 4, 28, 28);    // animated frame 1

  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(2001) && sm.ensureAlphaMaskLoaded(2002) &&
              sm.ensureAlphaMaskLoaded(2003) && sm.ensureAlphaMaskLoaded(2004),
          "preload failed");

  ClientDataService cd;
  ItemDefinition ground_def;
  ground_def.server_id = 100;
  ground_def.client_id = 100;
  ground_def.group = ItemGroup::Ground;
  ground_def.sprite_ids = {2001};

  ItemDefinition half_roof_def;
  half_roof_def.server_id = 101;
  half_roof_def.client_id = 101;
  half_roof_def.group = ItemGroup::Ground;
  half_roof_def.sprite_ids = {2002};

  ItemDefinition buried_def;
  buried_def.server_id = 200;
  buried_def.client_id = 200;
  buried_def.sprite_ids = {2003};

  ItemDefinition wall_def;
  wall_def.server_id = 201;
  wall_def.client_id = 201;
  wall_def.flags = ItemFlag::OnTop;
  wall_def.sprite_ids = {2001};

  ItemDefinition anim_def;
  anim_def.server_id = 202;
  anim_def.client_id = 202;
  anim_def.frames = 2;
  anim_def.sprite_ids = {2003, 2004};

  cd.getMutableItemDefinitionStore().setItems(
      {ground_def, half_roof_def, buried_def, wall_def, anim_def});
  const auto *gt = cd.getItemTypeByServerId(100);
  const auto *hrt = cd.getItemTypeByServerId(101);
  const auto *bt = cd.getItemTypeByServerId(200);
  const auto *wt = cd.getItemTypeByServerId(201);
  const auto *at = cd.getItemTypeByServerId(202);

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  // Floor 7 selected ground at (9, 9, 7); Floor 6 half-roof at (10, 10, 6)
  // projects onto the exact same screen tile when viewing floor 6!
  map.getOrCreateTile({9, 9, 7})->setGround(makeTypedItem(100, gt));
  map.getOrCreateTile({10, 10, 6})->setGround(makeTypedItem(101, hrt));
  // Floor 5 tile at (11, 11, 5) is ABOVE active floor 6 -> must NOT occlude floor 6!
  map.getOrCreateTile({11, 11, 5})->setGround(makeTypedItem(100, gt));

  ViewSettings vs;
  vs.show_all_floors = true;
  vs.floor_visibility_mode = Core::FloorVisibilityMode::ClientVisible;

  SelectionService sel;
  sel.selectGround(&map, {9, 9, 7});
  SelectionDataProviderAdapter prov(&sel);

  SelectionSilhouetteRequest req;
  req.map = &map;
  req.selection_provider = &prov;
  req.client_data = &cd;
  req.sprite_manager = &sm;
  req.view_settings = &vs;
  req.active_floor = 6;
  req.zoom = 1.0f;

  const auto r_occ = SelectionSilhouetteBuilder::build(req);
  require(r_occ.resolution == SelectionSilhouetteResult::Resolution::SpriteSilhouette &&
              !r_occ.is_xray_fallback && r_occ.visible_pixel_count == 512u &&
              r_occ.unoccluded_pixel_count == 1024u,
          "floor-6 half-roof must occlude exactly half (512/1024 px) of floor-7 selection");

  // Selection strictly on floor 5 (above active floor 6) must be skipped.
  sel.clear();
  sel.selectGround(&map, {11, 11, 5});
  const auto r_above = SelectionSilhouetteBuilder::build(req);
  require(r_above.resolution == SelectionSilhouetteResult::Resolution::None,
          "selection above active_floor must not render");

  // Floor 6 selection must NOT be occluded by floor 5 above it.
  sel.clear();
  sel.selectGround(&map, {10, 10, 6});
  const auto r_f6 = SelectionSilhouetteBuilder::build(req);
  require(r_f6.resolution == SelectionSilhouetteResult::Resolution::SpriteSilhouette &&
              !r_f6.is_xray_fallback && r_f6.visible_pixel_count == 512u,
          "floor 5 above active floor 6 must not occlude floor-6 selection");

  // 2-pass auto X-ray: buried item completely behind full OnTop wall -> X-ray!
  auto *buried_tile = map.getOrCreateTile({20, 20, 7});
  buried_tile->addItem(makeTypedItem(200, bt));
  buried_tile->addItem(makeTypedItem(201, wt));
  sel.clear();
  sel.selectItem(&map, {20, 20, 7}, 0u);
  req.active_floor = 7;
  const auto r_xray = SelectionSilhouetteBuilder::build(req);
  require(r_xray.resolution == SelectionSilhouetteResult::Resolution::SpriteSilhouette &&
              r_xray.is_xray_fallback && r_xray.visible_pixel_count == 0u &&
              r_xray.unoccluded_pixel_count == 256u,
          "buried small selection (<=16) must trigger Pass 2 X-ray silhouette");

  // Animated target tracking + 100ms bucket invalidation vs static stability.
  auto *anim_tile = map.getOrCreateTile({25, 25, 7});
  anim_tile->addItem(makeTypedItem(202, at));
  sel.clear();
  sel.selectItem(&map, {25, 25, 7}, 0u);
  SelectionSilhouetteCache anim_cache;
  req.anim_item_ms = 0;
  const auto &a0 = SelectionSilhouetteBuilder::updateCached(req, anim_cache);
  require(a0.has_animated_targets && a0.mask.isValid(),
          "animated item selection must set has_animated_targets");
  const uint64_t a0_rev = a0.mask.revision;
  req.anim_item_ms = 50; // same 100ms bucket
  require(SelectionSilhouetteBuilder::updateCached(req, anim_cache).mask.revision ==
              a0_rev,
          "same 100ms bucket must hit cache");
  req.anim_item_ms = 250; // new 100ms bucket
  require(SelectionSilhouetteBuilder::updateCached(req, anim_cache).mask.revision !=
              a0_rev,
          "advancing 100ms bucket on animated target must rebuild");

  // Static item never rebuilds when anim_item_ms advances.
  sel.clear();
  sel.selectGround(&map, {9, 9, 7});
  anim_cache.clear();
  req.anim_item_ms = 0;
  const uint64_t s0_rev =
      SelectionSilhouetteBuilder::updateCached(req, anim_cache).mask.revision;
  req.anim_item_ms = 1000;
  const auto &s1 = SelectionSilhouetteBuilder::updateCached(req, anim_cache);
  require(!s1.has_animated_targets && s1.mask.revision == s0_rev,
          "static selection must never rebuild on animation ticks");
}

void testBuildFromTaggedPartsPainterOrder() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addSolid(3001, 32, 32);                // ContextExisting full underlay
  src->addRect(3002, 32, 32, 8, 8, 16, 16);   // Primary 8x8 candle (64 px)
  src->addRect(3003, 32, 32, 12, 8, 16, 16);  // Foreground Occluder covering right half (32 px)

  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(3001) && sm.ensureAlphaMaskLoaded(3002) &&
              sm.ensureAlphaMaskLoaded(3003),
          "preload tagged parts failed");

  using AppLogic::SilhouetteRaster::TaggedPartsMaskInput;
  using AppLogic::SilhouetteRaster::TaggedSpritePart;
  const std::vector<TaggedSpritePart> parts = {
      {{3001, 0.0f, 0.0f, 32.0f, 32.0f, 32u, 32u}, SilhouetteMaskRole::Occluder, false},
      {{3002, 0.0f, 0.0f, 32.0f, 32.0f, 32u, 32u}, SilhouetteMaskRole::Target, false},
      {{3003, 0.0f, 0.0f, 32.0f, 32.0f, 32u, 32u}, SilhouetteMaskRole::Occluder, false},
  };

  TaggedPartsMaskInput in;
  in.origin = {10, 10, 7};
  in.parts = parts;
  in.alpha_cache = &sm.getAlphaMaskCache();
  in.zoom = 1.0f;

  UnifiedSilhouetteResult res;
  UnifiedSilhouetteScratch scratch;
  require(AppLogic::SilhouetteRaster::buildFromTaggedParts(in, res, &scratch),
          "buildFromTaggedParts must succeed");
  size_t vis = 0;
  size_t occ = 0;
  countMaskBits(res.mask, vis, occ);
  require(vis == 32u && occ == 32u,
          "underlay Occluder must not erase Primary candle, while later Occluder cuts right half (vis=" +
              std::to_string(vis) + ", occ=" + std::to_string(occ) + ")");
}

void testFilteredRegionWholeTileGate() {
  auto src = std::make_shared<MockSpriteSource>();
  src->addRect(4001, 32, 32, 8, 8, 16, 16); // Small 8x8 prop (64 px)
  SpriteManager sm(src);
  require(sm.ensureAlphaMaskLoaded(4001), "preload small prop failed");

  ClientDataService cd;
  ItemDefinition d1{};
  d1.server_id = 200;
  d1.client_id = 200;
  d1.sprite_ids = {4001};
  ItemDefinition d2 = d1;
  d2.server_id = 201;
  d2.client_id = 201;
  cd.getMutableItemDefinitionStore().setItems({d1, d2});

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  const Position groundless_a{4, 4, 7};
  const Position groundless_b{5, 4, 7};
  auto i1 = std::make_unique<Item>(200);
  i1->setType(cd.getItemTypeByServerId(200));
  auto i2 = std::make_unique<Item>(201);
  i2->setType(cd.getItemTypeByServerId(201));
  map.getOrCreateTile(groundless_a)->addItem(std::move(i1));
  map.getOrCreateTile(groundless_b)->addItem(std::move(i2));

  SelectionService sel;
  SelectionDataProviderAdapter adapter(&sel);
  ViewSettings vs{};
  vs.show_all_floors = false;

  // Item-only marquee/selectAt (include_ground == false) must NOT set whole_tile.
  sel.selectRegion(&map, 4, 4, 5, 4, 7, SelectionFilter::itemsOnly());
  require(sel.hasSelectionAt(groundless_a) && sel.hasSelectionAt(groundless_b),
          "itemsOnly selectRegion must select items");
  require(!sel.isWholeTileSelected(groundless_a) &&
              !adapter.isAreaTileSelected(groundless_a),
          "itemsOnly selectRegion must not mark whole_tile");
  sel.clear();
  sel.selectAt(&map, groundless_a, SelectionFilter::itemsOnly(), false);
  require(!sel.isWholeTileSelected(groundless_a) &&
              !adapter.isAreaTileSelected(groundless_a),
          "itemsOnly selectAt must not mark whole_tile");

  SelectionSilhouetteRequest req{};
  req.map = &map;
  req.selection_provider = &adapter;
  req.client_data = &cd;
  req.sprite_manager = &sm;
  req.view_settings = &vs;
  req.active_floor = 7;
  req.zoom = 1.0f;

  // Item-only selection on groundless tile silhouettes ONLY the 8x8 prop (64 px).
  const auto item_only_res = SelectionSilhouetteBuilder::build(req);
  require(item_only_res.resolution ==
                  SelectionSilhouetteResult::Resolution::SpriteSilhouette &&
              item_only_res.visible_pixel_count == 64u,
          "item-only groundless selection must silhouette only the 8x8 prop (got " +
              std::to_string(item_only_res.visible_pixel_count) + ")");

  // Full-tile marquee (include_ground == true) MUST mark whole_tile AND emit a
  // full 32x32 synthetic solid tile footprint into the single solid silhouette!
  sel.clear();
  sel.selectRegion(&map, 4, 4, 5, 4, 7, SelectionFilter::all());
  require(sel.isWholeTileSelected(groundless_a) &&
              adapter.isAreaTileSelected(groundless_a),
          "SelectionFilter::all selectRegion must mark whole_tile");
  const auto whole_tile_res = SelectionSilhouetteBuilder::build(req);
  require(whole_tile_res.resolution ==
                  SelectionSilhouetteResult::Resolution::SpriteSilhouette &&
              whole_tile_res.visible_pixel_count == 2u * 32u * 32u,
          "groundless whole_tile area selection must merge synthetic 32x32 tiles "
          "into the single solid silhouette (got " +
              std::to_string(whole_tile_res.visible_pixel_count) + ")");
}

void testUploadTrackerRigidTranslationAndQueueAndImGuiSmoke() {
  // 1) Rigid translation (changing mask.origin only) must NOT dirty upload tracker.
  Presentation::SilhouetteMaskUploadTracker tracker;
  Rendering::SilhouetteMaskTexture mask_tex;
  UnifiedMaskData mask;
  mask.origin = {10, 10, 7};
  mask.min_x = 0;
  mask.min_y = 0;
  mask.width = 4;
  mask.height = 4;
  mask.step = 1;
  mask.revision = 7u;
  mask.packed_r8.assign(16u, UnifiedMaskData::kBitVisible);

  (void)tracker.syncAndUpload(mask_tex, mask);
  require(tracker.upload_seq == 1u, "initial sync must advance upload_seq");
  mask.origin = {42, 77, 7};
  require(!tracker.needsUpload(mask, /*texture_has_mask=*/true),
          "changing mask.origin alone must not trigger texture re-upload");
  mask.revision = 8u;
  require(tracker.needsUpload(mask, /*texture_has_mask=*/true),
          "bumping mask.revision must trigger texture upload");

  // 2) Distinct Hover vs Preview GPU slots + per-frame DeferredOverlayQueue lifecycle.
  Rendering::SelectionOverlay overlay;
  Rendering::SilhouetteOverlayRenderer pipeline;
  Presentation::SilhouetteSubmissionQueue queue;
  overlay.setSilhouettePipeline(&pipeline, &queue);
  require(&overlay.getHoverMaskTexture() != &overlay.getPreviewMaskTexture(),
          "Hover and Wand/Bucket previews must own distinct SilhouetteMaskTexture slots");

  const Rendering::SilhouetteDrawParams dp{};

  // 3) Headless Dear ImGui v1.93.1 draw-list & frame-auto-reset smoke test.
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(800.0f, 600.0f));
  ImGui::NewFrame();
  queue.beginFrame();
  const auto &p_hover = queue.enqueue(Presentation::SilhouetteCbPayload{
      &pipeline, &overlay.getHoverMaskTexture(), nullptr, dp});
  const auto &p_prev = queue.enqueue(Presentation::SilhouetteCbPayload{
      &pipeline, &overlay.getPreviewMaskTexture(), nullptr, dp});
  require(queue.size() == 2u &&
              p_hover.mask_texture == &overlay.getHoverMaskTexture() &&
              p_prev.mask_texture == &overlay.getPreviewMaskTexture() &&
              p_hover.mask_texture != p_prev.mask_texture,
          "same-frame Hover + Preview submissions must preserve distinct texture pointers");
  ImGui::EndFrame();

  // Next ImGui frame auto-clears prior-frame payloads on enqueue().
  ImGui::NewFrame();
  (void)queue.enqueue(Presentation::SilhouetteCbPayload{
      &pipeline, &overlay.getHoverMaskTexture(), nullptr, dp});
  require(queue.size() == 1u,
          "DeferredOverlayQueue must auto-clear previous frame payloads on new ImGui frame");

  ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
  ImGui::SetNextWindowSize(ImVec2(800.0f, 600.0f));
  ImGui::Begin("sel_overlay_smoke");
  ImDrawList *dl = ImGui::GetWindowDrawList();
  TestCamera cam(7, 1.0f, {800.0f, 600.0f}, {10.0f, 10.0f});

  auto assertBoundedVertices = [&](int start_vtx, const char *label) {
    require(dl->VtxBuffer.Size > start_vtx,
            std::string(label) + " must emit vertices");
    for (int i = start_vtx; i < dl->VtxBuffer.Size; ++i) {
      const ImVec2 &p = dl->VtxBuffer[i].pos;
      require(p.x >= -64.0f && p.x <= 864.0f && p.y >= -64.0f && p.y <= 664.0f,
              std::string(label) +
                  " emitted out-of-bounds vertex (possible ImGui v1.93.1 AddRect/AddPolyline swap)");
    }
  };

  const std::vector<glm::vec2> lasso_pts = {
      {100.0f, 100.0f}, {200.0f, 120.0f}, {160.0f, 220.0f}};
  const int v_lasso_classic = dl->VtxBuffer.Size;
  overlay.renderLassoOverlay(dl, lasso_pts, {130.0f, 180.0f},
                             SelectionOperationMode::Replace, true, nullptr);
  assertBoundedVertices(v_lasso_classic, "Classic renderLassoOverlay");

  Core::HighlightSettings modern{};
  modern.mode = Core::HighlightMode::Modern;
  const int v_lasso_modern = dl->VtxBuffer.Size;
  overlay.renderLassoOverlay(dl, lasso_pts, {130.0f, 180.0f},
                             SelectionOperationMode::Subtract, true, &modern);
  assertBoundedVertices(v_lasso_modern, "Modern renderLassoOverlay");

  ChunkedMap spawn_map;
  spawn_map.createNew(32, 32, 1098);
  const Position sp{5, 5, 7};
  spawn_map.getOrCreateTile(sp)->setSpawn(std::make_unique<Domain::Spawn>(sp, 2));
  SelectionService spawn_sel;
  spawn_sel.selectSpawn(&spawn_map, sp);
  SelectionDataProviderAdapter spawn_adapter(&spawn_sel);
  const int v_spawn = dl->VtxBuffer.Size;
  overlay.render(dl, cam, &spawn_adapter, true,
                 Core::FloorVisibilityMode::ClientVisible, nullptr);
  assertBoundedVertices(v_spawn, "Classic spawn SelectionOverlay::render");

  const int v_badge = dl->VtxBuffer.Size;
  overlay.renderCursorBadge(dl, {250.0f, 250.0f}, cam, "Test Badge",
                            0xFFFFC444u, nullptr,
                            Core::TextureHandle::fromUint(1));
  assertBoundedVertices(v_badge, "renderCursorBadge");

  const std::vector<Services::Selection::ContourSegment> vis_segs = {
      {0.0f, 0.0f, 32.0f, 0.0f}};
  const int v_cpu_vis = dl->VtxBuffer.Size;
  Presentation::drawCpuSilhouetteSegments(dl, {100.0f, 100.0f}, 1.0f, vis_segs,
                                          IM_COL32(255, 255, 255, 255), 2.0f,
                                          true, {0.0f, 0.0f}, {800.0f, 600.0f});
  assertBoundedVertices(v_cpu_vis, "drawCpuSilhouetteSegments visible");

  const int v_cpu_culled = dl->VtxBuffer.Size;
  Presentation::drawCpuSilhouetteSegments(
      dl, {2000.0f, 2000.0f}, 1.0f, vis_segs, IM_COL32(255, 255, 255, 255),
      2.0f, true, {0.0f, 0.0f}, {800.0f, 600.0f});
  require(dl->VtxBuffer.Size == v_cpu_culled,
          "drawCpuSilhouetteSegments must cull off-viewport segments");

  ImGui::End();
  ImGui::EndFrame();
}

} // namespace

int main() {
  try {
    testWholeTileAndAreaPredicateUndoRedo();
    testThreeTierLodAndPanHysteresis();
    testMultiFloorOcclusionAndXrayAndAnimation();
    testBuildFromTaggedPartsPainterOrder();
    testFilteredRegionWholeTileGate();
    testUploadTrackerRigidTranslationAndQueueAndImGuiSmoke();
    std::cout << "SelectionSilhouetteBuilderTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "SelectionSilhouetteBuilderTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
