#pragma once

#include "Core/Config.h"
#include "Domain/Position.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::Domain {

struct TfsMonsterChanceEntry {
  std::string name;
  std::optional<uint16_t> chance;

  bool operator==(const TfsMonsterChanceEntry &) const = default;
};

struct TfsMonsterGroup {
  Position spawn_center;
  Position tile_pos;
  int32_t spawn_time = Config::Spawn::DEFAULT_SPAWN_TIME;
  std::optional<int32_t> direction;
  std::vector<TfsMonsterChanceEntry> monsters;
  bool bound_to_tile = false;

  bool operator==(const TfsMonsterGroup &) const = default;
};

struct OpaqueSpawnChildXml {
  Position spawn_center;
  std::string raw_xml;

  bool operator==(const OpaqueSpawnChildXml &) const = default;
};

struct OpaqueSpawnXmlStore {
  std::vector<std::string> opaque_root_nodes;
  std::vector<OpaqueSpawnChildXml> opaque_spawn_children;
  std::vector<TfsMonsterGroup> tfs_monster_groups;

  [[nodiscard]] bool empty() const noexcept {
    return opaque_root_nodes.empty() && opaque_spawn_children.empty() &&
           tfs_monster_groups.empty();
  }

  void clear() {
    opaque_root_nodes.clear();
    opaque_spawn_children.clear();
    tfs_monster_groups.clear();
  }

  bool operator==(const OpaqueSpawnXmlStore &) const = default;
};

} // namespace MapEditor::Domain
