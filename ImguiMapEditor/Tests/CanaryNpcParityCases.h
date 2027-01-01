#pragma once

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Outfit.h"
#include "Domain/Tile.h"
#include "IO/CreatureXmlReader.h"
#include "IO/OtCreatureXmlReader.h"
#include "IO/Protobuf/CatalogContentCodec.h"
#include "IO/Protobuf/ProtobufSpriteStore.h"
#include "Brushes/Xml/TilesetXmlReader.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Services/ClientDataService.h"
#include "Services/CreatureImportService.h"
#include "Services/Search/ItemCatalogService.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "UI/Helpers/AllBrushesModel.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Windows/PaletteWindowManager.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace CanaryNpcParityCases {

namespace fs = std::filesystem;

template <typename RequireFn, typename WriteFn>
void runOtCreatureImportAndPaletteTests(const fs::path &root,
                                        RequireFn &&require,
                                        WriteFn &&writeTextFile) {
  using namespace MapEditor::Domain;
  using namespace MapEditor::IO;
  using namespace MapEditor::Services;
  using namespace MapEditor::UI;
  using MapEditor::Brushes::BrushRegistry;

  const fs::path ot_dir = root / "ot_import";
  writeTextFile(
      ot_dir / "monsters.xml",
      "<monsters>\n"
      "  <monster name=\"Index Boss\" file=\"bosses/index_boss.xml\"/>\n"
      "</monsters>\n");
  writeTextFile(
      ot_dir / "bosses" / "index_boss.xml",
      "<monster name=\"Index Boss\">\n"
      "  <look type=\"35\" head=\"10\" body=\"20\" legs=\"30\" feet=\"40\"/>\n"
      "</monster>\n");
  writeTextFile(
      ot_dir / "npcs" / "Hanna.xml",
      "<npc name=\"Hanna The Jeweller\">\n"
      "  <look type=\"136\" head=\"11\" body=\"22\" legs=\"33\" feet=\"44\" addons=\"2\"/>\n"
      "</npc>\n");
  writeTextFile(
      ot_dir / "bad_spawns.xml",
      "<spawns><spawn centerx=\"1\" centery=\"1\" centerz=\"7\" radius=\"1\"/></spawns>\n");

  require(OtCreatureXmlReader::classifyXmlFile(ot_dir / "monsters.xml") ==
              CreatureXmlFileKind::CreatureDefinitions,
          "monsters.xml must classify as CreatureDefinitions");
  require(OtCreatureXmlReader::classifyXmlFile(ot_dir / "npcs" / "Hanna.xml") ==
              CreatureXmlFileKind::CreatureDefinitions,
          "Hanna.xml must classify as CreatureDefinitions");
  require(OtCreatureXmlReader::classifyXmlFile(ot_dir / "bad_spawns.xml") ==
              CreatureXmlFileKind::SpawnPlacements,
          "bad_spawns.xml must classify as SpawnPlacements");

  const auto rejected = OtCreatureXmlReader::read(ot_dir / "bad_spawns.xml");
  require(!rejected.success && !rejected.error.empty(),
          "OtCreatureXmlReader must reject <spawns> placement files");

  const auto idx_res = OtCreatureXmlReader::read(ot_dir / "monsters.xml");
  require(idx_res.success && idx_res.creatures.size() == 1u &&
              idx_res.creatures[0]->name == "Index Boss" &&
              !idx_res.creatures[0]->is_npc &&
              idx_res.creatures[0]->outfit.lookType == 35 &&
              idx_res.creatures[0]->outfit.lookHead == 10,
          "OT <monsters> index import failed");

  const auto npc_res = OtCreatureXmlReader::read(ot_dir / "npcs" / "Hanna.xml");
  require(npc_res.success && npc_res.creatures.size() == 1u &&
              npc_res.creatures[0]->name == "Hanna" &&
              npc_res.creatures[0]->is_npc &&
              npc_res.creatures[0]->outfit.lookType == 136 &&
              npc_res.creatures[0]->outfit.lookAddons == 2,
          "Standalone OT <npc> must use filename stem as lookup name");

  // Full CreatureImportService flow: resolve missing placeholder, re-stamp map,
  // populate "Creature" -> "Imported", and live-refresh PaletteWindowManager.
  ClientDataService cd;
  for (uint32_t lt : {35u, 128u, 136u}) {
    ClientItem ci;
    ci.id = lt;
    ci.sprite_ids = {lt * 10u};
    cd.registerOutfitData(ci);
  }
  cd.addMissingCreatureType("Hanna", true);

  BrushRegistry brushes;
  TilesetService tilesets(brushes);
  tilesets.setClientDataService(&cd);

  ChunkedMap open_map;
  open_map.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
  auto hanna = std::make_unique<Creature>("Hanna", 60, 2, true);
  hanna->outfit = kDefaultUnknownCreatureOutfit;
  open_map.getOrCreateTile(10, 10, 7)->setCreature(std::move(hanna));

  PaletteWindowManager palette_mgr;
  palette_mgr.initialize(&cd, nullptr, nullptr, tilesets.getTilesetRegistry(),
                         tilesets.getPaletteRegistry(), nullptr, &brushes);
  palette_mgr.createNewPaletteWindow("Creature");

  const uint64_t rev_before = tilesets.getCatalogRevision();
  const std::array<ChunkedMap *, 1> maps{&open_map};
  const auto imp_npc = CreatureImportService::importFromXml(
      ot_dir / "npcs" / "Hanna.xml",
      CreatureImportService::Context{
          .client_data = &cd,
          .brush_registry = &brushes,
          .tileset_service = &tilesets,
          .open_maps = maps,
      });
  require(imp_npc.success && imp_npc.npcs_imported == 1u &&
              imp_npc.placeholders_resolved == 1u &&
              imp_npc.map_creatures_updated == 1u &&
              imp_npc.tileset_entries_added == 1u,
          "CreatureImportService NPC import metrics mismatch");
  require(tilesets.getCatalogRevision() > rev_before,
          "TilesetService catalogRevision must increment on import");

  const auto *hanna_type = cd.getCreatureType("Hanna", true);
  require(hanna_type && !hanna_type->missing && !hanna_type->standard &&
              hanna_type->outfit.lookType == 136,
          "Hanna placeholder must be resolved with lookType 136");
  const auto *map_hanna = open_map.getTile(10, 10, 7)->getCreature();
  require(map_hanna && map_hanna->outfit.lookType == 136,
          "Open map creature Hanna must be re-stamped with lookType 136");

  palette_mgr.refreshAfterCatalogMutation();
  const auto *creature_pal =
      tilesets.getPaletteRegistry().getPalette("Creature");
  const auto *imported_ts = tilesets.getTilesetRegistry().getTileset("Imported");
  require(creature_pal && imported_ts &&
              creature_pal->getTileset("Imported") != nullptr,
          "Creature palette must contain Imported tileset after import");

  std::cout << "[PASS] OtCreatureXmlReader, CreatureImportService & palette refresh\n";
}

