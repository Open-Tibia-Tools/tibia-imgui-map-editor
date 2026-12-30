#pragma once

// Real-data 7.60 regression suite for P1-13 / Option A / RME PR #1188:
// - Real data/760/materials.xml loaded with realistic Tibia.dat / items.otb
//   flags where ITEM_GROUP_GROUND borders NEVER carry client ItemFlag::Border.
// - Verifies XML-bound is_registered_border fixes legacy 101+364 healing on
//   plain, HOUSETILE, propped, and multi-border tiles without mutating client
//   AlwaysOnBottom / always_on_top_order flags.
// - Verifies full Option A round-trip for standalone ground-group void/optional
//   borders (dark wooden floor 3140..3151, 7.60 earth optional 371..382):
//   paint -> 0 DuplicateGroundItem in MapParityValidator -> OTBM save/reload
//   -> MapLoadingService::loadMapWithExistingClientData optional flag
//   reconstruction -> neighbor connect -> GroundBrush erase + undo/redo ->
//   Eraser superUndraw -> MapBorderizeService::borderizeMap.

#include "Application/Coordination/OperationCoordinator.h"
#include "Application/MapLoadingService.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "OtbmTilePlacementHelpers.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Map/MapBorderizeService.h"
#include "Services/Map/MapParityValidator.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace {

inline MapEditor::Domain::ItemDefinitionStore makeReal760ClientStore() {
  using namespace MapEditor::Domain;
  std::vector<ItemType> items;
  items.reserve(128);

  auto addGround = [&](uint16_t sid) {
    ItemType t;
    t.server_id = sid;
    t.client_id = sid;
    t.group = ItemGroup::Ground;
    t.flags = ItemFlag::FullTile; // Real Tibia.dat ground: NO AlwaysOnBottom/Border
    t.always_on_top_order = 0;
    items.push_back(std::move(t));
  };
  auto addOverlay = [&](uint16_t sid, ItemFlag flags, int8_t order) {
    ItemType t;
    t.server_id = sid;
    t.client_id = sid;
    t.group = ItemGroup::None;
    t.flags = flags;
    t.always_on_top_order = order;
    items.push_back(std::move(t));
  };

  // Earth (101), ground_equivalent borders (356..367), optional border (371..382)
  addGround(101);
  for (uint16_t id = 356; id <= 367; ++id) addGround(id);
  for (uint16_t id = 371; id <= 382; ++id) addGround(id);

  // Dark wooden floor (3139) + standalone void ground-group borders (3140..3151)
  addGround(3139);
  for (uint16_t id = 3140; id <= 3151; ++id) addGround(id);

  // Sand (231), Banuta tiled floor (3152), grass (4526), water (4608)
  addGround(231);
  addGround(3152);
  addGround(4526);
  addGround(4608);

  // Shared non-ground Banuta corner 3189 (topOrder=2 must never be mutated)
  addOverlay(3189, ItemFlag::AlwaysOnBottom, 2);
  // Mountain/cliff non-ground border with topOrder=2 (client order preserved)
  addOverlay(873, ItemFlag::AlwaysOnBottom, 2);
  // Common non-ground prop
  addOverlay(2001, ItemFlag::None, 0);

  ItemDefinitionStore store;
  store.setItems(std::move(items));
  return store;
}

inline size_t countDuplicateGroundIssues(
    const MapEditor::Domain::ChunkedMap &map,
    const MapEditor::Domain::ItemDefinitionStore &store) {
  MapEditor::Services::MapParityValidator validator;
  const auto &report = validator.scan(map, &store, 1u);
  size_t count = 0;
  for (const auto &issue : report.issues) {
    if (issue.rule == MapEditor::Services::ParityRuleId::DuplicateGroundItem) {
      ++count;
    }
  }
  return count;
}

