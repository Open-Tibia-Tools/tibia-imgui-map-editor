#include "Controllers/StartupController.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/MapFormatProfile.h"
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
#include "Tests/LocalAssetsFixture.h"
#include "UI/DTOs/SelectedMapInfo.h"
#include "Utils/PathUtf8.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <system_error>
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

} // namespace

int main() {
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
