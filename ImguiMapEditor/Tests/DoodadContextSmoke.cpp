#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/PreviewService.h"
#include "Domain/History/HistoryManager.h"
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

int main() {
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
      require(brush.getMaxVariation() == 2, "max variation after 2 alts should be 2");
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
    controller.setBrush(&grassTufts);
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

    settings.setDoodadBrushEraseLike(true);
    controller.setBrush(&grassTufts);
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
    controller.setBrush(&grassTufts);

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

    std::cout << "DoodadContextSmoke passed\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "DoodadContextSmoke failed: " << e.what() << "\n";
    return 1;
  }
}
