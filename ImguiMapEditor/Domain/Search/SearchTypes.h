#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "Domain/Outfit.h"
#include "Domain/Position.h"
#include "Domain/Search/MissingGroundRules.h"

namespace MapEditor::Domain::Search {

/**
 * Bitmask of search categories matching the 10 RME Redux Search modes.
 * Note: Everything intentionally excludes Creature, Pickupable, and
 * MissingGround (1:1 Redux parity).
 */
enum class SearchCategory : uint16_t {
  None          = 0,
  UniqueId      = static_cast<uint16_t>(1u << 0),
  ActionId      = static_cast<uint16_t>(1u << 1),
  Container     = static_cast<uint16_t>(1u << 2),
  Writeable     = static_cast<uint16_t>(1u << 3),
  Teleport      = static_cast<uint16_t>(1u << 4),
  Creature      = static_cast<uint16_t>(1u << 5),
  Pickupable    = static_cast<uint16_t>(1u << 6),
  MissingGround = static_cast<uint16_t>(1u << 7),
  ItemId        = static_cast<uint16_t>(1u << 8),
  Everything    = static_cast<uint16_t>(
      static_cast<uint16_t>(UniqueId) | static_cast<uint16_t>(ActionId) |
      static_cast<uint16_t>(Container) | static_cast<uint16_t>(Writeable) |
      static_cast<uint16_t>(Teleport)),
};

[[nodiscard]] constexpr SearchCategory operator|(SearchCategory a,
                                                 SearchCategory b) noexcept {
  return static_cast<SearchCategory>(static_cast<uint16_t>(a) |
                                     static_cast<uint16_t>(b));
}

[[nodiscard]] constexpr SearchCategory operator&(SearchCategory a,
                                                 SearchCategory b) noexcept {
  return static_cast<SearchCategory>(static_cast<uint16_t>(a) &
                                     static_cast<uint16_t>(b));
}

[[nodiscard]] constexpr SearchCategory operator~(SearchCategory a) noexcept {
  return static_cast<SearchCategory>(~static_cast<uint16_t>(a));
}

constexpr SearchCategory &operator|=(SearchCategory &a,
                                     SearchCategory b) noexcept {
  a = a | b;
  return a;
}

constexpr SearchCategory &operator&=(SearchCategory &a,
                                     SearchCategory b) noexcept {
  a = a & b;
  return a;
}

[[nodiscard]] constexpr bool hasCategory(SearchCategory mask,
                                         SearchCategory flag) noexcept {
  return (static_cast<uint16_t>(mask) & static_cast<uint16_t>(flag)) != 0u;
}

[[nodiscard]] constexpr bool hasAnyCategory(SearchCategory mask) noexcept {
  return static_cast<uint16_t>(mask) != 0u;
}

/**
 * Scope of a map search operation.
 */
enum class SearchScope : uint8_t {
  Map = 0,
  Selection,
};

/**
 * Classification of an individual search match for card layout and badge
 * presentation.
 */
enum class SearchResultKind : uint8_t {
  GenericItem = 0,
  UniqueId,
  ActionId,
  Container,
  Writeable,
  Teleport,
  Creature,
  Pickupable,
  MissingGround,
};

/**
 * Grouping identity for a SearchResultGroup.
 */
enum class GroupKeyKind : uint8_t {
  ServerItemId = 0,
  CreatureName,
  MissingGroundSpawns,
  MissingGroundEmpty,
};

/**
 * Value-only snapshot of an immediate child item inside a matched container.
 */
struct ContainedItemSummary {
  uint32_t item_id = 0;
  uint16_t count = 1;
  bool is_stackable = false;
  bool is_chargeable = false;
  uint16_t subtype = 0;

  [[nodiscard]] constexpr bool
  operator==(const ContainedItemSummary &) const noexcept = default;
};

/**
 * Value-only snapshot of one matched entity (item, creature, or ungrounded
 * tile). Stores zero raw pointers so results remain safe across edits, tab
 * switches, and client reloads.
 */
struct SearchResultEntry {
  Position position{};
  SearchResultKind kind = SearchResultKind::GenericItem;
  uint32_t item_id = 0;
  uint16_t subtype = 0;
  uint64_t entity_instance_id = 0;
  uint16_t unique_id = 0;
  uint16_t action_id = 0;
  std::optional<Position> teleport_destination;
  std::string text;
  std::string subtitle;
  std::string creature_name;
  Domain::Outfit creature_outfit{};
  bool is_npc = false;
  MissingGroundReason missing_ground_reason = MissingGroundReason::None;
  bool is_in_container = false;
  bool is_removed = false;
  std::string parent_container_name;
  std::vector<ContainedItemSummary> container_items;

