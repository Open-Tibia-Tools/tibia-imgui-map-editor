#include "Brushes/BrushController.h"
#include "Brushes/BrushDragShapes.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/StrokeFootprintRasterizer.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Data/DoodadAlternative.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/SpawnBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/ActiveStrokeDiffTracker.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/PreviewService.h"
#include "Tests/SilhouetteTestHelpers.h"
#include "Tests/TestBrushModeHelper.h"
#include "Tests/TestEntry.h"
#include <array>
#include <iostream>
#include <memory>
#include <vector>

namespace {

using namespace MapEditor;
using Domain::ChunkedMap;
using Domain::Creature;
using Domain::ItemGroup;
using Domain::Position;
using Domain::History::HistoryManager;
using Services::BrushSettingsService;
using Services::ClientDataService;
using Services::Preview::ActiveStrokeDiffTracker;
using Services::Preview::BrushPreviewFactory;
using Services::Preview::PreviewItemRole;
using Services::Preview::PreviewService;
using TestSupport::addItemToTile;
using TestSupport::makeSimpleDef;
using TestSupport::require;

struct StrokeTestFixture {
  ClientDataService cd;
  Brushes::BrushRegistry reg;
  BrushSettingsService settings;
  BrushPreviewFactory factory;
  PreviewService preview;
  ChunkedMap map;
  HistoryManager history;
  Brushes::BrushController ctrl;

  Brushes::GroundBrush *sand = nullptr;  // id 102, z=50
  Brushes::GroundBrush *dirt = nullptr;  // id 100, z=100 (borders onto sand)
  Brushes::GroundBrush *grass = nullptr; // id 101, z=200 (borders onto dirt/sand)
  Brushes::WallBrush *wall = nullptr;    // ids 220 (horiz/vert), 221 (pole)
  Brushes::CarpetBrush *carpet = nullptr; // id 230
  Brushes::DoodadBrush *doodad = nullptr; // draggable, items 400/401
  Brushes::RawBrush *raw = nullptr;       // item 400
  Brushes::EraserBrush *eraser = nullptr;
  Brushes::FlagBrush *flag = nullptr;
  Brushes::SpawnBrush *spawn = nullptr;

