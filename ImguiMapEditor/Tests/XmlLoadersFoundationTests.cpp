#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/Palette/Palette.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "Brushes/Xml/BrushXmlReader.h"
#include "IO/CreatureXmlReader.h"
#include "Brushes/Xml/DoodadXmlHelper.h"
#include "IO/ItemXmlReader.h"
#include "Brushes/Xml/MaterialsXmlReader.h"
#include "Brushes/Xml/PaletteXmlReader.h"
#include "Brushes/Xml/TilesetXmlReader.h"
#include "Services/ClientDataService.h"
#include "Services/ItemDefinitionResolver.h"
#include "Tests/TestTempDir.h"
#include "Tests/XmlLoadersFoundationExtraTests.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <pugixml.hpp>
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

void writeFile(const fs::path &path, std::string_view content) {
  fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary);
  if (!out) {
    const auto u8 = path.generic_u8string();
    const std::string utf8Path(reinterpret_cast<const char *>(u8.data()),
                               u8.size());
    require(false, "failed to write temp file: " + utf8Path);
  }
  out << content;
}

void testReservedAndDuplicateBrushes(const fs::path &tmp) {
  using namespace MapEditor::Brushes;
  BrushRegistry registry;
  MapEditor::Brushes::Xml::BrushXmlReader reader({&registry});

  const fs::path p = tmp / "dup_and_reserved.xml";
  writeFile(p,
            "<brushes>"
            "  <brush name=\"ALL\" type=\"ground\" server_lookid=\"100\"><item id=\"100\" chance=\"1\"/></brush>"
            "  <brush name=\"none\" type=\"ground\" server_lookid=\"101\"><item id=\"101\" chance=\"1\"/></brush>"
            "  <brush name=\"merged_ground\" type=\"ground\" server_lookid=\"200\" z-order=\"5\">"
            "    <item id=\"200\" chance=\"1\"/>"
            "  </brush>"
            "  <brush name=\"merged_ground\" type=\"ground\">"
            "    <item id=\"201\" chance=\"1\"/>"
            "  </brush>"
            "  <brush name=\"merged_ground\" type=\"wall\" server_lookid=\"900\">"
            "    <wall type=\"horizontal\"><item id=\"900\" chance=\"1\"/></wall>"
            "  </brush>"
            "</brushes>");
  require(reader.loadFile(p), "dup_and_reserved.xml load failed");
  require(registry.getBrush("all") == nullptr && registry.getBrush("ALL") == nullptr,
          "reserved brush name 'ALL' must be rejected");
  require(registry.getBrush("none") == nullptr,
          "reserved brush name 'none' must be rejected");
  auto *gb = dynamic_cast<GroundBrush *>(registry.getBrush("merged_ground"));
  require(gb != nullptr, "mismatched duplicate type must keep original GroundBrush");
  require(gb->getZOrder() == 5, "duplicate merge must preserve z-order when omitted");
  require(gb->getGroundItems().size() == 2,
          "duplicate GroundBrush merge must append items");
}

