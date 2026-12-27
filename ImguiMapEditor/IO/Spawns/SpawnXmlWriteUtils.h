#pragma once

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "IO/Spawns/SpawnXmlParseUtils.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <map>
#include <pugixml.hpp>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace MapEditor::IO::SpawnDetail {

inline bool appendRawXmlFragment(pugi::xml_node &parent,
                                 std::string_view raw_xml) {
  pugi::xml_document fragment;
  const pugi::xml_parse_result parsed = fragment.load_buffer(
      raw_xml.data(), raw_xml.size(), pugi::parse_default, pugi::encoding_utf8);
  if (!parsed) {
    return false;
  }
  bool appended = false;
  for (const pugi::xml_node child : fragment.children()) {
    if (child.type() == pugi::node_element) {
      parent.append_copy(child);
      appended = true;
    }
  }
  return appended;
}

inline void invalidateSpawnTile(Domain::Tile &center_tile) {
  if (auto *chunk = center_tile.getParentChunk()) {
    chunk->invalidateSpawns();
  }
  center_tile.markDirty();
}

inline Domain::Tile *ensureSpawnOnMap(Domain::ChunkedMap &map,
                                      const ParsedSpawnEntry &entry,
                                      int &spawns_loaded) {
  Domain::Tile *center_tile = map.getTile(entry.center);
  if (!center_tile) {
    center_tile = map.getOrCreateTile(entry.center);
  }
  if (!center_tile) {
    spdlog::warn("SpawnXmlReader: Could not access tile for spawn at {},{},{}",
                 entry.center.x, entry.center.y, entry.center.z);
    return nullptr;
  }
  const Domain::Spawn incoming =
      makeSpawnData(entry.center, entry.radius, entry.kind);
  if (auto *existing = center_tile->getSpawn()) {
    if (mergeSpawnData(*existing, incoming)) {
      invalidateSpawnTile(*center_tile);
    }
  } else {
    center_tile->setSpawn(std::make_unique<Domain::Spawn>(incoming));
    ++spawns_loaded;
  }
  return center_tile;
}

inline void applyParsedCreatureToMap(const ParsedCreatureEntry &entry,
                                     Domain::ChunkedMap &map,
                                     Domain::Tile &center_tile,
                                     const Domain::Position &spawn_pos,
                                     bool npc_split_context,
                                     bool warn_dup_monster_name,
                                     int &creatures_loaded,
                                     std::vector<std::string> &warnings) {
  auto *tile = (entry.pos == spawn_pos) ? &center_tile : map.getTile(entry.pos);
  if (!tile) {
    pushWarning(&warnings,
                std::format("SpawnXmlReader: Creature '{}' references missing tile at {},{},{}",
                            entry.name, entry.pos.x, entry.pos.y, entry.pos.z));
    return;
  }
  if (auto *active = center_tile.getSpawn();
      active && expandSpawnRadiusForCreature(*active, spawn_pos, entry.pos,
                                             entry.is_npc, npc_split_context)) {
    invalidateSpawnTile(center_tile);
  }
  if (tile->hasCreature()) {
    auto *existing = tile->getCreature();
    if (existing && !existing->is_npc && !entry.is_npc) {
      if (warn_dup_monster_name && hasMonsterNameOnTile(*existing, entry.name)) {
        pushWarning(&warnings,
                    std::format("SplitCanarySpawnCodec: Duplicate monster name '{}' on tile ({},{},{}); servers reject duplicate monster names in a spawn block",
                                entry.name, entry.pos.x, entry.pos.y, entry.pos.z));
      }
      const Domain::CreatureAlternative candidate{
          entry.name, entry.weight, entry.spawn_time, entry.direction};
      if (appendUniqueCreatureAlternative(*existing, candidate)) {
        tile->markDirty();
        ++creatures_loaded;
      } else {
        pushWarning(&warnings,
                    std::format("SpawnXmlReader: Duplicate creature alternative '{}' at {},{},{}",
                                entry.name, entry.pos.x, entry.pos.y, entry.pos.z));
      }
      return;
    }
    pushWarning(&warnings,
                std::format("SpawnXmlReader: Duplicate creature '{}' at {},{},{}",
                            entry.name, entry.pos.x, entry.pos.y, entry.pos.z));
    return;
  }
  auto creature = std::make_unique<Domain::Creature>(
      entry.name, entry.spawn_time, entry.direction, entry.is_npc);
  creature->weight = entry.weight;
  creature->setPosition(entry.pos);
  tile->setCreature(std::move(creature));
  ++creatures_loaded;
}

[[nodiscard]] inline int32_t
clampWriteSpawnTime(int32_t spawn_time, std::string_view name,
                    const Domain::Position &pos,
                    const Domain::EffectiveFormatRules &rules,
                    std::vector<std::string> *warnings) {
  const int32_t min_time = std::max<int32_t>(1, rules.min_spawn_time_sec);
  if (spawn_time < min_time) {
    pushWarning(
        warnings,
        std::format("SpawnXmlWriter: Clamping spawntime {}s to {} minimum {}s "
                    "for '{}' at ({},{},{})",
                    spawn_time,
                    Domain::serverFamilyDisplayName(rules.server_family),
                    min_time, name, pos.x, pos.y, pos.z));
    return min_time;
  }
  return spawn_time;
}

