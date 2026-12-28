#include "OtbmFastReader.h"
#include "Domain/FormatRules.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "IO/Compression/GzipCodec.h"
#include "IO/Otbm/OtbmFastMetaParser.h"
#include "IO/Otbm/OtbmFastOpaqueParser.h"
#include "IO/SidecarPathUtils.h"
#include <algorithm>
#include <cstdio>
#include <limits>
#include <memory>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <vector>

namespace MapEditor::IO {
namespace {

constexpr uint8_t kNodeStart = 0xFE;
constexpr uint8_t kNodeEnd = 0xFF;
constexpr uint8_t kNodeEscape = 0xFD;

struct AreaSlice {
  const uint8_t *start = nullptr;
  const uint8_t *end = nullptr;
};

struct FileCloser {
  void operator()(std::FILE *f) const noexcept {
    if (f) {
      std::fclose(f);
    }
  }
};
using ScopedFile = std::unique_ptr<std::FILE, FileCloser>;

OtbmReadResult failRead(OtbmReadResult &result, std::string error) {
  result.success = false;
  result.error = std::move(error);
  result.map.reset();
  return std::move(result);
}

bool readFileToVector(const std::filesystem::path &path,
                      std::vector<uint8_t> &out, std::string &error) {
  std::error_code ec;
  const uintmax_t fsize = std::filesystem::file_size(path, ec);
  if (ec) {
    error = "Failed to stat file: " + ec.message();
    return false;
  }
  if (fsize < 4u) {
    error = "File too small to be a valid OTBM map";
    return false;
  }
  if (fsize > static_cast<uintmax_t>(std::numeric_limits<size_t>::max()) ||
      static_cast<size_t>(fsize) > out.max_size()) {
    error = "OTBM file size exceeds addressable memory limit";
    return false;
  }

  std::FILE *raw_file = nullptr;
#ifdef _WIN32
  if (_wfopen_s(&raw_file, path.c_str(), L"rb") != 0) {
    raw_file = nullptr;
  }
#else
  raw_file = std::fopen(path.c_str(), "rb");
#endif
  ScopedFile file(raw_file);
  if (!file) {
    error = "Failed to open file: " + fromUtf8Path(path);
    return false;
  }

  out.resize(static_cast<size_t>(fsize));
  const size_t got = std::fread(out.data(), 1, out.size(), file.get());
  if (got != out.size()) {
    error = "Failed to read complete OTBM file";
    return false;
  }
  return true;
}

bool loadRawOtbmBytes(const std::filesystem::path &path, OtbmReadResult &result,
                      const OtbmProgressCallback &progress,
                      std::vector<uint8_t> &raw_bytes, std::string &error) {
  if (GzipCodec::isGzipFile(path)) {
    result.is_compressed = true;
    result.version.is_compressed = true;
    if (progress) {
      progress(2, "Decompressing GZIP OTBM...");
    }
    if (!GzipCodec::decompressFile(path, raw_bytes, error)) {
      return false;
    }
  } else if (!readFileToVector(path, raw_bytes, error)) {
    return false;
  }

  if (raw_bytes.size() < 6u) {
    error = "File too small to be a valid OTBM map";
    return false;
  }

  const uint8_t *data = raw_bytes.data();
  const bool is_wildcard =
      (data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 0);
  const bool is_otbm =
      (data[0] == 'O' && data[1] == 'T' && data[2] == 'B' && data[3] == 'M');
  if (!is_wildcard && !is_otbm) {
    error = "Invalid OTBM file magic identifier";
    return false;
  }
  return true;
}

uint8_t peekFirstUnescapedByte(const uint8_t *cur, const uint8_t *end) {
  if (cur >= end) {
    return 0;
  }
  if (*cur == kNodeEscape && cur + 1 < end) {
    return cur[1];
  }
  return *cur;
}

bool parseOtbmHeaderAndMapData(const uint8_t *&cur, const uint8_t *end,
                               std::vector<uint8_t> &scratch,
                               Domain::ChunkedMap &map, OtbmReadResult &result,
                               Domain::ChunkedMap::MapVersion &out_map_version,
                               const OtbmProgressCallback &progress,
                               std::string &error) {
  if (cur >= end || *cur != kNodeStart) {
    error = "Failed to read root node";
    return false;
  }
  ++cur;

  if (progress) {
    progress(5, "Parsing header...");
  }

  FastPayload root = OtbmFastDetail::readNodePayload(cur, end, scratch);
  uint8_t root_type = 0;
  uint32_t raw_version = 0;
  uint16_t width = 0, height = 0;
  uint32_t otb_major = 0, otb_minor = 0;
  if (!root.readU8(root_type) || !isOtbmRootNodeType(root_type) ||
      !root.readU32(raw_version) || !root.readU16(width) ||
      !root.readU16(height) || !root.readU32(otb_major) ||
      !root.readU32(otb_minor)) {
    error = "Failed to parse OTBM root header";
    return false;
  }

  result.version.raw_version = raw_version;
  result.version.otbm_version = raw_version;
  if (raw_version > Domain::kOtbmVersionMax) {
    OtbmFastDetail::appendOtbmWarning(
        result.warnings, "Unsupported OTBM version " +
                             std::to_string(raw_version) +
                             ", attempting to load anyway");
  }
  result.version.width = width;
  result.version.height = height;
  result.version.client_version_major = otb_major;
  result.version.client_version_minor = otb_minor;
  result.version.client_version = otb_minor;
  map.setSize(width, height);

  out_map_version.otbm_version = raw_version;
  out_map_version.items_major_version = otb_major;
  out_map_version.items_minor_version = otb_minor;
  out_map_version.client_version = 0u;
  map.setVersion(out_map_version);

  if (cur >= end || *cur != kNodeStart) {
    error = "No map data node found";
    return false;
  }
  ++cur;

  FastPayload map_data = OtbmFastDetail::readNodePayload(cur, end, scratch);
  uint8_t md_type = 0;
  if (!map_data.readU8(md_type) ||
      md_type != static_cast<uint8_t>(OtbmNode::MapData)) {
    error = "Expected MapData node";
    return false;
  }

  if (!OtbmFastDetail::parseMapDataAttributes(map_data, raw_version, map,
                                              result)) {
    error = result.error;
    return false;
  }
  return true;
}

bool indexMapDataChildren(const uint8_t *&cur, const uint8_t *end,
                          std::vector<uint8_t> &scratch,
                          Domain::ChunkedMap &map, OtbmReadResult &result,
                          std::vector<AreaSlice> &areas, std::string &error) {
  areas.reserve(2048);
  std::unordered_set<std::string> seen_waypoints;

  while (cur < end && *cur == kNodeStart) {
    const uint8_t *node_start = cur;
    ++cur;
    const uint8_t child_type = peekFirstUnescapedByte(cur, end);
    if (child_type == static_cast<uint8_t>(OtbmNode::TileArea)) {
      if (!OtbmFastDetail::skipRestOfNode(cur, end)) {
        error = "Truncated TileArea node";
        return false;
      }
      areas.push_back(AreaSlice{node_start, cur});
    } else if (child_type == static_cast<uint8_t>(OtbmNode::Towns)) {
      (void)OtbmFastDetail::readNodePayload(cur, end, scratch);
      if (!OtbmFastDetail::parseTownsNode(cur, end, map, result, scratch,
                                          error)) {
        return false;
      }
    } else if (child_type == static_cast<uint8_t>(OtbmNode::Waypoints)) {
      (void)OtbmFastDetail::readNodePayload(cur, end, scratch);
      if (!OtbmFastDetail::parseWaypointsNode(cur, end, map, result, scratch,
                                              seen_waypoints, error)) {
        return false;
      }
    } else {
      if (!OtbmFastDetail::skipRestOfNode(cur, end)) {
        error = "Truncated unknown MapData child node";
        return false;
      }
    }
  }

  if (cur >= end || *cur != kNodeEnd) {
    error =
        "Missing closing byte (0xFF) or unexpected stray byte in MapData node";
    return false;
  }
  ++cur;

  if (cur >= end || *cur != kNodeEnd) {
    error = "Missing closing byte (0xFF) or unexpected stray byte in root node";
    return false;
  }
  ++cur;
  return true;
}

size_t parseTileAreasInParallel(
    const std::vector<AreaSlice> &areas, OtbmVersion otbm_ver,
    const Domain::ItemDefinitionStore *client_data,
    const ZoneCodecRegistry &effective_codecs,
    const Domain::EffectiveFormatRules &effective_rules,
    std::vector<OtbmWorkerBatch> &batches) {
  const size_t hw = std::max<size_t>(1u, std::thread::hardware_concurrency());
  const size_t num_workers =
      (areas.size() >= 16u)
          ? std::min<size_t>(std::clamp<size_t>(hw, 2u, 12u), areas.size() / 4u)
          : 1u;

  struct WorkerRange {
    size_t begin = 0;
    size_t end = 0;
  };
  std::vector<WorkerRange> ranges(num_workers);
  if (num_workers == 1u) {
    ranges[0] = WorkerRange{0u, areas.size()};
  } else {
    uint64_t total_bytes = 0;
    for (const auto &a : areas) {
      total_bytes += static_cast<uint64_t>(a.end - a.start);
    }
    size_t cur_idx = 0;
    uint64_t accum_bytes = 0;
    for (size_t w = 0; w < num_workers; ++w) {
      ranges[w].begin = cur_idx;
      if (w + 1u == num_workers) {
        cur_idx = areas.size();
      } else {
        const uint64_t target =
            (total_bytes * static_cast<uint64_t>(w + 1u)) / num_workers;
        while (cur_idx < areas.size() && accum_bytes < target) {
          accum_bytes +=
              static_cast<uint64_t>(areas[cur_idx].end - areas[cur_idx].start);
          ++cur_idx;
        }
      }
      ranges[w].end = cur_idx;
    }
  }

  batches.resize(num_workers);
  auto workerFn = [&](size_t worker_id) {
    auto &batch = batches[worker_id];
    const auto [begin_idx, stop_idx] = ranges[worker_id];
    if (begin_idx >= stop_idx) {
      return;
    }
    batch.scratch.reserve(512);
    for (size_t i = begin_idx; i < stop_idx; ++i) {
      if (!OtbmFastDetail::parseTileAreaSlice(
              areas[i].start, areas[i].end, otbm_ver, client_data,
              &effective_codecs, effective_rules, batch)) {
        batch.failed = true;
        if (batch.error.empty()) {
          batch.error = "Failed to parse OTBM_TILE_AREA slice";
        }
        return;
      }
    }
  };

  if (num_workers == 1u) {
    workerFn(0);
  } else {
    std::vector<std::thread> threads;
    threads.reserve(num_workers - 1u);
    for (size_t w = 1; w < num_workers; ++w) {
      threads.emplace_back(workerFn, w);
    }
    workerFn(0);
    for (auto &t : threads) {
      t.join();
    }
  }
  return num_workers;
}

void hydrateZoneStores(const OtbmFastDetail::MergedZoneEntries &merged_zones,
                       const ZoneCodecRegistry &effective_codecs,
                       Domain::ChunkedMap &map, OtbmReadResult &result) {
  const bool saw_canary = !merged_zones.canary_tiles.empty();
  bool saw_tfs = false;
  std::unordered_set<std::string> custom_systems;

  for (const auto &[pos, entries] : merged_zones.flag_tiles) {
    (void)pos;
    for (const auto &entry : entries) {
      if (entry.system_id == Domain::ZoneSystems::kTfs) {
        saw_tfs = true;
      } else if (custom_systems.insert(entry.system_id).second) {
        result.seen_custom_zone_systems.push_back(entry.system_id);
      }
    }
  }
  for (const auto &[pos, nodes] : merged_zones.custom_nodes) {
    (void)pos;
    for (const auto &node : nodes) {
      if (custom_systems.insert(node.system_id).second) {
        result.seen_custom_zone_systems.push_back(node.system_id);
      }
    }
  }
  std::sort(result.seen_custom_zone_systems.begin(),
            result.seen_custom_zone_systems.end());

  result.saw_canary_tile_zones = saw_canary;
  result.saw_tfs_tile_zones = saw_tfs;

  if (saw_canary) {
    auto store = std::make_unique<Domain::CanaryZoneStore>();
    for (const auto &[pos, ids] : merged_zones.canary_tiles) {
      for (uint16_t zid : ids) {
        store->addZoneId(pos, zid);
      }
    }
    map.setZoneStore(std::move(store));
    if (saw_tfs) {
      OtbmFastDetail::appendOtbmWarning(
          result.warnings,
          "Map contains both Canary TileZone and TFS 0x0040 zones; prioritizing Canary");
    }
    return;
  }

  if (saw_tfs) {
    const auto *tfs_codec = effective_codecs.find(Domain::ZoneSystems::kTfs);
    std::unique_ptr<Domain::IZoneStore> store =
        tfs_codec ? tfs_codec->createEmptyStore()
                  : std::make_unique<Domain::TfsZoneStore>();
    for (const auto &[pos, entries] : merged_zones.flag_tiles) {
      for (const auto &entry : entries) {
        if (entry.system_id != Domain::ZoneSystems::kTfs) {
          continue;
        }
        if (tfs_codec) {
          tfs_codec->applyTileFlagZoneIds(pos, entry.ids, *store);
        } else {
          auto &tfs = static_cast<Domain::TfsZoneStore &>(*store);
          for (uint16_t zid : entry.ids) {
            tfs.addZoneId(pos, zid);
          }
        }
      }
    }
    map.setZoneStore(std::move(store));
    return;
  }

  if (!result.seen_custom_zone_systems.empty()) {
    const std::string &chosen_id = result.seen_custom_zone_systems.front();
    if (const auto *codec = effective_codecs.find(chosen_id)) {
      if (auto store = codec->createEmptyStore()) {
        for (const auto &[pos, nodes] : merged_zones.custom_nodes) {
          for (const auto &node : nodes) {
            if (node.system_id != chosen_id) {
              continue;
            }
            std::string zerr;
            (void)codec->readOtbmTileExtension(node.node_type, node.payload,
                                               pos, *store, result.warnings,
                                               zerr);
          }
        }
        for (const auto &[pos, entries] : merged_zones.flag_tiles) {
          for (const auto &entry : entries) {
            if (entry.system_id == chosen_id) {
              codec->applyTileFlagZoneIds(pos, entry.ids, *store);
            }
          }
        }
        map.setZoneStore(std::move(store));
      }
    }
  }
}

[[nodiscard]] Domain::OtbmHeaderFacts
buildHeaderFacts(const OtbmReadResult &result) noexcept {
  return Domain::OtbmHeaderFacts{
      .otbm_version = Domain::otbmVersionFromRaw(result.version.raw_version),
      .items_major = result.version.client_version_major,
      .items_minor = result.version.client_version_minor,
      .has_parsed_header = true,
      .is_compressed = result.is_compressed,
      .is_sec = false,
      .saw_canary_tile_zones = result.saw_canary_tile_zones,
      .saw_tfs_tile_zones = result.saw_tfs_tile_zones,
      .has_ext_spawn_npc_file = result.version.has_ext_spawn_npc_file,
      .has_ext_zone_file = result.version.has_ext_zone_file,
      .has_explicit_split_spawn = result.version.has_ext_spawn_npc_file,
  };
}

void finalizeFormatProfile(
    const OtbmReadOptions &options,
    const Domain::EffectiveFormatRules &effective_rules,
    const Domain::ChunkedMap::MapVersion &map_version, Domain::ChunkedMap &map,
    const OtbmReadResult &result) {
  Domain::MapFormatProfile profile = map.getFormatProfile();
  const std::string preserved_zone_id = profile.zone_system_id;

  if (options.rules.has_value()) {
    profile.otbm_version =
        Domain::otbmVersionFromRaw(result.version.raw_version);
    profile.compress_gzip = result.is_compressed;
    profile.server_family = effective_rules.server_family;
    profile.fluid_mapping = effective_rules.fluid_mapping;
    if (result.version.has_ext_spawn_npc_file) {
      profile.spawn_mode = Domain::SpawnStorageMode::SplitMonsterNpc;
      profile.spawn_codec_id = std::string(Domain::SpawnCodecs::kCanarySplit);
    }
  } else {
    profile = Domain::inferHeaderFormatProfile(buildHeaderFacts(result));
    if (!preserved_zone_id.empty()) {
      profile.zone_system_id = preserved_zone_id;
    }
  }

  map.setFormatProfile(profile);
  map.setVersion(map_version);
}

} // namespace

OtbmReadResult OtbmFastReader::read(
    const std::filesystem::path &path,
    const Domain::ItemDefinitionStore *client_data,
    OtbmProgressCallback progress,
    const ZoneCodecRegistry *zone_codecs) {
  OtbmReadOptions options;
  options.client_data = client_data;
  options.zone_codecs = zone_codecs;
  options.progress = std::move(progress);
  return read(path, options);
}

OtbmReadResult OtbmFastReader::read(const std::filesystem::path &path,
                                    const OtbmReadOptions &options) {
  const OtbmProgressCallback &progress = options.progress;
  std::optional<ZoneCodecRegistry> default_codecs;
  const ZoneCodecRegistry &effective_codecs =
      resolveZoneCodecRegistry(options.zone_codecs, default_codecs);

  OtbmReadResult result;
  result.map = std::make_unique<Domain::ChunkedMap>();
  Domain::ChunkedMap &map = *result.map;

  if (progress) {
    progress(0, "Opening OTBM file...");
  }

  std::vector<uint8_t> raw_bytes;
  std::string err;
  if (!loadRawOtbmBytes(path, result, progress, raw_bytes, err)) {
    return failRead(result, std::move(err));
  }

  const uint8_t *cur = raw_bytes.data() + 4;
  const uint8_t *end = raw_bytes.data() + raw_bytes.size();
  std::vector<uint8_t> scratch;
  scratch.reserve(512);

  Domain::ChunkedMap::MapVersion map_version;
  if (!parseOtbmHeaderAndMapData(cur, end, scratch, map, result, map_version,
                                 progress, err)) {
    return failRead(result, std::move(err));
  }

  Domain::EffectiveFormatRules effective_rules =
      options.rules.has_value()
          ? *options.rules
          : Domain::resolveFormatRules(
                Domain::inferHeaderFormatProfile(buildHeaderFacts(result)),
                nullptr, result.version.client_version_major,
                result.version.client_version_minor);
  // When caller did not specify rules and the header has no hard Canary wire
  // markers (GZIP, attr 23, attr 24), allow 0x0040 trailing zone IDs so
  // rules-free reads of V5 TFS-ZONES files remain lossless.
  if (!options.rules.has_value() && !result.is_compressed &&
      !result.version.has_ext_spawn_npc_file &&
      !result.version.has_ext_zone_file) {
    effective_rules.allow_tfs_zone_flag_0x0040 = true;
  }

  if (progress) {
    progress(12, "Indexing tile areas...");
  }

  std::vector<AreaSlice> areas;
  if (!indexMapDataChildren(cur, end, scratch, map, result, areas, err)) {
    return failRead(result, std::move(err));
  }

  if (progress) {
    progress(20, "Loading tiles...");
  }

  std::vector<OtbmWorkerBatch> batches;
  const size_t num_workers = parseTileAreasInParallel(
      areas, Domain::otbmVersionFromRaw(result.version.raw_version),
      options.client_data, effective_codecs, effective_rules, batches);

  areas.clear();
  areas.shrink_to_fit();
  raw_bytes.clear();
  raw_bytes.shrink_to_fit();

  for (const auto &batch : batches) {
    if (batch.failed) {
      OtbmFastDetail::mergeOtbmWarnings(result.warnings, batch.warnings);
      return failRead(result, batch.error);
    }
  }

  if (progress) {
    progress(85, "Assembling map chunks...");
  }

  const bool last_duplicate_tile_wins = Domain::hasFlag(
      effective_rules.stack_quirks,
      Domain::StackOrderQuirks::LastDuplicateTileWins);

  OtbmFastDetail::MergedZoneEntries merged_zones;
  for (auto &batch : batches) {
    OtbmFastDetail::mergeBatchIntoMap(batch, map, result, merged_zones,
                                      last_duplicate_tile_wins);
  }

  hydrateZoneStores(merged_zones, effective_codecs, map, result);
  finalizeFormatProfile(options, effective_rules, map_version, map, result);

  result.success = true;
  if (progress) {
    progress(100, "Map loading complete");
  }

  spdlog::info(
      "OTBM fast-loaded ({} threads): {} tiles, {} items, {} towns, {} waypoints, {} warnings",
      num_workers, result.tile_count, result.item_count, result.town_count,
      result.waypoint_count, result.warnings.size());
  return result;
}

} // namespace MapEditor::IO
