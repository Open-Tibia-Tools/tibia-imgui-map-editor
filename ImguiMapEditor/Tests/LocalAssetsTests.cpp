#include "Application/EditorSession.h"
#include "Controllers/StartupController.h"
#include "Core/Feedback/ProgressTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/MapInstance.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "IO/MapFormatDetector.h"
#include "IO/OtbReader.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Protobuf/AppearancesCodec.h"
#include "IO/Protobuf/CatalogContentCodec.h"
#include "IO/Protobuf/ProtobufSpriteStore.h"
#include "IO/Protobuf/ProtobufToDatConverter.h"
#include "IO/Readers/DatReaderFactory.h"
#include "IO/SpawnXmlReader.h"
#include "IO/SprReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "IO/ZonesXmlReader.h"
#include "Services/ClientAssetDetector.h"
#include "Services/ClientDataService.h"
#include "Services/ClientSignatureDetector.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ItemDefinitionResolver.h"
#include "Services/Map/MapOtbmLoadService.h"
#include "Services/Map/MapSavingService.h"
#include "Services/Map/MapSidecarLoader.h"
#include "Services/MapMergeService.h"
#include "Tests/FeedbackTestSupport.h"
#include "Tests/LocalAssetsFixture.h"
#include "Tests/TestTempDir.h"
#include "UI/DTOs/SelectedMapInfo.h"
#include "Utils/PathUtf8.h"
#include "Tests/TestEntry.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using MapEditor::AppLogic::StartupController;
using namespace MapEditor::Domain;
using namespace MapEditor::IO;
using namespace MapEditor::Services;
using MapEditor::UI::SelectedMapInfo;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

bool pathExists(const fs::path &p) {
  std::error_code ec;
  return fs::exists(p, ec);
}

size_t testClientAssetDetector(const fs::path &root_dir) {
  size_t executed = 0;

  const fs::path dir1525 = root_dir / "tibia-client-15.25.0a00a0";
  if (pathExists(dir1525 / "assets" / "catalog-content.json")) {
    const auto det = ClientAssetDetector::detectDetailed(dir1525, "", "", {});
    require(det.detected_source == ItemDataSource::Protobuf &&
                det.sprite_sheet_count == 4927 && det.object_count == 42107 &&
                det.outfit_count == 1443,
            "Local 15.25 ClientAssetDetector counts mismatch");

    ClientVersion cv1525(1, 1525, "15.25", 4);
    cv1525.setDataSource(ItemDataSource::Protobuf);
    cv1525.setClientPath(dir1525);
    cv1525.setMetadataFile("assets/catalog-content.json");
    cv1525.setSpritesFile("assets/catalog-content.json");
    require(cv1525.validateFiles(), "Local 15.25 validateFiles failed");

    ClientDataService ds;
    const auto res = ds.load(dir1525, {}, cv1525, ItemDataSource::Protobuf);
    require(res.success && ds.getSpriteSource() != nullptr,
            "Local 15.25 load failed: " + res.error);
    std::cout << "[LocalAssets 15.25] sheets=" << det.sprite_sheet_count
              << " objects=" << det.object_count
              << " outfits=" << det.outfit_count << "\n";
    ++executed;
  }

  struct LegacyCase {
    const char *folder;
    uint32_t ver;
    DatFormat fmt;
    bool ext;
    bool dur;
    bool grp;
  };
  const std::array<LegacyCase, 4> legacy_cases{{
      {"Tibia740", 740, DatFormat::Format74, false, false, false},
      {"Tibia800", 800, DatFormat::Format78, false, false, false},
      {"Tibia860", 860, DatFormat::Format86, false, false, false},
      {"Tibia1098", 1098, DatFormat::Format1057, true, true, true},
  }};
  for (const auto &lc : legacy_cases) {
    const fs::path dir = root_dir / lc.folder;
    if (!pathExists(dir / "Tibia.dat") || !pathExists(dir / "Tibia.spr")) {
      continue;
    }

    const uint32_t dat_sig = ClientSignatureDetector::readDatSignature(dir);
    const uint32_t spr_sig = ClientSignatureDetector::readSprSignature(dir);
    require(dat_sig != 0 && spr_sig != 0,
            std::string(lc.folder) + " signatures zero");

    ClientVersion cv(lc.ver, lc.ver, lc.folder, 0);
    cv.setDataSource(pathExists(dir / "items.otb") ? ItemDataSource::OTB
                                                   : ItemDataSource::DAT);
    cv.setClientPath(dir);
    cv.setMetadataFile("Tibia.dat");
    cv.setSpritesFile("Tibia.spr");
    cv.setDatFormat(lc.fmt);
    cv.setDatSignature(dat_sig);
    cv.setSprSignature(spr_sig);
    cv.setExtended(lc.ext);
    cv.setFrameDurations(lc.dur);
    cv.setFrameGroups(lc.grp);

    std::map<uint32_t, ClientVersion> vers{{lc.ver, cv}};
    const auto hints = ClientAssetDetector::buildHintSnapshot(vers, {});
    const auto det =
        ClientAssetDetector::detectDetailed(dir, "Tibia.dat", "Tibia.spr", hints);
    require(det.detected_source == ItemDataSource::DAT &&
                det.base.dat_signature == dat_sig,
            std::string(lc.folder) + " ClientAssetDetector failed");
    const auto *best = ClientSignatureDetector::detectBestProfile(dir, vers);
    require(best && best->getVersion() == lc.ver,
            std::string(lc.folder) + " detectBestProfile failed");

    ClientDataService ds;
    const auto res = ds.load(dir, dir / "items.otb", cv, cv.getDataSource());
    require(res.success && ds.getSpriteSource() != nullptr,
            std::string(lc.folder) + " ClientDataService::load failed: " +
                res.error);
    std::cout << "[LocalAssets " << lc.folder << "] items=" << res.item_count
              << " sprites=" << res.sprite_count << "\n";
    ++executed;
  }

  return executed;
}

