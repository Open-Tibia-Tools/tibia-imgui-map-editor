#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/DoodadAlternative.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Tileset/Tileset.h"
#include "IO/ItemXmlReader.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/ItemDefinitionResolver.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "Tests/TestEntry.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Services;
using namespace MapEditor::UI;

namespace {

void require(bool condition, std::string_view message) {
  if (!condition) throw std::runtime_error(std::string(message));
}

struct ScopedTempFile {
  std::filesystem::path path;
  explicit ScopedTempFile(std::filesystem::path p) : path(std::move(p)) {}
  ~ScopedTempFile() { std::error_code ec; std::filesystem::remove(path, ec); }
};

std::filesystem::path makeTempPath(std::string_view stem, std::string_view ext) {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  return std::filesystem::temp_directory_path() /
         (std::string(stem) + "_" + std::to_string(stamp) + std::string(ext));
}

void testJustifiedGridGeometry() {
  const auto single = computeJustifiedGridColumns(60, 36, 4);
  require(single.columns == 1 && single.marginX == 12 &&
              single.baseGap == 0 && single.extraPixels == 0,
          "Single-column centered geometry mismatch");
  require(justifiedColumnX(single, 0) == 12 && justifiedColumnX(single, -3) == 12,
          "Single-column justifiedColumnX mismatch");

  const auto narrow = computeJustifiedGridColumns(20, 36, 4);
  require(narrow.columns == 1 && narrow.marginX == 4,
          "Narrow viewport should clamp marginX to minSpacing");

  // viewport=130, cell=36, spacing=4 -> cols=3, totalInnerGap=14 -> baseGap=7, extra=0
  const auto even = computeJustifiedGridColumns(130, 36, 4);
  require(even.columns == 3 && even.marginX == 4 && even.baseGap == 7 &&
              even.extraPixels == 0,
          "Even multi-column geometry mismatch");
  require(justifiedColumnX(even, 0) == 4 && justifiedColumnX(even, 1) == 47 &&
              justifiedColumnX(even, 2) == 90 &&
              justifiedColumnX(even, 2) + even.cellWidth == 130 - even.marginX,
          "Even multi-column column positions mismatch");

  // viewport=175, cell=36, spacing=4 -> cols=4, totalInnerGap=23 -> baseGap=7, extra=2
  const auto extra = computeJustifiedGridColumns(175, 36, 4);
  require(extra.columns == 4 && extra.baseGap == 7 && extra.extraPixels == 2,
          "Remainder multi-column geometry mismatch");
  const int x0 = justifiedColumnX(extra, 0);
  const int x1 = justifiedColumnX(extra, 1);
  const int x2 = justifiedColumnX(extra, 2);
  const int x3 = justifiedColumnX(extra, 3);
  require(x0 == 4 && (x1 - (x0 + 36)) == 8 && (x2 - (x1 + 36)) == 8 &&
              (x3 - (x2 + 36)) == 7 && (x3 + 36) == 175 - extra.marginX,
          "extraPixels distribution or right margin symmetry mismatch");
}

void testDogEarAndCategoryLabels() {
  struct Mapping { BrushType type; PaletteDogEarCategory cat; std::string_view label; };
  constexpr std::array<Mapping, 17> kAllTypes{{
      {BrushType::Raw, PaletteDogEarCategory::DefaultRaw, "RAW Item"},
      {BrushType::Doodad, PaletteDogEarCategory::Doodad, "Doodad"},
      {BrushType::Ground, PaletteDogEarCategory::Ground, "Ground"},
      {BrushType::Wall, PaletteDogEarCategory::Wall, "Wall"},
      {BrushType::WallDecoration, PaletteDogEarCategory::WallDecoration, "Wall Decoration"},
      {BrushType::Table, PaletteDogEarCategory::Table, "Table"},
      {BrushType::Carpet, PaletteDogEarCategory::Carpet, "Carpet"},
      {BrushType::Door, PaletteDogEarCategory::Door, "Door"},
      {BrushType::Creature, PaletteDogEarCategory::DefaultRaw, "Creature"},
      {BrushType::Spawn, PaletteDogEarCategory::DefaultRaw, "Spawn"},
      {BrushType::House, PaletteDogEarCategory::DefaultRaw, "House"},
      {BrushType::HouseExit, PaletteDogEarCategory::DefaultRaw, "House Exit"},
      {BrushType::Waypoint, PaletteDogEarCategory::DefaultRaw, "Waypoint"},
      {BrushType::Flag, PaletteDogEarCategory::DefaultRaw, "Zone Flag"},
      {BrushType::OptionalBorder, PaletteDogEarCategory::Ground, "Optional Border"},
      {BrushType::Eraser, PaletteDogEarCategory::DefaultRaw, "Eraser"},
      {BrushType::Placeholder, PaletteDogEarCategory::DefaultRaw, "Placeholder"},
  }};
  for (const auto &m : kAllTypes) {
    require(classifyBrushDogEarCategory(m.type) == m.cat, "Dog-ear category mismatch");
    require(std::string_view(brushCategoryLabel(m.type)) == m.label, "Category label mismatch");
  }
  require(dogEarTriangleSize(32.0f) == 6.0f && dogEarTriangleSize(48.0f) == 7.0f &&
              dogEarTriangleSize(64.0f) == 8.0f && dogEarTriangleSize(96.0f) == 10.0f &&
              dogEarTriangleSize(128.0f) == 12.0f,
          "dogEarTriangleSize progression mismatch");
}

void testDisplayMetaResolution() {
  ClientDataService clientData;
  auto pushItem = [&](uint16_t sid, uint16_t cid, std::string name,
                      ItemFlag flag = ItemFlag::None) {
    ItemType it;
    it.server_id = sid; it.client_id = cid; it.name = std::move(name);
    if (flag != ItemFlag::None) it.flags = it.flags | flag;
    clientData.getItemTypes().push_back(std::move(it));
  };
  pushItem(4526, 106, "grass");
  pushItem(1740, 2500, "lamp", ItemFlag::HookSouth);
  pushItem(5000, 5100, "");
  clientData.rebuildItemIndexes();

  RawBrush rawGrass(4526, clientData.getItemTypeByServerId(4526));
  require(rawGrass.getName() == "RAW:4526", "RawBrush::getName() must stay RAW:<id>");
  const auto gm = resolveBrushDisplayMeta(&rawGrass, nullptr, &clientData);
  require(gm.displayName == "4526 - grass" && gm.labelLine1 == "4526" &&
              gm.labelLine2 == "grass" && gm.serverId == 4526 &&
              gm.clientId == 106 && gm.sortId == 4526 && gm.isRaw,
          "RawBrush metadata resolution mismatch");

  RawBrush rawHook(1740), rawUnnamed(5000);
  require(resolveBrushDisplayMeta(&rawHook, nullptr, &clientData).displayName ==
              "1740 - lamp (Hook South)", "RawBrush Hook South suffix mismatch");
  require(resolveBrushDisplayMeta(&rawUnnamed, nullptr, &clientData).displayName == "5000",
          "Unnamed RawBrush fallback mismatch");

  Outfit dragonOutfit{}; dragonOutfit.lookType = 34;
  CreatureBrush dragon("Dragon", dragonOutfit);
  const auto dm = resolveBrushDisplayMeta(&dragon, nullptr, &clientData);
  require(dm.sortId == 34 && dm.displayName == "Dragon", "CreatureBrush lookType mismatch");

  Outfit mimicOutfit{}; mimicOutfit.lookType = 0; mimicOutfit.lookItem = 1987;
  CreatureBrush mimic("Mimic", mimicOutfit);
  require(resolveBrushDisplayMeta(&mimic, nullptr, &clientData).sortId == 1987,
          "CreatureBrush lookItem fallback mismatch");

  BrushRegistry registry;
  auto groundPtr = std::make_unique<GroundBrush>("Grass Ground", 0, registry);
  groundPtr->addGroundItem(4526, 100);
  const auto *ground = groundPtr.get();
  registry.addBrush(std::move(groundPtr));
  const auto cgm = resolveBrushDisplayMeta(ground, &registry, &clientData);
  require(cgm.sortId == 4526 && cgm.serverId == 4526 && cgm.clientId == 106,
          "Composite GroundBrush preview fallback mismatch");

  auto eraserPtr = std::make_unique<EraserBrush>();
  const auto *eraser = eraserPtr.get();
  registry.addBrush(std::move(eraserPtr));
  const auto em = resolveBrushDisplayMeta(eraser, &registry, &clientData);
  require(em.sortId == static_cast<uint32_t>(registry.getBrushId(eraser)),
          "Tool brush sortId should come from BrushRegistry::getBrushId");
}

void testFilterSortSeparatorsAndDragLock() {
  ClientDataService clientData;
  auto addItem = [&](uint16_t sid, uint16_t cid, std::string name) {
    ItemType it;
    it.server_id = sid;
    it.client_id = cid;
    it.name = std::move(name);
    clientData.getItemTypes().push_back(std::move(it));
  };
  addItem(100, 9001, "stone"); addItem(200, 9002, "stone wall");
  addItem(300, 9003, "cobblestone road"); addItem(400, 9004, "oakwood table");
  clientData.rebuildItemIndexes();

  RawBrush bStone(100, clientData.getItemTypeByServerId(100));
  RawBrush bStoneWall(200, clientData.getItemTypeByServerId(200));
  RawBrush bCobble(300, clientData.getItemTypeByServerId(300));
  RawBrush bOakTable(400, clientData.getItemTypeByServerId(400));

  const auto mStone = resolveBrushDisplayMeta(&bStone, nullptr, &clientData);
  const auto mCobble = resolveBrushDisplayMeta(&bCobble, nullptr, &clientData);
  const auto mOak = resolveBrushDisplayMeta(&bOakTable, nullptr, &clientData);
  require(matchesPaletteFilter(mCobble, "*stone"), "*prefix wildcard failed");
  require(matchesPaletteFilter(mStone, "sto*"), "suffix* wildcard failed");
  require(matchesPaletteFilter(mOak, "*wood*"), "*contains* wildcard failed");
  require(matchesPaletteFilter(mOak, "oak* table"), "Multi-token AND failed");
  require(matchesPaletteFilter(mStone, "100") && matchesPaletteFilter(mStone, "9001"),
          "Server/Client ID exact match failed");
  require(!matchesPaletteFilter(mStone, "10") && matchesPaletteFilter(mStone, "10*"),
          "Numeric token exact vs wildcard match failed");

  BrushRegistry rawRegistry;
  rawRegistry.registerExternalBrush(&bStone);
  rawRegistry.registerExternalBrush(&bStoneWall);
  rawRegistry.registerExternalBrush(&bCobble);
  rawRegistry.registerExternalBrush(&bOakTable);

  Domain::Tileset::Tileset ts("Nature");
  ts.addSeparator("Section A");
  ts.addBrushId(rawRegistry.getBrushId(&bCobble));
  ts.addBrushId(rawRegistry.getBrushId(&bStoneWall));
  ts.addSeparator("Section B");
  ts.addBrushId(rawRegistry.getBrushId(&bStone));
  ts.addBrushId(rawRegistry.getBrushId(&bOakTable));

  PaletteGridModel model;
  PaletteGridInputs inputs;
  inputs.tileset = &ts;
  inputs.currentPaletteName = "RAW";
  inputs.brushRegistry = &rawRegistry;
  inputs.clientData = &clientData;

  require(model.sync(inputs), "Initial sync must rebuild");
  require(!model.sync(inputs), "Unchanged sync must be a zero-work cache hit");
  require(model.canDragReorder(), "Default mode must allow drag reorder");
  require(model.getRuns().size() == 2 && model.getRuns()[0].hasSeparator &&
              model.getRuns()[1].hasSeparator,
          "Separators must be preserved in default mode");

  inputs.filterText = "*stone";
  require(model.sync(inputs), "Filter update must rebuild");
  require(!model.canDragReorder(), "Filtering must disable drag reorder");
  require(model.getRuns().size() == 1 && !model.getRuns()[0].hasSeparator,
          "Filtering must flatten separators");
  const auto &rel = model.getRuns()[0].entries;
  require(rel.size() == 3 && rel[0].brush == &bStone &&
              rel[1].brush == &bStoneWall && rel[2].brush == &bCobble,
          "Relevance ordering mismatch for '*stone'");

  BrushRegistry registry;
  GroundBrush gA("Alpha", 500, registry);
  GroundBrush gB("Beta", 500, registry);
  GroundBrush gC("Alpha", 700, registry);
  GroundBrush gD("Alpha", 500, registry);
  IBrush *pA = &gA, *pB = &gB, *pC = &gC, *pD = &gD;
  registry.registerExternalBrush(pA);
  registry.registerExternalBrush(pB);
  registry.registerExternalBrush(pC);
  registry.registerExternalBrush(pD);

  Domain::Tileset::Tileset sortTs("SortTest");
  sortTs.addSeparator("Group");
  sortTs.addBrushId(registry.getBrushId(pC));
  sortTs.addBrushId(registry.getBrushId(pB));
  sortTs.addBrushId(registry.getBrushId(pA));
  sortTs.addBrushId(registry.getBrushId(pD));

  PaletteGridInputs sortIn;
  sortIn.tileset = &sortTs;
  sortIn.currentPaletteName = "Terrain";
  sortIn.brushRegistry = &registry;
  sortIn.clientData = &clientData;

  auto checkOrder = [&](PaletteSortKey key, PaletteSortDirection dir,
                        std::array<const IBrush *, 4> expected,
                        std::string_view label) {
    sortIn.sortKey = key;
    sortIn.sortDir = dir;
    model.sync(sortIn);
    require(!model.canDragReorder(), "Sorted view must lock drag reorder");
    require(model.getRuns().size() == 1 && !model.getRuns()[0].hasSeparator,
            "Sorted view must flatten separators");
    const auto &e = model.getRuns()[0].entries;
    require(e.size() == 4 && e[0].brush == expected[0] &&
                e[1].brush == expected[1] && e[2].brush == expected[2] &&
                e[3].brush == expected[3],
            label);
  };

  checkOrder(PaletteSortKey::ById, PaletteSortDirection::Ascending,
             {pA, pD, pB, pC}, "ById Asc tie-break/stability mismatch");
  checkOrder(PaletteSortKey::ById, PaletteSortDirection::Descending,
             {pC, pB, pA, pD}, "ById Desc reversed tie-break mismatch");
  checkOrder(PaletteSortKey::ByName, PaletteSortDirection::Ascending,
             {pA, pD, pC, pB}, "ByName Asc tie-break/stability mismatch");
  checkOrder(PaletteSortKey::ByName, PaletteSortDirection::Descending,
             {pB, pC, pA, pD}, "ByName Desc reversed tie-break mismatch");

  const std::vector<PaletteCrossBrushEntry> cross{
      {&bStone, "RAW", "Nature"},
      {&bStone, "Terrain", "Duplicate"},
      {&bOakTable, "Doodad", "Furniture"},
  };
  PaletteGridInputs crossIn;
  crossIn.tileset = &ts;
  crossIn.currentPaletteName = "RAW";
  crossIn.filterAll = true;
  crossIn.crossPaletteBrushes = cross;
  crossIn.crossPaletteVersion = 1;
  crossIn.brushRegistry = &rawRegistry;
  crossIn.clientData = &clientData;
  model.sync(crossIn);
  require(!model.canDragReorder(), "filterAll must lock drag reorder");
  require(model.getRuns().size() == 1 && model.getRuns()[0].entries.size() == 2 &&
              model.firstEntry() && model.firstEntry()->sourcePalette == "RAW",
          "Cross-palette deduplication/source attribution mismatch");

  // Regression: non-empty -> empty crossPaletteBrushes with filterAll=true must rebuild.
  crossIn.crossPaletteBrushes = {};
  require(model.sync(crossIn),
          "filterAll non-empty -> empty crossPaletteBrushes must trigger rebuild");
  require(model.getRuns().size() == 1 && model.getRuns()[0].entries.size() == 4 &&
              !model.getRuns()[0].hasSeparator,
          "Fallback to normal mode after clearing crossPaletteBrushes mismatch");
}

void testDecayResolutionAndCompositeBrushes() {
  const auto xmlPath = makeTempPath("tme_palette_decay_test", ".xml");
  ScopedTempFile xmlGuard(xmlPath);
  {
    std::ofstream out(xmlPath);
    out << R"(<?xml version="1.0" encoding="UTF-8"?>
<items>
  <item id="2001" name="burning fire">
    <attribute key="decayTo" value="0" />
    <attribute key="duration" value="120" />
    <attribute key="stopduration" value="1" />
  </item>
  <item id="2002" name="lit torch">
    <attribute key="decayTo" value="2003" />
    <attribute key="duration" value="60" />
    <attribute key="stopduration" value="0" />
  </item>
  <item id="2004" name="eternal flame">
    <attribute key="decayTo" value="0" />
    <attribute key="duration" value="30" />
  </item>
  <item id="2005" name="plain stone" />
</items>
)";
  }

