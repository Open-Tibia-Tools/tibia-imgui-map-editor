#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "IO/HouseXmlReader.h"
#include "IO/HouseXmlWriter.h"
#include "IO/MapFormatDetector.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/SecReader.h"
#include "IO/SpawnXmlReader.h"
#include "IO/SpawnXmlWriter.h"
#include "IO/Spawns/SpawnCodecRegistry.h"
#include "IO/WaypointXmlReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "IO/ZonesXmlReader.h"
#include "Services/Map/MapSavingService.h"
#include "Services/Map/MapSidecarLoader.h"
#include "Services/Map/SpawnValidatorService.h"
#include "Presentation/Dialogs/ImportMapController.h"
#include "Tests/TestTempDir.h"
#include "Tests/TestEntry.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::IO;
using namespace MapEditor::Services;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void writeFile(const fs::path &p, const std::string &text) {
  std::error_code ec;
  fs::create_directories(p.parent_path(), ec);
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  require(out.is_open(), "Failed to create test file");
  out << text;
}

std::string readFile(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
}

ItemDefinitionStore makeStore() {
  ItemDefinitionStore store;
  ItemType g;
  g.server_id = g.client_id = 100;
  g.group = ItemGroup::Ground;
  g.name = "grass";
  ItemType w;
  w.server_id = w.client_id = 200;
  w.flags = ItemFlag::Unpassable;
  w.name = "wall";
  store.setItems({g, w});
  return store;
}

Tile *putGround(ChunkedMap &map, const ItemDefinitionStore &store,
                const Position &pos) {
  Tile *t = map.getOrCreateTile(pos);
  t->emplaceGround(100, store.getItemTypeByServerId(100));
  return t;
}