inline void testRealData760GroundBordersOptionA(const std::filesystem::path &dir) {
  using namespace MapEditor;
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;
  using namespace MapEditor::IO;
  using namespace MapEditor::Services;
  using OtbmPlacementTest::require;
  using OtbmPlacementTest::startTileArea;
  using OtbmPlacementTest::writeMinimalFooter;
  using OtbmPlacementTest::writeMinimalHeader;

  const std::filesystem::path data760 =
      std::filesystem::path(OTBM_TILE_PLACEMENT_TESTS_SOURCE_DIR).parent_path() /
      "data" / "760";
  require(std::filesystem::exists(data760 / "materials.xml"),
          "Missing bundled data/760/materials.xml for real-data border test");

  ClientDataService clientData;
  clientData.getMutableItemDefinitionStore() = makeReal760ClientStore();

  BrushRegistry registry;
  registry.setClientDataService(&clientData);
  TilesetService tilesetService(registry);
  tilesetService.setClientDataService(&clientData);

  MaterialsLoadOptions loadOpts;
  loadOpts.skip_bundled_creatures = true;
  loadOpts.skip_bundled_items = true;
  const auto matReport =
      tilesetService.loadMaterials(data760, nullptr, loadOpts);
  require(matReport.ok, "Failed to load real data/760/materials.xml");

  const auto &store = clientData.getItemDefinitionStore();

  // 1. XML binding preserves client OTB/DAT flags while exposing isRegisteredBorder().
  const auto *t364 = store.getItemTypeByServerId(364);
  const auto *t3140 = store.getItemTypeByServerId(3140);
  const auto *t373 = store.getItemTypeByServerId(373);
  const auto *t3189 = store.getItemTypeByServerId(3189);
  const auto *t101 = store.getItemTypeByServerId(101);
  require(t364 && t364->isGround() && !t364->isBorder() &&
              t364->isRegisteredBorder() && t364->border_base_ground_id == 101,
          "364 must be XML-registered ground_equivalent=101 with client isBorder()==false");
  require(t3140 && t3140->isGround() && !t3140->isBorder() &&
              t3140->isRegisteredBorder() && t3140->border_base_ground_id == 0,
          "3140 must be XML-registered standalone void border with base==0");
  require(t373 && t373->isGround() && !t373->isBorder() &&
              t373->isRegisteredBorder() && t373->border_base_ground_id == 0,
          "373 must be XML-registered standalone optional border with base==0");
  require(t3189 && !t3189->isGround() && t3189->isRegisteredBorder() &&
              t3189->border_base_ground_id == 0 && t3189->always_on_top_order == 2,
          "3189 non-ground overlay must keep topOrder=2 and border_base_ground_id=0");
  require(t101 && t101->isGround() && !t101->isRegisteredBorder() &&
              t101->border_base_ground_id == 0,
          "Base ground 101 must not be marked as registered border");

  // Re-binding after clearing registry clears stale bindings idempotently.
  {
    ItemDefinitionStore copyStore = makeReal760ClientStore();
    registry.bindBorderMetadataToStore(copyStore);
    require(copyStore.getItemTypeByServerId(364)->isRegisteredBorder() &&
                copyStore.getItemTypeByServerId(364)->border_base_ground_id == 101,
            "Initial bindBorderMetadataToStore must populate bindings");
    BrushRegistry emptyReg;
    emptyReg.bindBorderMetadataToStore(copyStore);
    require(!copyStore.getItemTypeByServerId(364)->isRegisteredBorder() &&
                copyStore.getItemTypeByServerId(364)->border_base_ground_id == 0,
            "Re-binding empty metadata must clear stale border bindings");
  }

  // 2. Legacy 101+364 OTBM healing under real client flags (isBorder()==false).
  {
    const auto otbmPath = dir / "real760_legacy_healing.otbm";
    {
      NodeFileWriteHandle w(otbmPath, "OTBM");
      writeMinimalHeader(w, OtbmVersion::V2);
      startTileArea(w, 100, 100, 7);

      // (100,100): plain legacy 101 + child 364 -> silent heal to ground=364
      w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
      w.writeU8(0); w.writeU8(0);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(101);
      w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(364); w.endNode();
      w.endNode();

      // (101,100): HOUSETILE legacy 101 + child 364 -> must heal, NOT drop 364!
      w.startNode(static_cast<uint8_t>(OtbmNode::HouseTile));
      w.writeU8(1); w.writeU8(0);
      w.writeU32(42);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(101);
      w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(364); w.endNode();
      w.endNode();

      // (102,100): propped legacy [101, prop 2001, child 364] -> must heal, NOT drop 364!
      w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
      w.writeU8(2); w.writeU8(0);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(101);
      w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(2001); w.endNode();
      w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(364); w.endNode();
      w.endNode();

      // (103,100): multi-border legacy [357, 359, 364] -> silent heal to ground=364
      w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
      w.writeU8(3); w.writeU8(0);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(357);
      w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(359); w.endNode();
      w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(364); w.endNode();
      w.endNode();

      w.endNode();
      writeMinimalFooter(w);
    }

    const auto res = OtbmReader::read(otbmPath, &store);
    require(res.success && res.map, "real760_legacy_healing read failed: " + res.error);
    require(res.warnings.empty(),
            "Real-data legacy 101+364 healing must emit 0 warnings (got " +
                std::to_string(res.warnings.size()) + ")");

    const auto *tPlain = res.map->getTile({100, 100, 7});
    require(tPlain && tPlain->hasGround() && tPlain->getGround()->getServerId() == 364 &&
                tPlain->getItemCount() == 0,
            "Plain 101+364 must silently heal to ground=364");
    const auto *tHouse = res.map->getTile({101, 100, 7});
    require(tHouse && tHouse->getHouseId() == 42u && tHouse->hasGround() &&
                tHouse->getGround()->getServerId() == 364 && tHouse->getItemCount() == 0,
            "HOUSETILE 101+364 must silently heal to ground=364 instead of dropping 364");
    const auto *tProp = res.map->getTile({102, 100, 7});
    require(tProp && tProp->hasGround() && tProp->getGround()->getServerId() == 364 &&
                tProp->getItemCount() == 1 && tProp->getItem(0)->getServerId() == 2001,
            "Propped [101, 2001, 364] must heal ground to 364 and keep prop 2001");
    const auto *tMulti = res.map->getTile({103, 100, 7});
    require(tMulti && tMulti->hasGround() && tMulti->getGround()->getServerId() == 364 &&
                tMulti->getItemCount() == 0,
            "Multi-border [357, 359, 364] must silently heal to ground=364");
  }

  // 3. Option A full round-trip: dark wooden floor (3139 / 3140..3151)
  auto *darkWood = asBrush<GroundBrush>(registry.getBrush("dark wooden floor"));
  auto *earth = asBrush<GroundBrush>(registry.getBrush("earth"));
  require(darkWood != nullptr && earth != nullptr,
          "7.60 pack must define 'dark wooden floor' and 'earth' ground brushes");

  BrushSettingsService brushSettings;
  brushSettings.setAutoBorder(true);
  Autoborder::AutoborderEngine engine;

  auto makeIntent = [&](const IBrush *brush, Autoborder::PlacementMode mode,
                        std::vector<Position> positions) {
    Autoborder::PlacementIntent intent;
    intent.brush = brush;
    intent.mode = mode;
    intent.positions = std::move(positions);
    intent.context.brushRegistry = &registry;
    intent.context.clientData = &clientData;
    intent.context.brushSettings = &brushSettings;
    intent.context.ownerBrushId = registry.getBrushId(brush);
    return intent;
  };
  auto applyWithOp = [&](ChunkedMap &targetMap,
                         Domain::History::HistoryManager &hist,
                         const Autoborder::PlacementIntent &intent) {
    hist.beginOperation("Test border op", Domain::History::ActionType::Draw,
                        nullptr);
    Autoborder::AutoborderScratch scratch;
    const auto res = Autoborder::applyPlannedIntentWithHistory(
        engine, targetMap, hist, intent, scratch);
    if (res == Autoborder::PlannedMutationResult::Applied) {
      hist.endOperation(&targetMap, nullptr);
    } else {
      hist.cancelOperation();
    }
    return res;
  };

  {
    ChunkedMap map;
    map.createNew(64, 64, 760);
    Domain::History::HistoryManager history;

    // Paint dark wooden floor at (20,20,7).
    require(applyWithOp(
                map, history,
                makeIntent(darkWood, Autoborder::PlacementMode::Draw, {{20, 20, 7}})) ==
                Autoborder::PlannedMutationResult::Applied,
            "Painting dark wooden floor failed");

    // Verify all 8 surrounding void borders live directly in tile.ground_ (0 in items_).
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        if (dx == 0 && dy == 0) continue;
        const auto *nt = map.getTile({20 + dx, 20 + dy, 7});
        require(nt && nt->hasGround() && nt->getItemCount() == 0,
                "Option A: dark wooden floor void border must be stored in ground_ with items_==[]");
        const uint32_t sid = nt->getGround()->getServerId();
        require(sid >= 3140u && sid <= 3151u,
                "Expected dark wooden floor border ID in 3140..3151");
        require(nt->getGroundBrushId() == InvalidBrushId &&
                    GroundBrush::resolveGroundBrush(registry, *nt) == nullptr &&
                    GroundBrush::isStandaloneGroundBorder(registry, nt->getGround()) &&
                    !GroundBrush::hasEffectiveGround(registry, *nt),
                "Standalone void border must not resolve as a solid GroundBrush");
      }
    }

    // Zero DuplicateGroundItem warnings immediately after painting!
    require(countDuplicateGroundIssues(map, store) == 0u,
            "Option A: freshly painted dark wooden floor must produce 0 DuplicateGroundItem issues");

    // Save to OTBM and reload into a fresh map (no owner/brush IDs).
    const auto savedPath = dir / "real760_dark_wood_roundtrip.otbm";
    const auto wr = OtbmWriter::write(savedPath, map, OtbmVersion::V2, &store);
    require(wr.success, "OtbmWriter failed for dark wooden floor map: " + wr.error);

    const auto rd = OtbmReader::read(savedPath, &store);
    require(rd.success && rd.map, "OtbmReader reload failed: " + rd.error);
    ChunkedMap &reloaded = *rd.map;
    require(countDuplicateGroundIssues(reloaded, store) == 0u,
            "Reloaded dark wooden floor must produce 0 DuplicateGroundItem issues");

    // 3a. Reloaded void border must NOT block adjacent earth auto-bordering.
    {
      Domain::History::HistoryManager relHist;
      require(applyWithOp(
                  reloaded, relHist,
                  makeIntent(earth, Autoborder::PlacementMode::Draw, {{20, 18, 7}})) ==
                  Autoborder::PlannedMutationResult::Applied,
              "Painting earth north of reloaded void border failed");
      const auto *earthTile = reloaded.getTile({20, 18, 7});
      require(earthTile && earthTile->hasGround() &&
                  earthTile->getGround()->getServerId() != 101u &&
                  GroundBrush::resolveBorderBaseGroundId(registry, earthTile->getGround()) == 101u,
              "Reloaded void border at (20,19) must act as void so earth at (20,18) gets its border");
      require(!relHist.undo(&reloaded, &store).empty(), "Undo earth placement failed");
    }

    // 3b. Erasing dark wooden floor after reload must clean & prune all 8 ground_ borders + Undo/Redo.
    {
      Domain::History::HistoryManager relHist;
      require(applyWithOp(
                  reloaded, relHist,
                  makeIntent(darkWood, Autoborder::PlacementMode::Erase, {{20, 20, 7}})) ==
                  Autoborder::PlannedMutationResult::Applied,
              "Erasing reloaded dark wooden floor failed");
      for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
          require(reloaded.getTile({20 + dx, 20 + dy, 7}) == nullptr,
                  "Erasing reloaded dark wooden floor must remove & prune every void border tile");
        }
      }
      require(!relHist.undo(&reloaded, &store).empty(), "Undo dark wooden erase failed");
      require(reloaded.getTile({20, 20, 7}) &&
                  reloaded.getTile({20, 20, 7})->getGround()->getServerId() == 3139u &&
                  reloaded.getTile({20, 19, 7}) &&
                  reloaded.getTile({20, 19, 7})->hasGround(),
              "Undo must restore dark wooden floor and all void borders in ground_");
      require(!relHist.redo(&reloaded, &store).empty(), "Redo dark wooden erase failed");
      require(reloaded.getTile({20, 19, 7}) == nullptr,
              "Redo must remove void borders again");
      require(!relHist.undo(&reloaded, &store).empty(), "Restore for Eraser test failed");
    }

    // 3c. MapBorderizeService::borderizeMap heals a wrong-edge void border in ground_.
    {
      const uint32_t expectedNorthId = reloaded.getTile({20, 19, 7})->getGround()->getServerId();
      const uint16_t wrongId = (expectedNorthId == 3145u) ? uint16_t{3146} : uint16_t{3145};
      auto *northTile = reloaded.getTile({20, 19, 7});
      northTile->getGround()->setServerId(wrongId);
      northTile->getGround()->setType(store.getItemTypeByServerId(wrongId));
      Domain::History::HistoryManager bHist;
      const size_t mutated = MapBorderizeService::borderizeMap(
          reloaded, bHist, registry, &clientData, &brushSettings);
      require(mutated >= 1u &&
                  reloaded.getTile({20, 19, 7})->getGround()->getServerId() == expectedNorthId,
              "borderizeMap must re-borderize standalone void border stored in ground_");
    }

    // 3d. EraserBrush superUndraw on (20,20,7) cleans & prunes orphaned 3140..3151 ring.
    {
      EraserBrush eraser;
      eraser.setBrushRegistry(&registry);
      eraser.setSettingsService(&brushSettings);
      Domain::History::HistoryManager eHist;
      require(applyWithOp(
                  reloaded, eHist,
                  makeIntent(&eraser, Autoborder::PlacementMode::Erase, {{20, 20, 7}})) ==
                  Autoborder::PlannedMutationResult::Applied,
              "Eraser superUndraw on dark wooden floor failed");
      for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
          require(reloaded.getTile({20 + dx, 20 + dy, 7}) == nullptr,
                  "Eraser superUndraw must clean & prune orphaned void border tiles in ground_");
        }
      }
    }
  }

  // 4. Option A full round-trip: 7.60 earth <optional id="2"/> (371..382) +
  //    MapLoadingService::loadMapWithExistingClientData flag reconstruction.
  {
    OptionalBorderBrush optBrush;
    optBrush.setBrushRegistry(&registry);

    ChunkedMap map;
    map.createNew(64, 64, 760);
    Domain::History::HistoryManager history;

    require(applyWithOp(
                map, history,
                makeIntent(earth, Autoborder::PlacementMode::Draw, {{40, 40, 7}})) ==
                Autoborder::PlannedMutationResult::Applied,
            "Painting earth for optional border test failed");
    require(applyWithOp(
                map, history,
                makeIntent(&optBrush, Autoborder::PlacementMode::Draw, {{40, 39, 7}})) ==
                Autoborder::PlannedMutationResult::Applied,
            "Painting earth optional border on void tile failed");

    const auto *optTile = map.getTile({40, 39, 7});
    require(optTile && optTile->hasOptionalBorder() && optTile->hasGround() &&
                optTile->getItemCount() == 0,
            "Option A: 7.60 earth optional border must live in ground_ with items_==[]");
    const uint32_t optSid = optTile->getGround()->getServerId();
    require(optSid >= 371u && optSid <= 382u,
            "Expected 7.60 earth optional border ID in 371..382");
    require(countDuplicateGroundIssues(map, store) == 0u,
            "Option A: 7.60 earth optional border must produce 0 DuplicateGroundItem issues");

    // Save to OTBM and reload through unified MapLoadingService pipeline.
    const auto optPath = dir / "real760_optional_border_roundtrip.otbm";
    require(OtbmWriter::write(optPath, map, OtbmVersion::V2, &store).success,
            "OtbmWriter failed for optional border map");

    ClientVersionRegistry versionReg;
    ViewSettings viewSettings;
    AppLogic::MapLoadingService loader(versionReg, registry, tilesetService);
    auto plan = loader.prepareOtbmPlan(optPath, 0u, &clientData, false);
    require(plan.ok, "prepareOtbmPlan failed: " + plan.error);
    Core::ScopedOwner owner;
    AppLogic::MapLoadingResult loadRes;
    bool finished = false;
    AppLogic::OperationCoordinator coord;
    require(loader.startOtbmLoad(
                coord, owner.token(), nullptr, std::move(plan), &clientData,
                [&](AppLogic::MapLoadingResult r) {
                  loadRes = std::move(r);
                  finished = true;
                }),
            "startOtbmLoad failed");
    for (int i = 0; i < 3000 && coord.isRunning(); ++i) {
      coord.tick();
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    require(finished && !coord.isRunning() && loadRes.success && loadRes.map,
            "MapLoadingService reload failed: " + loadRes.error);
    ChunkedMap &reloaded = *loadRes.map;

    const auto *relOpt = reloaded.getTile({40, 39, 7});
    require(relOpt && relOpt->hasGround() &&
                relOpt->getGround()->getServerId() == optSid &&
                relOpt->getItemCount() == 0,
            "Reloaded optional border must live in ground_");
    require(relOpt->hasOptionalBorder(),
            "MapLoadingService::reconstructOptionalBorderFlags must detect optional border in tile->ground_");

    // Erasing OptionalBorderBrush removes 371..382 from ground_ and prunes empty tile.
    Domain::History::HistoryManager relHist;
    require(applyWithOp(
                reloaded, relHist,
                makeIntent(&optBrush, Autoborder::PlacementMode::Erase, {{40, 39, 7}})) ==
                Autoborder::PlannedMutationResult::Applied,
            "OptionalBorderBrush erase failed after reload");
    require(reloaded.getTile({40, 39, 7}) == nullptr,
            "OptionalBorderBrush erase must remove 371..382 from ground_ and prune tile");

    // Also verify orphan optional border (flag cleared & earth gone) can still be erased.
    require(!relHist.undo(&reloaded, &store).empty(), "Undo optional erase failed");
    reloaded.removeTile({40, 40, 7});
    reloaded.getTile({40, 39, 7})->setOptionalBorder(false);
    require(applyWithOp(
                reloaded, relHist,
                makeIntent(&optBrush, Autoborder::PlacementMode::Erase, {{40, 39, 7}})) ==
                Autoborder::PlannedMutationResult::Applied,
            "OptionalBorderBrush erase must clean orphan ground_ optional border");
    require(reloaded.getTile({40, 39, 7}) == nullptr,
            "Orphan ground_ optional border tile must be pruned after erase");
  }
}

} // namespace
