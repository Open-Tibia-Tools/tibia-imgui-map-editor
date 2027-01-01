#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Core/KeyCodes.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushController.h"
#include "Tests/ContextMenuBrushCandidatesTests.h"
#include "Tests/ContextMenuVisualIconTests.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Controllers/HotkeyController.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include "Domain/History/HistoryManager.h"
#include "UI/Windows/IngameBoxWindow.h"
#include "Tests/TestEntry.h"
#include <iostream>
#include <stdexcept>
#include <cassert>

namespace {
void require(bool condition, const std::string &msg) {
  if (!condition) {
    throw std::runtime_error(msg);
  }
}

std::unique_ptr<MapEditor::Domain::Item>
makeOwnedItem(MapEditor::Brushes::BrushRegistry &registry,
              const MapEditor::Brushes::IBrush &brush, uint16_t itemId) {
  auto item = std::make_unique<MapEditor::Domain::Item>(itemId);
  item->setOwnerBrushId(registry.getBrushId(&brush));
  return item;
}
} // namespace

TME_TEST_MAIN(DoodadContextSmoke) {
  try {
    MapEditor::Brushes::BrushRegistry registry;
    MapEditor::Domain::ChunkedMap map;
    map.createNew(32, 32, 1098);

    // 1. Verify variation mapping: single-alt exposes all variants, multi-alt exposes alternatives
    {
      MapEditor::Brushes::DoodadBrush brush("var_test", 100, registry, false);
      require(brush.getMaxVariation() == 0, "initial variation max should be 0");
      require(brush.getAlternativeCount() == 0, "initial alternative count should be 0");

      MapEditor::Brushes::DoodadAlternative alt1;
      alt1.addSingleItem({.itemId = 100, .chance = 10});
      alt1.addSingleItem({.itemId = 101, .chance = 10});
      brush.addAlternative(std::move(alt1));

      require(brush.getAlternativeCount() == 1, "alternative count after 1 alt should be 1");
      require(brush.getMaxVariation() == 2, "max variation after 1 alt with 2 singles should be 2");

      MapEditor::Brushes::DoodadAlternative alt2;
      alt2.addSingleItem({.itemId = 200, .chance = 10});
      brush.addAlternative(std::move(alt2));

      require(brush.getAlternativeCount() == 2, "alternative count after 2 alts should be 2");
      require(brush.getMaxVariation() == 3, "max variation after 2 alts (2+1 items) should flatten to 3");
      const auto v0 = brush.buildVariantLayout(0);
      const auto v1 = brush.buildVariantLayout(1);
      const auto v2 = brush.buildVariantLayout(2);
      require(!v0.empty() && v0[0].items.front().itemId == 100 &&
                  !v1.empty() && v1[0].items.front().itemId == 101 &&
                  !v2.empty() && v2[0].items.front().itemId == 200,
              "flattened multi-alt buildVariantLayout must return 100, 101, 200");
    }

    // 2. Setup Context-picking test
    auto grassTuftsPtr = std::make_unique<MapEditor::Brushes::DoodadBrush>("grass tufts", 400, registry, false);
    MapEditor::Brushes::DoodadAlternative alt;
    alt.addSingleItem({.itemId = 400, .chance = 10});
    grassTuftsPtr->addAlternative(std::move(alt));
    auto bookcasePtr = std::make_unique<MapEditor::Brushes::TableBrush>("bookcase", 500, registry);
    auto redCarpetPtr = std::make_unique<MapEditor::Brushes::CarpetBrush>("red carpet", 600, registry);

    auto &grassTufts = *grassTuftsPtr;
    auto &bookcase = *bookcasePtr;
    auto &redCarpet = *redCarpetPtr;

    registry.addBrush(std::move(grassTuftsPtr));
    registry.addBrush(std::move(bookcasePtr));
    registry.addBrush(std::move(redCarpetPtr));

    MapEditor::Services::BrushSettingsService settings;
    MapEditor::Domain::History::HistoryManager history;
    MapEditor::Brushes::BrushController controller;
    controller.initialize(&map, &history, nullptr);
    controller.setBrushRegistry(&registry);
    controller.setBrushSettingsService(&settings);

    // Table context selection
    bookcase.setCollection();
    bookcase.flagAsVisible();
    auto *tableTile = map.getOrCreateTile({24, 20, 7});
    tableTile->addItemDirect(makeOwnedItem(registry, bookcase, 500));
    const auto tableSelection = controller.resolveBrushFromTile(*tableTile, MapEditor::Brushes::BrushPickMode::Table);
    require(tableSelection.has_value() && tableSelection->brush == &bookcase,
            "table context selection did not resolve owned table brush");

    // Carpet context selection
    redCarpet.setCollection();
    redCarpet.flagAsVisible();
    auto *carpetTile = map.getOrCreateTile({25, 20, 7});
    carpetTile->addItemDirect(makeOwnedItem(registry, redCarpet, 600));
    const auto carpetSelection = controller.resolveBrushFromTile(*carpetTile, MapEditor::Brushes::BrushPickMode::Carpet);
    require(carpetSelection.has_value() && carpetSelection->brush == &redCarpet,
            "carpet context selection did not resolve owned carpet brush");

    // Doodad collection context selection
    grassTufts.setCollection();
    grassTufts.flagAsVisible();
    auto *doodadCollectionTile = map.getOrCreateTile({26, 20, 7});
    doodadCollectionTile->addItemDirect(makeOwnedItem(registry, grassTufts, 400));
    const auto doodadCollectionSelection = controller.resolveBrushFromTile(*doodadCollectionTile, MapEditor::Brushes::BrushPickMode::Collection);
    require(doodadCollectionSelection.has_value() && doodadCollectionSelection->brush == &grassTufts,
            "collection context selection did not resolve doodad brush");

    // Duplicate protection verification
    const MapEditor::Domain::Position dupPos{1, 1, 7};
    auto *gTile = map.getOrCreateTile(dupPos);
    gTile->setGround(std::make_unique<MapEditor::Domain::Item>(100));
    ::TestHarness::setTestBrush(controller, &grassTufts);
    require(controller.applyBrush(dupPos), "first doodad placement failed");
    const auto *dupTile1 = map.getTile(dupPos);
    require(dupTile1 != nullptr && dupTile1->getItemCount() == 1, "first doodad placement item count mismatch");

    // Second apply on same tile should be ignored (duplicate own item protection)
    require(!controller.applyBrush(dupPos), "second doodad placement should have been skipped");
    const auto *dupTile2 = map.getTile(dupPos);
    require(dupTile2 != nullptr && dupTile2->getItemCount() == 1, "doodad was duplicated or modified on existing tile");

    // 3. Verify doodadBrushEraseLike (false erases any doodad; true erases matching only)
    auto otherDoodadPtr = std::make_unique<MapEditor::Brushes::DoodadBrush>("other_doodad", 401, registry, false);
    MapEditor::Brushes::DoodadAlternative otherAlt;
    otherAlt.addSingleItem({.itemId = 401, .chance = 10});
    otherDoodadPtr->addAlternative(std::move(otherAlt));
    auto &otherDoodad = *otherDoodadPtr;
    registry.addBrush(std::move(otherDoodadPtr));

    const MapEditor::Domain::Position erasePos{2, 2, 7};
    auto *eTile = map.getOrCreateTile(erasePos);
    eTile->setGround(std::make_unique<MapEditor::Domain::Item>(100));
    eTile->addItem(makeOwnedItem(registry, grassTufts, 400));
    eTile->addItem(makeOwnedItem(registry, otherDoodad, 401));

    require(settings.getDoodadBrushEraseLike(),
            "doodadBrushEraseLike must default to true");
    settings.setDoodadBrushEraseLike(true);
    ::TestHarness::setTestBrush(controller, &grassTufts);
    require(controller.eraseBrush(erasePos), "matching-only erase should remove grassTufts");
    require(eTile->getItemCount() == 1 && eTile->getItem(0)->getServerId() == 401,
            "doodadBrushEraseLike=true must preserve other doodad");

    eTile->addItem(makeOwnedItem(registry, grassTufts, 400));
    settings.setDoodadBrushEraseLike(false);
    require(controller.eraseBrush(erasePos), "erase-all doodads should erase both");
    require(eTile->getItemCount() == 0,
            "doodadBrushEraseLike=false must erase all doodad brush items");

    // 4. Verify randomizeDoodads keeps vs regenerates preview seed across stamps
    MapEditor::Services::Preview::BrushPreviewFactory previewFactory;
    MapEditor::Services::Preview::PreviewService previewService;
    controller.setPreviewFactory(&previewFactory);
    controller.setPreviewService(&previewService);
    ::TestHarness::setTestBrush(controller, &grassTufts);

    const MapEditor::Domain::Position seedPos1{5, 5, 7};
    const MapEditor::Domain::Position seedPos2{6, 5, 7};
    map.getOrCreateTile(seedPos1)->setGround(std::make_unique<MapEditor::Domain::Item>(100));
    map.getOrCreateTile(seedPos2)->setGround(std::make_unique<MapEditor::Domain::Item>(100));
    previewService.updateCursor(seedPos1);
    const auto seedBefore = previewService.getCurrentSeed();
    require(seedBefore.has_value(), "preview seed should exist before stamp");

    settings.setRandomizeDoodads(false);
    require(controller.applyBrush(seedPos1), "stamp with randomizeDoodads=false failed");
    require(previewService.getCurrentSeed() == seedBefore,
            "randomizeDoodads=false must keep preview seed stable after stamp");

    settings.setRandomizeDoodads(true);
    require(controller.applyBrush(seedPos2), "stamp with randomizeDoodads=true failed");
    const auto seedAfterRandomize = previewService.getCurrentSeed();
    require(seedAfterRandomize != seedBefore,
            "randomizeDoodads=true must regenerate preview seed after stamp");
    controller.cycleBrushVariation(-1);
    require(previewService.getCurrentSeed() == seedBefore,
            "pressing Z after randomizeDoodads stamp must restore placed variant seed");
    require(controller.eraseBrush(seedPos2), "erase after randomizeDoodads stamp failed");
    require(previewService.getCurrentSeed() == seedBefore,
            "erasing doodad with randomizeDoodads=true must not scramble preview seed");

    // 5. Verify 1x1 Z wrap preserves entries[0] (DoodadSeedHistory::prepend)
    {
      auto wrapPtr = std::make_unique<MapEditor::Brushes::DoodadBrush>("wrap_4", 10, registry, false);
      wrapPtr->setOnBlocking(true);
      wrapPtr->setOnDuplicate(true);
      MapEditor::Brushes::DoodadAlternative wAlt;
      for (uint32_t id : {10u, 11u, 12u, 13u}) wAlt.addSingleItem({.itemId = id, .chance = 10});
      wrapPtr->addAlternative(std::move(wAlt));
      auto *wrapBrush = wrapPtr.get();
      registry.addBrush(std::move(wrapPtr));

      settings.setStandardSize(0);
      settings.setRandomizeDoodads(true);
      ::TestHarness::setTestBrush(controller, wrapBrush);
      previewService.updateCursor({8, 8, 7});
      const auto initSeed = previewService.getCurrentSeed();
      require(controller.applyBrush({8, 8, 7}), "wrap_4 randomize stamp failed");
      const auto placedSeed = previewService.getCurrentSeed();
      const auto placedVar = wrapBrush->getVariation();
      controller.cycleBrushVariation(-1); // back to {1337, 0}
      require(previewService.getCurrentSeed() == initSeed && wrapBrush->getVariation() == 0u,
              "Z must return to {1337, 0}");
      controller.cycleBrushVariation(-1); // wrap-prepend {1337, 3}
      require(wrapBrush->getVariation() == 3u, "Z wrap from 0 must yield variant 3");
      controller.cycleBrushVariation(1); // X must restore original {1337, 0}
      require(wrapBrush->getVariation() == 0u && previewService.getCurrentSeed() == initSeed,
              "X after Z wrap must NOT lose original variant 0");
      controller.cycleBrushVariation(1); // X must restore {nonce2, placedVar}
      require(wrapBrush->getVariation() == placedVar &&
                  previewService.getCurrentSeed() == placedSeed,
              "second X after Z wrap must return to randomized stamp entry");

      // Trace 2: Shift+X -> X -> X -> Z wrap -> X must not skip variant 1
      auto wrap2Ptr = std::make_unique<MapEditor::Brushes::DoodadBrush>("wrap_shift", 20, registry, false);
      MapEditor::Brushes::DoodadAlternative w2Alt;
      for (uint32_t id : {20u, 21u, 22u, 23u}) w2Alt.addSingleItem({.itemId = id, .chance = 10});
      wrap2Ptr->addAlternative(std::move(w2Alt));
      auto *wrap2Brush = wrap2Ptr.get();
      registry.addBrush(std::move(wrap2Ptr));
      settings.setRandomizeDoodads(false);
      ::TestHarness::setTestBrush(controller, wrap2Brush);
      controller.cycleDoodadVariantInPlace(1); // 0 -> 1
      controller.cycleBrushVariation(1);       // push 2
      controller.cycleBrushVariation(1);       // push 3
      controller.cycleBrushVariation(-1);      // 2
      controller.cycleBrushVariation(-1);      // 1 (cursor=0)
      controller.cycleBrushVariation(-1);      // wrap-prepend 0
      require(wrap2Brush->getVariation() == 0u, "second Z wrap must yield 0");
      controller.cycleBrushVariation(1);       // must return to 1 (not skip to 2)
      require(wrap2Brush->getVariation() == 1u, "X after wrap must return to variant 1");
    }

    // 6. Multi-alt doodad with chance="0" in scatter mode (knight statue parity) + HotkeyController routing
    {
      auto ksPtr = std::make_unique<MapEditor::Brushes::DoodadBrush>("knight_statue_test", 1442, registry, true);
      ksPtr->setOnBlocking(true);
      ksPtr->setOnDuplicate(true);
      ksPtr->setThicknessRatio(100, 100);
      MapEditor::Brushes::DoodadAlternative a0, a1, a2, a3;
      a0.addSingleItem({.itemId = 1442, .chance = 10});
      a0.addSingleItem({.itemId = 1443, .chance = 0});
      a1.addSingleItem({.itemId = 1478, .chance = 10});
      a2.addSingleItem({.itemId = 1477, .chance = 10});
      a3.addSingleItem({.itemId = 1476, .chance = 10});
      ksPtr->addAlternative(std::move(a0));
      ksPtr->addAlternative(std::move(a1));
      ksPtr->addAlternative(std::move(a2));
      ksPtr->addAlternative(std::move(a3));
      auto *ksBrush = ksPtr.get();
      registry.addBrush(std::move(ksPtr));

      require(ksBrush->getScatterVariantCount() == 5,
              "multi-alt brush with chance=0 must expose 4 alts + 1 locked zero-chance slot");

      settings.setExactBrushSize(true);
      settings.setBrushSizeAxes(3, 3);
      ::TestHarness::setTestBrush(controller, ksBrush);
      previewService.updateCursor({15, 15, 7});
      previewService.prepare();
      const auto ksSeed = previewService.getCurrentSeed();
      const auto ksTiles0 = previewService.getPreviewTiles();
      const std::vector<uint32_t> expectedIds{1442, 1478, 1477, 1476, 1443};
      for (size_t step = 0; step < expectedIds.size(); ++step) {
        previewService.prepare();
        const auto &curTiles = previewService.getPreviewTiles();
        require(previewService.getCurrentSeed() == ksSeed && curTiles.size() == ksTiles0.size(),
                "scatter Shift+X must preserve seed and tile count on multi-alt doodad");
        for (size_t i = 0; i < curTiles.size(); ++i) {
          require(curTiles[i].relativePosition == ksTiles0[i].relativePosition &&
                      !curTiles[i].items.empty() && curTiles[i].items[0].itemId == expectedIds[step],
                  "multi-alt scatter Shift+X must lock expected item (incl. chance=0 1443) in place");
        }
        controller.cycleDoodadVariantInPlace(1);
      }
      require(ksBrush->getVariation() == 0u, "5th Shift+X must wrap back to 0");

      auto hkRegistry = MapEditor::Services::HotkeyRegistry::createDefaults();
      MapEditor::Services::ViewSettings viewSettings;
      viewSettings.show_zones = false;
      MapEditor::UI::IngameBoxWindow ingameBox;
      MapEditor::AppLogic::MapTabManager tabManager;
      { auto m = std::make_unique<MapEditor::Domain::ChunkedMap>(); m->createNew(32, 32, 1098); tabManager.openMap(std::move(m)); }
      MapEditor::AppLogic::CanvasModeCoordinator modeCoord(controller);
      MapEditor::AppLogic::HotkeyController hkCtrl(hkRegistry, viewSettings, nullptr, ingameBox, tabManager);
      hkCtrl.setBrushController(&controller);
      hkCtrl.setModeCoordinator(&modeCoord);

      // Doodad active + empty selection: Shift+X / Shift+Z cycle in place without toggling SHOW_ZONES
      using MapEditor::Core::KeyCode;
      using MapEditor::Core::KeyMod;
      hkCtrl.processKey(KeyCode::X, KeyMod::Shift, true);
      require(ksBrush->getVariation() == 1u && !viewSettings.show_zones &&
                  previewService.getCurrentSeed() == ksSeed,
              "processKey(Shift+X) on doodad must cycle in place without toggling SHOW_ZONES");
      hkCtrl.processKey(KeyCode::Z, KeyMod::Shift, true);
      require(ksBrush->getVariation() == 0u && !viewSettings.show_zones &&
                  previewService.getCurrentSeed() == ksSeed,
              "processKey(Shift+Z) on doodad must cycle back without toggling SHOW_ZONES");

      // Ctrl+Space must not fall through to plain Space (toggleSelectionTool)
      hkCtrl.processKey(KeyCode::Space, KeyMod::Control, true);
      require(controller.getCurrentBrush() == ksBrush,
              "processKey(Ctrl+Space) must NOT fall through to Space / clear active brush");

      // Active DoodadBrush + non-empty selection: Shift+Z still cycles doodad in place
      auto *session = tabManager.getActiveSession();
      session->getMap()->getOrCreateTile({2, 2, 7})->setGround(std::make_unique<MapEditor::Domain::Item>(100));
      session->getSelectionService().selectTile(session->getMap(), {2, 2, 7});
      hkCtrl.processKey(KeyCode::Z, KeyMod::Shift, true);
      require(ksBrush->getVariation() == 4u && !viewSettings.show_zones &&
                  previewService.getCurrentSeed() == ksSeed,
              "processKey(Shift+Z) on active doodad with selection must cycle in place without toggling SHOW_ZONES");

      // Select mode + active selection: Shift+Z toggles SHOW_ZONES
      modeCoord.setBaseTool(MapEditor::Core::CanvasBaseTool::Select);
      hkCtrl.processKey(KeyCode::Z, KeyMod::Shift, true);
      require(viewSettings.show_zones,
              "processKey(Shift+Z) in Select mode with active selection must toggle SHOW_ZONES");

      // Select mode + empty selection: Shift+Z toggles SHOW_ZONES
      session->getSelectionService().clear();
      hkCtrl.processKey(KeyCode::Z, KeyMod::Shift, true);
      require(!viewSettings.show_zones,
              "processKey(Shift+Z) without doodad brush must toggle SHOW_ZONES");
    }

    ContextMenuCandidatesTest::runAll();
    ContextMenuVisualIconTests::runAll();

    std::cout << "DoodadContextSmoke passed\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "DoodadContextSmoke failed: " << e.what() << "\n";
    return 1;
  }
}
