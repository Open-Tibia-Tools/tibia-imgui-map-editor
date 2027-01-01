#pragma once

#include "Core/FlatHashMap.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "IO/Spawns/SpawnXmlParseUtils.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <limits>
#include <pugixml.hpp>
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
  if (Domain::Creature *existing = tile->getCreatureByKind(entry.is_npc)) {
    if (!entry.is_npc && warn_dup_monster_name &&
        hasMonsterNameOnTile(*existing, entry.name)) {
      pushWarning(&warnings,
                  std::format("SplitCanarySpawnCodec: Duplicate monster name '{}' on tile ({},{},{}); servers reject duplicate monster names in a spawn block",
                              entry.name, entry.pos.x, entry.pos.y, entry.pos.z));
    }
    const Domain::CreatureAlternative candidate{
        entry.name, entry.weight, entry.spawn_time, entry.direction};
    if (appendUniqueCreatureAlternative(*existing, candidate)) {
      if (entry.is_npc) {
        pushWarning(&warnings,
                    std::format("SpawnXmlReader: Multiple NPCs on tile ({},{},{}); preserving '{}' as alternative",
                                entry.pos.x, entry.pos.y, entry.pos.z, entry.name));
      }
      tile->markDirty();
      ++creatures_loaded;
    } else {
      pushWarning(&warnings,
                  std::format("SpawnXmlReader: Duplicate creature alternative '{}' at {},{},{}",
                              entry.name, entry.pos.x, entry.pos.y, entry.pos.z));
    }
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
normalizeWriteSpawnTime(int32_t spawn_time,
                        const Domain::EffectiveFormatRules &rules) noexcept {
  const int32_t min_time = std::max<int32_t>(Config::Spawn::MIN_SPAWN_TIME,
                                             rules.min_spawn_time_sec);
  return std::max(spawn_time, min_time);
}

struct SpawnPositionEntry {
  Domain::Position pos;
  const Domain::Spawn *spawn = nullptr;
};

struct FloorCreatureBounds {
  int32_t min_x = std::numeric_limits<int32_t>::max();
  int32_t max_x = std::numeric_limits<int32_t>::min();
  int32_t min_y = std::numeric_limits<int32_t>::max();
  int32_t max_y = std::numeric_limits<int32_t>::min();
  size_t creature_count = 0;
};

struct TileCreatureRef {
  const Domain::Tile *tile = nullptr;
  const Domain::Creature *creature = nullptr;
};

struct SpawnSpatialIndex {
  static constexpr uint64_t kMaxDirectQueryChunks = 256u;

  std::vector<SpawnPositionEntry> spawns;
  std::array<FloorCreatureBounds, Domain::ChunkedMap::FLOOR_COUNT>
      floor_bounds{};
  Core::FlatHashMap<Domain::Position, uint8_t, Domain::PositionHash> claimed;

  bool claimPosition(const Domain::Position &pos, bool is_npc) {
    const uint8_t bit = is_npc ? uint8_t{2u} : uint8_t{1u};
    auto [slot, inserted] = claimed.tryEmplace(pos, bit);
    if (inserted) {
      return true;
    }
    if ((*slot & bit) != 0u) {
      return false;
    }
    *slot |= bit;
    return true;
  }

  [[nodiscard]] bool containsSpawn(const Domain::Position &pos) const noexcept {
    return std::binary_search(
        spawns.begin(), spawns.end(), pos,
        [](const auto &lhs, const auto &rhs) {
          return extractPos(lhs) < extractPos(rhs);
        });
  }

  template <typename Fn>
  void forEachAssignedCreature(const Domain::ChunkedMap &map,
                               const Domain::Position &spawn_pos,
                               int32_t radius, SpawnKindFilter filter,
                               Fn &&fn) {
    if (spawn_pos.z < Domain::ChunkedMap::FLOOR_MIN ||
        spawn_pos.z > Domain::ChunkedMap::FLOOR_MAX) {
      return;
    }
    const auto &fb = floor_bounds[spawn_pos.z];
    if (fb.creature_count == 0u) {
      return;
    }

    const int64_t qx0 =
        std::max<int64_t>(static_cast<int64_t>(spawn_pos.x) - radius, fb.min_x);
    const int64_t qx1 =
        std::min<int64_t>(static_cast<int64_t>(spawn_pos.x) + radius, fb.max_x);
    const int64_t qy0 =
        std::max<int64_t>(static_cast<int64_t>(spawn_pos.y) - radius, fb.min_y);
    const int64_t qy1 =
        std::min<int64_t>(static_cast<int64_t>(spawn_pos.y) + radius, fb.max_y);
    if (qx0 > qx1 || qy0 > qy1) {
      return;
    }

    const int32_t bx0 = static_cast<int32_t>(qx0);
    const int32_t bx1 = static_cast<int32_t>(qx1);
    const int32_t by0 = static_cast<int32_t>(qy0);
    const int32_t by1 = static_cast<int32_t>(qy1);
    const int32_t cx0 = bx0 >> 5;
    const int32_t cx1 = bx1 >> 5;
    const int32_t cy0 = by0 >> 5;
    const int32_t cy1 = by1 >> 5;
    const uint64_t box_chunks =
        static_cast<uint64_t>(static_cast<int64_t>(cx1) - cx0 + 1) *
        static_cast<uint64_t>(static_cast<int64_t>(cy1) - cy0 + 1);

    const bool is_split = (filter != SpawnKindFilter::All);
    const bool want_npc = (filter == SpawnKindFilter::NpcsOnly);

    if (box_chunks <= kMaxDirectQueryChunks) {
      for (int32_t cx = cx0; cx <= cx1; ++cx) {
        col_chunks_.clear();
        for (int32_t cy = cy0; cy <= cy1; ++cy) {
          if (const Domain::Chunk *ch = map.getChunk(cx, cy, spawn_pos.z);
              ch && ch->hasCreatures()) {
            col_chunks_.push_back(ch);
          }
        }
        if (col_chunks_.empty()) {
          continue;
        }
        const int32_t x0 = std::max(bx0, cx << 5);
        const int32_t x1 = std::min(bx1, (cx << 5) + (Domain::Chunk::SIZE - 1));
        for (int32_t x = x0; x <= x1; ++x) {
          const int lx = x & (Domain::Chunk::SIZE - 1);
          for (const Domain::Chunk *ch : col_chunks_) {
            const int32_t y0 = std::max(by0, ch->world_y);
            const int32_t y1 =
                std::min(by1, ch->world_y + (Domain::Chunk::SIZE - 1));
            for (int32_t y = y0; y <= y1; ++y) {
              const Domain::Tile *tile =
                  ch->getTileUnsafe(lx, y & (Domain::Chunk::SIZE - 1));
              if (!tile || !tile->hasCreature()) {
                continue;
              }
              const Domain::Position cpos = tile->getPosition();
              tile->forEachCreature([&](const Domain::Creature &cr) {
                if (is_split && cr.is_npc != want_npc) {
                  return;
                }
                if (claimPosition(cpos, cr.is_npc)) {
                  fn(*tile, cr);
                }
              });
            }
          }
        }
      }
      return;
    }

    // Large-radius fallback: cache sorted floor creatures once per floor and
    // binary-search [bx0, bx1].
    const auto &refs = getOrBuildFloorCreatures(map, spawn_pos.z);
    auto it = std::lower_bound(
        refs.begin(), refs.end(), bx0,
        [](const TileCreatureRef &ref, int32_t target_x) {
          return ref.tile->getPosition().x < target_x;
        });
    for (; it != refs.end(); ++it) {
      const Domain::Position cpos = it->tile->getPosition();
      if (cpos.x > bx1) {
        break;
      }
      if (cpos.y < by0 || cpos.y > by1) {
        continue;
      }
      if (is_split && it->creature->is_npc != want_npc) {
        continue;
      }
      if (claimPosition(cpos, it->creature->is_npc)) {
        fn(*it->tile, *it->creature);
      }
    }
  }

private:
  [[nodiscard]] static const Domain::Position &
  extractPos(const SpawnPositionEntry &entry) noexcept {
    return entry.pos;
  }
  [[nodiscard]] static const Domain::Position &
  extractPos(const Domain::Position &pos) noexcept {
    return pos;
  }

  const std::vector<TileCreatureRef> &
  getOrBuildFloorCreatures(const Domain::ChunkedMap &map, int16_t floor) {
    auto &refs = floor_creatures_[floor];
    if (floor_creatures_built_[floor]) {
      return refs;
    }
    floor_creatures_built_[floor] = true;
    refs.reserve(floor_bounds[floor].creature_count);
    map.forEachChunk([&](const Domain::Chunk *chunk, int16_t z) {
      if (z != floor || !chunk || !chunk->hasCreatures()) {
        return;
      }
      chunk->forEachTile([&refs](const Domain::Tile *tile) {
        if (!tile || !tile->hasCreature()) {
          return;
        }
        tile->forEachCreature([&refs, tile](const Domain::Creature &cr) {
          refs.push_back(TileCreatureRef{tile, &cr});
        });
      });
    });
    std::sort(refs.begin(), refs.end(),
              [](const TileCreatureRef &a, const TileCreatureRef &b) {
                const auto &pa = a.tile->getPosition();
                const auto &pb = b.tile->getPosition();
                if (pa.x != pb.x) {
                  return pa.x < pb.x;
                }
                if (pa.y != pb.y) {
                  return pa.y < pb.y;
                }
                return static_cast<int>(a.creature->is_npc) <
                       static_cast<int>(b.creature->is_npc);
              });
    return refs;
  }

  std::vector<const Domain::Chunk *> col_chunks_;
  std::array<std::vector<TileCreatureRef>, Domain::ChunkedMap::FLOOR_COUNT>
      floor_creatures_{};
  std::array<bool, Domain::ChunkedMap::FLOOR_COUNT> floor_creatures_built_{};
};

[[nodiscard]] inline SpawnSpatialIndex
buildSpawnSpatialIndex(const Domain::ChunkedMap &map) {
  SpawnSpatialIndex index;
  size_t total_creatures = 0;

  map.forEachChunk([&](const Domain::Chunk *chunk, int16_t z) {
    if (!chunk || z < Domain::ChunkedMap::FLOOR_MIN ||
        z > Domain::ChunkedMap::FLOOR_MAX) {
      return;
    }
    if (chunk->hasSpawns()) {
      for (const Domain::Tile *tile : chunk->getSpawnTiles()) {
        if (tile && tile->getSpawn()) {
          index.spawns.push_back(
              SpawnPositionEntry{tile->getPosition(), tile->getSpawn()});
        }
      }
    }
    if (chunk->hasCreatures()) {
      auto &fb = index.floor_bounds[z];
      fb.min_x = std::min(fb.min_x, chunk->world_x);
      fb.max_x = std::max(fb.max_x, chunk->world_x + (Domain::Chunk::SIZE - 1));
      fb.min_y = std::min(fb.min_y, chunk->world_y);
      fb.max_y = std::max(fb.max_y, chunk->world_y + (Domain::Chunk::SIZE - 1));
      const size_t cnt = static_cast<size_t>(std::max(0, chunk->getCreatureCount()));
      fb.creature_count += cnt;
      total_creatures += cnt;
    }
  });

  std::sort(index.spawns.begin(), index.spawns.end(),
            [](const SpawnPositionEntry &a, const SpawnPositionEntry &b) {
              return a.pos < b.pos;
            });
  if (total_creatures > 0u) {
    index.claimed.reserve(total_creatures);
  }
  return index;
}

inline bool loadXmlFileChecked(const std::filesystem::path &path,
                               pugi::xml_document &doc, std::string &error) {
  std::error_code ec;
  if (!std::filesystem::exists(path, ec) || ec) {
    error = ec ? ("Failed to access file '" + Utils::toGenericUtf8Path(path) +
                  "': " + Utils::formatErrorCode(ec))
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
              "': " + Utils::formatErrorCode(ec);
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
