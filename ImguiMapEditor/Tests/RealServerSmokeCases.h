#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "IO/Compression/GzipCodec.h"
#include "IO/HouseXmlReader.h"
#include "IO/ItemXmlReader.h"
#include "IO/MapFormatDetector.h"
#include "IO/OtbReader.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Protobuf/AppearancesCodec.h"
#include "IO/Protobuf/ProtobufToDatConverter.h"
#include "IO/SidecarPathUtils.h"
#include "IO/SpawnXmlReader.h"
#include "IO/WaypointXmlReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ItemDefinitionResolver.h"
#include "Services/Map/MapParityValidator.h"
#include "Services/Map/MapSavingService.h"
#include "Tests/TestTempDir.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace RealServerSmokeCases {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::IO;
using namespace MapEditor::Services;

inline void requireReal(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

inline std::optional<std::string> readEnvVar(const char *name) {
#ifdef _WIN32
  char *buf = nullptr;
  size_t len = 0;
  if (_dupenv_s(&buf, &len, name) != 0 || !buf) {
    return std::nullopt;
  }
  std::string out(buf);
  std::free(buf);
  if (out.empty()) {
    return std::nullopt;
  }
  return out;
#else
  const char *val = std::getenv(name);
  if (!val || val[0] == '\0') {
    return std::nullopt;
  }
  return std::string(val);
#endif
}

struct RealServerSpec {
  std::string_view label;
  std::string_view dir_name;
  ItemDataSource data_source = ItemDataSource::OTB;
  uint32_t client_ver = 1098;
  uint32_t otb_major = 3;
  uint32_t otb_minor = 57;
  std::string_view items_bin_rel;
  std::string_view items_xml_rel;
  std::string_view map_rel;
  ServerFamily expected_family = ServerFamily::Tfs;
  FluidMapping expected_fluid = FluidMapping::Tfs;
  bool expected_gzip = false;
  SpawnStorageMode expected_spawn_mode = SpawnStorageMode::Unified;
  std::string_view expected_zone_system;
};

struct MapEntitySnapshot {
  size_t total_tiles = 0;
  size_t otbm_tiles = 0;
  size_t total_items = 0;
  size_t ground_items = 0;
  size_t tile_items = 0;
  size_t container_items = 0;
  size_t houses = 0;
  size_t live_houses = 0;
  size_t towns = 0;
  size_t waypoints = 0;
  size_t zone_defs = 0;
  size_t zone_tiles = 0;
  size_t spawns = 0;
  size_t creatures = 0;
  size_t creatures_on_otbm_tiles = 0;
  size_t monsters = 0;
  size_t npcs = 0;
  size_t monster_groups = 0;
};

inline size_t countContainerItemsRecursive(const Item &item) {
  size_t n = 0;
  for (const auto &child : item.getContainerItems()) {
    if (!child) continue;
    ++n;
    n += countContainerItemsRecursive(*child);
  }
  return n;
}

inline MapEntitySnapshot snapshotMap(const ChunkedMap &map) {
  MapEntitySnapshot s;
  std::map<uint32_t, size_t> house_live_tiles;
  map.forEachTile([&](const Tile *tile) {
    if (!tile) return;
    ++s.total_tiles;
    const bool has_otbm = tile->hasOtbmContent();
    if (has_otbm) ++s.otbm_tiles;
    if (const Item *g = tile->getGround()) {
      ++s.ground_items;
      ++s.total_items;
      const size_t nested = countContainerItemsRecursive(*g);
      s.container_items += nested;
      s.total_items += nested;
    }
    for (const auto &it : tile->getItems()) {
      if (!it) continue;
      ++s.tile_items;
      ++s.total_items;
      const size_t nested = countContainerItemsRecursive(*it);
      s.container_items += nested;
      s.total_items += nested;
    }
    if (tile->getHouseId() != 0u) {
      ++house_live_tiles[tile->getHouseId()];
    }
    if (tile->hasSpawn()) ++s.spawns;
    if (tile->getMonster() != nullptr) {
      ++s.creatures;
      if (has_otbm) ++s.creatures_on_otbm_tiles;
      ++s.monsters;
    }
    if (tile->getNpc() != nullptr) {
      ++s.creatures;
      if (has_otbm) ++s.creatures_on_otbm_tiles;
      ++s.npcs;
    }
  });
  s.houses = map.getHouses().size();
  for (const auto &[hid, hptr] : map.getHouses()) {
    if (hptr && house_live_tiles[hid] > 0u) ++s.live_houses;
  }
  s.towns = map.getTowns().size();
  s.waypoints = map.getWaypoints().size();
  s.monster_groups = map.getOpaqueSpawnXml().tfs_monster_groups.size();

  if (const auto *cz = map.getCanaryZoneStore()) {
    s.zone_defs = cz->getZones().size();
    for (const uint16_t zid : cz->getUsedZoneIds()) {
      s.zone_tiles += cz->getTileCount(zid);
    }
  } else if (const auto *tz = map.getTfsZoneStore()) {
    for (const uint16_t zid : tz->getUsedZoneIds()) {
      s.zone_tiles += tz->getTileCount(zid);
    }
  }
  return s;
}

struct LoadedCatalog {
  ItemDefinitionStore store;
  std::optional<FluidMapping> detected_fluid;
  size_t total_items = 0;
  size_t deprecated_items = 0;
  size_t xml_items_loaded = 0;
  double load_ms = 0.0;
};

inline LoadedCatalog loadServerItemCatalog(const fs::path &server_dir,
                                           const RealServerSpec &spec) {
  const auto t0 = std::chrono::steady_clock::now();
  LoadedCatalog cat;
  const fs::path bin_path = server_dir / Utils::toUtf8Path(spec.items_bin_rel);
  const fs::path xml_path = server_dir / Utils::toUtf8Path(spec.items_xml_rel);
  requireReal(fs::exists(bin_path),
              "Missing real-server item binary: " + Utils::fromUtf8Path(bin_path));
  requireReal(fs::exists(xml_path),
              "Missing real-server items.xml: " + Utils::fromUtf8Path(xml_path));

  std::vector<ItemType> resolved;
  DatResult dat_res;
  std::unordered_map<uint32_t, size_t> dat_index;
  std::vector<ServerItemFragment> server_frags;
  std::unordered_map<uint32_t, size_t> server_index;

  if (spec.data_source == ItemDataSource::OTB) {
    const OtbResult otb = OtbReader::read(bin_path);
    requireReal(otb.success && !otb.items.empty(),
                std::string(spec.label) + ": OtbReader failed: " + otb.error);
    server_frags = otb.items;
    for (size_t i = 0; i < server_frags.size(); ++i) {
      if (server_frags[i].server_id > 0) server_index[server_frags[i].server_id] = i;
    }
    resolved = ItemDefinitionResolver::resolve(ItemDataSource::OTB, server_frags, {});
  } else {
    ProtobufAppearancesDocument doc;
    std::string pb_err;
    requireReal(AppearancesCodec::loadFromFile(bin_path, doc, pb_err),
                std::string(spec.label) + ": AppearancesCodec failed: " + pb_err);
    std::vector<std::string> pb_warns;
    dat_res = ProtobufToDatConverter::convert(doc, &pb_warns);
    requireReal(dat_res.success && !dat_res.items.empty(),
                std::string(spec.label) + ": ProtobufToDatConverter failed: " +
                    dat_res.error);
    for (size_t i = 0; i < dat_res.items.size(); ++i) {
      if (dat_res.items[i].id > 0) dat_index[dat_res.items[i].id] = i;
    }
    resolved = ItemDefinitionResolver::resolve(ItemDataSource::Protobuf, {}, dat_res);
  }

  cat.store.setItems(std::move(resolved));

  const ItemXmlResult xml_res = ItemXmlReader::load(xml_path);
  requireReal(xml_res.success,
              std::string(spec.label) + ": ItemXmlReader failed: " + xml_res.error);
  cat.xml_items_loaded = xml_res.items_loaded;

  if (!xml_res.fluid_entries.empty()) {
    std::vector<FluidXmlEntry> views;
    views.reserve(xml_res.fluid_entries.size());
    for (const auto &fe : xml_res.fluid_entries) {
      views.push_back(FluidXmlEntry{.id = fe.id, .name = fe.name});
    }
    if (const auto det_fl = detectFluidMapping(views)) {
      if (!(spec.data_source == ItemDataSource::OTB &&
            *det_fl == FluidMapping::Canary)) {
        cat.detected_fluid = *det_fl;
      }
    }
  }

  const bool alias_pickupable = (spec.data_source == ItemDataSource::Protobuf);
  cat.store.mutateBatch([&](auto &editor) {
    for (const auto &frag : xml_res.items) {
      if (frag.server_id == 0u && frag.client_id.has_value()) {
        for (const uint32_t sid : editor.findAllByClientId(*frag.client_id)) {
          (void)editor.updateByServerId(sid, [&](Domain::ItemType &item) {
            ItemDefinitionResolver::mergeXmlOverride(item, frag, alias_pickupable);
          });
        }
        continue;
      }
      (void)editor.updateByServerId(frag.server_id, [&](Domain::ItemType &item) {
        if (frag.client_id.has_value()) {
          if (const auto dit = dat_index.find(*frag.client_id); dit != dat_index.end()) {
            if (spec.data_source == ItemDataSource::Protobuf) {
              ItemDefinitionResolver::applyDatVisualsOnly(
                  item, dat_res.items[dit->second],
                  DatVisualOverwriteMode::ReplaceVisuals);
            }
          }
        }
        ItemDefinitionResolver::mergeXmlOverride(item, frag, alias_pickupable);
      });
    }
    editor.forEach([](Domain::ItemType &item) {
      ItemDefinitionResolver::normalizeResolvedItemType(item);
    });
  });

  const auto &all_items = cat.store.getItemTypes();
  cat.total_items = cat.store.getItemCount();
  for (const auto &it : all_items) {
    if (it.isDeprecated()) ++cat.deprecated_items;
  }

  const auto t1 = std::chrono::steady_clock::now();
  cat.load_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
  return cat;
}

inline OtbmResult makeHeaderFromRead(const OtbmReadResult &rd) {
  OtbmResult hdr;
  hdr.success = rd.success;
  hdr.version = rd.version;
  hdr.is_compressed = rd.is_compressed || rd.version.is_compressed;
  hdr.spawn_file = rd.spawn_file;
  hdr.monster_file = rd.monster_file;
  hdr.npc_file = rd.npc_file;
  hdr.house_file = rd.house_file;
  hdr.zone_file = rd.zone_file;
  hdr.saw_canary_tile_zones = rd.saw_canary_tile_zones;
  hdr.saw_tfs_tile_zones = rd.saw_tfs_tile_zones;
  hdr.seen_custom_zone_systems = rd.seen_custom_zone_systems;
  return hdr;
}

inline bool isExistingFile(const fs::path &p) {
  std::error_code ec;
  return !p.empty() && fs::is_regular_file(p, ec);
}

inline fs::path pickSidecar(const fs::path &dir, const std::string &configured,
                            std::initializer_list<std::string> fallbacks) {
  if (!configured.empty() && isSafeSidecarPath(configured)) {
    const fs::path cand = dir / Utils::toUtf8Path(configured);
    if (isExistingFile(cand)) return cand;
  }
  for (const auto &fb : fallbacks) {
    if (!isSafeSidecarPath(fb)) continue;
    const fs::path cand = dir / Utils::toUtf8Path(fb);
    if (isExistingFile(cand)) return cand;
  }
  return {};
}

struct FullMapLoadOutcome {
  std::unique_ptr<ChunkedMap> map;
  OtbmResult header;
  FormatDetectionResult detected;
  size_t dup_monster_read_warnings = 0;
  std::vector<std::string> warnings;
  double load_ms = 0.0;
};

inline FullMapLoadOutcome loadMapWithSidecars(
    const fs::path &otbm_path, const ItemDefinitionStore &store,
    const ClientVersion &cv, std::optional<FluidMapping> detected_fluid,
    const ZoneCodecRegistry &codecs) {
  const auto t0 = std::chrono::steady_clock::now();
  FullMapLoadOutcome out;

  out.header = OtbmReader::readHeader(otbm_path);
  requireReal(out.header.success,
              "readHeader failed for '" + Utils::fromUtf8Path(otbm_path) +
                  "': " + out.header.error);

  FormatDetectionInput pre_in;
  pre_in.otbm_path = otbm_path;
  pre_in.header = out.header;
  pre_in.client_data_source = cv.getDataSource();
  pre_in.detected_fluid_mapping = detected_fluid;
  const auto pre_det = MapFormatDetector::detect(pre_in, codecs);

  OtbmReadOptions read_opts;
  read_opts.client_data = &store;
  read_opts.zone_codecs = &codecs;
  read_opts.rules = resolveFormatRules(pre_det.toProfile(), &cv,
                                       out.header.version.client_version_major,
                                       out.header.version.client_version_minor);
  OtbmReadResult rd = OtbmReader::read(otbm_path, read_opts);
  requireReal(rd.success && rd.map != nullptr,
              "OtbmReader::read failed for '" + Utils::fromUtf8Path(otbm_path) +
                  "': " + rd.error);
  out.warnings.insert(out.warnings.end(), rd.warnings.begin(), rd.warnings.end());

  FormatDetectionInput post_in;
  post_in.otbm_path = otbm_path;
  post_in.header = makeHeaderFromRead(rd);
  post_in.client_data_source = cv.getDataSource();
  post_in.detected_fluid_mapping = detected_fluid;
  out.detected = MapFormatDetector::detect(post_in, codecs);
  out.warnings.insert(out.warnings.end(), out.detected.warnings.begin(),
                      out.detected.warnings.end());

  out.map = std::move(rd.map);
  auto map_ver = out.map->getVersion();
  map_ver.client_version = cv.getVersion();
  out.map->setVersion(map_ver);
  out.map->setFormatProfile(out.detected.toProfile());

  const fs::path dir = otbm_path.parent_path();
  const std::string stem = Utils::fromUtf8Path(otbm_path.stem());
  const auto profile = out.map->getFormatProfile();

  // Houses
  if (const fs::path hpath =
          pickSidecar(dir, out.map->getHouseFile(),
                      {stem + "-house.xml", stem + "-houses.xml"});
      !hpath.empty()) {
    const auto hres = HouseXmlReader::read(hpath, *out.map);
    requireReal(hres.success,
                "HouseXmlReader failed for '" + Utils::fromUtf8Path(hpath) +
                    "': " + hres.error);
  }

  // Spawns
  if (profile.usesSplitSpawns()) {
    const std::string cfg_mon = !out.map->getMonsterFile().empty()
                                    ? out.map->getMonsterFile()
                                    : out.map->getSpawnFile();
    if (const fs::path mpath =
            pickSidecar(dir, cfg_mon,
                        {stem + "-monster.xml", stem + "-monsters.xml"});
        !mpath.empty()) {
      const auto mres =
          SpawnXmlReader::read(mpath, *out.map, SpawnKindFilter::MonstersOnly);
      requireReal(mres.success,
                  "Monster SpawnXmlReader failed for '" +
                      Utils::fromUtf8Path(mpath) + "': " + mres.error);
      for (const auto &w : mres.warnings) {
        if (w.find("Duplicate monster name") != std::string::npos) {
          ++out.dup_monster_read_warnings;
        }
      }
      out.warnings.insert(out.warnings.end(), mres.warnings.begin(),
                          mres.warnings.end());
    }
    if (const fs::path npath =
            pickSidecar(dir, out.map->getNpcFile(),
                        {stem + "-npc.xml", stem + "-npcs.xml",
                         stem + "-spawn-npc.xml"});
        !npath.empty()) {
      const auto nres =
          SpawnXmlReader::read(npath, *out.map, SpawnKindFilter::NpcsOnly);
      requireReal(nres.success,
                  "NPC SpawnXmlReader failed for '" +
                      Utils::fromUtf8Path(npath) + "': " + nres.error);
      out.warnings.insert(out.warnings.end(), nres.warnings.begin(),
                          nres.warnings.end());
    }
  } else {
    if (const fs::path spath =
            pickSidecar(dir, out.map->getSpawnFile(),
                        {stem + "-spawn.xml", stem + "-spawns.xml"});
        !spath.empty()) {
      const auto sres =
          SpawnXmlReader::read(spath, *out.map, SpawnKindFilter::All);
      requireReal(sres.success,
                  "Unified SpawnXmlReader failed for '" +
                      Utils::fromUtf8Path(spath) + "': " + sres.error);
      out.warnings.insert(out.warnings.end(), sres.warnings.begin(),
                          sres.warnings.end());
    }
  }

  // Zones
  if (!profile.zone_system_id.empty()) {
    if (!out.map->getZoneStore() ||
        out.map->getZoneStore()->systemId() != profile.zone_system_id) {
      out.map->setZoneStore(codecs.createEmptyStore(profile.zone_system_id));
    }
    if (const auto *zcodec = codecs.find(profile.zone_system_id);
        zcodec && out.map->getZoneStore()) {
      zcodec->readSidecar(dir, stem, *out.map, *out.map->getZoneStore(),
                          out.warnings);
    }
  }

  // Waypoints fallback XML if OTBM had none
  if (out.map->getWaypoints().empty()) {
    if (const fs::path wpath =
            pickSidecar(dir, out.map->getWaypointFile(),
                        {stem + "-waypoint.xml", stem + "-waypoints.xml"});
        !wpath.empty()) {
      const auto wres = WaypointXmlReader::read(wpath, *out.map);
      requireReal(wres.success,
                  "WaypointXmlReader failed for '" +
                      Utils::fromUtf8Path(wpath) + "': " + wres.error);
    }
  }

  const auto t1 = std::chrono::steady_clock::now();
  out.load_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
  return out;
}

inline bool hasGzipMagicBytes(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  if (!in.is_open()) return false;
  unsigned char b[2]{};
  in.read(reinterpret_cast<char *>(b), 2);
  return in.gcount() == 2 && b[0] == 0x1Fu && b[1] == 0x8Bu;
}

inline void verifySingleRealServer(const fs::path &root_dir,
                                   const RealServerSpec &spec,
                                   const ZoneCodecRegistry &codecs) {
  const fs::path server_dir = root_dir / Utils::toUtf8Path(spec.dir_name);
  requireReal(fs::exists(server_dir),
              "Real server directory missing: " + Utils::fromUtf8Path(server_dir));

  // 1) Item definitions + FluidMapping + Deprecated count
  const LoadedCatalog cat = loadServerItemCatalog(server_dir, spec);
  requireReal(cat.total_items > 0u,
              std::string(spec.label) + ": 0 items loaded");
  requireReal(!cat.detected_fluid.has_value() ||
                  *cat.detected_fluid == spec.expected_fluid,
              std::format("{}: detected FluidMapping mismatch (expected={}, got={})",
                          spec.label, static_cast<int>(spec.expected_fluid),
                          cat.detected_fluid ? static_cast<int>(*cat.detected_fluid) : -1));

  ClientVersion cv(1u, spec.client_ver, std::string(spec.label), spec.otb_minor);
  cv.setDataSource(spec.data_source);
  cv.setOtbMajor(spec.otb_major);

  // 2) Full OTBM + sidecar load + MapFormatDetector assertions
  const fs::path map_path = server_dir / Utils::toUtf8Path(spec.map_rel);
  requireReal(fs::exists(map_path),
              "Missing real-server OTBM: " + Utils::fromUtf8Path(map_path));

  const auto orig =
      loadMapWithSidecars(map_path, cat.store, cv, cat.detected_fluid, codecs);
  const auto &det = orig.detected;
  requireReal(det.server_family == spec.expected_family,
              std::format("{}: ServerFamily mismatch (got {})", spec.label,
                          serverFamilyDisplayName(det.server_family)));
  requireReal(det.compress_gzip == spec.expected_gzip,
              std::format("{}: compress_gzip mismatch (got {})", spec.label,
                          det.compress_gzip));
  requireReal(det.spawn_mode == spec.expected_spawn_mode,
              std::format("{}: spawn_mode mismatch", spec.label));
  requireReal(det.zone_system_id == spec.expected_zone_system,
              std::format("{}: zone_system_id mismatch (expected='{}', got='{}')",
                          spec.label, spec.expected_zone_system,
                          det.zone_system_id));
  requireReal(det.fluid_mapping == spec.expected_fluid,
              std::format("{}: detected profile fluid_mapping mismatch",
                          spec.label));

  const MapEntitySnapshot orig_snap = snapshotMap(*orig.map);

  // 3) MapParityValidator::scan()
  MapParityValidator validator;
  const ParityScanReport &scan = validator.scan(*orig.map, &cat.store, 1u, &cv);
  std::map<ParityRuleId, size_t> rule_counts;
  for (const auto &iss : scan.issues) {
    ++rule_counts[iss.rule];
  }

  // 4) Round-trip MapSavingService::save() -> temp dir -> reload & compare!
  TestHarness::ScopedTempDir tmp("tme_real_srv_" + std::string(spec.dir_name));
  const fs::path saved_otbm =
      tmp.path / (Utils::fromUtf8Path(map_path.stem()) + ".otbm");

  MapSavingService saver(nullptr, &codecs);
  saver.setSaveHouses(true);
  saver.setSaveSpawns(true);

  const auto t_save0 = std::chrono::steady_clock::now();
  const ChunkedMap &const_orig = *orig.map;
  const MapSaveResult save_res =
      saver.save(saved_otbm, const_orig, {.client_version = &cv});
  const auto t_save1 = std::chrono::steady_clock::now();
  const double save_ms =
      std::chrono::duration<double, std::milli>(t_save1 - t_save0).count();
  requireReal(save_res.success,
              std::string(spec.label) + ": MapSavingService::save failed: " +
                  save_res.error);

  // Verify GZIP magic and OTBM header preservation
  requireReal(hasGzipMagicBytes(saved_otbm) == det.compress_gzip,
              std::string(spec.label) + ": GZIP magic mismatch on saved OTBM");
  const OtbmResult saved_hdr = OtbmReader::readHeader(saved_otbm);
  requireReal(saved_hdr.success,
              std::string(spec.label) + ": readHeader on saved OTBM failed: " +
                  saved_hdr.error);
  requireReal(saved_hdr.version.otbm_version == orig.header.version.otbm_version &&
                  saved_hdr.version.width == orig.header.version.width &&
                  saved_hdr.version.height == orig.header.version.height &&
                  saved_hdr.version.client_version_major ==
                      orig.header.version.client_version_major &&
                  saved_hdr.version.client_version_minor ==
                      orig.header.version.client_version_minor &&
                  saved_hdr.is_compressed == orig.header.is_compressed,
              std::string(spec.label) +
                  ": OTBM header metadata changed on round-trip save");

  // Reload saved copy + sidecars
  const auto reloaded =
      loadMapWithSidecars(saved_otbm, cat.store, cv, cat.detected_fluid, codecs);
  requireReal(reloaded.detected.server_family == det.server_family &&
                  reloaded.detected.otbm_version == det.otbm_version &&
                  reloaded.detected.compress_gzip == det.compress_gzip &&
                  reloaded.detected.spawn_mode == det.spawn_mode &&
                  reloaded.detected.zone_system_id == det.zone_system_id,
              std::string(spec.label) +
                  ": MapFormatDetector mismatch on reloaded copy");

  const MapEntitySnapshot rt_snap = snapshotMap(*reloaded.map);
  requireReal(rt_snap.otbm_tiles == orig_snap.otbm_tiles,
              std::format("{}: OTBM tile count mismatch (orig={}, rt={})",
                          spec.label, orig_snap.otbm_tiles, rt_snap.otbm_tiles));
  requireReal(rt_snap.total_items == orig_snap.total_items,
              std::format("{}: total item count mismatch (orig={}, rt={})",
                          spec.label, orig_snap.total_items, rt_snap.total_items));
  requireReal(rt_snap.live_houses == orig_snap.live_houses &&
                  rt_snap.houses ==
                      orig_snap.houses - save_res.omitted_zero_tile_houses,
              std::format("{}: house count mismatch (orig={}, live={}, omitted0={}, rt={})",
                          spec.label, orig_snap.houses, orig_snap.live_houses,
                          save_res.omitted_zero_tile_houses, rt_snap.houses));
  requireReal(rt_snap.towns == orig_snap.towns,
              std::format("{}: town count mismatch (orig={}, rt={})",
                          spec.label, orig_snap.towns, rt_snap.towns));
  requireReal(rt_snap.waypoints == orig_snap.waypoints,
              std::format("{}: waypoint count mismatch (orig={}, rt={})",
                          spec.label, orig_snap.waypoints, rt_snap.waypoints));
  requireReal(rt_snap.zone_defs == orig_snap.zone_defs &&
                  rt_snap.zone_tiles == orig_snap.zone_tiles,
              std::format("{}: zone mismatch (defs {} vs {}, tiles {} vs {})",
                          spec.label, orig_snap.zone_defs, rt_snap.zone_defs,
                          orig_snap.zone_tiles, rt_snap.zone_tiles));
  requireReal(rt_snap.creatures_on_otbm_tiles == orig_snap.creatures_on_otbm_tiles,
              std::format("{}: creature count on OTBM tiles mismatch (orig={}, rt={})",
                          spec.label, orig_snap.creatures_on_otbm_tiles,
                          rt_snap.creatures_on_otbm_tiles));
  requireReal(rt_snap.monster_groups == orig_snap.monster_groups,
              std::format("{}: TFS <monsters> group count mismatch (orig={}, rt={})",
                          spec.label, orig_snap.monster_groups,
                          rt_snap.monster_groups));

  // Print detailed empirical summary line for verification report
  std::cout << std::format(
      "[REAL-SERVER PASS] {} | items={} (dep={}, xml={}, fluid={}, {:.0f}ms) | "
      "fmt={}/V{} {}.{}{} spawn={} zone='{}' | "
      "load={:.0f}ms scan={:.1f}ms(E={},W={},I={}) save={:.0f}ms reload={:.0f}ms | "
      "otbmTiles={} items={} houses={}(omit0={}) towns={} wp={} zones={}/{} "
      "spawns={}->{} creatures={} (m={},n={},grp={}) diag(attr={},str={},emptyWp={})\n",
      spec.label, cat.total_items, cat.deprecated_items, cat.xml_items_loaded,
      (cat.detected_fluid == FluidMapping::Canary ? "Canary" : "TFS"),
      cat.load_ms, serverFamilyDisplayName(det.server_family),
      toDisplayOtbmVersion(det.otbm_version),
      orig.header.version.client_version_major,
      orig.header.version.client_version_minor,
      det.compress_gzip ? " GZIP" : "",
      det.spawn_mode == SpawnStorageMode::SplitMonsterNpc ? "Split" : "Unified",
      det.zone_system_id, orig.load_ms, scan.stats.scan_time_ms,
      scan.error_count, scan.warning_count, scan.info_count, save_ms,
      reloaded.load_ms, rt_snap.otbm_tiles, rt_snap.total_items, rt_snap.houses,
      save_res.omitted_zero_tile_houses, rt_snap.towns, rt_snap.waypoints,
      rt_snap.zone_defs, rt_snap.zone_tiles, orig_snap.spawns, rt_snap.spawns,
      rt_snap.creatures, rt_snap.monsters, rt_snap.npcs, rt_snap.monster_groups,
      save_res.diagnostics.omitted_incompatible_item_attrs,
      save_res.diagnostics.oversized_strings,
      save_res.diagnostics.emitted_empty_waypoints);

  if (!rule_counts.empty()) {
    std::cout << "  Parity scan breakdown:";
    for (const auto &[rid, cnt] : rule_counts) {
      std::cout << " " << parityRuleCode(rid) << "(" << parityRuleLabel(rid)
                << ")=" << cnt;
    }
    std::cout << "\n";
    size_t shown = 0;
    for (const auto &iss : scan.issues) {
      if (iss.severity == ParitySeverity::Error && shown < 5u) {
        std::cout << "    [ERR] " << parityRuleCode(iss.rule) << ": "
                  << iss.message << "\n";
        ++shown;
      }
    }
  }
}

inline void runIfEnvSet() {
  const auto env_dir = readEnvVar("TME_REAL_SERVER_DIR");
  if (!env_dir.has_value()) {
    std::cout << "[SKIP] Real-server empirical verification "
                 "(set TME_REAL_SERVER_DIR to run)\n";
    return;
  }

  const fs::path root_dir = Utils::toUtf8Path(*env_dir);
  requireReal(fs::exists(root_dir),
              "TME_REAL_SERVER_DIR does not exist: " + *env_dir);

  const auto codecs = ZoneCodecRegistry::createDefault();
  constexpr std::array kSpecs = std::to_array<RealServerSpec>({
      {"TFS-1.2-8.0", "forgottenserver-master", ItemDataSource::OTB, 800, 2, 7,
       "data/items/items.otb", "data/items/items.xml", "data/world/test.otbm",
       ServerFamily::Tfs, FluidMapping::Tfs, false, SpawnStorageMode::Unified, ""},
      {"TFS-1.5-8.0", "TFS-1.5-Downgrades-8.0", ItemDataSource::OTB, 800, 2, 7,
       "data/items/items.otb", "data/items/items.xml", "data/world/world.otbm",
       ServerFamily::Tfs, FluidMapping::Tfs, false, SpawnStorageMode::Unified, ""},
      {"TFS-1.5-8.60", "TFS-1.5-Downgrades-8.60", ItemDataSource::OTB, 860, 3, 20,
       "data/items/items.otb", "data/items/items.xml", "data/world/forgotten.otbm",
       ServerFamily::Tfs, FluidMapping::Tfs, false, SpawnStorageMode::Unified, ""},
      {"TFS-1.5+-8.60", "forgottenserver-downgrade-main", ItemDataSource::OTB, 860, 3, 20,
       "data/items/items.otb", "data/items/items.xml", "data/world/forgotten.otbm",
       ServerFamily::Tfs, FluidMapping::Tfs, false, SpawnStorageMode::Unified, ""},
      {"TFS-1.8-8.60", "forgottenserver-downgrade-1.8-8.60-main", ItemDataSource::OTB, 860, 3, 20,
       "data/items/items.otb", "data/items/items.xml", "data/world/world.otbm",
       ServerFamily::Tfs, FluidMapping::Tfs, false, SpawnStorageMode::Unified, ""},
      {"TFS-1.2-10.98", "forgottenserver-1.2", ItemDataSource::OTB, 1098, 3, 57,
       "data/items/items.otb", "data/items/items.xml", "data/world/forgotten.otbm",
       ServerFamily::Tfs, FluidMapping::Tfs, false, SpawnStorageMode::Unified, ""},
      {"TFS-1.4-10.98", "forgottenserver-1.4", ItemDataSource::OTB, 1098, 3, 57,
       "data/items/items.otb", "data/items/items.xml", "data/world/forgotten.otbm",
       ServerFamily::Tfs, FluidMapping::Tfs, false, SpawnStorageMode::Unified, ""},
      {"TFS-ZONES", "TFS-ZONES-main", ItemDataSource::OTB, 1098, 3, 57,
       "data/items/items.otb", "data/items/items.xml", "data/world/forgotten.otbm",
       ServerFamily::Tfs, FluidMapping::Tfs, false, SpawnStorageMode::Unified, ""},
      {"Canary-15.25", "canary-main", ItemDataSource::Protobuf, 1525, 4, 4,
       "data/items/appearances.dat", "data/items/items.xml", "data-canary/world/canary.otbm",
       ServerFamily::Canary, FluidMapping::Canary, false, SpawnStorageMode::SplitMonsterNpc, "canary"},
      {"Crystal-15.30", "crystalserver-main", ItemDataSource::Protobuf, 1530, 4, 4,
       "data/items/appearances.dat", "data/items/items.xml", "data-global/world/world.otbm",
       ServerFamily::Canary, FluidMapping::Canary, true, SpawnStorageMode::SplitMonsterNpc, "canary"},
  });

  std::cout << "Running empirical real-server verification against: " << *env_dir
            << "\n";
  for (const auto &spec : kSpecs) {
    verifySingleRealServer(root_dir, spec, codecs);
  }
  std::cout << "[PASS] All " << kSpecs.size() << " real servers verified end-to-end!\n";
}

} // namespace RealServerSmokeCases
