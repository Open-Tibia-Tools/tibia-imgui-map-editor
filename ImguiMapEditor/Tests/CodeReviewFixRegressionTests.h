#pragma once

#include "Services/ConfigService.h"
#include "Services/ConfigTomlAccess.h"
#include "Services/Map/Fill/GroundFillStrategy.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <toml++/toml.hpp>
#include <vector>

namespace {

inline void runCodeReviewFixRegressionTests(const std::filesystem::path &tempDir) {
  using namespace MapEditor;
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;
  using namespace MapEditor::Services::Autoborder;
  using namespace MapEditor::Services::Map;
  using namespace MapEditor::Services::Preview;

  auto makeDef = [](uint32_t id, ItemGroup grp, ItemFlag flags = ItemFlag::None,
                    int8_t topOrder = 0) {
    ItemType t;
    t.server_id = id;
    t.client_id = id;
    t.group = grp;
    t.flags = flags;
    t.always_on_top_order = topOrder;
    t.width = 1;
    t.height = 1;
    t.sprite_ids = {id};
    return t;
  };
  auto makeBorderBlock = [](uint32_t tplId, uint16_t base) {
    MapEditor::Brushes::BorderBlock blk;
    blk.setTemplateId(tplId);
    static constexpr EdgeType kEdges[12] = {
        EdgeType::N,   EdgeType::E,   EdgeType::S,   EdgeType::W,
        EdgeType::CNW, EdgeType::CNE, EdgeType::CSW, EdgeType::CSE,
        EdgeType::DNW, EdgeType::DNE, EdgeType::DSW, EdgeType::DSE};
    for (uint16_t i = 0; i < 12; ++i)
      blk.addItem(kEdges[i], static_cast<uint16_t>(base + i), 1);
    return blk;
  };
  auto addGround = [](BrushRegistry &reg, const char *name, uint16_t gid,
                      int zOrder, uint32_t tplId = 0, uint16_t bBase = 0) {
    auto ptr = std::make_unique<GroundBrush>(name, gid, reg);
    ptr->setZOrder(zOrder);
    ptr->addGroundItem(gid, 10);
    if (tplId != 0 && bBase != 0) {
      MapEditor::Brushes::BorderBlock blk;
      blk.setTemplateId(tplId);
      static constexpr EdgeType kEdges[12] = {
          EdgeType::N,   EdgeType::E,   EdgeType::S,   EdgeType::W,
          EdgeType::CNW, EdgeType::CNE, EdgeType::CSW, EdgeType::CSE,
          EdgeType::DNW, EdgeType::DNE, EdgeType::DSW, EdgeType::DSE};
      for (uint16_t i = 0; i < 12; ++i)
        blk.addItem(kEdges[i], static_cast<uint16_t>(bBase + i), 1);
      reg.registerBorderTemplate(tplId, blk);
      ptr->addBorderRule({.block = blk, .outer = true});
    }
    auto *raw = ptr.get();
    reg.addBrush(std::move(ptr));
    return raw;
  };

  // P1 #1: GroundFloodFill ignores enable_border_art & enable_edge_feathering
  // (both AutoBorder ON & OFF) while still honoring z_order_mode.
  for (const bool autoBorder : {true, false}) {
    BrushRegistry reg;
    auto *target = addGround(reg, "ff_target", 100, 10);
    auto *fill = addGround(reg, "ff_fill", 200, 5, 50, 5000);
    auto *high = addGround(reg, "ff_high", 300, 50, 51, 5100);
    ChunkedMap map;
    map.createNew(24, 24, 1098);
    for (int32_t y = 8; y <= 12; ++y)
      for (int32_t x = 8; x <= 12; ++x)
        target->placeGroundTile(*map.getOrCreateTile({x, y, 7}),
                                {.brushRegistry = &reg});
    high->placeGroundTile(*map.getOrCreateTile({10, 7, 7}),
                          {.brushRegistry = &reg});
    BrushSettingsService settings;
    settings.setAutoBorder(autoBorder);
    settings.updateExperimentalAutoborder([](auto &e) {
      e.setBorderArtEnabled(true);
      e.z_order_mode = ZOrderOverrideMode::ForceActiveBrushOnTop;
    });
    const auto &exp = settings.getExperimentalAutoborder();
    AutoborderEngine engine;
    History::HistoryManager hist;
    Fill::GroundFillStrategy fillStrategy;
    Fill::FillContext fillCtx{
        .map = &map,
        .registry = &reg,
        .brushSettings = &settings,
        .autoborderEngine = &engine,
        .brush = fill,
        .autoBorder = autoBorder,
        .experimentalConfig = &exp,
    };
    auto plan = fillStrategy.plan(fillCtx, {10, 10, 7}, {});
    const auto res = fillStrategy.apply(map, hist, fillCtx, std::move(plan));
    require(res.applied && res.affectedTiles == 25,
            "flood fill must fill all 25 contiguous tiles even with border_art=true");
    for (int32_t y = 8; y <= 12; ++y)
      for (int32_t x = 8; x <= 12; ++x)
        require(map.getTile({x, y, 7})->getGround()->getServerId() == 200,
                "flood fill must not replace region with a centroid stamp");
    if (autoBorder) {
      require(tileHasItem(map.getTile({10, 7, 7}), 5002),
              "flood fill must still honor z_order_mode=ForceActiveBrushOnTop");
    }
    settings.updateExperimentalAutoborder([](auto &e) {
      e.setEdgeFeatheringEnabled(true);
      e.edge_feathering_strength = 1.0f;
    });
    fillCtx.brush = target;
    auto planF = fillStrategy.plan(fillCtx, {10, 10, 7}, {});
    const auto resF = fillStrategy.apply(map, hist, fillCtx, std::move(planF));
    require(resF.applied && resF.affectedTiles == 25,
            "flood fill must not erode region when Smart-Auto feathering is ON");
    for (int32_t y = 8; y <= 12; ++y)
      for (int32_t x = 8; x <= 12; ++x)
        require(map.getTile({x, y, 7})->getGround()->getServerId() == 100,
                "flood fill with Smart-Auto must paint all 25 tiles");
  }

  // P1 #2: randomizeMap skips ground-equivalent border items, reports out_mutated_tiles,
  // supports undo/redo, and borderizeMap forwards experimental z_order_mode.
  {
    BrushRegistry reg;
    auto *b = addGround(reg, "rm_g", 100, 10, 60, 6000);
    b->addGroundItem(101, 10);
    b->addGroundItem(102, 10);
    {
      BorderBlock borderBlk;
      borderBlk.setGroup(60);
      borderBlk.setGroundEquivalent(100);
      borderBlk.addItem(EdgeType::N, 364, 1);
      reg.registerBorderBlockMetadata(borderBlk);
    }
    ChunkedMap map;
    map.createNew(20, 20, 1098);
    map.getOrCreateTile({5, 5, 7})->setGround(std::make_unique<Item>(364));
    for (int32_t x = 2; x <= 17; ++x)
      map.getOrCreateTile({x, 10, 7})->setGround(std::make_unique<Item>(100));
    History::HistoryManager hist;
    std::vector<Position> mutated;
    const size_t n =
        MapBorderizeService::randomizeMap(map, hist, reg, nullptr, &mutated);
    require(n > 0 && mutated.size() == n,
            "randomizeMap must report exact out_mutated_tiles count");
    require(map.getTile({5, 5, 7})->getGround()->getServerId() == 364,
            "randomizeMap must preserve ground-equivalent border item 364");
    const uint32_t beforeUndo = map.getTile(mutated.front())->getGround()->getServerId();
    require(!hist.undo(&map).empty() &&
                map.getTile(mutated.front())->getGround()->getServerId() == 100,
            "randomizeMap undo must restore original ground ID");
    require(!hist.redo(&map).empty() &&
                map.getTile(mutated.front())->getGround()->getServerId() == beforeUndo,
            "randomizeMap redo must restore randomized ground ID");
  }

  // P1 #3: Merged shared-template cluster keeps per-source ownerBrush & blocking guard.
  {
    ClientDataService cd;
    cd.getMutableItemDefinitionStore().setItems({
        makeDef(100, ItemGroup::Ground),
        makeDef(200, ItemGroup::Ground, ItemFlag::Unpassable),
        makeDef(300, ItemGroup::Ground),
    });
    BrushRegistry reg;
    reg.setClientDataService(&cd);
    auto shared = makeBorderBlock(77, 7700);
    reg.registerBorderTemplate(77, shared);

    auto *base = addGround(reg, "m_base", 100, 1);
    auto *blkLow = addGround(reg, "m_blk_low", 200, 10);
    auto *walkHigh = addGround(reg, "m_walk_high", 300, 30);
    MapEditor::Brushes::BorderBlock blkRule = *reg.getBorderTemplate(77);
    SpecificCaseBlock scA;
    scA.addMatchItem(7700);
    scA.addReplaceAction(7700, 7750);
    blkRule.addSpecificCase(scA);
    MapEditor::Brushes::BorderBlock walkRule = *reg.getBorderTemplate(77);
    blkLow->addBorderRule({.block = blkRule, .outer = true});
    walkHigh->addBorderRule({.block = walkRule, .outer = true});

    ChunkedMap map;
    map.createNew(16, 16, 1098);
    base->placeGroundTile(*map.getOrCreateTile({8, 8, 7}), {.brushRegistry = &reg});
    blkLow->placeGroundTile(*map.getOrCreateTile({8, 7, 7}), {.brushRegistry = &reg});
    walkHigh->placeGroundTile(*map.getOrCreateTile({7, 8, 7}), {.brushRegistry = &reg});
    walkHigh->placeGroundTile(*map.getOrCreateTile({9, 8, 7}), {.brushRegistry = &reg});
    base->rebuildTile(map, {8, 8, 7}, DrawContext{.brushRegistry = &reg});
    const Tile *t = map.getTile({8, 8, 7});
    require(!tileHasItem(t, 7708) && !tileHasItem(t, 7709),
            "merged cluster must suppress curved DNW+DNE when any source brush is blocking");
    // Direct test on extraSources param in tryResolveCurvedNarrowEdges.
    std::array<EdgeType, 4> edges{};
    uint8_t count = 0;
    const std::array<GroundBorderClusterSource, 1> extra{
        GroundBorderClusterSource{&blkRule, blkLow}};
    require(!tryResolveCurvedNarrowEdges(
                walkRule, TileNeighbor::North | TileNeighbor::West | TileNeighbor::East,
                edges, count, &cd, walkHigh, extra),
            "tryResolveCurvedNarrowEdges must check extraSources for blocking brushes");
    // Verify specificCase replaced 7700 -> 7750 and kept blkLow as ownerBrush (not walkHigh).
    bool foundReplacedOwnedByBlkLow = false;
    for (const auto &it : t->getItems()) {
      if (it && it->getServerId() == 7750 &&
          it->getOwnerBrushId() == reg.getBrushId(blkLow)) {
        foundReplacedOwnedByBlkLow = true;
      }
    }
    require(foundReplacedOwnedByBlkLow,
            "merged cluster must apply blkLow specific case with blkLow ownerBrushId");
  }

  // P1 #4 (RME parity contract): combined <match_item> + <match_group> keeps
  // the group-matched border unless <delete_borders/> (deleteAll) is set.
  {
    auto runCase = [&](bool deleteAll, const char *suffix) {
      BrushRegistry reg;
      auto *base = addGround(reg, (std::string("sc_base_") + suffix).c_str(), 100, 1);
      auto *nbrN = addGround(reg, (std::string("sc_nbrn_") + suffix).c_str(), 200, 10);
      auto *nbrS = addGround(reg, (std::string("sc_nbrs_") + suffix).c_str(), 201, 10);
      MapEditor::Brushes::BorderBlock blkN;
      blkN.setTemplateId(88);
      blkN.addItem(EdgeType::N, 8801, 1);
      SpecificCaseBlock sc;
      sc.setKeepBorder(false);
      sc.setDeleteAll(deleteAll);
      sc.addMatchItem(8801);
      sc.addMatchGroup(9, EdgeType::S);
      if (!deleteAll) {
        sc.addReplaceAction(8801, 8850);
      }
      blkN.addSpecificCase(sc);
      MapEditor::Brushes::BorderBlock blkS;
      blkS.setTemplateId(89);
      blkS.setGroup(9);
      blkS.addItem(EdgeType::S, 8802, 1);
      reg.registerBorderTemplate(88, blkN);
      reg.registerBorderTemplate(89, blkS);
      nbrN->addBorderRule({.block = blkN, .outer = true});
      nbrS->addBorderRule({.block = blkS, .outer = true});
      ChunkedMap map;
      map.createNew(12, 12, 1098);
      base->placeGroundTile(*map.getOrCreateTile({5, 5, 7}), {.brushRegistry = &reg});
      nbrN->placeGroundTile(*map.getOrCreateTile({5, 4, 7}), {.brushRegistry = &reg});
      nbrS->placeGroundTile(*map.getOrCreateTile({5, 6, 7}), {.brushRegistry = &reg});
      base->rebuildTile(map, {5, 5, 7}, DrawContext{.brushRegistry = &reg});
      return map.getTile({5, 5, 7}) ? std::vector<uint32_t>{
          [&]() {
            std::vector<uint32_t> out;
            for (const auto &it : map.getTile({5, 5, 7})->getItems())
              if (it) out.push_back(it->getServerId());
            return out;
          }()} : std::vector<uint32_t>{};
    };
    const auto keptIds = runCase(false, "keep");
    const auto hasId = [](const std::vector<uint32_t> &ids, uint32_t id) {
      return std::find(ids.begin(), ids.end(), id) != ids.end();
    };
    require(hasId(keptIds, 8850) && !hasId(keptIds, 8801) && hasId(keptIds, 8802),
            "RME parity: combined <match_item>+<match_group> without delete_borders must replace item and keep group border");
    const auto delIds = runCase(true, "del");
    require(!hasId(delIds, 8801) && !hasId(delIds, 8802),
            "delete_borders must delete both item-matched and group-matched borders");
  }

  // P1 #5 + P2: Invalid <specific> condition rejected; <optional id> keeps <specific>;
  // <enemy name="all"/> + <friend name="X"/> connects to X.
  {
    const auto xmlPath = tempDir / "cr_xml_rules.xml";
    std::ofstream out(xmlPath);
    out << R"(<?xml version="1.0"?>
<brushes>
  <brush name="xml_ally" type="ground" server_lookid="100" z-order="10">
    <item id="100" chance="10"/>
  </brush>
  <brush name="xml_test" type="ground" server_lookid="200" z-order="20">
    <item id="200" chance="10"/>
    <enemy name="all"/>
    <friend name="xml_ally"/>
    <border id="91" align="outer" to="all">
      <specific keep_border="false">
        <conditions>
          <match_item id="9101"/>
          <match_border id="99999" edge="n"/>
        </conditions>
        <actions><delete_borders/></actions>
      </specific>
    </border>
    <optional id="91">
      <specific keep_border="false">
        <conditions><match_item id="9101"/></conditions>
        <actions><delete_borders/></actions>
      </specific>
    </optional>
  </brush>
</brushes>)";
    out.close();

    BrushRegistry reg;
    MapEditor::Brushes::BorderBlock tpl91;
    tpl91.setTemplateId(91);
    tpl91.addItem(EdgeType::N, 9101, 1);
    tpl91.addItem(EdgeType::E, 9102, 1);
    reg.registerBorderTemplate(91, tpl91);
    MapEditor::Brushes::Xml::BrushXmlReader reader(
        MapEditor::Brushes::Xml::BrushXmlReader::Dependencies{.brushRegistry = &reg});
    require(reader.loadFile(xmlPath), "XML load failed");
    auto *ally = dynamic_cast<GroundBrush *>(reg.getBrush("xml_ally"));
    auto *testB = dynamic_cast<GroundBrush *>(reg.getBrush("xml_test"));
    require(ally && testB && !testB->getBorderRules().empty(), "XML brushes/rules missing");
    require(testB->getBorderRules().front().block.getSpecificCases().empty(),
            "specific block with invalid match_border must be rejected as a whole");
    require(testB->getOptionalBorder().has_value() &&
                testB->getOptionalBorder()->getSpecificCases().size() == 1,
            "<optional id='...'> must preserve nested <specific> cases");
    require(testB->connectsTo(ally) && !testB->isEnemyOf(ally),
            "explicit <friend name='xml_ally'/> must override <enemy name='all'/>");
  }