  StrokeTestFixture() {
    cd.getMutableItemDefinitionStore().setItems({
        makeSimpleDef(100, ItemGroup::Ground, 1001, false), // Dirt
        makeSimpleDef(101, ItemGroup::Ground, 1002, false), // Grass
        makeSimpleDef(102, ItemGroup::Ground, 1003, false), // Sand
        makeSimpleDef(201, ItemGroup::None, 2001, true),    // Grass E border
        makeSimpleDef(202, ItemGroup::None, 2002, true),    // Grass W border
        makeSimpleDef(203, ItemGroup::None, 2003, true),    // Grass N border
        makeSimpleDef(204, ItemGroup::None, 2004, true),    // Grass S border
        makeSimpleDef(211, ItemGroup::None, 2011, true),    // Dirt E border
        makeSimpleDef(212, ItemGroup::None, 2012, true),    // Dirt W border
        makeSimpleDef(213, ItemGroup::None, 2013, true),    // Dirt N border
        makeSimpleDef(214, ItemGroup::None, 2014, true),    // Dirt S border
        makeSimpleDef(220, ItemGroup::None, 2020, false),   // Wall connected
        makeSimpleDef(221, ItemGroup::None, 2021, false),   // Wall pole
        makeSimpleDef(230, ItemGroup::None, 2030, true),    // Carpet
        makeSimpleDef(400, ItemGroup::None, 4000, false),   // Tree / Prop A
        makeSimpleDef(401, ItemGroup::None, 4001, false),   // Prop B
    });

    auto sandB = std::make_unique<Brushes::GroundBrush>("sand", 102, reg);
    sand = sandB.get();
    sand->addGroundItem(102, 10);
    sand->setZOrder(50);
    reg.addBrush(std::move(sandB));

    auto dirtB = std::make_unique<Brushes::GroundBrush>("dirt", 100, reg);
    dirt = dirtB.get();
    dirt->addGroundItem(100, 10);
    dirt->setZOrder(100);
    Brushes::BorderBlock db;
    db.addItem(Brushes::EdgeType::E, 211u, 1u);
    db.addItem(Brushes::EdgeType::W, 212u, 1u);
    db.addItem(Brushes::EdgeType::N, 213u, 1u);
    db.addItem(Brushes::EdgeType::S, 214u, 1u);
    reg.registerBorderTemplate(2u, db);
    dirt->addBorderRule({db, true, false, "", "", false});
    dirt->addBorderRule({db, true, false, "", "", true});
    reg.addBrush(std::move(dirtB));

    auto grassB = std::make_unique<Brushes::GroundBrush>("grass", 101, reg);
    grass = grassB.get();
    grass->addGroundItem(101, 10);
    grass->setZOrder(200);
    Brushes::BorderBlock gb;
    gb.addItem(Brushes::EdgeType::E, 201u, 1u);
    gb.addItem(Brushes::EdgeType::W, 202u, 1u);
    gb.addItem(Brushes::EdgeType::N, 203u, 1u);
    gb.addItem(Brushes::EdgeType::S, 204u, 1u);
    reg.registerBorderTemplate(1u, gb);
    grass->addBorderRule({gb, true, false, "", "", false});
    grass->addBorderRule({gb, true, false, "", "", true});
    reg.addBrush(std::move(grassB));

    auto wallB = std::make_unique<Brushes::WallBrush>("wall", 220, reg);
    wall = wallB.get();
    for (int a = 0; a < static_cast<int>(Brushes::WallBrush::kWallAlignCount);
         ++a) {
      const auto align = static_cast<Brushes::WallAlign>(a);
      if (align == Brushes::WallAlign::Untouchable) continue;
      wall->addWallItem(align, (align == Brushes::WallAlign::Pole) ? 221u : 220u,
                        1u);
    }
    reg.addBrush(std::move(wallB));

    auto carpetB = std::make_unique<Brushes::CarpetBrush>("carpet", 230, reg);
    carpet = carpetB.get();
    for (int e = 0; e < static_cast<int>(Brushes::CarpetBrush::kEdgeTypeCount);
         ++e) {
      carpet->addAlignedItem(static_cast<Brushes::EdgeType>(e), 230u, 1u);
    }
    reg.addBrush(std::move(carpetB));

    auto doodadB =
        std::make_unique<Brushes::DoodadBrush>("doodad", 400, reg, true);
    doodad = doodadB.get();
    doodad->setOneSize(true);
    doodad->setThickness(1.0f);
    Brushes::DoodadAlternative alt;
    alt.addSingleItem({400u, 10u});
    alt.addSingleItem({401u, 10u});
    doodad->addAlternative(std::move(alt));
    reg.addBrush(std::move(doodadB));

    auto rawB = std::make_unique<Brushes::RawBrush>(
        400u, cd.getItemTypeByServerId(400u));
    raw = rawB.get();
    reg.addBrush(std::move(rawB));

    auto eraserB = std::make_unique<Brushes::EraserBrush>();
    eraser = eraserB.get();
    reg.addBrush(std::move(eraserB));

    auto flagB = std::make_unique<Brushes::FlagBrush>(
        Domain::TileFlag::ProtectionZone, "PZ");
    flag = flagB.get();
    reg.addBrush(std::move(flagB));

    auto spawnB = std::make_unique<Brushes::SpawnBrush>();
    spawn = spawnB.get();
    reg.addBrush(std::move(spawnB));

    map.createNew(96, 96, 1098);
    settings.setStandardSize(0);
    settings.setAutoBorder(true);
    settings.setPreviewBorder(true);

    ctrl.initialize(&map, &history, &cd);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview);
    ctrl.setPreviewFactory(&factory);
  }
};