void testWindowDoorFriendIdAndCarpetGuard(const fs::path &tmp) {
  using namespace MapEditor::Brushes;
  BrushRegistry registry;
  MapEditor::Brushes::Xml::BrushXmlReader reader({&registry});

  const fs::path p = tmp / "wall_carpet.xml";
  writeFile(p,
            "<brushes>"
            "  <brush name=\"test_wall\" type=\"wall\" server_lookid=\"1000\">"
            "    <wall type=\"horizontal\">"
            "      <item id=\"1000\" chance=\"1\"/>"
            "      <door id=\"1001\" type=\"window\"/>"
            "      <door id=\"1002\" type=\"normal\"/>"
            "    </wall>"
            "    <friend id=\"other_wall\"/>"
            "  </brush>"
            "  <brush name=\"other_wall\" type=\"wall\" server_lookid=\"1100\">"
            "    <wall type=\"horizontal\"><item id=\"1100\" chance=\"1\"/></wall>"
            "  </brush>"
            "  <brush name=\"test_carpet\" type=\"carpet\" server_lookid=\"2000\">"
            "    <carpet align=\"center\" id=\"2001\"><item id=\"2002\" chance=\"1\"/></carpet>"
            "  </brush>"
            "</brushes>");
  require(reader.loadFile(p), "wall_carpet.xml load failed");
  auto *wb = dynamic_cast<WallBrush *>(registry.getBrush("test_wall"));
  auto *other = dynamic_cast<WallBrush *>(registry.getBrush("other_wall"));
  require(wb && other, "wall brushes missing");
  const auto winDoor = wb->findDoorForItem(1001);
  const auto normDoor = wb->findDoorForItem(1002);
  require(winDoor.has_value() && winDoor->isOpen,
          "window door without open attribute must default open=true");
  require(normDoor.has_value() && !normDoor->isOpen,
          "normal door without open attribute must default open=false");
  require(wb->connectsTo(other), "wall <friend id=...> fallback failed");

  auto *cb = dynamic_cast<CarpetBrush *>(registry.getBrush("test_carpet"));
  require(cb != nullptr, "carpet brush missing");
  const auto &centerItems = cb->getItemsForEdge(EdgeType::Center);
  require(centerItems.size() == 1 && centerItems.front().first == 2002,
          "carpet use_local_id guard must skip parent id when <item> children exist");
}

void testDoodadAlternatesAndCompositeSubtype() {
  using namespace MapEditor::Brushes;
  BrushRegistry registry;
  pugi::xml_document doc;
  require(doc.load_string(
              "<brush type=\"doodad\">"
              "  <item id=\"100\" chance=\"10\"/>"
              "  <alternate/>"
              "  <alternate>"
              "    <item id=\"200\" chance=\"10\"/>"
              "    <alternate>"
              "      <composite chance=\"5\">"
              "        <tile x=\"1\" y=\"0\"><item id=\"300\" subtype=\"7\"/></tile>"
              "      </composite>"
              "    </alternate>"
              "  </alternate>"
              "</brush>"),
          "doodad XML parse failed");
  MapEditor::Brushes::Xml::parseDoodadBrush(doc.child("brush"), "nested_doodad", 100,
                                  "test.xml", registry);
  auto *db = dynamic_cast<DoodadBrush *>(registry.getBrush("nested_doodad"));
  require(db != nullptr, "nested_doodad missing");
  require(db->getMaxVariation() == 3,
          "mixed root + nested alternates must yield 3 non-empty alternatives");
  const auto *alt2 = db->getAlternative(2);
  require(alt2 && alt2->getComposites().size() == 1 &&
              alt2->getComposites()[0].tiles[0].items[0].subtype == 7,
          "composite tile item subtype=7 must be preserved");
}

void testCreatureXmlReaderAndNpcFlag(const fs::path &tmp) {
  const fs::path mPath = tmp / "monsters.xml";
  const fs::path nPath = tmp / "npcs.xml";
  writeFile(mPath,
            "<monsters><monster name=\"Orc\" lookType=\"5\" lookAddons=\"2\" lookMount=\"10\"/></monsters>");
  writeFile(nPath,
            "<npcs><npc name=\"Sam\" lookType=\"128\" lookaddon=\"1\"/></npcs>");
  const auto mRes = MapEditor::IO::CreatureXmlReader::read(mPath);
  const auto nRes = MapEditor::IO::CreatureXmlReader::read(nPath);
  require(mRes.success && mRes.creatures.size() == 1, "monsters root failed");
  require(!mRes.creatures[0]->is_npc && mRes.creatures[0]->outfit.lookType == 5 &&
              mRes.creatures[0]->outfit.lookAddons == 2 &&
              mRes.creatures[0]->outfit.lookMount == 10,
          "monster camelCase/lookAddons parse mismatch");
  require(nRes.success && nRes.creatures.size() == 1 &&
              nRes.creatures[0]->is_npc && nRes.creatures[0]->outfit.lookAddons == 1,
          "npcs root/lookaddon parse mismatch");
  MapEditor::Brushes::CreatureBrush npcBrush(nRes.creatures[0]->name,
                                             nRes.creatures[0]->outfit, true);
  require(npcBrush.isNpc(), "CreatureBrush::isNpc must reflect constructor flag");
}

