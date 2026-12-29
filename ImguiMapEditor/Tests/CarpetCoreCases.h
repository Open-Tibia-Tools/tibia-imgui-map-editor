#pragma once

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/TileDiff.h"
#include "Services/BrushSettingsService.h"
#include "Tests/TestBrushModeHelper.h"
#include <memory>
#include <random>
#include <vector>

namespace {

inline void requireCarpetCoreCases() {
  using namespace MapEditor;
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;

  // 1. Center-less 3-step fallback (requested -> Center -> slots 1..13)
  {
    BrushRegistry reg;
    auto cPtr = std::make_unique<CarpetBrush>("no_center", 0, reg);
    cPtr->addAlignedItem(EdgeType::S, 7003, 10);
    auto *carpet = cPtr.get();
    reg.addBrush(std::move(cPtr));

    ChunkedMap map;
    map.createNew(16, 16, 1098);
    DrawContext ctx{.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(carpet)};
    carpet->draw(map, map.getOrCreateTile({5, 5, 7}), ctx);
    const auto ids = tileItemIds(map.getTile({5, 5, 7}));
    require(ids.size() == 1 && ids[0] == 7003,
            "center-less carpet must fall back through slots 1..13 to 7003");
  }

  // 2. Empty/zero-chance plan preserves existing carpet items; chance=0 never rolled
  {
    BrushRegistry reg;
    auto cPtr = std::make_unique<CarpetBrush>("zero_carpet", 0, reg);
    cPtr->addAlignedItem(EdgeType::Center, 7101, 0);
    auto *carpet = cPtr.get();
    reg.addBrush(std::move(cPtr));

    ChunkedMap map;
    map.createNew(16, 16, 1098);
    auto *t = map.getOrCreateTile({5, 5, 7});
    placeCarpetItem(*t, reg, *carpet, 7101);
    carpet->rebuildTile(map, {5, 5, 7});
    const auto ids = tileItemIds(t);
    require(ids.size() == 1 && ids[0] == 7101,
            "empty/zero-chance carpet plan must preserve existing carpet item");

    // chance=0 item added beside positive item must never be rolled
    carpet->addAlignedItem(EdgeType::Center, 7102, 10);
    std::mt19937 rng(123u);
    for (int i = 0; i < 40; ++i) {
      const auto plan = carpet->planTile(map, {5, 5, 7}, &rng);
      require(!plan.empty() && plan[0].itemId == 7102,
              "chance=0 carpet item must never be randomly rolled when positive item exists");
    }
  }

  // 3. Cross-brush carpet replace + neighbor re-alignment via CarpetResolver & rebuildAround
  {
    BrushRegistry reg;
    auto aPtr = std::make_unique<CarpetBrush>("carpet_a", 0, reg);
    aPtr->addAlignedItem(EdgeType::Center, 7201, 10);
    aPtr->addAlignedItem(EdgeType::CSW, 7202, 10);
    auto bPtr = std::make_unique<CarpetBrush>("carpet_b", 0, reg);
    bPtr->addAlignedItem(EdgeType::Center, 7301, 10);
    bPtr->addAlignedItem(EdgeType::CSW, 7302, 10);
    auto *carpetA = aPtr.get();
    auto *carpetB = bPtr.get();
    reg.addBrush(std::move(aPtr));
    reg.addBrush(std::move(bPtr));

    ChunkedMap map;
    map.createNew(16, 16, 1098);
    DrawContext ctxB{.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(carpetB)};
    carpetB->draw(map, map.getOrCreateTile({4, 5, 7}), ctxB);
    carpetB->draw(map, map.getOrCreateTile({5, 5, 7}), ctxB);
    carpetB->draw(map, map.getOrCreateTile({5, 6, 7}), ctxB);
    // Tile (5,5,7) has West (4,5,7) + South (5,6,7) -> CSW (7302)
    require(tileItemIds(map.getTile({5, 5, 7})) == std::vector<uint16_t>{7302},
            "precondition: carpet_b at (5,5) must align to CSW (7302)");

    // Paint carpet_a over (5,6,7) via AutoborderEngine (CarpetResolver)
    Services::Autoborder::AutoborderEngine engine;
    Services::Autoborder::PlacementIntent intent;
    intent.brush = carpetA;
    intent.mode = Services::Autoborder::PlacementMode::Draw;
    intent.positions = {{5, 6, 7}};
    intent.context.brushRegistry = &reg;
    intent.context.ownerBrushId = reg.getBrushId(carpetA);
    Services::Autoborder::AutoborderScratch scratch;
    Services::Autoborder::TileDiffList diffs;
    engine.planInto(map, intent, scratch, diffs, false);
    require(!diffs.empty(), "cross-brush carpet replace plan must emit diffs");
    Services::Autoborder::applyTileDiffs(map, std::move(diffs));

    require(tileItemIds(map.getTile({5, 6, 7})) == std::vector<uint16_t>{7201},
            "carpet_a must replace carpet_b on painted tile");
    require(tileItemIds(map.getTile({5, 5, 7})) == std::vector<uint16_t>{7301},
            "adjacent carpet_b must re-align to Center (7301) after neighbor replaced");
  }

  // 4. Non-mutating deterministic getPreviewItemId()
  {
    BrushRegistry reg;
    auto cPtr = std::make_unique<CarpetBrush>("preview_carpet", 0, reg);
    cPtr->addAlignedItem(EdgeType::Center, 7401, 10);
    cPtr->addAlignedItem(EdgeType::Center, 7402, 10);
    auto *carpet = cPtr.get();
    reg.addBrush(std::move(cPtr));

    const auto rngBefore = reg.getRng();
    const uint16_t p1 = carpet->getPreviewItemId();
    const uint16_t p2 = carpet->getPreviewItemId();
    require(p1 == 7401 && p2 == 7401, "carpet preview must deterministically return first Center item");
    require(reg.getRng() == rngBefore, "carpet getPreviewItemId() must not mutate RNG");
  }

  // 5. undraw(..., false) skips neighbor rebuild when autoBorder == false
  {
    BrushRegistry reg;
    auto cPtr = std::make_unique<CarpetBrush>("noauto_carpet", 0, reg);
    cPtr->addAlignedItem(EdgeType::Center, 7501, 10);
    cPtr->addAlignedItem(EdgeType::CSW, 7502, 10);
    auto *carpet = cPtr.get();
    reg.addBrush(std::move(cPtr));

    ChunkedMap map;
    map.createNew(16, 16, 1098);
    DrawContext ctx{.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(carpet)};
    carpet->draw(map, map.getOrCreateTile({4, 5, 7}), ctx);
    carpet->draw(map, map.getOrCreateTile({5, 5, 7}), ctx);
    carpet->draw(map, map.getOrCreateTile({5, 6, 7}), ctx);
    require(tileItemIds(map.getTile({5, 5, 7})) == std::vector<uint16_t>{7502},
            "precondition: carpet north tile must be CSW (7502)");
    carpet->undraw(map, map.getTile({5, 6, 7}), false);
    require(tileItemIds(map.getTile({5, 5, 7})) == std::vector<uint16_t>{7502},
            "undraw(..., false) must skip neighbor rebuild when autoBorder is off");
  }

  // 6. BrushController erase stroke & eraseBrush with autoBorder == false must NOT rebuild neighbors
  {
    BrushRegistry reg;
    auto cPtr = std::make_unique<CarpetBrush>("ctrl_noauto_carpet", 0, reg);
    cPtr->addAlignedItem(EdgeType::Center, 7601, 10);
    cPtr->addAlignedItem(EdgeType::N, 7602, 10);
    cPtr->addAlignedItem(EdgeType::E, 7603, 10);
    cPtr->addAlignedItem(EdgeType::S, 7604, 10);
    cPtr->addAlignedItem(EdgeType::W, 7605, 10);
    cPtr->addAlignedItem(EdgeType::CNW, 7606, 10);
    cPtr->addAlignedItem(EdgeType::CNE, 7607, 10);
    cPtr->addAlignedItem(EdgeType::CSW, 7608, 10);
    cPtr->addAlignedItem(EdgeType::CSE, 7609, 10);
    auto *carpet = cPtr.get();
    reg.addBrush(std::move(cPtr));

    ChunkedMap map;
    map.createNew(16, 16, 1098);
    Domain::History::HistoryManager hist;
    Services::BrushSettingsService settings;
    settings.setStandardSize(0);
    settings.setAutoBorder(true);
    settings.setCarpetStackMode(false);
    BrushController ctrl;
    ctrl.initialize(&map, &hist, nullptr);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ::TestHarness::setTestBrush(ctrl, carpet);

    for (const Position p : {Position{5, 5, 7}, Position{6, 5, 7},
                             Position{5, 6, 7}, Position{6, 6, 7}}) {
      require(ctrl.applyBrush(p), "2x2 carpet paint failed");
    }
    const auto before55 = tileItemIds(map.getTile({5, 5, 7}));
    const auto before65 = tileItemIds(map.getTile({6, 5, 7}));
    const auto before56 = tileItemIds(map.getTile({5, 6, 7}));

    settings.setAutoBorder(false);
    ctrl.beginStroke(Modifiers::Ctrl, true);
    ctrl.continueStroke({6, 6, 7});
    ctrl.endStroke();
    require(tileItemIds(map.getTile({6, 6, 7})).empty(),
            "carpet erase stroke with autoBorder=false must erase target tile");
    require(tileItemIds(map.getTile({5, 5, 7})) == before55 &&
                tileItemIds(map.getTile({6, 5, 7})) == before65 &&
                tileItemIds(map.getTile({5, 6, 7})) == before56,
            "carpet erase stroke with autoBorder=false must NOT rebuild neighbors");

    require(ctrl.eraseBrush({5, 6, 7}, 0), "carpet eraseBrush with autoBorder=false failed");
    require(tileItemIds(map.getTile({5, 6, 7})).empty(),
            "carpet eraseBrush with autoBorder=false must erase target tile");
    require(tileItemIds(map.getTile({5, 5, 7})) == before55 &&
                tileItemIds(map.getTile({6, 5, 7})) == before65,
            "carpet eraseBrush with autoBorder=false must NOT rebuild neighbors");
  }
}

} // namespace