// 1. Multi-step U-shaped Ground drag over Grass + Sand neighbor borders.
void testUShapedGroundDragOverGrass() {
  StrokeTestFixture fx;
  // Base 12x12 field: top half Grass (z=200), east strip Sand (z=50) so Dirt
  // (z=100) also emits AutoBorderDelta neighbor borders on Sand!
  for (int y = 10; y <= 18; ++y) {
    for (int x = 10; x <= 18; ++x) {
      addItemToTile(fx.map, fx.cd, {x, y, 7}, (x >= 15) ? 102 : 101, true);
    }
  }
  // Pre-existing Dirt with an old Grass border 201 (will be overwritten) + Tree
  const Position preDirt{12, 12, 7};
  addItemToTile(fx.map, fx.cd, preDirt, 100, true);
  addItemToTile(fx.map, fx.cd, preDirt, 201, false);
  const Position treeTile{13, 12, 7};
  addItemToTile(fx.map, fx.cd, treeTile, 400, false);

  TestHarness::setTestBrush(fx.ctrl, fx.dirt);
  fx.ctrl.beginStroke(0u, false);
  const std::vector<Position> uPath{
      {12, 12, 7}, {13, 12, 7}, {14, 12, 7}, {14, 13, 7},
      {14, 14, 7}, {13, 14, 7}, {12, 14, 7},
  };
  for (const auto &p : uPath) {
    fx.ctrl.continueStroke(p);
  }

  auto &tracker = fx.preview.getActiveStrokeTracker();
  require(tracker.isActive() && tracker.hasChanges() && !tracker.isEraseStroke(),
          "U-shaped Ground drag must activate tracker with accumulated changes");
  require(!tracker.hasAnyAlert(),
          "Draw stroke must NEVER emit historical Doomed alerts");

  // All newly converted U-path tiles must be Primary ground.
  for (size_t i = 1; i < uPath.size(); ++i) {
    const auto *st = tracker.findTile(uPath[i]);
    require(st != nullptr && st->ground_role == PreviewItemRole::Primary &&
                st->has_primary && !st->has_alert && st->removed_items.empty(),
            "Every newly painted U-path tile must accumulate as Primary Gold");
  }

  // Untouched tree on (13,12) must remain ContextExisting.
  const auto *treeEntry = tracker.findTile(treeTile);
  const Domain::Tile *liveTreeTile = fx.map.getTile(treeTile);
  require(treeEntry && liveTreeTile &&
              treeEntry->item_roles.size() == liveTreeTile->getItemCount(),
          "item_roles must stay 1:1 parallel with live tile items");
  bool sawTreeContext = false;
  for (size_t i = 0; i < liveTreeTile->getItemCount(); ++i) {
    if (liveTreeTile->getItems()[i]->getServerId() == 400u) {
      require(treeEntry->item_roles[i] == PreviewItemRole::ContextExisting,
              "Untouched Tree on painted tile must stay ContextExisting");
      sawTreeContext = true;
    }
  }
  require(sawTreeContext, "Tree item must survive and be verified as ContextExisting");

  // Pre-existing Dirt tile whose old border 201 was removed: no Doomed alert.
  if (const auto *preEntry = tracker.findTile(preDirt)) {
    require(!preEntry->has_alert && preEntry->removed_items.empty() &&
                preEntry->ground_role == PreviewItemRole::ContextExisting,
            "Overwritten border on already-Dirt tile must not emit Doomed or Primary ground");
  }

  // Sand neighbor at (15,12) gained Dirt E/W border -> AutoBorderDelta!
  const auto *sandNeighbor = tracker.findTile({15, 12, 7});
  require(sandNeighbor != nullptr && !sandNeighbor->is_primary_footprint &&
              sandNeighbor->has_primary && sandNeighbor->has_autoborder &&
              sandNeighbor->ground_role == PreviewItemRole::ContextExisting,
          "Outer Sand neighbor gaining Dirt border must accumulate as AutoBorderDelta");

  // Chunk & world bounds checks.
  require(tracker.hasTargetsInChunk(0, 0, 7) && !tracker.hasTargetsInChunk(2, 2, 7),
          "Chunk tracking must reflect touched chunks");
  require(tracker.hasWorldBounds() && tracker.getWorldMinTile().x <= 12 &&
              tracker.getWorldMaxTile().x >= 15 &&
              tracker.getWorldMinTile().y <= 12 &&
              tracker.getWorldMaxTile().y >= 14,
          "World bounds must encompass entire U-shape + outer neighbor borders");

  // Looping back over already-painted U-tiles must NOT bump revision.
  const uint64_t revBeforeLoop = tracker.getRevision();
  fx.ctrl.continueStroke({13, 14, 7});
  fx.ctrl.continueStroke({14, 14, 7});
  fx.ctrl.continueStroke({14, 12, 7});
  require(tracker.getRevision() == revBeforeLoop,
          "Re-touching already-painted stroke tiles must cause 0 revision bump");

  // Cancel stroke (rollback) must cleanly clear tracker.
  fx.ctrl.cancelStroke();
  require(!tracker.isActive() && !tracker.hasChanges() &&
              tracker.tileCount() == 0u,
          "cancelStroke() must cleanly clear ActiveStrokeDiffTracker");

  // End stroke (commit) must also cleanly clear tracker.
  fx.ctrl.beginStroke(0u, false);
  fx.ctrl.continueStroke({13, 12, 7});
  require(tracker.hasChanges(), "Second stroke should accumulate changes");
  require(fx.ctrl.endStroke(), "endStroke() should commit");
  require(!tracker.isActive() && !tracker.hasChanges() &&
              tracker.tileCount() == 0u,
          "endStroke() must cleanly clear ActiveStrokeDiffTracker");
}

