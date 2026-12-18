#include "OtbmFastReader.h"
#include "IO/Compression/GzipCodec.h"
#include <algorithm>
#include <cstdio>
#include <spdlog/spdlog.h>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_set>

namespace MapEditor::IO {
namespace {

constexpr uint8_t kNodeStart = 0xFE;
constexpr uint8_t kNodeEnd = 0xFF;
constexpr uint8_t kNodeEscape = 0xFD;

bool isSafeSidecarPath(const std::string &path_str) {
  if (path_str.empty() || path_str.find("..") != std::string::npos) {
    return false;
  }
  const std::filesystem::path p(std::u8string_view(
      reinterpret_cast<const char8_t *>(path_str.data()), path_str.size()));
  return !p.is_absolute() && !p.has_root_directory();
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
  if (_wfopen_s(&f, path.c_str(), L"rb") != 0) f = nullptr;
#else
  FILE *f = std::fopen(path.c_str(), "rb");
#endif
  if (!f) {
    error = "Failed to open file: " + path.string();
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

void parseTownsNode(const uint8_t *&cur, const uint8_t *end,
                    Domain::ChunkedMap &map, OtbmReadResult &result,
                    std::vector<uint8_t> &scratch) {
  while (cur < end && *cur == kNodeStart) {
    ++cur;
    FastPayload tp = OtbmFastDetail::readNodePayload(cur, end, scratch);
    uint8_t type = 0;
    uint32_t town_id = 0;
    std::string name;
    uint16_t x = 0, y = 0;
    uint8_t z = 0;
    if (tp.readU8(type) && type == static_cast<uint8_t>(OtbmNode::Town) &&
        tp.readU32(town_id) && map.getTown(town_id) == nullptr &&
        tp.readString(name) && tp.readU16(x) && tp.readU16(y) && tp.readU8(z)) {
      if (x != 0 || y != 0) {
        map.addTown(town_id, name, Domain::Position(x, y, z));
        result.town_count++;
      }
    }
    if (!OtbmFastDetail::skipRestOfNode(cur, end))
      return;
  }
}

void parseWaypointsNode(const uint8_t *&cur, const uint8_t *end,
                        Domain::ChunkedMap &map, OtbmReadResult &result,
                        std::vector<uint8_t> &scratch) {
  std::unordered_set<std::string> seen;
  while (cur < end && *cur == kNodeStart) {
    ++cur;
    FastPayload wp = OtbmFastDetail::readNodePayload(cur, end, scratch);
    uint8_t type = 0;
    std::string name;
    uint16_t x = 0, y = 0;
    uint8_t z = 0;
    if (wp.readU8(type) && type == static_cast<uint8_t>(OtbmNode::Waypoint) &&
        wp.readString(name) && wp.readU16(x) && wp.readU16(y) && wp.readU8(z)) {
      if ((x != 0 || y != 0) && seen.insert(name).second) {
        map.addWaypoint(name, Domain::Position(x, y, z));
        result.waypoint_count++;
      }
    }
    if (!OtbmFastDetail::skipRestOfNode(cur, end))
      return;
  }
}

} // namespace

OtbmReadResult OtbmFastReader::read(
    const std::filesystem::path &path,
    const Domain::ItemDefinitionStore *client_data,
    OtbmProgressCallback progress) {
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
      result.error = gz_err;
      result.map.reset();
      return result;
    }
  } else {
    std::string io_err;
    if (!readFileToVector(path, raw_bytes, io_err)) {
      result.error = io_err;
      result.map.reset();
      return result;
    }
  }

  if (raw_bytes.size() < 6) {
    result.error = "File too small to be a valid OTBM map";
    result.map.reset();
    return result;
  }

  // Validate 4-byte magic identifier ("OTBM" or wildcard "\0\0\0\0")
  const uint8_t *data = raw_bytes.data();
  const bool is_wildcard =
      (data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 0);
  const bool is_otbm =
      (data[0] == 'O' && data[1] == 'T' && data[2] == 'B' && data[3] == 'M');
  if (!is_wildcard && !is_otbm) {
    result.error = "Invalid OTBM file magic identifier";
    result.map.reset();
    return result;
  }