  const auto xmlRes = IO::ItemXmlReader::load(xmlPath);
  require(xmlRes.success && xmlRes.items.size() == 4,
          "ItemXmlReader failed on decay XML");

  std::vector<ItemType> items;
  for (uint16_t id : {uint16_t{2001}, uint16_t{2002}, uint16_t{2004}, uint16_t{2005}}) {
    ItemType it;
    it.server_id = id; it.client_id = id;
    if (id == 2004) it.flags = it.flags | ItemFlag::CanNotDecay;
    items.push_back(it);
  }
  for (const auto &frag : xmlRes.items)
    for (auto &it : items)
      if (it.server_id == frag.server_id) ItemDefinitionResolver::mergeXmlOverride(it, frag);
  ItemDefinitionResolver::normalizeResolvedItemTypes(items);

  ClientDataService clientData;
  clientData.getItemTypes() = std::move(items);
  clientData.rebuildItemIndexes();

  const auto *it2001 = clientData.getItemTypeByServerId(2001);
  const auto *it2002 = clientData.getItemTypeByServerId(2002);
  const auto *it2004 = clientData.getItemTypeByServerId(2004);
  const auto *it2005 = clientData.getItemTypeByServerId(2005);
  require(it2001 && it2001->decays() && it2001->decayTo == 0 &&
              it2001->decayDuration == 120 && it2001->stopDuration,
          "decayTo=0 must set Decays, duration=120, stopDuration=true");
  require(it2002 && it2002->decays() && it2002->decayTo == 2003 &&
              it2002->decayDuration == 60 && !it2002->stopDuration,
          "decayTo=2003 metadata mismatch");
  require(it2004 && !it2004->decays(),
          "CanNotDecay must override decayTo");
  require(it2005 && !it2005->decays(), "Plain item must not decay");

