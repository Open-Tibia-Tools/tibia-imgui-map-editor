#pragma once
#include "Domain/Position.h"
#include <compare>
#include <cstdint>
#include <functional>

namespace MapEditor::Domain::Selection {

/**
 * Type of entity that can be selected.
 */
enum class EntityType : uint8_t {
  Ground = 0,
  Item = 1,
  Creature = 2,
  Spawn = 3
};

/**
 * Pointer-free canonical identifier for a selectable entity on the map.
 *
 * stack_index semantics:
 * - Ground:   always 0 (at most one ground per tile)
 * - Item:     zero-based index in tile->getItems()
 * - Creature: always 0 (at most one creature per tile)
 * - Spawn:    always 0 (at most one spawn per tile)
 */
struct EntityId {
  Position position{-1, -1, -1};
  EntityType type = EntityType::Item;
  uint32_t stack_index = 0;

  EntityId() = default;
  EntityId(const Position &pos, EntityType entity_type,
           uint32_t index = 0) noexcept
      : position(pos), type(entity_type), stack_index(index) {}

  bool operator==(const EntityId &other) const noexcept {
    return position == other.position && type == other.type &&
           stack_index == other.stack_index;
  }

  std::strong_ordering operator<=>(const EntityId &other) const noexcept {
    if (auto cmp = position.z <=> other.position.z; cmp != 0)
      return cmp;
    if (auto cmp = position.y <=> other.position.y; cmp != 0)
      return cmp;
    if (auto cmp = position.x <=> other.position.x; cmp != 0)
      return cmp;
    if (auto cmp = static_cast<uint8_t>(type) <=>
                   static_cast<uint8_t>(other.type);
        cmp != 0)
      return cmp;
    return stack_index <=> other.stack_index;
  }

  /**
   * Compute a well-mixed 64-bit hash for use in hash tables.
   */
  [[nodiscard]] uint64_t hash() const noexcept {
    auto mix = [](uint64_t v) noexcept -> uint64_t {
      v += 0x9e3779b97f4a7c15ULL;
      v = (v ^ (v >> 30)) * 0xbf58476d1ce4e5b9ULL;
      v = (v ^ (v >> 27)) * 0x94d049bb133111ebULL;
      return v ^ (v >> 31);
    };
    const uint64_t xy =
        (static_cast<uint64_t>(static_cast<uint32_t>(position.x)) << 32) |
        static_cast<uint64_t>(static_cast<uint32_t>(position.y));
    const uint64_t z_type_idx =
        (static_cast<uint64_t>(static_cast<uint16_t>(position.z)) << 48) |
        (static_cast<uint64_t>(static_cast<uint8_t>(type)) << 32) |
        static_cast<uint64_t>(stack_index);
    return mix(xy) ^ mix(z_type_idx + 0x517cc1b727220a95ULL);
  }
};

/**
 * A single selection entry referencing one map entity strictly by value.
 * Stores NO raw pointers so undo/redo and map mutations can never dangle.
 */
struct SelectionEntry {
  EntityId id;
  uint16_t item_id = 0; // Cached server ID for Ground/Item entries

  SelectionEntry() = default;

  SelectionEntry(const EntityId &entity_id, uint32_t server_id = 0) noexcept
      : id(entity_id), item_id(static_cast<uint16_t>(server_id)) {}

  [[nodiscard]] bool isValid() const noexcept { return id.position.isValid(); }

  static SelectionEntry invalid() noexcept { return SelectionEntry{}; }

  static SelectionEntry forGround(const Position &pos,
                                  uint32_t item_id = 0) noexcept {
    return SelectionEntry{EntityId{pos, EntityType::Ground, 0}, item_id};
  }

  static SelectionEntry forItem(const Position &pos, uint32_t stack_index,
                                uint32_t item_id = 0) noexcept {
    return SelectionEntry{EntityId{pos, EntityType::Item, stack_index},
                          item_id};
  }

  static SelectionEntry forCreature(const Position &pos) noexcept {
    return SelectionEntry{EntityId{pos, EntityType::Creature, 0}, 0};
  }

  static SelectionEntry forSpawn(const Position &pos) noexcept {
    return SelectionEntry{EntityId{pos, EntityType::Spawn, 0}, 0};
  }

  bool operator==(const SelectionEntry &other) const noexcept {
    return id == other.id;
  }

  bool operator!=(const SelectionEntry &other) const noexcept {
    return !(*this == other);
  }

  [[nodiscard]] const Position &getPosition() const noexcept {
    return id.position;
  }

  [[nodiscard]] EntityType getType() const noexcept { return id.type; }

  [[nodiscard]] uint32_t getStackIndex() const noexcept {
    return id.stack_index;
  }
};

/**
 * Hash functor for EntityId in unordered / flat hash containers.
 */
struct EntityIdHash {
  size_t operator()(const EntityId &id) const noexcept {
    return static_cast<size_t>(id.hash());
  }
};

/**
 * Hash functor for SelectionEntry in unordered / flat hash containers.
 */
struct SelectionEntryHash {
  size_t operator()(const SelectionEntry &entry) const noexcept {
    return static_cast<size_t>(entry.id.hash());
  }
};

/**
 * Convert EntityType to string for debugging.
 */
inline const char *entityTypeToString(EntityType type) noexcept {
  switch (type) {
  case EntityType::Ground:
    return "Ground";
  case EntityType::Item:
    return "Item";
  case EntityType::Creature:
    return "Creature";
  case EntityType::Spawn:
    return "Spawn";
  default:
    return "Unknown";
  }
}

} // namespace MapEditor::Domain::Selection

namespace std {
template <> struct hash<MapEditor::Domain::Selection::EntityId> {
  size_t operator()(
      const MapEditor::Domain::Selection::EntityId &id) const noexcept {
    return static_cast<size_t>(id.hash());
  }
};

template <> struct hash<MapEditor::Domain::Selection::SelectionEntry> {
  size_t operator()(
      const MapEditor::Domain::Selection::SelectionEntry &entry) const noexcept {
    return static_cast<size_t>(entry.id.hash());
  }
};
} // namespace std