// 2. WallHollowUnionStroke interior restoration auto-drops reverted tiles.
void testWallHollowUnionInteriorRestoration() {
  StrokeTestFixture fx;
  for (int y = 18; y <= 24; ++y)
    for (int x = 18; x <= 25; ++x)
      addItemToTile(fx.map, fx.cd, {x, y, 7}, 101, true);

  fx.settings.setStandardSize(1); // 3x3 -> triggers WallHollowUnionStroke
  TestHarness::setTestBrush(fx.ctrl, fx.wall);
  fx.ctrl.beginStroke(0u, false);
  fx.ctrl.continueStroke({20, 20, 7});

  auto &tracker = fx.preview.getActiveStrokeTracker();
  require(tracker.isActive() && tracker.useSameDiagWallCutout() &&
              !tracker.useClosedOuterSilhouette(),
          "Wall stroke must set useSameDiagWallCutout()");
  // (21,20) is on the east edge of the initial 3x3 hollow ring -> Primary wall.
  const auto *eastBefore = tracker.findTile({21, 20, 7});
  require(eastBefore != nullptr && eastBefore->has_primary &&
              eastBefore->is_primary_footprint,
          "Initial 3x3 hollow wall ring must include (21,20) as Primary");

  // Drag east by 1 tile: (21,20) becomes interior and is restored to pre-stroke!
  fx.ctrl.continueStroke({21, 20, 7});
  require(tracker.findTile({21, 20, 7}) == nullptr,
          "Restored interior tile (21,20) must be dropped from ActiveStrokeDiffTracker");
  const auto *newEast = tracker.findTile({22, 20, 7});
  require(newEast != nullptr && newEast->has_primary &&
              newEast->is_primary_footprint,
          "New outer east boundary wall (22,20) must be accumulated as Primary");

  fx.ctrl.endStroke();
}

// 3. Carpet/Wall helper flags + deferred & metadata brush exclusion.
void testCarpetFlagsAndDeferredMetadataExclusion() {
  StrokeTestFixture fx;
  addItemToTile(fx.map, fx.cd, {25, 25, 7}, 100, true);
  addItemToTile(fx.map, fx.cd, {26, 25, 7}, 100, true);

  // Carpet stroke -> useClosedOuterSilhouette() == true
  TestHarness::setTestBrush(fx.ctrl, fx.carpet);
  fx.ctrl.beginStroke(0u, false);
  fx.ctrl.continueStroke({25, 25, 7});
  fx.ctrl.continueStroke({26, 25, 7});
  auto &tracker = fx.preview.getActiveStrokeTracker();
  require(tracker.isActive() && tracker.hasChanges() &&
              tracker.useClosedOuterSilhouette() &&
              !tracker.useSameDiagWallCutout() && tracker.tileCount() >= 2u,
          "Carpet drag must accumulate tiles with useClosedOuterSilhouette()");
  fx.ctrl.endStroke();

  // Shift+Drag Geometric Drag on GroundBrush -> deferred, tracker MUST stay inactive!
  TestHarness::setTestBrush(fx.ctrl, fx.dirt);
  fx.ctrl.beginStroke(Brushes::Modifiers::Shift, false);
  fx.ctrl.continueStroke({25, 25, 7});
  fx.ctrl.continueStroke({26, 25, 7});
  require(!tracker.isActive() && !tracker.hasChanges(),
          "Deferred Shift geometric drag must NOT activate ActiveStrokeDiffTracker");
  fx.ctrl.cancelStroke();

  // Metadata/zone brushes (Flag, Spawn) -> tracker MUST stay inactive!
  TestHarness::setTestBrush(fx.ctrl, fx.flag);
  fx.ctrl.beginStroke(0u, false);
  fx.ctrl.continueStroke({25, 25, 7});
  require(!tracker.isActive(), "FlagBrush must NOT activate ActiveStrokeDiffTracker");
  fx.ctrl.endStroke();

  TestHarness::setTestBrush(fx.ctrl, fx.spawn);
  fx.ctrl.beginStroke(0u, false);
  fx.ctrl.continueStroke({25, 25, 7});
  require(!tracker.isActive(), "SpawnBrush must NOT activate ActiveStrokeDiffTracker");
  fx.ctrl.endStroke();
}

