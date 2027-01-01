#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoodadPlacementPlanner.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Tile.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/TilesetService.h"
#include "Tests/TestEntry.h"
#include <iostream>
#include <stdexcept>
#include <cassert>
#include <algorithm>

namespace {
void require(bool condition, const std::string &msg) {
  if (!condition) {
    throw std::runtime_error(msg);
  }
}

bool containsPosition(const std::vector<MapEditor::Domain::Position> &positions,
                      const MapEditor::Domain::Position &position) {
  return std::find(positions.begin(), positions.end(), position) !=
         positions.end();
}
} // namespace

TME_TEST_MAIN(DoodadPlanningSmoke) {
  try {
    MapEditor::Brushes::BrushRegistry registry;
    MapEditor::Domain::ChunkedMap map;
    map.createNew(32, 32, 1098);

    MapEditor::Services::BrushSettingsService settings;
    settings.setStandardSize(0);

    // Create a custom DoodadBrush manually
    auto brushPtr = std::make_unique<MapEditor::Brushes::DoodadBrush>(
        "plan_test_brush", 100, registry, false);
    
    // Add a single alternative with one composite of 2 tiles and a zero-chance single item
    MapEditor::Brushes::DoodadAlternative alt;
    
    // Composite: tile (0,0,0) and tile (1,0,0)
    MapEditor::Brushes::CompositeItem composite;
    composite.chance = 10;
    
    MapEditor::Brushes::CompositeItem::TileOffset offset1{.dx = 0, .dy = 0, .dz = 0};
    offset1.items.push_back({.itemId = 100, .chance = 10});
    composite.tiles.push_back(offset1);

    MapEditor::Brushes::CompositeItem::TileOffset offset2{.dx = 1, .dy = 0, .dz = 0};
    offset2.items.push_back({.itemId = 101, .chance = 10});
    composite.tiles.push_back(offset2);
    
    alt.addComposite(composite);

    // Single item with 0 chance
    alt.addSingleItem({.itemId = 200, .chance = 0});

    brushPtr->addAlternative(std::move(alt));
    auto &brush = *brushPtr;
    registry.addBrush(std::move(brushPtr));

    const MapEditor::Domain::Position center{10, 10, 7};
    const uint32_t seed = 9999;

    // 1. Verify stable raw footprint & zero-chance is not placed
    {
      auto rawStamp = MapEditor::Brushes::DoodadPlacementPlanner::generateRawStamp(brush, &settings, 0, seed);
      require(!rawStamp.empty(), "generateRawStamp returned empty layout");
      
      // Should have composite items (itemIds 100 and 101), should NEVER have itemId 200 (since chance is 0)
      for (const auto &tile : rawStamp) {
        for (const auto &item : tile.items) {
          require(item.itemId != 200, "zero chance item was placed!");
        }
      }
    }

    // 2. Verify Phase 2 map projection filters composite tiles independently
    {
      // Non-blocking doodad requires ground on target tiles (void is blocking).
      map.getOrCreateTile({10, 10, 7})->setGround(std::make_unique<MapEditor::Domain::Item>(1));
      map.getOrCreateTile({11, 10, 7})->setGround(std::make_unique<MapEditor::Domain::Item>(1));

      // Placed at center on valid ground: both tiles should succeed
      auto planEmpty = brush.buildPlacementPlan(center, &settings, 0, &map, false, seed);
      require(planEmpty.layout.size() == 2, "ground map layout should have 2 tiles");
      require(planEmpty.skipped.empty(), "ground map plan should have no skips");

      // Void tiles are skipped as BlockingTile when onBlocking=false && forcePlace=false
      const MapEditor::Domain::Position voidCenter{20, 20, 7};
      auto planVoid = brush.buildPlacementPlan(voidCenter, &settings, 0, &map, false, seed);
      require(planVoid.layout.empty(), "void tiles must be skipped when onBlocking=false");
      require(planVoid.skipped.size() == 2 &&
                  planVoid.skipped[0].reason == MapEditor::Brushes::DoodadBrush::PlacementSkipReason::BlockingTile,
              "void skip must report BlockingTile");

      // forcePlace=true bypasses void/blocking check
      auto planForceVoid = brush.buildPlacementPlan(voidCenter, &settings, 0, &map, true, seed);
      require(planForceVoid.layout.size() == 2, "forcePlace=true must place on void tiles");

      // Blocking item on 1 tile rejects the ENTIRE composite atomically unless forcePlace=true
      MapEditor::Domain::ItemType blockingType;
      blockingType.server_id = 500;
      blockingType.client_id = 500;
      blockingType.flags = MapEditor::Domain::ItemFlag::Unpassable;
      auto blockingItem = std::make_unique<MapEditor::Domain::Item>(500);
      blockingItem->setType(&blockingType);
      map.getTile({10, 10, 7})->addItem(std::move(blockingItem));
      auto planBlocked = brush.buildPlacementPlan(center, &settings, 0, &map, false, seed);
      require(planBlocked.layout.empty() && planBlocked.skipped.size() == 2 &&
                  planBlocked.skipped[0].reason == MapEditor::Brushes::DoodadBrush::PlacementSkipReason::BlockingTile &&
                  planBlocked.skipped[1].reason == MapEditor::Brushes::DoodadBrush::PlacementSkipReason::BlockingTile,
              "unpassable item on one composite tile must reject entire composite atomically");
      auto planForceBlocked = brush.buildPlacementPlan(center, &settings, 0, &map, true, seed);
      require(planForceBlocked.layout.size() == 2, "forcePlace=true must bypass unpassable blocking item");
      map.getTile({10, 10, 7})->clearItems();

      // Place a duplicate own item at (11, 10, 7) (which is center + relative x=1)
      auto *dupTile = map.getOrCreateTile({11, 10, 7});
      auto dupItem = std::make_unique<MapEditor::Domain::Item>(101);
      dupItem->setOwnerBrushId(registry.getBrushId(&brush));
      dupTile->addItem(std::move(dupItem));

      // Atomic composite: duplicate on one tile rejects the entire composite
      auto planDup = brush.buildPlacementPlan(center, &settings, 0, &map, false, seed);
      require(planDup.layout.empty(),
              "duplicate tile must reject entire composite atomically, remaining size: " +
                  std::to_string(planDup.layout.size()));
      require(planDup.skipped.size() == 2,
              "atomic composite duplicate skip must report both tiles");
      require(planDup.skipped[0].reason == MapEditor::Brushes::DoodadBrush::PlacementSkipReason::DuplicateOwnItem &&
                  planDup.skipped[1].reason == MapEditor::Brushes::DoodadBrush::PlacementSkipReason::DuplicateOwnItem,
              "incorrect skip reason on atomic duplicate rejection");

      // forcePlace=true bypasses on_duplicate check
      auto planForceDup = brush.buildPlacementPlan(center, &settings, 0, &map, true, seed);
      require(planForceDup.layout.size() == 2, "forcePlace=true must bypass duplicate own-item skip");
    }

    // 3. Verify erasing uses the unfiltered raw stamp footprint
    {
      auto erasePlan = brush.buildErasePlan(center, &settings, 0, &map, false, seed, {});
      require(erasePlan.positions.size() == 2, "erase plan should include both stamp positions");
      require(containsPosition(erasePlan.positions, {10, 10, 7}), "missing center from erase plan");
      require(containsPosition(erasePlan.positions, {11, 10, 7}), "missing offset position from erase plan");
    }

    // 4. Single-alt variant ordering: positive chance first (0), zero chance reachable (1)
    {
      auto var0 = brush.buildPlacementPlan(center, &settings, 0, &map, true, seed);
      require(var0.layout.size() == 2 && var0.layout[0].items.front().itemId == 100,
              "preferredVariation=0 must select positive-chance composite, not chance=0 item");
      auto var1 = brush.buildPlacementPlan(center, &settings, 1, &map, true, seed);
      require(var1.layout.size() == 1 && var1.layout[0].items.front().itemId == 200,
              "preferredVariation=1 must reach chance=0 item for Z/X cycling");
    }

    // 5. Composite dz OutOfBounds clamping (z < 0 and z > 15)
    {
      auto dzBrushPtr = std::make_unique<MapEditor::Brushes::DoodadBrush>(
          "dz_oob_brush", 300, registry, false);
      dzBrushPtr->setOnBlocking(true);
      MapEditor::Brushes::DoodadAlternative dzAlt;
      MapEditor::Brushes::CompositeItem dzComp;
      dzComp.chance = 10;
      MapEditor::Brushes::CompositeItem::TileOffset up{.dx = 0, .dy = 0, .dz = -1};
      up.items.push_back({.itemId = 300, .chance = 10});
      dzComp.tiles.push_back(up);
      MapEditor::Brushes::CompositeItem::TileOffset down{.dx = 1, .dy = 0, .dz = 1};
      down.items.push_back({.itemId = 301, .chance = 10});
      dzComp.tiles.push_back(down);
      dzAlt.addComposite(dzComp);
      dzBrushPtr->addAlternative(std::move(dzAlt));
      auto &dzBrush = *dzBrushPtr;
      registry.addBrush(std::move(dzBrushPtr));

      auto planTop = dzBrush.buildPlacementPlan({10, 10, 0}, &settings, 0, &map, false, 1u);
      require(planTop.layout.empty() && planTop.skipped.size() == 2 &&
                  planTop.skipped[0].reason == MapEditor::Brushes::DoodadBrush::PlacementSkipReason::OutOfBounds &&
                  planTop.skipped[1].reason == MapEditor::Brushes::DoodadBrush::PlacementSkipReason::OutOfBounds,
              "dz=-1 at z=0 must reject entire composite atomically with OutOfBounds");

      auto planTopForce = dzBrush.buildPlacementPlan({10, 10, 0}, &settings, 0, &map, true, 1u);
      require(planTopForce.layout.empty() && planTopForce.skipped.size() == 2,
              "forcePlace=true must NOT bypass OutOfBounds on composite");

      auto planBot = dzBrush.buildPlacementPlan({10, 10, 15}, &settings, 0, &map, false, 1u);
      require(planBot.layout.empty() && planBot.skipped.size() == 2 &&
                  planBot.skipped[0].reason == MapEditor::Brushes::DoodadBrush::PlacementSkipReason::OutOfBounds &&
                  planBot.skipped[1].reason == MapEditor::Brushes::DoodadBrush::PlacementSkipReason::OutOfBounds,
              "dz=+1 at z=15 must reject entire composite atomically with OutOfBounds");
    }

    // 6. Non-mutating custom thickness modifier in scatter mode
    {
      auto thickPtr = std::make_unique<MapEditor::Brushes::DoodadBrush>(
          "thick_test", 400, registry, false);
      thickPtr->setOnBlocking(true);
      thickPtr->setThickness(0.0f);
      MapEditor::Brushes::DoodadAlternative tAlt;
      tAlt.addSingleItem({.itemId = 400, .chance = 10});
      thickPtr->addAlternative(std::move(tAlt));
      auto &thickBrush = *thickPtr;
      registry.addBrush(std::move(thickPtr));

      MapEditor::Services::BrushSettingsService scatterSettings;
      scatterSettings.setExactBrushSize(true);
      scatterSettings.setBrushSizeX(5);
      scatterSettings.setBrushSizeY(5);
      scatterSettings.setUseCustomThickness(false);
      const auto defaultStamp = MapEditor::Brushes::DoodadPlacementPlanner::generateRawStamp(
          thickBrush, &scatterSettings, 0, 42u);
      require(defaultStamp.size() == 1, "omitted thickness=0 must place exactly 1 object in scatter mode");

      scatterSettings.setUseCustomThickness(true);
      scatterSettings.setCustomThicknessMod(0.8f);
      const auto customStamp = MapEditor::Brushes::DoodadPlacementPlanner::generateRawStamp(
          thickBrush, &scatterSettings, 0, 42u);
      require(customStamp.size() > 1, "custom thickness mod must increase scatter count");
      require(thickBrush.getThickness() == 0.0f,
              "custom thickness mod must NOT mutate DoodadBrush::thickness_");
    }

    std::cout << "DoodadPlanningSmoke passed\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "DoodadPlanningSmoke failed: " << e.what() << "\n";
    return 1;
  }
}
