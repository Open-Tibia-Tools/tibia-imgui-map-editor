#include "OtbmFastMetaParser.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "IO/Compression/GzipCodec.h"
#include "IO/Otbm/OtbmFastOpaqueParser.h"
#include "IO/SidecarPathUtils.h"
#include "Utils/PathUtf8.h"
#include "Utils/AsciiStringUtils.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <format>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>

namespace MapEditor::IO::OtbmFastDetail {
namespace {

constexpr uint8_t kNodeStart = 0xFE;
constexpr uint8_t kNodeEnd = 0xFF;
constexpr uint8_t kMaxFloor =
    static_cast<uint8_t>(Domain::ChunkedMap::FLOOR_MAX);

struct FileCloser {
  void operator()(std::FILE *f) const noexcept {
    if (f) {
      std::fclose(f);
    }
  }
};
using ScopedFile = std::unique_ptr<std::FILE, FileCloser>;

bool readFileToVector(const std::filesystem::path &path,
                      std::vector<uint8_t> &out, std::string &error,
                      const OtbmProgressCallback &progress = nullptr,
                      const std::function<bool()> &is_cancelled = {}) {
  std::error_code ec;
  const uintmax_t fsize = std::filesystem::file_size(path, ec);
  if (ec) {
    error = "Failed to stat file: " + Utils::formatErrorCode(ec);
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
    error = "Failed to open file: " + Utils::fromUtf8Path(path);
    return false;
  }

  out.resize(static_cast<size_t>(fsize));
  constexpr size_t kReadChunkBytes = 4u * 1024u * 1024u;
  size_t total_read = 0u;
  int last_pct = -1;
  while (total_read < out.size()) {
    if (is_cancelled && is_cancelled()) {
      error = "Cancelled";
      out.clear();
      return false;
    }
    const size_t chunk = std::min(kReadChunkBytes, out.size() - total_read);
    const size_t got =
        std::fread(out.data() + total_read, 1, chunk, file.get());
    if (got == 0u) {
      error = "Failed to read complete OTBM file";
      out.clear();
      return false;
    }
    total_read += got;
    if (progress && !out.empty()) {
      const int pct = static_cast<int>(
          std::min<size_t>(10u, (total_read * 10u) / out.size()));
      if (pct > last_pct) {
        last_pct = pct;
        progress(pct, "Reading OTBM file...");
      }
    }
  }
  return true;
}

} // namespace

bool isValidOtbmMagicBytes(const uint8_t *data, size_t size) noexcept {
  if (!data || size < 4u) {
    return false;
  }
  const bool is_wildcard =
      (data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 0);
  const bool is_otbm =
      (data[0] == 'O' && data[1] == 'T' && data[2] == 'B' && data[3] == 'M');
  return is_wildcard || is_otbm;
}

std::string formatInvalidOtbmMagicError(const uint8_t *data, size_t size) {
  static constexpr std::string_view kBase = "Invalid OTBM file magic identifier";
  if (!data || size == 0u) {
    return std::string(kBase);
  }

  // Binary archives accidentally renamed to .otbm
  if (size >= 4u && data[0] == 0x50u && data[1] == 0x4Bu && data[2] == 0x03u &&
      data[3] == 0x04u) {
    return std::string(kBase) +
           " (file is a ZIP archive - extract the .otbm file first)";
  }
  if (size >= 4u && data[0] == 0x52u && data[1] == 0x61u && data[2] == 0x72u &&
      data[3] == 0x21u) {
    return std::string(kBase) +
           " (file is a RAR archive - extract the .otbm file first)";
  }
  if (size >= 6u && data[0] == 0x37u && data[1] == 0x7Au && data[2] == 0xBCu &&
      data[3] == 0xAFu && data[4] == 0x27u && data[5] == 0x1Cu) {
    return std::string(kBase) +
           " (file is a 7z archive - extract the .otbm file first)";
  }

  const size_t prefix_len = std::min<size_t>(size, 256u);
  std::string_view prefix(reinterpret_cast<const char *>(data), prefix_len);
  if (prefix.size() >= 3u && static_cast<uint8_t>(prefix[0]) == 0xEFu &&
      static_cast<uint8_t>(prefix[1]) == 0xBBu &&
      static_cast<uint8_t>(prefix[2]) == 0xBFu) {
    prefix.remove_prefix(3u);
  }
  while (!prefix.empty() && Utils::isAsciiSpace(prefix.front())) {
    prefix.remove_prefix(1u);
  }

  if (Utils::startsWithInsensitive(prefix, "From:") ||
      Utils::containsInsensitive(prefix, "Saved by Blink") ||
      Utils::containsInsensitive(prefix, "Snapshot-Content-Location:") ||
      Utils::containsInsensitive(prefix, "MIME-Version:")) {
    return std::string(kBase) +
           " (file is a saved MHTML web page, not binary OTBM map data)";
  }
  if (Utils::startsWithInsensitive(prefix, "<!doctype html") ||
      Utils::startsWithInsensitive(prefix, "<html") ||
      Utils::startsWithInsensitive(prefix, "<head") ||
      Utils::startsWithInsensitive(prefix, "<body")) {
    return std::string(kBase) +
           " (file is an HTML web page, not binary OTBM map data)";
  }
  if (Utils::startsWithInsensitive(prefix, "<?xml")) {
    return std::string(kBase) +
           " (file is an XML document, not binary OTBM map data)";
  }

  if (size >= 4u) {
    return std::format(
        "{} (expected 'OTBM' or 00 00 00 00, got {:02X} {:02X} {:02X} {:02X})",
        kBase, data[0], data[1], data[2], data[3]);
  }
  return std::string(kBase);
}

bool loadRawOtbmBytes(const std::filesystem::path &path,
                      std::vector<uint8_t> &raw_bytes, bool &out_is_compressed,
                      std::string &error,
                      const OtbmProgressCallback &progress,
                      const std::function<bool()> &is_cancelled) {
  out_is_compressed = false;
  if (is_cancelled && is_cancelled()) {
    error = "Cancelled";
    return false;
  }
  if (GzipCodec::isGzipFile(path)) {
    out_is_compressed = true;
    if (progress) {
      progress(2, "Decompressing GZIP OTBM...");
    }
    int last_gz_pct = 2;
    auto gz_progress = progress
                           ? std::function<void(int)>([&progress, &last_gz_pct](int pct) {
                               const int mapped =
                                   2 + (std::clamp(pct, 0, 100) * 8) / 100;
                               if (mapped > last_gz_pct) {
                                 last_gz_pct = mapped;
                                 progress(mapped, "Decompressing GZIP OTBM...");
                               }
                             })
                           : std::function<void(int)>{};
    if (!GzipCodec::decompressFile(path, raw_bytes, error, is_cancelled,
                                   gz_progress)) {
      return false;
    }
  } else if (!readFileToVector(path, raw_bytes, error, progress, is_cancelled)) {
    return false;
  }

  if (raw_bytes.size() < 6u) {
    error = "File too small to be a valid OTBM map";
    return false;
  }

  if (!isValidOtbmMagicBytes(raw_bytes.data(), raw_bytes.size())) {
    error = formatInvalidOtbmMagicError(raw_bytes.data(), raw_bytes.size());
    return false;
  }
  return true;
}

Domain::EffectiveFormatRules resolveInputFormatRules(
    const Domain::OtbmHeaderFacts &facts,
    const std::optional<Domain::EffectiveFormatRules> &explicit_rules) noexcept {
  if (explicit_rules.has_value()) {
    return *explicit_rules;
  }
  Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      Domain::inferHeaderFormatProfile(facts), nullptr, facts.items_major,
      facts.items_minor);
  // When caller did not specify rules and the header has no hard Canary wire
  // markers (GZIP, attr 23, attr 24), allow 0x0040 trailing zone IDs so
  // rules-free reads of V5 TFS-ZONES files remain lossless.
  if (!facts.is_compressed && !facts.has_ext_spawn_npc_file &&
      !facts.has_ext_zone_file) {
    rules.allow_tfs_zone_flag_0x0040 = true;
  }
  return rules;
}