size_t testDatAndSprReaders(const fs::path &root_dir) {
  size_t executed = 0;

  struct ClientCase {
    const char *folder;
    uint32_t version;
    bool spr_extended;
  };
  const std::array<ClientCase, 4> cases{{
      {"Tibia740", 740, false},
      {"Tibia800", 800, false},
      {"Tibia860", 860, false},
      {"Tibia1098", 1098, true},
  }};

  for (const auto &c : cases) {
    const fs::path dir = root_dir / c.folder;
    const fs::path dat_path = dir / "Tibia.dat";
    const fs::path spr_path = dir / "Tibia.spr";
    if (!pathExists(dat_path) || !pathExists(spr_path)) {
      continue;
    }

    const DatResult dat = DatReaderFactory::read(dat_path, c.version);
    require(dat.success && !dat.items.empty(),
            std::string(c.folder) + " DAT failed: " + dat.error);

    SprReader spr;
    const SprResult spr_res = spr.open(spr_path, 0, c.spr_extended, false);
    require(spr_res.success && spr_res.sprite_count > 0,
            std::string(c.folder) + " SPR failed: " + spr_res.error);

    bool decoded_one = false;
    for (const auto &item : dat.items) {
      if (!item.sprite_ids.empty() && item.sprite_ids[0] != 0) {
        auto dec = spr.loadDecodedSprite(item.sprite_ids[0]);
        require(dec.has_value() && dec->valid(),
                std::string(c.folder) + " sample sprite decode failed");
        decoded_one = true;
        break;
      }
    }
    require(decoded_one,
            std::string(c.folder) + " had no non-zero sprite to decode");
    std::cout << "[LocalAssets DAT/SPR] " << c.folder << ": datSig=0x"
              << std::hex << dat.signature << std::dec
              << " items=" << dat.items.size()
              << " outfits=" << dat.outfits.size()
              << " sprites=" << spr_res.sprite_count << "\n";
    ++executed;
  }

  return executed;
}

