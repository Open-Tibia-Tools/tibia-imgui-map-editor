#pragma once

#include "Domain/Tile.h"
#include <array>
#include <cstdint>

namespace MapEditor::Services::Zones {

struct FlagRgba {
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;
  uint8_t a = 0;
};

struct FlagVisualDef {
  Domain::TileFlag flag = Domain::TileFlag::None;
  uint8_t maskBit = 0;
  const char *label = "";
  FlagRgba wash{};
};

inline constexpr FlagRgba kZoneBorderOuter{13, 13, 18, 250};
inline constexpr FlagRgba kZoneBorderInner{255, 255, 255, 180};

inline constexpr uint8_t kFlagMaskPz = 0x01u;
inline constexpr uint8_t kFlagMaskNoPvp = 0x02u;
inline constexpr uint8_t kFlagMaskNoLogout = 0x04u;
inline constexpr uint8_t kFlagMaskPvpZone = 0x08u;

inline constexpr std::array<FlagVisualDef, 4> kPlayableFlagVisuals{{
    {Domain::TileFlag::ProtectionZone, kFlagMaskPz, "Protection Zone",
     {20, 117, 255, 122}},
    {Domain::TileFlag::NoPvp, kFlagMaskNoPvp, "Non-PvP", {0, 219, 92, 117}},
    {Domain::TileFlag::NoLogout, kFlagMaskNoLogout, "No Logout",
     {255, 122, 0, 122}},
    {Domain::TileFlag::PvpZone, kFlagMaskPvpZone, "PvP", {245, 26, 51, 122}},
}};

[[nodiscard]] constexpr uint8_t
toPlayableFlagMask(Domain::TileFlag flags) noexcept {
  const uint32_t raw = static_cast<uint32_t>(flags);
  uint8_t mask = 0;
  if ((raw & static_cast<uint32_t>(Domain::TileFlag::ProtectionZone)) != 0u) {
    mask |= kFlagMaskPz;
  }
  if ((raw & static_cast<uint32_t>(Domain::TileFlag::NoPvp)) != 0u) {
    mask |= kFlagMaskNoPvp;
  }
  if ((raw & static_cast<uint32_t>(Domain::TileFlag::NoLogout)) != 0u) {
    mask |= kFlagMaskNoLogout;
  }
  if ((raw & static_cast<uint32_t>(Domain::TileFlag::PvpZone)) != 0u) {
    mask |= kFlagMaskPvpZone;
  }
  return mask;
}

[[nodiscard]] constexpr const FlagVisualDef *
findFlagVisualByMaskBit(uint8_t maskBit) noexcept {
  for (const auto &def : kPlayableFlagVisuals) {
    if (def.maskBit == maskBit) {
      return &def;
    }
  }
  return nullptr;
}

[[nodiscard]] constexpr FlagRgba getTileFlagColor(Domain::TileFlag flag) noexcept {
  for (const auto &def : kPlayableFlagVisuals) {
    if (def.flag == flag) {
      return def.wash;
    }
  }
  return {255, 255, 0, 128};
}

} // namespace MapEditor::Services::Zones
