#pragma once

#include "Brushes/Core/IBrush.h"
#include <cstdint>
#include <optional>
#include <string>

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
  IBrush *brush = nullptr;
  BrushPickMode mode = BrushPickMode::Smart;
  std::string displayName;
  int variation = 0;
  std::optional<uint16_t> rawItemId;
  std::optional<bool> creatureIsNpc;
  std::optional<uint32_t> houseId;
  std::optional<uint32_t> houseExitHouseId;
  std::optional<std::string> waypointName;
  std::optional<uint16_t> zoneId;

  [[nodiscard]] bool isValid() const noexcept {
    return brush != nullptr || rawItemId.has_value();
  }
};

} // namespace MapEditor::Brushes
