#include "Application/ClientVersionManager.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/CopyBuffer.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "IO/MapFormatDetector.h"
#include "IO/Otbm/OtbmIdConverter.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/SpawnXmlWriter.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "MapFormatMockRectZone.h"
#include "Services/ClipboardService.h"
#include "Services/Map/MapSavingService.h"
#include "Services/Selection/SelectionService.h"
#include "Domain/Zones/ZoneToolRegistry.h"
#include "Tests/TestEntry.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::IO;
using namespace MapEditor::Services;
using namespace MapFormatTestMock;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

struct TempDirGuard {
  fs::path path;
  explicit TempDirGuard(const char *name)
      : path(fs::temp_directory_path() / name) {
    std::error_code ec;
    fs::remove_all(path, ec);
    fs::create_directories(path);
  }
  ~TempDirGuard() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

ItemDefinitionStore makeStore() {
  ItemDefinitionStore store;
  ItemType ground;
  ground.server_id = 100;
  ground.client_id = 1000;
  ground.group = ItemGroup::Ground;
  ground.name = "grass";
  ItemType box;
  box.server_id = 200;
  box.client_id = 2000;
  box.name = "crate";
  store.setItems({ground, box});
  return store;
}

std::string readFileText(const fs::path &p) {
  std::ifstream in(p);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

void writeFileText(const fs::path &p, const std::string &text) {
  std::ofstream out(p, std::ios::trunc);
  out << text;
}

void writeRawOtbmHeaderFile(const fs::path &p, uint32_t raw_version,
                            uint32_t items_major, uint32_t items_minor,
                            std::string_view spawn_file,
                            std::string_view house_file) {
  std::vector<uint8_t> bytes{'O', 'T', 'B', 'M'};
  auto pushU8 = [&](uint8_t v) { bytes.push_back(v); };
  auto pushU16 = [&](uint16_t v) {
    bytes.push_back(static_cast<uint8_t>(v & 0xFFu));
    bytes.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
  };
  auto pushU32 = [&](uint32_t v) {
    for (int i = 0; i < 4; ++i) {
      bytes.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
    }
  };
  auto pushStrAttr = [&](uint8_t attr, std::string_view s) {
    pushU8(attr);
    pushU16(static_cast<uint16_t>(s.size()));
    for (unsigned char c : s) {
      bytes.push_back(static_cast<uint8_t>(c));
    }
  };

  pushU8(0xFE);
  pushU8(static_cast<uint8_t>(OtbmNode::RootHeader));
  pushU32(raw_version);
  pushU16(256u);
  pushU16(256u);
  pushU32(items_major);
  pushU32(items_minor);

  pushU8(0xFE);
  pushU8(static_cast<uint8_t>(OtbmNode::MapData));
  pushStrAttr(static_cast<uint8_t>(OtbmAttribute::ExtSpawnFile), spawn_file);
  pushStrAttr(static_cast<uint8_t>(OtbmAttribute::ExtHouseFile), house_file);
  pushU8(0xFF);
  pushU8(0xFF);

  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  require(out.is_open(), "Failed to write synthetic OTBM header");
  out.write(reinterpret_cast<const char *>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
}

void addGrassTile(ChunkedMap &map, const ItemDefinitionStore &store,
                  const Position &pos, TileFlag flags = TileFlag::None) {
  auto *t = map.getOrCreateTile(pos);
  auto g = std::make_unique<Item>(100);
  g->setType(store.getItemTypeByServerId(100));
  t->setGround(std::move(g));
  t->setFlags(flags);
}

void testOrthogonalMatrixRoundTrip(const fs::path &root,
                                   const ItemDefinitionStore &store) {
  MapSavingService saver(nullptr, nullptr);
  const Position p1{10, 10, 7};
  const Position p2{11, 10, 7};

  // 1. V2 + SplitMonsterNpc + Canary
  {
    const fs::path dir = root / "m_v2_split_canary";
    fs::create_directories(dir);
    ChunkedMap map;
    map.createNew(64, 64, 1098, static_cast<uint32_t>(OtbmVersion::V2), 3, 57);
    map.setFormatProfile(MapFormatProfile{
        .server_family = ServerFamily::Canary,
        .otbm_version = OtbmVersion::V2,
        .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
        .zone_system_id = std::string(ZoneSystems::kCanary)});
    map.setZoneStore(std::make_unique<CanaryZoneStore>());
    auto *cz = map.getCanaryZoneStore();
    cz->addZone(5, "Boss");
    cz->addZoneId(p1, 5);
    addGrassTile(map, store, p1);
    map.getTile(p1)->setSpawn(std::make_unique<Spawn>(p1, 2, SpawnKind::Monster));
    auto mon = std::make_unique<Creature>("Orc", 100, 1, false);
    mon->setPosition(p1);
    map.getTile(p1)->setCreature(std::move(mon));

    const fs::path path = dir / "map.otbm";
    const auto sr = saver.save(path, map);
    require(sr.success, "V2+Split+Canary save failed: " + sr.error);
    require(fs::exists(dir / "map-monster.xml") &&
                fs::exists(dir / "map-zones.xml"),
            "V2+Split+Canary must emit monster & zones XML");
    const auto hdr = OtbmReader::readHeader(path);
    require(hdr.success && hdr.version.has_ext_spawn_npc_file &&
                hdr.version.has_ext_zone_file,
            "V2+Split+Canary header flags mismatch");
    const auto rd = OtbmReader::read(path, &store);
    require(rd.success && rd.saw_canary_tile_zones &&
                rd.map->getCanaryZoneStore() &&
                rd.map->getCanaryZoneStore()->hasZoneId(p1, 5),
            "V2+Split+Canary read failed");
  }

  // 2. V5 + Unified + None
  {
    const fs::path dir = root / "m_v5_unified_none";
    fs::create_directories(dir);
    ChunkedMap map;
    map.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
    map.setFormatProfile(MapFormatProfile{
        .otbm_version = OtbmVersion::V5,
        .spawn_mode = SpawnStorageMode::Unified,
        .zone_system_id = ""});
    addGrassTile(map, store, p1);
    map.getTile(p1)->setSpawn(std::make_unique<Spawn>(p1, 2));
    auto c = std::make_unique<Creature>("Rat", 60, 1, false);
    c->setPosition(p1);
    map.getTile(p1)->setCreature(std::move(c));

    const fs::path path = dir / "map.otbm";
    require(saver.save(path, map).success, "V5+Unified+None save failed");
    require(fs::exists(dir / "map-spawn.xml") &&
                !fs::exists(dir / "map-monster.xml") &&
                !fs::exists(dir / "map-npc.xml") &&
                !fs::exists(dir / "map-zones.xml"),
            "V5+Unified+None must write only -spawn.xml and zero zone XML");
  }

  // 3. V2 + Unified + TFS and V5 + Split + TFS (+ OtbmIdConverter check)
  for (int idx = 0; idx < 2; ++idx) {
    const bool is_v5 = (idx == 1);
    const OtbmVersion ver = is_v5 ? OtbmVersion::V5 : OtbmVersion::V2;
    const SpawnStorageMode sm =
        is_v5 ? SpawnStorageMode::SplitMonsterNpc : SpawnStorageMode::Unified;
    const fs::path dir = root / (is_v5 ? "m_v5_split_tfs" : "m_v2_uni_tfs");
    fs::create_directories(dir);

    ChunkedMap map;
    map.createNew(64, 64, is_v5 ? 1525 : 1098, static_cast<uint32_t>(ver),
                  is_v5 ? 0 : 3, is_v5 ? 0 : 57);
    map.setFormatProfile(MapFormatProfile{
        .otbm_version = ver,
        .spawn_mode = sm,
        .zone_system_id = std::string(ZoneSystems::kTfs)});
    map.setZoneStore(std::make_unique<TfsZoneStore>());
    auto *tz = map.getTfsZoneStore();
    tz->addZoneId(p1, 1);
    tz->addZoneId(p1, 2);
    tz->addZoneId(p2, 99);
    addGrassTile(map, store, p1, TileFlag::ProtectionZone);
    addGrassTile(map, store, p2);

    const fs::path path = dir / "map.otbm";
    const auto sr = saver.save(path, map);
    require(sr.success, "TFS save failed: " + sr.error);
    require(!fs::exists(dir / "map-zones.xml"),
            "TFS save must NOT emit any -zones.xml sidecar");

    const auto rd = OtbmReader::read(path, &store);
    require(rd.success && rd.saw_tfs_tile_zones && !rd.saw_canary_tile_zones,
            "TFS read did not detect saw_tfs_tile_zones");
    const auto *rt = rd.map->getTile(p1);
    const uint32_t tfs_bit = static_cast<uint32_t>(OtbmTileFlag::ZoneBrush);
    require(rt && rt->hasFlag(TileFlag::ProtectionZone) &&
                (static_cast<uint32_t>(rt->getFlags()) & tfs_bit) == 0u &&
                (!rt->getOpaqueData() ||
                 (rt->getOpaqueData()->unknownMapFlags & tfs_bit) == 0u),
            "TFS 0x0040 bit must be stripped from Tile::flags_ and unknownMapFlags");
    const auto *rtz = rd.map->getTfsZoneStore();
    require(rtz && rtz->getZoneIds(p1) == (std::vector<uint16_t>{1, 2}) &&
                rtz->getZoneIds(p2) == (std::vector<uint16_t>{99}),
            "TFS zone IDs round-trip mismatch");

    // OtbmIdConverter must preserve 0x0040 list AND convert following inline ground item
    const fs::path client_path = dir / "map_client.otbm";
    const auto conv = OtbmIdConverter::convert(
        path, client_path, ConversionDirection::ServerToClient, &store);
    require(conv.success && conv.items_converted >= 2,
            "OtbmIdConverter failed on TFS map: " + conv.error);
    const auto rd_c = OtbmReader::read(client_path, nullptr);
    require(rd_c.success && rd_c.saw_tfs_tile_zones,
            "Converted TFS map lost saw_tfs_tile_zones");
    const auto *ct = rd_c.map->getTile(p1);
    require(ct && ct->getGround() && ct->getGround()->getServerId() == 1000 &&
                rd_c.map->getTfsZoneStore()->getZoneIds(p1) ==
                    (std::vector<uint16_t>{1, 2}),
            "OtbmIdConverter broke inline ground or TFS zone IDs");
  }
}

void testSpawnXmlWriterUnifiedGuard(const fs::path &root) {
  ChunkedMap map;
  map.createNew(64, 64, 1098, static_cast<uint32_t>(OtbmVersion::V2), 3, 57);
  const Position pos{12, 12, 7};
  auto *t = map.getOrCreateTile(pos);
  t->setSpawn(std::make_unique<Spawn>(pos, 2, SpawnKind::Monster));
  auto m = std::make_unique<Creature>("Rat", 60, 1, false);
  m->weight = 75;
  m->alternatives.push_back(CreatureAlternative{"Cave Rat", 25});
  m->setPosition(pos);
  t->setCreature(std::move(m));

  const fs::path uni = root / "uni-spawn.xml";
  const fs::path split = root / "split-monster.xml";
  const auto rules = resolveFormatRules(map.getFormatProfile(), nullptr,
                                        map.getVersion().items_major_version,
                                        map.getVersion().items_minor_version);
  require(SpawnXmlWriter::write(uni, map,
                                SpawnWriteOptions{.filter = SpawnKindFilter::All,
                                                  .rules = rules})
              .success,
          "Unified SpawnXmlWriter failed");
  require(SpawnXmlWriter::write(
              split, map,
              SpawnWriteOptions{.filter = SpawnKindFilter::MonstersOnly,
                                .rules = rules})
              .success,
          "Split SpawnXmlWriter failed");

  const std::string uni_xml = readFileText(uni);
  const std::string split_xml = readFileText(split);
  require(uni_xml.find("weight=") == std::string::npos &&
              uni_xml.find("Cave Rat") != std::string::npos,
          "Unified spawn XML must omit weight while preserving sibling alternatives (P0-09)");
  require(split_xml.find("weight=\"75\"") != std::string::npos &&
              split_xml.find("Cave Rat") != std::string::npos,
          "Split monster XML must emit weight and alternatives");
}

void testMapFormatDetectorPrecedence(const fs::path &root) {
  const fs::path dir = root / "detector";
  fs::create_directories(dir);
  const fs::path otbm = dir / "world.otbm";
  writeFileText(dir / "world-zones.xml", "<zones/>");

  auto registry = ZoneCodecRegistry::createDefault();
  std::vector<std::string> warnings;

  // Empty V5 without sidecars or flags -> ""
  ZoneProbeContext empty_ctx;
  empty_ctx.otbm_path = dir / "empty.otbm";
  empty_ctx.stem = "empty";
  empty_ctx.otbm_version = static_cast<uint32_t>(OtbmVersion::V5);
  require(MapFormatDetector::detectZoneSystem(registry, empty_ctx, warnings)
              .empty(),
          "Empty V5 map without sidecars must detect empty zone system");

  // SidecarAutoDetected -> canary
  ZoneProbeContext sc_ctx;
  sc_ctx.otbm_path = otbm;
  sc_ctx.stem = "world";
  require(MapFormatDetector::detectZoneSystem(registry, sc_ctx, warnings) ==
              ZoneSystems::kCanary,
          "SidecarAutoDetected must pick canary");

  // ExplicitInOtbm (TFS) beats SidecarAutoDetected (Canary)
  ZoneProbeContext exp_ctx = sc_ctx;
  exp_ctx.saw_tfs_tile_zones = true;
  require(MapFormatDetector::detectZoneSystem(registry, exp_ctx, warnings) ==
              ZoneSystems::kTfs,
          "ExplicitInOtbm must beat SidecarAutoDetected");

  // Conflict tie (ExplicitInOtbm on both Canary & TFS) emits warning
  warnings.clear();
  ZoneProbeContext tie_ctx = sc_ctx;
  tie_ctx.saw_canary_tile_zones = true;
  tie_ctx.saw_tfs_tile_zones = true;
  const auto picked =
      MapFormatDetector::detectZoneSystem(registry, tie_ctx, warnings);
  require(!picked.empty() && !warnings.empty(),
          "Zone system conflict tie must emit a warning");
}

void testWorkspaceMappingIntentLifecycle() {
  ClientVersionManager vm;

  // Lock intent to Split + TFS
  const MapFormatProfile intent{
      .otbm_version = OtbmVersion::V5,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .zone_system_id = std::string(ZoneSystems::kTfs)};
  vm.setWorkspaceMappingIntent(intent);
  require(vm.hasWorkspaceMappingIntent() &&
              *vm.getWorkspaceMappingIntent() == intent,
          "Locked workspace intent must persist on ClientVersionManager");

  // Compatibility checks
  const MapFormatProfile same = intent;
  const MapFormatProfile unzoned_same_spawn{
      .otbm_version = OtbmVersion::V2,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .zone_system_id = ""};
  const MapFormatProfile wrong_spawn{
      .otbm_version = OtbmVersion::V5,
      .spawn_mode = SpawnStorageMode::Unified,
      .zone_system_id = std::string(ZoneSystems::kTfs)};
  const MapFormatProfile wrong_zone{
      .otbm_version = OtbmVersion::V5,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .zone_system_id = std::string(ZoneSystems::kCanary)};
  require(same.isSecondMapCompatibleWith(intent), "Same intent must be allowed");
  require(unzoned_same_spawn.isSecondMapCompatibleWith(intent),
          "Unzoned map with matching spawn mode must be allowed inside zoned workspace");
  require(!wrong_spawn.isSecondMapCompatibleWith(intent),
          "Mismatched spawn mode must be rejected");
  require(!wrong_zone.isSecondMapCompatibleWith(intent),
          "Mismatched zone system must be rejected");
  require(!intent.isSecondMapCompatibleWith(
              MapFormatProfile{.otbm_version = OtbmVersion::V3,
                               .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
                               .zone_system_id = ""}),
          "Zoned map inside unzoned workspace must be rejected");

  // releaseAll() clears workspace intent
  vm.releaseAll();
  require(!vm.hasWorkspaceMappingIntent(),
          "releaseAll() must clear workspace mapping intent");
}

void testStaleMissingMonsterSidecarDoesNotPromoteToCanary(const fs::path &root) {
  const auto registry = ZoneCodecRegistry::createDefault();
  using namespace std::string_view_literals;
  const std::string corrupt_house("ants-npc.xml\r\x0f\0"
                                  "cants-house.xml"sv);

  const fs::path missing_dir = root / "issue45_missing";
  fs::create_directories(missing_dir);
  for (OtbmVersion ver : {OtbmVersion::V2, OtbmVersion::V3}) {
    const fs::path otbm =
        missing_dir / (ver == OtbmVersion::V2 ? "cants_v2.otbm" : "cants_v3.otbm");
    writeRawOtbmHeaderFile(otbm, toRawOtbmVersion(ver), 3u, 62u,
                           "cants-monster.xml", corrupt_house);
    const OtbmResult hdr = OtbmReader::readHeader(otbm);
    require(hdr.success && hdr.spawn_file == "cants-monster.xml" &&
                hdr.npc_file.empty() && hdr.zone_file.empty() && !hdr.is_compressed,
            "Issue #45: synthetic OTBM header did not parse as expected");

    FormatDetectionInput in;
    in.otbm_path = otbm;
    in.header = hdr;
    const auto det = MapFormatDetector::detect(in, registry);
    require(det.server_family == ServerFamily::Tfs &&
                det.spawn_mode == SpawnStorageMode::Unified &&
                !MapFormatDetector::isHeaderProtobufMap(otbm, hdr),
            "Issue #45: missing cants-monster.xml on V2/V3 3.62 must detect TFS/Unified");
  }

  const fs::path present_dir = root / "issue45_present";
  fs::create_directories(present_dir);
  writeFileText(present_dir / "cants-monster.xml", "<monsters/>");
  const fs::path present_otbm = present_dir / "cants_v3.otbm";
  writeRawOtbmHeaderFile(present_otbm, toRawOtbmVersion(OtbmVersion::V3), 3u, 62u,
                         "cants-monster.xml", corrupt_house);
  const OtbmResult present_hdr = OtbmReader::readHeader(present_otbm);
  require(present_hdr.success, "Issue #45 contrast header read failed");
  FormatDetectionInput present_in;
  present_in.otbm_path = present_otbm;
  present_in.header = present_hdr;
  const auto present_det = MapFormatDetector::detect(present_in, registry);
  require(present_det.server_family == ServerFamily::Canary &&
              present_det.spawn_mode == SpawnStorageMode::SplitMonsterNpc &&
              MapFormatDetector::isHeaderProtobufMap(present_otbm, present_hdr),
          "Issue #45 contrast: existing <monsters> XML must detect Canary/SplitMonsterNpc");
}

} // namespace

#include "MapFormatZoneProofTests.h"

TME_TEST_MAIN(MapFormatAndZonesTests) {
  try {
    TempDirGuard tmp("tme-map-format-and-zones-tests");
    const ItemDefinitionStore store = makeStore();
    testOrthogonalMatrixRoundTrip(tmp.path, store);
    testSpawnXmlWriterUnifiedGuard(tmp.path);
    testMapFormatDetectorPrecedence(tmp.path);
    testStaleMissingMonsterSidecarDoesNotPromoteToCanary(tmp.path);
    testWorkspaceMappingIntentLifecycle();
    testZoneToolsUndoRedoAndOverlays(store);
    testThirdRectZoneSystemProof(tmp.path, store);
    std::cout << "MapFormatAndZonesTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "MapFormatAndZonesTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