bool parseOtbmHeaderAndMapData(const uint8_t *&cur, const uint8_t *end,
                               std::vector<uint8_t> &scratch,
                               OtbmHeaderParseOut &out,
                               Domain::ChunkedMap *map, bool *out_truncated,
                               const OtbmProgressCallback &progress) {
  if (out_truncated) {
    *out_truncated = false;
  }
  if (cur >= end) {
    out.error = "Failed to read root node";
    if (out_truncated) {
      *out_truncated = true;
    }
    return false;
  }
  if (*cur != kNodeStart) {
    out.error = "Failed to read root node";
    return false;
  }
  ++cur;

  if (progress) {
    progress(11, "Parsing header...");
  }

  FastPayload root = readNodePayload(cur, end, scratch);
  const bool root_delimited = (cur < end);

  uint8_t root_type = 0;
  if (!root.readU8(root_type)) {
    out.error = "Failed to read root node type byte";
    if (out_truncated) {
      *out_truncated = !root_delimited;
    }
    return false;
  }
  if (!isOtbmRootNodeType(root_type)) {
    out.error = "Invalid root node type: " + std::to_string(root_type) +
                " (expected 0 or 1)";
    return false;
  }

  uint32_t raw_version = 0;
  uint16_t width = 0, height = 0;
  uint32_t otb_major = 0, otb_minor = 0;
  if (!root.readU32(raw_version) || !root.readU16(width) ||
      !root.readU16(height) || !root.readU32(otb_major) ||
      !root.readU32(otb_minor)) {
    out.error = "Failed to parse OTBM root header";
    if (out_truncated) {
      *out_truncated = !root_delimited;
    }
    return false;
  }

  if (!root_delimited) {
    out.error = "Truncated OTBM root header";
    if (out_truncated) {
      *out_truncated = true;
    }
    return false;
  }

  out.version.raw_version = raw_version;
  out.version.otbm_version = raw_version;
  if (raw_version > Domain::kOtbmVersionMax) {
    appendOtbmWarning(out.warnings, "Unsupported OTBM version " +
                                        std::to_string(raw_version) +
                                        ", attempting to load anyway");
  }
  out.version.width = width;
  out.version.height = height;
  out.version.client_version_major = otb_major;
  out.version.client_version_minor = otb_minor;
  out.version.client_version = otb_minor;

  if (map) {
    map->setSize(width, height);
    Domain::ChunkedMap::MapVersion map_ver;
    map_ver.otbm_version = raw_version;
    map_ver.items_major_version = otb_major;
    map_ver.items_minor_version = otb_minor;
    map_ver.client_version = 0u;
    map->setVersion(map_ver);
  }

  if (cur >= end || *cur != kNodeStart) {
    out.error = "No map data node found";
    return false;
  }
  ++cur;

  FastPayload map_data = readNodePayload(cur, end, scratch);
  const bool map_data_delimited = (cur < end);

  uint8_t md_type = 0;
  if (!map_data.readU8(md_type)) {
    out.error = "Failed to read map data node type";
    if (out_truncated) {
      *out_truncated = !map_data_delimited;
    }
    return false;
  }
  if (md_type != static_cast<uint8_t>(OtbmNode::MapData)) {
    out.error = "Expected MapData node, got: " + std::to_string(md_type);
    return false;
  }

  if (!map_data_delimited) {
    out.error = "Truncated map data header";
    if (out_truncated) {
      *out_truncated = true;
    }
    return false;
  }

  return parseMapDataAttributes(map_data, raw_version, out, map);
}

