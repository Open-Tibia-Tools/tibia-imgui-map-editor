#pragma once
#include "BitmaskEnum.h"
#include "EntityInstanceToken.h"
#include "Position.h"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace MapEditor {
namespace Domain {

enum class SpawnKind : uint8_t {
  None = 0,
  Monster = 1 << 0,
  Npc = 1 << 1
};

template <> struct EnableBitmaskOperators<SpawnKind> : std::true_type {};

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
  Spawn(const Spawn &) = default;
  Spawn &operator=(const Spawn &) = default;
  Spawn(Spawn &&) noexcept = default;
  Spawn &operator=(Spawn &&) noexcept = default;

  [[nodiscard]] uint64_t getInstanceId() const noexcept {
    return instance_id_.value;
  }
  void setInstanceId(uint64_t id) noexcept { instance_id_.value = id; }

  [[nodiscard]] bool hasMonsters() const noexcept {
    return hasFlag(kinds, SpawnKind::Monster);
  }
  [[nodiscard]] bool hasNpcs() const noexcept {
    return hasFlag(kinds, SpawnKind::Npc);
  }
  [[nodiscard]] bool isMonsterOnly() const noexcept {
    return hasMonsters() && !hasNpcs();
  }
  [[nodiscard]] bool isNpcOnly() const noexcept {
    return hasNpcs() && !hasMonsters();
  }
  [[nodiscard]] bool isDualKind() const noexcept {
    return hasMonsters() && hasNpcs();
  }
  [[nodiscard]] int32_t maxFiniteRadius() const noexcept {
    return std::max<int32_t>(0, std::max(radius, npc_radius));
  }
  [[nodiscard]] static constexpr bool isValidRadius(int32_t r) noexcept {
    return r >= 1;
  }
  [[nodiscard]] static inline bool
  isWithinRadius(int32_t r, int32_t dx, int32_t dy) noexcept {
    if (r < 0) {
      return false;
    }
    return std::abs(dx) <= r && std::abs(dy) <= r;
  }
  [[nodiscard]] int32_t effectiveRadius(bool npc = false,
                                        bool splitSpawns = false) const noexcept {
    if (npc) {
      if (splitSpawns && !hasNpcs()) {
        return 0;
      }
      return npc_radius != 0 ? npc_radius : radius;
    }
    if (splitSpawns && !hasMonsters()) {
      return 0;
    }
    return radius != 0 ? radius : npc_radius;
  }

  // Selection accessors (like RME's Spawn class)
  // const because selection is visual-only state
  bool isSelected() const { return selected; }
  void select() const { selected = true; }
  void deselect() const { selected = false; }

private:
  EntityInstanceToken instance_id_;
};

} // namespace Domain
} // namespace MapEditor