size_t testOtbReader(const fs::path &root_dir) {
  size_t executed = 0;

  const std::array<const char *, 4> folders{
      "Tibia740", "Tibia800", "Tibia860", "Tibia1098"};
  for (const char *folder : folders) {
    const fs::path otb_path = root_dir / folder / "items.otb";
    if (!pathExists(otb_path)) {
      continue;
    }

    const OtbVersionInfo ver = OtbReader::readVersionInfo(otb_path);
    require(ver.valid, std::string(folder) + " items.otb version info invalid");
    const OtbResult res = OtbReader::read(otb_path);
    require(res.success && !res.items.empty(),
            std::string(folder) + " items.otb failed: " + res.error);
    std::cout << "[LocalAssets OTB] " << folder
              << " items.otb: ver=" << ver.major_version << "."
              << ver.minor_version << "." << ver.build_number << " csd=\""
              << ver.csd_version << "\" items=" << res.items.size() << "\n";
    ++executed;
  }

  return executed;
}

size_t testProtobufAssets1525(const fs::path &root_dir) {
  const fs::path client_assets =
      root_dir / "tibia-client-15.25.0a00a0" / "assets";
  const fs::path catalog_path = client_assets / "catalog-content.json";
  if (!pathExists(catalog_path)) {
    return 0;
  }

  std::string err;
  auto store = ProtobufSpriteStore::createFromCatalogFile(catalog_path, err);
  require(store != nullptr, "Local ProtobufSpriteStore failed: " + err);
  require(store->sheetCount() == 4927,
          "Expected 4927 sheets in 15.25, got " +
              std::to_string(store->sheetCount()));

  const auto app_rel = store->catalogDocument().appearancesFile();
  require(app_rel.has_value(), "Local catalog missing appearances file");
  ProtobufAppearancesDocument app_doc;
  require(AppearancesCodec::loadFromFile(client_assets / *app_rel, app_doc, err),
          "Local AppearancesCodec failed: " + err);
  require(app_doc.objects.size() == 42107,
          "Expected 42107 objects, got " +
              std::to_string(app_doc.objects.size()));
  require(app_doc.outfits.size() == 1443,
          "Expected 1443 outfits, got " +
              std::to_string(app_doc.outfits.size()));

  std::vector<std::string> warnings;
  const DatResult conv = ProtobufToDatConverter::convert(app_doc, &warnings);
  require(conv.success && !conv.items.empty() && !conv.outfits.empty(),
          "Local ProtobufToDatConverter failed");

  std::array<bool, 4> tested_type{false, false, false, false};
  for (const auto &sheet : store->sheets()) {
    if (sheet.spriteType < 4 && !tested_type[sheet.spriteType]) {
      const uint32_t sample_id =
          (sheet.firstSpriteId == 0u && sheet.lastSpriteId >= 1u)
              ? 1u
              : sheet.firstSpriteId;
      if (sample_id == 0u) {
        continue;
      }
      const auto dims = store->getSpriteDimensions(sample_id);
      const auto decoded = store->loadDecodedSprite(sample_id);
      require(decoded.has_value() && decoded->valid(),
              "Failed to decode sprite type " +
                  std::to_string(sheet.spriteType) +
                  " (spriteId=" + std::to_string(sample_id) +
                  ", file=" + sheet.file + ")");
      require(decoded->width == dims.first && decoded->height == dims.second,
              "Local sprite dimension mismatch");
      tested_type[sheet.spriteType] = true;
      std::cout << "[LocalAssets Protobuf 15.25] spriteType="
                << static_cast<int>(sheet.spriteType)
                << " spriteId=" << sample_id << " dims=" << decoded->width
                << "x" << decoded->height << "\n";
    }
  }
  require(tested_type[0] && tested_type[1] && tested_type[2] && tested_type[3],
          "Did not find all 4 sprite types (0..3) in 15.25");
  std::cout << "[LocalAssets Protobuf 15.25] sheets=" << store->sheetCount()
            << " objects=" << app_doc.objects.size()
            << " outfits=" << app_doc.outfits.size()
            << " convertedItems=" << conv.items.size()
            << " convertedOutfits=" << conv.outfits.size()
            << " warnings=" << warnings.size() << "\n";
  return 1;
}

