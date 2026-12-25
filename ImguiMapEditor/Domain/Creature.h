#pragma once
#include "Outfit.h"
#include "Position.h"
#include <cstdint>
#include <string>
#include <vector>

namespace MapEditor {
namespace Domain {

struct CreatureAlternative {
  std::string name;
  uint32_t weight = 0;
  int32_t spawn_time = 60;
  int32_t direction = 2;

  bool operator==(const CreatureAlternative &) const = default;
};

/**
 * Represents a creature placed on a tile.
 * Stored directly on tiles (like RME), not as offsets from spawn.
 */
struct Creature {
  std::string name;
  int32_t spawn_time = 60; // Respawn time in seconds
  int32_t direction = 2;   // 0=North, 1=East, 2=South, 3=West (default: South)
  bool is_npc = false;
  uint32_t weight = 0;
  std::vector<CreatureAlternative> alternatives;
  Outfit outfit;

  // Position is stored for standalone creature operations (e.g., brush
  // placement) When on a tile, the tile's position is authoritative
  int32_t x = 0, y = 0, z = 0;

  // Selection state for visual feedback during rendering
  // mutable because selection doesn't affect logical constness
  mutable bool selected = false;

  void setPosition(const Position &pos) {
    x = pos.x;
    y = pos.y;
    z = pos.z;
  }

  void setOutfit(const Outfit &o) { outfit = o; }
  void setName(const std::string &n) { name = n; }

  // Selection accessors (like RME's Creature class)
  // const because selection is visual-only state
  bool isSelected() const { return selected; }
  void select() const { selected = true; }
  void deselect() const { selected = false; }

  // ABA-proof per-tile monotonic identity (0 when unstamped/copied)
  [[nodiscard]] uint64_t getInstanceId() const noexcept { return instance_id_; }
  void setInstanceId(uint64_t id) noexcept { instance_id_ = id; }

  Creature() = default;
  Creature(const Creature &other)
      : name(other.name), spawn_time(other.spawn_time),
        direction(other.direction), is_npc(other.is_npc),
        weight(other.weight), alternatives(other.alternatives),
        outfit(other.outfit), x(other.x), y(other.y), z(other.z),
        selected(other.selected), instance_id_(0) {}
  Creature &operator=(const Creature &other) {
    if (this != &other) {
      name = other.name;
      spawn_time = other.spawn_time;
      direction = other.direction;
      is_npc = other.is_npc;
      weight = other.weight;
      alternatives = other.alternatives;
      outfit = other.outfit;
      x = other.x;
      y = other.y;
      z = other.z;
      selected = other.selected;
      instance_id_ = 0;
    }
    return *this;
  }
  Creature(Creature &&) noexcept = default;
  Creature &operator=(Creature &&) noexcept = default;

  explicit Creature(const std::string &creature_name, int32_t time = 60,
                    int32_t dir = 2, bool npc = false)
      : name(creature_name), spawn_time(time), direction(dir), is_npc(npc) {}

private:
  uint64_t instance_id_ = 0;
};

} // namespace Domain
} // namespace MapEditor
