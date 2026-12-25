#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>

#include "Domain/Search/SearchTypes.h"

namespace MapEditor::Domain::Search {

/**
 * 15 OR-combined item/entity type filters in FindItemDialog.
 * When empty (bits == 0), all types pass. Otherwise any matching bit passes.
 */
struct FindItemTypeFilter {
  enum class Flag : uint32_t {
    None        = 0,
    Depot       = 1u << 0,
    Mailbox     = 1u << 1,
    TrashHolder = 1u << 2,
    Container   = 1u << 3,
    Door        = 1u << 4,
    MagicField  = 1u << 5,
    Teleport    = 1u << 6,
    Bed         = 1u << 7,
    Key         = 1u << 8,
    Podium      = 1u << 9,
    Weapon      = 1u << 10,
    Ammo        = 1u << 11,
    Armor       = 1u << 12,
    Rune        = 1u << 13,
    Creature    = 1u << 14,
  };

  static constexpr size_t kFlagCount = 15;
  static constexpr uint32_t kValidMask = (1u << kFlagCount) - 1u;

  uint32_t bits = 0;

  [[nodiscard]] constexpr bool any() const noexcept { return bits != 0u; }
  [[nodiscard]] constexpr bool empty() const noexcept { return bits == 0u; }
  constexpr void clear() noexcept { bits = 0u; }

  [[nodiscard]] constexpr bool has(Flag flag) const noexcept {
    return (bits & static_cast<uint32_t>(flag)) != 0u;
  }

  constexpr void set(Flag flag, bool enabled = true) noexcept {
    const uint32_t mask = static_cast<uint32_t>(flag);
    if (enabled) {
      bits |= mask;
    } else {
      bits &= ~mask;
    }
  }

  constexpr void toggle(Flag flag) noexcept {
    bits ^= static_cast<uint32_t>(flag);
  }

  [[nodiscard]] constexpr bool
  matchesAnyOf(FindItemTypeFilter query) const noexcept {
    return !query.any() || (bits & query.bits) != 0u;
  }

  [[nodiscard]] static constexpr FindItemTypeFilter
  fromRaw(uint32_t raw) noexcept {
    return FindItemTypeFilter{.bits = raw & kValidMask};
  }