void testUnifiedTfsSpawnCodecParity(const fs::path &root,
                                    const ItemDefinitionStore &store) {
  const auto reg = SpawnCodecRegistry::createDefault();
  const ISpawnCodec *unified = reg.find(SpawnCodecs::kTfsUnified);
  require(unified != nullptr && unified->codecId() == "tfs-unified" &&
              unified->storageMode() == SpawnStorageMode::Unified,
          "UnifiedTfsSpawnCodec registration mismatch");

  const fs::path in_xml = root / "tfs_parity_in.xml";
  writeFile(
      in_xml,
      R"xml(<?xml version="1.0" encoding="UTF-8"?>
<spawns>
  <spawn centerx="100" centery="100" centerz="7" radius="45">
    <monsters x="40" y="0" spawntime="60">
      <monster name="Orc" chance="60"/>
      <monster name="Orc Spearman" chance="40"/>
      <monster name="Orc Rider"/>
    </monsters>
    <monster name="Rat" x="2" y="1" z="5" spawntime="5"/>
    <npc name="Sam" x="3" y="0" spawntime="60"/>
    <customchild flag="keep"/>
  </spawn>
  <spawn centerx="200" centery="200" centerz="7" radius="-1">
    <monster name="Demon" x="120" y="0" spawntime="90"/>
  </spawn>
  <spawn centerx="250" centery="250" centerz="7" radius="3"/>
  <tvpspawn centerx="300" centery="300" centerz="7" monstername="Dragon" spawntime="60" amount="2" radius="5"/>
</spawns>)xml");

  ChunkedMap map;
  map.createNew(512, 512, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
  for (const Position &p :
       {Position{100, 100, 7}, Position{140, 100, 7}, Position{102, 101, 7},
        Position{103, 100, 7}, Position{200, 200, 7}, Position{320, 200, 7},
        Position{250, 250, 7}}) {
    putGround(map, store, p);
  }

  const auto read_res = SpawnXmlReader::read(in_xml, map, SpawnKindFilter::All);
  require(read_res.success, "UnifiedTfsSpawnCodec read failed: " + read_res.error);
  require(read_res.monster_groups_loaded == 1 &&
              read_res.opaque_nodes_preserved == 2,
          "Must load 1 <monsters> group and preserve <tvpspawn> + <customchild>");

  // P1-08: radius > 30 preserved; non-positive radius (-1) normalized to finite covering radius (120); z != centerz forced onto 7.
  const Spawn *s45 = map.getTile({100, 100, 7})->getSpawn();
  const Spawn *sinf = map.getTile({200, 200, 7})->getSpawn();
  require(s45 && s45->radius == 45, "radius=45 must not be clamped to 30");
  require(sinf && sinf->radius == 120, "radius=-1 must normalize to finite covering radius 120");
  const Creature *rat = map.getTile({102, 101, 7})->getCreature();
  require(rat != nullptr && rat->name == "Rat" && rat->z == 7 &&
              rat->spawn_time == Config::Spawn::MIN_SPAWN_TIME,
          "Creature with z=5 must be forced onto spawnPos.z=7 and spawntime=5 silently normalized to 10");
  require(std::ranges::none_of(
              read_res.warnings,
              [](const std::string &w) {
                return w.find("spawntime") != std::string::npos;
              }),
          "Normalizing spawntime 5 -> 10 on load must not emit warnings");
  // P1-13: Missing direction defaults to North (0).
  require(rat && rat->direction == 0,
          "Missing XML direction must default to 0 (North)");
  const Creature *sam = map.getTile({103, 100, 7})->getCreature();
  require(sam && sam->is_npc && sam->direction == 2,
          "P2-06: Missing TFS NPC XML direction must default to 2 (South)");
  const Creature *demon = map.getTile({320, 200, 7})->getCreature();
  require(demon && demon->name == "Demon",
          "Creature at dx=120 inside radius=-1 spawn must load");

  // Round-trip write with TFS rules (min_spawn_time_sec = 10, omit_empty_spawns = true).
  const fs::path out_xml = root / "tfs_parity_out.xml";
  SpawnWriteOptions wopts;
  wopts.filter = SpawnKindFilter::All;
  wopts.rules = resolveFormatRules(map.getFormatProfile());
  wopts.omit_empty_spawns = true;
  const auto write_res = SpawnXmlWriter::write(out_xml, map, wopts);
  require(write_res.success, "UnifiedTfsSpawnCodec write failed: " + write_res.error);
  require(write_res.omitted_empty_spawns == 1u,
          "Empty <spawn> at (250,250,7) must be omitted (P2-08)");
  require(write_res.warnings.empty(),
          "Normalized spawntime must not emit save warnings");

  const std::string out_text = readFile(out_xml);
  require(out_text.find("radius=\"45\"") != std::string::npos,
          "radius=45 missing on save");
  require(out_text.find("radius=\"120\"") != std::string::npos &&
              out_text.find("name=\"Demon\"") != std::string::npos &&
              out_text.find("x=\"120\"") != std::string::npos,
          "Normalized finite radius=120 spawn or far Demon at dx=120 dropped on save (P1-08)");
  require(out_text.find("<monsters x=\"40\" y=\"0\" spawntime=\"60\">") !=
                  std::string::npos &&
              out_text.find("<monster name=\"Orc\" chance=\"60\"") !=
                  std::string::npos &&
              out_text.find("<monster name=\"Orc Spearman\" chance=\"40\"") !=
                  std::string::npos &&
              out_text.find("<monster name=\"Orc Rider\" />") !=
                  std::string::npos,
          "TFS <monsters> block did not round-trip losslessly (P0-10)");
  require(out_text.find("<tvpspawn") != std::string::npos &&
              out_text.find("<customchild flag=\"keep\"") != std::string::npos,
          "Opaque <tvpspawn> or <customchild> lost on save (P0-10)");
  require(out_text.find("centerx=\"250\"") == std::string::npos,
          "Empty <spawn> must not be emitted (P2-08)");
  require(out_text.find("name=\"Rat\" x=\"2\" y=\"1\" z=\"7\" spawntime=\"10\" direction=\"0\"") !=
              std::string::npos,
          "Unified creature must emit z=7 (P2-11), clamped spawntime=10 (P0-11), direction=0 (P1-13)");

  // Mutated in-memory spawntime < 10s must also normalize silently on write.
  map.getTile({102, 101, 7})->getCreature()->spawn_time = 4;
  const fs::path out_xml_clamped = root / "tfs_parity_out_clamped.xml";
  const auto write_res_clamped = SpawnXmlWriter::write(out_xml_clamped, map, wopts);
  require(write_res_clamped.success && write_res_clamped.warnings.empty(),
          "In-memory spawntime < 10s must normalize silently on write");
  require(readFile(out_xml_clamped)
                  .find("name=\"Rat\" x=\"2\" y=\"1\" z=\"7\" spawntime=\"10\" direction=\"0\"") !=
              std::string::npos,
          "In-memory spawntime 4 must be written as 10");
}

void testSplitCanarySpawnCodecParity(const fs::path &root,
                                     const ItemDefinitionStore &store) {
  const fs::path mon_in = root / "canary_dup_in.xml";
  writeFile(
      mon_in,
      R"xml(<?xml version="1.0" encoding="UTF-8"?>
<monsters>
  <monster centerx="50" centery="50" centerz="7" radius="-1">
    <monster name="Orc" x="45" y="0" z="7" spawntime="3" weight="0"/>
    <monster name="orc" x="45" y="0" z="7" spawntime="3" weight="20"/>
    <monster name="Rat" x="0" y="0" z="7" spawntime="2"/>
  </monster>
  <monster centerx="70" centery="70" centerz="7" radius="2"/>
</monsters>)xml");

  ChunkedMap map;
  map.createNew(256, 256, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
  putGround(map, store, {50, 50, 7});
  putGround(map, store, {95, 50, 7});
  putGround(map, store, {70, 70, 7});

  const auto read_res =
      SpawnXmlReader::read(mon_in, map, SpawnKindFilter::MonstersOnly);
  require(read_res.success, "SplitCanarySpawnCodec read failed: " + read_res.error);
  bool saw_dup_read_warn = false;
  for (const auto &w : read_res.warnings) {
    if (w.find("Duplicate monster name") != std::string::npos) {
      saw_dup_read_warn = true;
    }
  }
  require(saw_dup_read_warn,
          "SplitCanarySpawnCodec must warn on duplicate monster name on same tile (P1-15)");

  const Creature *orc = map.getTile({95, 50, 7})->getCreature();
  const Creature *rat = map.getTile({50, 50, 7})->getCreature();
  require(orc && orc->weight.has_value() && *orc->weight == 0u &&
              orc->direction == 0 &&
              orc->spawn_time == Config::Spawn::MIN_SPAWN_TIME &&
              rat && rat->spawn_time == Config::Spawn::MIN_SPAWN_TIME,
          "Explicit weight=0 and direction=0 must be preserved and spawntime 2/3 silently normalized to 10");
  require(std::ranges::none_of(
              read_res.warnings,
              [](const std::string &w) {
                return w.find("spawntime") != std::string::npos;
              }),
          "SplitCanarySpawnCodec load must not emit warnings when normalizing spawntime < 10");
  require(rat && !rat->weight.has_value(),
          "Omitted weight must remain std::nullopt (P1-15)");

  const fs::path mon_out = root / "canary_dup_out.xml";
  SpawnWriteOptions wopts;
  wopts.filter = SpawnKindFilter::MonstersOnly;
  wopts.rules = resolveFormatRules(map.getFormatProfile());
  wopts.omit_empty_spawns = true;
  const auto write_res = SpawnXmlWriter::write(mon_out, map, wopts);
  require(write_res.success, "SplitCanarySpawnCodec write failed: " + write_res.error);
  require(write_res.omitted_empty_spawns == 1u,
          "Empty <monster> container must be omitted (P2-08)");
  require(std::ranges::none_of(
              write_res.warnings,
              [](const std::string &w) {
                return w.find("spawntime") != std::string::npos;
              }),
          "SplitCanarySpawnCodec write must not emit spawntime warnings");
  bool saw_dup_write_warn = false;
  for (const auto &w : write_res.warnings) {
    if (w.find("Skipping duplicate monster name") != std::string::npos) {
      saw_dup_write_warn = true;
    }
  }
  require(saw_dup_write_warn,
          "SplitCanarySpawnCodec write must warn & skip duplicate monster name (P1-15)");

  const std::string text = readFile(mon_out);
  require(text.find("name=\"Orc\"") != std::string::npos &&
              text.find("weight=\"1\"") != std::string::npos &&
              text.find("spawntime=\"10\"") != std::string::npos,
          "Sole explicit weight=\"0\" must clamp to 1 and Canary spawntime=\"3\" must clamp to 10 (P1-10)");
  bool saw_weight0_clamp_warn = false;
  for (const auto &w : write_res.warnings) {
    if (w.find("total explicit weight=0") != std::string::npos) {
      saw_weight0_clamp_warn = true;
    }
  }
  require(saw_weight0_clamp_warn,
          "SplitCanarySpawnCodec must warn when clamping total explicit weight=0 to 1 (P1-04)");

  // Sibling with weight > 0 keeps explicit weight="0" intact (total_weight > 0 is safe)
  {
    auto *orc_mut = map.getTile({95, 50, 7})->getMonster();
    require(orc_mut != nullptr, "Orc missing on split tile");
    orc_mut->alternatives.clear();
    orc_mut->alternatives.push_back(
        CreatureAlternative{"Troll", 50u, 3, 0});
    const fs::path mon_out2 = root / "canary_sibling_w0_out.xml";
    const auto w2 = SpawnXmlWriter::write(mon_out2, map, wopts);
    require(w2.success, "Split write with weighted sibling failed");
    const std::string text2 = readFile(mon_out2);
    require(text2.find("name=\"Orc\"") != std::string::npos &&
                text2.find("weight=\"0\"") != std::string::npos &&
                text2.find("name=\"Troll\"") != std::string::npos &&
                text2.find("weight=\"50\"") != std::string::npos,
            "Explicit weight=\"0\" alongside positive-weight sibling must remain preserved");
  }
  const auto rat_pos = text.find("name=\"Rat\"");
  const auto rat_end = text.find("/>", rat_pos);
  require(rat_pos != std::string::npos && rat_end != std::string::npos &&
              text.substr(rat_pos, rat_end - rat_pos).find("weight=") ==
                  std::string::npos,
          "Omitted weight (std::nullopt) must not emit weight= attribute (P1-15)");
  require(text.find("name=\"orc\"") == std::string::npos,
          "Duplicate monster name alternative must be skipped on split write (P1-15)");
  require(text.find("centerx=\"70\"") == std::string::npos,
          "Empty <monster> spawn container must be omitted (P2-08)");
}

void testHouseZeroTileOmission(const fs::path &root,
                               const ItemDefinitionStore &store) {
  ChunkedMap map;
  map.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);

  auto h_empty = std::make_unique<House>(1);
  h_empty->name = "Ghost House";
  h_empty->addTile({10, 10, 7}); // Stale entry: tile has house_id == 0!
  map.addHouse(std::move(h_empty));

  auto h_blocking = std::make_unique<House>(2);
  h_blocking->name = "Wall Only House";
  map.addHouse(std::move(h_blocking));
  Tile *bt = putGround(map, store, {12, 10, 7});
  auto wall = std::make_unique<Item>(200);
  wall->setType(store.getItemTypeByServerId(200));
  bt->addItemDirect(std::move(wall));
  bt->setHouseId(2);
  map.addHouseTile(2, {12, 10, 7});

  auto h_walkable = std::make_unique<House>(3);
  h_walkable->name = "Normal House";
  map.addHouse(std::move(h_walkable));
  Tile *wt = putGround(map, store, {14, 10, 7});
  wt->setHouseId(3);
  map.addHouseTile(3, {14, 10, 7});

  const fs::path out_omit = root / "houses_omit.xml";
  const auto res = HouseXmlWriter::write(out_omit, map, HouseWriteOptions{});
  require(res.success && res.houses_written == 2u &&
              res.omitted_zero_tile_houses == 1u && res.warnings.size() == 1u,
          "HouseXmlWriter must omit 0-tile house #1 and keep #2 (blocking) + #3 (walkable)");
  const std::string xml = readFile(out_omit);
  require(xml.find("houseid=\"1\"") == std::string::npos &&
              xml.find("houseid=\"2\"") != std::string::npos &&
              xml.find("houseid=\"3\"") != std::string::npos,
          "Houses XML content mismatch for P0-09 omission");

  const fs::path out_keep = root / "houses_keep.xml";
  const auto keep_res = HouseXmlWriter::write(
      out_keep, map, HouseWriteOptions{.omit_zero_tile_houses = false});
  require(keep_res.success && keep_res.houses_written == 3u &&
              keep_res.omitted_zero_tile_houses == 0u,
          "omit_zero_tile_houses=false must preserve all 3 houses");
}

void testZonesAndWaypointsParity(const fs::path &root) {
  // P1-12: CanaryZoneStore rejects "default" (case-insensitively) & is case-sensitive.
  CanaryZoneStore store;
  store.addZone(1, "default");
  store.addZone(2, "Default");
  require(store.getZones().empty() && store.createZone("default") == 0 &&
              store.createZone("DEFAULT") == 0,
          "CanaryZoneStore must reject reserved 'default' name");

  const uint16_t upper_id = store.createZone("Boss");
  const uint16_t lower_id = store.createZone("boss");
  require(upper_id != 0 && lower_id != 0 && upper_id != lower_id,
          "CanaryZoneStore must allow case-sensitive 'Boss' and 'boss'");
  require(store.findZoneIdByName("Boss") == upper_id &&
              store.findZoneIdByName("boss") == lower_id &&
              store.findZoneIdByName("BOSS") == 0,
          "CanaryZoneStore::findZoneIdByName must be case-sensitive");
  require(!store.renameZone(lower_id, "default") &&
              !store.renameZone(lower_id, "Boss"),
          "renameZone must reject reserved 'default' and exact duplicate");

  // P1-12: ZonesXmlReader rejects "default" & non-canonical id=, keeps Boss + boss.
  const fs::path zxml = root / "zones_parity.xml";
  writeFile(zxml, R"xml(<?xml version="1.0"?>
<zones>
  <zone name="default" zoneid="1"/>
  <zone name="Default" zoneid="2"/>
  <zone name="LegacyId" id="3"/>
  <zone name="Boss" zoneid="4"/>
  <zone name="boss" zoneid="5"/>
  <zone name="Boss" zoneid="6"/>
</zones>)xml");
  ChunkedMap zmap;
  zmap.setZoneStore(std::make_unique<CanaryZoneStore>());
  const auto zres = ZonesXmlReader::read(zxml, zmap);
  require(zres.success && zres.zones_loaded == 2u &&
              zmap.getZoneName(4) == "Boss" && zmap.getZoneName(5) == "boss" &&
              zmap.getZoneName(1).empty() && zmap.getZoneName(3).empty(),
          "ZonesXmlReader must reject default/id= and preserve case-sensitive Boss & boss");

  // P1-16: Case-sensitive waypoints in ChunkedMap and WaypointXmlReader.
  ChunkedMap wmap;
  require(wmap.upsertWaypoint("Boss", Position{10, 10, 7}) &&
              wmap.upsertWaypoint("boss", Position{11, 10, 7}),
          "ChunkedMap must preserve both 'Boss' and 'boss' waypoints");
  require(wmap.getWaypoints().size() == 2u &&
              wmap.getWaypointByName("Boss")->position == Position{10, 10, 7} &&
              wmap.getWaypointByName("boss")->position == Position{11, 10, 7} &&
              wmap.getWaypointByName("BOSS") == nullptr,
          "ChunkedMap waypoint lookup must be case-sensitive");
  require(wmap.removeWaypointByName("boss") && wmap.getWaypoints().size() == 1u &&
              wmap.getWaypointByName("Boss") != nullptr,
          "removeWaypointByName must match exact case");

  const fs::path wxml = root / "waypoints_parity.xml";
  writeFile(wxml, R"xml(<?xml version="1.0"?>
<waypoints>
  <waypoint name="Boss" x="20" y="20" z="7"/>
  <waypoint name="boss" x="21" y="20" z="7"/>
  <waypoint name="Boss" x="22" y="20" z="7"/>
</waypoints>)xml");
  ChunkedMap wloaded;
  const auto wres = WaypointXmlReader::read(wxml, wloaded);
  require(wres.success && wres.waypoints_loaded == 2 &&
              wloaded.getWaypoints().size() == 2u &&
              wloaded.getWaypointByName("Boss")->position == Position{20, 20, 7} &&
              wloaded.getWaypointByName("boss")->position == Position{21, 20, 7},
          "WaypointXmlReader must deduplicate case-sensitively (P1-16)");
}

void testThreeTierMapFormatDetector(const fs::path &root) {
  const auto codecs = ZoneCodecRegistry::createDefault();

  // 1) P0-08: TFS V3 map with <spawns> and stray -npc.xml / -zones.xml on disk MUST NOT promote!
  {
    const fs::path dir = root / "det_tfs_stray";
    writeFile(dir / "world-spawn.xml", "<spawns/>");
    writeFile(dir / "world-npc.xml", "<npcs/>");
    writeFile(dir / "world-zones.xml", "<zones/>");

    FormatDetectionInput in;
    in.otbm_path = dir / "world.otbm";
    in.header.success = true;
    in.header.version.otbm_version = toRawOtbmVersion(OtbmVersion::V3);
    in.header.version.client_version_major = 3u;
    in.header.version.client_version_minor = 57u;
    in.header.spawn_file = "world-spawn.xml";
    in.client_data_source = ItemDataSource::OTB;

    const auto det = MapFormatDetector::detect(in, codecs);
    require(det.server_family == ServerFamily::Tfs &&
                det.spawn_mode == SpawnStorageMode::Unified &&
                det.spawn_codec_id == SpawnCodecs::kTfsUnified &&
                det.zone_system_id.empty() && det.disk_probing_forbidden,
            "P0-08: TFS map with <spawns> must NOT be promoted by stray -npc.xml / -zones.xml");
  }

  // 2) Tier 2 OTB lock with zero Tier 1 evidence + stray Canary files on disk.
  {
    const fs::path dir = root / "det_otb_no_header_spawn";
    writeFile(dir / "map-npc.xml", "<npcs/>");
    writeFile(dir / "map-monster.xml", "<monsters/>");
    writeFile(dir / "map-zones.xml", "<zones/>");

    FormatDetectionInput in;
    in.otbm_path = dir / "map.otbm";
    in.header.success = true;
    in.header.version.otbm_version = toRawOtbmVersion(OtbmVersion::V3);
    in.header.version.client_version_major = 3u;
    in.header.version.client_version_minor = 20u;
    in.client_data_source = ItemDataSource::OTB;
    in.detected_fluid_mapping = FluidMapping::Srv;

    const auto det = MapFormatDetector::detect(in, codecs);
    require(det.server_family == ServerFamily::Tfs &&
                det.spawn_mode == SpawnStorageMode::Unified &&
                det.zone_system_id.empty() && det.disk_probing_forbidden &&
                det.fluid_mapping == FluidMapping::Srv,
            "Tier 2 OTB client must forbid Canary disk probing and honor detected_fluid_mapping");
  }

  // 3) Tier 1 GZIP & uncompressed Protobuf/V5 detection (unified Canary family + per-map compress_gzip)
  {
    FormatDetectionInput gz_in;
    gz_in.otbm_path = root / "canary_gzip_world.otbm";
    gz_in.header.success = true;
    gz_in.header.is_compressed = true;
    gz_in.header.version.otbm_version = toRawOtbmVersion(OtbmVersion::V5);
    gz_in.header.version.client_version_major = 4u;
    gz_in.header.version.client_version_minor = 4u;

    const auto gz_det = MapFormatDetector::detect(gz_in, codecs);
    require(gz_det.server_family == ServerFamily::Canary &&
                gz_det.compress_gzip &&
                gz_det.source == FormatDetectionSource::DetectedFromFile,
            "GZIP V5 map must detect Canary + compress_gzip=true");

    // Uncompressed Canary V5 / stock Canary V3 (Protobuf) keeps compress_gzip=false
    FormatDetectionInput uncomp_v5_in;
    uncomp_v5_in.otbm_path = root / "canary_empty_v5.otbm";
    uncomp_v5_in.header.success = true;
    uncomp_v5_in.header.is_compressed = false;
    uncomp_v5_in.header.version.otbm_version = toRawOtbmVersion(OtbmVersion::V5);
    uncomp_v5_in.header.version.client_version_major = 4u;
    uncomp_v5_in.header.version.client_version_minor = 4u;
    const auto uncomp_v5_det = MapFormatDetector::detect(uncomp_v5_in, codecs);
    require(uncomp_v5_det.server_family == ServerFamily::Canary &&
                !uncomp_v5_det.compress_gzip,
            "Uncompressed Canary V5 must detect Canary + compress_gzip=false");

    FormatDetectionInput uncomp_v3_pb;
    uncomp_v3_pb.otbm_path = root / "canary_stock_v3.otbm";
    uncomp_v3_pb.header.success = true;
    uncomp_v3_pb.header.is_compressed = false;
    uncomp_v3_pb.header.version.otbm_version = toRawOtbmVersion(OtbmVersion::V3);
    uncomp_v3_pb.header.version.client_version_major = 3u;
    uncomp_v3_pb.header.version.client_version_minor = 62u;
    uncomp_v3_pb.client_data_source = ItemDataSource::Protobuf;
    const auto uncomp_v3_det = MapFormatDetector::detect(uncomp_v3_pb, codecs);
    require(uncomp_v3_det.server_family == ServerFamily::Canary &&
                !uncomp_v3_det.compress_gzip,
            "Uncompressed Protobuf Canary V3 must detect Canary + compress_gzip=false");
  }

  // 4) Tier 1 V5 & Tier 1 TFS 0x0040 & Tier 3 canonical *-zones.xml only (reject *-zone.xml).
  {
    const fs::path dir = root / "det_tier3_singular";
    writeFile(dir / "sing-zone.xml", "<zones/>");

    FormatDetectionInput v5_in;
    v5_in.otbm_path = dir / "sing.otbm";
    v5_in.header.success = true;
    v5_in.header.version.raw_version = toRawOtbmVersion(OtbmVersion::V5);
    v5_in.header.version.otbm_version = toRawOtbmVersion(OtbmVersion::V5);
    const auto v5_det = MapFormatDetector::detect(v5_in, codecs);
    require(v5_det.server_family == ServerFamily::Canary &&
                v5_det.otbm_version == OtbmVersion::V5 &&
                v5_det.zone_system_id.empty(),
            "V5 must preserve V5, and Tier 3 must reject singular -zone.xml");

    writeFile(dir / "sing-zones.xml", "<zones/>");
    const auto v5_plural = MapFormatDetector::detect(v5_in, codecs);
    require(v5_plural.zone_system_id == ZoneSystems::kCanary,
            "Tier 3 must accept canonical *-zones.xml for Canary family");

    FormatDetectionInput tfs_z_in;
    tfs_z_in.otbm_path = dir / "tfsz.otbm";
    tfs_z_in.header.success = true;
    tfs_z_in.header.version.otbm_version = toRawOtbmVersion(OtbmVersion::V3);
    tfs_z_in.header.version.client_version_major = 3u;
    tfs_z_in.header.version.client_version_minor = 57u;
    tfs_z_in.header.saw_tfs_tile_zones = true;
    const auto tfs_z_det = MapFormatDetector::detect(tfs_z_in, codecs);
    require(tfs_z_det.server_family == ServerFamily::Tfs &&
                tfs_z_det.zone_system_id == ZoneSystems::kTfs,
            "0x0040 tile flag must detect Tfs + zone_system_id='tfs'");
  }

  // 5) Issue #45: stale missing *-monster.xml on V2/V3 (3.62) TFS maps with corrupt
  //    attr 13 and no attr 23/24/gzip must NOT be misclassified as Canary.
  {
    using namespace std::string_view_literals;
    const std::string corrupt_house("ants-npc.xml\r\x0f\0"
                                    "cants-house.xml"sv);
    const fs::path missing_dir = root / "det_issue45_missing";
    fs::create_directories(missing_dir);

    for (OtbmVersion ver : {OtbmVersion::V2, OtbmVersion::V3}) {
      FormatDetectionInput in;
      in.otbm_path = missing_dir / "cants.otbm";
      in.header.success = true;
      in.header.is_compressed = false;
      in.header.version.is_compressed = false;
      in.header.version.raw_version = toRawOtbmVersion(ver);
      in.header.version.otbm_version = toRawOtbmVersion(ver);
      in.header.version.client_version_major = 3u;
      in.header.version.client_version_minor = 62u;
      in.header.spawn_file = "cants-monster.xml";
      in.header.version.spawn_file = "cants-monster.xml";
      in.header.house_file = corrupt_house;
      in.header.version.house_file = corrupt_house;

      const auto det = MapFormatDetector::detect(in, codecs);
      require(det.server_family == ServerFamily::Tfs &&
                  det.spawn_mode == SpawnStorageMode::Unified &&
                  det.spawn_codec_id == SpawnCodecs::kTfsUnified &&
                  !MapFormatDetector::isHeaderProtobufMap(in.otbm_path, in.header),
              "Issue #45: missing cants-monster.xml on non-V5 3.62 must stay TFS/Unified");

      SpawnProbeInput sp;
      sp.otbm_path = in.otbm_path;
      sp.otbm_version = toRawOtbmVersion(ver);
      sp.header_spawn_file = "cants-monster.xml";
      require(MapFormatDetector::detectSpawnMode(sp) == SpawnStorageMode::Unified,
              "Issue #45: detectSpawnMode with missing cants-monster.xml on non-V5 must stay Unified");
    }

    // Contrast: physically present cants-monster.xml with <monsters> root still detects Canary/Split.
    const fs::path present_dir = root / "det_issue45_present";
    writeFile(present_dir / "cants-monster.xml", "<monsters/>");
    for (OtbmVersion ver : {OtbmVersion::V2, OtbmVersion::V3}) {
      FormatDetectionInput in;
      in.otbm_path = present_dir / "cants.otbm";
      in.header.success = true;
      in.header.is_compressed = false;
      in.header.version.is_compressed = false;
      in.header.version.raw_version = toRawOtbmVersion(ver);
      in.header.version.otbm_version = toRawOtbmVersion(ver);
      in.header.version.client_version_major = 3u;
      in.header.version.client_version_minor = 62u;
      in.header.spawn_file = "cants-monster.xml";
      in.header.version.spawn_file = "cants-monster.xml";
      in.header.house_file = corrupt_house;
      in.header.version.house_file = corrupt_house;

      const auto det = MapFormatDetector::detect(in, codecs);
      require(det.server_family == ServerFamily::Canary &&
                  det.spawn_mode == SpawnStorageMode::SplitMonsterNpc &&
                  det.spawn_codec_id == SpawnCodecs::kCanarySplit &&
                  MapFormatDetector::isHeaderProtobufMap(in.otbm_path, in.header),
              "Issue #45 contrast: existing <monsters> XML must detect Canary/SplitMonsterNpc");
    }
  }
}

void testMapSavingServiceAndSpawnValidator(const fs::path &root,
                                           const ItemDefinitionStore &store) {
  // 1) P1-10 + P2-11 + P0-09: const ChunkedMap& save emits logical stem Ext*File (NEVER .tmp.)!
  {
    const fs::path dir = root / "const_save_canary";
    fs::create_directories(dir);
    ChunkedMap map;
    map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
    MapFormatProfile prof = map.getFormatProfile();
    prof.zone_system_id = std::string(ZoneSystems::kCanary);
    map.setFormatProfile(prof);
    map.setZoneStore(std::make_unique<CanaryZoneStore>());
    auto *cz = map.getCanaryZoneStore();
    cz->addZone(1, "Arena");
    cz->addZoneId({10, 10, 7}, 1);

    // 1 real house + 1 zero-tile house
    map.addHouse(std::make_unique<House>(1));
    map.addHouse(std::make_unique<House>(2));
    Tile *ht = putGround(map, store, {10, 10, 7});
    ht->setHouseId(1);
    map.addHouseTile(1, {10, 10, 7});
    ht->setSpawn(std::make_unique<Spawn>(Position{10, 10, 7}, 2, SpawnKind::Monster));
    ht->setCreature(std::make_unique<Creature>("Orc", 5, 0, false));

    const fs::path otbm_path = dir / "myworld.otbm";
    const auto codecs = ZoneCodecRegistry::createDefault();
    const auto rules = resolveFormatRules(map.getFormatProfile());
    const PlannedSidecars plan =
        MapSavingService::planSidecars(otbm_path, map, rules, {}, &codecs);
    require(plan.house_file == "myworld-house.xml" &&
                plan.monster_file == "myworld-monster.xml" &&
                plan.npc_file == "myworld-npc.xml" &&
                plan.zone_file == "myworld-zones.xml",
            "planSidecars must derive exact filenames from logical_otbm_path.stem()");

    MapSavingService saver(nullptr, &codecs);
    const ChunkedMap &const_map = map;
    const auto save_res = saver.save(otbm_path, const_map);
    require(save_res.success && save_res.omitted_zero_tile_houses == 1u,
            "const MapSavingService::save failed or missed 0-tile house omission: " +
                save_res.error);

    const auto hdr = OtbmReader::readHeader(otbm_path);
    require(hdr.success && hdr.zone_file == "myworld-zones.xml" &&
                hdr.zone_file.find(".tmp.") == std::string::npos &&
                hdr.house_file == "myworld-house.xml" &&
                hdr.monster_file == "myworld-monster.xml" &&
                hdr.npc_file == "myworld-npc.xml",
            "P1-10/P2-11: const save must emit explicit logical Ext*File names (never .tmp.)");
    require(save_res.diagnostics.emitted_empty_waypoints == 1u,
            "MapSavingService must propagate OtbmWriteDiagnostics into MapSaveResult");
  }

  // 2) Wave 2 merge hook proof: logical_output_path, rules, sidecars, diagnostics & deduped warnings
  {
    const auto codecs = ZoneCodecRegistry::createDefault();

    // 2a) logical_output_path without zone_store (plan.write_zones == false) must NEVER emit .tmp.-zones.xml
    const fs::path dir_logical = root / "merge_hook_logical";
    fs::create_directories(dir_logical);
    ChunkedMap canary_no_store;
    canary_no_store.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
    MapFormatProfile prof = canary_no_store.getFormatProfile();
    prof.server_family = ServerFamily::Canary;
    prof.zone_system_id = std::string(ZoneSystems::kCanary);
    canary_no_store.setFormatProfile(prof);
    Tile *t = putGround(canary_no_store, store, {10, 10, 7});
    auto item = std::make_unique<Item>(200);
    item->setType(store.getItemTypeByServerId(200));
    item->setDuration(900); // Disallowed in strict Canary mode -> must count in diagnostics
    t->addItemDirect(std::move(item));

    const fs::path strict_path = dir_logical / "crystal_city.otbm";
    MapSavingService saver(nullptr, &codecs);
    const ChunkedMap &const_strict = canary_no_store;
    const auto strict_res = saver.save(strict_path, const_strict);
    require(strict_res.success,
            "Strict Canary const save failed: " + strict_res.error);
    require(strict_res.diagnostics.omitted_incompatible_item_attrs >= 1u &&
                strict_res.diagnostics.emitted_empty_waypoints == 1u,
            "MapSavingService must pass rules to OtbmWriter and propagate OtbmWriteDiagnostics");
    const auto strict_hdr = OtbmReader::readHeader(strict_path);
    const fs::path strict_zones = dir_logical / "crystal_city-zones.xml";
    require(strict_hdr.success &&
                strict_hdr.zone_file == "crystal_city-zones.xml" &&
                strict_hdr.zone_file.find(".tmp.") == std::string::npos &&
                fs::exists(strict_zones),
            "Canary zone_system_id with null zone_store must emit logical ExtZoneFile and write <stem>-zones.xml on disk");
    ChunkedMap zparse_check;
    zparse_check.setZoneStore(std::make_unique<CanaryZoneStore>());
    require(ZonesXmlReader::read(strict_zones, zparse_check).success,
            "Written empty <stem>-zones.xml must parse cleanly");

    // Reopening an uncompressed Canary V3 map (with ExtZoneFile) keeps ServerFamily::Canary & !compress_gzip
    ChunkedMap canary_v3_reopen;
    canary_v3_reopen.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V3), 4, 4);
    MapFormatProfile v3p = canary_v3_reopen.getFormatProfile();
    v3p.server_family = ServerFamily::Canary;
    v3p.otbm_version = OtbmVersion::V3;
    v3p.zone_system_id = std::string(ZoneSystems::kCanary);
    canary_v3_reopen.setFormatProfile(v3p);
    putGround(canary_v3_reopen, store, {10, 10, 7});
    const fs::path v3_path = dir_logical / "canary_v3_reopen.otbm";
    require(saver.save(v3_path, canary_v3_reopen).success &&
                fs::exists(dir_logical / "canary_v3_reopen-zones.xml"),
            "Saving uncompressed Canary V3 must succeed and create -zones.xml");
    const auto v3_reloaded = OtbmReader::read(v3_path, &store);
    require(v3_reloaded.success && v3_reloaded.map &&
                v3_reloaded.map->getFormatProfile().server_family == ServerFamily::Canary &&
                !v3_reloaded.map->getFormatProfile().compress_gzip,
            "Reopening uncompressed Canary V3 must keep ServerFamily::Canary and compress_gzip=false");

    // 2b) TFS family + CanaryZoneStore: ExtZoneFile (24) omitted, diagnostic incremented, warning NOT duplicated
    const fs::path dir_tfs_zone = root / "merge_hook_tfs_canary_zone";
    fs::create_directories(dir_tfs_zone);
    ChunkedMap mismatch_map;
    mismatch_map.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
    mismatch_map.setZoneStore(std::make_unique<CanaryZoneStore>());
    mismatch_map.getCanaryZoneStore()->addZone(1, "BossRoom");
    mismatch_map.getCanaryZoneStore()->addZoneId({12, 12, 7}, 1);
    putGround(mismatch_map, store, {12, 12, 7});
    // Also test unsafe house_file sanitization propagated via opts.sidecars
    mismatch_map.addHouse(std::make_unique<House>(1));
    mismatch_map.getTile({12, 12, 7})->setHouseId(1);
    mismatch_map.addHouseTile(1, {12, 12, 7});
    mismatch_map.setHouseFile("../escape-house.xml");

    const fs::path mismatch_path = dir_tfs_zone / "legacy_tfs.otbm";
    const ChunkedMap &const_mismatch = mismatch_map;
    const auto mm_res = saver.save(mismatch_path, const_mismatch);
    require(mm_res.success, "TFS mismatch save failed: " + mm_res.error);
    require(mm_res.diagnostics.omitted_disallowed_sidecar_attrs == 1u,
            "TFS save with CanaryZoneStore must record omitted_disallowed_sidecar_attrs == 1");
    size_t ext24_warn_count = 0u;
    for (const auto &w : mm_res.warnings) {
      if (w.find("OTBM_ATTR_EXT_ZONE_FILE (24)") != std::string::npos) {
        ++ext24_warn_count;
      }
    }
    require(ext24_warn_count == 1u,
            "ExtZoneFile (24) warning must be deduplicated across planSidecars and OtbmWriter");
    const auto mm_hdr = OtbmReader::readHeader(mismatch_path);
    require(mm_hdr.success && mm_hdr.zone_file.empty() &&
                !mm_hdr.version.has_ext_zone_file &&
                mm_hdr.house_file == "legacy_tfs-house.xml" &&
                !fs::exists(dir_tfs_zone / "legacy_tfs-zones.xml"),
            "opts.sidecars must propagate sanitized fallback house_file, omit ExtZoneFile (24), and never write orphaned -zones.xml");
    const auto mm_plan = MapSavingService::planSidecars(
        mismatch_path, mismatch_map,
        resolveFormatRules(mismatch_map.getFormatProfile()), {}, &codecs);
    require(!mm_plan.write_zones && mm_plan.zone_file.empty(),
            "planSidecars must disable write_zones when codec is disallowed by rules");
  }

  // 3) SpawnValidatorService respects EffectiveFormatRules min_spawn_time_sec & large finite radius (> 30)
  {
    ChunkedMap tfs_map;
    tfs_map.createNew(128, 128, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
    putGround(tfs_map, store, {10, 10, 7})
        ->setSpawn(std::make_unique<Spawn>(Position{10, 10, 7}, 80));
    putGround(tfs_map, store, {80, 10, 7})
        ->setCreature(std::make_unique<Creature>("Orc", 5, 0, false));

    const auto tfs_issues = SpawnValidatorService::scanMap(tfs_map, nullptr);
    bool found_tfs_time = false;
    for (const auto &iss : tfs_issues) {
      if (iss.type == SpawnIssueType::InvalidSpawntime && iss.spawntime == 5) {
        found_tfs_time = true;
      }
    }
    require(found_tfs_time,
            "TFS SpawnValidatorService must flag spawntime=5 (<10s) inside large finite spawn");

    HistoryManager hist;
    const auto tfs_rules = resolveFormatRules(tfs_map.getFormatProfile());
    const int32_t tfs_min = std::max<int32_t>(Config::Spawn::MIN_SPAWN_TIME, tfs_rules.min_spawn_time_sec);
    require(SpawnValidatorService::fixAllSpawntimeIssues(tfs_map, &hist, tfs_issues, tfs_min, Config::Spawn::MAX_SPAWN_TIME) == 1u &&
                tfs_map.getTile({80, 10, 7})->getCreature()->spawn_time == 10,
            "fixAllSpawntimeIssues must clamp TFS spawntime to 10s");

    // Canary map also enforces global minimum spawntime = 10s (P1-10)
    ChunkedMap canary_map;
    canary_map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
    putGround(canary_map, store, {10, 10, 7})->setSpawn(std::make_unique<Spawn>(Position{10, 10, 7}, 2));
    putGround(canary_map, store, {11, 10, 7})->setCreature(std::make_unique<Creature>("Orc", 5, 0, false));
    const auto canary_issues = SpawnValidatorService::scanMap(canary_map, nullptr);
    const bool found_canary_time = std::ranges::any_of(canary_issues, [](const auto &iss) {
      return iss.type == SpawnIssueType::InvalidSpawntime && iss.spawntime == 5;
    });
    require(found_canary_time, "P1-10: Canary SpawnValidatorService must flag spawntime=5 (<10s)");
  }
}