  BrushDecayIndex decayIndex;
  RawBrush rawDecaying(2001, it2001), rawBlocked(2004, it2004), rawPlain(2005, it2005);
  require(decayIndex.brushHasDecay(&rawDecaying, &clientData) &&
              !decayIndex.brushHasDecay(&rawBlocked, &clientData) &&
              !decayIndex.brushHasDecay(&rawPlain, &clientData),
          "RawBrush decay detection mismatch");

  BrushRegistry registry;
  auto ground = std::make_unique<GroundBrush>("Fiery Ground", 2005, registry);
  ground->addGroundItem(2005, 90);
  ground->addGroundItem(2001, 10);
  require(decayIndex.brushHasDecay(ground.get(), &clientData),
          "Composite GroundBrush decay detection failed");

  auto wall = std::make_unique<WallBrush>("Door Wall", 2005, registry);
  wall->addWallItem(WallAlign::Horizontal, 2005, 100);
  DoorNode doorNode;
  doorNode.type = DoorType::Normal;
  doorNode.items.push_back(2002);
  wall->addDoorItem(WallAlign::Horizontal, doorNode);
  require(!decayIndex.brushHasDecay(wall.get(), &clientData),
          "WallBrush with only non-decaying wall segments should not report decay");
  registry.addBrush(std::move(wall));

