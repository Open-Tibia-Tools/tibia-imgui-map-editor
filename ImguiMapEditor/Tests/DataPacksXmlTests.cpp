#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/CreatureType.h"
#include "Domain/ItemType.h"
#include "Domain/Palette/Palette.h"
#include "Domain/Tile.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "IO/CreatureXmlReader.h"
#include "IO/ItemXmlReader.h"
#include "Brushes/Xml/MaterialsXmlReader.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionPersistence.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "Tests/TestEntry.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace {

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

struct LoadedPackSummary {
  bool ok = false;
  size_t brushCount = 0;
  size_t tilesetCount = 0;
  size_t paletteCount = 0;
  size_t creatureCount = 0;
  size_t monsterCount = 0;
  size_t npcCount = 0;
  size_t metaitemCount = 0;
  std::vector<uint16_t> metaitemIds;
  std::vector<std::string> itemWarnings;
  size_t optionalBorderCount = 0;
};

LoadedPackSummary loadPack(const fs::path &versionDir,
                           MapEditor::Brushes::BrushRegistry &brushes,
                           MapEditor::Domain::Tileset::TilesetRegistry &tilesets,
                           MapEditor::Domain::Palette::PaletteRegistry &palettes) {
  LoadedPackSummary summary;
  MapEditor::Brushes::Xml::MaterialsXmlReader::DataHooks hooks;
  hooks.load_creatures =
      [&](const fs::path &file,
          const MapEditor::Brushes::Xml::MaterialsXmlReader::DataHooks::CreatureVisitor &visit) {
        const auto res = MapEditor::IO::CreatureXmlReader::read(file);
        if (!res.success) {
          return false;
        }
        for (const auto &c : res.creatures) {
          if (!c) continue;
          ++summary.creatureCount;
          if (c->is_npc) ++summary.npcCount;
          else ++summary.monsterCount;
          visit(*c);
        }
        return true;
      };
  hooks.load_items = [&](const fs::path &file) {
    const auto res = MapEditor::IO::ItemXmlReader::load(file);
    for (const auto &w : res.warnings) {
      summary.itemWarnings.push_back(w);
    }
    return res.success;
  };
  hooks.on_metaitem = [&](uint16_t id) {
    ++summary.metaitemCount;
    summary.metaitemIds.push_back(id);
  };

  MapEditor::Brushes::Xml::MaterialsXmlReader reader(brushes, tilesets, palettes, std::move(hooks));
  summary.ok = reader.load(versionDir / "materials.xml").ok;
  summary.brushCount = brushes.getAllBrushes().size();
  summary.tilesetCount = tilesets.size();
  summary.paletteCount = palettes.size();
  return summary;
}

std::vector<fs::path> listVersionDirs(const fs::path &dataRoot) {
  std::vector<fs::path> dirs;
  for (const auto &entry : fs::directory_iterator(dataRoot)) {
    if (!entry.is_directory()) continue;
    const auto name = entry.path().filename().string();
    if (name == "fonts" || name == "shaders" || name == "visual_similarity_cache") continue;
    dirs.push_back(entry.path());
  }
  std::sort(dirs.begin(), dirs.end());
  return dirs;
}