size_t testOtbmV5AndLegacyHeaders(const fs::path &root_dir) {
  size_t executed = 0;

  const fs::path client1525 = root_dir / "tibia-client-15.25.0a00a0";
  const fs::path world_otbm = client1525 / "world.otbm";
  if (pathExists(world_otbm)) {
    const auto t0 = std::chrono::steady_clock::now();
    const auto hdr = OtbmReader::readHeader(world_otbm);
    require(hdr.success, "Local 15.25 readHeader failed: " + hdr.error);
    require(hdr.version.displayVersion() == 5,
            "Local 15.25 displayVersion != 5");
    require(hdr.is_compressed, "Local 15.25 world.otbm should be compressed");
    require(hdr.monster_file == "world-monster.xml",
            "Local 15.25 monster_file mismatch");
    require(hdr.npc_file == "world-npc.xml", "Local 15.25 npc_file mismatch");
    require(hdr.zone_file == "world-zones.xml",
            "Local 15.25 zone_file mismatch");

    ItemDefinitionStore store;
    const fs::path catalog_path = client1525 / "assets" / "catalog-content.json";
    if (pathExists(catalog_path)) {
      std::string err;
      CatalogContentDocument cat_doc;
      require(CatalogContentCodec::loadFromFile(catalog_path, cat_doc, err),
              "Local catalog load failed: " + err);
      const auto app_file = cat_doc.appearancesFile();
      require(app_file.has_value(), "Local catalog missing appearances file");
      ProtobufAppearancesDocument app_doc;
      require(AppearancesCodec::loadFromFile(client1525 / "assets" / *app_file,
                                             app_doc, err),
              "Local appearances load failed: " + err);
      const DatResult dat = ProtobufToDatConverter::convert(app_doc);
      require(dat.success, "Local ProtobufToDatConverter failed");
      store.setItems(
          ItemDefinitionResolver::resolve(ItemDataSource::Protobuf, {}, dat));
    }

    const auto map_res = OtbmReader::read(
        world_otbm, store.getItemTypes().empty() ? nullptr : &store);
    require(map_res.success && map_res.map,
            "Local 15.25 OtbmReader::read failed: " + map_res.error);

    const auto z_res =
        ZonesXmlReader::read(client1525 / hdr.zone_file, *map_res.map);
    require(z_res.success, "Local 15.25 ZonesXmlReader failed: " + z_res.error);
    const auto m_res = SpawnXmlReader::read(
        client1525 / hdr.monster_file, *map_res.map, SpawnKindFilter::MonstersOnly);
    require(m_res.success,
            "Local 15.25 Monster SpawnXmlReader failed: " + m_res.error);
    const auto n_res = SpawnXmlReader::read(
        client1525 / hdr.npc_file, *map_res.map, SpawnKindFilter::NpcsOnly);
    require(n_res.success,
            "Local 15.25 NPC SpawnXmlReader failed: " + n_res.error);

    const double secs =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0)
            .count();
    std::cout << "[LocalAssets OTBM 15.25] world.otbm loaded in " << secs
              << "s tiles=" << map_res.tile_count
              << " items=" << map_res.item_count
              << " zones=" << z_res.zones_loaded
              << " monsters=" << m_res.creatures_loaded
              << " npcs=" << n_res.creatures_loaded << "\n";
    ++executed;
  }

  const std::array<const char *, 4> legacy_maps{{
      "Tibia740/Tibia74.otbm",
      "Tibia800/realera.otbm",
      "Tibia860/realmap.otbm",
      "Tibia1098/1098.otbm",
  }};
  for (const char *rel : legacy_maps) {
    const fs::path p = root_dir / rel;
    if (!pathExists(p)) {
      continue;
    }
    const auto hdr = OtbmReader::readHeader(p);
    require(hdr.success,
            std::string("Local legacy readHeader failed for ") + rel + ": " +
                hdr.error);
    std::cout << "[LocalAssets OTBM legacy] " << rel << " otbm=v"
              << hdr.version.displayVersion() << " size=" << hdr.version.width
              << "x" << hdr.version.height
              << " compressed=" << (hdr.is_compressed ? "true" : "false")
              << "\n";
    ++executed;
  }

  return executed;
}