void testItemXmlReaderEdgeCasesAndFlags(const fs::path &tmp) {
  const fs::path p = tmp / "items_edge.xml";
  writeFile(p,
            "<items>"
            "  <item fromid=\"65534\" toid=\"65535\" name=\"Edge\">"
            "    <attribute key=\"armor\" value=\"notanumber\"/>"
            "    <attribute key=\"maxtextlength\" value=\"120\"/>"
            "    <attribute key=\"slottype\" value=\"right-hand\"/>"
            "    <attribute key=\"forceuse\" value=\"1\"/>"
            "    <attribute key=\"multiuse\" value=\"true\"/>"
            "    <attribute key=\"fullground\" value=\"1\"/>"
            "  </item>"
            "  <item fromid=\"502\" toid=\"500\" name=\"Swapped\">"
            "    <attribute key=\"slottype\" value=\"left-hand\"/>"
            "  </item>"
            "  <item fromclientid=\"900\" toclientid=\"901\" name=\"ByClient\">"
            "    <attribute key=\"usable\" value=\"1\"/>"
            "  </item>"
            "</items>");
  const auto res = MapEditor::IO::ItemXmlReader::load(p);
  require(res.success && res.items.size() == 4,
          "ItemXmlReader 65535/inverted-noop/fromclientid count mismatch: " +
              std::to_string(res.items.size()));
  require(!res.warnings.empty(), "Inverted fromid/toid range must emit a warning");
  require(res.items[1].server_id == 65535, "toid=65535 must not overflow");
  require(res.items[0].maxTextLen == 120 &&
              res.items[0].slot_position == MapEditor::Domain::SlotPosition::Right &&
              res.items[0].force_use == true && res.items[0].useable == true &&
              res.items[0].full_tile == true && !res.items[0].armor.has_value(),
          "ItemXmlReader flags/maxtextlength/non-throwing parse mismatch");
  require(res.items[2].server_id == 0 && res.items[2].client_id == 900 &&
              res.items[2].useable == true,
          "fromclientid fragment mismatch");

  MapEditor::Domain::ItemType resolved;
  resolved.server_id = 65534;
  MapEditor::Services::ItemDefinitionResolver::mergeXmlOverride(resolved, res.items[0]);
  require(resolved.hasFlag(MapEditor::Domain::ItemFlag::ForceUse) &&
              resolved.hasFlag(MapEditor::Domain::ItemFlag::Useable) &&
              resolved.hasFlag(MapEditor::Domain::ItemFlag::FullTile),
          "ItemDefinitionResolver must merge ForceUse/Useable/FullTile");
}

void testMaterialsMetaItemAndOptionalBorder(const fs::path &tmp) {
  MapEditor::Brushes::BrushRegistry brushes;
  MapEditor::Domain::Tileset::TilesetRegistry tilesets;
  MapEditor::Domain::Palette::PaletteRegistry palettes;
  MapEditor::Domain::ItemDefinitionStore store;

  writeFile(tmp / "borders.xml",
            "<materials>"
            "  <border id=\"77\" type=\"optional\" group=\"3\">"
            "    <borderitem edge=\"n\" item=\"4444\"/>"
            "  </border>"
            "</materials>");
  writeFile(tmp / "materials.xml",
            "<materials>"
            "  <metaitem id=\"5555\"/>"
            "  <borders><include file=\"borders.xml\"/></borders>"
            "</materials>");

  MapEditor::Brushes::Xml::MaterialsXmlReader reader(
      brushes, tilesets, palettes,
      {.on_metaitem = [&store](uint16_t id) { store.ensureMetaItem(id); }});
  require(reader.load(tmp / "materials.xml").ok, "MaterialsXmlReader load failed");
  require(store.getItemTypeByServerId(5555) != nullptr,
          "<metaitem> must register server ID in ItemDefinitionStore");
  const auto *tmpl = brushes.getBorderTemplate(77);
  require(tmpl && tmpl->isOptional() && tmpl->getTemplateId() == 77,
          "BorderBlock must record optional flag and templateId");
  const auto *meta = brushes.getBorderItemMetadata(4444);
  require(meta && meta->isOptional,
          "BorderItemMetadata must propagate isOptional");
}