bool parseTownsNode(const uint8_t *&cur, const uint8_t *end,
                    Domain::ChunkedMap &map, OtbmReadResult &result,
                    std::vector<uint8_t> &scratch, std::string &error) {
  while (cur < end && *cur == kNodeStart) {
    ++cur;
    FastPayload tp = readNodePayload(cur, end, scratch);
    uint8_t type = 0;
    uint32_t town_id = 0;
    std::string name;
    uint16_t x = 0, y = 0;
    uint8_t z = 0;
    if (!tp.readU8(type) || type != static_cast<uint8_t>(OtbmNode::Town)) {
      appendOtbmWarning(result.warnings, "Unexpected child node " +
                                             std::to_string(type) +
                                             " inside Towns");
    } else if (!tp.readU32(town_id) || !tp.readString(name) || !tp.readU16(x) ||
               !tp.readU16(y) || !tp.readU8(z)) {
      appendOtbmWarning(result.warnings, "Truncated Town node skipped");
    } else if (z > kMaxFloor) {
      appendOtbmWarning(result.warnings,
                        "Rejected town '" + name + "' (ID " +
                            std::to_string(town_id) +
                            ") with out-of-range temple floor z=" +
                            std::to_string(z));
    } else if (map.getTown(town_id) != nullptr) {
      // All 7 servers use last-wins for duplicate town_id and allow empty names
      // / (0,0,0) temples.
      appendOtbmWarning(result.warnings,
                        "Duplicate town ID " + std::to_string(town_id) +
                            ", overwriting with latest definition");
      map.updateTown(town_id, name, Domain::Position(x, y, z));
    } else {
      map.addTown(town_id, name, Domain::Position(x, y, z));
      result.town_count++;
    }
    if (!skipRestOfNode(cur, end)) {
      error = "Truncated Town child node inside OTBM_TOWNS";
      return false;
    }
  }
  if (cur >= end || *cur != kNodeEnd) {
    error = "Missing closing byte (0xFF) or stray byte in OTBM_TOWNS node";
    return false;
  }
  ++cur;
  return true;
}

