#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoodadPlacementPlanner.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/IPreviewProvider.h"
#include "Services/Preview/PreviewService.h"
#include "Services/TilesetService.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <array>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace fs = std::filesystem;

namespace {

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

MapEditor::Brushes::IBrush *
findBrush(MapEditor::Brushes::BrushRegistry &registry, std::string_view name,
          MapEditor::Brushes::BrushType expectedType) {
  auto *brush = registry.getBrush(std::string(name));
  require(brush != nullptr, std::string(name).append(" brush missing"));
  require(brush->getType() == expectedType,
          std::string(name).append(" brush has unexpected type"));
  return brush;
}

bool hasPreviewTiles(MapEditor::Services::Preview::BrushPreviewFactory &factory,
                     const MapEditor::Brushes::IBrush *brush,
                     MapEditor::Services::BrushSettingsService &settings,
                     const MapEditor::Domain::ChunkedMap *map,
                     const MapEditor::Domain::Position &position) {
  auto provider = factory.createProvider(brush, &settings, map);
  require(provider != nullptr && provider->isActive(),
          "doodad preview provider was not created");
  provider->updateCursorPosition(position);
  provider->prepare();
  return !provider->getTiles().empty();
}

std::vector<MapEditor::Services::Preview::PreviewTileData>
buildProviderPreviewTiles(
    MapEditor::Services::Preview::BrushPreviewFactory &factory,
    const MapEditor::Brushes::IBrush *brush,
    MapEditor::Services::BrushSettingsService &settings,
    const MapEditor::Domain::ChunkedMap *map,
    const MapEditor::Domain::Position &position) {
  auto provider = factory.createProvider(brush, &settings, map);
  require(provider != nullptr && provider->isActive(),
          "doodad preview provider was not created");
  provider->updateCursorPosition(position);
  provider->prepare();
  return provider->getTiles();
}

template <typename TileT>
bool layoutsEqual(const std::vector<TileT> &lhs,
                  const std::vector<TileT> &rhs) {
  if (lhs.size() != rhs.size()) {
    return false;
  }

  for (size_t tileIndex = 0; tileIndex < lhs.size(); ++tileIndex) {
    if (lhs[tileIndex].relativePosition != rhs[tileIndex].relativePosition ||
        lhs[tileIndex].items.size() != rhs[tileIndex].items.size()) {
      return false;
    }

    for (size_t itemIndex = 0; itemIndex < lhs[tileIndex].items.size();
         ++itemIndex) {
      const auto &left = lhs[tileIndex].items[itemIndex];
      const auto &right = rhs[tileIndex].items[itemIndex];
      if (left.itemId != right.itemId || left.subtype != right.subtype) {
        return false;
      }
    }
  }

  return true;
}

template <typename TileT>
size_t countLayoutTiles(const std::vector<TileT> &layout) {
  size_t count = 0;
  for (const auto &tile : layout) {
    if (!tile.items.empty()) {
      ++count;
    }
  }
  return count;
}

bool containsPosition(const std::vector<MapEditor::Domain::Position> &positions,
                      const MapEditor::Domain::Position &position) {
  return std::find(positions.begin(), positions.end(), position) !=
         positions.end();
}

} // namespace