void testAll37DataPacksLoad(const fs::path &dataRoot) {
  const auto dirs = listVersionDirs(dataRoot);
  require(dirs.size() == 37,
          "Expected exactly 37 version directories in data/, found " + std::to_string(dirs.size()));

  for (const auto &dir : dirs) {
    const auto verName = dir.filename().string();
    require(!fs::exists(dir / "conversion_report.json"),
            "conversion_report.json must not exist in data/" + verName);

    MapEditor::Brushes::BrushRegistry brushes;
    MapEditor::Domain::Tileset::TilesetRegistry tilesets;
    MapEditor::Domain::Palette::PaletteRegistry palettes;
    const auto sum = loadPack(dir, brushes, tilesets, palettes);
    require(sum.ok, "MaterialsXmlReader::load failed for data/" + verName);
    require(sum.brushCount > 0, "Zero brushes loaded for data/" + verName);
    require(sum.tilesetCount > 0, "Zero tilesets loaded for data/" + verName);
    require(sum.paletteCount > 0, "Zero palettes loaded for data/" + verName);

    if (verName == "1271") {
      for (const auto *reqFile : {"materials.xml", "palettes.xml", "borders/borders.xml",
                                  "brushes/brushes.xml", "creatures/creatures.xml",
                                  "items.otb", "items/items.xml"}) {
        require(fs::exists(dir / reqFile),
                std::string("Repaired data/1271 missing ") + reqFile);
      }
      require(sum.creatureCount > 0, "data/1271 loaded zero creatures");
    } else if (verName == "1525-CrystalServer") {
      require(!fs::exists(dir / "items.otb"),
              "1525-CrystalServer is expected to be protobuf-only (no items.otb)");
      require(sum.creatureCount >= 2900,
              "1525-CrystalServer expected >= 2900 creatures, got " +
                  std::to_string(sum.creatureCount));
      require(sum.monsterCount > 0 && sum.npcCount > 0,
              "1525-CrystalServer must load both monsters and NPCs");
      require(brushes.getBrush("limestone wall") != nullptr,
              "1525-CrystalServer duplicate merge check: 'limestone wall' missing");
      auto *plantWall = brushes.getBrush("plant wall");
      require(plantWall != nullptr &&
                  plantWall->getType() ==
                      MapEditor::Brushes::BrushType::WallDecoration,
              "1525-CrystalServer 'plant wall' must be WallDecorationBrush");
      auto *stoneWall = dynamic_cast<MapEditor::Brushes::WallBrush *>(
          brushes.getBrush("stone wall"));
      require(stoneWall != nullptr, "1525-CrystalServer 'stone wall' missing");
      const auto swUnlocked = stoneWall->getDoorItemForAlign(
          MapEditor::Brushes::WallAlign::Horizontal,
          MapEditor::Brushes::DoorType::Normal, false, false);
      const auto swLocked = stoneWall->getDoorItemForAlign(
          MapEditor::Brushes::WallAlign::Horizontal,
          MapEditor::Brushes::DoorType::Normal, false, true);
      require(swUnlocked && swLocked && !swUnlocked->isLocked &&
                  swLocked->isLocked &&
                  swUnlocked->getItem() != swLocked->getItem(),
              "1525-CrystalServer 'stone wall' must have distinct unlocked & locked closed normal doors");
      auto *spikes1 = dynamic_cast<MapEditor::Brushes::DoodadBrush *>(
          brushes.getBrush("spikes"));
      auto *spikes2 = dynamic_cast<MapEditor::Brushes::DoodadBrush *>(
          brushes.getBrush("spikes 2"));
      require(spikes1 != nullptr && spikes2 != nullptr,
              "1525-CrystalServer duplicate doodad 'spikes' must register both 'spikes' and 'spikes 2'");
      require(spikes1->isDraggable() && !spikes2->isDraggable(),
              "1525-CrystalServer 'spikes' (draggable=true) and 'spikes 2' (draggable=false) must preserve distinct flags");
      auto *bigBrownTable = dynamic_cast<MapEditor::Brushes::DoodadBrush *>(
          brushes.getBrush("new big brown table, horizontal"));
      require(bigBrownTable != nullptr &&
                  bigBrownTable->getAlternativeCount() == 9,
              "1525-CrystalServer 'new big brown table, horizontal' must load as DoodadBrush with 9 alternatives");
      auto *rafzan = dynamic_cast<MapEditor::Brushes::DoodadBrush *>(
          brushes.getBrush("rafzan statue"));
      require(rafzan != nullptr && rafzan->getAlternativeCount() == 2,
              "1525-CrystalServer 'rafzan statue' must load both alternatives (17957 and 17958)");
      size_t lookIdOnlyCount = 0;
      size_t highItemIdRefs = 0;
      for (const auto *b : brushes.getAllBrushes()) {
        const auto *d = dynamic_cast<const MapEditor::Brushes::DoodadBrush *>(b);
        if (!d) continue;
        if (d->getPreviewDescriptor().kind ==
            MapEditor::Brushes::BrushPreviewKind::ClientItem) {
          ++lookIdOnlyCount;
        }
        for (const auto &alt : d->getAlternatives()) {
          for (const auto &s : alt.getSingleItems()) {
            if (s.itemId >= 32768u) ++highItemIdRefs;
          }
          for (const auto &c : alt.getComposites()) {
            for (const auto &t : c.tiles) {
              for (const auto &it : t.items) {
                if (it.itemId >= 32768u) ++highItemIdRefs;
              }
            }
          }
        }
      }
      require(lookIdOnlyCount >= 186,
              "1525-CrystalServer expected >= 186 lookid-only doodads, got " +
                  std::to_string(lookIdOnlyCount));
      require(highItemIdRefs >= 100,
              "1525-CrystalServer expected >= 100 doodad item refs >= 32768, got " +
                  std::to_string(highItemIdRefs));
    } else if (verName == "1098") {
      require(sum.metaitemCount == 10,
              "1098 expected 10 <metaitem> entries (80..89), got " +
                  std::to_string(sum.metaitemCount));
      for (uint16_t id = 80; id <= 89; ++id) {
        require(std::find(sum.metaitemIds.begin(), sum.metaitemIds.end(), id) !=
                    sum.metaitemIds.end(),
                "1098 missing <metaitem id=" + std::to_string(id) + ">");
      }
      const auto *collection = palettes.getPalette("Collection");
      require(collection != nullptr,
              "1098/palettes.xml Collection palette missing");
      {
        std::ifstream pf(dir / "palettes.xml");
        std::string ptext((std::istreambuf_iterator<char>(pf)),
                          std::istreambuf_iterator<char>());
        require(ptext.find("tilesets/collections/") != std::string::npos,
                "1098/palettes.xml missing tilesets/collections/ include");
      }
      auto *rockWall = dynamic_cast<MapEditor::Brushes::WallBrush *>(
          brushes.getBrush("rock wall"));
      require(rockWall != nullptr && !rockWall->getRedirectBrushes().empty(),
              "1098 'rock wall' <friend id=\"plaster wall\" redirect=\"true\"/> must resolve");
      auto *mossy1 = dynamic_cast<MapEditor::Brushes::DoodadBrush *>(
          brushes.getBrush("mossy stone"));
      auto *mossy2 = dynamic_cast<MapEditor::Brushes::DoodadBrush *>(
          brushes.getBrush("mossy stone 2"));
      require(mossy1 != nullptr && mossy2 != nullptr &&
                  mossy1->getAlternativeCount() == 1 &&
                  mossy2->getAlternativeCount() == 1,
              "1098 duplicate 'mossy stone' must split into two single-alt doodad brushes");
      bool mossy2Adjacent = false;
      const auto mossy1Id = brushes.getBrushId(mossy1);
      const auto mossy2Id = brushes.getBrushId(mossy2);
      for (const auto *ts : tilesets.getAllTilesets()) {
        if (!ts) continue;
        const auto tsBrushIds = ts->getBrushIds();
        for (size_t bi = 0; bi + 1 < tsBrushIds.size(); ++bi) {
          if (tsBrushIds[bi] == mossy1Id && tsBrushIds[bi + 1] == mossy2Id) {
            mossy2Adjacent = true;
          }
        }
      }
      require(mossy2Adjacent,
              "1098 disambiguated 'mossy stone 2' must immediately follow 'mossy stone' in tileset");
      {
        auto *wallsTs = tilesets.getTilesetBySourceFile(
            fs::absolute(dir / "tilesets" / "raw" / "Walls.xml"));
        require(wallsTs != nullptr, "1098 tilesets/raw/Walls.xml missing");
        for (uint16_t id = 1202; id <= 1205; ++id) {
          auto *raw = brushes.getOrCreateRAWBrush(id);
          require(wallsTs->containsBrushId(brushes.getBrushId(raw)),
                  "1098 raw/Walls.xml missing normalized range item " +
                      std::to_string(id));
        }
        auto *trinketsTs = tilesets.getTilesetBySourceFile(
            fs::absolute(dir / "tilesets" / "items_and_raw" / "Trinkets.xml"));
        require(trinketsTs != nullptr,
                "1098 tilesets/items_and_raw/Trinkets.xml missing");
        for (uint16_t id = 2041; id <= 2049; ++id) {
          auto *raw = brushes.getOrCreateRAWBrush(id);
          require(trinketsTs->containsBrushId(brushes.getBrushId(raw)),
                  "1098 items_and_raw/Trinkets.xml missing fixed range item " +
                      std::to_string(id));
        }
      }
      auto *bottles = dynamic_cast<MapEditor::Brushes::DoodadBrush *>(
          brushes.getBrush("bottles"));
      require(bottles != nullptr && bottles->getAlternativeCount() > 0,
              "1098 'bottles' doodad brush missing");
      for (const auto &alt : bottles->getAlternatives()) {
        for (const auto &s : alt.getSingleItems()) {
          require(!s.subtype.has_value(),
                  "1098 'bottles' omitted subtype must remain std::nullopt (defaults to LIQUID_NONE)");
        }
      }
      // Verify 1098 normal closed-door locked="true" flags match items.xml.
      const auto itemsRes = MapEditor::IO::ItemXmlReader::load(dir / "items" / "items.xml");
      require(itemsRes.success, "Failed to load data/1098/items/items.xml");
      std::unordered_map<uint16_t, const MapEditor::IO::XmlItemFragment *> xmlById;
      for (const auto &frag : itemsRes.items) {
        if (frag.server_id <= 0xFFFFu) {
          xmlById[static_cast<uint16_t>(frag.server_id)] = &frag;
        }
      }
      auto isLockedXmlDesc = [](const MapEditor::IO::XmlItemFragment *f) {
        if (!f) return false;
        const bool descLocked = f->description &&
            (f->description->find("It is locked.") != std::string::npos ||
             f->description->find("tightly closed") != std::string::npos);
        const bool suffixLocked = f->editor_suffix &&
            f->editor_suffix->find("(Locked)") != std::string::npos;
        return descLocked || suffixLocked;
      };
      for (const uint16_t unlockedId : {uint16_t{6795}, uint16_t{6797}, uint16_t{19840}, uint16_t{19849}, uint16_t{19980}, uint16_t{19989}, uint16_t{12188}}) {
        bool found = false;
        for (const auto *b : brushes.getAllBrushes()) {
          if (const auto *wb = dynamic_cast<const MapEditor::Brushes::WallBrush *>(b)) {
            if (const auto dn = wb->findDoorForItem(unlockedId)) {
              require(!dn->isLocked && !isLockedXmlDesc(xmlById[unlockedId]),
                      "1098 unlocked normal door mismatch for id " + std::to_string(unlockedId));
              found = true;
              break;
            }
          }
        }
        require(found, "1098 missing unlocked door id " + std::to_string(unlockedId));
      }
      for (const uint16_t lockedId : {uint16_t{6799}, uint16_t{6801}, uint16_t{19841}, uint16_t{19850}, uint16_t{19981}, uint16_t{19990}, uint16_t{12189}}) {
        bool found = false;
        for (const auto *b : brushes.getAllBrushes()) {
          if (const auto *wb = dynamic_cast<const MapEditor::Brushes::WallBrush *>(b)) {
            if (const auto dn = wb->findDoorForItem(lockedId)) {
              require(dn->isLocked && isLockedXmlDesc(xmlById[lockedId]),
                      "1098 locked normal door mismatch for id " + std::to_string(lockedId));
              found = true;
              break;
            }
          }
        }
        require(found, "1098 missing locked door id " + std::to_string(lockedId));
      }
      for (const auto *b : brushes.getAllBrushes()) {
        const auto *wb = dynamic_cast<const MapEditor::Brushes::WallBrush *>(b);
        if (!wb) continue;
        for (const auto &alignDoors : wb->getDoorNodes()) {
          for (const auto &dn : alignDoors) {
            if (dn.type != MapEditor::Brushes::DoorType::Normal || dn.isOpen || dn.isLocked) continue;
            for (const uint32_t id : dn.items) {
              // 1210 is unlocked in brushes.xml; 1098/items.xml erroneously groups it in fromid=1209 toid=1210.
              if (id > 0 && id <= 0xFFFFu && id != 1210u) {
                require(!isLockedXmlDesc(xmlById[static_cast<uint16_t>(id)]),
                        "1098 brush '" + wb->getName() + "' has unlocked normal door id " +
                            std::to_string(id) + " marked locked in items.xml");
              }
            }
          }
        }
      }
    } else if (verName == "760") {
      require(sum.metaitemCount == 0,
              "760 expected 0 <metaitem> entries, got " + std::to_string(sum.metaitemCount));
    } else if (verName == "1010") {
      auto *wagon = dynamic_cast<MapEditor::Brushes::DoodadBrush *>(
          brushes.getBrush("white caravan wagon"));
      require(wagon != nullptr && wagon->getAlternativeCount() >= 2,
              "1010 'white caravan wagon' nested <alternate> must preserve >= 2 alternatives");
    } else if (verName == "1290" || verName == "1330") {
      require(brushes.getBrush("ice") != nullptr,
              verName + " duplicate-merged 'ice' brush missing");
      auto *ice = dynamic_cast<MapEditor::Brushes::GroundBrush *>(brushes.getBrush("ice"));
      require(ice != nullptr && !ice->getGroundItems().empty(),
              verName + " merged 'ice' brush must retain ground items");
    }
  }
  std::cout << "[PASS] All 37 bundled data packs loaded cleanly\n";
}

