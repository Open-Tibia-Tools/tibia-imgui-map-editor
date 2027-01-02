#pragma once

#include "Core/Tooltips/TooltipCardModel.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

namespace MapEditor::Core::Tooltips {

inline constexpr uint8_t kMinMapCardSlot = 1u;
inline constexpr uint8_t kMaxMapCardSlot = 99u;

struct MapCardSlotDescriptor {
  uint8_t slot = 0;
  std::string_view key;
  std::string_view label;
  TooltipCardAccent accent = TooltipCardAccent::Default;
};

namespace BuiltinMapCardSlots {

inline constexpr uint8_t kItems = 1u;
inline constexpr uint8_t kText = 2u;
inline constexpr uint8_t kTeleports = 3u;
inline constexpr uint8_t kContainers = 4u;
inline constexpr uint8_t kDoors = 5u;
inline constexpr uint8_t kDepots = 6u;
inline constexpr uint8_t kHouses = 7u;
inline constexpr uint8_t kZones = 8u;
inline constexpr uint8_t kWaypoints = 9u;
inline constexpr uint8_t kTowns = 10u;

inline constexpr std::array<MapCardSlotDescriptor, 10> kBuiltinMapCardSlots{{
    {kItems, "items", "Items (AID / UID)", TooltipCardAccent::Item},
    {kText, "text", "Text & Books", TooltipCardAccent::Text},
    {kTeleports, "teleports", "Teleports", TooltipCardAccent::Teleport},
    {kContainers, "containers", "Containers", TooltipCardAccent::Item},
    {kDoors, "doors", "Doors", TooltipCardAccent::Door},
    {kDepots, "depots", "Depots", TooltipCardAccent::Depot},
    {kHouses, "houses", "Houses & Guildhalls", TooltipCardAccent::House},
    {kZones, "zones", "Zones", TooltipCardAccent::Zone},
    {kWaypoints, "waypoints", "Waypoints", TooltipCardAccent::Waypoint},
    {kTowns, "towns", "Town Temples", TooltipCardAccent::TownTemple},
}};

} // namespace BuiltinMapCardSlots

struct MapCardFilterState {
  static constexpr uint8_t kLoSlotLimit = 63u;
  static_assert(kLoSlotLimit < 64u);
  static constexpr uint64_t kAllLoMask = (uint64_t{1} << 63) - 1u;
  static constexpr uint64_t kAllHiMask = (uint64_t{1} << 36) - 1u;

  uint64_t lo_mask = kAllLoMask; // slots 1..63  -> bits 0..62
  uint64_t hi_mask = kAllHiMask; // slots 64..99 -> bits 0..35

  [[nodiscard]] constexpr bool
  operator==(const MapCardFilterState &) const noexcept = default;

  [[nodiscard]] constexpr bool isSlotEnabled(uint8_t slot) const noexcept {
    if (slot == 0u) {
      return true;
    }
    if (slot > kMaxMapCardSlot) {
      return false;
    }
    if (slot <= kLoSlotLimit) {
      return (lo_mask & (uint64_t{1} << (slot - 1u))) != 0u;
    }
    return (hi_mask & (uint64_t{1} << (slot - 64u))) != 0u;
  }

  constexpr void setSlotEnabled(uint8_t slot, bool enabled) noexcept {
    if (slot < kMinMapCardSlot || slot > kMaxMapCardSlot) {
      return;
    }
    if (slot <= kLoSlotLimit) {
      const uint64_t bit = uint64_t{1} << (slot - 1u);
      lo_mask = enabled ? (lo_mask | bit) : (lo_mask & ~bit);
    } else {
      const uint64_t bit = uint64_t{1} << (slot - 64u);
      hi_mask = enabled ? (hi_mask | bit) : (hi_mask & ~bit);
    }
  }

  constexpr bool toggleSlot(uint8_t slot) noexcept {
    if (slot < kMinMapCardSlot || slot > kMaxMapCardSlot) {
      return false;
    }
    const bool next = !isSlotEnabled(slot);
    setSlotEnabled(slot, next);
    return next;
  }

  constexpr void setAll(bool enabled) noexcept {
    lo_mask = enabled ? kAllLoMask : 0u;
    hi_mask = enabled ? kAllHiMask : 0u;
  }

  [[nodiscard]] constexpr bool
  anyEnabledInRange(uint8_t first, uint8_t last) const noexcept {
    const uint8_t lo = std::max(first, kMinMapCardSlot);
    const uint8_t hi = std::min(last, kMaxMapCardSlot);
    if (lo > hi) {
      return false;
    }
    if (lo <= kLoSlotLimit) {
      const uint8_t lo_end = std::min(hi, kLoSlotLimit);
      const uint8_t count = static_cast<uint8_t>(lo_end - lo + 1u);
      const uint64_t width_mask = (uint64_t{1} << count) - 1u;
      const uint64_t range_mask = width_mask << (lo - 1u);
      if ((lo_mask & range_mask) != 0u) {
        return true;
      }
    }
    if (hi > kLoSlotLimit) {
      const uint8_t hi_start =
          (lo > kLoSlotLimit) ? lo : static_cast<uint8_t>(kLoSlotLimit + 1u);
      const uint8_t count = static_cast<uint8_t>(hi - hi_start + 1u);
      const uint64_t width_mask = (uint64_t{1} << count) - 1u;
      const uint64_t range_mask = width_mask << (hi_start - 64u);
      if ((hi_mask & range_mask) != 0u) {
        return true;
      }
    }
    return false;
  }
};

struct MapCardChordHudState {
  bool visible = false;
  uint8_t pending_prefix = 0;
  uint8_t last_toggled_slot = 0;
  bool last_toggled_enabled = true;
};

} // namespace MapEditor::Core::Tooltips
