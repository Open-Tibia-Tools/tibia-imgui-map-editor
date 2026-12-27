#include "OtbmFastReader.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "IO/Compression/GzipCodec.h"
#include "IO/Otbm/OtbmFastMetaParser.h"
#include "IO/Otbm/OtbmFastOpaqueParser.h"
#include "IO/SidecarPathUtils.h"
#include <algorithm>
#include <cstdio>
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
  if (fsize < 4) {
    error = "File too small to be a valid OTBM map";
    return false;
  }
#ifdef _WIN32
  FILE *f = nullptr;
  if (_wfopen_s(&f, path.c_str(), L"rb") != 0)
    f = nullptr;
#else
  FILE *f = std::fopen(path.c_str(), "rb");
#endif
  if (!f) {
    error = "Failed to open file: " + fromUtf8Path(path);
    return false;
  }
  out.resize(static_cast<size_t>(fsize));
  const size_t got = std::fread(out.data(), 1, out.size(), f);
  std::fclose(f);
  if (got != out.size()) {
    error = "Failed to read complete OTBM file";
    return false;
  }
  return true;
}

uint8_t peekFirstUnescapedByte(const uint8_t *cur, const uint8_t *end) {
  if (cur >= end)
    return 0;
  if (*cur == kNodeEscape && cur + 1 < end) {
    return cur[1];
  }
  return *cur;
}

