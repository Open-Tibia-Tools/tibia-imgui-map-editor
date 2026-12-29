#pragma once

#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderFootprintOps.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "UI/Helpers/BrushToolOptionsModel.h"
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <vector>

namespace {

inline void runPreviewFootprintAndOptionalBorderTests() {
  using namespace MapEditor;
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;
  using namespace MapEditor::Services::Autoborder;
  using namespace MapEditor::Services::Preview;

  // 1. Organic Feathering (9x9 weighted lava-like brush, 100%, wave 4) over
  //    existing all-primary lava pool: zero raw 9x9 explosion, zero Swiss-cheese holes.
  {
    TestHarness h(64, 4); // radius 4 -> 9x9 = 81 tiles
    auto *lava = makeGroundBrush(h.reg, "pf_lava", 598, 150);
    lava->addGroundItem(599, 1);
    lava->addGroundItem(600, 1);
    lava->addGroundItem(601, 1);
    // Weighted 10:1:1:1 (default weight 10 from makeGroundBrush) over all-598 pool.
    for (int32_t y = 8; y <= 39; ++y) {
      for (int32_t x = 8; x <= 39; ++x) {
        placeGround(h.map, h.reg, lava, {x, y, 7});
        h.map.getTile({x, y, 7})->getGround()->setServerId(598);
      }
    }
    h.map.markChanged();

    h.settings.updateExperimentalAutoborder([](auto &exp) {
      exp.setEdgeFeatheringEnabled(true);
      exp.edge_feathering_strength = 1.0f;
      exp.edge_feathering_scale = 4;
      exp.edge_feathering_auto_reroll = false;
    });
    ::TestHarness::setTestBrush(h.ctrl, lava);
    h.preview.rerollSeed();
    const uint32_t seed = *h.preview.getCurrentSeed();

    bool verifiedCommitParity = false;
    for (int32_t i = 0; i < 30; ++i) {
      const Position cursor{16 + (i % 6), 16 + (i / 6), 7};
      h.preview.updateCursor(cursor);
      h.preview.prepare();
      const auto &tiles = h.preview.getPreviewTiles();
      const auto expectedFp = applyOrganicFeathering(
          h.settings.getBrushPositions(cursor, false), seed, 1.0f, 4);
      require(!expectedFp.empty() && expectedFp.size() < 81u,
              "9x9 feathering test setup must shrink footprint below 81 tiles");
      require(tiles.size() < 81u,
              "Organic feathering preview must never fall back to raw 9x9 square");

      std::set<Position> previewSet;
      std::map<Position, std::vector<uint32_t>> predicted;
      for (const auto &pt : tiles) {
        const Position absPos{cursor.x + pt.relativePosition.x,
                              cursor.y + pt.relativePosition.y,
                              static_cast<int16_t>(cursor.z + pt.relativePosition.z)};
        previewSet.insert(absPos);
        if (!pt.items.empty()) {
          for (const auto &it : pt.items) predicted[absPos].push_back(it.itemId);
        }
      }
      for (const auto &fpPos : expectedFp) {
        require(previewSet.contains(fpPos) && !predicted[fpPos].empty(),
                "Organic feathering preview must retain every feathered tile (no Swiss-cheese holes)");
      }
      if (!verifiedCommitParity) {
        verifiedCommitParity = true;
        require(h.ctrl.applyBrush(cursor), "Organic feathering commit failed");
        for (const auto &[pos, expectedIds] : predicted) {
          require(tileIds(h.map.getTile(pos)) == expectedIds,
                  "Organic feathering preview must match commit 100%");
        }
      }
    }
  }

  // 2. Alt-Replace over 1x1 lava inside solid earth (5x5 brush): never explodes to 25 tiles.
  {
    TestHarness h(48, 2); // radius 2 -> 5x5 = 25 tiles
    auto *earth = makeGroundBrush(h.reg, "ar_earth", 101, 10500);
    auto *lava = makeGroundBrush(h.reg, "ar_lava", 598, 150);
    for (int32_t y = 8; y <= 24; ++y) {
      for (int32_t x = 8; x <= 24; ++x) {
        placeGround(h.map, h.reg, earth, {x, y, 7});
      }
    }
    placeGround(h.map, h.reg, lava, {16, 16, 7});
    h.map.markChanged();

    AutoborderBrushPreviewProvider provider(lava, &h.settings, &h.map, &h.reg);
    provider.updateModifiers(Modifiers::Alt);
    provider.updateCursorPosition({16, 16, 7});
    provider.prepare();
    const auto &singleMatchTiles = provider.getTiles();
    require(singleMatchTiles.size() == 1 &&
                singleMatchTiles[0].relativePosition == Position{0, 0, 0} &&
                !singleMatchTiles[0].items.empty() &&
                singleMatchTiles[0].items[0].itemId == 598u,
            "Alt-replace preview over 1x1 matching lava must show 1 tile (not raw 5x5 square)");

    DrawContext::AltGroundReplaceState latched{
        .active = true, .emptyOnly = false, .replaceBrush = lava, .replaceRawGroundId = 0};
    provider.setLatchedAltReplace(latched);
    provider.updateCursorPosition({12, 12, 7}); // pure earth, 0 matches
    provider.prepare();
    require(provider.getTiles().empty(),
            "Latched Alt-replace preview over non-matching earth must be empty (not raw 5x5 square)");

    // (c) useDirectDraw (autoBorder = false) with Alt-replace must also filter non-matching tiles.
    h.settings.setAutoBorder(false);
    provider.setLatchedAltReplace(std::nullopt);
    provider.updateCursorPosition({16, 16, 7});
    provider.prepare();
    const auto &directSingle = provider.getTiles();
    require(directSingle.size() == 1 &&
                directSingle[0].relativePosition == Position{0, 0, 0} &&
                !directSingle[0].items.empty() &&
                directSingle[0].items[0].itemId == 598u,
            "Direct-draw Alt-replace preview over 1x1 lava must show 1 tile (not 25 earth tiles)");
    provider.setLatchedAltReplace(latched);
    provider.updateCursorPosition({12, 12, 7});
    provider.prepare();
    require(provider.getTiles().empty(),
            "Direct-draw latched Alt-replace over pure earth must be empty");
    DrawContext::AltGroundReplaceState emptyOnlyState{
        .active = true, .emptyOnly = true, .replaceBrush = nullptr, .replaceRawGroundId = 0};
    provider.setLatchedAltReplace(emptyOnlyState);
    provider.updateCursorPosition({12, 12, 7});
    provider.prepare();
    require(provider.getTiles().empty(),
            "Direct-draw Alt-replace emptyOnly over solid earth must be empty");
    h.settings.setAutoBorder(true);

    // (d) AutoborderEngine::planInto(..., false) suppresses unchanged commit tiles,
    // while planInto(..., true) preserves unchanged footprint tiles for preview.
    AutoborderEngine engine;
    AutoborderScratch scratch;
    PlacementIntent noopIntent;
    noopIntent.brush = lava;
    noopIntent.mode = PlacementMode::Draw;
    noopIntent.positions = {{16, 16, 7}};
    noopIntent.context.brushRegistry = &h.reg;
    noopIntent.context.brushSettings = &h.settings;
    noopIntent.context.ownerBrushId = h.reg.getBrushId(lava);
    TileDiffList commitDiffs;
    TileDiffList previewDiffs;
    engine.planInto(h.map, noopIntent, scratch, commitDiffs, false);
    engine.planInto(h.map, noopIntent, scratch, previewDiffs, true);
    require(commitDiffs.empty() && previewDiffs.size() == 1,
            "planInto(..., false) must suppress unchanged commit tiles while planInto(..., true) preserves them");
  }

  // 3. 45-Deg Border Art over already-placed identical stamp (auto_reroll = false).
  {
    TestHarness h(48, 1); // radius 1 -> 3x3 = 9 tiles
    auto *grass = makeGroundBrush(h.reg, "ba_grass", 4526, 3500, 6100, true);
    h.settings.updateExperimentalAutoborder([](auto &exp) {
      exp.setBorderArtEnabled(true);
      exp.border_art_auto_reroll = false;
    });
    ::TestHarness::setTestBrush(h.ctrl, grass);
    h.preview.rerollSeed();

    const Position cursor{20, 20, 7};
    h.preview.updateCursor(cursor);
    h.preview.prepare();
    std::map<Position, std::vector<uint32_t>> beforeMap;
    for (const auto &pt : h.preview.getPreviewTiles()) {
      const Position absPos{cursor.x + pt.relativePosition.x,
                            cursor.y + pt.relativePosition.y,
                            static_cast<int16_t>(cursor.z + pt.relativePosition.z)};
      auto &ids = beforeMap[absPos];
      for (const auto &it : pt.items) ids.push_back(it.itemId);
    }
    require(!beforeMap.empty() && h.ctrl.applyBrush(cursor),
            "45-Deg Border Art initial stamp failed");

    h.preview.invalidate();
    h.preview.updateCursor(cursor);
    h.preview.prepare();
    const auto &afterTiles = h.preview.getPreviewTiles();
    std::map<Position, std::vector<uint32_t>> afterMap;
    for (const auto &pt : afterTiles) {
      const Position absPos{cursor.x + pt.relativePosition.x,
                            cursor.y + pt.relativePosition.y,
                            static_cast<int16_t>(cursor.z + pt.relativePosition.z)};
      auto &ids = afterMap[absPos];
      for (const auto &it : pt.items) ids.push_back(it.itemId);
    }
    require(!afterMap.empty() && afterMap == beforeMap,
            "45-Deg Border Art preview over identical placed stamp must preserve stamp tiles and item IDs");
  }

  // 4. "Always apply optional border" full matrix.
  {
    BrushSettingsService s1;
    require(!s1.getAlwaysApplyOptionalBorder(),
            "always_apply_optional_border must default to false");
    s1.setAlwaysApplyOptionalBorder(true);
    const auto tmpCfgPath = std::filesystem::temp_directory_path() / "tme_wave16_cfg_test.toml";
    struct Guard {
      const std::filesystem::path &p;
      ~Guard() { std::error_code ec; std::filesystem::remove(p, ec); }
    } guard{tmpCfgPath};
    std::error_code cfgEc;
    std::filesystem::remove(tmpCfgPath, cfgEc);
    {
      ConfigService writer;
      writer.setConfigPath(tmpCfgPath);
      s1.saveToConfig(writer);
    }
    BrushSettingsService s2;
    {
      ConfigService reader;
      reader.setConfigPath(tmpCfgPath);
      require(reader.load(), "wave16 temp config must load from disk");
      s2.loadFromConfig(reader);
    }
    require(s2.getAlwaysApplyOptionalBorder(),
            "always_apply_optional_border must round-trip through ConfigService");

    BrushRegistry reg;
    ClientDataService cd;
    std::vector<ItemType> items;
    auto makeItem = [](uint32_t id, ItemGroup grp, ItemFlag flags = ItemFlag::None) {
      ItemType t;
      t.server_id = id;
      t.group = grp;
      t.flags = flags;
      t.name = "it_" + std::to_string(id);
      return t;
    };
    items.push_back(makeItem(100, ItemGroup::Ground));
    items.push_back(makeItem(598, ItemGroup::Ground));
    items.push_back(makeItem(919, ItemGroup::Ground));
    items.push_back(makeItem(888, ItemGroup::Ground)); // unbrushed raw ground
    items.push_back(makeItem(777, ItemGroup::None, ItemFlag::Unpassable)); // blocking doodad
    for (uint32_t id = 291; id <= 302; ++id) {
      items.push_back(makeItem(id, ItemGroup::None, ItemFlag::Unpassable));
    }
    cd.getMutableItemDefinitionStore().setItems(std::move(items));
    reg.setClientDataService(&cd);

    auto *grass = makeGroundBrush(reg, "opt_grass", 100, 100);
    auto *lava = makeGroundBrush(reg, "opt_lava", 598, 150);
    auto *mtn = makeGroundBrush(reg, "opt_mtn", 919, 9900);
    BorderBlock optBlock;
    optBlock.setTemplateId(29);
    static constexpr EdgeType kEdges[12] = {
        EdgeType::N, EdgeType::E, EdgeType::S, EdgeType::W,
        EdgeType::CNW, EdgeType::CNE, EdgeType::CSW, EdgeType::CSE,
        EdgeType::DNW, EdgeType::DNE, EdgeType::DSW, EdgeType::DSE};
    for (uint16_t i = 0; i < 12; ++i) optBlock.addItem(kEdges[i], static_cast<uint16_t>(291 + i), 1);
    reg.registerBorderTemplate(29, optBlock);
    mtn->setOptionalBorder(*reg.getBorderTemplate(29), false);

    WallBrush wall("opt_wall", 0, reg);
    CarpetBrush carpet("opt_carpet", 0, reg);
    OptionalBorderBrush optBrush;
    optBrush.setBrushRegistry(&reg);
    reg.registerExternalBrush(&optBrush);

    require(UI::BrushToolOptionsModel::hasAlwaysApplyOptionalBorderControl(grass) &&
                !UI::BrushToolOptionsModel::hasAlwaysApplyOptionalBorderControl(&wall) &&
                !UI::BrushToolOptionsModel::hasAlwaysApplyOptionalBorderControl(&carpet) &&
                !UI::BrushToolOptionsModel::hasAlwaysApplyOptionalBorderControl(&optBrush),
            "hasAlwaysApplyOptionalBorderControl must return true for Ground only");

    ChunkedMap map;
    map.createNew(48, 48, 1098);
    History::HistoryManager history;
    BrushSettingsService settings;
    settings.setStandardSize(0);
    settings.setAutoBorder(true);
    settings.setAlwaysApplyOptionalBorder(false);
    PreviewService preview;
    BrushPreviewFactory factory;
    BrushController ctrl;
    ctrl.initialize(&map, &history, &cd);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview);
    ctrl.setPreviewFactory(&factory);

    // Seed grass at (10,11) and blocking doodad grass at (11,11); leave (9,11) void.
    placeGround(map, reg, grass, {10, 11, 7});
    placeGround(map, reg, grass, {11, 11, 7});
    map.getTile({11, 11, 7})->addItem(reg.createItem(777));
    map.markChanged();

    // Preview invalidation on toggle.
    ::TestHarness::setTestBrush(ctrl, mtn);
    preview.updateCursor({10, 10, 7});
    preview.prepare();
    const auto hasOpt291 = [](const std::vector<PreviewTileData> &tiles, Position rel) {
      return anyTile(tiles, [rel](const PreviewTileData &t) {
        return t.relativePosition == rel &&
               std::any_of(t.items.begin(), t.items.end(),
                           [](const PreviewItemData &i) { return i.itemId == 291u; });
      });
    };
    require(!hasOpt291(preview.getPreviewTiles(), {0, 1, 0}),
            "With always_apply_optional_border=false, preview must not emit optional border 291");

    settings.setAlwaysApplyOptionalBorder(true);
    preview.prepare();
    require(hasOpt291(preview.getPreviewTiles(), {0, 1, 0}),
            "Toggling always_apply_optional_border=true must invalidate preview and emit optional border 291");

    // Commit mountain at (10,10): grass at (10,11) gets optional border; blocking (11,11) and void (9,11) do not.
    require(ctrl.applyBrush({10, 10, 7}), "mountain commit failed");
    require(map.getTile({10, 11, 7})->hasOptionalBorder() && hasItemId(map.getTile({10, 11, 7}), 291),
            "grass neighbor next to mountain must receive auto optional border");
    require(!map.getTile({11, 11, 7})->hasOptionalBorder() && !hasItemId(map.getTile({11, 11, 7}), 291),
            "grass tile with blocking non-border doodad must NOT receive auto optional border");
    require(map.getTile({9, 11, 7}) == nullptr,
            "void neighbor next to mountain must NOT receive auto optional border");

    // Undo reverts both optional flag and item 291.
    require(!history.undo(&map, nullptr, nullptr).empty(), "mountain undo failed");
    require(!map.getTile({10, 11, 7})->hasOptionalBorder() && !hasItemId(map.getTile({10, 11, 7}), 291),
            "undo must revert auto-applied optional border flag and item");
    require(!history.redo(&map, nullptr, nullptr).empty(), "mountain redo failed");
    require(map.getTile({10, 11, 7})->hasOptionalBorder() && hasItemId(map.getTile({10, 11, 7}), 291),
            "redo must restore auto-applied optional border flag and item");

    // Painting lava at (10,9) north of mountain (10,10) auto-applies optional border in preview & commit.
    ::TestHarness::setTestBrush(ctrl, lava);
    preview.updateCursor({10, 9, 7});
    preview.prepare();
    require(anyTile(preview.getPreviewTiles(), [](const PreviewTileData &t) {
              return t.relativePosition == Position{0, 0, 0} &&
                     std::any_of(t.items.begin(), t.items.end(),
                                 [](const PreviewItemData &i) { return i.itemId == 293u; });
            }),
            "lava preview next to existing mountain must emit optional border 293");
    require(ctrl.applyBrush({10, 9, 7}), "lava commit failed");
    require(map.getTile({10, 9, 7})->hasOptionalBorder() && hasItemId(map.getTile({10, 9, 7}), 293),
            "lava next to existing mountain must receive auto optional border");

    // OptionalBorderBrush Ctrl+Click erase removes optional border without re-adding it.
    ::TestHarness::setTestBrush(ctrl, &optBrush);
    require(ctrl.eraseBrush({10, 11, 7}, Modifiers::Ctrl), "OptionalBorder Ctrl-erase failed");
    require(!map.getTile({10, 11, 7})->hasOptionalBorder() && !hasItemId(map.getTile({10, 11, 7}), 291),
            "OptionalBorder Ctrl-erase must clear optional border even when always_apply_optional_border=true");

    // AutoBorder=false with alwaysApplyOptionalBorder=true must NOT apply optional border.
    settings.setAutoBorder(false);
    ::TestHarness::setTestBrush(ctrl, lava);
    require(ctrl.applyBrush({9, 10, 7}), "lava AutoBorder=false commit failed");
    require(!map.getTile({9, 10, 7})->hasOptionalBorder() && !hasItemId(map.getTile({9, 10, 7}), 292),
            "AutoBorder=false must suppress auto optional border");

    // GroundBrush Ctrl+Erase adjacent to {11,10,7} rebuilds {11,10,7} and must NOT auto-apply optional border.
    settings.setAutoBorder(true);
    placeGround(map, reg, grass, {11, 10, 7});
    placeGround(map, reg, grass, {12, 10, 7});
    map.markChanged();
    ::TestHarness::setTestBrush(ctrl, grass);
    require(ctrl.eraseBrush({12, 10, 7}, Modifiers::Ctrl), "GroundBrush Ctrl-erase failed");
    require(!map.getTile({11, 10, 7})->hasOptionalBorder() && !hasItemId(map.getTile({11, 10, 7}), 294),
            "GroundBrush Ctrl-erase must NOT auto-apply optional borders to rebuilt neighbors");

    // EraserBrush (Ctrl super-undraw) with autoBorder=true & alwaysApplyOptionalBorder=true must NOT auto-apply optional borders.
    placeGround(map, reg, grass, {12, 10, 7});
    map.markChanged();
    ::TestHarness::setTestBrush(ctrl, ctrl.getEraserBrush());
    require(ctrl.eraseBrush({12, 10, 7}, Modifiers::Ctrl), "EraserBrush Ctrl-erase failed");
    require(!map.getTile({12, 10, 7}) &&
                !map.getTile({11, 10, 7})->hasOptionalBorder() && !hasItemId(map.getTile({11, 10, 7}), 294),
            "EraserBrush must NOT auto-apply optional borders to rebuilt neighbors");

    // Unbrushed raw ground (888) adjacent to mountain receives auto optional border when enabled.
    map.getOrCreateTile({30, 31, 7})->setGround(reg.createItem(888));
    map.markChanged();
    ::TestHarness::setTestBrush(ctrl, mtn);
    require(ctrl.applyBrush({30, 30, 7}), "mountain next to raw ground commit failed");
    require(map.getTile({30, 31, 7})->hasOptionalBorder() && hasItemId(map.getTile({30, 31, 7}), 291),
            "unbrushed raw ground next to mountain must receive auto optional border");

    // Floor-below preview & commit: z+1 gets auto optional border, floor-z punch neighbor does NOT.
    placeGround(map, reg, mtn, {20, 20, 7});
    placeGround(map, reg, grass, {21, 20, 7});
    placeGround(map, reg, grass, {20, 21, 7});
    placeGround(map, reg, mtn, {20, 20, 8});
    map.markChanged();
    settings.setDrawOnFloorBelow(true);
    settings.setFloorBelowOffsetX(0);
    settings.setFloorBelowOffsetY(0);
    ::TestHarness::setTestBrush(ctrl, lava);
    preview.updateCursor({20, 21, 7});
    preview.prepare();
    require(anyTile(preview.getPreviewTiles(), [](const PreviewTileData &t) {
              return t.relativePosition == Position{0, 0, 1} &&
                     std::any_of(t.items.begin(), t.items.end(),
                                 [](const PreviewItemData &i) { return i.itemId == 291u; });
            }),
            "floor-below preview z+1 must emit optional border 291 when enabled");
    require(ctrl.applyBrush({20, 21, 7}), "floor-below commit failed");
    require(map.getTile({20, 21, 8})->hasOptionalBorder() && hasItemId(map.getTile({20, 21, 8}), 291),
            "floor-below z+1 tile must receive auto optional border");
    require(!map.getTile({21, 20, 7})->hasOptionalBorder() && !hasItemId(map.getTile({21, 20, 7}), 294),
            "floor-below punch must NOT auto-apply optional border on floor z");
    settings.setDrawOnFloorBelow(false);
  }
}

} // namespace