void testWave3SidecarAndFormatRegressions(const fs::path &root,
                                           const ItemDefinitionStore &store) {
  const auto codecs = ZoneCodecRegistry::createDefault();

  // 1) Custom ExtSpawnFile on Canary preserved across load + save & <monsters> stays MonstersOnly with 0 NPCs
  {
    const fs::path dir = root / "canary_custom_mobs";
    fs::create_directories(dir);
    ChunkedMap src;
    src.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
    src.setSpawnFile("custom_mobs.xml");
    src.setNpcFile("world-npc.xml");
    src.setHouseFile("missing-houses.xml");
    putGround(src, store, {10, 10, 7});
    putGround(src, store, {12, 10, 7});
    const fs::path otbm = dir / "world.otbm";
    require(OtbmWriter::write(otbm, src, OtbmVersion::V5, &store).success,
            "Failed writing custom_mobs world.otbm");
    writeFile(dir / "custom_mobs.xml",
              "<monsters>"
              "  <monster centerx=\"10\" centery=\"10\" centerz=\"7\" radius=\"1\">"
              "    <monster name=\"Orc\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>"
              "    <npc name=\"StrayNpc\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>"
              "  </monster>"
              "</monsters>");
    writeFile(dir / "world-npc.xml", "<npcs/>");

    ChunkedMap loaded;
    loaded.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
    loaded.setSpawnFile("custom_mobs.xml");
    loaded.setNpcFile("world-npc.xml");
    loaded.setHouseFile("missing-houses.xml");
    loaded.setFormatProfile(resolveDefaultProfileForFamily(ServerFamily::Canary));
    putGround(loaded, store, {10, 10, 7});

    std::vector<std::string> warnings;
    const auto sum = MapSidecarLoader::loadAll(
        otbm, loaded, SidecarLoadOptions{.zone_codecs = &codecs}, warnings);
    require(!sum.cancelled && loaded.getMonsterFile() == "custom_mobs.xml",
            "Split-spawn loader must propagate custom ExtSpawnFile into monster_file");
    require(loaded.getTile({10, 10, 7})->hasMonster() &&
                !loaded.getTile({10, 10, 7})->hasNpc(),
            "<monsters> root must enforce MonstersOnly even when world-npc.xml has 0 NPCs");
    const bool warned_house = std::ranges::any_of(warnings, [](const std::string &w) {
      return w.find("missing-houses.xml") != std::string::npos;
    });
    require(warned_house,
            "Missing header-declared house sidecar must emit an explicit warning");

    MapSavingService saver(nullptr, &codecs);
    const auto save_res = saver.save(otbm, loaded);
    require(save_res.success &&
                save_res.planned_sidecars.monster_file == "custom_mobs.xml" &&
                !fs::exists(dir / "world-monster.xml"),
            "MapSavingService must preserve custom_mobs.xml instead of creating world-monster.xml");
  }

  // 2) OTBM V2 waypoints save to *-waypoint.xml; V3+ with existing waypoint_file updates both
  {
    const fs::path dir = root / "wp_targets";
    fs::create_directories(dir);
    ChunkedMap v2;
    v2.createNew(64, 64, 800, toRawOtbmVersion(OtbmVersion::V2), 1, 3);
    v2.addWaypoint("Start", {10, 10, 7});
    const fs::path v2_path = dir / "old_map.otbm";
    MapSavingService saver(nullptr, &codecs);
    const auto v2_res = saver.save(v2_path, v2);
    require(v2_res.success && v2_res.planned_sidecars.write_waypoints &&
                fs::exists(dir / "old_map-waypoint.xml"),
            "OTBM V2 save with waypoints must write *-waypoint.xml");

    // V2 map with empty waypoint_file header and 0 waypoints must overwrite stale disk XML
    ChunkedMap v2_cleared;
    v2_cleared.createNew(64, 64, 800, toRawOtbmVersion(OtbmVersion::V2), 1, 3);
    const auto v2_cleared_res = saver.save(v2_path, v2_cleared);
    require(v2_cleared_res.success &&
                v2_cleared_res.planned_sidecars.write_waypoints &&
                readFile(dir / "old_map-waypoint.xml").find("Start") ==
                    std::string::npos,
            "OTBM V2 save after deleting all waypoints must clear stale *-waypoint.xml on disk");

    // Canary map loaded with legacy unified world-spawn.xml (<spawns>) must NOT overwrite it
    const fs::path legacy_dir = root / "canary_legacy_spawns_save";
    fs::create_directories(legacy_dir);
    ChunkedMap legacy_canary;
    legacy_canary.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
    legacy_canary.setFormatProfile(resolveDefaultProfileForFamily(ServerFamily::Canary));
    legacy_canary.setSpawnFile("world-spawn.xml");
    const std::string legacy_xml =
        "<spawns><spawn centerx=\"10\" centery=\"10\" centerz=\"7\" radius=\"1\">"
        "<monster name=\"Dragon\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>"
        "</spawn></spawns>";
    writeFile(legacy_dir / "world-spawn.xml", legacy_xml);
    const fs::path legacy_otbm = legacy_dir / "world.otbm";
    const auto legacy_save = saver.save(legacy_otbm, legacy_canary);
    require(legacy_save.success &&
                legacy_save.planned_sidecars.monster_file == "world-monster.xml" &&
                fs::exists(legacy_dir / "world-monster.xml") &&
                readFile(legacy_dir / "world-spawn.xml") == legacy_xml,
            "Canary save with legacy unified world-spawn.xml must write world-monster.xml and leave world-spawn.xml untouched");

    ChunkedMap v3;
    v3.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
    v3.setWaypointFile("modern-waypoint.xml");
    v3.addWaypoint("Temple", {12, 12, 7});
    const fs::path v3_path = dir / "modern.otbm";
    const auto v3_res = saver.save(v3_path, v3);
    require(v3_res.success && v3_res.planned_sidecars.write_waypoints &&
                fs::exists(dir / "modern-waypoint.xml"),
            "OTBM V3+ save with existing waypoint_file must keep companion XML in sync");
  }

  // 3) SecReader::read mixed-case .Sec, CanaryZoneCodec <Zones>,
  //    and ImportMapController allowing uncompressed Canary V3 (3.62) into Canary
  {
    const fs::path sec_dir = root / "mixed_case_sec";
    writeFile(sec_dir / "1000-1000-07.Sec", "# empty sector\n");
    ChunkedMap sec_map;
    const auto sec_res = SecReader::read(sec_dir, sec_map, &store);
    require(sec_res.success && sec_res.sector_count == 1u &&
                sec_res.sector_x_min == 1000 && sec_res.sector_y_min == 1000 &&
                sec_res.sector_z_min == 7,
            "SecReader::read must parse mixed-case .Sec sector filename");

    const fs::path zdir = root / "mixed_case_zones";
    writeFile(zdir / "world-zones.xml", "<Zones><zone id=\"1\" name=\"Arena\"/></Zones>");
    FormatDetectionInput zin;
    zin.otbm_path = zdir / "world.otbm";
    zin.header.success = true;
    zin.header.version.otbm_version = toRawOtbmVersion(OtbmVersion::V5);
    zin.header.version.client_version_major = 4u;
    zin.header.version.client_version_minor = 4u;
    const auto zdet = MapFormatDetector::detect(zin, codecs);
    require(zdet.zone_system_id == ZoneSystems::kCanary,
            "CanaryZoneCodec must detect <Zones> root case-insensitively");

    ChunkedMap target_canary;
    target_canary.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
    target_canary.setFormatProfile(resolveDefaultProfileForFamily(ServerFamily::Canary));
    OtbmResult src_v3_hdr;
    src_v3_hdr.success = true;
    src_v3_hdr.is_compressed = false;
    src_v3_hdr.version.otbm_version = toRawOtbmVersion(OtbmVersion::V3);
    src_v3_hdr.version.client_version_major = 3u;
    src_v3_hdr.version.client_version_minor = 62u;
    const auto mismatch = Presentation::ImportMapController::detectIdSpaceMismatch(
        target_canary, nullptr, root / "canary_v3.otbm", src_v3_hdr, &codecs);
    require(!mismatch.mismatch,
            "ImportMapController must not block uncompressed Canary V3 (3.62) into Canary map");
  }
}

} // namespace

TME_TEST_MAIN(SidecarParityTests) {
  try {
    TestHarness::ScopedTempDir tmp("tme_w2b_sidecar_parity");
    const ItemDefinitionStore store = makeStore();
    testUnifiedTfsSpawnCodecParity(tmp.path, store);
    testSplitCanarySpawnCodecParity(tmp.path, store);
    testHouseZeroTileOmission(tmp.path, store);
    testZonesAndWaypointsParity(tmp.path);
    testThreeTierMapFormatDetector(tmp.path);
    testMapSavingServiceAndSpawnValidator(tmp.path, store);
    testWave3SidecarAndFormatRegressions(tmp.path, store);
    std::cout << "SidecarParityTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "SidecarParityTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
