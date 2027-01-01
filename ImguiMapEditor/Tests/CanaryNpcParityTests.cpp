#include "Application/Coordination/OperationCoordinator.h"
#include "Application/MapLoadingService.h"
#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Outfit.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "IO/MapFormatDetector.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/SpawnXmlReader.h"
#include "Services/ClientConfig/ClientDraftStore.h"
#include "Services/ClientConfig/ClientFormMapper.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionPersistence.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "Tests/CanaryNpcParityCases.h"
#include "Tests/TestTempDir.h"
#include "Tests/TestEntry.h"

#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor::Domain;
using namespace MapEditor::IO;
using namespace MapEditor::Services;
using namespace MapEditor::Services::ClientConfig;
using MapEditor::AppLogic::MapLoadingService;
using MapEditor::Brushes::BrushRegistry;

void require(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

MapEditor::AppLogic::MapLoadingResult loadOtbmUnified(
    const MapLoadingService &loader, const fs::path &path,
    ClientDataService *client_data) {
  auto plan = loader.prepareOtbmPlan(path, 0u, client_data, false);
  if (!plan.ok) {
    MapEditor::AppLogic::MapLoadingResult err;
    err.error = std::move(plan.error);
    return err;
  }
  MapEditor::Core::ScopedOwner owner;
  MapEditor::AppLogic::MapLoadingResult result;
  bool finished = false;
  MapEditor::AppLogic::OperationCoordinator coord;
  require(loader.startOtbmLoad(
              coord, owner.token(), nullptr, std::move(plan), client_data,
              [&](MapEditor::AppLogic::MapLoadingResult r) {
                result = std::move(r);
                finished = true;
              }),
          "startOtbmLoad failed");
  for (int i = 0; i < 3000 && coord.isRunning(); ++i) {
    coord.tick();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  require(finished && !coord.isRunning(), "Unified OTBM load timed out");
  return result;
}

void writeTextFile(const fs::path &path, std::string_view content) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  require(out.good(), "Failed to open file for writing");
  out.write(content.data(), static_cast<std::streamsize>(content.size()));
  require(out.good(), "Failed to write file content");
}

void populateMinimalGround(ClientDataService &client_data,
                           uint16_t ground_id = 100) {
  ItemType ground;
  ground.server_id = ground_id;
  ground.client_id = ground_id;
  ground.group = ItemGroup::Ground;
  ground.name = "grass";
  client_data.getItemTypes().push_back(ground);
  client_data.rebuildItemIndexes();
}

void addGroundTile(ChunkedMap &map, const Position &pos,
                   uint16_t ground_id = 100) {
  Tile *tile = map.getOrCreateTile(pos);
  require(tile != nullptr, "getOrCreateTile failed");
  tile->setGround(std::make_unique<Item>(ground_id));
}

void testTownCameraCenterParity(const fs::path &root) {
  ClientVersionRegistry versions;
  ViewSettings view_settings;
  BrushRegistry brushes;
  TilesetService tilesets(brushes);
  MapLoadingService loader(versions, brushes, tilesets);

  ClientDataService client_data;
  populateMinimalGround(client_data, 100);

  // Case A: Town 1 temple wins over northwest orphan z=7 tile.
  {
    ChunkedMap map;
    map.createNew(40000, 40000, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0,
                  0);
    addGroundTile(map, Position{1006, 1013, 7});
    addGroundTile(map, Position{31934, 31925, 7});
    map.addTown(1, "Thais", Position{31934, 31925, 7});

    const fs::path otbm = root / "town_camera_a.otbm";
    const auto wr = OtbmWriter::write(otbm, map, OtbmVersion::V5,
                                      &client_data.getItemDefinitionStore());
    require(wr.success, "Failed to write town_camera_a.otbm: " + wr.error);

    const auto loaded = loadOtbmUnified(loader, otbm, &client_data);
    require(loaded.success, "Failed to load town_camera_a.otbm: " + loaded.error);
    require(loaded.camera_center == Position(31934, 31925, 7),
            "Initial camera center must prefer Town 1 temple position");
  }

  // Case B: Invalid (0,0,7) Town 1 is skipped in favor of valid Town 2.
  {
    ChunkedMap map;
    map.createNew(2048, 2048, 1098, static_cast<uint32_t>(OtbmVersion::V2), 3,
                  57);
    addGroundTile(map, Position{50, 50, 7});
    map.addTown(1, "BrokenTown", Position{0, 0, 7});
    map.addTown(2, "ValidTown", Position{500, 600, 7});

    const fs::path otbm = root / "town_camera_b.otbm";
    const auto wr = OtbmWriter::write(otbm, map, OtbmVersion::V2,
                                      &client_data.getItemDefinitionStore());
    require(wr.success, "Failed to write town_camera_b.otbm: " + wr.error);

    const auto loaded = loadOtbmUnified(loader, otbm, &client_data);
    require(loaded.success, "Failed to load town_camera_b.otbm");
    require(loaded.camera_center == Position(500, 600, 7),
            "Camera center must skip zero town temple and pick valid Town 2");
  }

  // Case C & D: No towns -> z=7 tile fallback, then any-floor fallback.
  {
    ChunkedMap map_z7;
    map_z7.createNew(2048, 2048, 1098, static_cast<uint32_t>(OtbmVersion::V2),
                     3, 57);
    addGroundTile(map_z7, Position{250, 260, 7});
    const fs::path otbm_z7 = root / "town_camera_c.otbm";
    require(OtbmWriter::write(otbm_z7, map_z7, OtbmVersion::V2,
                              &client_data.getItemDefinitionStore())
                .success,
            "Failed to write town_camera_c.otbm");
    const auto res_z7 = loadOtbmUnified(loader, otbm_z7, &client_data);
    require(res_z7.success && res_z7.camera_center == Position(250, 260, 7),
            "No-town map should fall back to first z=7 tile");

    ChunkedMap map_z8;
    map_z8.createNew(2048, 2048, 1098, static_cast<uint32_t>(OtbmVersion::V2),
                     3, 57);
    addGroundTile(map_z8, Position{120, 130, 8});
    const fs::path otbm_z8 = root / "town_camera_d.otbm";
    require(OtbmWriter::write(otbm_z8, map_z8, OtbmVersion::V2,
                              &client_data.getItemDefinitionStore())
                .success,
            "Failed to write town_camera_d.otbm");
    const auto res_z8 = loadOtbmUnified(loader, otbm_z8, &client_data);
    require(res_z8.success && res_z8.camera_center == Position(120, 130, 8),
            "No-town z=8-only map should fall back to z=8 tile");
  }

  std::cout << "[PASS] Town 1 camera center parity and fallbacks\n";
}

void testProtobufTemplatesAndDataDirMigration(const fs::path &root) {
#ifdef CANARY_NPC_PARITY_SOURCE_DIR
  const fs::path tpl_path =
      fs::path(CANARY_NPC_PARITY_SOURCE_DIR) / "clients_templates.toml";
  const auto templates = ClientVersionPersistence::loadTemplatesFromToml(tpl_path);
  require(templates.size() == 140u,
          "clients_templates.toml must retain exact 140 templates");

  size_t proto_1330_plus = 0;
  for (const auto &tpl : templates) {
    if (tpl.data_source == ItemDataSource::Protobuf && tpl.version >= 1330u) {
      ++proto_1330_plus;
      require(tpl.data_directory == "1525-CrystalServer",
              "Protobuf template " + tpl.name +
                  " must route dataDirectory to 1525-CrystalServer");
    }
  }
  require(proto_1330_plus >= 7u,
          "Expected >= 7 Protobuf templates (13.30..15.25)");
#endif

  // Amendment A1: dataRoot with 1525-CrystalServer/materials.xml migrates stale
  // saved Protobuf profiles without touching custom dirs or legacy profiles.
  const fs::path real_data = root / "data_real";
  writeTextFile(real_data / "1525-CrystalServer" / "materials.xml",
                "<materials/>\n");
  writeTextFile(real_data / "1330" / "materials.xml", "<materials/>\n");
  writeTextFile(real_data / "1098" / "materials.xml", "<materials/>\n");

  ClientVersionRegistry reg;
  auto make_profile = [](uint32_t idx, uint32_t ver, ItemDataSource src,
                         std::string dir) {
    ClientVersion cv;
    cv.setIndex(idx);
    cv.setVersion(ver);
    cv.setName("Profile " + std::to_string(idx));
    cv.setDataSource(src);
    cv.setDataDirectory(std::move(dir));
    return cv;
  };
  require(reg.addClient(make_profile(1, 1525, ItemDataSource::Protobuf, "1330")),
          "addClient 1 failed");
  require(reg.addClient(make_profile(2, 1412, ItemDataSource::Protobuf, "")),
          "addClient 2 failed");
  require(reg.addClient(make_profile(3, 1340, ItemDataSource::Protobuf, "1525")),
          "addClient 3 failed");
  require(reg.addClient(
              make_profile(4, 1525, ItemDataSource::Protobuf, "MyCustomPack")),
          "addClient 4 failed");
  require(reg.addClient(make_profile(5, 1098, ItemDataSource::OTB, "1098")),
          "addClient 5 failed");

  require(reg.migrateDataDirectories(real_data),
          "A1: migrateDataDirectories must report changes");
  require(reg.getVersion(1)->getDataDirectory() == "1525-CrystalServer",
          "A1: saved 1525/1330 profile must migrate to 1525-CrystalServer");
  require(reg.getVersion(2)->getDataDirectory() == "1525-CrystalServer",
          "A1: saved 1412/empty profile must migrate to 1525-CrystalServer");
  require(reg.getVersion(3)->getDataDirectory() == "1525-CrystalServer",
          "A1: saved 1340/1525 profile must migrate to 1525-CrystalServer");
  require(reg.getVersion(4)->getDataDirectory() == "MyCustomPack",
          "A1: custom dataDirectory must be preserved");
  require(reg.getVersion(5)->getDataDirectory() == "1098",
          "A1: legacy OTB dataDirectory must be preserved");
  require(!reg.migrateDataDirectories(real_data),
          "A1: second migration pass must be a no-op");

  // Amendment A2: synthetic fixture lacking 1525-CrystalServer falls back to 1330.
  const fs::path synth_data = root / "data_synth";
  writeTextFile(synth_data / "1330" / "materials.xml", "<materials/>\n");

  ClientVersionRegistry synth_reg;
  require(synth_reg.addClient(
              make_profile(1, 1525, ItemDataSource::Protobuf, "")),
          "synth addClient 1 failed");
  require(synth_reg.addClient(
              make_profile(2, 1525, ItemDataSource::Protobuf, "1525")),
          "synth addClient 2 failed");
  require(synth_reg.addClient(
              make_profile(3, 1340, ItemDataSource::Protobuf, "1330")),
          "synth addClient 3 failed");
  require(synth_reg.migrateDataDirectories(synth_data),
          "A2: synthetic migration must heal empty and nonexistent 1525");
  require(synth_reg.getVersion(1)->getDataDirectory() == "1330" &&
              synth_reg.getVersion(2)->getDataDirectory() == "1330" &&
              synth_reg.getVersion(3)->getDataDirectory() == "1330",
          "A2: synthetic dataRoot without 1525-CrystalServer must use 1330");

  ClientVersion probe_cv;
  probe_cv.setVersion(1525);
  probe_cv.setDataSource(ItemDataSource::Protobuf);
  probe_cv.setDataDirectory("nonexistent-pack");
  require(probe_cv.resolveDataPath(real_data) == real_data / "1525-CrystalServer",
          "resolveDataPath must fall back to 1525-CrystalServer when present");
  require(probe_cv.resolveDataPath(synth_data) == synth_data / "1330",
          "A2: resolveDataPath must fall back to 1330 when 1525-CrystalServer is absent");

  // Re-pointing an existing Protobuf profile heals stale "1330" dataDirectory.
  ClientDraftStore draft_store;
  ClientConfigDraft draft;
  draft.client.setIndex(1);
  draft.client.setVersion(1330);
  draft.client.setName("Saved Proto");
  draft.client.setDataSource(ItemDataSource::Protobuf);
  draft.client.setDataDirectory("1330");
  draft.client.setClientPath(root / "fake_proto_client");

  DetailedAssetDetection det;
  det.detected_source = ItemDataSource::Protobuf;
  det.matched_data_directory = "1525-CrystalServer";
  det.base.metadata_file_name = "appearances-123.dat";
  det.base.sprites_file_name = "catalog-content.json";

  ClientFormMapper mapper;
  mapper.applyDetailedDetectionToDraft(draft, det, draft_store, {}, false,
                                       false);
  require(draft.client.getDataDirectory() == "1525-CrystalServer",
          "Re-pointing existing profile to Protobuf folder must heal stale 1330");

  std::cout << "[PASS] Protobuf templates & A1/A2 dataDirectory migration\n";
}

void testFallbackOutfit128AndCreatureFlags(const fs::path &root) {
  ClientDataService cd;
  ClientItem outfit128;
  outfit128.id = 128;
  outfit128.sprite_ids = {1280u};
  cd.registerOutfitData(outfit128);
  ClientItem outfit21;
  outfit21.id = 21;
  outfit21.sprite_ids = {210u};
  cd.registerOutfitData(outfit21);

  const fs::path xml = root / "creatures_fallback.xml";
  writeTextFile(
      xml,
      "<creatures>\n"
      "  <creature name=\"Rat\" type=\"monster\" looktype=\"21\"/>\n"
      "  <creature name=\"ZeroNpc\" type=\"npc\" looktype=\"0\"/>\n"
      "  <creature name=\"BadLook\" type=\"monster\" looktype=\"9999\"/>\n"
      "  <creature name=\"Mimic\" type=\"monster\" lookitem=\"1987\"/>\n"
      "</creatures>\n");

  require(cd.loadCreatureData(xml, nullptr, true),
          "loadCreatureData failed for creatures_fallback.xml");

  const auto *rat = cd.getCreatureType("Rat", false);
  const auto *zero_npc = cd.getCreatureType("ZeroNpc", true);
  const auto *bad_look = cd.getCreatureType("BadLook", false);
  const auto *mimic = cd.getCreatureType("Mimic", false);
  require(rat && rat->outfit.lookType == 21 && !rat->missing && rat->standard,
          "Valid monster Rat flags/outfit mismatch");
  require(zero_npc && zero_npc->outfit == kDefaultUnknownCreatureOutfit &&
              !zero_npc->missing && zero_npc->standard,
          "Zero looktype NPC must receive kDefaultUnknownCreatureOutfit");
  require(bad_look && bad_look->outfit == kDefaultUnknownCreatureOutfit &&
              !bad_look->missing,
          "Out-of-DAT looktype must receive kDefaultUnknownCreatureOutfit");
  require(mimic && mimic->outfit.lookItem == 1987 && mimic->outfit.lookType == 0,
          "lookItem appearance must not be overwritten with lookType 128");
  require(!cd.hasMissingCreatureTypes(),
          "No missing creatures should exist before addMissingCreatureType");

  auto *missing_npc = cd.addMissingCreatureType("UnknownNpc", true);
  require(missing_npc && missing_npc->missing && !missing_npc->standard &&
              missing_npc->outfit == kDefaultUnknownCreatureOutfit,
          "addMissingCreatureType must set missing=true, standard=false, outfit=128");
  require(cd.hasMissingCreatureTypes() &&
              cd.getMissingCreatureTypes().size() == 1u,
          "hasMissingCreatureTypes / getMissingCreatureTypes mismatch");

  // Kind-strict resolution: Monster-only "Rat" must NOT leak to NPC lookup.
  const Outfit empty_outfit{};
  const Outfit resolved_mon =
      cd.resolveCreatureDisplayOutfit(empty_outfit, "Rat", false);
  const Outfit resolved_npc =
      cd.resolveCreatureDisplayOutfit(empty_outfit, "Rat", true);
  require(resolved_mon.lookType == 21,
          "Monster lookup for Rat must resolve lookType 21");
  require(resolved_npc == kDefaultUnknownCreatureOutfit,
          "NPC lookup for monster-only Rat must fall back to outfit 128");

  Outfit custom_inst{};
  custom_inst.lookType = 21;
  custom_inst.lookHead = 94;
  require(cd.resolveCreatureDisplayOutfit(custom_inst, "UnknownNpc", true) ==
              custom_inst,
          "Valid instance outfit must take precedence over fallback");

  std::cout << "[PASS] Fallback outfit 128 & CreatureType flags\n";
}

void writeOtbm5WithExtFile(const fs::path &path,
                           const std::string &spawn_file,
                           const std::string &npc_file,
                           const std::string &zone_file) {
  NodeFileWriteHandle writer(path, "OTBM");
  require(writer.isOk(), "Failed to create NodeFileWriteHandle");
  require(writer.startNode(static_cast<uint8_t>(OtbmNode::RootHeader)),
          "startNode RootHeader failed");
  writer.writeU32(static_cast<uint32_t>(OtbmVersion::V5));
  writer.writeU16(256);
  writer.writeU16(256);
  writer.writeU32(0);
  writer.writeU32(0);

  require(writer.startNode(static_cast<uint8_t>(OtbmNode::MapData)),
          "startNode MapData failed");
  writer.writeU8(static_cast<uint8_t>(OtbmAttribute::ExtFile));
  writer.writeString("legacy-ext-file.xml");
  writer.writeU8(static_cast<uint8_t>(OtbmAttribute::ExtSpawnFile));
  writer.writeString(spawn_file);
  if (!npc_file.empty()) {
    writer.writeU8(static_cast<uint8_t>(OtbmAttribute::ExtSpawnNpcFile));
    writer.writeString(npc_file);
  }
  if (!zone_file.empty()) {
    writer.writeU8(static_cast<uint8_t>(OtbmAttribute::ExtZoneFile));
    writer.writeString(zone_file);
  }
  require(writer.endNode(), "endNode MapData failed");
  require(writer.endNode(), "endNode RootHeader failed");
  writer.close();
}

void testOtbm5HeaderHybridSidecarsAndSpawnReader(const fs::path &root) {
  // 1. ExtFile (attr 2) before ExtSpawnNpcFile (attr 23) & ExtZoneFile (attr 24)
  const fs::path ext_otbm = root / "extfile_v5.otbm";
  writeOtbm5WithExtFile(ext_otbm, "extfile_v5-monster.xml",
                        "extfile_v5-npc.xml", "extfile_v5-zones.xml");

  const auto hdr = OtbmReader::readHeader(ext_otbm);
  require(hdr.success, "readHeader failed on OTBM5 with ExtFile: " + hdr.error);
  require(hdr.version.has_ext_spawn_npc_file &&
              hdr.version.npc_file == "extfile_v5-npc.xml" &&
              hdr.version.zone_file == "extfile_v5-zones.xml" &&
              hdr.version.monster_file == "extfile_v5-monster.xml",
          "OtbmReaderHeader must skip ExtFile (2) and parse attr 23 & 24");

  const auto full = OtbmReader::read(ext_otbm, nullptr);
  require(full.success && full.map != nullptr,
          "OtbmReader::read failed on OTBM5 with ExtFile: " + full.error);
  require(full.map->getNpcFile() == "extfile_v5-npc.xml" &&
              full.map->getZoneFile() == "extfile_v5-zones.xml" &&
              full.map->getMonsterFile() == "extfile_v5-monster.xml",
          "OtbmFastMetaParser must skip ExtFile (2) and parse attr 23 & 24");

  // 2. Hybrid -spawn.xml (<spawns>) + -npc.xml (without attr 23) vs S3 V5+Unified
  const fs::path hybrid_dir = root / "hybrid_case";
  const fs::path hybrid_otbm = hybrid_dir / "world.otbm";
  writeTextFile(hybrid_dir / "world-spawn.xml", "<spawns/>\n");
  writeTextFile(hybrid_dir / "world-npc.xml", "<npcs/>\n");

  SpawnProbeInput hybrid_probe;
  hybrid_probe.otbm_path = hybrid_otbm;
  hybrid_probe.stem = "world";
  hybrid_probe.otbm_version = static_cast<uint32_t>(OtbmVersion::V5);
  hybrid_probe.header_spawn_file = "world-spawn.xml";
  hybrid_probe.detected_xml_root = "spawns";
  require(MapFormatDetector::detectSpawnMode(hybrid_probe) ==
              SpawnStorageMode::SplitMonsterNpc,
          "Hybrid V5 map with -spawn.xml + -npc.xml must detect SplitMonsterNpc");

  const fs::path s3_dir = root / "s3_unified_case";
  writeTextFile(s3_dir / "uni-spawn.xml", "<spawns/>\n");
  SpawnProbeInput s3_probe;
  s3_probe.otbm_path = s3_dir / "uni.otbm";
  s3_probe.stem = "uni";
  s3_probe.otbm_version = static_cast<uint32_t>(OtbmVersion::V5);
  s3_probe.header_spawn_file = "uni-spawn.xml";
  s3_probe.detected_xml_root = "spawns";
  require(MapFormatDetector::detectSpawnMode(s3_probe) ==
              SpawnStorageMode::Unified,
          "S3 V5+Unified map without split NPC/monster sidecar must stay Unified");

  // 3. SpawnXmlReader: <npcs><spawn> and radius="0"/missing radius clamping to 1
  {
    ChunkedMap map;
    map.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
    addGroundTile(map, Position{10, 10, 7});
    addGroundTile(map, Position{20, 20, 7});

    const fs::path npc_xml = root / "npcs_spawn_tag.xml";
    writeTextFile(
        npc_xml,
        "<npcs>\n"
        "  <spawn centerx=\"10\" centery=\"10\" centerz=\"7\" radius=\"0\">\n"
        "    <npc name=\"Sam\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>\n"
        "  </spawn>\n"
        "  <npc centerx=\"20\" centery=\"20\" centerz=\"7\">\n"
        "    <npc name=\"Frodo\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>\n"
        "  </npc>\n"
        "  <spawn centerx=\"30\" centery=\"30\" centerz=\"7\" radius=\"0\"/>\n"
        "</npcs>\n");

    const auto res =
        SpawnXmlReader::read(npc_xml, map, SpawnKindFilter::NpcsOnly);
    require(res.success && res.creatures_loaded == 2 && res.spawns_loaded == 2,
            "SpawnXmlReader must load <spawn>/missing-radius NPCs and skip empty radius=0");
    const Spawn *s1 = map.getTile(10, 10, 7)->getSpawn();
    const Spawn *s2 = map.getTile(20, 20, 7)->getSpawn();
    require(s1 && s1->hasNpcs() && s1->npc_radius == 1,
            "radius=\"0\" with child NPC must clamp npc_radius to 1");
    require(s2 && s2->hasNpcs() && s2->npc_radius == 1,
            "Missing radius with child NPC must clamp npc_radius to 1");
    require(map.getTile(30, 30, 7) == nullptr ||
                !map.getTile(30, 30, 7)->hasSpawn(),
            "Empty radius=0 spawn without children must be skipped");
  }

  // 4. End-to-end Tab 2+ load: non-short-circuiting tryLoadCreatures + hybrid
  //    -npcs.xml fallback + missing NPC synthesis into "Creature" -> "Imported".
  {
    const fs::path map_dir = root / "tab2_hybrid";
    std::error_code dir_ec;
    fs::create_directories(map_dir, dir_ec);
    require(!dir_ec, "Failed to create tab2_hybrid directory");
    ClientDataService cd;
    populateMinimalGround(cd, 100);
    for (uint32_t lt : {21u, 128u, 134u}) {
      ClientItem ci;
      ci.id = lt;
      ci.sprite_ids = {lt * 10u};
      cd.registerOutfitData(ci);
    }

    ChunkedMap src_map;
    src_map.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0,
                      0);
    src_map.setSpawnFile("crystal-spawn.xml");
    addGroundTile(src_map, Position{12, 12, 7});
    addGroundTile(src_map, Position{16, 12, 7});
    addGroundTile(src_map, Position{20, 12, 7});
    const fs::path otbm = map_dir / "crystal.otbm";
    require(OtbmWriter::write(otbm, src_map, OtbmVersion::V5,
                              &cd.getItemDefinitionStore())
                .success,
            "Failed to write crystal.otbm");

    writeTextFile(
        map_dir / "creatures.xml",
        "<creatures><creature name=\"CaveRat\" type=\"monster\" looktype=\"21\"/></creatures>\n");
    writeTextFile(
        map_dir / "npcs.xml",
        "<creatures><creature name=\"AlDee\" type=\"npc\" looktype=\"134\"/></creatures>\n");
    writeTextFile(
        map_dir / "crystal-spawn.xml",
        "<spawns><spawn centerx=\"12\" centery=\"12\" centerz=\"7\" radius=\"2\">"
        "<monster name=\"CaveRat\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>"
        "</spawn></spawns>\n");
    writeTextFile(
        map_dir / "crystal-npcs.xml",
        "<npcs>\n"
        "  <npc centerx=\"16\" centery=\"12\" centerz=\"7\" radius=\"1\">\n"
        "    <npc name=\"AlDee\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>\n"
        "  </npc>\n"
        "  <npc centerx=\"20\" centery=\"12\" centerz=\"7\" radius=\"1\">\n"
        "    <npc name=\"GhostNpc\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>\n"
        "  </npc>\n"
        "</npcs>\n");

    ClientVersionRegistry versions;
    ViewSettings view_settings;
    BrushRegistry brushes;
    TilesetService tilesets(brushes);
    tilesets.setClientDataService(&cd);
    MapLoadingService loader(versions, brushes, tilesets);

    const auto loaded = loadOtbmUnified(loader, otbm, &cd);
    require(loaded.success && loaded.map != nullptr,
            "Tab 2+ hybrid map load failed: " + loaded.error);
    const Creature *rat = loaded.map->getTile(12, 12, 7)->getCreature();
    const Creature *al_dee = loaded.map->getTile(16, 12, 7)->getCreature();
    const Creature *ghost = loaded.map->getTile(20, 12, 7)->getCreature();
    require(rat && !rat->is_npc && rat->outfit.lookType == 21,
            "Tab 2+ CaveRat creature/outfit mismatch");
    require(al_dee && al_dee->is_npc && al_dee->outfit.lookType == 134,
            "tryLoadCreatures must not short-circuit on creatures.xml; npcs.xml must load");
    require(ghost && ghost->is_npc &&
                ghost->outfit == kDefaultUnknownCreatureOutfit,
            "Missing GhostNpc must get fallback outfit 128");

    const auto *imported_ts = tilesets.getTilesetRegistry().getTileset("Imported");
    const auto *ghost_brush = brushes.getBrushForCreature("GhostNpc", true);
    require(imported_ts != nullptr && ghost_brush != nullptr &&
                imported_ts->containsBrushId(brushes.getBrushId(ghost_brush)),
            "Missing GhostNpc must register CreatureBrush in Creature -> Imported tileset");
  }

  std::cout << "[PASS] OTBM5 ExtFile, hybrid sidecars, SpawnXmlReader & Tab 2+ sync\n";
}

} // namespace

TME_TEST_MAIN(CanaryNpcParityTests) {
  try {
    TestHarness::ScopedTempDir tmp("canary_npc_parity");
    testTownCameraCenterParity(tmp.path);
    testProtobufTemplatesAndDataDirMigration(tmp.path);
    testFallbackOutfit128AndCreatureFlags(tmp.path);
    testOtbm5HeaderHybridSidecarsAndSpawnReader(tmp.path);
    CanaryNpcParityCases::runOtCreatureImportAndPaletteTests(
        tmp.path, require, writeTextFile);
    CanaryNpcParityCases::runP1XmlSearchAllBrushesAndRenderingTests(
        tmp.path, require, writeTextFile);
    std::cout << "ALL CANARY NPC PARITY TESTS PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] " << ex.what() << "\n";
    return 1;
  }
}