size_t testMapFormatDetection(const fs::path &root_dir) {
  size_t executed = 0;
  const auto codecs = ZoneCodecRegistry::createDefault();

  const fs::path otbm5 = root_dir / "tibia-client-15.25.0a00a0" / "world.otbm";
  if (pathExists(otbm5)) {
    const auto hdr = OtbmReader::readHeader(otbm5);
    require(hdr.success, "Local 15.25 readHeader failed");
    const auto profile =
        MapFormatDetector::detect(
            FormatDetectionInput{.otbm_path = otbm5, .header = hdr}, codecs)
            .toProfile();
    require(profile.otbm_version == OtbmVersion::V5 &&
                profile.usesSplitSpawns() &&
                profile.zone_system_id == ZoneSystems::kCanary,
            "Local 15.25 probe must detect V5 + Split + canary");
    ++executed;
  }

  const fs::path classic = root_dir / "860test" / "test.otbm";
  if (pathExists(classic)) {
    const auto hdr = OtbmReader::readHeader(classic);
    require(hdr.success, "Local 860test readHeader failed");
    const auto profile =
        MapFormatDetector::detect(
            FormatDetectionInput{.otbm_path = classic, .header = hdr}, codecs)
            .toProfile();
    require(!profile.usesSplitSpawns() && profile.zone_system_id.empty(),
            "Local 860test probe must detect Unified + none");
    ++executed;
  }

  return executed;
}

size_t testStartupPeekWorldOtbm(const fs::path &root_dir) {
  const fs::path world_otbm =
      root_dir / "tibia-client-15.25.0a00a0" / "world.otbm";
  if (!pathExists(world_otbm)) {
    return 0;
  }

  ClientVersionRegistry registry;
  const SelectedMapInfo info =
      StartupController::peekSelectedMapInfo(world_otbm, registry);
  require(info.valid, "Local peekSelectedMapInfo failed: " + info.description);
  require(info.is_compressed,
          "Local world.otbm should report is_compressed == true");
  require(info.displayOtbmVersion() == 5u,
          "Local world.otbm displayOtbmVersion should be 5");
  require(info.monster_file == "world-monster.xml",
          "Local monster_file mismatch: " + info.monster_file);
  require(info.npc_file == "world-npc.xml",
          "Local npc_file mismatch: " + info.npc_file);
  require(info.zone_file == "world-zones.xml",
          "Local zone_file mismatch: " + info.zone_file);

  std::cout << "[LocalAssets Startup 15.25] peek world.otbm: " << info.width
            << "x" << info.height << " otbm=v" << info.displayOtbmVersion()
            << " gz=" << (info.is_compressed ? "true" : "false") << "\n";
  return 1;
}