  WallBrush decayingWall("Burning Wall", 2005, registry);
  decayingWall.addWallItem(WallAlign::Horizontal, 2005, 90);
  decayingWall.addWallItem(WallAlign::Vertical, 2001, 10);
  require(decayIndex.brushHasDecay(&decayingWall, &clientData),
          "Composite WallBrush with decaying wall segment must report decay");

  DoorBrush doorBrush("Normal Door", 2005, DoorType::Normal, registry);
  require(decayIndex.brushHasDecay(&doorBrush, &clientData),
          "DoorBrush decay detection failed");

  auto doodad = std::make_unique<DoodadBrush>("Campfire", 2005, registry, false);
  DoodadAlternative alt;
  alt.addSingleItem(SingleItem{.itemId = 2001, .chance = 10});
  doodad->addAlternative(std::move(alt));
  require(decayIndex.brushHasDecay(doodad.get(), &clientData),
          "Composite DoodadBrush decay detection failed");

  TableBrush table("Table", 2005, registry);
  table.addAlignedItem(TableAlign::Alone, 2005, 100);
  require(!decayIndex.brushHasDecay(&table, &clientData),
          "Non-decaying TableBrush false positive");

  CarpetBrush carpet("Carpet", 2005, registry);
  carpet.addAlignedItem(EdgeType::Center, 2002, 100);
  require(decayIndex.brushHasDecay(&carpet, &clientData),
          "Decaying CarpetBrush detection failed");
}