void testOptionalBordersAndItemWarnings(const fs::path &dataRoot) {
  MapEditor::Brushes::BrushRegistry brushes;
  MapEditor::Domain::Tileset::TilesetRegistry tilesets;
  MapEditor::Domain::Palette::PaletteRegistry palettes;
  const auto sum = loadPack(dataRoot / "1098", brushes, tilesets, palettes);
  require(sum.ok, "1098 reload failed");

  bool sawOptional = false;
  bool sawNonOptional = false;
  for (uint32_t id = 1; id < 300; ++id) {
    if (const auto *tpl = brushes.getBorderTemplate(id)) {
      if (tpl->isOptional()) sawOptional = true;
      else sawNonOptional = true;
    }
  }
  require(sawOptional && sawNonOptional,
          "1098 borders must include both optional and non-optional BorderBlocks");

  const fs::path tmpXml = fs::temp_directory_path() / "tme_bad_num_attr_test.xml";
  {
    std::ofstream out(tmpXml);
    out << "<items><item id=\"100\" name=\"BadNum\">"
           "<attribute key=\"weight\" value=\"abc\"/>"
           "<attribute key=\"armor\" value=\"notanint\"/>"
           "</item></items>";
  }
  const auto itemRes = MapEditor::IO::ItemXmlReader::load(tmpXml);
  fs::remove(tmpXml);
  require(itemRes.success && itemRes.items.size() == 1,
          "ItemXmlReader must not fail on malformed numeric attributes");
  require(itemRes.warnings.size() >= 2,
          "ItemXmlReader must record warnings for malformed numeric attributes");
  std::cout << "[PASS] Optional borders & ItemXmlReader numeric warnings verified\n";
}