  const uint8_t *cur = data + 4;
  const uint8_t *end = data + raw_bytes.size();
  std::vector<uint8_t> scratch;
  scratch.reserve(512);

  if (cur >= end || *cur != kNodeStart) {
    result.error = "Failed to read root node";
    result.map.reset();
    return result;
  }
  ++cur;

  if (progress)
    progress(5, "Parsing header...");

  // 1. Root header node
  FastPayload root = OtbmFastDetail::readNodePayload(cur, end, scratch);
  uint8_t root_type = 0;
  uint32_t raw_version = 0;
  uint16_t width = 0, height = 0;
  uint32_t otb_major = 0, otb_minor = 0;
  if (!root.readU8(root_type) ||
      root_type != static_cast<uint8_t>(OtbmNode::RootHeader) ||
      !root.readU32(raw_version) || !root.readU16(width) ||
      !root.readU16(height) || !root.readU32(otb_major) ||
      !root.readU32(otb_minor)) {
    result.error = "Failed to parse OTBM root header";
    result.map.reset();
    return result;
  }

  const uint32_t version =
      (raw_version == 4 || raw_version == 5)
          ? static_cast<uint32_t>(OtbmVersion::V5)
          : raw_version;
  result.version.raw_version = raw_version;
  result.version.otbm_version = version;
  result.version.width = width;
  result.version.height = height;
  result.version.client_version_major = otb_major;
  result.version.client_version_minor = otb_minor;
  result.version.client_version = otb_minor;
  map.setSize(width, height);

  if (cur >= end || *cur != kNodeStart) {
    result.error = "No map data node found";
    result.map.reset();
    return result;
  }
  ++cur;

  // 2. MapData node & attributes
  FastPayload map_data = OtbmFastDetail::readNodePayload(cur, end, scratch);
  uint8_t md_type = 0;
  if (!map_data.readU8(md_type) ||
      md_type != static_cast<uint8_t>(OtbmNode::MapData)) {
    result.error = "Expected MapData node";
    result.map.reset();
    return result;
  }

  uint8_t attr = 0;
  bool done_attrs = false;
  while (!done_attrs && map_data.readU8(attr)) {
    switch (attr) {
    case static_cast<uint8_t>(OtbmAttribute::Description): {
      std::string desc;
      if (map_data.readString(desc)) {
        map.setDescription(desc);
        result.version.description = desc;
      }
      break;
    }
    case static_cast<uint8_t>(OtbmAttribute::ExtSpawnFile): {
      std::string spawn;
      if (map_data.readString(spawn) && isSafeSidecarPath(spawn)) {
        map.setSpawnFile(spawn);
        result.spawn_file = spawn;
        result.version.spawn_file = spawn;
        if (version == static_cast<uint32_t>(OtbmVersion::V5)) {
          result.monster_file = spawn;
          result.version.monster_file = spawn;
        }
      }
      break;
    }
    case static_cast<uint8_t>(OtbmAttribute::ExtHouseFile): {
      std::string house;
      if (map_data.readString(house) && isSafeSidecarPath(house)) {
        map.setHouseFile(house);
        result.house_file = house;
        result.version.house_file = house;
      }
      break;
    }
    case static_cast<uint8_t>(OtbmAttribute::ExtSpawnNpcFile): {
      std::string npc;
      if (map_data.readString(npc) && isSafeSidecarPath(npc)) {
        map.setNpcFile(npc);
        result.npc_file = npc;
        result.version.npc_file = npc;
      }
      break;
    }
    case static_cast<uint8_t>(OtbmAttribute::ExtZoneFile): {
      std::string zone;
      if (map_data.readString(zone) && isSafeSidecarPath(zone)) {
        map.setZoneFile(zone);
        result.zone_file = zone;
        result.version.zone_file = zone;
      }
      break;
    }
    default:
      done_attrs = true;
      break;
    }
  }