size_t testImportMapReal1525Fixture(const fs::path &root_dir) {
  const fs::path src_dir = root_dir / "tibia-client-15.25.0a00a0";
  const fs::path src_world = src_dir / "world.otbm";
  const fs::path src_catalog = src_dir / "assets" / "catalog-content.json";
  if (!pathExists(src_world) || !pathExists(src_catalog)) {
    return 0;
  }

  // Copy world.otbm + sidecars to an isolated ScopedTempDir so Desktop\Testy is
  // never mutated.
  TestHarness::ScopedTempDir tmp("tme_local_import_1525");
  std::error_code ec;
  for (const char *name : {"world.otbm", "world-house.xml", "world-monster.xml",
                           "world-npc.xml", "world-zones.xml",
                           "world-waypoint.xml"}) {
    const fs::path src_file = src_dir / name;
    if (pathExists(src_file)) {
      fs::copy_file(src_file, tmp.path / name,
                    fs::copy_options::overwrite_existing, ec);
      require(!ec, std::string("Failed to copy ") + name + " to ScopedTempDir");
    }
  }

  ClientVersion cv1525(1, 1525, "15.25", 4);
  cv1525.setDataSource(ItemDataSource::Protobuf);
  cv1525.setClientPath(src_dir);
  cv1525.setMetadataFile("assets/catalog-content.json");
  cv1525.setSpritesFile("assets/catalog-content.json");

  ClientDataService cd;
  const auto cd_res = cd.load(src_dir, {}, cv1525, ItemDataSource::Protobuf);
  require(cd_res.success, "Local 15.25 ClientDataService::load failed: " +
                              cd_res.error);

  const auto codecs = ZoneCodecRegistry::createDefault();
  const size_t creatures_before = cd.getCreatures().size();
  const ClientDataService *const_cd = &cd;
  const auto loaded = MapOtbmLoadService::load(OtbmMapLoadRequest{
      .path = tmp.path / "world.otbm",
      .client_data = const_cd,
      .client_version = &cv1525,
      .zone_codecs = &codecs,
      .map_client_version = 1525u,
      .scan_map_local_creatures = true,
  });
  require(loaded.success && loaded.map != nullptr,
          "MapOtbmLoadService on copied 15.25 world.otbm failed: " +
              loaded.error);
  require(cd.getCreatures().size() == creatures_before,
          "MapOtbmLoadService must not mutate const ClientDataService on 15.25 fixture");
  require(loaded.tile_count > 1000u &&
              loaded.map->getCanaryZoneStore() != nullptr &&
              !loaded.map->getCanaryZoneStore()->getZones().empty(),
          "Copied 15.25 world.otbm must load tiles and Canary zone definitions");

  const auto commit = MapSidecarLoader::applySidecarCreatureCommit(
      *loaded.map, cd, loaded.sidecars);
  require(loaded.sidecars.loaded_creatures > 0 && commit.catalog_mutated,
          "15.25 world.otbm sidecar commit must synthesize missing creatures");

  auto dst = std::make_unique<ChunkedMap>();
  dst->createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
  MapFormatProfile prof;
  prof.server_family = ServerFamily::Canary;
  prof.otbm_version = OtbmVersion::V5;
  prof.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
  prof.spawn_codec_id = std::string(SpawnCodecs::kCanarySplit);
  prof.zone_system_id = std::string(ZoneSystems::kCanary);
  prof.fluid_mapping = FluidMapping::Canary;
  dst->setFormatProfile(prof);
  dst->ensureZoneStoreForProfile();

  const auto bounds =
      MapMergeService::analyzeBounds(*dst, *loaded.map, {0, 0, 0});
  require(bounds.can_expand_to_fit && bounds.oob_xy_expandable_tiles > 1000u &&
              bounds.required_width > 64u && bounds.required_height > 64u,
          "15.25 world.otbm into 64x64 target must require OOB expansion");

  MapEditor::AppLogic::EditorSession session(
      std::make_unique<MapInstance>(std::move(dst)), 99);
  MapMergeService::MergeOptions opts;
  opts.expand_to_fit = true;
  opts.overwrite_existing = true;
  opts.max_undo_tiles = 100'000u;
  const auto mres = MapEditor::TestSupport::runMergeForTest(
      session, *loaded.map, opts, &session.getHistoryManager());
  require(mres.success && mres.expanded && mres.tiles_merged > 1000 &&
              mres.zones_merged > 0 && mres.spawns_merged > 0 &&
              mres.creatures_merged > 0,
          "15.25 world.otbm Import Map merge failed");

  std::cout << "[LocalAssets ImportMap 15.25] merged tiles="
            << mres.tiles_merged << " towns=" << mres.towns_merged
            << " houses=" << mres.houses_merged
            << " spawns=" << mres.spawns_merged
            << " creatures=" << mres.creatures_merged
            << " zones=" << mres.zones_merged
            << " resized=" << mres.expanded_width << "x" << mres.expanded_height
            << " history_cleared=" << (mres.history_cleared ? "true" : "false")
            << "\n";
  return 1;
}