  [[nodiscard]] bool isCreature() const noexcept {
    return kind == SearchResultKind::Creature || !creature_name.empty();
  }

  [[nodiscard]] bool usesMissingGroundBadge() const noexcept {
    return kind == SearchResultKind::MissingGround && item_id == 0 &&
           creature_name.empty();
  }
};

/**
 * Collapsible group of search matches sharing a common server item ID,
 * creature name, or synthetic Missing Ground bucket.
 */
struct SearchResultGroup {
  GroupKeyKind key_kind = GroupKeyKind::ServerItemId;
  uint32_t item_id = 0;
  uint32_t client_id = 0;
  uint16_t subtype = 0;
  std::string title;
  std::string creature_name;
  Domain::Outfit creature_outfit{};
  bool is_npc = false;
  bool expanded = false;
  std::vector<SearchResultEntry> entries;

  [[nodiscard]] bool isCreatureGroup() const noexcept {
    return key_kind == GroupKeyKind::CreatureName;
  }

  [[nodiscard]] bool usesMissingGroundBadge() const noexcept {
    return key_kind == GroupKeyKind::MissingGroundSpawns ||
           key_kind == GroupKeyKind::MissingGroundEmpty;
  }

  [[nodiscard]] uint32_t sortId() const noexcept {
    if (key_kind == GroupKeyKind::ServerItemId) {
      return item_id;
    }
    if (key_kind == GroupKeyKind::CreatureName) {
      return static_cast<uint32_t>(creature_outfit.lookType);
    }
    return 0;
  }
};

/**
 * Complete value-only specification of a map or selection search.
 * Supports categorical scans, single item/creature lookups, and unbounded
 * "Search Filtered" queries combining arbitrary item IDs and creature names.
 */
struct SearchQuery {
  SearchScope scope = SearchScope::Map;
  SearchCategory categories = SearchCategory::None;
  std::string title;
  std::vector<uint32_t> target_item_ids;
  std::vector<std::string> target_creature_names;

  [[nodiscard]] bool hasItemTargets() const noexcept {
    return !target_item_ids.empty();
  }

  [[nodiscard]] bool hasCreatureTargets() const noexcept {
    return !target_creature_names.empty();
  }

  [[nodiscard]] bool searchesItems() const noexcept {
    constexpr SearchCategory kCategoricalItemMask =
        SearchCategory::UniqueId | SearchCategory::ActionId |
        SearchCategory::Container | SearchCategory::Writeable |
        SearchCategory::Teleport | SearchCategory::Pickupable;
    return hasCategory(categories, kCategoricalItemMask) ||
           !target_item_ids.empty();
  }

  [[nodiscard]] bool searchesCreatures() const noexcept {
    return hasCategory(categories, SearchCategory::Creature) ||
           !target_creature_names.empty();
  }

  [[nodiscard]] bool searchesMissingGround() const noexcept {
    return hasCategory(categories, SearchCategory::MissingGround);
  }

  [[nodiscard]] bool isCreatureOnly() const noexcept {
    return searchesCreatures() && !searchesItems() && !searchesMissingGround();
  }

  [[nodiscard]] bool isEmpty() const noexcept {
    return categories == SearchCategory::None && target_item_ids.empty() &&
           target_creature_names.empty();
  }
};

/**
 * Incremental progress snapshot for a time-sliced map or selection scan.
 */
struct SearchProgress {
  bool active = false;
  size_t units_processed = 0;
  size_t total_units = 0;
  size_t matches_found = 0;

  [[nodiscard]] float fraction() const noexcept {
    if (total_units == 0) {
      return active ? 0.0f : 1.0f;
    }
    if (units_processed >= total_units) {
      return 1.0f;
    }
    return static_cast<float>(units_processed) /
           static_cast<float>(total_units);
  }

  constexpr void reset() noexcept {
    active = false;
    units_processed = 0;
    total_units = 0;
    matches_found = 0;
  }
};

} // namespace MapEditor::Domain::Search