// 4. Ctrl+Erase & Eraser drag accumulation (removed_items, deleted_to_void, neighbor AutoBorderDelta).
void testCtrlEraseAndEraserDragAccumulation() {
  StrokeTestFixture fx;
  auto &tracker = fx.preview.getActiveStrokeTracker();

  // (4a) Ground Ctrl+Erase -> deleted-to-void + resolved removed_ground
  addItemToTile(fx.map, fx.cd, {30, 20, 7}, 100, true);
  addItemToTile(fx.map, fx.cd, {31, 20, 7}, 100, true);
  TestHarness::setTestBrush(fx.ctrl, fx.dirt);
  fx.ctrl.beginStroke(Brushes::Modifiers::Ctrl, true);
  fx.ctrl.continueStroke({30, 20, 7});
  fx.ctrl.continueStroke({31, 20, 7});
  require(tracker.isActive() && tracker.isEraseStroke() &&
              tracker.hasAnyAlert() && tracker.tileCount() == 2u,
          "Ground Ctrl+Erase drag must accumulate both erased tiles");
  for (Position p : {Position{30, 20, 7}, Position{31, 20, 7}}) {
    const auto *st = tracker.findTile(p);
    require(st && st->has_alert && st->is_deleted_to_void &&
                st->removed_ground.has_value() &&
                st->removed_ground->getServerId() == 100u &&
                st->removed_ground->getType() != nullptr,
            "Erased ground tile must emit resolved removed_ground + is_deleted_to_void");
  }
  fx.ctrl.endStroke();

  // (4b) Wall Ctrl+Erase middle of 3-wall row -> removed_items + neighbor AutoBorderDelta!
  for (int x = 30; x <= 32; ++x) {
    addItemToTile(fx.map, fx.cd, {x, 25, 7}, 100, true);
    addItemToTile(fx.map, fx.cd, {x, 25, 7}, 220, false); // connected wall
  }
  TestHarness::setTestBrush(fx.ctrl, fx.wall);
  fx.ctrl.beginStroke(Brushes::Modifiers::Ctrl, true);
  fx.ctrl.continueStroke({31, 25, 7});
  const auto *midWall = tracker.findTile({31, 25, 7});
  const auto *leftWall = tracker.findTile({30, 25, 7});
  const auto *rightWall = tracker.findTile({32, 25, 7});
  require(midWall && midWall->has_alert && !midWall->is_deleted_to_void &&
              midWall->removed_items.size() == 1u &&
              midWall->removed_items[0].getServerId() == 220u &&
              midWall->removed_items[0].getType() != nullptr,
          "Erased middle wall must record resolved removed_items");
  require(leftWall && leftWall->has_primary && leftWall->has_autoborder &&
              rightWall && rightWall->has_primary && rightWall->has_autoborder,
          "Neighbor walls re-aligned to Pole during erase must emit AutoBorderDelta");
  fx.ctrl.endStroke();

  // (4c) EraserBrush normal LMB drag (NO Ctrl!) across items + surviving Monster
  addItemToTile(fx.map, fx.cd, {35, 20, 7}, 100, true);
  addItemToTile(fx.map, fx.cd, {35, 20, 7}, 400, false);
  auto orc = std::make_unique<Creature>("Orc", 60, 2, false);
  orc->setPosition({35, 20, 7});
  fx.map.getTile({35, 20, 7})->setCreature(std::move(orc));
  addItemToTile(fx.map, fx.cd, {36, 20, 7}, 100, true);
  addItemToTile(fx.map, fx.cd, {36, 20, 7}, 401, false);

  TestHarness::setTestBrush(fx.ctrl, fx.eraser);
  fx.ctrl.beginStroke(0u, false); // Normal LMB, no Ctrl!
  fx.ctrl.continueStroke({35, 20, 7});
  fx.ctrl.continueStroke({36, 20, 7});
  require(tracker.isActive() && tracker.isEraseStroke() && tracker.hasAnyAlert(),
          "EraserBrush normal LMB stroke must set isEraseStroke() == true");
  const auto *er0 = tracker.findTile({35, 20, 7});
  const auto *er1 = tracker.findTile({36, 20, 7});
  require(er0 && !er0->is_deleted_to_void && er0->removed_items.size() == 1u &&
              er0->removed_items[0].getServerId() == 400u &&
              fx.map.getTile({35, 20, 7})->hasMonster() &&
              er0->monster_role == PreviewItemRole::ContextExisting &&
              !er0->removed_monster.has_value() &&
              !er0->removed_npc.has_value(),
          "Eraser tile 0 must record removed item while keeping surviving Monster ContextExisting");
  require(er1 && !er1->is_deleted_to_void && er1->removed_items.size() == 1u &&
              er1->removed_items[0].getServerId() == 401u,
          "Eraser tile 1 must accumulate removed item across multi-step drag");
  fx.ctrl.endStroke();
}