bool parseWaypointsNode(const uint8_t *&cur, const uint8_t *end,
                        Domain::ChunkedMap &map, OtbmReadResult &result,
                        std::vector<uint8_t> &scratch,
                        std::unordered_set<std::string> &seen_names,
                        std::string &error) {
  while (cur < end && *cur == kNodeStart) {
    ++cur;
    FastPayload wp = readNodePayload(cur, end, scratch);
    uint8_t type = 0;
    std::string name;
    uint16_t x = 0, y = 0;
    uint8_t z = 0;
    if (!wp.readU8(type) || type != static_cast<uint8_t>(OtbmNode::Waypoint)) {
      appendOtbmWarning(result.warnings, "Unexpected child node " +
                                             std::to_string(type) +
                                             " inside Waypoints");
    } else if (!wp.readString(name) || !wp.readU16(x) || !wp.readU16(y) ||
               !wp.readU8(z)) {
      appendOtbmWarning(result.warnings, "Truncated Waypoint node skipped");
    } else if (name.empty() || x == 0 || y == 0 || z > kMaxFloor) {
      appendOtbmWarning(result.warnings, "Rejected invalid waypoint '" + name +
                                             "' at " + std::to_string(x) + ":" +
                                             std::to_string(y) + ":" +
                                             std::to_string(z));
    } else {
      // Case-sensitive last-wins waypoint deduplication matching reference servers.
      if (!seen_names.insert(name).second) {
        appendOtbmWarning(result.warnings,
                          "Duplicate waypoint '" + name +
                              "', overwriting with later entry (last-wins)");
        (void)map.upsertWaypoint(name, Domain::Position(x, y, z));
      } else if (map.upsertWaypoint(name, Domain::Position(x, y, z))) {
        result.waypoint_count++;
      }
    }
    if (!skipRestOfNode(cur, end)) {
      error = "Truncated Waypoint child node inside OTBM_WAYPOINTS";
      return false;
    }
  }
  if (cur >= end || *cur != kNodeEnd) {
    error = "Missing closing byte (0xFF) or stray byte in OTBM_WAYPOINTS node";
    return false;
  }
  ++cur;
  return true;
}