void testClientsTemplatesAndNativeAssets(const fs::path &sourceDir, const fs::path &dataRoot) {
  const auto templates = MapEditor::Services::ClientVersionPersistence::loadTemplatesFromToml(
      sourceDir / "clients_templates.toml");
  require(!templates.empty(), "Failed to load clients_templates.toml");

  bool saw1525 = false;
  bool saw1271 = false;
  for (const auto &t : templates) {
    if (t.version == 1525) {
      require(t.data_directory == "1525-CrystalServer",
              "15.25 template dataDirectory must be '1525-CrystalServer', got '" +
                  t.data_directory + "'");
      saw1525 = true;
    } else if (t.version == 1271) {
      require(t.data_directory == "1271",
              "12.71 template dataDirectory must be '1271'");
      saw1271 = true;
    }
  }
  require(saw1525 && saw1271, "clients_templates.toml missing 15.25 or 12.71 entry");

  for (const auto &dir : listVersionDirs(dataRoot)) {
    require(fs::exists(dir / "materials.xml"),
            "Bundled version missing materials.xml: " + dir.filename().string());
  }

  for (const auto *rel : {"background.jpg", "hotkeys.toml", "menubar.toml",
                          "mounts.xml", "preview_items.toml",
                          "visual_similarity_cache/README.md"}) {
    const auto p = dataRoot / rel;
    require(fs::exists(p) && fs::file_size(p) > 0,
            std::string("ImGui-native asset missing or empty: data/") + rel);
  }
  const auto faFontPath = sourceDir / "ext" / "fontawesome6" / "fa-solid-900.ttf";
  require(fs::exists(faFontPath) && fs::file_size(faFontPath) > 0,
          "FontAwesome asset missing or empty: ImguiMapEditor/ext/fontawesome6/fa-solid-900.ttf");
  const auto shadersDir = sourceDir / "shaders";
  require(fs::is_directory(shadersDir) &&
              fs::directory_iterator(shadersDir) != fs::directory_iterator(),
          "ImguiMapEditor/shaders/ must be non-empty");
  require(fs::exists(sourceDir / "clients_templates.toml"),
          "ImguiMapEditor/clients_templates.toml missing");
  std::cout << "[PASS] clients_templates.toml & ImGui-native assets verified\n";
}