  // P1 #6 + P1 #7 + P2: large footprint preview O(N log N), contentRevision tracking,
  // PreviewOcclusionCollector skips technical items, seed stepping gates, carpet hollow
  // fusion, and StructureBarrierFilter topOrder==2 + 513x513 span.
  {
    BrushRegistry reg;
    auto *dirt = addGround(reg, "pv_dirt", 100, 10);
    EraserBrush eraser;
    ChunkedMap map;
    map.createNew(128, 128, 1098);
    BrushSettingsService settings;
    settings.setExactBrushSize(true);
    settings.setBrushSizeAxes(64, 64);
    AutoborderBrushPreviewProvider prov(&eraser, &settings, &map, &reg);
    prov.updateCursorPosition({64, 64, 7});
    prov.prepare();
    const auto &tiles = prov.getTiles();
    require(tiles.size() == 4096, "64x64 Eraser preview must emit 4096 unique tiles");
    const uint64_t rev1 = prov.getContentRevision();
    prov.prepare();
    require(prov.getTiles().size() == 4096 && prov.getContentRevision() == rev1,
            "idle getTiles() must keep contentRevision stable");
    prov.updateCursorPosition({65, 64, 7});
    prov.prepare();
    require(prov.getTiles().size() == 4096 && prov.getContentRevision() != rev1,
            "cursor move rebuild must bump contentRevision");

    // PreviewService generation mixes provider changes cleanly.
    PreviewService ps;
    auto p2 = std::make_unique<AutoborderBrushPreviewProvider>(dirt, &settings, &map, &reg);
    ps.setProvider(std::move(p2));
    const uint64_t psRev = ps.getContentRevision();
    require(psRev != 0, "PreviewService must expose non-zero contentRevision");
    ps.clearPreview();
    require(ps.getContentRevision() == 0, "cleared PreviewService revision must be 0");

    // PreviewOcclusionCollector skips technical/non-drawable preview items.
    ClientDataService cd;
    cd.getMutableItemDefinitionStore().setItems({
        makeDef(100, ItemGroup::Ground),
        makeDef(459, ItemGroup::None, ItemFlag::AlwaysOnBottom, 1), // technical-like
        makeDef(1025, ItemGroup::None, ItemFlag::Unpassable | ItemFlag::BlockMissiles, 2),
        makeDef(1026, ItemGroup::None, ItemFlag::Unpassable | ItemFlag::BlockMissiles, 3),
    });
    require(cd.getMutableItemDefinitionStore().updateItemByServerId(
                459, [](ItemType &techItem) {
                  techItem.width = 2;
                  techItem.height = 2;
                }),
            "Expected item 459 in regression catalog");
    TechnicalItemRegistry tech;
    {
      ConfigService techCfg;
      setConfigArray(techCfg, "technical_items.invisible_walls.server_ids",
                     toml::array{459});
      setConfigArray(techCfg, "technical_items.invisible_walls.client_ids",
                     toml::array{459});
      tech.loadFromConfig(techCfg);
    }
    auto *occMapTile = map.getOrCreateTile({11, 11, 7});
    occMapTile->addItem(std::make_unique<Item>(1025));
    PreviewTileData pvTile(0, 0, 0);
    pvTile.addItem(459, 1);
    PreviewOcclusionScratch scratch;
    collectPreviewSeOccluders({pvTile}, {10, 10, 7}, &map, &cd, scratch, &tech);
    require(scratch.occluders.empty(),
            "PreviewOcclusionCollector must ignore technical non-drawable preview items");

    // isSeedSteppingActive() gates feathering on autoBorder, strength > 0, !floorBelow.
    BrushController ctrl;
    History::HistoryManager hist;
    ctrl.initialize(&map, &hist, &cd);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&ps);
    ps.setProvider(std::make_unique<AutoborderBrushPreviewProvider>(dirt, &settings, &map, &reg, &cd));
    ::TestHarness::setTestBrush(ctrl, dirt);
    settings.updateExperimentalAutoborder([](auto &exp) {
      exp.setEdgeFeatheringEnabled(true);
      exp.edge_feathering_strength = 0.5f;
    });
    settings.setAutoBorder(true);
    settings.setDrawOnFloorBelow(false);
    require(ctrl.isSeedSteppingActive(), "feathering seed stepping active when enabled");
    settings.setAutoBorder(false);
    require(!ctrl.isSeedSteppingActive(), "feathering seed stepping off when AutoBorder=false");
    settings.setAutoBorder(true);
    settings.updateExperimentalAutoborder(
        [](auto &exp) { exp.edge_feathering_strength = 0.0f; });
    require(!ctrl.isSeedSteppingActive(), "feathering seed stepping off when strength=0");
    settings.updateExperimentalAutoborder(
        [](auto &exp) { exp.edge_feathering_strength = 0.5f; });
    settings.setDrawOnFloorBelow(true);
    require(!ctrl.isSeedSteppingActive(), "feathering seed stepping off when floor-below=true");