  if (progress)
    progress(12, "Indexing tile areas...");

  // 3. Scan top-level MapData children to slice TileAreas for parallel decode
  struct AreaSlice {
    const uint8_t *start;
    const uint8_t *end;
  };
  std::vector<AreaSlice> areas;
  areas.reserve(2048);

  while (cur < end && *cur == kNodeStart) {
    const uint8_t *node_start = cur;
    ++cur;
    const uint8_t child_type = peekFirstUnescapedByte(cur, end);
    if (child_type == static_cast<uint8_t>(OtbmNode::TileArea)) {
      if (!OtbmFastDetail::skipRestOfNode(cur, end)) {
        result.error = "Truncated TileArea node";
        result.map.reset();
        return result;
      }
      areas.push_back(AreaSlice{node_start, cur});
    } else if (child_type == static_cast<uint8_t>(OtbmNode::Towns)) {
      (void)OtbmFastDetail::readNodePayload(cur, end, scratch);
      parseTownsNode(cur, end, map, result, scratch);
      if (!OtbmFastDetail::skipRestOfNode(cur, end))
        break;
    } else if (child_type == static_cast<uint8_t>(OtbmNode::Waypoints)) {
      (void)OtbmFastDetail::readNodePayload(cur, end, scratch);
      parseWaypointsNode(cur, end, map, result, scratch);
      if (!OtbmFastDetail::skipRestOfNode(cur, end))
        break;
    } else {
      if (!OtbmFastDetail::skipRestOfNode(cur, end))
        break;
    }
  }

  if (progress)
    progress(20, "Loading tiles...");

  // 4. Parse TileArea slices using byte-size-balanced contiguous ranges so
  // merging batches[0..num_workers-1] strictly preserves source-file order.
  const OtbmVersion otbm_ver = static_cast<OtbmVersion>(version);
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
      OtbmFastDetail::parseTileAreaSlice(areas[i].start, areas[i].end,
                                         otbm_ver, client_data, batch);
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

  // Release uncompressed OTBM buffer (~1.5 GB for v5 gzip maps) before merging
  areas.clear();
  areas.shrink_to_fit();
  raw_bytes.clear();
  raw_bytes.shrink_to_fit();

  if (progress)
    progress(85, "Assembling map chunks...");

  // 5. Merge worker chunks and house tile associations into ChunkedMap
  for (auto &batch : batches) {
    result.tile_count += batch.tile_count;
    result.item_count += batch.item_count;

    for (int16_t z = Domain::ChunkedMap::FLOOR_MIN;
         z <= Domain::ChunkedMap::FLOOR_MAX; ++z) {
      batch.floor_chunks[z].forEachMutable(
          [&](uint64_t key, std::unique_ptr<Domain::Chunk> &chunk) {
            if (!chunk)
              return;
            const int32_t cx = static_cast<int32_t>(static_cast<uint32_t>(key >> 32));
            const int32_t cy = static_cast<int32_t>(static_cast<uint32_t>(key & 0xFFFFFFFFu));
            map.insertOrMergeChunk(cx, cy, z, std::move(chunk));
          });
      batch.floor_chunks[z].clear();
    }

    for (const auto &[house_id, pos] : batch.house_tiles) {
      Domain::House *house = map.getHouse(house_id);
      if (!house) {
        auto h = std::make_unique<Domain::House>(house_id);
        house = h.get();
        map.addHouse(std::move(h));
      }
      house->tiles.push_back(pos);
    }
  }

  map.setCompressed(result.is_compressed);
  result.success = true;
  if (progress)
    progress(100, "Map loading complete");

  spdlog::info("OTBM fast-loaded ({} threads): {} tiles, {} items, {} towns, {} waypoints",
               num_workers, result.tile_count, result.item_count,
               result.town_count, result.waypoint_count);
  return result;
}

} // namespace MapEditor::IO