// 5. 100% no-op click/drag over identical Dirt -> hasChanges() == false until real mutation.
void testNoOpGroundDragHasNoChanges() {
  StrokeTestFixture fx;
  for (int y = 18; y <= 22; ++y)
    for (int x = 44; x <= 50; ++x)
      addItemToTile(fx.map, fx.cd, {x, y, 7}, (x == 50) ? 101 : 100, true);

  TestHarness::setTestBrush(fx.ctrl, fx.dirt);
  fx.ctrl.beginStroke(0u, false);
  fx.ctrl.continueStroke({45, 20, 7});
  fx.ctrl.continueStroke({46, 20, 7});
  auto &tracker = fx.preview.getActiveStrokeTracker();
  require(tracker.isActive() && !tracker.hasChanges() &&
              tracker.tileCount() == 0u,
          "100% no-op drag over identical Dirt must report hasChanges() == false");

  // Crossing into Grass tile (50,20) immediately activates accumulated diff!
  fx.ctrl.continueStroke({50, 20, 7});
  require(tracker.hasChanges() && tracker.findTile({50, 20, 7}) != nullptr &&
              tracker.findTile({50, 20, 7})->ground_role ==
                  PreviewItemRole::Primary,
          "Dragging from no-op Dirt into Grass must immediately emit Primary tile");
  fx.ctrl.endStroke();
}

// 6. Raw & Doodad multi-step drag accumulation.
void testRawAndDoodadMultiStepDragAccumulation() {
  StrokeTestFixture fx;
  auto &tracker = fx.preview.getActiveStrokeTracker();

  // (6a) RawBrush multi-step drag across 3 tiles
  for (int x = 50; x <= 52; ++x)
    addItemToTile(fx.map, fx.cd, {x, 20, 7}, 100, true);
  TestHarness::setTestBrush(fx.ctrl, fx.raw);
  fx.ctrl.beginStroke(0u, false);
  fx.ctrl.continueStroke({50, 20, 7});
  fx.ctrl.continueStroke({51, 20, 7});
  fx.ctrl.continueStroke({52, 20, 7});
  require(tracker.isActive() && tracker.tileCount() == 3u,
          "Raw drag across 3 tiles must accumulate all 3 tiles");
  for (int x = 50; x <= 52; ++x) {
    const auto *st = tracker.findTile({x, 20, 7});
    require(st && st->ground_role == PreviewItemRole::ContextExisting &&
                st->item_roles.size() == 1u &&
                st->item_roles[0] == PreviewItemRole::Primary,
            "Raw placed item must be Primary while existing ground stays ContextExisting");
  }
  fx.ctrl.endStroke();

  // (6b) DoodadBrush multi-step drag with randomize enabled
  fx.settings.setRandomizeDoodads(true);
  for (int x = 55; x <= 57; ++x)
    addItemToTile(fx.map, fx.cd, {x, 20, 7}, 100, true);
  TestHarness::setTestBrush(fx.ctrl, fx.doodad);
  fx.ctrl.beginStroke(0u, false);
  fx.ctrl.continueStroke({55, 20, 7});
  fx.ctrl.continueStroke({56, 20, 7});
  fx.ctrl.continueStroke({57, 20, 7});
  require(tracker.isActive() && tracker.tileCount() == 3u,
          "Doodad drag across 3 tiles must accumulate all 3 stamped tiles");
  for (int x = 55; x <= 57; ++x) {
    const auto *st = tracker.findTile({x, 20, 7});
    require(st && st->ground_role == PreviewItemRole::ContextExisting &&
                st->item_roles.size() == 1u &&
                st->item_roles[0] == PreviewItemRole::Primary,
            "Doodad stamped item must be Primary while existing ground stays ContextExisting");
  }
  fx.ctrl.endStroke();
}

