#pragma once

#include "Application/ClientDataWorkerLoader.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Xml/MaterialsXmlReader.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/Palette/Palette.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "IO/CreatureXmlReader.h"
#include "IO/ItemXmlReader.h"
#include "IO/XmlUtils.h"
#include "Brushes/Xml/PaletteXmlReader.h"
#include "Brushes/Xml/TilesetXmlReader.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapSidecarLoader.h"
#include "Tests/XmlClientDataFixture.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace XmlLoadersFoundationExtraTests {

namespace fs = std::filesystem;

inline void requireExtra(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

inline void writeExtraFile(const fs::path &path, std::string_view content) {
  fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary);
  requireExtra(out.is_open(), "failed to write temp test file");
  out << content;
}

inline void runAll(const fs::path &tmp) {
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;

  // 1) TilesetXmlReader: inverted fromid > toid swap, ItemDefinitionStore validation,
  //    and duplicate brush deduplication.
  {
    ItemDefinitionStore store;
    auto mkDef = [](uint16_t sid, uint16_t cid) {
      ItemDefinition d;
      d.server_id = sid;
      d.client_id = cid;
      return d;
    };
    store.setItems({
        mkDef(100, 900),
        mkDef(101, 901),
        mkDef(102, 901),
        mkDef(103, 903),
    });

    BrushRegistry reg;
    Tileset::TilesetRegistry tsReg;
    MapEditor::Brushes::Xml::TilesetXmlReader reader(reg, tsReg, &store);
    const fs::path tsPath = tmp / "w4_tileset_ranges.xml";
    writeExtraFile(
        tsPath,
        "<tileset name=\"W4Ranges\">"
        "  <item fromid=\"103\" toid=\"100\"/>"
        "  <item id=\"101\"/>"
        "  <item id=\"9999\"/>"
        "</tileset>");
    requireExtra(reader.loadTilesetFile(tsPath), "W4 tileset load failed");
    const auto *ts = tsReg.getTileset("W4Ranges");
    requireExtra(ts != nullptr, "W4Ranges tileset missing");

    std::vector<uint16_t> ids;
    for (const auto &entry : ts->getEntries()) {
      if (const auto *b = reg.getBrushById(Tileset::getBrushId(entry))) {
        if (const auto *rb = dynamic_cast<const RawBrush *>(b)) {
          ids.push_back(static_cast<uint16_t>(rb->getItemId()));
        }
      }
    }
    requireExtra(ids.size() == 4,
                 "TilesetXmlReader must swap inverted range, validate against store, and deduplicate");
    for (uint16_t expected : {100u, 101u, 102u, 103u}) {
      requireExtra(std::find(ids.begin(), ids.end(), expected) != ids.end(),
                   "Expected server_id missing from W4Ranges tileset");
    }

    // 1b) End-to-end ClientDataService::load() + loadItemData() exercising
    //     paired fromid+fromclientid remapping, mismatched-span safe omission,
    //     client-ID-only fan-out, and custom items.xml override precedence.
    const fs::path clientDir = tmp / "client_data_e2e";
    MapEditor::Domain::ClientVersion clientVer;
    fs::path otbPath;
    TestHarness::writeSyntheticClientDataFiles(
        clientDir,
        {
            {.server_id = 100, .client_id = 100, .group = 1},
            {.server_id = 101, .client_id = 101, .group = 0},
            {.server_id = 102, .client_id = 101, .group = 0}, // shares client_id 101
            {.server_id = 103, .client_id = 103, .group = 0},
            {.server_id = 104, .client_id = 104, .group = 0},
            {.server_id = 105, .client_id = 105, .group = 0},
            {.server_id = 106, .client_id = 106, .group = 0},
        },
        {
            {.minimap_color = 10}, // cid 100
            {.minimap_color = 11}, // cid 101
            {.minimap_color = 12}, // cid 102
            {.minimap_color = 13}, // cid 103
            {.minimap_color = 14}, // cid 104
            {.minimap_color = 15}, // cid 105
            {.minimap_color = 16}, // cid 106
            {.minimap_color = 77}, // cid 107 (remapped target for 100)
            {.minimap_color = 88}, // cid 108 (remapped target for 104)
            {.minimap_color = 99}, // cid 109 (remapped target for 105)
        },
        clientVer, otbPath);

    MapEditor::Services::ClientDataService e2eCd;
    const auto loadRes = e2eCd.load(clientDir, otbPath, clientVer,
                                    ItemDataSource::OTB, nullptr, true);
    requireExtra(loadRes.success,
                 "Synthetic ClientDataService::load failed: " + loadRes.error);

    const fs::path baseItemsPath = tmp / "w4_combined_clientid_items.xml";
    writeExtraFile(
        baseItemsPath,
        "<items>"
        "  <item fromid=\"100\" toid=\"100\" fromclientid=\"107\" toclientid=\"107\" name=\"Paired Remap\"/>"
        "  <item fromid=\"104\" toid=\"106\" fromclientid=\"108\" toclientid=\"109\" name=\"Mismatched Paired\"/>"
        "  <item fromclientid=\"101\" toclientid=\"101\" name=\"Shared Client Fanout\"/>"
        "</items>");
    const auto xmlCheck = MapEditor::IO::ItemXmlReader::load(baseItemsPath);
    requireExtra(xmlCheck.success && !xmlCheck.warnings.empty(),
                 "Mismatched paired fromid/toid and fromclientid/toclientid spans must emit a warning");

    requireExtra(e2eCd.loadItemData(baseItemsPath),
                 "ClientDataService::loadItemData(base) failed");
    const auto *item100 = e2eCd.getItemTypeByServerId(100);
    const auto *item101 = e2eCd.getItemTypeByServerId(101);
    const auto *item102 = e2eCd.getItemTypeByServerId(102);
    const auto *item103 = e2eCd.getItemTypeByServerId(103);
    const auto *item104 = e2eCd.getItemTypeByServerId(104);
    const auto *item105 = e2eCd.getItemTypeByServerId(105);
    const auto *item106 = e2eCd.getItemTypeByServerId(106);
    requireExtra(item100 && item100->name == "Paired Remap" &&
                     item100->client_id == 107u && item100->minimap_color == 77u,
                 "ClientDataService::loadItemData must remap server_id 100 to client_id 107 via ItemDefinitionResolver");
    requireExtra(item104 && item104->client_id == 108u && item104->minimap_color == 88u &&
                     item105 && item105->client_id == 109u && item105->minimap_color == 99u &&
                     item106 && item106->client_id == 106u && item106->minimap_color == 16u &&
                     item106->name == "Mismatched Paired",
                 "Mismatched paired span must remap 104/105 and safely keep 106's original client_id 106");
    requireExtra(item101 && item101->name == "Shared Client Fanout" &&
                     item102 && item102->name == "Shared Client Fanout" &&
                     item103 && item103->name.empty(),
                 "ClientDataService::loadItemData client-ID fan-out must update both 101 & 102 without touching 103");

    // Override precedence: second loadItemData() overrides prior XML attributes cleanly.
    const fs::path overrideItemsPath = tmp / "w4_override_items.xml";
    writeExtraFile(
        overrideItemsPath,
        "<items>"
        "  <item id=\"100\" name=\"Custom Override\"/>"
        "  <item fromclientid=\"101\" toclientid=\"101\" name=\"Override Fanout\"/>"
        "</items>");
    requireExtra(e2eCd.loadItemData(overrideItemsPath),
                 "ClientDataService::loadItemData(override) failed");
    requireExtra(e2eCd.getItemTypeByServerId(100)->name == "Custom Override" &&
                     e2eCd.getItemTypeByServerId(100)->client_id == 107u &&
                     e2eCd.getItemTypeByServerId(101)->name == "Override Fanout" &&
                     e2eCd.getItemTypeByServerId(102)->name == "Override Fanout" &&
                     e2eCd.getItemTypeByServerId(104)->name == "Mismatched Paired",
                 "Later ClientDataService::loadItemData must override prior XML attributes without clobbering unrelated items");
  }

  // 2) PaletteXmlReader & CreatureXmlReader Unicode filename handling.
  {
    const fs::path uniDir = tmp / fs::path(u"w4_za\u017c\u00f3\u0142\u0107_\u03b1\u03b2");
    fs::create_directories(uniDir);
    const fs::path tsPath = uniDir / fs::path(u"p\u0142ytki_\u03b1.xml");
    writeExtraFile(tsPath, "<tileset name=\"UniTileset\"><item id=\"100\"/></tileset>");
    const fs::path palPath = uniDir / fs::path(u"palety_\u0105\u0119_\u03b2.xml");
    writeExtraFile(
        palPath,
        "<palettes><palette name=\"UniPal\"><tileset><include file=\"p\xC5\x82ytki_\xCE\xB1.xml\"/></tileset></palette></palettes>");

    BrushRegistry reg;
    Tileset::TilesetRegistry tsReg;
    Palette::PaletteRegistry palReg;
    MapEditor::Brushes::Xml::TilesetXmlReader tsReader(reg, tsReg);
    requireExtra(tsReader.loadTilesetFile(tsPath), "Unicode tileset load failed");
    MapEditor::Brushes::Xml::PaletteXmlReader palReader(tsReg, palReg, &reg);
    requireExtra(palReader.load(palPath), "Unicode PaletteXmlReader load failed");
    const auto *pal = palReg.getPalette("UniPal");
    requireExtra(pal != nullptr && pal->getTilesetCount() == 1,
                 "Unicode palette must resolve included Unicode tileset");

    const auto missingCreatureRes =
        MapEditor::IO::CreatureXmlReader::read(uniDir / fs::path(u"missing_\u03b1\u03b2.xml"));
    requireExtra(!missingCreatureRes.error.empty(),
                 "CreatureXmlReader must report missing non-ACP Unicode file cleanly");
    const fs::path badRootPath = uniDir / fs::path(u"bad_root_\u03b1\u03b2.xml");
    writeExtraFile(badRootPath, "<notcreatures/>");
    const auto badRootRes = MapEditor::IO::CreatureXmlReader::read(badRootPath);
    requireExtra(!badRootRes.error.empty(),
                 "CreatureXmlReader must report invalid root on non-ACP Unicode file cleanly");
  }

  // 3) ClientDataService custom creatures.xml override precedence & zero duplicates.
  {
    const fs::path basePath = tmp / "w4_base_creatures.xml";
    const fs::path customPath = tmp / "w4_custom_creatures.xml";
    writeExtraFile(basePath,
                   "<creatures>"
                   "  <creature name=\"Rat\" type=\"monster\" looktype=\"21\"/>"
                   "  <creature name=\"Guide\" type=\"npc\" looktype=\"128\"/>"
                   "</creatures>");
    writeExtraFile(customPath,
                   "<creatures>"
                   "  <creature name=\"Rat\" type=\"monster\" looktype=\"99\"/>"
                   "</creatures>");

    MapEditor::Services::ClientDataService cd;
    requireExtra(cd.loadCreatureData(basePath), "Base creatures load failed");
    requireExtra(cd.loadCreatureData(customPath), "Custom creatures override load failed");
    const auto *rat = cd.getCreatureType("Rat", false);
    requireExtra(rat && rat->outfit.lookType == 99,
                 "Custom creatures.xml must override bundled looktype for 'Rat'");
    requireExtra(cd.getCreatures().size() == 2,
                 "Overriding creature in ClientDataService must not create duplicate entries");
  }

  // 4) A6 regression: TilesetXmlReader collection placeholder scoping.
  {
    BrushRegistry reg;
    Tileset::TilesetRegistry tsReg;
    const fs::path colPath = tmp / "tilesets" / "collections" / "A6Col.xml";
    const fs::path normPath = tmp / "tilesets" / "terrain" / "A6Norm.xml";
    writeExtraFile(colPath,
                   "<tileset name=\"A6Col\">"
                   "  <brush name=\"col_only_brush\"/>"
                   "  <brush name=\"shared_brush\"/>"
                   "</tileset>");
    writeExtraFile(normPath,
                   "<tileset name=\"A6Norm\">"
                   "  <brush name=\"norm_only_brush\"/>"
                   "  <brush name=\"shared_brush\"/>"
                   "</tileset>");

    MapEditor::Brushes::Xml::TilesetXmlReader tReader(reg, tsReg);
    requireExtra(tReader.loadTilesetFile(colPath), "A6Col load failed");
    requireExtra(tReader.loadTilesetFile(normPath), "A6Norm load failed");

    auto colOnly = std::make_unique<GroundBrush>("col_only_brush", 300, reg);
    auto *colOnlyPtr = colOnly.get();
    reg.addBrush(std::move(colOnly));
    auto normOnly = std::make_unique<GroundBrush>("norm_only_brush", 301, reg);
    auto *normOnlyPtr = normOnly.get();
    reg.addBrush(std::move(normOnly));
    auto shared = std::make_unique<GroundBrush>("shared_brush", 302, reg);
    auto *sharedPtr = shared.get();
    reg.addBrush(std::move(shared));

    auto pending = tReader.takePendingPlaceholders();
    requireExtra(pending.size() == 4u,
                 "Expected 4 pending placeholders across A6Col and A6Norm");
    const size_t resolved =
        MapEditor::Brushes::Xml::TilesetXmlReader::resolvePendingPlaceholders(
            pending, tsReg, reg);
    requireExtra(resolved == 4u && pending.empty(),
                 "resolvePendingPlaceholders must resolve all 4 placeholders");
    requireExtra(colOnlyPtr->hasCollection() && sharedPtr->hasCollection(),
                 "Pending placeholders parsed in tilesets/collections/ must mark resolved brushes as collection even after later non-collection loads");
    requireExtra(!normOnlyPtr->hasCollection(),
                 "Non-collection tileset placeholder must NOT inherit collection flag from earlier collection tileset");
  }

  // 5) B4 regression: XML integer bounds validation (zero negative-to-unsigned wraparound).
  {
    const fs::path badItemsPath = tmp / "b4_bad_item_bounds.xml";
    writeExtraFile(badItemsPath,
                   "<items>"
                   "  <item id=\"-5\" name=\"NegId\"/>"
                   "  <item id=\"70000\" name=\"OverflowId\"/>"
                   "  <item fromid=\"-2\" toid=\"100\" name=\"NegFromId\"/>"
                   "  <item id=\"200\" name=\"ValidItem\"/>"
                   "</items>");
    const auto badItems = MapEditor::IO::ItemXmlReader::load(badItemsPath);
    requireExtra(badItems.success && badItems.items.size() == 1 &&
                     badItems.items[0].server_id == 200u && !badItems.warnings.empty(),
                 "ItemXmlReader must reject negative/overflow IDs with warnings and keep valid items");

    const fs::path badCreaturesPath = tmp / "b4_bad_creature_bounds.xml";
    writeExtraFile(badCreaturesPath,
                   "<creatures>"
                   "  <creature name=\"NegLook\" type=\"monster\" looktype=\"-3\" lookhead=\"99999\"/>"
                   "  <creature name=\"GoodMon\" type=\"monster\" looktype=\"34\"/>"
                   "</creatures>");
    const auto badCreatures = MapEditor::IO::CreatureXmlReader::read(badCreaturesPath);
    requireExtra(badCreatures.success && badCreatures.creatures.size() == 2,
                 "CreatureXmlReader must safely handle out-of-range look attributes");
    requireExtra(badCreatures.creatures[0]->outfit.lookType == 0u &&
                     badCreatures.creatures[0]->outfit.lookHead == 0u &&
                     badCreatures.creatures[1]->outfit.lookType == 34u,
                 "Out-of-range creature look attributes must not wrap around negative values");
  }

  // Modular creature XML discovery (creatures/humans.xml, nested subfolders,
  // <materials><creatures> includes, sidecar exclusion, and path traversal guard).
  {
    const fs::path mapDir = tmp / "modular_creatures_map";
    const fs::path outsideFile = tmp / "outside_secret_creature.xml";
    writeExtraFile(outsideFile,
                   "<creatures><monster name=\"Escaped\" looktype=\"99\"/></creatures>");
    writeExtraFile(mapDir / "materials.xml",
                   "<materials>"
                   "  <creatures>"
                   "    <include folder=\"creatures/\" subfolders=\"true\"/>"
                   "    <include file=\"packs/extra_humans.xml\"/>"
                   "    <include file=\"../outside_secret_creature.xml\"/>"
                   "  </creatures>"
                   "</materials>");
    writeExtraFile(mapDir / "packs" / "extra_humans.xml",
                   "<creatures><npc name=\"ExtraHuman\" looktype=\"128\"/></creatures>");
    writeExtraFile(mapDir / "creatures" / "monsters.xml",
                   "<creatures><monster name=\"CaveRat\" looktype=\"56\"/></creatures>");
    writeExtraFile(mapDir / "creatures" / "humans.xml",
                   "<creatures><npc name=\"Villager\" looktype=\"131\"/></creatures>");
    writeExtraFile(mapDir / "creatures" / "sub" / "bosses.xml",
                   "<creatures><monster name=\"SubBoss\" looktype=\"35\"/></creatures>");
    // Root spawn sidecars must NEVER be treated as creature definition catalogs.
    writeExtraFile(mapDir / "world-monster.xml",
                   "<monsters><monster centerx=\"100\" centery=\"100\" centerz=\"7\" radius=\"1\">"
                   "  <monster name=\"SidecarRat\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>"
                   "</monster></monsters>");
    writeExtraFile(mapDir / "world-npc.xml",
                   "<npcs><npc centerx=\"102\" centery=\"100\" centerz=\"7\" radius=\"1\">"
                   "  <npc name=\"SidecarNpc\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>"
                   "</npc></npcs>");

    const auto cands = MapEditor::IO::CreatureXmlReader::collectCandidatePaths(mapDir);
    auto hasFilename = [&](std::string_view name) {
      return std::ranges::any_of(cands, [&](const fs::path &p) {
        return MapEditor::Utils::fromUtf8Path(p.filename()) == name;
      });
    };
    requireExtra(hasFilename("extra_humans.xml"),
                 "collectCandidatePaths must include safe <materials><creatures> file includes");
    requireExtra(hasFilename("monsters.xml") && hasFilename("humans.xml") &&
                     hasFilename("bosses.xml"),
                 "collectCandidatePaths must discover modular creatures/*.xml recursively");
    requireExtra(!hasFilename("outside_secret_creature.xml"),
                 "collectCandidatePaths must reject unsafe '../' includes in materials.xml");
    requireExtra(!hasFilename("world-monster.xml") && !hasFilename("world-npc.xml"),
                 "collectCandidatePaths must exclude root spawn sidecar XML files");

    // Verify ClientDataWorkerLoader::tryLoadCreatures loads modular XMLs
    // while excluding spawn sidecars and traversal paths.
    MapEditor::Services::ClientDataService cd;
    requireExtra(MapEditor::AppLogic::ClientDataWorkerLoader::tryLoadCreatures(
                     cd, mapDir, {}, {}),
                 "tryLoadCreatures must load modular creature XMLs");
    requireExtra(cd.getCreatureType("CaveRat", false) != nullptr &&
                     cd.getCreatureType("Villager", true) != nullptr &&
                     cd.getCreatureType("SubBoss", false) != nullptr &&
                     cd.getCreatureType("ExtraHuman", true) != nullptr &&
                     cd.getCreatureType("Escaped", false) == nullptr,
                 "tryLoadCreatures must load all safe modular creature XMLs and reject traversal");

    // Verify MapSidecarLoader::loadAll discovers the same map-local definitions.
    MapEditor::Domain::ChunkedMap map;
    map.createNew(32, 32, 1098, 2, 3, 57);
    MapEditor::Services::SidecarLoadOptions opts;
    opts.scan_map_local_creatures = true;
    std::vector<std::string> warnings;
    const auto summary = MapEditor::Services::MapSidecarLoader::loadAll(
        mapDir / "world.otbm", map, opts, warnings);
    auto hasLocal = [&](std::string_view name, bool is_npc) {
      return std::ranges::any_of(summary.map_local_creatures,
                                 [&](const MapEditor::Domain::CreatureType &ct) {
                                   return ct.name == name && ct.is_npc == is_npc;
                                 });
    };
    requireExtra(hasLocal("CaveRat", false) && hasLocal("Villager", true) &&
                     hasLocal("SubBoss", false) && hasLocal("ExtraHuman", true) &&
                     !hasLocal("Escaped", false),
                 "MapSidecarLoader must scan modular map-local creatures/*.xml and <materials> includes");

    // Verify a directory containing only creatures/humans.xml is authoritative.
    const fs::path humansOnlyDir = tmp / "humans_only_map";
    writeExtraFile(humansOnlyDir / "creatures" / "humans.xml",
                   "<creatures><npc name=\"OnlyHuman\" looktype=\"128\"/></creatures>");
    writeExtraFile(humansOnlyDir / "creatures" / "sub" / "nested_human.xml",
                   "<creatures><npc name=\"NestedHuman\" looktype=\"129\"/></creatures>");
    requireExtra(MapEditor::IO::CreatureXmlReader::collectCandidatePaths(
                     humansOnlyDir).size() == 2u,
                 "collectCandidatePaths without materials.xml must discover creatures/ recursively");
  }

  // Wave 1 regressions: modular items/*.xml, subfolders="false", folder=".",
  // spawn/OT-index rejection, section-scoped MaterialsXmlReader dedup,
  // pathComparisonKey tileset lookup, and PaletteXmlReader merging.
  {
    // 1) Modular items/*.xml (items/items.xml + items/weapons.xml and no items.xml)
    const fs::path itemsPack = tmp / "modular_items_pack";
    const fs::path bundledDecoy = tmp / "modular_items_decoy";
    writeExtraFile(itemsPack / "materials.xml",
                   "<materials><items><include folder=\"items/\"/></items></materials>");
    writeExtraFile(itemsPack / "items" / "base.xml",
                   "<items><item id=\"100\" name=\"BaseTile\"/></items>");
    writeExtraFile(itemsPack / "items" / "weapons.xml",
                   "<items><item id=\"101\" name=\"ModSword\"/></items>");
    writeExtraFile(bundledDecoy / "items.xml",
                   "<items><item id=\"100\" name=\"WRONG_DECOY\"/></items>");

    const fs::path synthClientDir = tmp / "modular_items_client";
    MapEditor::Domain::ClientVersion synthVer;
    fs::path synthOtbPath;
    TestHarness::writeSyntheticClientDataFiles(
        synthClientDir,
        {
            {.server_id = 100, .client_id = 100, .group = 1},
            {.server_id = 101, .client_id = 101, .group = 0},
        },
        {
            {.minimap_color = 10},
            {.minimap_color = 11},
        },
        synthVer, synthOtbPath);
    MapEditor::Services::ClientDataService cd;
    const auto synthLoad = cd.load(synthClientDir, synthOtbPath, synthVer,
                                   ItemDataSource::OTB, nullptr, true);
    requireExtra(synthLoad.success,
                 "Synthetic ClientDataService::load failed: " + synthLoad.error);
    requireExtra(MapEditor::AppLogic::ClientDataWorkerLoader::tryLoadItems(
                     cd, {}, {}, itemsPack, bundledDecoy),
                 "tryLoadItems must load modular <items> folder pack");
    requireExtra(cd.getItemTypeByServerId(100) &&
                     cd.getItemTypeByServerId(100)->name == "BaseTile" &&
                     cd.getItemTypeByServerId(101) &&
                     cd.getItemTypeByServerId(101)->name == "ModSword",
                 "tryLoadItems must load ALL modular items/*.xml files and not fall back to decoy");

    // 2) Manifest subfolders="false" honored & folder="." / spawn / OT-index rejected
    const fs::path strictPack = tmp / "strict_creatures_pack";
    writeExtraFile(strictPack / "materials.xml",
                   "<materials><creatures>"
                   "  <include folder=\"creatures/\" subfolders=\"false\"/>"
                   "  <include folder=\".\"/>"
                   "</creatures></materials>");
    writeExtraFile(strictPack / "creatures" / "active.xml",
                   "<creatures><monster name=\"ActiveMon\" looktype=\"21\"/></creatures>");
    writeExtraFile(strictPack / "creatures" / "disabled" / "old.xml",
                   "<creatures><monster name=\"DisabledMon\" looktype=\"22\"/></creatures>");
    writeExtraFile(strictPack / "world-monster.xml",
                   "<monsters><monster centerx=\"10\" centery=\"10\" centerz=\"7\" radius=\"1\">"
                   "  <monster name=\"StraySpawn\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>"
                   "</monster></monsters>");
    const auto strictCands =
        MapEditor::IO::CreatureXmlReader::collectCandidatePaths(strictPack);
    requireExtra(strictCands.size() == 1u &&
                     MapEditor::Utils::fromUtf8Path(strictCands[0].filename()) ==
                         "active.xml",
                 "collectCandidatePaths must honor subfolders='false' and reject folder='.'");

    const fs::path poisonDir = tmp / "poison_creatures_dir";
    writeExtraFile(poisonDir / "monsters.xml",
                   "<monsters><monster name=\"Demon\" file=\"bosses/demon.xml\"/></monsters>");
    writeExtraFile(poisonDir / "npcs.xml",
                   "<npcs><npc centerx=\"5\" centery=\"5\" centerz=\"7\" radius=\"1\">"
                   "  <npc name=\"Sam\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>"
                   "</npc></npcs>");
    requireExtra(MapEditor::IO::CreatureXmlReader::collectCandidatePaths(poisonDir).empty(),
                 "collectCandidatePaths must reject OT index and spawn XML named monsters.xml/npcs.xml");
    requireExtra(!MapEditor::IO::CreatureXmlReader::read(poisonDir / "npcs.xml").success,
                 "CreatureXmlReader::read must fail on spawn placement XML");

    // 3) Tab 1 vs Tab 2 parity: exercise ClientDataWorkerLoader::load end-to-end
    //    for version_data_path + map_dir overlay vs client_path replacement.
    const fs::path verDir = tmp / "tab1_ver_data";
    const fs::path tabMapDir = tmp / "tab1_map_dir";
    const fs::path tabClientNoCreatures = tmp / "tab1_client_empty";
    const fs::path tabClientWithCreatures = tmp / "tab1_client_override";
    writeExtraFile(verDir / "creatures" / "base.xml",
                   "<creatures><monster name=\"BaseRat\" looktype=\"21\"/></creatures>");
    writeExtraFile(tabMapDir / "creatures" / "humans.xml",
                   "<creatures><npc name=\"MapHuman\" looktype=\"128\"/></creatures>");
    writeExtraFile(tabMapDir / "world.otbm", "stub");
    writeExtraFile(tabClientWithCreatures / "creatures" / "humans.xml",
                   "<creatures><npc name=\"ClientHuman\" looktype=\"130\"/></creatures>");

    MapEditor::Domain::ClientVersion tabVerEmpty;
    fs::path tabOtbEmpty;
    TestHarness::writeSyntheticClientDataFiles(
        tabClientNoCreatures,
        {{.server_id = 100, .client_id = 100, .group = 1}},
        {{.minimap_color = 10}}, tabVerEmpty, tabOtbEmpty);
    const auto outOverlay = MapEditor::AppLogic::ClientDataWorkerLoader::load({
        .client_index = 1u,
        .version_info = tabVerEmpty,
        .effective_source = ItemDataSource::OTB,
        .pending_path = tabMapDir / "world.otbm",
        .data_root = verDir,
        .version_data_path = verDir,
        .ignore_signatures = true,
    });
    requireExtra(outOverlay.success && outOverlay.client_data != nullptr &&
                     outOverlay.client_data->getCreatureType("BaseRat", false) != nullptr &&
                     outOverlay.client_data->getCreatureType("BaseRat", false)->standard &&
                     outOverlay.client_data->getCreatureType("MapHuman", true) != nullptr &&
                     !outOverlay.client_data->getCreatureType("MapHuman", true)->standard &&
                     !outOverlay.has_override_creatures_xml,
                 "map_dir creatures must overlay onto bundled version_data_path without suppressing BaseRat");

    MapEditor::Domain::ClientVersion tabVerOverride;
    fs::path tabOtbOverride;
    TestHarness::writeSyntheticClientDataFiles(
        tabClientWithCreatures,
        {{.server_id = 100, .client_id = 100, .group = 1}},
        {{.minimap_color = 10}}, tabVerOverride, tabOtbOverride);
    const auto outOverride = MapEditor::AppLogic::ClientDataWorkerLoader::load({
        .client_index = 1u,
        .version_info = tabVerOverride,
        .effective_source = ItemDataSource::OTB,
        .pending_path = tabMapDir / "world.otbm",
        .data_root = verDir,
        .version_data_path = verDir,
        .ignore_signatures = true,
    });
    requireExtra(outOverride.success && outOverride.client_data != nullptr &&
                     outOverride.client_data->getCreatureType("BaseRat", false) == nullptr &&
                     outOverride.client_data->getCreatureType("ClientHuman", true) != nullptr &&
                     outOverride.client_data->getCreatureType("MapHuman", true) != nullptr &&
                     outOverride.has_override_creatures_xml,
                 "client_path creatures must replace bundled BaseRat while map_dir still overlays");

    // 3b) >64 KiB comment-padded spawn XML must still be detected as spawn coords
    const fs::path bigSpawnDir = tmp / "big_spawn_header";
    std::string padding(70000u, 'x');
    writeExtraFile(bigSpawnDir / "monsters.xml",
                   "<monsters><!-- " + padding + " -->"
                   "<monster centerx=\"10\" centery=\"10\" centerz=\"7\" radius=\"1\">"
                   "  <monster name=\"LateRat\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>"
                   "</monster></monsters>");
    const auto bigPeek =
        MapEditor::IO::XmlUtils::peekRootElement(bigSpawnDir / "monsters.xml");
    requireExtra(bigPeek.root_name_lower == "monsters" && bigPeek.has_spawn_coords,
                 "XmlUtils::peekRootElement must detect spawn coords past 64 KiB prologue");
    requireExtra(MapEditor::IO::CreatureXmlReader::collectCandidatePaths(bigSpawnDir).empty(),
                 "CreatureXmlReader must reject >64 KiB padded spawn XML");

    // 4) MaterialsXmlReader section-scoped dedup & deferred <tilesets>/<palettes>
    const fs::path matPack = tmp / "section_dedup_pack";
    writeExtraFile(matPack / "materials.xml",
                   "<materials>"
                   "  <tilesets><include file=\"tilesets/items/Tools.xml\"/><include file=\"tilesets/raw/Tools.xml\"/></tilesets>"
                   "  <palettes><include folder=\"palettes/\"/></palettes>"
                   "  <borders><include file=\"shared.xml\"/></borders>"
                   "  <brushes><include file=\"shared.xml\"/></brushes>"
                   "</materials>");
    writeExtraFile(matPack / "shared.xml",
                   "<materials>"
                   "  <border id=\"55\"><borderitem edge=\"n\" item=\"100\"/></border>"
                   "  <brush name=\"shared_ground\" type=\"ground\" server_lookid=\"100\"/>"
                   "</materials>");
    writeExtraFile(matPack / "tilesets" / "items" / "Tools.xml",
                   "<tileset name=\"Tools\"><brush name=\"shared_ground\"/></tileset>");
    writeExtraFile(matPack / "tilesets" / "raw" / "Tools.xml",
                   "<tileset name=\"Tools\"><item id=\"100\"/></tileset>");
    writeExtraFile(matPack / "palettes" / "a.xml",
                   "<palettes><palette name=\"Mixed\"><tileset><include file=\"tilesets/items/./Tools.xml\"/></tileset></palette></palettes>");
    writeExtraFile(matPack / "palettes" / "b.xml",
                   "<palettes><palette name=\"mixed\"><tileset><include file=\"tilesets/raw/Tools.xml\"/></tileset></palette>"
                   "<palette name=\"RawOnly\"><tileset><include file=\"tilesets/raw/Tools.xml\"/></tileset></palette></palettes>");

    BrushRegistry matBrushes;
    Tileset::TilesetRegistry matTilesets;
    Palette::PaletteRegistry matPalettes;
    ItemDefinitionStore matItems;
    matItems.setItems({ItemDefinition{.server_id = 100, .client_id = 100, .group = ItemGroup::Ground}});
    MapEditor::Brushes::Xml::MaterialsXmlReader matReader(
        matBrushes, matTilesets, matPalettes, {.item_definitions = &matItems});
    const auto matRep = matReader.load(matPack / "materials.xml");
    requireExtra(matRep.ok && matRep.loaded_tilesets && matRep.loaded_palettes,
                 "MaterialsXmlReader must load deferred tilesets/palettes cleanly");
    requireExtra(matBrushes.getBorderTemplate(55) != nullptr &&
                     matBrushes.getBrush("shared_ground") != nullptr,
                 "MaterialsXmlReader must allow same XML file across <borders> and <brushes>");
    auto *rawToolsTs = matTilesets.getTilesetBySourceFile(
        matPack / "tilesets" / "raw" / "." / "Tools.xml");
    auto *itemsToolsTs = matTilesets.getTilesetBySourceFile(
        matPack / "tilesets" / "items" / "Tools.xml");
    requireExtra(rawToolsTs != nullptr && itemsToolsTs != nullptr &&
                     rawToolsTs != itemsToolsTs,
                 "TilesetRegistry::getTilesetBySourceFile must normalize ./ segments");
    auto *mixedPal = matPalettes.getPalette("Mixed");
    auto *rawOnlyPal = matPalettes.getPalette("RawOnly");
    requireExtra(mixedPal != nullptr && mixedPal->getTilesetCount() == 1u &&
                     mixedPal->getTilesetAt(0)->size() == 2u,
                 "PaletteXmlReader must merge split palettes and same-named tilesets");
    requireExtra(rawOnlyPal != nullptr && rawOnlyPal->getTilesetCount() == 1u &&
                     rawOnlyPal->getTilesetAt(0)->size() == 1u,
                 "Merging tilesets inside one palette must not leak entries into another palette");
  }
}

} // namespace XmlLoadersFoundationExtraTests