void testTilesetCreaturePlaceholderAndCollection(const fs::path &tmp) {
  MapEditor::Brushes::BrushRegistry brushes;
  MapEditor::Domain::Tileset::TilesetRegistry tilesets;
  MapEditor::Domain::Palette::PaletteRegistry palettes;

  auto doodad = std::make_unique<MapEditor::Brushes::DoodadBrush>("Bones", 10, brushes, false);
  brushes.addBrush(std::move(doodad));

  const fs::path colFile = tmp / "tilesets" / "collections" / "Props.xml";
  const fs::path inlineFile = tmp / "tilesets" / "creatures" / "Inline.xml";
  const fs::path palFile = tmp / "palettes.xml";
  writeFile(colFile,
            "<tileset name=\"Props\"><creature name=\"Bones\"/></tileset>");
  writeFile(inlineFile,
            "<tileset name=\"Inline\">"
            "  <creature name=\"Merchant\" type=\"npc\" lookitem=\"2148\"/>"
            "  <creature name=\"Bones\" type=\"monster\" looktype=\"33\"/>"
            "</tileset>");
  writeFile(palFile,
            "<palettes>"
            "  <palette name=\"Collection\">"
            "    <tileset><include file=\"tilesets/creatures/Inline.xml\"/></tileset>"
            "  </palette>"
            "</palettes>");

  MapEditor::Brushes::Xml::TilesetXmlReader tReader(brushes, tilesets);
  require(tReader.loadTilesetFile(colFile), "collection tileset load failed");
  require(tReader.loadTilesetFile(inlineFile), "inline creature tileset load failed");

  auto *props = tilesets.getTilesetBySourceFile(fs::absolute(colFile));
  require(props && !props->getBrushIds().empty(), "Props tileset empty");
  auto *resolved = brushes.getBrushById(props->getBrushIds().front());
  require(resolved != nullptr &&
              resolved->getType() == MapEditor::Brushes::BrushType::Creature,
          "creature placeholder must prefer getBrushForCreature over same-named doodad");
  require(resolved->hasCollection(),
          "tilesets/collections/ must mark brush as collection");

  auto *merchant = dynamic_cast<MapEditor::Brushes::CreatureBrush *>(
      brushes.getBrushForCreature("Merchant", true));
  require(merchant && merchant->isNpc() &&
              merchant->getPreviewDescriptor().outfit.lookItem == 2148,
          "inline creature must preserve isNpc, lookitem, and creature binding");

  MapEditor::Brushes::Xml::PaletteXmlReader pReader(tilesets, palettes, &brushes);
  require(pReader.load(palFile), "palette load failed");
  require(merchant->hasCollection(),
          "Collection palette must mark contained brushes with setCollection()");
}

