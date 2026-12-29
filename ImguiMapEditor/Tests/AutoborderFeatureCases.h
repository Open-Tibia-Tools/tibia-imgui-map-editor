#pragma once

#include "Brushes/BrushFloorBelowOps.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderFootprintOps.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"
#include "Services/Autoborder/StructureBarrierFilter.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "UI/Helpers/BrushToolOptionsModel.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <queue>
#include <set>
#include <vector>

namespace {

inline void runAutoborderFeatureCases() {
  using namespace MapEditor;
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;
  using namespace MapEditor::Services::Autoborder;
  using namespace MapEditor::Services::Preview;

  auto makeDef = [](uint32_t sid, ItemGroup grp, ItemFlag flags = ItemFlag::None,
                    int8_t topOrder = 0, ItemTypeEnum typeEnum = ItemTypeEnum::None) {
    ItemType def;
    def.server_id = sid;
    def.client_id = sid;
    def.group = grp;
    def.flags = flags;
    def.always_on_top_order = topOrder;
    def.item_type = typeEnum;
    def.name = "it_" + std::to_string(sid);
    return def;
  };

  auto checkPreviewMatchesCommit = [&](TestHarness &h, const Position &cursor,
                                       const char *label) {
    h.preview.updateCursor(cursor);
    h.preview.prepare();
    const auto &tiles = h.preview.getPreviewTiles();
    std::map<Position, std::vector<uint32_t>> expected;
    for (const auto &pt : tiles) {
      if (pt.is_floor_below_punch) continue;
      const Position absPos{cursor.x + pt.relativePosition.x,
                            cursor.y + pt.relativePosition.y,
                            static_cast<int16_t>(cursor.z + pt.relativePosition.z)};
      if (!pt.items.empty()) {
        for (const auto &it : pt.items) expected[absPos].push_back(it.itemId);
      }
    }
    require(h.ctrl.applyBrush(cursor), std::string(label) + " commit failed");
    for (const auto &[pos, ids] : expected) {
      require(tileIds(h.map.getTile(pos)) == ids,
              std::string(label) + " preview/commit mismatch");
    }
  };

  auto is4Connected = [](const std::vector<Position> &pts) -> bool {
    if (pts.size() <= 1) return true;
    std::set<Position> s(pts.begin(), pts.end());
    std::set<Position> vis{pts.front()};
    std::queue<Position> q;
    q.push(pts.front());
    static constexpr int32_t kD[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
    while (!q.empty()) {
      const Position cur = q.front(); q.pop();
      for (const auto &d : kD) {
        const Position nb{cur.x + d[0], cur.y + d[1], cur.z};
        if (s.contains(nb) && vis.insert(nb).second) q.push(nb);
      }
    }
    return vis.size() == s.size();
  };

  auto makeSquareStamp = [](Position center, int span) {
    std::vector<Position> out;
    const int half = span / 2;
    for (int y = -half; y < span - half; ++y)
      for (int x = -half; x < span - half; ++x)
        out.push_back({center.x + x, center.y + y, center.z});
    return out;
  };

  auto makeBorderBlock = [](uint32_t id, uint16_t base) {
    BorderBlock blk;
    blk.setTemplateId(id);
    static constexpr EdgeType kEdges[12] = {
        EdgeType::N, EdgeType::E, EdgeType::S, EdgeType::W,
        EdgeType::CNW, EdgeType::CNE, EdgeType::CSW, EdgeType::CSE,
        EdgeType::DNW, EdgeType::DNE, EdgeType::DSW, EdgeType::DSE};
    for (uint16_t i = 0; i < 12; ++i) blk.addItem(kEdges[i], static_cast<uint16_t>(base + i), 1);
    return blk;
  };

  // 1. Settings defaults, clamping, 100x100 axis limits, and %TEMP% persistence.
  {
    BrushSettingsService s;
    require(!s.getAlwaysApplyOptionalBorder(), "default always apply optional border must be false");
    require(!s.getProtectWalls() && !s.getProtectMountains(), "structure protection defaults must be false");
    s.setExactBrushSize(true);
    s.setBrushSizeAxes(2, 2);
    auto fp2 = s.getBrushFootprint();
    require(fp2.min_offset_x == -1 && fp2.max_offset_x == 0, "2x2 exact must center to -1..0");
    s.setBrushSizeAxes(4, 4);
    auto fp4 = s.getBrushFootprint();
    require(fp4.min_offset_x == -2 && fp4.max_offset_x == 1, "4x4 exact must center to -2..1");
    s.setBrushSizeAxes(100, 100);
    auto fp100 = s.getBrushFootprint();
    require(s.getEffectiveAxisSpanX() == 100 && s.getEffectiveAxisSpanY() == 100 &&
                fp100.min_offset_x == -50 && fp100.max_offset_x == 49,
            "exact mode must allow centered 100x100 (-50..49)");
    s.setBrushSizeAxes(80, 80);
    s.setExactBrushSize(false);
    require(s.getBrushSizeX() == 50 && s.getBrushSizeY() == 50 &&
                s.getEffectiveAxisSpanX() == 101 && s.getEffectiveAxisSpanY() == 101,
            "switching exact 80 -> radius must clamp to 50 (span 101)");
    s.setBrushSizeAxes(99, 99);
    require(s.getBrushSizeX() == 50 && s.getBrushSizeY() == 50,
            "radius mode must clamp to 50");

    const auto tmpPath = std::filesystem::temp_directory_path() / "tme_autoborder_features_settings_test.toml";
    struct Guard { const std::filesystem::path &p; ~Guard() { std::error_code e; std::filesystem::remove(p, e); } } g{tmpPath};
    std::error_code ec; std::filesystem::remove(tmpPath, ec);
    s.setAlwaysApplyOptionalBorder(true); s.setProtectWalls(true); s.setProtectMountains(true);
    { ConfigService w; w.setConfigPath(tmpPath); s.saveToConfig(w); }
    BrushSettingsService loaded;
    { ConfigService r; r.setConfigPath(tmpPath); require(r.load(), "autoborder features tmp cfg load failed"); loaded.loadFromConfig(r); }
    require(loaded.getAlwaysApplyOptionalBorder(),
            "always_apply_optional_border must persist round-trip");
    require(loaded.getProtectWalls() && loaded.getProtectMountains(),
            "protect_walls / protect_mountains must persist round-trip");
  }

  // 2. Always Apply Optional Border (ON vs OFF) + Preview == Commit.
  {
    auto setupOptMap = [&](TestHarness &h, bool alwaysApply) -> GroundBrush * {
      auto *mtn = makeGroundBrush(h.reg, "w17_mtn", 919, 9900);
      auto opt = makeBorderBlock(52, 6720);
      h.reg.registerBorderTemplate(52, opt);
      mtn->setOptionalBorder(*h.reg.getBorderTemplate(52), false);
      auto *grass = makeGroundBrush(h.reg, "w17_grass", 4526, 100);
      for (int32_t x = 10; x <= 29; ++x) placeGround(h.map, h.reg, mtn, {x, 20, 7});
      for (int32_t y = 10; y <= 29; ++y)
        for (int32_t x = 10; x <= 29; ++x)
          if (y != 20) placeGround(h.map, h.reg, grass, {x, y, 7});
      h.map.markChanged();
      h.settings.setAlwaysApplyOptionalBorder(alwaysApply);
      h.settings.setExactBrushSize(true);
      h.settings.setBrushSizeAxes(20, 1);
      ::TestHarness::setTestBrush(h.ctrl, grass);
      return grass;
    };

    TestHarness hOn(48, 0);
    setupOptMap(hOn, true);
    hOn.preview.rerollSeed();
    checkPreviewMatchesCommit(hOn, {20, 21, 7}, "opt border ON");
    int countOn = 0;
    for (int32_t x = 10; x <= 29; ++x)
      if (const auto *t = hOn.map.getTile({x, 21, 7}); t && t->hasOptionalBorder()) ++countOn;
    require(countOn == 20, "always_apply_optional_border=true must apply to all 20 eligible tiles");

    TestHarness hOff(48, 0);
    setupOptMap(hOff, false);
    hOff.ctrl.applyBrush({20, 21, 7});
    int countOff = 0;
    for (int32_t x = 10; x <= 29; ++x)
      if (const auto *t = hOff.map.getTile({x, 21, 7}); t && t->hasOptionalBorder()) ++countOff;
    require(countOff == 0, "always_apply_optional_border=false must not auto-apply optional borders");

    // Floor-below preview == commit with always_apply_optional_border=true
    TestHarness hFb(48, 0);
    auto *mtnFb = makeGroundBrush(hFb.reg, "w17_fb_mtn", 919, 9900);
    auto optFb = makeBorderBlock(52, 6720);
    hFb.reg.registerBorderTemplate(52, optFb);
    mtnFb->setOptionalBorder(*hFb.reg.getBorderTemplate(52), false);
    auto *cave = makeGroundBrush(hFb.reg, "w17_fb_cave", 351, 200);
    for (int32_t x = 10; x <= 29; ++x) {
      placeGround(hFb.map, hFb.reg, mtnFb, {x, 20, 8});
      placeGround(hFb.map, hFb.reg, cave, {x, 21, 7});
    }
    hFb.settings.setExactBrushSize(true);
    hFb.settings.setBrushSizeAxes(16, 1);
    hFb.settings.setAlwaysApplyOptionalBorder(true);
    hFb.settings.setDrawOnFloorBelow(true);
    hFb.settings.setFloorBelowOffsetX(0);
    hFb.settings.setFloorBelowOffsetY(0);
    ::TestHarness::setTestBrush(hFb.ctrl, cave);
    hFb.preview.rerollSeed();
    checkPreviewMatchesCommit(hFb, {20, 21, 7}, "floor-below opt border ON");
    int countFb = 0;
    for (int32_t x = 10; x <= 29; ++x)
      if (const auto *t = hFb.map.getTile({x, 21, 8}); t && t->hasOptionalBorder()) ++countFb;
    require(countFb == 16, "floor-below always_apply_optional_border=true must apply to all 16 eligible tiles");
  }

  // 3. Smart-Auto drag continuity (zero sliced parallel strips) + Undo/Redo.
  {
    TestHarness h(64, 4); // 9x9
    auto *grass = makeGroundBrush(h.reg, "w17_drag_grass", 4526, 100);
    h.settings.updateExperimentalAutoborder([](auto &exp) {
      exp.setEdgeFeatheringEnabled(true);
      exp.edge_feathering_strength = 0.70f;
      exp.edge_feathering_scale = 2;
      exp.edge_feathering_auto_reroll = false;
    });
    ::TestHarness::setTestBrush(h.ctrl, grass);
    h.preview.rerollSeed();
    auto relPreview = [&](Position c) {
      h.preview.updateCursor(c);
      h.preview.prepare();
      std::vector<Position> out; for (const auto &pt : h.preview.getPreviewTiles()) out.push_back(pt.relativePosition);
      std::sort(out.begin(), out.end()); return out;
    };
    require(relPreview({20, 20, 7}) == relPreview({21, 20, 7}),
            "Smart-Auto preview must stay identical relative to cursor while hovering");

    h.ctrl.beginStroke();
    for (int32_t x = 20; x <= 30; ++x) h.ctrl.continueStroke({x, 20, 7});
    require(h.ctrl.endStroke(), "Smart-Auto drag stroke must commit");

    std::vector<Position> painted;
    for (int32_t y = 10; y <= 30; ++y)
      for (int32_t x = 10; x <= 40; ++x)
        if (const auto *t = h.map.getTile({x, y, 7}); t && t->hasGround())
          painted.push_back({x, y, 7});
    require(!painted.empty() && is4Connected(painted),
            "Smart-Auto drag from (20,20) to (30,20) must form a single 4-connected corridor");
    int32_t minX = painted.front().x, maxX = minX;
    for (const auto &p : painted) { minX = std::min(minX, p.x); maxX = std::max(maxX, p.x); }
    require(minX <= 20 && maxX >= 30, "Smart-Auto drag must span the dragged range");

    require(!h.history.undo(&h.map).empty(), "Smart-Auto drag undo failed");
    for (const auto &p : painted)
      require(!h.map.getTile(p) || !h.map.getTile(p)->hasGround(), "undo must clear dragged tiles");
    require(!h.history.redo(&h.map).empty(), "Smart-Auto drag redo failed");
    for (const auto &p : painted)
      require(h.map.getTile(p) && h.map.getTile(p)->hasGround(), "redo must restore dragged tiles");
  }

  // 4. True scaling of Smart-Auto & Raw-Shape past old 15-span / 24-vertex caps.
  {
    const std::array<int, 4> spans{9, 19, 31, 51};
    size_t prevFeatherCount = 0;
    size_t prevMicroVerts = 0;
    size_t prevVeinVerts = 0;
    for (int span : spans) {
      const auto stamp = makeSquareStamp({100, 100, 7}, span);
      const auto f = applyOrganicFeathering(stamp, 777u, 0.70f, 2);
      require(!f.empty() && is4Connected(f), "feathered shape must be 4-connected at all spans");
      require(f.size() > prevFeatherCount, "Smart-Auto area must scale monotonically with brush span");
      prevFeatherCount = f.size();
      const auto micro = generateBorderArtStampVertices({100, 100, 7}, stamp, 777u, BorderArtStampPattern::MicroPatch);
      const auto vein = generateBorderArtStampVertices({100, 100, 7}, stamp, 777u, BorderArtStampPattern::BranchingVein);
      require(micro.size() >= prevMicroVerts && vein.size() >= prevVeinVerts,
              "Raw-Shape stamp vertices must scale monotonically");
      prevMicroVerts = micro.size();
      prevVeinVerts = vein.size();
    }
    require(prevMicroVerts > 24 && prevVeinVerts > 22,
            "Raw-Shape must scale cleanly past old 24-vertex / 22-spine caps");

    // 7x7 Smart-Auto: distinct Wave 1 vs Wave 4, non-boxy (<24 tiles), 4-connected + 2x2 valid.
    const auto stamp7 = makeSquareStamp({50, 50, 7}, 7);
    bool waveDiff = false, nonBoxy = false;
    for (uint32_t seed = 1u; seed <= 16u; ++seed) {
      const auto w1 = applyOrganicFeathering(stamp7, seed, 1.0f, 1);
      const auto w4 = applyOrganicFeathering(stamp7, seed, 1.0f, 4);
      require(!w1.empty() && is4Connected(w1) && !w4.empty() && is4Connected(w4),
              "7x7 Smart-Auto must stay non-empty and 4-connected across waves");
      if (w1 != w4) waveDiff = true;
      if (w1.size() < 24u || w4.size() < 24u) nonBoxy = true;
    }
    require(waveDiff && nonBoxy,
            "7x7 Smart-Auto must differentiate Wave 1 vs Wave 4 and avoid solid 5x5 boxes");
    for (const int span : {3, 7, 13}) {
      auto relAt = [&](Position c) {
        auto out = applyOrganicFeathering(makeSquareStamp(c, span), 42u, 0.70f, 2);
        for (auto &p : out) p = {p.x - c.x, p.y - c.y, 0};
        std::sort(out.begin(), out.end()); return out;
      };
      const auto ref = relAt({20, 20, 7});
      for (const Position c : {Position{21, 20, 7}, {137, 89, 8}, {-15, -27, 6}})
        require(relAt(c) == ref, "Smart-Auto must be translation- and floor-invariant");
    }
  }

  // 5. Wall/Building Protection (protectWalls=true, no house_id).
  {
    ClientDataService cd;
    std::vector<ItemType> defs;
    defs.push_back(makeDef(407, ItemGroup::Ground));
    defs.push_back(makeDef(4526, ItemGroup::Ground));
    defs.push_back(makeDef(101, ItemGroup::Ground));
    defs.push_back(makeDef(1025, ItemGroup::None,
                           ItemFlag::Unpassable | ItemFlag::BlockMissiles | ItemFlag::AlwaysOnBottom, 2));
    defs.push_back(makeDef(1265, ItemGroup::None, ItemFlag::Unpassable | ItemFlag::AlwaysOnBottom, 2));
    defs.push_back(makeDef(1209, ItemGroup::Door, ItemFlag::Unpassable, 0, ItemTypeEnum::Door));
    defs.push_back(makeDef(873, ItemGroup::None,
                           ItemFlag::Unpassable | ItemFlag::BlockMissiles | ItemFlag::AlwaysOnBottom, 2));
    for (uint32_t id = 3000; id <= 3011; ++id)
      defs.push_back(makeDef(id, ItemGroup::None, ItemFlag::AlwaysOnBottom, 1));
    cd.getMutableItemDefinitionStore().setItems(std::move(defs));

    TestHarness h(48, 3); // 7x7
    h.reg.setClientDataService(&cd);
    h.ctrl.initialize(&h.map, &h.history, &cd);
    auto *marble = makeGroundBrush(h.reg, "w17_marble", 407, 10);
    auto *grass = makeGroundBrush(h.reg, "w17_grass_w", 4526, 20);
    auto *dirt = makeGroundBrush(h.reg, "w17_dirt_w", 101, 30, 3000, true, true);
    auto wallPtr = std::make_unique<WallBrush>("w17_wall", 1025, h.reg);
    wallPtr->addWallItem(WallAlign::Vertical, 1025, 10);
    auto *wall = wallPtr.get();
    h.reg.addBrush(std::move(wallPtr));
    h.reg.registerItemBinding(1025, wall);
    h.reg.registerItemBinding(1265, wall); // window belongs to WallBrush <door> in brushes.xml
    auto doorPtr = std::make_unique<DoorBrush>("w17_door", 1209, DoorType::Normal, h.reg);
    auto *door = doorPtr.get();
    h.reg.addBrush(std::move(doorPtr));
    h.reg.registerItemBinding(1209, door);
    auto carpetPtr = std::make_unique<CarpetBrush>("w17_carpet", 4100, h.reg);
    carpetPtr->addAlignedItem(EdgeType::Center, 4100, 10);
    carpetPtr->addAlignedItem(EdgeType::DNW, 4101, 10); carpetPtr->addAlignedItem(EdgeType::DNE, 4102, 10);
    carpetPtr->addAlignedItem(EdgeType::DSW, 4103, 10); carpetPtr->addAlignedItem(EdgeType::DSE, 4104, 10);
    auto *carpet = carpetPtr.get();
    h.reg.addBrush(std::move(carpetPtr));
    {
      BorderBlock cliffBlk;
      cliffBlk.setGroup(3);
      cliffBlk.addItem(EdgeType::E, 873, 1);
      h.reg.registerBorderBlockMetadata(cliffBlk);
    }

    auto resetRoom = [&]() {
      h.map.clear();
      for (int32_t y = 10; y <= 30; ++y) {
        for (int32_t x = 10; x <= 30; ++x)
          placeGround(h.map, h.reg, (x <= 20) ? marble : grass, {x, y, 7});
        auto *wt = h.map.getTile({20, y, 7});
        if (y == 19) wt->addItem(h.reg.createItem(1265));      // window
        else if (y == 21) wt->addItem(h.reg.createItem(1209)); // door
        else wt->addItem(h.reg.createItem(1025));              // wall
      }
      h.map.getTile({24, 20, 7})->addItem(h.reg.createItem(873)); // cliff border != wall
      h.map.markChanged();
    };

    h.settings.setProtectWalls(true);
    h.settings.setProtectMountains(false);
    require(UI::BrushToolOptionsModel::hasStructureProtectionControls(dirt) &&
                UI::BrushToolOptionsModel::hasStructureProtectionControls(carpet),
            "Structure protection controls must show for Ground & Carpet");

    resetRoom();
    ::TestHarness::setTestBrush(h.ctrl, dirt);
    checkPreviewMatchesCommit(h, {22, 20, 7}, "protectWalls normal ground");
    for (int32_t y = 17; y <= 23; ++y)
      for (int32_t x = 17; x <= 20; ++x)
        require(h.map.getTile({x, y, 7})->getGround()->getServerId() == 407,
                "protectWalls must keep wall/indoor marble intact");
    require(h.map.getTile({24, 20, 7})->getGround()->getServerId() == 101,
            "protectWalls alone must NOT block registered cliff border 873");

    resetRoom();
    h.preview.updateCursor({20, 20, 7});
    h.preview.prepare();
    require(h.preview.getPreviewTiles().empty(), "wall-anchored preview must be empty");
    require(!h.ctrl.applyBrush({20, 20, 7}), "wall-anchored commit must not mutate");

    resetRoom();
    checkPreviewMatchesCommit(h, {18, 20, 7}, "protectWalls indoor anchor");
    require(h.map.getTile({19, 20, 7})->getGround()->getServerId() == 101 &&
                h.map.getTile({20, 20, 7})->getGround()->getServerId() == 407 &&
                h.map.getTile({21, 20, 7})->getGround()->getServerId() == 4526,
            "protectWalls indoor anchor must stay inside room");

    resetRoom();
    h.settings.updateExperimentalAutoborder([](auto &exp) {
      exp.setEdgeFeatheringEnabled(true);
      exp.edge_feathering_strength = 0.6f;
      exp.edge_feathering_auto_reroll = false;
    });
    checkPreviewMatchesCommit(h, {22, 20, 7}, "protectWalls Smart-Auto");
    for (int32_t y = 15; y <= 25; ++y)
      for (int32_t x = 15; x <= 20; ++x)
        require(h.map.getTile({x, y, 7})->getGround()->getServerId() == 407,
                "Smart-Auto must not leak through wall/window/door");

    resetRoom();
    h.settings.updateExperimentalAutoborder([](auto &exp) {
      exp.setBorderArtEnabled(true);
      exp.border_art_auto_reroll = false;
    });
    checkPreviewMatchesCommit(h, {22, 20, 7}, "protectWalls Raw-Shape");
    for (int32_t y = 15; y <= 25; ++y)
      for (int32_t x = 15; x <= 20; ++x)
        require(h.map.getTile({x, y, 7})->getGround()->getServerId() == 407 &&
                    h.map.getTile({x, y, 7})->getItemCount() == (x == 20 ? 1u : 0u),
                "Raw-Shape must not leak through wall/window/door");

    resetRoom();
    h.settings.resetExperimentalAutoborder();
    ::TestHarness::setTestBrush(h.ctrl, carpet);
    checkPreviewMatchesCommit(h, {22, 20, 7}, "protectWalls Carpet");
    for (int32_t y = 15; y <= 25; ++y)
      for (int32_t x = 15; x <= 19; ++x)
        require(h.map.getTile({x, y, 7})->getItemCount() == 0,
                "Carpet must not leak inside room");
  }

  // 6. Mountain/Cliff Protection (protectMountains=true).
  {
    ClientDataService cd;
    std::vector<ItemType> defs;
    defs.push_back(makeDef(919, ItemGroup::Ground, ItemFlag::Unpassable | ItemFlag::BlockMissiles, 0));
    defs.push_back(makeDef(4526, ItemGroup::Ground));
    defs.push_back(makeDef(101, ItemGroup::Ground));
    defs.push_back(makeDef(4608, ItemGroup::Ground, ItemFlag::Unpassable, 0));
    defs.push_back(makeDef(598, ItemGroup::Ground, ItemFlag::Unpassable, 0));
    defs.push_back(makeDef(873, ItemGroup::None,
                           ItemFlag::Unpassable | ItemFlag::BlockMissiles | ItemFlag::AlwaysOnBottom, 2));
    defs.push_back(makeDef(874, ItemGroup::None,
                           ItemFlag::Unpassable | ItemFlag::BlockMissiles | ItemFlag::AlwaysOnBottom, 2));
    for (uint32_t id = 3100; id <= 3111; ++id)
      defs.push_back(makeDef(id, ItemGroup::None, ItemFlag::AlwaysOnBottom, 1));
    cd.getMutableItemDefinitionStore().setItems(std::move(defs));

    TestHarness h(48, 3);
    h.reg.setClientDataService(&cd);
    h.ctrl.initialize(&h.map, &h.history, &cd);
    auto *mtn = makeGroundBrush(h.reg, "w17_pmtn", 919, 9900);
    auto *grass = makeGroundBrush(h.reg, "w17_pgrass", 4526, 100);
    auto *water = makeGroundBrush(h.reg, "w17_pwater", 4608, 120);
    auto *lava = makeGroundBrush(h.reg, "w17_plava", 598, 150);
    auto *dirt = makeGroundBrush(h.reg, "w17_pdirt", 101, 200, 3100, true, true);
    {
      BorderBlock cliffBlk;
      cliffBlk.setGroup(3);
      cliffBlk.addItem(EdgeType::E, 873, 1);
      cliffBlk.addItem(EdgeType::S, 874, 1);
      h.reg.registerBorderBlockMetadata(cliffBlk);
    }

    for (int32_t y = 14; y <= 26; ++y)
      for (int32_t x = 14; x <= 26; ++x)
        placeGround(h.map, h.reg, grass, {x, y, 7});
    placeGround(h.map, h.reg, mtn, {20, 20, 7});
    h.map.getTile({21, 20, 7})->addItem(h.reg.createItem(873));
    h.map.getTile({20, 21, 7})->addItem(h.reg.createItem(874));
    placeGround(h.map, h.reg, water, {19, 20, 7});
    placeGround(h.map, h.reg, lava, {20, 19, 7});
    h.map.markChanged();

    h.settings.setProtectMountains(true);
    ::TestHarness::setTestBrush(h.ctrl, dirt);
    checkPreviewMatchesCommit(h, {20, 20, 7}, "protectMountains dirt");
    require(h.map.getTile({20, 20, 7})->getGround()->getServerId() == 919,
            "protectMountains must preserve 919 ground");
    require(hasItemId(h.map.getTile({21, 20, 7}), 873) && hasItemId(h.map.getTile({20, 21, 7}), 874),
            "protectMountains must preserve 873/874 cliff borders");
    require(h.map.getTile({19, 20, 7})->getGround()->getServerId() == 101 &&
                h.map.getTile({20, 19, 7})->getGround()->getServerId() == 101,
            "protectMountains must NOT block water or lava (no BlockMissiles)");

    ::TestHarness::setTestBrush(h.ctrl, mtn);
    require(h.ctrl.applyBrush({22, 22, 7}) &&
                h.map.getTile({22, 22, 7})->getGround()->getServerId() == 919,
            "mountain brush must override protectMountains");
  }

  // 7. Unlimited live preview at 31x31, 51x51, and 100x100 Raw-Shape.
  {
    TestHarness h(128, 15); // radius 15 -> 31x31 (961 tiles > old 512 cap!)
    auto *dirt = makeGroundBrush(h.reg, "w17_big_dirt", 101, 200, 3200, true, true);
    ::TestHarness::setTestBrush(h.ctrl, dirt);
    h.preview.updateCursor({64, 64, 7});
    h.preview.prepare();
    auto hasRealSprite = [](const std::vector<PreviewTileData> &tiles) {
      return std::any_of(tiles.begin(), tiles.end(), [](const auto &t) { return !t.items.empty(); });
    };
    require(hasRealSprite(h.preview.getPreviewTiles()),
            "31x31 preview must emit real sprite items (not empty outline box)");
    h.settings.setStandardSize(25); // 51x51 (2601 tiles)
    h.preview.updateCursor({64, 64, 7});
    h.preview.prepare();
    require(hasRealSprite(h.preview.getPreviewTiles()),
            "51x51 preview must emit real sprite items");
    h.settings.setExactBrushSize(true);
    h.settings.setBrushSizeAxes(100, 100);
    h.settings.updateExperimentalAutoborder([](auto &exp) { exp.setBorderArtEnabled(true); });
    h.preview.updateCursor({64, 64, 7});
    h.preview.prepare();
    require(hasRealSprite(h.preview.getPreviewTiles()),
            "100x100 Raw-Shape preview must emit real sprite items");
  }
}

} // namespace