  [[nodiscard]] constexpr bool
  operator==(const FindItemTypeFilter &) const noexcept = default;
};

[[nodiscard]] constexpr FindItemTypeFilter::Flag
operator|(FindItemTypeFilter::Flag a, FindItemTypeFilter::Flag b) noexcept {
  return static_cast<FindItemTypeFilter::Flag>(static_cast<uint32_t>(a) |
                                               static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr FindItemTypeFilter::Flag
operator&(FindItemTypeFilter::Flag a, FindItemTypeFilter::Flag b) noexcept {
  return static_cast<FindItemTypeFilter::Flag>(static_cast<uint32_t>(a) &
                                               static_cast<uint32_t>(b));
}

/**
 * Visual subgrouping for the 22 AND-combined property checkboxes in
 * FindItemDialog (7 Property + 7 Interaction + 8 Visual).
 */
enum class FindItemPropertyGroup : uint8_t {
  Property = 0,
  Interaction,
  Visual,
};

/**
 * 22 AND-combined item attribute/flag filters in FindItemDialog.
 * All checked bits must be present on a candidate item; checking any bit
 * excludes creature rows (whose property bits are 0).
 */
struct FindItemPropertyFilter {
  enum class Flag : uint32_t {
    None            = 0,
    // Property subgroup (7)
    Unpassable      = 1u << 0,
    Unmovable       = 1u << 1,
    BlockMissiles   = 1u << 2,
    BlockPathfinder = 1u << 3,
    HasElevation    = 1u << 4,
    FloorChange     = 1u << 5,
    FullTile        = 1u << 6,
    // Interaction subgroup (7)
    Readable        = 1u << 7,
    Writeable       = 1u << 8,
    Pickupable      = 1u << 9,
    ForceUse        = 1u << 10,
    DistRead        = 1u << 11,
    Rotatable       = 1u << 12,
    Hangable        = 1u << 13,
    // Visual subgroup (8)
    HasLight        = 1u << 14,
    Animation       = 1u << 15,
    AlwaysTop       = 1u << 16,
    IgnoreLook      = 1u << 17,
    HasCharges      = 1u << 18,
    ClientCharges   = 1u << 19,
    Decays          = 1u << 20,
    HasSpeed        = 1u << 21,
  };

  static constexpr size_t kFlagCount = 22;
  static constexpr uint32_t kValidMask = (1u << kFlagCount) - 1u;

  uint32_t bits = 0;

  [[nodiscard]] constexpr bool any() const noexcept { return bits != 0u; }
  [[nodiscard]] constexpr bool empty() const noexcept { return bits == 0u; }
  constexpr void clear() noexcept { bits = 0u; }

  [[nodiscard]] constexpr bool has(Flag flag) const noexcept {
    return (bits & static_cast<uint32_t>(flag)) != 0u;
  }

  constexpr void set(Flag flag, bool enabled = true) noexcept {
    const uint32_t mask = static_cast<uint32_t>(flag);
    if (enabled) {
      bits |= mask;
    } else {
      bits &= ~mask;
    }
  }

  constexpr void toggle(Flag flag) noexcept {
    bits ^= static_cast<uint32_t>(flag);
  }

  [[nodiscard]] constexpr bool
  matchesAllOf(FindItemPropertyFilter query) const noexcept {
    return (bits & query.bits) == query.bits;
  }

  [[nodiscard]] static constexpr FindItemPropertyFilter
  fromRaw(uint32_t raw) noexcept {
    return FindItemPropertyFilter{.bits = raw & kValidMask};
  }

  [[nodiscard]] constexpr bool
  operator==(const FindItemPropertyFilter &) const noexcept = default;
};

[[nodiscard]] constexpr FindItemPropertyFilter::Flag
operator|(FindItemPropertyFilter::Flag a,
          FindItemPropertyFilter::Flag b) noexcept {
  return static_cast<FindItemPropertyFilter::Flag>(static_cast<uint32_t>(a) |
                                                   static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr FindItemPropertyFilter::Flag
operator&(FindItemPropertyFilter::Flag a,
          FindItemPropertyFilter::Flag b) noexcept {
  return static_cast<FindItemPropertyFilter::Flag>(static_cast<uint32_t>(a) &
                                                   static_cast<uint32_t>(b));
}

struct FindItemTypeFilterDescriptor {
  FindItemTypeFilter::Flag flag;
  std::string_view label;
};

struct FindItemPropertyFilterDescriptor {
  FindItemPropertyFilter::Flag flag;
  FindItemPropertyGroup group;
  std::string_view label;
};

inline constexpr std::array<FindItemTypeFilterDescriptor,
                            FindItemTypeFilter::kFlagCount>
    kFindItemTypeFilterDescriptors{{
        {FindItemTypeFilter::Flag::Depot, "Depot"},
        {FindItemTypeFilter::Flag::Mailbox, "Mailbox"},
        {FindItemTypeFilter::Flag::TrashHolder, "Trash Holder"},
        {FindItemTypeFilter::Flag::Container, "Container"},
        {FindItemTypeFilter::Flag::Door, "Door"},
        {FindItemTypeFilter::Flag::MagicField, "Magic Field"},
        {FindItemTypeFilter::Flag::Teleport, "Teleport"},
        {FindItemTypeFilter::Flag::Bed, "Bed"},
        {FindItemTypeFilter::Flag::Key, "Key"},
        {FindItemTypeFilter::Flag::Podium, "Podium"},
        {FindItemTypeFilter::Flag::Weapon, "Weapon"},
        {FindItemTypeFilter::Flag::Ammo, "Ammo"},
        {FindItemTypeFilter::Flag::Armor, "Armor"},
        {FindItemTypeFilter::Flag::Rune, "Rune"},
        {FindItemTypeFilter::Flag::Creature, "Creature"},
    }};

inline constexpr std::array<FindItemPropertyFilterDescriptor,
                            FindItemPropertyFilter::kFlagCount>
    kFindItemPropertyFilterDescriptors{{
        {FindItemPropertyFilter::Flag::Unpassable,
         FindItemPropertyGroup::Property, "Unpassable"},
        {FindItemPropertyFilter::Flag::Unmovable,
         FindItemPropertyGroup::Property, "Unmovable"},
        {FindItemPropertyFilter::Flag::BlockMissiles,
         FindItemPropertyGroup::Property, "Block Missiles"},
        {FindItemPropertyFilter::Flag::BlockPathfinder,
         FindItemPropertyGroup::Property, "Block Pathfinder"},
        {FindItemPropertyFilter::Flag::HasElevation,
         FindItemPropertyGroup::Property, "Has Elevation"},
        {FindItemPropertyFilter::Flag::FloorChange,
         FindItemPropertyGroup::Property, "Floor Change"},
        {FindItemPropertyFilter::Flag::FullTile,
         FindItemPropertyGroup::Property, "Full Tile"},
        {FindItemPropertyFilter::Flag::Readable,
         FindItemPropertyGroup::Interaction, "Readable"},
        {FindItemPropertyFilter::Flag::Writeable,
         FindItemPropertyGroup::Interaction, "Writeable"},
        {FindItemPropertyFilter::Flag::Pickupable,
         FindItemPropertyGroup::Interaction, "Pickupable"},
        {FindItemPropertyFilter::Flag::ForceUse,
         FindItemPropertyGroup::Interaction, "Force Use"},
        {FindItemPropertyFilter::Flag::DistRead,
         FindItemPropertyGroup::Interaction, "Dist Read"},
        {FindItemPropertyFilter::Flag::Rotatable,
         FindItemPropertyGroup::Interaction, "Rotatable"},
        {FindItemPropertyFilter::Flag::Hangable,
         FindItemPropertyGroup::Interaction, "Hangable"},
        {FindItemPropertyFilter::Flag::HasLight, FindItemPropertyGroup::Visual,
         "Has Light"},
        {FindItemPropertyFilter::Flag::Animation, FindItemPropertyGroup::Visual,
         "Animation"},
        {FindItemPropertyFilter::Flag::AlwaysTop, FindItemPropertyGroup::Visual,
         "Always Top"},
        {FindItemPropertyFilter::Flag::IgnoreLook,
         FindItemPropertyGroup::Visual, "Ignore Look"},
        {FindItemPropertyFilter::Flag::HasCharges,
         FindItemPropertyGroup::Visual, "Has Charges"},
        {FindItemPropertyFilter::Flag::ClientCharges,
         FindItemPropertyGroup::Visual, "Client Charges"},
        {FindItemPropertyFilter::Flag::Decays, FindItemPropertyGroup::Visual,
         "Decays"},
        {FindItemPropertyFilter::Flag::HasSpeed, FindItemPropertyGroup::Visual,
         "Has Speed"},
    }};

/**
 * Action button set displayed in FindItemDialog footer.
 */
enum class FindItemActionSet : uint8_t {
  SearchAndSelect = 0,
  ConfirmOnly,
};

/**
 * Primary default CTA highlighted and triggered by Enter in SearchAndSelect
 * mode.
 */
enum class FindItemDefaultAction : uint8_t {
  SearchMap = 0,
  SelectItem,
};

/**
 * Sort key shared by FindItemDialog catalog views and SearchResultsPanel.
 */
enum class FindItemSortKey : uint8_t {
  Default = 0,
  ById,
  ByName,
};

/**
 * Sort direction shared by FindItemDialog catalog views and SearchResultsPanel.
 */
enum class FindItemSortDir : uint8_t {
  Ascending = 0,
  Descending,
};

/**
 * Pointer-free selection identity in FindItemDialog:
 * - std::monostate: no selection
 * - uint32_t: item server ID
 * - std::string: lowercase creature name
 */
using FindItemSelectionKey = std::variant<std::monostate, uint32_t, std::string>;

[[nodiscard]] inline bool
hasSelection(const FindItemSelectionKey &key) noexcept {
  return !std::holds_alternative<std::monostate>(key);
}

[[nodiscard]] inline bool
isItemSelection(const FindItemSelectionKey &key) noexcept {
  return std::holds_alternative<uint32_t>(key);
}

[[nodiscard]] inline bool
isCreatureSelection(const FindItemSelectionKey &key) noexcept {
  return std::holds_alternative<std::string>(key);
}

/**
 * Query state passed to ItemCatalogService to filter and rank catalog entries.
 */
struct FindItemQuery {
  std::string text;
  FindItemTypeFilter type_filter{};
  FindItemPropertyFilter prop_filter{};
  FindItemSortKey sort_key = FindItemSortKey::Default;
  FindItemSortDir sort_dir = FindItemSortDir::Ascending;
  bool include_creatures = true;

  [[nodiscard]] bool hasAnyFilter() const noexcept {
    return type_filter.any() || prop_filter.any();
  }

  [[nodiscard]] bool hasAnyCriteria() const noexcept {
    return !text.empty() || hasAnyFilter();
  }

  constexpr void clearFilters() noexcept {
    type_filter.clear();
    prop_filter.clear();
  }

  [[nodiscard]] bool operator==(const FindItemQuery &) const noexcept = default;
};

/**
 * Designated-initializer options struct for opening FindItemDialog in either
 * full search/select mode or reusable item-picker mode.
 */
struct FindItemOpenOptions {
  std::string window_title = "Search for Item";
  FindItemActionSet action_set = FindItemActionSet::SearchAndSelect;
  FindItemDefaultAction default_action = FindItemDefaultAction::SearchMap;
  SearchScope search_scope = SearchScope::Map;
  bool only_pickupables = false;
  bool include_creatures = true;
};

} // namespace MapEditor::Domain::Search