// 7. Dual Monster+NPC tiles: independent Monster and NPC draw/erase tracking.
void testDualMonsterNpcIndependentTracking() {
  StrokeTestFixture fx;
  const Position pos{60, 20, 7};
  addItemToTile(fx.map, fx.cd, pos, 100, true);

  auto placeDual = [&]() {
    auto *tile = fx.map.getTile(pos);
    auto orc = std::make_unique<Creature>("Orc", 60, 2, false);
    orc->setPosition(pos);
    tile->setMonster(std::move(orc));
    auto sam = std::make_unique<Creature>("Sam", 60, 1, true);
    sam->setPosition(pos);
    tile->setNpc(std::move(sam));
  };

  auto &tracker = fx.preview.getActiveStrokeTracker();

  // (7a) Erase NPC only -> Monster survives as ContextExisting; then erase Monster too (hash sensitivity).
  placeDual();
  fx.history.beginOperation("Erase dual creatures",
                            Domain::History::ActionType::Delete, nullptr);
  tracker.beginStroke(Brushes::BrushType::Creature, true, &fx.map, &fx.history,
                      &fx.cd);
  fx.history.recordTileBefore(pos, fx.map.getTile(pos));
  fx.map.getTile(pos)->removeNpc();
  const std::array<Position, 1> changed{pos};
  tracker.onTilesMutated(changed, changed);
  const auto *stNpc = tracker.findTile(pos);
  require(stNpc && stNpc->has_alert && !stNpc->is_deleted_to_void &&
              stNpc->monster_role == PreviewItemRole::ContextExisting &&
              stNpc->npc_role == PreviewItemRole::ContextExisting &&
              !stNpc->removed_monster.has_value() &&
              stNpc->removed_npc.has_value() &&
              stNpc->removed_npc->name == "Sam",
          "(7a) Erasing NPC on dual tile must preserve Monster and record removed_npc only");
  const uint64_t revAfterNpc = tracker.getRevision();

  // Now erase Monster on the same tile in the same stroke -> both removed + revision bumps.
  fx.map.getTile(pos)->removeMonster();
  tracker.onTilesMutated(changed, changed);
  const auto *stBoth = tracker.findTile(pos);
  require(stBoth && stBoth->removed_monster.has_value() &&
              stBoth->removed_monster->name == "Orc" &&
              stBoth->removed_npc.has_value() &&
              stBoth->removed_npc->name == "Sam" &&
              tracker.getRevision() > revAfterNpc,
          "(7a) Subsequent Monster erase must record removed_monster and bump revision");
  tracker.endStroke();
  fx.history.endOperation(&fx.map, nullptr);

  // (7b) Erase Monster only -> NPC survives as ContextExisting.
  placeDual();
  fx.history.beginOperation("Erase monster only",
                            Domain::History::ActionType::Delete, nullptr);
  tracker.beginStroke(Brushes::BrushType::Creature, true, &fx.map, &fx.history,
                      &fx.cd);
  fx.history.recordTileBefore(pos, fx.map.getTile(pos));
  fx.map.getTile(pos)->removeMonster();
  tracker.onTilesMutated(changed, changed);
  const auto *stMon = tracker.findTile(pos);
  require(stMon && stMon->has_alert && !stMon->is_deleted_to_void &&
              stMon->npc_role == PreviewItemRole::ContextExisting &&
              stMon->monster_role == PreviewItemRole::ContextExisting &&
              stMon->removed_monster.has_value() &&
              stMon->removed_monster->name == "Orc" &&
              !stMon->removed_npc.has_value(),
          "(7b) Erasing Monster on dual tile must preserve NPC and record removed_monster only");
  tracker.endStroke();
  fx.history.endOperation(&fx.map, nullptr);

  // (7c) Draw NPC onto tile already holding Monster -> Monster stays ContextExisting, NPC is Primary.
  fx.map.getTile(pos)->removeNpc();
  auto orcOnly = std::make_unique<Creature>("Orc", 60, 2, false);
  orcOnly->setPosition(pos);
  fx.map.getTile(pos)->setMonster(std::move(orcOnly));
  fx.history.beginOperation("Place NPC on monster tile",
                            Domain::History::ActionType::Draw, nullptr);
  tracker.beginStroke(Brushes::BrushType::Creature, false, &fx.map, &fx.history,
                      &fx.cd);
  fx.history.recordTileBefore(pos, fx.map.getTile(pos));
  auto samNew = std::make_unique<Creature>("Sam", 60, 1, true);
  samNew->setPosition(pos);
  fx.map.getTile(pos)->setNpc(std::move(samNew));
  tracker.onTilesMutated(changed, changed);
  const auto *stDraw = tracker.findTile(pos);
  require(stDraw && stDraw->has_primary && !stDraw->has_alert &&
              stDraw->monster_role == PreviewItemRole::ContextExisting &&
              stDraw->npc_role == PreviewItemRole::Primary &&
              !stDraw->removed_monster.has_value() &&
              !stDraw->removed_npc.has_value(),
          "(7c) Placing NPC on Monster tile must mark npc_role Primary and keep monster_role ContextExisting");
  tracker.endStroke();
  fx.history.endOperation(&fx.map, nullptr);
}