TME_TEST_MAIN(DoodadPreviewSmoke) {
  try {
    const fs::path sourceRoot = DOODAD_SMOKE_SOURCE_DIR;
    const fs::path dataPath = sourceRoot.parent_path() / "data" / "1098";
    require(fs::exists(dataPath / "materials.xml"),
            "data/1098/materials.xml is missing");

    MapEditor::Brushes::BrushRegistry registry;
    MapEditor::Services::TilesetService tilesetService(registry);
    require(tilesetService.loadMaterials(dataPath).ok, "materials load failed");

    auto *waterfall = findBrush(registry, "waterfall", MapEditor::Brushes::BrushType::Doodad);
    auto *doodadBrush =
        dynamic_cast<MapEditor::Brushes::DoodadBrush *>(waterfall);
    require(doodadBrush != nullptr, "waterfall brush cast failed");
    
    auto *grassTufts = findBrush(registry, "grass tufts", MapEditor::Brushes::BrushType::Doodad);
    auto *grassTuftsBrush =
        dynamic_cast<MapEditor::Brushes::DoodadBrush *>(grassTufts);
    require(grassTuftsBrush != nullptr, "grass tufts brush cast failed");

    MapEditor::Domain::ChunkedMap map;
    map.createNew(128, 128, 1098);

    MapEditor::Domain::History::HistoryManager history;
    MapEditor::Services::BrushSettingsService settings;
    settings.setExactBrushSize(true);
    settings.setBrushSizeX(4);
    settings.setBrushSizeY(4);

    MapEditor::Brushes::BrushController controller;
    controller.initialize(&map, &history, nullptr);
    controller.setBrushRegistry(&registry);
    controller.setBrushSettingsService(&settings);
    
    std::vector<MapEditor::Domain::Position> notifiedMutations;
    controller.setTilesMutatedCallback(
        [&notifiedMutations](const auto &positions) {
          notifiedMutations = positions;
        });

    MapEditor::Services::Preview::BrushPreviewFactory previewFactory;
    const MapEditor::Domain::Position position{40, 40, 7};

    // 1. Verify preview is active and visible
    require(hasPreviewTiles(previewFactory, waterfall, settings, &map, position),
            "empty doodad preview on empty map");

    // 2. Verify preview stability while moving cursor (seed/nonce stays stable)
    const MapEditor::Domain::Position seededPreviewPosition{62, 62, 7};
    const MapEditor::Domain::Position movedPreviewPosition{63, 62, 7};
    
    auto stableProvider = previewFactory.createProvider(grassTufts, &settings, &map);
    require(stableProvider != nullptr && stableProvider->isActive(),
            "stable doodad preview provider was not created");
            
    stableProvider->updateCursorPosition(seededPreviewPosition);
    stableProvider->prepare();
    const auto seedBeforeMove = stableProvider->getCurrentSeed();
    const auto firstTiles = stableProvider->getTiles();
    
    // Move the cursor to a different position
    stableProvider->updateCursorPosition(movedPreviewPosition);
    stableProvider->prepare();
    const auto seedAfterMove = stableProvider->getCurrentSeed();
    const auto secondTiles = stableProvider->getTiles();
    
    require(seedBeforeMove.has_value() && seedAfterMove.has_value(), "seeds missing");
    require(*seedBeforeMove == *seedAfterMove, "seed changed on cursor movement!");
    
    // Verify that the relative layouts are equal (meaning the chosen items did not change)
    require(layoutsEqual(firstTiles, secondTiles), "relative preview layout changed on cursor movement!");

    // 3. Verify density calculation (grass tufts has on_blocking="false", so provide ground)
    for (int dy = -6; dy <= 6; ++dy) {
      for (int dx = -6; dx <= 6; ++dx) {
        map.getOrCreateTile({60 + dx, 60 + dy, 7})
            ->setGround(std::make_unique<MapEditor::Domain::Item>(100));
      }
    }
    for (uint32_t seed = 1; seed <= 50; ++seed) {
      const auto densityLayout =
          grassTuftsBrush->buildPlacementLayout({60, 60, 7}, &settings,
                                                grassTuftsBrush->getVariation(),
                                                &map, false, seed);
      const auto tileCount = countLayoutTiles(densityLayout);
      require(tileCount > 0, "RME-style doodad density produced no objects");
      require(tileCount <= 8,
              "RME-style doodad density exceeded expected 25/100 range");
    }

    // 3b. Verify doodad preview stays visible on void tiles (marked invalid without Alt) while commit stays blocked
    {
      auto modProvider = previewFactory.createProvider(grassTufts, &settings, &map);
      require(modProvider != nullptr && modProvider->isActive(),
              "modifier preview provider missing");
      const MapEditor::Domain::Position voidPos{100, 100, 7};
      modProvider->updateCursorPosition(voidPos);
      modProvider->prepare();
      const auto &withoutAltTiles = modProvider->getTiles();
      require(countLayoutTiles(withoutAltTiles) > 0,
              "doodad preview must remain visible on void tiles without Alt");
      for (const auto &t : withoutAltTiles) {
        require(t.is_invalid,
                "blocked void doodad preview tiles without Alt must be marked is_invalid");
      }

      ::TestHarness::setTestBrush(controller, grassTufts);
      require(!controller.applyBrush(voidPos, 0),
              "non-blocking grass tufts commit on void without Alt must remain blocked");
      require(!map.getTile(voidPos),
              "blocked void tile must remain unplaced without Alt");

      modProvider->updateModifiers(MapEditor::Brushes::Modifiers::Alt);
      modProvider->prepare();
      const auto &withAltTiles = modProvider->getTiles();
      require(countLayoutTiles(withAltTiles) > 0,
              "updateModifiers(Alt) must keep preview visible on void tiles");
      for (const auto &t : withAltTiles) {
        require(!t.is_invalid,
                "updateModifiers(Alt) must clear is_invalid on void tiles");
      }
      require(controller.applyBrush(voidPos, MapEditor::Brushes::Modifiers::Alt),
              "grass tufts commit on void with Alt must succeed");
    }
    settings.setStandardSize(0);

    // 4. Verify controller painting and notification
    ::TestHarness::setTestBrush(controller, waterfall);
    notifiedMutations.clear();
    require(controller.applyBrush(position), "waterfall paint failed");
    require(containsPosition(notifiedMutations, position),
            "doodad paint did not notify affected tile mutation");

    // 5. Bug #4: FullTile ground (without Unpassable) must NOT block on_blocking="false" doodads
    {
      MapEditor::Domain::ItemType fullTileGround;
      fullTileGround.server_id = 4526;
      fullTileGround.client_id = 4526;
      fullTileGround.group = MapEditor::Domain::ItemGroup::Ground;
      fullTileGround.flags = MapEditor::Domain::ItemFlag::FullTile;

      MapEditor::Domain::ItemType unpassableWall;
      unpassableWall.server_id = 1025;
      unpassableWall.client_id = 1025;
      unpassableWall.flags = MapEditor::Domain::ItemFlag::Unpassable;

      MapEditor::Domain::ChunkedMap blockMap;
      blockMap.createNew(32, 32, 1098);
      for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
          auto g = std::make_unique<MapEditor::Domain::Item>(4526);
          g->setType(&fullTileGround);
          blockMap.getOrCreateTile({10 + dx, 10 + dy, 7})->setGround(std::move(g));
        }
      }
      settings.setStandardSize(0);
      auto grassPreview = previewFactory.createProvider(grassTufts, &settings, &blockMap);
      grassPreview->updateCursorPosition({10, 10, 7});
      grassPreview->prepare();
      require(!grassPreview->getTiles().empty(),
              "grass tufts preview must NOT be blocked by ItemFlag::FullTile ground");

      MapEditor::Domain::History::HistoryManager blockHist;
      MapEditor::Brushes::BrushController blockCtrl;
      blockCtrl.initialize(&blockMap, &blockHist, nullptr);
      blockCtrl.setBrushRegistry(&registry);
      blockCtrl.setBrushSettingsService(&settings);
      ::TestHarness::setTestBrush(blockCtrl, grassTufts);
      require(blockCtrl.applyBrush({10, 10, 7}, 0),
              "grass tufts must paint on FullTile ground without Alt");

      // Unpassable item blocks without Alt and succeeds with Alt
      auto blocker = std::make_unique<MapEditor::Domain::Item>(1025);
      blocker->setType(&unpassableWall);
      blockMap.getTile({12, 10, 7})->addItemDirect(std::move(blocker));
      require(!blockCtrl.applyBrush({12, 10, 7}, 0),
              "grass tufts must be blocked by ItemFlag::Unpassable without Alt");
      require(blockCtrl.applyBrush({12, 10, 7}, MapEditor::Brushes::Modifiers::Alt),
              "grass tufts must paint over Unpassable item with Alt");
    }

    // 6. Bug #5: Z/X variation cycling in scatter mode preserves exact previous/next seed & layout
    {
      MapEditor::Domain::ChunkedMap varMap;
      varMap.createNew(32, 32, 1098);
      for (int dy = -6; dy <= 6; ++dy) {
        for (int dx = -6; dx <= 6; ++dx) {
          varMap.getOrCreateTile({16 + dx, 16 + dy, 7})
              ->setGround(std::make_unique<MapEditor::Domain::Item>(100));
        }
      }
      settings.setExactBrushSize(true);
      settings.setBrushSizeX(4);
      settings.setBrushSizeY(4);
      MapEditor::Domain::History::HistoryManager varHist;
      MapEditor::Services::Preview::PreviewService varPreview;
      MapEditor::Brushes::BrushController varCtrl;
      varCtrl.initialize(&varMap, &varHist, nullptr);
      varCtrl.setBrushRegistry(&registry);
      varCtrl.setBrushSettingsService(&settings);
      varCtrl.setPreviewFactory(&previewFactory);
      varCtrl.setPreviewService(&varPreview);
      ::TestHarness::setTestBrush(varCtrl, grassTufts);
      varPreview.updateCursor({16, 16, 7});
      varPreview.prepare();

      const auto tiles0 = varPreview.getPreviewTiles();
      const auto seed0 = varPreview.getCurrentSeed();
      varCtrl.cycleBrushVariation(1); // 0 -> 1
      varPreview.prepare();
      const auto tiles1 = varPreview.getPreviewTiles();
      const auto seed1 = varPreview.getCurrentSeed();
      varCtrl.cycleBrushVariation(1); // 1 -> 2
      varPreview.prepare();
      (void)varPreview.getPreviewTiles();
      varCtrl.cycleBrushVariation(-1); // 2 -> 1
      varPreview.prepare();
      const auto tiles1Back = varPreview.getPreviewTiles();
      const auto seed1Back = varPreview.getCurrentSeed();
      varCtrl.cycleBrushVariation(-1); // 1 -> 0
      varPreview.prepare();
      const auto tiles0Back = varPreview.getPreviewTiles();
      const auto seed0Back = varPreview.getCurrentSeed();

      require(seed0.has_value() && seed1.has_value() && seed1Back == seed1 &&
                  seed0Back == seed0,
              "Z/X variation cycling must keep previewNonce_ stable and restore exact seeds");
      require(layoutsEqual(tiles1, tiles1Back) && layoutsEqual(tiles0, tiles0Back),
              "Z/X variation cycling must deterministically restore previous/next scatter layouts");

      // Randomize Doodads advances variation_ without changing previewNonce_ so Z returns to placed variant
      settings.setRandomizeDoodads(true);
      varCtrl.cycleBrushVariation(1); // 0 -> 1
      varCtrl.cycleBrushVariation(1); // 1 -> 2
      varPreview.prepare();
      const auto placedTiles = varPreview.getPreviewTiles();
      const auto placedSeed = varPreview.getCurrentSeed();
      require(varCtrl.applyBrush({16, 16, 7}),
              "randomize doodads placement on walkable ground failed");
      varPreview.prepare();
      const auto nextTiles = varPreview.getPreviewTiles();
      const auto nextSeed = varPreview.getCurrentSeed();
      require(nextSeed.has_value() && nextSeed != placedSeed,
              "randomize doodads must advance to a new variant seed after placement");

      varCtrl.cycleBrushVariation(-1); // back to placed (2)
      varPreview.prepare();
      require(varPreview.getCurrentSeed() == placedSeed &&
                  layoutsEqual(varPreview.getPreviewTiles(), placedTiles),
              "pressing Z after randomize-on-place must restore the EXACT placed variant");
      varCtrl.cycleBrushVariation(1); // forward to next (3)
      varPreview.prepare();
      require(varPreview.getCurrentSeed() == nextSeed &&
                  layoutsEqual(varPreview.getPreviewTiles(), nextTiles),
              "pressing X must return to the newly generated variant");

      // Switching brush away and back preserves deterministic nonce (1337u) + variation
      ::TestHarness::setTestBrush(varCtrl, waterfall);
      ::TestHarness::setTestBrush(varCtrl, grassTufts);
      varPreview.updateCursor({16, 16, 7});
      varCtrl.cycleBrushVariation(-1); // back to placed (2)
      varPreview.prepare();
      require(varPreview.getCurrentSeed() == placedSeed &&
                  layoutsEqual(varPreview.getPreviewTiles(), placedTiles),
              "switching brush away and back then pressing Z must still restore the placed variant");
      settings.setRandomizeDoodads(false);
    }

    // 7. Shift+Z/X changes variant in place without re-randomizing scatter layout/seed
    {
      auto *roses = findBrush(registry, "roses", MapEditor::Brushes::BrushType::Doodad);
      auto *cocoon = findBrush(registry, "webbed cocoon", MapEditor::Brushes::BrushType::Doodad);
      auto sameCoords = [](const auto &lhs, const auto &rhs) {
        if (lhs.size() != rhs.size()) return false;
        for (size_t i = 0; i < lhs.size(); ++i) {
          if (lhs[i].relativePosition != rhs[i].relativePosition) return false;
        }
        return true;
      };
      auto allItemsMatch = [](const auto &layout, uint32_t expectedId) {
        if (layout.empty()) return false;
        for (const auto &t : layout) {
          if (t.items.empty()) return false;
          for (const auto &it : t.items) {
            if (it.itemId != expectedId) return false;
          }
        }
        return true;
      };

      MapEditor::Domain::ChunkedMap sMap;
      sMap.createNew(32, 32, 1098);
      for (int dy = -6; dy <= 6; ++dy) {
        for (int dx = -6; dx <= 6; ++dx) {
          sMap.getOrCreateTile({16 + dx, 16 + dy, 7})
              ->setGround(std::make_unique<MapEditor::Domain::Item>(100));
        }
      }
      settings.setExactBrushSize(true);
      settings.setBrushSizeX(5);
      settings.setBrushSizeY(5);
      settings.setRandomizeDoodads(false);

      MapEditor::Domain::History::HistoryManager sHist;
      MapEditor::Services::Preview::PreviewService sPreview;
      MapEditor::Brushes::BrushController sCtrl;
      sCtrl.initialize(&sMap, &sHist, nullptr);
      sCtrl.setBrushRegistry(&registry);
      sCtrl.setBrushSettingsService(&settings);
      sCtrl.setPreviewFactory(&previewFactory);
      sCtrl.setPreviewService(&sPreview);

      ::TestHarness::setTestBrush(sCtrl, roses);
      sPreview.updateCursor({16, 16, 7});
      sPreview.prepare();
      const auto rSeed0 = sPreview.getCurrentSeed();
      const auto rTiles0 = sPreview.getPreviewTiles();
      sCtrl.cycleBrushVariation(1);
      const auto rSeed1 = sPreview.getCurrentSeed();
      require(rSeed1 != rSeed0 && roses->getVariation() == 0u,
              "scatter X must reroll seed while preserving variation");
      sCtrl.cycleBrushVariation(-1);
      sPreview.prepare();
      require(sPreview.getCurrentSeed() == rSeed0 &&
                  layoutsEqual(sPreview.getPreviewTiles(), rTiles0),
              "scatter Z must restore previous seed/layout");

      sCtrl.cycleDoodadVariantInPlace(1); // alt 0 -> alt 1 (item 2762)
      sPreview.prepare();
      const auto rTilesV1 = sPreview.getPreviewTiles();
      require(roses->getVariation() == 1u && sPreview.getCurrentSeed() == rSeed0 &&
                  sameCoords(rTiles0, rTilesV1) && allItemsMatch(rTilesV1, 2762),
              "Shift+X on roses must lock alt 1 (2762) without moving tiles or changing seed");
      sCtrl.cycleDoodadVariantInPlace(1); // alt 1 -> alt 2 (item 2763)
      sPreview.prepare();
      const auto rTilesV2 = sPreview.getPreviewTiles();
      require(roses->getVariation() == 2u && sPreview.getCurrentSeed() == rSeed0 &&
                  sameCoords(rTiles0, rTilesV2) && allItemsMatch(rTilesV2, 2763),
              "Shift+X on roses must lock alt 2 (2763) without moving tiles or changing seed");
      sCtrl.cycleDoodadVariantInPlace(-1); // alt 2 -> alt 1
      sPreview.prepare();
      require(roses->getVariation() == 1u && sPreview.getCurrentSeed() == rSeed0 &&
                  layoutsEqual(sPreview.getPreviewTiles(), rTilesV1),
              "Shift+Z on roses must step back in place without moving tiles");

      ::TestHarness::setTestBrush(sCtrl, cocoon);
      sPreview.updateCursor({16, 16, 7});
      sPreview.prepare();
      const auto cSeed = sPreview.getCurrentSeed();
      const auto cTiles0 = sPreview.getPreviewTiles();
      require(allItemsMatch(cTiles0, 7536), "webbed cocoon initial scatter must show 7536");
      sCtrl.cycleDoodadVariantInPlace(1);
      sPreview.prepare();
      const auto cTiles1 = sPreview.getPreviewTiles();
      require(sPreview.getCurrentSeed() == cSeed && sameCoords(cTiles0, cTiles1) &&
                  allItemsMatch(cTiles1, 7566),
              "Shift+X on webbed cocoon must expose chance=0 item 7566 in place");
      sCtrl.cycleDoodadVariantInPlace(1);
      sPreview.prepare();
      const auto cTiles2 = sPreview.getPreviewTiles();
      require(sPreview.getCurrentSeed() == cSeed && sameCoords(cTiles0, cTiles2) &&
                  allItemsMatch(cTiles2, 7586),
              "Shift+X on webbed cocoon must expose chance=0 item 7586 in place");
      sCtrl.cycleDoodadVariantInPlace(1);
      sPreview.prepare();
      require(sPreview.getCurrentSeed() == cSeed &&
                  layoutsEqual(sPreview.getPreviewTiles(), cTiles0),
              "Shift+X on webbed cocoon must wrap back to 7536 in place");
    }

    std::cout << "DoodadPreviewSmoke passed\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "DoodadPreviewSmoke failed: " << e.what() << "\n";
    return 1;
  }
}
