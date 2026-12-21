#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/Palette/Palette.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "IO/BrushXmlReader.h"
#include "IO/CreatureXmlReader.h"
#include "IO/DoodadXmlHelper.h"
#include "IO/ItemXmlReader.h"
#include "IO/MaterialsXmlReader.h"
#include "IO/PaletteXmlReader.h"
#include "IO/TilesetXmlReader.h"
#include "Services/ItemDefinitionResolver.h"
#include <filesystem>
#include <fstream>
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

void writeFile(const fs::path &path, std::string_view content) {
  fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary);
  require(static_cast<bool>(out), "failed to write temp file: " + path.string());
  out << content;
}

void testReservedAndDuplicateBrushes(const fs::path &tmp) {
  using namespace MapEditor::Brushes;
  BrushRegistry registry;
  MapEditor::IO::BrushXmlReader reader({&registry, nullptr});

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
  MapEditor::IO::BrushXmlReader reader({&registry, nullptr});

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
  MapEditor::IO::parseDoodadBrush(doc.child("brush"), "nested_doodad", 100,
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
  require(res.success && res.items.size() == 7,
          "ItemXmlReader 65535/swap/fromclientid count mismatch: " +
              std::to_string(res.items.size()));
  require(res.items[1].server_id == 65535, "toid=65535 must not overflow");
  require(res.items[0].maxTextLen == 120 &&
              res.items[0].slot_position == MapEditor::Domain::SlotPosition::Right &&
              res.items[0].force_use == true && res.items[0].useable == true &&
              res.items[0].full_tile == true && !res.items[0].armor.has_value(),
          "ItemXmlReader flags/maxtextlength/non-throwing parse mismatch");
  require(res.items[2].server_id == 500 &&
              res.items[2].slot_position == MapEditor::Domain::SlotPosition::Left,
          "inverted range swap or left-hand failed");
  require(res.items[5].server_id == 0 && res.items[5].client_id == 900 &&
              res.items[5].useable == true,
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

  MapEditor::IO::MaterialsXmlReader reader(
      brushes, tilesets, palettes,
      {.on_metaitem = [&store](uint16_t id) { store.ensureMetaItem(id); }});
  require(reader.load(tmp / "materials.xml"), "MaterialsXmlReader load failed");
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

  MapEditor::IO::TilesetXmlReader tReader(brushes, tilesets);
  require(tReader.loadTilesetFile(colFile), "collection tileset load failed");
  require(tReader.loadTilesetFile(inlineFile), "inline creature tileset load failed");

  auto *props = tilesets.getTilesetBySourceFile(fs::absolute(colFile));
  require(props && !props->getBrushes().empty(), "Props tileset empty");
  auto *resolved = props->getBrushes().front();
  require(resolved->getType() == MapEditor::Brushes::BrushType::Creature,
          "creature placeholder must prefer getBrushForCreature over same-named doodad");
  require(resolved->hasCollection(),
          "tilesets/collections/ must mark brush as collection");

  auto *merchant = dynamic_cast<MapEditor::Brushes::CreatureBrush *>(
      brushes.getBrushForCreature("Merchant"));
  require(merchant && merchant->isNpc() &&
              merchant->getPreviewDescriptor().outfit.lookItem == 2148,
          "inline creature must preserve isNpc, lookitem, and creature binding");

  MapEditor::IO::PaletteXmlReader pReader(tilesets, palettes);
  require(pReader.load(palFile), "palette load failed");
  require(merchant->hasCollection(),
          "Collection palette must mark contained brushes with setCollection()");
}

} // namespace

int main() {
  try {
    const fs::path tmp =
        fs::temp_directory_path() / "tme-xml-loaders-foundation-tests";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp);

    testReservedAndDuplicateBrushes(tmp);
    testWindowDoorFriendIdAndCarpetGuard(tmp);
    testDoodadAlternatesAndCompositeSubtype();
    testCreatureXmlReaderAndNpcFlag(tmp);
    testItemXmlReaderEdgeCasesAndFlags(tmp);
    testMaterialsMetaItemAndOptionalBorder(tmp);
    testTilesetCreaturePlaceholderAndCollection(tmp);

    fs::remove_all(tmp, ec);
    std::cout << "XmlLoadersFoundationTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "XmlLoadersFoundationTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
