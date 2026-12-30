#pragma once

#include "Domain/MapFormatProfile.h"
#include "Domain/Position.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::Domain::History {

struct WaypointDelta {
  std::string name;
  std::optional<Position> before;
  std::optional<Position> after;

  [[nodiscard]] bool changed() const noexcept { return before != after; }
  [[nodiscard]] size_t memsize() const noexcept {
    return sizeof(*this) + name.capacity();
  }
};

struct TownState {
  std::string name;
  Position temple_position;

  bool operator==(const TownState &) const = default;
};

struct TownDelta {
  uint32_t id = 0;
  std::optional<TownState> before;
  std::optional<TownState> after;

  [[nodiscard]] bool changed() const noexcept { return before != after; }
  [[nodiscard]] size_t memsize() const noexcept {
    return sizeof(*this) + (before ? before->name.capacity() : 0) +
           (after ? after->name.capacity() : 0);
  }
};

struct HouseExitDelta {
  uint32_t house_id = 0;
  Position before;
  Position after;

  [[nodiscard]] bool changed() const noexcept { return before != after; }
  [[nodiscard]] size_t memsize() const noexcept { return sizeof(*this); }
};

struct HouseSnapshot {
  uint32_t id = 0;
  std::string name;
  Position entry_position;
  uint32_t rent = 0;
  uint32_t town_id = 0;
  bool is_guildhall = false;
  uint32_t client_id = 0;
  std::optional<int32_t> beds;

  bool operator==(const HouseSnapshot &) const = default;
};

struct HouseLifecycleDelta {
  uint32_t house_id = 0;
  std::optional<HouseSnapshot> before;
  std::optional<HouseSnapshot> after;

  [[nodiscard]] bool changed() const noexcept { return before != after; }
  [[nodiscard]] size_t memsize() const noexcept {
    return sizeof(*this) + (before ? before->name.capacity() : 0) +
           (after ? after->name.capacity() : 0);
  }
};

struct MapPropertiesSnapshot {
  std::vector<std::string> descriptions;
  std::string house_file;
  std::string spawn_file;
  std::string monster_file;
  std::string npc_file;
  std::string zone_file;
  std::string waypoint_file;
  MapFormatProfile format_profile;
  uint32_t items_major_version = 0;
  uint32_t items_minor_version = 0;

  [[nodiscard]] bool operator==(const MapPropertiesSnapshot &) const = default;
  [[nodiscard]] size_t memsize() const noexcept {
    size_t bytes = sizeof(*this) +
                   descriptions.capacity() * sizeof(std::string) +
                   house_file.capacity() + spawn_file.capacity() +
                   monster_file.capacity() + npc_file.capacity() +
                   zone_file.capacity() + waypoint_file.capacity() +
                   format_profile.spawn_codec_id.capacity() +
                   format_profile.zone_system_id.capacity();
    for (const auto &desc : descriptions) {
      bytes += desc.capacity();
    }
    return bytes;
  }
};

struct MapPropertiesDelta {
  MapPropertiesSnapshot before;
  MapPropertiesSnapshot after;

  [[nodiscard]] bool changed() const noexcept { return before != after; }
  [[nodiscard]] size_t memsize() const noexcept {
    return sizeof(*this) + before.memsize() + after.memsize();
  }
};

struct MapSizeDelta {
  uint16_t before_width = 0;
  uint16_t before_height = 0;
  uint16_t after_width = 0;
  uint16_t after_height = 0;

  [[nodiscard]] bool changed() const noexcept {
    return before_width != after_width || before_height != after_height;
  }
  [[nodiscard]] size_t memsize() const noexcept { return sizeof(*this); }
};

} // namespace MapEditor::Domain::History