// 8. Tier-0 lazy ChunkTileMask + SweptFootprintRasterizer parity + AB=OFF history isolation.
void testTier0MaskSweptRasterizerAndAbOffHistory() {
  StrokeTestFixture fx;

  // (8a) Verify stampConvexLine matches naive per-center union across Square & Circle.
  for (const auto shape : {Services::BrushShape::Square, Services::BrushShape::Circle}) {
    fx.settings.setBrushShape(shape);
    fx.settings.setExactBrushSize(true);
    fx.settings.setBrushSizeAxes(15, 11);
    const auto line = Brushes::computeBresenhamLine({20, 20, 7}, {52, 37, 7});
    Domain::ChunkTileMask swept;
    require(Brushes::StrokeFootprintRasterizer::stampConvexLine(
                fx.settings.getCachedRowSpans(false), line, swept),
            "stampConvexLine must populate tiles");
    Domain::ChunkTileMask naive;
    for (const auto &c : line) {
      for (const auto &p : fx.settings.getBrushPositions(c, false)) {
        (void)naive.set(p);
      }
    }
    require(swept.tileCount() == naive.tileCount(),
            "Swept convex line count must equal naive per-center union");
    naive.forEachPosition([&](const Position &p) {
      require(swept.contains(p), "Swept convex line missing tile from naive union");
    });
  }

  // (8b) AB=OFF Ground drag must NOT record untouched halo neighbors in HistoryManager.
  fx.settings.setBrushShape(Services::BrushShape::Square);
  fx.settings.setStandardSize(0); // 1x1
  fx.settings.setAutoBorder(false);
  addItemToTile(fx.map, fx.cd, {40, 40, 7}, 101, true);
  addItemToTile(fx.map, fx.cd, {41, 40, 7}, 101, true);
  TestHarness::setTestBrush(fx.ctrl, fx.dirt);
  fx.ctrl.beginStroke(0u, false);
  fx.ctrl.continueStroke({40, 40, 7});

  require(fx.history.findPendingBeforeBytes({40, 40, 7}).has_value(),
          "AB=OFF painted tile must be recorded in HistoryManager");
  require(!fx.history.findPendingBeforeBytes({41, 40, 7}).has_value(),
          "AB=OFF must NOT record untouched neighbor tile in HistoryManager");

  // (8c) Tier-0 getTouchedMask() + lazy on-demand materialization via findTile().
  auto &tracker = fx.preview.getActiveStrokeTracker();
  require(tracker.getTouchedMask().contains({40, 40, 7}) &&
              tracker.findCachedTile({40, 40, 7}) == nullptr,
          "Tier-0 touched mask must track painted tile without eager Tier-1 decode");
  const auto *st = tracker.findTile({40, 40, 7});
  require(st != nullptr && st->has_primary &&
              st->ground_role == PreviewItemRole::Primary &&
              tracker.findCachedTile({40, 40, 7}) == st,
          "Lazy findTile() must materialize AB=OFF tile into Primary ground diff");
  fx.ctrl.endStroke();
}

} // namespace

TME_TEST_MAIN(ActiveStrokeDiffTrackerTests) {
  try {
    testUShapedGroundDragOverGrass();
    testWallHollowUnionInteriorRestoration();
    testCarpetFlagsAndDeferredMetadataExclusion();
    testCtrlEraseAndEraserDragAccumulation();
    testNoOpGroundDragHasNoChanges();
    testRawAndDoodadMultiStepDragAccumulation();
    testDualMonsterNpcIndependentTracking();
    testTier0MaskSweptRasterizerAndAbOffHistory();
    std::cout << "ActiveStrokeDiffTrackerTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "ActiveStrokeDiffTrackerTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