void testCarpetAndTableDataPackParity(const fs::path &dataRoot) {
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;

  // 1. 760: alone-less tables (e.g. altar) paint via fallback; horizontal-less tables (counter)
  {
    require(fs::exists(dataRoot / "760" / "materials.xml"),
            "Bundled data/760/materials.xml missing");
    BrushRegistry brushes;
    Tileset::TilesetRegistry tilesets;
    Palette::PaletteRegistry palettes;
    require(loadPack(dataRoot / "760", brushes, tilesets, palettes).ok,
            "760 reload failed");

    auto *altar = dynamic_cast<TableBrush *>(brushes.getBrush("altar"));
    require(altar != nullptr, "760 'altar' TableBrush missing");
    require(altar->getItemsForAlign(TableAlign::Alone).empty() &&
                !altar->getItemsForAlign(TableAlign::North).empty(),
            "760 'altar' expected alone-less with North bucket");
    ChunkedMap map;
    map.createNew(16, 16, 760);
    DrawContext ctx{.brushRegistry = &brushes,
                    .ownerBrushId = brushes.getBrushId(altar)};
    require(altar->placeAloneTile(*map.getOrCreateTile({5, 5, 7}), ctx) &&
                map.getTile({5, 5, 7})->getItemCount() == 1,
            "760 alone-less 'altar' must paint via selectItemWithFallback");

    auto *counter = dynamic_cast<TableBrush *>(brushes.getBrush("counter"));
    require(counter != nullptr &&
                counter->getItemsForAlign(TableAlign::Horizontal).empty() &&
                !counter->getItemsForAlign(TableAlign::East).empty(),
            "760 'counter' expected horizontal-less table brush");
  }

  // 2. 1098: 4-diagonal carpet 'ice floe' defines all 4 diagonal buckets + center
  {
    require(fs::exists(dataRoot / "1098" / "materials.xml"),
            "Bundled data/1098/materials.xml missing");
    BrushRegistry brushes;
    Tileset::TilesetRegistry tilesets;
    Palette::PaletteRegistry palettes;
    require(loadPack(dataRoot / "1098", brushes, tilesets, palettes).ok,
            "1098 reload failed");
    auto *iceFloe = dynamic_cast<CarpetBrush *>(brushes.getBrush("ice floe"));
    require(iceFloe != nullptr, "1098 'ice floe' CarpetBrush missing");
    for (const EdgeType e : {EdgeType::DNW, EdgeType::DNE, EdgeType::DSE,
                             EdgeType::DSW, EdgeType::Center}) {
      require(!iceFloe->getItemsForEdge(e).empty(),
              "1098 'ice floe' missing expected edge/diagonal bucket");
    }
  }

  // 3. 1330: (tiny) carpet vs GroundBrush priority in BrushRegistry
  {
    require(fs::exists(dataRoot / "1330" / "materials.xml"),
            "Bundled data/1330/materials.xml missing");
    BrushRegistry brushes;
    Tileset::TilesetRegistry tilesets;
    Palette::PaletteRegistry palettes;
    require(loadPack(dataRoot / "1330", brushes, tilesets, palettes).ok,
            "1330 reload failed");
    auto *seaTiny = dynamic_cast<CarpetBrush *>(brushes.getBrush("sea (tiny)"));
    require(seaTiny != nullptr &&
                seaTiny->getItemsForEdge(EdgeType::Center).empty() &&
                !seaTiny->getItemsForEdge(EdgeType::S).empty(),
            "1330 'sea (tiny)' expected center-less CarpetBrush with S bucket");
    const uint16_t sharedBorderId =
        seaTiny->getItemsForEdge(EdgeType::S).front().first;
    require(brushes.isRegisteredBorderItem(sharedBorderId),
            "1330 'sea (tiny)' S item must be a registered border item");
    auto *primary = brushes.getBrushForItem(sharedBorderId);
    require(primary != nullptr && primary->getType() == BrushType::Ground,
            "1330 colliding border ID must prioritize GroundBrush over (tiny) CarpetBrush");
  }

  // 4. 1525-CrystalServer: lookid-only carpet preview resolution + (tiny) carpet vs GroundBrush priority
  {
    require(fs::exists(dataRoot / "1525-CrystalServer" / "materials.xml"),
            "Bundled data/1525-CrystalServer/materials.xml missing");
    BrushRegistry brushes;
    Tileset::TilesetRegistry tilesets;
    Palette::PaletteRegistry palettes;
    require(loadPack(dataRoot / "1525-CrystalServer", brushes, tilesets, palettes).ok,
            "1525-CrystalServer reload failed");

    auto *crown =
        dynamic_cast<CarpetBrush *>(brushes.getBrush("giant tree crown"));
    require(crown != nullptr &&
                crown->getPreviewDescriptor().kind ==
                    BrushPreviewKind::ClientItem &&
                crown->getPreviewDescriptor().numericId != 0,
            "1525-CrystalServer 'giant tree crown' must be lookid-only ClientItem carpet");
    const uint32_t lookCid = crown->getPreviewDescriptor().numericId;
    MapEditor::Services::ClientDataService cd;
    ItemDefinition realDef;
    realDef.server_id = 40001;
    realDef.client_id = lookCid;
    ItemDefinition decoyDef;
    decoyDef.server_id = lookCid;
    decoyDef.client_id = 59999;
    cd.getMutableItemDefinitionStore().setItems({realDef, decoyDef});
    require(MapEditor::UI::Utils::ResolveBrushDisplayServerId(crown, &cd) ==
                40001u,
            "1525-CrystalServer lookid-only carpet must resolve via client_id (40001), not decoy server_id");

    auto *seaTiny = dynamic_cast<CarpetBrush *>(brushes.getBrush("sea (tiny)"));
    require(seaTiny != nullptr && !seaTiny->getItemsForEdge(EdgeType::S).empty(),
            "1525-CrystalServer 'sea (tiny)' missing");
    const uint16_t sharedBorderId =
        seaTiny->getItemsForEdge(EdgeType::S).front().first;
    auto *primary = brushes.getBrushForItem(sharedBorderId);
    require(brushes.isRegisteredBorderItem(sharedBorderId) &&
                primary != nullptr && primary->getType() == BrushType::Ground,
            "1525-CrystalServer colliding border ID must prioritize GroundBrush over (tiny) CarpetBrush");

    // Wave 4 regression: 1525-CrystalServer NPCs vs Monsters tileset isNpc() accuracy.
    const auto *npcsTs = tilesets.getTileset("NPCs");
    const auto *monsTs = tilesets.getTileset("Monsters");
    require(npcsTs != nullptr && !npcsTs->getEntries().empty(),
            "1525-CrystalServer 'NPCs' tileset missing or empty");
    require(monsTs != nullptr && !monsTs->getEntries().empty(),
            "1525-CrystalServer 'Monsters' tileset missing or empty");
    size_t npcBrushCount = 0;
    for (const auto &entry : npcsTs->getEntries()) {
      if (const auto *b = brushes.getBrushById(Tileset::getBrushId(entry))) {
        if (const auto *cb = dynamic_cast<const CreatureBrush *>(b)) {
          require(cb->isNpc(),
                  "1525-CrystalServer NPCs tileset entry must resolve to an NPC CreatureBrush: " +
                      cb->getName());
          ++npcBrushCount;
        }
      }
    }
    size_t monBrushCount = 0;
    for (const auto &entry : monsTs->getEntries()) {
      if (const auto *b = brushes.getBrushById(Tileset::getBrushId(entry))) {
        if (const auto *cb = dynamic_cast<const CreatureBrush *>(b)) {
          require(!cb->isNpc(),
                  "1525-CrystalServer Monsters tileset entry must resolve to a monster CreatureBrush: " +
                      cb->getName());
          ++monBrushCount;
        }
      }
    }
    require(npcBrushCount > 0 && monBrushCount > 0,
            "1525-CrystalServer NPCs and Monsters tilesets must both resolve CreatureBrush entries");
  }
  std::cout << "[PASS] Carpet & Table real data pack parity (760/1098/1330/1525-CrystalServer) verified\n";
}

} // namespace

TME_TEST_MAIN(DataPacksXmlTests) {
  try {
    const fs::path sourceDir(DATA_PACKS_TESTS_SOURCE_DIR);
    const fs::path dataRoot = sourceDir.parent_path() / "data";
    testAll37DataPacksLoad(dataRoot);
    testOptionalBordersAndItemWarnings(dataRoot);
    testClientsTemplatesAndNativeAssets(sourceDir, dataRoot);
    testCarpetAndTableDataPackParity(dataRoot);
    std::cout << "DataPacksXmlTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "DataPacksXmlTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