void testAppSettingsDefaultsAndRoundTrip() {
  AppSettings def;
  require(def.slotStyle == Core::SlotStyle::Rounded &&
              def.paletteIconSize == 32.0f && def.paletteGridSpacing == 4 &&
              def.paletteViewMode == PaletteViewMode::Grid &&
              def.paletteSortKey == PaletteSortKey::Default &&
              def.paletteSortDir == PaletteSortDirection::Ascending &&
              !def.paletteShowLabels && def.paletteShowDogEar &&
              def.paletteShowDecayMarkers && !def.paletteFilterAll &&
              def.paletteTooltipEnabled && def.paletteTooltipDelayMs == 500,
          "AppSettings palette defaults mismatch");
  require(normalizePaletteGridSpacing(2) == 2 &&
              normalizePaletteGridSpacing(4) == 4 &&
              normalizePaletteGridSpacing(6) == 6 &&
              normalizePaletteGridSpacing(3) == 4 &&
              clampPaletteTooltipDelayMs(-50) == 0 &&
              clampPaletteTooltipDelayMs(9999) == 5000,
          "AppSettings normalization/clamping helpers failed");

  const auto tomlPath = makeTempPath("tme_palette_settings", ".toml");
  ScopedTempFile tomlGuard(tomlPath);

  AppSettings saved;
  saved.slotStyle = Core::SlotStyle::Sunken;
  saved.paletteIconSize = 64.0f; saved.paletteViewMode = PaletteViewMode::List;
  saved.paletteSortKey = PaletteSortKey::ByName; saved.paletteSortDir = PaletteSortDirection::Descending;
  saved.paletteShowLabels = true; saved.paletteGridSpacing = 4; // 4px must survive TOML reload
  saved.paletteShowDogEar = false; saved.paletteShowDecayMarkers = false;
  saved.paletteFilterAll = true; saved.paletteTooltipEnabled = false; saved.paletteTooltipDelayMs = 250;

  ConfigService writeCfg, readCfg;
  writeCfg.setConfigPath(tomlPath); saved.saveToConfig(writeCfg);
  require(writeCfg.save(), "ConfigService::save() failed");
  readCfg.setConfigPath(tomlPath);
  require(readCfg.load(), "ConfigService::load() failed");

  AppSettings loaded;
  loaded.paletteGridSpacing = 2;
  loaded.loadFromConfig(readCfg);

  require(loaded.slotStyle == Core::SlotStyle::Sunken &&
              loaded.paletteIconSize == 64.0f && loaded.paletteViewMode == PaletteViewMode::List &&
              loaded.paletteSortKey == PaletteSortKey::ByName &&
              loaded.paletteSortDir == PaletteSortDirection::Descending &&
              loaded.paletteShowLabels && loaded.paletteGridSpacing == 4 &&
              !loaded.paletteShowDogEar && !loaded.paletteShowDecayMarkers &&
              loaded.paletteFilterAll && !loaded.paletteTooltipEnabled &&
              loaded.paletteTooltipDelayMs == 250,
          "AppSettings TOML save/load round-trip mismatch");
}

} // namespace

TME_TEST_MAIN(PaletteGridModelTests) {
  try {
    testJustifiedGridGeometry();
    testDogEarAndCategoryLabels();
    testDisplayMetaResolution();
    testFilterSortSeparatorsAndDragLock();
    testDecayResolutionAndCompositeBrushes();
    testAppSettingsDefaultsAndRoundTrip();
    std::cout << "PaletteGridModelTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "PaletteGridModelTests FAILED: " << e.what() << '\n';
    return 1;
  }
}
