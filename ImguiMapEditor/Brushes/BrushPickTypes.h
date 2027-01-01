#pragma once

#include "Brushes/Core/IBrush.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::Brushes {

enum class BrushPickMode : uint8_t {
  Smart,
  Raw,
  Ground,
  Doodad,
  Collection,
  Door,
  Wall,
  WallDecoration,
  Carpet,
  Border,
  Table,
  Creature,
  Spawn,
  House,
  HouseExit,
  Waypoint,
  OptionalBorder,
  ProtectionZone,
  NoPvp,
  NoLogout,
  PvpZone
};

struct ResolvedBrushSelection {
  const IBrush *brush = nullptr;
  BrushPickMode mode = BrushPickMode::Smart;
  std::string displayName;
  int variation = 0;
  std::optional<uint16_t> rawItemId;
  std::optional<uint16_t> previewItemId;
  std::optional<bool> creatureIsNpc;
  std::optional<uint32_t> houseId;
  std::optional<uint32_t> houseExitHouseId;
  std::optional<std::string> waypointName;
  std::optional<uint16_t> zoneId;

  [[nodiscard]] bool isValid() const noexcept {
    return brush != nullptr || rawItemId.has_value();
  }
};

struct BrushCandidateList {
  std::vector<ResolvedBrushSelection> candidates;
  size_t primaryIndex = 0;

  [[nodiscard]] bool empty() const noexcept { return candidates.empty(); }
  [[nodiscard]] size_t size() const noexcept { return candidates.size(); }
  [[nodiscard]] const ResolvedBrushSelection *primary() const noexcept {
    return candidates.empty()
               ? nullptr
               : &candidates[primaryIndex < candidates.size() ? primaryIndex : 0];
  }
};

} // namespace MapEditor::Brushes