bool parseMapDataAttributes(FastPayload &map_data, uint32_t version,
                            OtbmHeaderParseOut &out, Domain::ChunkedMap *map) {
  auto readSidecar = [&](const char *label, std::string &res_field,
                         std::string &ver_field, auto &&map_setter,
                         bool *out_accepted = nullptr) -> bool {
    if (out_accepted) {
      *out_accepted = false;
    }
    std::string value;
    if (!map_data.readString(value)) {
      out.error = std::string("Truncated ") + label + " attribute string";
      return false;
    }
    if (!isSafeSidecarPath(value)) {
      appendOtbmWarning(out.warnings, std::string("Ignoring unsafe ") + label +
                                          " path '" + value + "'");
      return true;
    }
    if (map) {
      map_setter(*map, value);
    }
    res_field = value;
    ver_field = value;
    if (out_accepted) {
      *out_accepted = true;
    }
    return true;
  };

  uint8_t attr = 0;
  bool done_attrs = false;
  while (!done_attrs && map_data.readU8(attr)) {
    switch (static_cast<OtbmAttribute>(attr)) {
    case OtbmAttribute::Description: {
      std::string desc;
      if (!map_data.readString(desc)) {
        out.error = "Truncated OTBM_ATTR_DESCRIPTION string";
        return false;
      }
      // Drop empty "" description consistently across header and fast reader.
      if (!desc.empty()) {
        if (map) {
          map->addDescription(desc);
        }
        out.version.descriptions.push_back(desc);
        out.version.description = std::move(desc);
      }
      break;
    }
    case OtbmAttribute::ExtFile: {
      std::string ext_file;
      if (!map_data.readString(ext_file)) {
        out.error = "Truncated OTBM_ATTR_EXT_FILE string";
        return false;
      }
      appendOtbmWarning(out.warnings,
                        "Ignoring legacy OTBM_ATTR_EXT_FILE '" + ext_file +
                            "'");
      break;
    }
    case OtbmAttribute::ExtSpawnFile: {
      if (!readSidecar("spawn file", out.spawn_file, out.version.spawn_file,
                       [](Domain::ChunkedMap &m, const std::string &v) {
                         m.setSpawnFile(v);
                       })) {
        return false;
      }
      break;
    }
    case OtbmAttribute::ExtHouseFile: {
      if (!readSidecar("house file", out.house_file, out.version.house_file,
                       [](Domain::ChunkedMap &m, const std::string &v) {
                         m.setHouseFile(v);
                       })) {
        return false;
      }
      break;
    }
    case OtbmAttribute::ExtSpawnNpcFile: {
      bool accepted = false;
      if (!readSidecar("NPC spawn file", out.npc_file, out.version.npc_file,
                       [](Domain::ChunkedMap &m, const std::string &v) {
                         m.setNpcFile(v);
                       },
                       &accepted)) {
        return false;
      }
      if (accepted) {
        out.version.has_ext_spawn_npc_file = true;
      }
      break;
    }
    case OtbmAttribute::ExtZoneFile: {
      bool accepted = false;
      if (!readSidecar("zone file", out.zone_file, out.version.zone_file,
                       [](Domain::ChunkedMap &m, const std::string &v) {
                         m.setZoneFile(v);
                       },
                       &accepted)) {
        return false;
      }
      if (accepted) {
        out.version.has_ext_zone_file = true;
      }
      break;
    }
    default:
      appendOtbmWarning(out.warnings,
                        "Unknown MapData attribute " + std::to_string(attr) +
                            "; stopping MapData attribute parsing");
      done_attrs = true;
      break;
    }
  }
  const bool is_v5_plus =
      (version >= static_cast<uint32_t>(OtbmVersion::V5));
  const bool monster_named_spawn =
      Utils::endsWithInsensitive(out.spawn_file, "-monster.xml") ||
      Utils::endsWithInsensitive(out.spawn_file, "-monsters.xml");
  if (out.monster_file.empty() && !out.spawn_file.empty() &&
      (out.version.has_ext_spawn_npc_file ||
       (is_v5_plus && monster_named_spawn))) {
    if (map) {
      map->setMonsterFile(out.spawn_file);
    }
    out.monster_file = out.spawn_file;
    out.version.monster_file = out.spawn_file;
  }
  return true;
}