std::string readWholeFileBytes(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  require(in.good(), "Failed to read file: " + MapEditor::Utils::fromUtf8Path(p));
  return std::string(std::istreambuf_iterator<char>(in),
                     std::istreambuf_iterator<char>());
}

size_t testWave5AsyncLoadProgressAndSaveCancel1525(const fs::path &root_dir) {
  const fs::path src_dir = root_dir / "tibia-client-15.25.0a00a0";
  const fs::path src_world = src_dir / "world.otbm";
  const fs::path src_catalog = src_dir / "assets" / "catalog-content.json";
  if (!pathExists(src_world) || !pathExists(src_catalog)) {
    return 0;
  }

  TestHarness::ScopedTempDir tmp("tme_local_wave5_1525");
  std::vector<fs::path> copied_files;
  std::map<std::string, std::string> baseline_bytes;
  std::error_code ec;
  for (const char *name : {"world.otbm", "world-house.xml", "world-monster.xml",
                           "world-npc.xml", "world-zones.xml",
                           "world-waypoint.xml"}) {
    const fs::path src_file = src_dir / name;
    if (pathExists(src_file)) {
      const fs::path dst_file = tmp.path / name;
      fs::copy_file(src_file, dst_file, fs::copy_options::overwrite_existing,
                    ec);
      require(!ec, std::string("Failed to copy ") + name + " to ScopedTempDir");
      copied_files.push_back(dst_file);
      baseline_bytes.emplace(name, readWholeFileBytes(dst_file));
    }
  }
  const fs::path tmp_world = tmp.path / "world.otbm";

  ClientVersion cv1525(1, 1525, "15.25", 4);
  cv1525.setDataSource(ItemDataSource::Protobuf);
  cv1525.setClientPath(src_dir);
  cv1525.setMetadataFile("assets/catalog-content.json");
  cv1525.setSpritesFile("assets/catalog-content.json");

  ClientDataService cd;
  const auto cd_res = cd.load(src_dir, {}, cv1525, ItemDataSource::Protobuf);
  require(cd_res.success,
          "Local 15.25 ClientDataService::load failed: " + cd_res.error);
  const auto codecs = ZoneCodecRegistry::createDefault();

  // 1. Async load via MapOtbmLoadService + AtomicProgressChannel: verify monotonic 0% -> 100%
  MapEditor::Core::UserFeedback::AtomicProgressChannel load_ch(
      "Loading world.otbm", true, true, std::chrono::milliseconds{0});
  std::vector<float> callback_fractions;
  std::atomic<bool> load_done{false};
  OtbmMapLoadResult loaded;
  {
    std::jthread worker([&](std::stop_token stop_token) {
      const auto scaled =
          MapEditor::Core::UserFeedback::makeScaledIntProgress(load_ch, 0.0f, 1.0f);
      loaded = MapOtbmLoadService::load(OtbmMapLoadRequest{
          .path = tmp_world,
          .client_data = &cd,
          .client_version = &cv1525,
          .zone_codecs = &codecs,
          .map_client_version = 1525u,
          .scan_map_local_creatures = false,
          .progress =
              [&](int pct, const std::string &status) {
                scaled(pct, status);
                callback_fractions.push_back(
                    static_cast<float>(std::clamp(pct, 0, 100)) / 100.0f);
              },
          .is_cancelled =
              [&, stop_token]() {
                return stop_token.stop_requested() || load_ch.isCancelled();
              },
      });
      load_done.store(true, std::memory_order_release);
    });
    uint64_t seen_ver = 0u;
    float prev_polled = -1.0f;
    MapEditor::Core::UserFeedback::ProgressSnapshot snap{};
    while (!load_done.load(std::memory_order_acquire)) {
      if (load_ch.snapshotIfChanged(seen_ver, snap)) {
        require(snap.fraction >= prev_polled - 1e-5f,
                "Polled async load progress must be monotonic");
        prev_polled = snap.fraction;
      }
      std::this_thread::yield();
    }
  }
  require(loaded.success && loaded.map != nullptr && loaded.tile_count > 1000u,
          "Async 15.25 world.otbm load failed: " + loaded.error);
  uint64_t final_ver = 0u;
  MapEditor::Core::UserFeedback::ProgressSnapshot final_snap{};
  (void)load_ch.snapshotIfChanged(final_ver, final_snap);
  require(callback_fractions.size() >= 4u && callback_fractions.front() >= 0.0f &&
              callback_fractions.back() >= 0.999f &&
              final_snap.fraction >= 0.999f,
          "Async 15.25 load must emit monotonic 0% -> 100% progress");
  for (size_t i = 1u; i < callback_fractions.size(); ++i) {
    require(callback_fractions[i] >= callback_fractions[i - 1u] - 1e-5f,
            "Async 15.25 load callback progress regressed");
  }

  // 2. Mid-save cooperative cancel rollback preserving prior .otbm & sidecars
  loaded.map->setDescription("MODIFIED_FOR_CANCEL_ROLLBACK_TEST");
  MapEditor::Core::UserFeedback::AtomicProgressChannel save_ch(
      "Saving world.otbm", true, true, std::chrono::milliseconds{0});
  MapSavingService saver(&cd, &codecs);
  const auto save_res = saver.save(
      tmp_world, *loaded.map,
      MapSaveOptions{
          .client_version = &cv1525,
          .always_make_backup = false,
          .is_cancelled =
              MapEditor::Core::UserFeedback::makeCancelPredicate(save_ch),
          .progress =
              [&](int pct, const std::string &status) {
                save_ch.report(static_cast<float>(std::clamp(pct, 0, 100)) / 100.0f,
                               status);
                if (pct >= 25) {
                  save_ch.requestCancel();
                }
              },
      });
  require(save_res.cancelled && !save_res.success && save_ch.isCancelled(),
          "Mid-save cooperative cancel on 15.25 world.otbm must cancel cleanly");
  for (const auto &[name, expected] : baseline_bytes) {
    const fs::path p = tmp.path / name;
    require(pathExists(p) && readWholeFileBytes(p) == expected,
            "Mid-save cancel rollback corrupted prior file: " + name);
  }
  for (const auto &entry : fs::directory_iterator(tmp.path, ec)) {
    const std::string fname = MapEditor::Utils::fromUtf8Path(entry.path().filename());
    require(fname.find(".tmp.") == std::string::npos && !fname.ends_with("~"),
            "Mid-save cancel left behind temp/backup artifact: " + fname);
  }
  std::cout << "[LocalAssets Wave5 15.25] load_updates="
            << callback_fractions.size()
            << " final=" << static_cast<int>(final_snap.fraction * 100.0f)
            << "% cancel_rollback_files_preserved=" << baseline_bytes.size()
            << "\n";
  return 1;
}

} // namespace