template <typename RequireFn, typename WriteFn>
void runP1XmlSearchAllBrushesAndRenderingTests(const fs::path &root,
                                               RequireFn &&require,
                                               WriteFn &&writeTextFile) {
  using namespace MapEditor::Domain;
  using namespace MapEditor::IO;
  using namespace MapEditor::Services;
  using namespace MapEditor::Services::Search;
  using namespace MapEditor::UI;
  using MapEditor::Brushes::BrushRegistry;
  using MapEditor::Brushes::BrushType;
  using MapEditor::Brushes::CreatureBrush;
  using MapEditor::Domain::Search::FindItemQuery;

  // 1. Case-insensitive CreatureXmlReader + top-level looktypeex/lookex
  const fs::path ci_xml = root / "case_insensitive_creatures.xml";
  writeTextFile(
      ci_xml,
      "<CREATURES>\n"
      "  <CREATURE NAME=\"BoxNpc\" TYPE=\"NPC\" LOOKTYPEEX=\"2160\"/>\n"
      "  <MONSTER NAME=\"UpperDragon\">\n"
      "    <LOOK TYPE=\"34\" HEAD=\"5\"/>\n"
      "  </MONSTER>\n"
      "</CREATURES>\n");
  const auto ci_res = CreatureXmlReader::read(ci_xml);
  require(ci_res.success && ci_res.creatures.size() == 2u,
          "Case-insensitive CreatureXmlReader failed");
  require(ci_res.creatures[0]->name == "BoxNpc" &&
              ci_res.creatures[0]->is_npc &&
              ci_res.creatures[0]->outfit.lookItem == 2160,
          "Top-level LOOKTYPEEX must populate outfit.lookItem");
  require(ci_res.creatures[1]->name == "UpperDragon" &&
              !ci_res.creatures[1]->is_npc &&
              ci_res.creatures[1]->outfit.lookType == 34 &&
              ci_res.creatures[1]->outfit.lookHead == 5,
          "Case-insensitive <MONSTER>/<LOOK> parse failed");

  // 2. TilesetXmlReader <npc>/<monster> tags & non-exact "Town NPCs" inference
  {
    BrushRegistry reg;
    MapEditor::Domain::Tileset::TilesetRegistry ts_reg;
    Outfit mon_o{};
    mon_o.lookType = 21;
    Outfit npc_o{};
    npc_o.lookType = 128;
    reg.upsertCreatureBrush("Shadow", mon_o, false);
    reg.upsertCreatureBrush("Shadow", npc_o, true);
    reg.upsertCreatureBrush("TownGuard", npc_o, true);

    const fs::path ts_xml = root / "town_npcs_tileset.xml";
    writeTextFile(
        ts_xml,
        "<tileset name=\"Town NPCs\">\n"
        "  <creature name=\"TownGuard\"/>\n"
        "  <npc name=\"Shadow\"/>\n"
        "  <monster name=\"Shadow\"/>\n"
        "</tileset>\n");
    MapEditor::Brushes::Xml::TilesetXmlReader reader(reg, ts_reg, nullptr);
    require(reader.loadTilesetFile(ts_xml), "TilesetXmlReader failed");
    const auto *ts = ts_reg.getTileset("Town NPCs");
    require(ts && ts->size() == 3u,
            "Town NPCs tileset should contain TownGuard, NPC Shadow, and Monster Shadow");
    const auto ids = ts->getBrushIds();
    const auto *b0 =
        MapEditor::Brushes::asBrush<CreatureBrush>(reg.getBrushById(ids[0]));
    const auto *b1 =
        MapEditor::Brushes::asBrush<CreatureBrush>(reg.getBrushById(ids[1]));
    const auto *b2 =
        MapEditor::Brushes::asBrush<CreatureBrush>(reg.getBrushById(ids[2]));
    require(b0 && b0->isNpc() && b1 && b1->isNpc() && b2 && !b2->isNpc(),
            "TilesetXmlReader NPC inference or <npc>/<monster> kind override mismatch");
  }

  // 3. PaletteGridFilter + ItemCatalogService "npc"/"monster"/"creature" tokens
  //    + AllBrushesModel "Monsters" / "NPCs" split.
  {
    ClientDataService cd;
    Outfit o{};
    o.lookType = 128;
    CreatureBrush mon_brush("Demon", o, false);
    CreatureBrush npc_brush("Sam", o, true);

    const auto mon_meta = resolveBrushDisplayMeta(&mon_brush, nullptr, &cd);
    const auto npc_meta = resolveBrushDisplayMeta(&npc_brush, nullptr, &cd);
    require(mon_meta.typeLabel == "Monster" && npc_meta.typeLabel == "NPC",
            "PaletteGridFilter typeLabel must distinguish Monster vs NPC");
    require(matchesPaletteFilter(npc_meta, "npc") &&
                !matchesPaletteFilter(mon_meta, "npc") &&
                matchesPaletteFilter(mon_meta, "monster") &&
                !matchesPaletteFilter(npc_meta, "monster") &&
                matchesPaletteFilter(npc_meta, "creature") &&
                matchesPaletteFilter(mon_meta, "creature"),
            "PaletteGridFilter npc/monster/creature search tokens mismatch");

    cd.addMissingCreatureType("Demon", false);
    cd.addMissingCreatureType("Sam", true);
    ItemCatalogService catalog;
    std::vector<size_t> matches;
    catalog.query(cd, FindItemQuery{.text = "npc", .include_creatures = true},
                  matches);
    require(matches.size() == 1u && catalog.entries()[matches[0]].name == "Sam",
            "ItemCatalogService 'npc' query must match NPC Sam only");
    catalog.query(cd,
                  FindItemQuery{.text = "monster", .include_creatures = true},
                  matches);
    require(matches.size() == 1u &&
                catalog.entries()[matches[0]].name == "Demon",
            "ItemCatalogService 'monster' query must match Monster Demon only");
    catalog.query(cd,
                  FindItemQuery{.text = "creature", .include_creatures = true},
                  matches);
    require(matches.size() == 2u,
            "ItemCatalogService 'creature' query must match both Demon and Sam");

    BrushRegistry reg;
    reg.upsertCreatureBrush("Demon", o, false);
    reg.upsertCreatureBrush("Sam", o, true);
    const auto split_cat =
        buildAllBrushesCatalog(&reg, nullptr, false, /*splitCreatures=*/true);
    require(split_cat.buckets.size() == 2u &&
                split_cat.buckets[0].type == BrushType::Creature &&
                split_cat.buckets[0].displayName == "Monsters" &&
                split_cat.buckets[1].type == BrushType::Creature &&
                split_cat.buckets[1].displayName == "NPCs",
            "AllBrushesModel must split Creature brushes into Monsters and NPCs when splitCreatures=true");

    const auto unified_cat =
        buildAllBrushesCatalog(&reg, nullptr, false, /*splitCreatures=*/false);
    const auto *demon_brush = reg.getBrushForCreature("Demon", false);
    const auto *sam_brush = reg.getBrushForCreature("Sam", true);
    require(unified_cat.buckets.size() == 1u &&
                unified_cat.buckets[0].type == BrushType::Creature &&
                unified_cat.buckets[0].displayName == "Creatures" &&
                demon_brush != nullptr && sam_brush != nullptr &&
                unified_cat.buckets[0].tileset != nullptr &&
                unified_cat.buckets[0].tileset->containsBrushId(
                    reg.getBrushId(demon_brush)) &&
                unified_cat.buckets[0].tileset->containsBrushId(
                    reg.getBrushId(sam_brush)),
            "AllBrushesModel must unify Creature brushes into 'Creatures' when splitCreatures=false");

    // Verify syncCreatureBrushesAndTilesets / syncUnassignedCreatureBrushes
    // routes standard creatures to "Others" on OTB and "Monsters"/"NPCs" on
    // Protobuf, while non-standard and missing creatures always go to "Imported".
    const fs::path sync_xml = root / "sync_creatures.xml";
    writeTextFile(
        sync_xml,
        "<creatures>\n"
        "  <creature name=\"StdDemon\" type=\"monster\" looktype=\"128\"/>\n"
        "  <creature name=\"StdSam\" type=\"npc\" looktype=\"128\"/>\n"
        "</creatures>\n");

    auto populateSyncClient = [&](ClientDataService &target,
                                  ItemDataSource src) {
      ClientItem ci;
      ci.id = 128u;
      ci.sprite_ids = {1280u};
      target.registerOutfitData(ci);
      target.setDataSource(src);
      require(target.loadCreatureData(sync_xml, nullptr, /*standard=*/true),
              "Failed to load sync_creatures.xml");
      target.addMissingCreatureType("MissingGoblin", false);
      CreatureType custom_npc;
      custom_npc.name = "CustomNpc";
      custom_npc.is_npc = true;
      custom_npc.outfit = o;
      require(target.upsertCreatureType(custom_npc, /*standard=*/false) !=
                  nullptr,
              "Failed to upsert CustomNpc");
    };

    ClientDataService otb_cd;
    populateSyncClient(otb_cd, ItemDataSource::OTB);
    BrushRegistry otb_reg;
    TilesetService otb_ts(otb_reg);
    (void)CreatureImportService::syncCreatureBrushesAndTilesets(
        otb_cd, &otb_reg, &otb_ts, /*ensure_imported_tileset=*/false);
    const auto *otb_others = otb_ts.getTilesetRegistry().getTileset("Others");
    const auto *otb_imported =
        otb_ts.getTilesetRegistry().getTileset("Imported");
    require(otb_others != nullptr && otb_imported != nullptr &&
                otb_ts.getTilesetRegistry().getTileset("Monsters") == nullptr &&
                otb_ts.getTilesetRegistry().getTileset("NPCs") == nullptr,
            "OTB sync must create 'Others' and 'Imported' without 'Monsters'/'NPCs'");
    require(otb_others->size() == 2u &&
                otb_imported->size() == 2u &&
                otb_others->containsBrushId(
                    otb_reg.getBrushId(otb_reg.getBrushForCreature("StdDemon", false))) &&
                otb_others->containsBrushId(
                    otb_reg.getBrushId(otb_reg.getBrushForCreature("StdSam", true))) &&
                otb_imported->containsBrushId(otb_reg.getBrushId(
                    otb_reg.getBrushForCreature("MissingGoblin", false))) &&
                otb_imported->containsBrushId(otb_reg.getBrushId(
                    otb_reg.getBrushForCreature("CustomNpc", true))),
            "OTB sync bucket placement mismatch");

    ClientDataService proto_cd;
    populateSyncClient(proto_cd, ItemDataSource::Protobuf);
    BrushRegistry proto_reg;
    TilesetService proto_ts(proto_reg);
    (void)CreatureImportService::syncCreatureBrushesAndTilesets(
        proto_cd, &proto_reg, &proto_ts, /*ensure_imported_tileset=*/false);
    const auto *proto_monsters =
        proto_ts.getTilesetRegistry().getTileset("Monsters");
    const auto *proto_npcs = proto_ts.getTilesetRegistry().getTileset("NPCs");
    const auto *proto_imported =
        proto_ts.getTilesetRegistry().getTileset("Imported");
    require(proto_monsters != nullptr && proto_npcs != nullptr &&
                proto_imported != nullptr &&
                proto_ts.getTilesetRegistry().getTileset("Others") == nullptr,
            "Protobuf sync must create 'Monsters', 'NPCs', and 'Imported' without 'Others'");
    require(proto_monsters->size() == 1u &&
                proto_npcs->size() == 1u &&
                proto_imported->size() == 2u &&
                proto_monsters->containsBrushId(proto_reg.getBrushId(
                    proto_reg.getBrushForCreature("StdDemon", false))) &&
                proto_npcs->containsBrushId(proto_reg.getBrushId(
                    proto_reg.getBrushForCreature("StdSam", true))) &&
                proto_imported->containsBrushId(proto_reg.getBrushId(
                    proto_reg.getBrushForCreature("MissingGoblin", false))) &&
                proto_imported->containsBrushId(proto_reg.getBrushId(
                    proto_reg.getBrushForCreature("CustomNpc", true))),
            "Protobuf sync bucket placement mismatch");

    BrushRegistry default_arg_reg;
    TilesetService default_arg_ts(default_arg_reg);
    (void)default_arg_ts.syncUnassignedCreatureBrushes(otb_cd.getCreatures());
    require(default_arg_ts.getTilesetRegistry().getTileset("Others") != nullptr &&
                default_arg_ts.getTilesetRegistry().getTileset("Monsters") ==
                    nullptr &&
                default_arg_ts.getTilesetRegistry().getTileset("NPCs") ==
                    nullptr,
            "Default syncUnassignedCreatureBrushes must use unified 'Others'");
  }

  // 4. ProtobufSpriteStore uncovered sheet gap -> std::nullopt
  {
    CatalogContentDocument doc;
    CatalogRawEntry e1;
    e1.kind = CatalogEntryKind::Sprite;
    e1.sprite = CatalogSpriteSheetEntry{"s1.bmp.lzma", 0, 1, 144, std::nullopt};
    CatalogRawEntry e2;
    e2.kind = CatalogEntryKind::Sprite;
    e2.sprite = CatalogSpriteSheetEntry{"s2.bmp.lzma", 0, 200, 343, std::nullopt};
    doc.entries.push_back(e1);
    doc.entries.push_back(e2);

    ProtobufSpriteStore store(root, doc);
    require(!store.loadDecodedSprite(150u).has_value(),
            "Uncovered Protobuf sprite sheet gap must return std::nullopt");
  }

  // 5. ChunkRenderingStrategy::computeViewKey includes catalog_epoch
  {
    ViewSettings vs;
    const uint64_t k0 =
        MapEditor::Rendering::ChunkRenderingStrategy::computeViewKey(vs);
    const uint64_t k0_explicit =
        MapEditor::Rendering::ChunkRenderingStrategy::computeViewKey(vs, false,
                                                                     0u);
    const uint64_t k1 =
        MapEditor::Rendering::ChunkRenderingStrategy::computeViewKey(vs, false,
                                                                     1u);
    const uint64_t k2 =
        MapEditor::Rendering::ChunkRenderingStrategy::computeViewKey(vs, false,
                                                                     2u);
    require(k0 == k0_explicit && k0 != k1 && k1 != k2,
            "computeViewKey must preserve default epoch=0 and vary with catalog_epoch");
  }

  // 6. AtlasManager::evictSprite handles lookup cleanup safely
  {
    MapEditor::Rendering::AtlasManager atlas;
    const uint32_t lut_id =
        MapEditor::Rendering::SpriteAtlasLUT::COLORIZED_OUTFIT_LUT_BASE + 7u;
    atlas.evictSprite(lut_id);
    atlas.evictSprite(0xFFFFFFFFu);
    require(!atlas.hasSprite(lut_id),
            "AtlasManager::evictSprite must leave sprite absent");
  }

  std::cout << "[PASS] P1 XML, search, AllBrushes split & rendering fixes\n";
}

} // namespace CanaryNpcParityCases