void mergeBatchIntoMap(OtbmWorkerBatch &batch, Domain::ChunkedMap &map,
                       OtbmReadResult &result,
                       MergedZoneEntries &merged_zones,
                       bool last_duplicate_tile_wins) {
  mergeOtbmWarnings(result.warnings, batch.warnings);

  size_t batch_tiles = batch.tile_count;
  size_t batch_items = batch.item_count;
  size_t batch_opt_borders = batch.optional_border_tiles;
  std::unordered_set<Domain::Position> dropped_positions;
  std::unordered_set<Domain::Position> overwritten_positions;

  for (int16_t z = Domain::ChunkedMap::FLOOR_MIN;
       z <= Domain::ChunkedMap::FLOOR_MAX; ++z) {
    batch.floor_chunks[z].forEachMutable(
        [&](uint64_t key, std::unique_ptr<Domain::Chunk> &chunk) {
          if (!chunk) {
            return;
          }
          const int32_t cx =
              static_cast<int32_t>(static_cast<uint32_t>(key >> 32));
          const int32_t cy =
              static_cast<int32_t>(static_cast<uint32_t>(key & 0xFFFFFFFFu));
          if (map.getChunk(cx, cy, z) == nullptr) {
            map.insertPreStampedChunk(cx, cy, z, std::move(chunk));
            return;
          }

          chunk->forEachTileMutable([&](Domain::Tile *src_tile) {
            if (!src_tile) {
              return;
            }
            const Domain::Position pos = src_tile->getPosition();
            const Domain::Tile *existing = map.getTile(pos);
            if (existing) {
              const bool existing_has_content =
                  existing->hasOtbmContent() ||
                  merged_zones.positions_with_zones.contains(pos);
              if (existing_has_content && !last_duplicate_tile_wins) {
                if (batch_tiles > 0) {
                  --batch_tiles;
                }
                if (src_tile->hasOptionalBorder() && batch_opt_borders > 0u) {
                  --batch_opt_borders;
                }
                const size_t dropped_items = countItemsOnTile(*src_tile);
                batch_items = (batch_items >= dropped_items)
                                  ? (batch_items - dropped_items)
                                  : 0;
                dropped_positions.insert(pos);
                appendOtbmWarning(
                    result.warnings,
                    "Duplicate tile at " + formatTilePos(pos) +
                        " ignored across TileAreas (first-non-empty-wins)");
                return;
              }

              if (existing_has_content) {
                appendOtbmWarning(
                    result.warnings,
                    "Duplicate tile at " + formatTilePos(pos) +
                        " overwritten across TileAreas (last-tile-wins)");
              }
              if (existing->getHouseId() != 0u) {
                map.removeHouseTile(existing->getHouseId(), pos);
              }
              if (existing->hasOptionalBorder() &&
                  result.optional_border_tiles > 0u) {
                --result.optional_border_tiles;
              }
              const size_t prev_items = countItemsOnTile(*existing);
              result.item_count = (result.item_count >= prev_items)
                                      ? (result.item_count - prev_items)
                                      : 0u;
              if (batch_tiles > 0) {
                --batch_tiles;
              }
              overwritten_positions.insert(pos);
            }
            map.setTile(pos,
                        std::make_unique<Domain::Tile>(std::move(*src_tile)));
          });
        });
    batch.floor_chunks[z].clear();
  }

  result.tile_count += batch_tiles;
  result.item_count += batch_items;
  result.optional_border_tiles += batch_opt_borders;

  if (!overwritten_positions.empty()) {
    for (const Domain::Position &pos : overwritten_positions) {
      if (merged_zones.positions_with_zones.erase(pos) > 0u) {
        merged_zones.canary_tiles.erase(pos);
        merged_zones.flag_tiles.erase(pos);
        merged_zones.custom_nodes.erase(pos);
      }
    }
  }

  for (const auto &[house_id, pos] : batch.house_tiles) {
    if (house_id == 0 || dropped_positions.contains(pos)) {
      continue;
    }
    map.addHouseTile(house_id, pos);
  }
  for (auto &[pos, ids] : batch.canary_zone_tiles) {
    if (!dropped_positions.contains(pos) && !ids.empty()) {
      merged_zones.positions_with_zones.insert(pos);
      auto &dst = merged_zones.canary_tiles[pos];
      dst.insert(dst.end(), ids.begin(), ids.end());
    }
  }
  for (auto &[pos, entries] : batch.flag_zone_tiles) {
    if (!dropped_positions.contains(pos) && !entries.empty()) {
      merged_zones.positions_with_zones.insert(pos);
      auto &dst = merged_zones.flag_tiles[pos];
      for (auto &entry : entries) {
        dst.push_back(std::move(entry));
      }
    }
  }
  for (auto &[pos, nodes] : batch.custom_zone_nodes) {
    if (!dropped_positions.contains(pos) && !nodes.empty()) {
      merged_zones.positions_with_zones.insert(pos);
      auto &dst = merged_zones.custom_nodes[pos];
      for (auto &node : nodes) {
        dst.push_back(std::move(node));
      }
    }
  }
}

} // namespace MapEditor::IO::OtbmFastDetail
