#include "OtbmFastReader.h"
#include "Domain/FormatRules.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "IO/Otbm/OtbmFastMetaParser.h"
#include "IO/Otbm/OtbmFastOpaqueParser.h"
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>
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

OtbmReadResult failRead(OtbmReadResult &result, std::string error,
                        bool cancelled = false) {
  result.success = false;
  result.cancelled = cancelled;
  result.error = std::move(error);
  result.map.reset();
  return std::move(result);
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

bool indexMapDataChildren(const uint8_t *stream_begin, const uint8_t *&cur,
                          const uint8_t *end, std::vector<uint8_t> &scratch,
                          Domain::ChunkedMap &map, OtbmReadResult &result,
                          std::vector<AreaSlice> &areas, std::string &error,
                          const OtbmProgressCallback &progress,
                          const std::function<bool()> &is_cancelled,
                          bool &out_cancelled) {
  areas.reserve(2048);
  std::unordered_set<std::string> seen_waypoints;
  size_t visited = 0u;
  int last_reported_pct = 12;
  const size_t total_bytes =
      (end > stream_begin) ? static_cast<size_t>(end - stream_begin) : 0u;

  while (cur < end && *cur == kNodeStart) {
    if ((visited++ & 0xFFu) == 0u) {
      if (is_cancelled && is_cancelled()) {
        out_cancelled = true;
        error = "Map loading cancelled";
        return false;
      }
      if (progress && total_bytes > 0u && cur >= stream_begin) {
        const size_t done_bytes = static_cast<size_t>(cur - stream_begin);
        const int pct = std::min(
            20, 12 + static_cast<int>((8.0 * static_cast<double>(done_bytes)) /
                                      static_cast<double>(total_bytes)));
        if (pct > last_reported_pct) {
          last_reported_pct = pct;
          progress(pct, "Indexing tile areas...");
        }
      }
    }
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
    const OtbmProgressCallback &progress,
    const std::function<bool()> &is_cancelled,
    std::atomic<uint32_t> &shared_next_epoch,
    std::vector<OtbmWorkerBatch> &batches, bool &out_cancelled) {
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
  for (auto &batch : batches) {
    batch.shared_epoch_counter = &shared_next_epoch;
  }
  std::atomic<bool> cancel_flag{false};
  std::atomic<size_t> areas_completed{0u};
  std::atomic<int> last_reported_pct{20};
  std::mutex progress_mutex;
  const size_t total_areas = areas.size();

  auto workerFn = [&](size_t worker_id) {
    auto &batch = batches[worker_id];
    const auto [begin_idx, stop_idx] = ranges[worker_id];
    if (begin_idx >= stop_idx) {
      return;
    }
    batch.scratch.reserve(512);
    for (size_t i = begin_idx; i < stop_idx; ++i) {
      if (cancel_flag.load(std::memory_order_relaxed)) {
        return;
      }
      if (((i - begin_idx) & 0xFu) == 0u && is_cancelled && is_cancelled()) {
        cancel_flag.store(true, std::memory_order_relaxed);
        return;
      }
      if (!OtbmFastDetail::parseTileAreaSlice(
              areas[i].start, areas[i].end, otbm_ver, client_data,
              &effective_codecs, effective_rules, batch)) {
        batch.failed = true;
        if (batch.error.empty()) {
          batch.error = "Failed to parse OTBM_TILE_AREA slice";
        }
        cancel_flag.store(true, std::memory_order_relaxed);
        return;
      }
      const size_t done =
          areas_completed.fetch_add(1u, std::memory_order_relaxed) + 1u;
      if (progress && total_areas > 0u) {
        const int pct = std::min(
            85, 20 + static_cast<int>((65.0 * static_cast<double>(done)) /
                                      static_cast<double>(total_areas)));
        if (pct > last_reported_pct.load(std::memory_order_relaxed)) {
          std::lock_guard<std::mutex> lock(progress_mutex);
          if (pct > last_reported_pct.load(std::memory_order_relaxed)) {
            last_reported_pct.store(pct, std::memory_order_relaxed);
            progress(pct, "Loading tiles...");
          }
        }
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
  out_cancelled =
      cancel_flag.load(std::memory_order_relaxed) &&
      (is_cancelled && is_cancelled());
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
  bool is_compressed = false;
  if (!OtbmFastDetail::loadRawOtbmBytes(path, raw_bytes, is_compressed, err,
                                        progress, options.is_cancelled)) {
    const bool cancelled = options.is_cancelled && options.is_cancelled();
    return failRead(result, cancelled ? "Map loading cancelled" : std::move(err),
                    cancelled);
  }
  if (options.is_cancelled && options.is_cancelled()) {
    return failRead(result, "Map loading cancelled", true);
  }
  result.is_compressed = is_compressed;
  result.version.is_compressed = is_compressed;

  const uint8_t *cur = raw_bytes.data() + 4;
  const uint8_t *end = raw_bytes.data() + raw_bytes.size();
  std::vector<uint8_t> scratch;
  scratch.reserve(512);

  OtbmFastDetail::OtbmHeaderParseOut header_out{
      result.version,  result.spawn_file,   result.monster_file,
      result.npc_file, result.house_file,   result.zone_file,
      result.warnings, result.error,
  };
  if (!OtbmFastDetail::parseOtbmHeaderAndMapData(
          cur, end, scratch, header_out, &map, nullptr, progress)) {
    return failRead(result, std::move(result.error));
  }
  const Domain::ChunkedMap::MapVersion map_version = map.getVersion();

  const Domain::EffectiveFormatRules effective_rules =
      OtbmFastDetail::resolveInputFormatRules(buildHeaderFacts(result),
                                              options.rules);

  if (progress) {
    progress(12, "Indexing tile areas...");
  }

  std::vector<AreaSlice> areas;
  bool cancelled = false;
  if (!indexMapDataChildren(cur, cur, end, scratch, map, result, areas, err,
                            progress, options.is_cancelled, cancelled)) {
    return failRead(result, std::move(err), cancelled);
  }

  if (progress) {
    progress(20, "Loading tiles...");
  }

  std::atomic<uint32_t> shared_next_epoch{1u};
  std::vector<OtbmWorkerBatch> batches;
  const size_t num_workers = parseTileAreasInParallel(
      areas, Domain::otbmVersionFromRaw(result.version.raw_version),
      options.client_data, effective_codecs, effective_rules, progress,
      options.is_cancelled, shared_next_epoch, batches, cancelled);
  map.advanceTileEpochFloor(
      shared_next_epoch.load(std::memory_order_relaxed));

  areas.clear();
  areas.shrink_to_fit();
  raw_bytes.clear();
  raw_bytes.shrink_to_fit();

  if (cancelled || (options.is_cancelled && options.is_cancelled())) {
    return failRead(result, "Map loading cancelled", true);
  }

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
  for (size_t b = 0; b < batches.size(); ++b) {
    if (options.is_cancelled && options.is_cancelled()) {
      return failRead(result, "Map loading cancelled", true);
    }
    OtbmFastDetail::mergeBatchIntoMap(batches[b], map, result, merged_zones,
                                      last_duplicate_tile_wins);
    if (progress) {
      const int pct =
          85 + static_cast<int>((14u * (b + 1u)) / batches.size());
      progress(std::min(99, pct), "Assembling map chunks...");
    }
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
