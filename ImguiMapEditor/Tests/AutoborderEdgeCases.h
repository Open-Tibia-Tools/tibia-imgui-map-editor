#pragma once

#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

namespace {

inline void runAutoborderEdgeCases() {
  using namespace MapEditor;
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;
  using namespace MapEditor::Services::Autoborder;
  using namespace MapEditor::Services::Preview;

  auto makeDef = [](uint32_t sid, ItemGroup grp, ItemFlag flags = ItemFlag::None,
                    int8_t topOrder = 0) {
    ItemType def;
    def.server_id = sid;
    def.client_id = sid;
    def.group = grp;
    def.flags = flags;
    def.always_on_top_order = topOrder;
    def.name = "e_" + std::to_string(sid);
    return def;
  };

  auto checkHasItemAt = [](const std::vector<PreviewTileData> &tiles,
                           Position rel) {
    return std::any_of(tiles.begin(), tiles.end(), [rel](const auto &t) {
      return t.relativePosition == rel && !t.items.empty();
    });
  };

  // A. Direct-draw (AutoBorder OFF) + Ground drag + Shift+drag + Carpet drag +
  //    even-sized Raw-Shape around a building wall (x = 20).
  {
    ClientDataService cd;
    std::vector<ItemType> defs;
    defs.push_back(makeDef(407, ItemGroup::Ground));
    defs.push_back(makeDef(4526, ItemGroup::Ground));
    defs.push_back(makeDef(101, ItemGroup::Ground));
    defs.push_back(makeDef(919, ItemGroup::Ground,
                           ItemFlag::Unpassable | ItemFlag::BlockMissiles, 0));
    defs.push_back(makeDef(1025, ItemGroup::None,
                           ItemFlag::Unpassable | ItemFlag::BlockMissiles | ItemFlag::AlwaysOnBottom, 2));
    for (uint32_t id = 3300; id <= 3311; ++id)
      defs.push_back(makeDef(id, ItemGroup::None, ItemFlag::AlwaysOnBottom, 1));
    cd.getMutableItemDefinitionStore().setItems(std::move(defs));

    TestHarness h(64, 3); // 7x7
    h.reg.setClientDataService(&cd);
    h.ctrl.initialize(&h.map, &h.history, &cd);
    auto *marble = makeGroundBrush(h.reg, "w17e_marble", 407, 10);
    auto *grass = makeGroundBrush(h.reg, "w17e_grass", 4526, 20);
    auto *dirt = makeGroundBrush(h.reg, "w17e_dirt", 101, 30, 3300, true, true);
    auto *mtn = makeGroundBrush(h.reg, "w17e_mtn", 919, 9900);
    auto wallPtr = std::make_unique<WallBrush>("w17e_wall", 1025, h.reg);
    wallPtr->addWallItem(WallAlign::Vertical, 1025, 10);
    auto *wall = wallPtr.get();
    h.reg.addBrush(std::move(wallPtr));
    h.reg.registerItemBinding(1025, wall);
    auto carpetPtr = std::make_unique<CarpetBrush>("w17e_carpet", 4200, h.reg);
    carpetPtr->addAlignedItem(EdgeType::Center, 4200, 10);
    carpetPtr->addAlignedItem(EdgeType::DNW, 4201, 10);
    carpetPtr->addAlignedItem(EdgeType::DNE, 4202, 10);
    carpetPtr->addAlignedItem(EdgeType::DSW, 4203, 10);
    carpetPtr->addAlignedItem(EdgeType::DSE, 4204, 10);
    auto *carpet = carpetPtr.get();
    h.reg.addBrush(std::move(carpetPtr));

    auto resetRoom = [&]() {
      h.map.clear();
      for (int32_t y = 8; y <= 34; ++y) {
        for (int32_t x = 8; x <= 34; ++x)
          placeGround(h.map, h.reg, (x <= 20) ? marble : grass, {x, y, 7});
        h.map.getTile({20, y, 7})->addItem(h.reg.createItem(1025));
      }
      placeGround(h.map, h.reg, mtn, {23, 20, 7});
      h.map.markChanged();
    };

    // A1. Direct-draw (AutoBorder OFF) GroundBrush & CarpetBrush drag.
    resetRoom();
    h.settings.setAutoBorder(false);
    h.settings.setProtectWalls(true);
    h.settings.setProtectMountains(true);
    ::TestHarness::setTestBrush(h.ctrl, dirt);
    h.preview.updateCursor({22, 20, 7});
    h.preview.prepare();
    require(!checkHasItemAt(h.preview.getPreviewTiles(), {-2, 0, 0}) &&
                !checkHasItemAt(h.preview.getPreviewTiles(), {1, 0, 0}),
            "direct-draw preview must block wall and mountain tiles");
    h.ctrl.beginStroke();
    h.ctrl.continueStroke({22, 19, 7});
    h.ctrl.continueStroke({22, 22, 7});
    require(h.ctrl.endStroke(), "direct-draw GroundBrush drag must commit outdoor tiles");
    require(h.map.getTile({21, 20, 7})->getGround()->getServerId() == 101 &&
                h.map.getTile({23, 20, 7})->getGround()->getServerId() == 919 &&
                h.map.getTile({20, 20, 7})->getGround()->getServerId() == 407 &&
                h.map.getTile({19, 20, 7})->getGround()->getServerId() == 407,
            "direct-draw GroundBrush drag must paint outdoor, preserve wall/indoor & mountain");

    resetRoom();
    ::TestHarness::setTestBrush(h.ctrl, carpet);
    h.ctrl.beginStroke();
    h.ctrl.continueStroke({22, 18, 7});
    h.ctrl.continueStroke({22, 23, 7});
    require(h.ctrl.endStroke(), "direct-draw CarpetBrush drag must commit outdoor tiles");
    require(h.map.getTile({21, 20, 7})->getItemCount() > 0 &&
                h.map.getTile({23, 20, 7})->getItemCount() == 0 &&
                h.map.getTile({19, 20, 7})->getItemCount() == 0,
            "direct-draw CarpetBrush drag must block wall, indoor, and mountain tiles");

    // A2. AutoBorder ON: GroundBrush drag across wall + Shift+drag across wall.
    h.settings.setAutoBorder(true);
    h.settings.setProtectMountains(false);
    resetRoom();
    ::TestHarness::setTestBrush(h.ctrl, dirt);
    h.ctrl.beginStroke();
    for (int32_t y = 16; y <= 25; ++y) h.ctrl.continueStroke({22, y, 7});
    require(h.ctrl.endStroke(), "GroundBrush drag near wall must commit");
    for (int32_t y = 15; y <= 26; ++y) {
      require(h.map.getTile({21, y, 7})->getGround()->getServerId() == 101,
              "GroundBrush drag must paint outdoor side without dropping steps");
      for (int32_t x = 15; x <= 20; ++x)
        require(h.map.getTile({x, y, 7})->getGround()->getServerId() == 407,
                "GroundBrush drag must never leak across wall");
    }

    // A2b. AutoBorder ON: doorway/drag-around-wall stroke must NOT poison blocked indoor tiles.
    auto resetDoorwayRoom = [&]() {
      h.map.clear();
      for (int32_t y = 6; y <= 34; ++y) {
        for (int32_t x = 8; x <= 34; ++x)
          placeGround(h.map, h.reg, (x <= 20) ? marble : grass, {x, y, 7});
        if (y >= 10 && y <= 30) h.map.getTile({20, y, 7})->addItem(h.reg.createItem(1025));
      }
      h.map.markChanged();
    };
    resetDoorwayRoom();
    ::TestHarness::setTestBrush(h.ctrl, dirt);
    h.ctrl.beginStroke();
    h.ctrl.continueStroke({22, 20, 7}); // overlaps blocked (19,20) from outside
    h.ctrl.continueStroke({22, 7, 7});  // walk north past wall end
    h.ctrl.continueStroke({18, 7, 7});  // round top of wall
    h.ctrl.continueStroke({18, 20, 7}); // enter room inside
    require(h.ctrl.endStroke(), "GroundBrush drag-around-wall stroke must commit");
    require(h.map.getTile({19, 20, 7})->getGround()->getServerId() == 101 &&
                h.map.getTile({21, 20, 7})->getGround()->getServerId() == 101 &&
                h.map.getTile({20, 20, 7})->getGround()->getServerId() == 407,
            "GroundBrush drag-around-wall must paint indoor (19,20) once reached while protecting wall (20,20)");

    // A2c. AutoBorder ON: CarpetBrush drag & drag-around-wall with protectWalls=true.
    resetDoorwayRoom();
    ::TestHarness::setTestBrush(h.ctrl, carpet);
    h.ctrl.beginStroke();
    h.ctrl.continueStroke({22, 20, 7});
    h.ctrl.continueStroke({22, 7, 7});
    h.ctrl.continueStroke({18, 7, 7});
    h.ctrl.continueStroke({18, 20, 7});
    require(h.ctrl.endStroke(), "CarpetBrush AutoBorder ON drag-around-wall must commit");
    require(h.map.getTile({19, 20, 7})->getItemCount() > 0 &&
                h.map.getTile({21, 20, 7})->getItemCount() > 0 &&
                h.map.getTile({20, 20, 7})->getItemCount() == 1,
            "CarpetBrush AutoBorder ON drag-around-wall must paint (19,20) once reached and keep wall untouched");

    // A2d. AutoBorder ON + Smart-Auto Feathering + protectWalls: CarpetBrush preview == commit & continuous drag.
    resetRoom();
    h.settings.updateExperimentalAutoborder([](auto &exp) {
      exp.setEdgeFeatheringEnabled(true);
      exp.edge_feathering_strength = 0.70f;
      exp.edge_feathering_scale = 2;
      exp.edge_feathering_auto_reroll = false;
    });
    ::TestHarness::setTestBrush(h.ctrl, carpet);
    h.preview.rerollSeed();
    h.preview.updateCursor({22, 20, 7});
    h.preview.prepare();
    std::map<Position, std::vector<uint32_t>> expectedCarpet;
    for (const auto &pt : h.preview.getPreviewTiles()) {
      const Position ap{22 + pt.relativePosition.x, 20 + pt.relativePosition.y,
                        static_cast<int16_t>(7 + pt.relativePosition.z)};
      for (const auto &it : pt.items) expectedCarpet[ap].push_back(it.itemId);
    }
    h.ctrl.beginStroke();
    h.ctrl.continueStroke({22, 20, 7});
    require(h.ctrl.endStroke(), "CarpetBrush Smart-Auto single-step stroke must commit");
    for (const auto &[pos, ids] : expectedCarpet)
      require(tileIds(h.map.getTile(pos)) == ids,
              "CarpetBrush Smart-Auto stroke step 1 must match preview 100%");
    resetRoom();
    h.ctrl.beginStroke();
    for (int32_t y = 17; y <= 24; ++y) h.ctrl.continueStroke({22, y, 7});
    require(h.ctrl.endStroke(), "CarpetBrush Smart-Auto drag must commit");
    int carpetOutside = 0;
    for (int32_t y = 14; y <= 27; ++y) {
      for (int32_t x = 14; x <= 19; ++x)
        require(h.map.getTile({x, y, 7})->getItemCount() == 0,
                "CarpetBrush Smart-Auto drag must not leak inside room");
      require(h.map.getTile({20, y, 7})->getItemCount() == 1,
              "CarpetBrush Smart-Auto drag must leave wall untouched");
      for (int32_t x = 21; x <= 27; ++x)
        if (h.map.getTile({x, y, 7})->getItemCount() > 0) ++carpetOutside;
    }
    require(carpetOutside >= 14,
            "CarpetBrush Smart-Auto drag must paint a continuous outdoor corridor");
    h.settings.resetExperimentalAutoborder();

    resetRoom();
    ::TestHarness::setTestBrush(h.ctrl, dirt);
    h.ctrl.beginStroke(Modifiers::Shift);
    h.ctrl.continueStroke({17, 18, 7}); // start inside room
    h.ctrl.continueStroke({24, 22, 7}); // end outside room (anchor = endPos)
    require(h.ctrl.endStroke(), "Shift+drag across wall must commit");
    require(h.map.getTile({22, 20, 7})->getGround()->getServerId() == 101 &&
                h.map.getTile({18, 20, 7})->getGround()->getServerId() == 407 &&
                h.map.getTile({20, 20, 7})->getGround()->getServerId() == 407,
            "Shift+drag must anchor BFS at end cursor (outside), never leak inside");

    // A3. Even-sized Raw-Shape (4x4 exact: minOffset=-2..1): cursor on wall vs adjacent outdoor.
    resetRoom();
    h.settings.setExactBrushSize(true);
    h.settings.setBrushSizeAxes(4, 4);
    h.settings.updateExperimentalAutoborder([](auto &exp) {
      exp.setBorderArtEnabled(true);
      exp.border_art_auto_reroll = false;
    });
    h.preview.updateCursor({20, 20, 7});
    h.preview.prepare();
    require(h.preview.getPreviewTiles().empty(),
            "even-sized 4x4 Raw-Shape anchored directly on wall must emit empty preview");
    require(!h.ctrl.applyBrush({20, 20, 7}),
            "even-sized 4x4 Raw-Shape anchored directly on wall must not mutate");
    h.preview.updateCursor({21, 20, 7});
    h.preview.prepare();
    require(!h.preview.getPreviewTiles().empty(),
            "even-sized 4x4 Raw-Shape anchored on open tile next to wall must preview outdoor tiles");
    require(h.ctrl.applyBrush({21, 20, 7}),
            "even-sized 4x4 Raw-Shape anchored next to wall must commit outdoor tiles");
    for (int32_t y = 14; y <= 26; ++y)
      for (int32_t x = 14; x <= 20; ++x)
        require(h.map.getTile({x, y, 7})->getGround()->getServerId() == 407 &&
                    h.map.getTile({x, y, 7})->getItemCount() == (x == 20 ? 1u : 0u),
                "even-sized Raw-Shape must never leak onto wall/indoor tiles");
  }

  // B. Full-footprint unlimited preview counts (31x31, 51x51, 100x100 Ground,
  //    100x100 floor-below, and 100x100 WallBrush O(N) perimeter = 396 tiles).
  {
    TestHarness h(128, 15); // radius 15 -> 31x31 = 961
    auto *dirt = makeGroundBrush(h.reg, "w17e_big_dirt", 101, 200, 3400, true, true);
    auto wallPtr = std::make_unique<WallBrush>("w17e_big_wall", 1025, h.reg);
    wallPtr->addWallItem(WallAlign::Vertical, 1025, 10);
    auto *wall = wallPtr.get();
    h.reg.addBrush(std::move(wallPtr));
    auto hasCenterSprite = [](const std::vector<PreviewTileData> &tiles) {
      return std::any_of(tiles.begin(), tiles.end(), [](const auto &t) {
        return t.relativePosition == Position{0, 0, 0} && !t.items.empty();
      });
    };

    ::TestHarness::setTestBrush(h.ctrl, dirt);
    h.preview.updateCursor({64, 64, 7});
    h.preview.prepare();
    const auto &t31 = h.preview.getPreviewTiles();
    require(t31.size() >= 961u && hasCenterSprite(t31),
            "31x31 preview must emit >=961 tiles including interior center sprite");

    h.settings.setStandardSize(25); // 51x51 = 2601
    h.preview.updateCursor({64, 64, 7});
    h.preview.prepare();
    const auto &t51 = h.preview.getPreviewTiles();
    require(t51.size() >= 2601u && hasCenterSprite(t51),
            "51x51 preview must emit >=2601 tiles including interior center sprite");

    h.settings.setExactBrushSize(true);
    h.settings.setBrushSizeAxes(100, 100);
    h.preview.updateCursor({64, 64, 7});
    h.preview.prepare();
    const auto &t100 = h.preview.getPreviewTiles();
    require(t100.size() >= 10000u && hasCenterSprite(t100),
            "100x100 GroundBrush preview must emit >=10000 tiles including center sprite");

    h.settings.setDrawOnFloorBelow(true);
    h.settings.setFloorBelowOffsetX(0);
    h.settings.setFloorBelowOffsetY(0);
    h.preview.updateCursor({64, 64, 7});
    h.preview.prepare();
    size_t punchCount = 0;
    bool hasBelowSprite = false;
    for (const auto &pt : h.preview.getPreviewTiles()) {
      if (pt.is_floor_below_punch) ++punchCount;
      if (pt.relativePosition.z == 1 && !pt.items.empty()) hasBelowSprite = true;
    }
    require(punchCount == 10000u && hasBelowSprite,
            "100x100 floor-below preview must emit 10000 punch tiles and z+1 sprites");
    h.settings.setDrawOnFloorBelow(false);

    ::TestHarness::setTestBrush(h.ctrl, wall);
    h.preview.updateCursor({64, 64, 7});
    h.preview.prepare();
    const auto &wTiles = h.preview.getPreviewTiles();
    require(wTiles.size() == 396u,
            "100x100 WallBrush perimeter must emit exactly 396 tiles in O(N)");
    h.settings.setExactBrushSize(true);
    h.settings.setBrushSizeAxes(100, 100);
    ::TestHarness::setTestBrush(h.ctrl, wall);
    require(h.ctrl.applyBrush({64, 64, 7}), "100x100 WallBrush click must succeed in O(N)");
    size_t committedWalls = 0;
    for (int32_t y = 10; y <= 118; ++y)
      for (int32_t x = 10; x <= 118; ++x)
        if (const auto *t = h.map.getTile({x, y, 7}); t && t->getItemCount() > 0) ++committedWalls;
    require(committedWalls == 396u,
            "100x100 WallBrush click must commit exactly 396 perimeter wall tiles");
  }
}

} // namespace