void testCarpetTableXmlHardeningAndPreviewResolver(const fs::path &tmp) {
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;

  // 1. Carpet invalid/missing align (EdgeType::None) rejected,
  //    case-insensitive tags, Table use_local_id mutual exclusion,
  //    parseItemId negative/overflow/non-int rejection, chance malformed/negative.
  {
    BrushRegistry reg;
    MapEditor::Brushes::Xml::BrushXmlReader reader({&reg});
    const fs::path p = tmp / "carpet_table_hardening.xml";
    writeFile(
        p,
        "<brushes>"
        "  <brush name=\"bad_align_carpet\" type=\"carpet\" server_lookid=\"2100\">"
        "    <carpet align=\"invalid_edge\" id=\"2101\"/>"
        "    <carpet id=\"2102\"/>"
        "    <carpet align=\"center\" id=\"2103\"/>"
        "  </brush>"
        "  <BRUSH name=\"ci_carpet\" type=\"CARPET\" server_lookid=\"2200\">"
        "    <ALTERNATE/>"
        "    <CARPET align=\"CENTER\"><ITEM id=\"2201\" chance=\"5\"/></CARPET>"
        "  </BRUSH>"
        "  <TABLE name=\"ci_table\" server_lookid=\"2300\">"
        "    <ALTERNATE/>"
        "    <TABLE align=\"ALONE\"><ITEM id=\"2301\" chance=\"7\"/></TABLE>"
        "  </TABLE>"
        "  <brush name=\"table_local_id\" type=\"table\" server_lookid=\"2400\">"
        "    <table align=\"alone\" id=\"2401\"><item id=\"2402\" chance=\"3\"/></table>"
        "    <table align=\"north\" id=\"2403\"/>"
        "  </brush>"
        "  <brush name=\"num_guard_carpet\" type=\"carpet\">"
        "    <carpet align=\"center\">"
        "      <item id=\"-5\" chance=\"1\"/>"
        "      <item id=\"70000\" chance=\"1\"/>"
        "      <item id=\"abc\" chance=\"1\"/>"
        "      <item id=\"65535\" chance=\"notanint\"/>"
        "      <item id=\"2502\" chance=\"-10\"/>"
        "      <item id=\"2503\" chance=\"0\"/>"
        "      <item id=\"2504\"/>"
        "    </carpet>"
        "  </brush>"
        "</brushes>");
    require(reader.loadFile(p), "carpet_table_hardening.xml load failed");

    auto *badCb = dynamic_cast<CarpetBrush *>(reg.getBrush("bad_align_carpet"));
    require(badCb != nullptr, "bad_align_carpet missing");
    require(badCb->getItemsForEdge(EdgeType::None).empty(),
            "Carpet invalid/missing align (EdgeType::None) must be rejected");
    const auto &badCenter = badCb->getItemsForEdge(EdgeType::Center);
    require(badCenter.size() == 1 && badCenter[0].first == 2103,
            "Valid carpet align beside invalid entries must still load");
    Item item2101(2101), item2102(2102);
    require(!badCb->ownsItem(&item2101) && !badCb->ownsItem(&item2102),
            "Rejected EdgeType::None items must not be owned by CarpetBrush");

    auto *ciCb = dynamic_cast<CarpetBrush *>(reg.getBrush("ci_carpet"));
    require(ciCb != nullptr && ciCb->getItemsForEdge(EdgeType::Center).size() == 1 &&
                ciCb->getItemsForEdge(EdgeType::Center)[0].first == 2201 &&
                ciCb->getItemsForEdge(EdgeType::Center)[0].second == 5u,
            "Case-insensitive <BRUSH>/<CARPET>/<ITEM>/<ALTERNATE> failed");

    auto *ciTb = dynamic_cast<TableBrush *>(reg.getBrush("ci_table"));
    require(ciTb != nullptr && ciTb->getItemsForAlign(TableAlign::Alone).size() == 1 &&
                ciTb->getItemsForAlign(TableAlign::Alone)[0].first == 2301 &&
                ciTb->getItemsForAlign(TableAlign::Alone)[0].second == 7u,
            "Case-insensitive <TABLE>/<ITEM>/<ALTERNATE> failed");

    auto *locTb = dynamic_cast<TableBrush *>(reg.getBrush("table_local_id"));
    require(locTb != nullptr, "table_local_id missing");
    const auto &locAlone = locTb->getItemsForAlign(TableAlign::Alone);
    const auto &locNorth = locTb->getItemsForAlign(TableAlign::North);
    require(locAlone.size() == 1 && locAlone[0].first == 2402 &&
                locAlone[0].second == 3u,
            "Table use_local_id must skip parent id when <item> children exist");
    require(locNorth.size() == 1 && locNorth[0].first == 2403 &&
                locNorth[0].second == 1u,
            "Table parent id must load when no <item> children exist");

    auto *numCb = dynamic_cast<CarpetBrush *>(reg.getBrush("num_guard_carpet"));
    require(numCb != nullptr, "num_guard_carpet missing");
    const auto &nums = numCb->getItemsForEdge(EdgeType::Center);
    require(nums.size() == 4,
            "parseItemId must reject negative/overflow/non-int IDs");
    require(nums[0].first == 65535 && nums[0].second == 1u,
            "id=65535 must succeed and malformed chance must default to 1");
    require(nums[1].first == 2502 && nums[1].second == 0u,
            "Negative chance must clamp to 0");
    require(nums[2].first == 2503 && nums[2].second == 0u,
            "Explicit chance=0 must remain 0");
    require(nums[3].first == 2504 && nums[3].second == 1u,
            "Omitted chance must default to 1");
  }

  // 2. lastLoadCount_ accurate when brushes are skipped (reserved/mismatch/unknown)
  {
    BrushRegistry reg;
    MapEditor::Brushes::Xml::BrushXmlReader reader({&reg});
    const fs::path p = tmp / "load_count_guard.xml";
    writeFile(
        p,
        "<brushes>"
        "  <brush name=\"cnt_ground\" type=\"ground\" server_lookid=\"100\"><item id=\"100\" chance=\"1\"/></brush>"
        "  <brush name=\"ALL\" type=\"ground\"><item id=\"101\" chance=\"1\"/></brush>"
        "  <brush name=\"cnt_ground\" type=\"wall\"><wall type=\"horizontal\"><item id=\"102\" chance=\"1\"/></wall></brush>"
        "  <brush name=\"cnt_ground\" type=\"carpet\"><carpet align=\"center\" id=\"103\"/></brush>"
        "  <brush name=\"cnt_ground\" type=\"table\"><table align=\"alone\" id=\"104\"/></brush>"
        "  <brush name=\"cnt_unknown\" type=\"not_a_real_type\"/>"
        "  <brush name=\"cnt_carpet\" type=\"carpet\"><carpet align=\"center\" id=\"105\"/></brush>"
        "  <brush name=\"cnt_table\" type=\"table\"><table align=\"alone\" id=\"106\"/></brush>"
        "</brushes>");
    require(reader.loadFile(p), "load_count_guard.xml load failed");
    require(reader.getLastLoadCount() == 3,
            "lastLoadCount_ must count only created/merged brushes (expected 3, got " +
                std::to_string(reader.getLastLoadCount()) + ")");
  }

  // 3. ResolveBrushDisplayServerId / ResolveBrushPreview lookid-only vs server_lookid
  {
    MapEditor::Services::ClientDataService cd;
    auto mkDef = [](uint16_t sid, uint16_t cid) {
      ItemDefinition d;
      d.server_id = sid;
      d.client_id = cid;
      return d;
    };
    cd.getMutableItemDefinitionStore().setItems({
        mkDef(3100, 9100),
        mkDef(9100, 9999), // unrelated item whose server_id == lookid 9100
        mkDef(3200, 9200),
        mkDef(9250, 9998), // unrelated item whose server_id == missing lookid 9250
        mkDef(3300, 9300),
        mkDef(3301, 9301),
    });

    BrushRegistry reg;
    MapEditor::Brushes::Xml::BrushXmlReader reader({&reg});
    const fs::path p = tmp / "preview_lookid.xml";
    writeFile(
        p,
        "<brushes>"
        "  <brush name=\"lookid_match\" type=\"carpet\" lookid=\"9100\">"
        "    <carpet align=\"center\" id=\"3200\"/>"
        "  </brush>"
        "  <brush name=\"lookid_missing\" type=\"carpet\" lookid=\"9250\">"
        "    <carpet align=\"center\" id=\"3200\"/>"
        "  </brush>"
        "  <brush name=\"server_match\" type=\"carpet\" server_lookid=\"3300\">"
        "    <carpet align=\"center\" id=\"3301\"/>"
        "  </brush>"
        "  <brush name=\"server_missing\" type=\"carpet\" server_lookid=\"3399\">"
        "    <carpet align=\"center\" id=\"3301\"/>"
        "  </brush>"
        "  <brush name=\"merge_to_lookid\" type=\"carpet\" server_lookid=\"3300\">"
        "    <carpet align=\"center\" id=\"3200\"/>"
        "  </brush>"
        "  <brush name=\"merge_to_lookid\" type=\"carpet\" lookid=\"9100\"/>"
        "</brushes>");
    require(reader.loadFile(p), "preview_lookid.xml load failed");

    auto *lookMatch = reg.getBrush("lookid_match");
    auto *lookMiss = reg.getBrush("lookid_missing");
    auto *srvMatch = reg.getBrush("server_match");
    auto *srvMiss = reg.getBrush("server_missing");
    auto *merged = reg.getBrush("merge_to_lookid");
    require(lookMatch && lookMiss && srvMatch && srvMiss && merged,
            "preview_lookid brushes missing");

    require(MapEditor::UI::Utils::ResolveBrushDisplayServerId(lookMatch, &cd) == 3100u,
            "lookid-only carpet must resolve via client_id (3100), not unrelated server_id (9100)");
    require(MapEditor::UI::Utils::ResolveBrushDisplayServerId(lookMiss, &cd) == 3200u,
            "Missing lookid must fall back to center item (3200), not unrelated server_id (9250)");
    require(MapEditor::UI::Utils::ResolveBrushDisplayServerId(srvMatch, &cd) == 3300u,
            "server_lookid carpet must resolve server_id 3300");
    require(MapEditor::UI::Utils::ResolveBrushDisplayServerId(srvMiss, &cd) == 3301u,
            "Missing server_lookid must fall back to center item (3301)");
    require(merged->getLookId() == 0 &&
                merged->getPreviewDescriptor().kind == BrushPreviewKind::ClientItem &&
                MapEditor::UI::Utils::ResolveBrushDisplayServerId(merged, &cd) == 3100u,
            "Duplicate merge to lookid-only must clear stale lookId_ and resolve client_id");

    const auto prevLook =
        MapEditor::UI::Utils::ResolveBrushPreview(lookMatch, &cd, nullptr);
    const auto prevSrv =
        MapEditor::UI::Utils::ResolveBrushPreview(srvMatch, &cd, nullptr);
    require(prevLook.texture == nullptr && prevLook.fallbackLabel == "lookid_match" &&
                prevSrv.texture == nullptr && prevSrv.fallbackLabel == "server_match",
            "Headless ResolveBrushPreview must return fallback label cleanly");
  }
}

} // namespace

TME_TEST_MAIN(XmlLoadersFoundationTests) {
  try {
    TestHarness::ScopedTempDir tmpDir("tme_xml_loaders_foundation");
    const fs::path &tmp = tmpDir.path;

    testReservedAndDuplicateBrushes(tmp);
    testWindowDoorFriendIdAndCarpetGuard(tmp);
    testDoodadAlternatesAndCompositeSubtype();
    testCreatureXmlReaderAndNpcFlag(tmp);
    testItemXmlReaderEdgeCasesAndFlags(tmp);
    testMaterialsMetaItemAndOptionalBorder(tmp);
    testTilesetCreaturePlaceholderAndCollection(tmp);
    testCarpetTableXmlHardeningAndPreviewResolver(tmp);
    XmlLoadersFoundationExtraTests::runAll(tmp);

    std::cout << "XmlLoadersFoundationTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "XmlLoadersFoundationTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
