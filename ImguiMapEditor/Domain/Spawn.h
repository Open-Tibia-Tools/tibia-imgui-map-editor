#pragma once
#include "Position.h"
#include <cstdint>
#include <string>

namespace MapEditor {
namespace Domain {

enum class SpawnKind : uint8_t {
  None = 0,
  Monster = 1 << 0,
  Npc = 1 << 1
};

inline constexpr SpawnKind operator|(SpawnKind a, SpawnKind b) noexcept {
  return static_cast<SpawnKind>(static_cast<uint8_t>(a) |
                                static_cast<uint8_t>(b));
}

inline constexpr SpawnKind operator&(SpawnKind a, SpawnKind b) noexcept {
  return static_cast<SpawnKind>(static_cast<uint8_t>(a) &
                                static_cast<uint8_t>(b));
}

inline constexpr SpawnKind &operator|=(SpawnKind &a, SpawnKind b) noexcept {
  a = a | b;
  return a;
}

inline constexpr bool hasFlag(SpawnKind mask, SpawnKind flag) noexcept {
  return (static_cast<uint8_t>(mask) & static_cast<uint8_t>(flag)) != 0;
}

/**
 * Represents a spawn point on the map.
 *
 * The spawn stores only the center position and radius.
 * Creatures are stored directly on tiles (per-tile storage like RME).
 * When saving, the SpawnXmlWriter scans tiles within radius to find creatures.
 */
struct Spawn {
  Position position;
  int32_t radius;
  SpawnKind kinds = SpawnKind::Monster | SpawnKind::Npc;
  int32_t npc_radius = 0;

  // Selection state for visual feedback during rendering
  // mutable because selection doesn't affect logical constness
  mutable bool selected = false;

  Spawn(Position pos = Position(), int32_t r = 0,
        SpawnKind k = SpawnKind::Monster | SpawnKind::Npc, int32_t nr = 0)
      : position(pos), radius(r), kinds(k), npc_radius(nr) {}
  Spawn(const Spawn &other)
      : position(other.position), radius(other.radius), kinds(other.kinds),
        npc_radius(other.npc_radius), selected(other.selected),
        instance_id_(0) {}
  Spawn &operator=(const Spawn &other) {
    if (this != &other) {
      position = other.position;
      radius = other.radius;
      kinds = other.kinds;
      npc_radius = other.npc_radius;
      selected = other.selected;
      instance_id_ = 0;
    }
    return *this;
  }
  Spawn(Spawn &&) noexcept = default;
  Spawn &operator=(Spawn &&) noexcept = default;

  [[nodiscard]] uint64_t getInstanceId() const noexcept { return instance_id_; }
  void setInstanceId(uint64_t id) noexcept { instance_id_ = id; }

  [[nodiscard]] bool hasMonsters() const noexcept {
    return hasFlag(kinds, SpawnKind::Monster);
  }
  [[nodiscard]] bool hasNpcs() const noexcept {
    return hasFlag(kinds, SpawnKind::Npc);
  }
  [[nodiscard]] int32_t effectiveRadius(bool npc = false) const noexcept {
    if (npc) {
      return npc_radius > 0 ? npc_radius : radius;
    }
    return radius > 0 ? radius : npc_radius;
  }

  // Selection accessors (like RME's Spawn class)
  // const because selection is visual-only state
  bool isSelected() const { return selected; }
  void select() const { selected = true; }
  void deselect() const { selected = false; }

private:
  uint64_t instance_id_ = 0;
};

} // namespace Domain
} // namespace MapEditor
