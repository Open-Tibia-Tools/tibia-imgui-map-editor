#include "OtbmFastMetaParser.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "IO/Otbm/OtbmFastOpaqueParser.h"
#include "IO/SidecarPathUtils.h"
#include "Utils/AsciiStringUtils.h"
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_set>

namespace MapEditor::IO::OtbmFastDetail {
namespace {

constexpr uint8_t kNodeStart = 0xFE;
constexpr uint8_t kNodeEnd = 0xFF;
constexpr uint8_t kMaxFloor =
    static_cast<uint8_t>(Domain::ChunkedMap::FLOOR_MAX);

struct PositionHash {
  size_t operator()(const Domain::Position &p) const noexcept {
    uint64_t h = (static_cast<uint64_t>(static_cast<uint32_t>(p.x)) << 32) |
                 static_cast<uint64_t>(static_cast<uint32_t>(p.y));
    h ^= static_cast<uint64_t>(static_cast<uint16_t>(p.z)) *
         0x9e3779b97f4a7c15ULL;
    h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ULL;
    return static_cast<size_t>(h ^ (h >> 31));
  }
};

} // namespace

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
    } else if (map.getTown(town_id) != nullptr) {
      appendOtbmWarning(result.warnings,
                        "Duplicate town ID " + std::to_string(town_id) +
                            ", skipping");
    } else if (name.empty()) {
      appendOtbmWarning(result.warnings, "Rejected town ID " +
                                             std::to_string(town_id) +
                                             " with empty name");
    } else if (x == 0 || y == 0 || z > kMaxFloor) {
      appendOtbmWarning(result.warnings,
                        "Rejected town '" + name + "' (ID " +
                            std::to_string(town_id) +
                            ") with invalid temple position " +
                            std::to_string(x) + ":" + std::to_string(y) + ":" +
                            std::to_string(z));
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
                        std::unordered_set<std::string> &seen_lower,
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
      const std::string key = Utils::toLowerAscii(name);
      if (!seen_lower.insert(key).second) {
        appendOtbmWarning(result.warnings,
                          "Duplicate waypoint '" + name +
                              "' (case-insensitive), skipping");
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
                            Domain::ChunkedMap &map, OtbmReadResult &result) {
  auto readSidecar = [&](const char *label, std::string &res_field,
                         std::string &ver_field, auto &&map_setter) -> bool {
    std::string value;
    if (!map_data.readString(value)) {
      result.error = std::string("Truncated ") + label + " attribute string";
      return false;
    }
    if (!isSafeSidecarPath(value)) {
      appendOtbmWarning(result.warnings, std::string("Ignoring unsafe ") +
                                             label + " path '" + value + "'");
      return true;
    }
    map_setter(value);
    res_field = value;
    ver_field = value;
    return true;
  };

  uint8_t attr = 0;
  bool done_attrs = false;
  while (!done_attrs && map_data.readU8(attr)) {
    switch (static_cast<OtbmAttribute>(attr)) {
    case OtbmAttribute::Description: {
      std::string desc;
      if (!map_data.readString(desc)) {
        result.error = "Truncated OTBM_ATTR_DESCRIPTION string";
        return false;
      }
      map.addDescription(desc);
      result.version.descriptions.push_back(desc);
      result.version.description = std::move(desc);
      break;
    }
    case OtbmAttribute::ExtFile: {
      std::string ext_file;
      if (!map_data.readString(ext_file)) {
        result.error = "Truncated OTBM_ATTR_EXT_FILE string";
        return false;
      }
      appendOtbmWarning(result.warnings,
                        "Ignoring legacy OTBM_ATTR_EXT_FILE '" + ext_file + "'");
      break;
    }
    case OtbmAttribute::ExtSpawnFile: {
      if (!readSidecar("spawn file", result.spawn_file,
                       result.version.spawn_file,
                       [&](const std::string &v) { map.setSpawnFile(v); })) {
        return false;
      }
      break;
    }
    case OtbmAttribute::ExtHouseFile: {
      if (!readSidecar("house file", result.house_file,
                       result.version.house_file,
                       [&](const std::string &v) { map.setHouseFile(v); })) {
        return false;
      }
      break;
    }
    case OtbmAttribute::ExtSpawnNpcFile: {
      result.version.has_ext_spawn_npc_file = true;
      if (!readSidecar("NPC spawn file", result.npc_file,
                       result.version.npc_file,
                       [&](const std::string &v) { map.setNpcFile(v); })) {
        return false;
      }
      break;
    }
    case OtbmAttribute::ExtZoneFile: {
      result.version.has_ext_zone_file = true;
      if (!readSidecar("zone file", result.zone_file, result.version.zone_file,
                       [&](const std::string &v) { map.setZoneFile(v); })) {
        return false;
      }
      break;
    }
    default:
      appendOtbmWarning(result.warnings,
                        "Unknown MapData attribute " + std::to_string(attr) +
                            "; stopping MapData attribute parsing");
      done_attrs = true;
      break;
    }
  }
  const bool is_v5 = (version == static_cast<uint32_t>(OtbmVersion::V5));
  const bool monster_named_spawn =
      Utils::endsWithInsensitive(result.spawn_file, "-monster.xml") ||
      Utils::endsWithInsensitive(result.spawn_file, "-monsters.xml");
  if (result.monster_file.empty() && !result.spawn_file.empty() &&
      (result.version.has_ext_spawn_npc_file ||
       (is_v5 && monster_named_spawn))) {
    map.setMonsterFile(result.spawn_file);
    result.monster_file = result.spawn_file;
    result.version.monster_file = result.spawn_file;
  }
  return true;
}

void mergeBatchIntoMap(OtbmWorkerBatch &batch, Domain::ChunkedMap &map,
                       OtbmReadResult &result,
                       MergedZoneEntries &merged_zones) {
  mergeOtbmWarnings(result.warnings, batch.warnings);

  size_t batch_tiles = batch.tile_count;
  size_t batch_items = batch.item_count;
  std::unordered_set<Domain::Position, PositionHash> dropped_positions;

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
            map.insertOrMergeChunk(cx, cy, z, std::move(chunk));
            return;
          }

          chunk->forEachTileMutable([&](Domain::Tile *src_tile) {
            if (!src_tile) {
              return;
            }
            const Domain::Position pos = src_tile->getPosition();
            const Domain::Tile *existing = map.getTile(pos);
            if (existing && existing->hasSerializableContent()) {
              if (batch_tiles > 0) {
                --batch_tiles;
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
            if (existing && batch_tiles > 0) {
              // Replacing an empty placeholder already counted by an earlier batch.
              --batch_tiles;
            }
            map.setTile(pos,
                        std::make_unique<Domain::Tile>(std::move(*src_tile)));
          });
        });
    batch.floor_chunks[z].clear();
  }

  result.tile_count += batch_tiles;
  result.item_count += batch_items;

  for (const auto &[house_id, pos] : batch.house_tiles) {
    if (house_id == 0 || dropped_positions.contains(pos)) {
      continue;
    }
    map.addHouseTile(house_id, pos);
  }
  if (batch.saw_canary_tile_zones) {
    merged_zones.saw_canary = true;
    for (auto &entry : batch.canary_zone_tiles) {
      if (!dropped_positions.contains(entry.pos)) {
        merged_zones.canary_tiles.push_back(std::move(entry));
      }
    }
  }
  if (batch.saw_tfs_tile_zones) {
    merged_zones.saw_tfs = true;
    for (auto &entry : batch.tfs_zone_tiles) {
      if (!dropped_positions.contains(entry.pos)) {
        merged_zones.tfs_tiles.push_back(std::move(entry));
      }
    }
  }
  for (auto &node : batch.custom_zone_nodes) {
    if (!dropped_positions.contains(node.pos)) {
      merged_zones.custom_nodes.push_back(std::move(node));
    }
  }
}

} // namespace MapEditor::IO::OtbmFastDetail