[[nodiscard]] inline std::map<Domain::Position, const Domain::Spawn *>
collectSpawnsByPosition(const Domain::ChunkedMap &map) {
  std::map<Domain::Position, const Domain::Spawn *> spawn_map;
  map.forEachChunk([&spawn_map](const Domain::Chunk *chunk, int16_t) {
    if (!chunk || !chunk->hasSpawns()) return;
    for (const Domain::Tile *tile : chunk->getSpawnTiles()) {
      if (tile && tile->getSpawn()) {
        spawn_map[tile->getPosition()] = tile->getSpawn();
      }
    }
  });
  return spawn_map;
}

[[nodiscard]] inline std::map<int16_t, std::vector<const Domain::Tile *>>
collectCreaturesByFloor(const Domain::ChunkedMap &map) {
  std::map<int16_t, std::vector<const Domain::Tile *>> by_floor;
  map.forEachChunk([&by_floor](const Domain::Chunk *chunk, int16_t z) {
    if (!chunk || !chunk->hasCreatures()) return;
    auto &floor_vec = by_floor[z];
    chunk->forEachTile([&floor_vec](const Domain::Tile *tile) {
      if (tile && tile->hasCreature()) floor_vec.push_back(tile);
    });
  });
  for (auto &[z, tiles] : by_floor) {
    std::sort(tiles.begin(), tiles.end(),
              [](const Domain::Tile *a, const Domain::Tile *b) {
                const auto &pa = a->getPosition();
                const auto &pb = b->getPosition();
                return pa.x != pb.x ? pa.x < pb.x : pa.y < pb.y;
              });
  }
  return by_floor;
}

[[nodiscard]] inline std::map<Domain::Position, std::vector<const Domain::Tile *>>
assignCreaturesToSpawns(
    const std::map<Domain::Position, const Domain::Spawn *> &spawn_map,
    const std::map<int16_t, std::vector<const Domain::Tile *>> &by_floor,
    SpawnKindFilter filter, const std::set<Domain::Position> &pre_claimed) {
  std::map<Domain::Position, std::vector<const Domain::Tile *>> assigned;
  std::set<Domain::Position> claimed = pre_claimed;
  const bool is_split = (filter != SpawnKindFilter::All);

  auto runPass = [&](bool infinite_pass) {
    for (const auto &[pos, spawn] : spawn_map) {
      if (!spawn) continue;
      const int32_t radius = effectiveSpawnRadius(*spawn, filter);
      if (!isValidWriteRadius(radius) || (radius == -1) != infinite_pass) {
        continue;
      }
      const auto floor_it = by_floor.find(pos.z);
      if (floor_it == by_floor.end()) continue;
      auto &out_list = assigned[pos];
      for (const Domain::Tile *tile : floor_it->second) {
        const Domain::Creature *creature = tile->getCreature();
        if (!creature) continue;
        if (is_split && creature->is_npc != (filter == SpawnKindFilter::NpcsOnly)) {
          continue;
        }
        const Domain::Position cpos = tile->getPosition();
        if (radius != -1 &&
            (std::abs(cpos.x - pos.x) > radius ||
             std::abs(cpos.y - pos.y) > radius)) {
          continue;
        }
        if (claimed.insert(cpos).second) {
          out_list.push_back(tile);
        }
      }
    }
  };

  runPass(false);
  runPass(true);
  return assigned;
}

inline bool loadXmlFileChecked(const std::filesystem::path &path,
                               pugi::xml_document &doc, std::string &error) {
  std::error_code ec;
  if (!std::filesystem::exists(path, ec) || ec) {
    error = ec ? ("Failed to access file '" + Utils::toGenericUtf8Path(path) +
                  "': " + ec.message())
               : ("File not found: " + Utils::toGenericUtf8Path(path));
    return false;
  }
  const pugi::xml_parse_result parsed = doc.load_file(path.c_str());
  if (!parsed) {
    error = "XML parse error at offset " + std::to_string(parsed.offset) +
            ": " + parsed.description();
    return false;
  }
  return true;
}

inline bool prepareWriteDocument(const std::filesystem::path &path,
                                 const char *root_tag, pugi::xml_document &doc,
                                 pugi::xml_node &root_node,
                                 std::string &error) {
  if (path.empty()) {
    error = "Spawn XML output path is empty";
    return false;
  }
  const std::string path_utf8 = Utils::fromUtf8Path(path);
  const auto parent = path.parent_path();
  if (!parent.empty()) {
    std::error_code ec;
    std::filesystem::create_directories(parent, ec);
    if (ec) {
      error = "Failed to create directory '" + Utils::fromUtf8Path(parent) +
              "': " + ec.message();
      return false;
    }
  }
  pugi::xml_node decl = doc.prepend_child(pugi::node_declaration);
  if (!decl) {
    error = "Failed to create XML declaration for '" + path_utf8 + "'";
    return false;
  }
  decl.append_attribute("version") = "1.0";
  decl.append_attribute("encoding") = "UTF-8";
  root_node = doc.append_child(root_tag);
  if (!root_node) {
    error = "Failed to create root node for '" + path_utf8 + "'";
    return false;
  }
  return true;
}

inline bool saveWriteDocument(const pugi::xml_document &doc,
                              const std::filesystem::path &path,
                              std::string &error) {
  if (!doc.save_file(path.c_str(), "\t", pugi::format_default,
                     pugi::encoding_utf8)) {
    error = "Failed to write spawns XML to '" + Utils::fromUtf8Path(path) + "'";
    return false;
  }
  return true;
}

} // namespace MapEditor::IO::SpawnDetail
