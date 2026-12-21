#pragma once

#include "../Position.h"
#include <cstdint>
#include <optional>
#include <string>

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
  uint32_t beds = 0;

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

} // namespace MapEditor::Domain::History