TME_TEST_MAIN(LocalAssetsTests) {
  try {
    const auto root_dir =
        TestSupport::LocalAssets::requireLocalAssetsRootOrSkip(
            "LocalAssetsTests");
    if (!root_dir.has_value()) {
      return TestSupport::LocalAssets::kSkipReturnCode;
    }

    size_t total_checks = 0;
    total_checks += testClientAssetDetector(*root_dir);
    total_checks += testDatAndSprReaders(*root_dir);
    total_checks += testOtbReader(*root_dir);
    total_checks += testProtobufAssets1525(*root_dir);
    total_checks += testOtbmV5AndLegacyHeaders(*root_dir);
    total_checks += testMapFormatDetection(*root_dir);
    total_checks += testStartupPeekWorldOtbm(*root_dir);
    total_checks += testImportMapReal1525Fixture(*root_dir);
    total_checks += testWave5AsyncLoadProgressAndSaveCancel1525(*root_dir);

    if (total_checks == 0u) {
      return TestSupport::LocalAssets::reportSkippedDataset(
          "LocalAssetsTests",
          "no recognized Tibia client/map datasets found under " +
              MapEditor::Utils::fromUtf8Path(*root_dir));
    }

    std::cout << "LocalAssetsTests PASSED (" << total_checks
              << " local asset check(s) executed)\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "LocalAssetsTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