Domain::EffectiveFormatRules inferHeaderReadRules(
    uint32_t raw_version, uint32_t otb_major, uint32_t otb_minor,
    bool is_compressed, const OtbmVersionInfo &version_info) noexcept {
  Domain::MapFormatProfile profile;
  profile.otbm_version = Domain::otbmVersionFromRaw(raw_version);
  profile.compress_gzip = is_compressed;
  const bool header_canary =
      is_compressed || raw_version == static_cast<uint32_t>(OtbmVersion::V5) ||
      raw_version == static_cast<uint32_t>(OtbmVersion::V6) ||
      version_info.has_ext_spawn_npc_file || version_info.has_ext_zone_file ||
      (otb_major == 4u && otb_minor == 4u) ||
      (otb_major == 0u && otb_minor == 0u);
  profile.server_family =
      header_canary ? Domain::ServerFamily::Canary : Domain::ServerFamily::Tfs;
  profile.use_attribute_map =
      header_canary &&
      (raw_version == static_cast<uint32_t>(OtbmVersion::V6) || !is_compressed);
  return Domain::resolveFormatRules(profile, nullptr, otb_major, otb_minor);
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
  const Domain::ItemDefinitionStore *client_data = options.client_data;
  const OtbmProgressCallback &progress = options.progress;
  const std::unique_ptr<ZoneCodecRegistry> owned_default_codecs =
      options.zone_codecs ? nullptr
                          : std::make_unique<ZoneCodecRegistry>(
                                ZoneCodecRegistry::createDefault());
  const ZoneCodecRegistry *effective_codecs =
      options.zone_codecs ? options.zone_codecs : owned_default_codecs.get();
  OtbmReadResult result;
  result.map = std::make_unique<Domain::ChunkedMap>();
  Domain::ChunkedMap &map = *result.map;

  if (progress)
    progress(0, "Opening OTBM file...");

  std::vector<uint8_t> raw_bytes;
  if (GzipCodec::isGzipFile(path)) {
    result.is_compressed = true;
    result.version.is_compressed = true;
    if (progress)
      progress(2, "Decompressing GZIP OTBM...");
    std::string gz_err;
    if (!GzipCodec::decompressFile(path, raw_bytes, gz_err)) {
      return failRead(result, gz_err);
    }
  } else {
    std::string io_err;
    if (!readFileToVector(path, raw_bytes, io_err)) {
      return failRead(result, io_err);
    }
  }

  if (raw_bytes.size() < 6) {
    return failRead(result, "File too small to be a valid OTBM map");
  }

  const uint8_t *data = raw_bytes.data();
  const bool is_wildcard =
      (data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 0);
  const bool is_otbm =
      (data[0] == 'O' && data[1] == 'T' && data[2] == 'B' && data[3] == 'M');
  if (!is_wildcard && !is_otbm) {
    return failRead(result, "Invalid OTBM file magic identifier");
  }

  const uint8_t *cur = data + 4;
  const uint8_t *end = data + raw_bytes.size();
  std::vector<uint8_t> scratch;
  scratch.reserve(512);

  if (cur >= end || *cur != kNodeStart) {
    return failRead(result, "Failed to read root node");
  }
  ++cur;

  if (progress)
    progress(5, "Parsing header...");

  FastPayload root = OtbmFastDetail::readNodePayload(cur, end, scratch);
  uint8_t root_type = 0;
  uint32_t raw_version = 0;
  uint16_t width = 0, height = 0;
  uint32_t otb_major = 0, otb_minor = 0;
  if (!root.readU8(root_type) || !isOtbmRootNodeType(root_type) ||
      !root.readU32(raw_version) || !root.readU16(width) ||
      !root.readU16(height) || !root.readU32(otb_major) ||
      !root.readU32(otb_minor)) {
    return failRead(result, "Failed to parse OTBM root header");
  }

  // P0-04: Preserve raw_version = 5 as OtbmVersion::V6 without flattening to V5.
  const uint32_t version = raw_version;
  result.version.raw_version = raw_version;
  result.version.otbm_version = version;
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

  // P1-07: Populate ChunkedMap::MapVersion directly during read().
  Domain::ChunkedMap::MapVersion map_version;
  map_version.otbm_version = version;
  map_version.items_major_version = otb_major;
  map_version.items_minor_version = otb_minor;
  map_version.client_version = 0u;
  map.setVersion(map_version);

  if (cur >= end || *cur != kNodeStart) {
    return failRead(result, "No map data node found");
  }
  ++cur;

  FastPayload map_data = OtbmFastDetail::readNodePayload(cur, end, scratch);
  uint8_t md_type = 0;
  if (!map_data.readU8(md_type) ||
      md_type != static_cast<uint8_t>(OtbmNode::MapData)) {
    return failRead(result, "Expected MapData node");
  }

  if (!OtbmFastDetail::parseMapDataAttributes(map_data, version, map, result)) {
    return failRead(result, result.error);
  }

  const bool explicit_rules = options.rules.has_value();
  const Domain::EffectiveFormatRules effective_rules =
      explicit_rules
          ? *options.rules
          : inferHeaderReadRules(raw_version, otb_major, otb_minor,
                                 result.is_compressed, result.version);

  if (progress)
    progress(12, "Indexing tile areas...");

  struct AreaSlice {
    const uint8_t *start;
    const uint8_t *end;
  };
  std::vector<AreaSlice> areas;
  areas.reserve(2048);
  std::unordered_set<std::string> seen_waypoints;

  while (cur < end && *cur == kNodeStart) {
    const uint8_t *node_start = cur;
    ++cur;
    const uint8_t child_type = peekFirstUnescapedByte(cur, end);
    if (child_type == static_cast<uint8_t>(OtbmNode::TileArea)) {
      if (!OtbmFastDetail::skipRestOfNode(cur, end)) {
        return failRead(result, "Truncated TileArea node");
      }
      areas.push_back(AreaSlice{node_start, cur});
    } else if (child_type == static_cast<uint8_t>(OtbmNode::Towns)) {
      (void)OtbmFastDetail::readNodePayload(cur, end, scratch);
      std::string err;
      if (!OtbmFastDetail::parseTownsNode(cur, end, map, result, scratch,
                                          err)) {
        return failRead(result, err);
      }
    } else if (child_type == static_cast<uint8_t>(OtbmNode::Waypoints)) {
      (void)OtbmFastDetail::readNodePayload(cur, end, scratch);
      std::string err;
      if (!OtbmFastDetail::parseWaypointsNode(cur, end, map, result, scratch,
                                              seen_waypoints, err)) {
        return failRead(result, err);
      }
    } else {
      if (!OtbmFastDetail::skipRestOfNode(cur, end)) {
        return failRead(result, "Truncated unknown MapData child node");
      }
    }
  }

  if (cur >= end || *cur != kNodeEnd) {
    return failRead(
        result,
        "Missing closing byte (0xFF) or unexpected stray byte in MapData node");
  }
  ++cur;

  if (cur >= end || *cur != kNodeEnd) {
    return failRead(
        result,
        "Missing closing byte (0xFF) or unexpected stray byte in root node");
  }
  ++cur;

  if (progress)
    progress(20, "Loading tiles...");

  const OtbmVersion otbm_ver = Domain::otbmVersionFromRaw(version);
  const size_t hw = std::max<size_t>(1u, std::thread::hardware_concurrency());
  const size_t num_workers =
      (areas.size() >= 16u) ? std::min<size_t>(std::clamp<size_t>(hw, 2u, 12u),
                                               areas.size() / 4u)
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

  std::vector<OtbmWorkerBatch> batches(num_workers);
  auto workerFn = [&](size_t worker_id) {
    auto &batch = batches[worker_id];
    const auto [begin_idx, stop_idx] = ranges[worker_id];
    if (begin_idx >= stop_idx)
      return;
    batch.scratch.reserve(512);
    for (size_t i = begin_idx; i < stop_idx; ++i) {
      if (!OtbmFastDetail::parseTileAreaSlice(
              areas[i].start, areas[i].end, otbm_ver, client_data,
              effective_codecs, effective_rules, explicit_rules, batch)) {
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

  if (progress)
    progress(85, "Assembling map chunks...");

  const bool last_duplicate_tile_wins = Domain::hasFlag(
      effective_rules.stack_quirks,
      Domain::StackOrderQuirks::LastDuplicateTileWins);

  OtbmFastDetail::MergedZoneEntries merged_zones;
  for (auto &batch : batches) {
    if (batch.saw_attribute_map) {
      result.saw_attribute_map = true;
    }
    OtbmFastDetail::mergeBatchIntoMap(batch, map, result, merged_zones,
                                      last_duplicate_tile_wins);
  }

  result.saw_canary_tile_zones = merged_zones.saw_canary;
  result.saw_tfs_tile_zones = merged_zones.saw_tfs;
  std::unordered_set<std::string> custom_systems;
  for (const auto &node : merged_zones.custom_nodes) {
    if (custom_systems.insert(node.system_id).second) {
      result.seen_custom_zone_systems.push_back(node.system_id);
    }
  }

  if (merged_zones.saw_canary) {
    auto store = std::make_unique<Domain::CanaryZoneStore>();
    for (const auto &entry : merged_zones.canary_tiles) {
      for (uint16_t zid : entry.ids) {
        store->addZoneId(entry.pos, zid);
      }
    }
    map.setZoneStore(std::move(store));
    if (merged_zones.saw_tfs) {
      OtbmFastDetail::appendOtbmWarning(
          result.warnings,
          "Map contains both Canary TileZone and TFS 0x0040 zones; prioritizing Canary");
    }
  } else if (merged_zones.saw_tfs) {
    auto store = std::make_unique<Domain::TfsZoneStore>();
    for (const auto &entry : merged_zones.tfs_tiles) {
      for (uint16_t zid : entry.ids) {
        store->addZoneId(entry.pos, zid);
      }
    }
    map.setZoneStore(std::move(store));
  } else if (!merged_zones.custom_nodes.empty() && effective_codecs) {
    const std::string &chosen_id = result.seen_custom_zone_systems.front();
    if (const auto *codec = effective_codecs->find(chosen_id)) {
      if (auto store = codec->createEmptyStore()) {
        for (const auto &node : merged_zones.custom_nodes) {
          if (node.system_id != chosen_id)
            continue;
          std::string zerr;
          (void)codec->readOtbmTileExtension(node.node_type, node.payload,
                                             node.pos, *store, result.warnings,
                                             zerr);
        }
        map.setZoneStore(std::move(store));
      }
    }
  }

  Domain::MapFormatProfile profile = map.getFormatProfile();
  profile.otbm_version = Domain::otbmVersionFromRaw(version);
  profile.compress_gzip = result.is_compressed;
  if (explicit_rules) {
    profile.server_family = effective_rules.server_family;
    profile.use_attribute_map =
        effective_rules.allowsItemAttr(Domain::ItemAttrMask::AttributeMap);
    profile.fluid_mapping = effective_rules.fluid_mapping;
  } else {
    const bool has_canary_evidence =
        result.is_compressed || result.saw_attribute_map ||
        result.saw_canary_tile_zones ||
        raw_version == static_cast<uint32_t>(OtbmVersion::V5) ||
        raw_version == static_cast<uint32_t>(OtbmVersion::V6) ||
        result.version.has_ext_spawn_npc_file ||
        result.version.has_ext_zone_file ||
        (otb_major == 4u && otb_minor == 4u) ||
        (otb_major == 0u && otb_minor == 0u);
    if (has_canary_evidence && !result.saw_tfs_tile_zones) {
      profile.server_family = Domain::ServerFamily::Canary;
      profile.use_attribute_map =
          result.saw_attribute_map ||
          raw_version == static_cast<uint32_t>(OtbmVersion::V6) ||
          (!result.is_compressed &&
           (raw_version == static_cast<uint32_t>(OtbmVersion::V5) ||
            result.saw_canary_tile_zones));
      profile.fluid_mapping = Domain::FluidMapping::Canary;
    } else {
      profile.server_family = Domain::ServerFamily::Tfs;
      profile.use_attribute_map = false;
      profile.fluid_mapping = Domain::FluidMapping::Tfs;
    }
  }
  if (result.version.has_ext_spawn_npc_file) {
    profile.spawn_mode = Domain::SpawnStorageMode::SplitMonsterNpc;
    profile.spawn_codec_id = std::string(Domain::SpawnCodecs::kCanarySplit);
  }
  map.setFormatProfile(profile);
  // Restore exact raw otbm_version + items major/minor in MapVersion (P1-07)
  map.setVersion(map_version);

  result.success = true;
  if (progress)
    progress(100, "Map loading complete");

  spdlog::info(
      "OTBM fast-loaded ({} threads): {} tiles, {} items, {} towns, {} waypoints, {} warnings",
      num_workers, result.tile_count, result.item_count, result.town_count,
      result.waypoint_count, result.warnings.size());
  return result;
}

} // namespace MapEditor::IO