    // StructureBarrierFilter enforces topOrder==2 only.
    Tile top3Tile(Position{20, 20, 7});
    top3Tile.addItem(std::make_unique<Item>(1026));
    Tile top2Tile(Position{21, 20, 7});
    top2Tile.addItem(std::make_unique<Item>(1025));
    const bool top3Blocked =
        Services::Autoborder::isWallOrDoorBarrierTile(top3Tile, &reg, &cd);
    const bool top2Blocked =
        Services::Autoborder::isWallOrDoorBarrierTile(top2Tile, &reg, &cd);
    require(!top3Blocked && top2Blocked,
            "StructureBarrierFilter must treat topOrder==2 as wall barrier and ignore topOrder==3");

    // Carpet allowCore=false + autoBorderFuse=true preserves existing Center carpet.
    auto carpetPtr = std::make_unique<CarpetBrush>("cp_keep", 7200, reg);
    carpetPtr->addAlignedItem(EdgeType::Center, 7200, 10);
    carpetPtr->addAlignedItem(EdgeType::DNW, 7201, 10);
    carpetPtr->addAlignedItem(EdgeType::DNE, 7202, 10);
    carpetPtr->addAlignedItem(EdgeType::DSW, 7203, 10);
    carpetPtr->addAlignedItem(EdgeType::DSE, 7204, 10);
    auto *cp = carpetPtr.get();
    reg.addBrush(std::move(carpetPtr));
    ChunkedMap cMap;
    cMap.createNew(24, 24, 1098);
    cMap.getOrCreateTile({10, 10, 7})->addItem(std::make_unique<Item>(7200));
    settings.updateExperimentalAutoborder([](auto &e) {
      e.resetToStrictRmeParity();
      e.setBorderArtEnabled(true);
      e.border_art_allow_ground_core = false;
    });
    settings.setAutoBorder(true);
    DrawContext cpCtx{.brushSettings = &settings, .brushRegistry = &reg};
    std::vector<Position> vs;
    for (int32_t y = 9; y <= 12; ++y)
      for (int32_t x = 9; x <= 12; ++x) vs.emplace_back(x, y, 7);
    const auto cpDiffs =
        Services::Autoborder::planDualGridCarpetArtFromVertices(
            cMap, *cp, vs, settings.getExperimentalAutoborder(), cpCtx, 1u);
    for (const auto &d : cpDiffs) {
      if (d.position == Position{10, 10, 7}) {
        require(d.after && tileHasItem(d.after.get(), 7200),
                "Carpet allowCore=false with autoBorderFuse must preserve existing Center carpet");
      }
    }
  }
}

} // namespace
