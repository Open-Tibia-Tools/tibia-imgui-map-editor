#pragma once

#include <array>
#include <cstdint>

namespace MapEditor::Core {

// Unified tile indicator taxonomy (RME Redux parity).
// Values 1..12 are GPU-rendered inside tile_batch/sprite_batch via the lower
// 4 bits of instance flags (TileRenderFlags::INDICATOR_MASK).
// Values 13..28 are UI-only badges for palettes, entity cards, tooltips,
// preview corner badges, and brush option buttons.
enum class TileIndicatorType : uint8_t {
  None = 0,

  // Map / GPU indicators (1..12)
  HouseEntry = 1,
  Spawn = 2,
  TownTemple = 3,
  Waypoint = 4,
  TechInvisibleStair = 5,
  TechInvisibleWalkable = 6,
  TechInvisibleWall = 7,
  TechPrimalLight = 8,
  InvalidGround = 9,
  InvalidItem = 10,
  InvalidZone = 11,
  NpcSpawn = 12,

  // UI-only indicators (13..28)
  ZonePZ = 13,
  ZoneNoPvP = 14,
  ZoneNoLogout = 15,
  ZonePvP = 16,
  House = 17,
  GuildHall = 18,
  OptionalBorder = 19,
  Eraser = 20,
  DoorNormal = 21,
  DoorNormalAlt = 22,
  DoorLocked = 23,
  DoorQuest = 24,
  DoorMagic = 25,
  DoorArchway = 26,
  DoorWindow = 27,
  DoorHatchWindow = 28,
};

struct TileIndicatorVisual {
  const char *fullLabel = "";
  const char *shortLabel = "";
  uint8_t r = 100;
  uint8_t g = 100;
  uint8_t b = 100;
};

[[nodiscard]] constexpr TileIndicatorVisual
getTileIndicatorVisual(TileIndicatorType type) noexcept {
  switch (type) {
  case TileIndicatorType::HouseEntry:
    return {"entry", "e", 0, 255, 0};
  case TileIndicatorType::Spawn:
    return {"spawn", "s", 255, 0, 255};
  case TileIndicatorType::TownTemple:
    return {"town", "t", 255, 217, 0};
  case TileIndicatorType::Waypoint:
    return {"waypt", "w", 0, 166, 255};
  case TileIndicatorType::TechInvisibleStair:
    return {"stair", "s", 255, 255, 0};
  case TileIndicatorType::TechInvisibleWalkable:
    return {"walk", "w", 0, 255, 255};
  case TileIndicatorType::TechInvisibleWall:
    return {"block", "b", 255, 0, 0};
  case TileIndicatorType::TechPrimalLight:
    return {"light", "l", 0, 217, 255};
  case TileIndicatorType::InvalidGround:
    return {"invalid", "inv", 255, 0, 0};
  case TileIndicatorType::InvalidItem:
    return {"invalid", "inv", 255, 128, 0};
  case TileIndicatorType::InvalidZone:
    return {"invalid", "inv", 255, 0, 255};
  case TileIndicatorType::NpcSpawn:
    return {"npc", "n", 255, 153, 0};
  case TileIndicatorType::ZonePZ:
    return {"pz", "pz", 20, 117, 255};
  case TileIndicatorType::ZoneNoPvP:
    return {"nopvp", "np", 0, 219, 92};
  case TileIndicatorType::ZoneNoLogout:
    return {"nolog", "nl", 255, 122, 0};
  case TileIndicatorType::ZonePvP:
    return {"pvp", "pvp", 245, 26, 51};
  case TileIndicatorType::House:
    return {"house", "h", 89, 191, 13};
  case TileIndicatorType::GuildHall:
    return {"guild", "g", 255, 122, 0};
  case TileIndicatorType::OptionalBorder:
    return {"opt", "o", 0, 217, 255};
  case TileIndicatorType::Eraser:
    return {"erase", "x", 220, 60, 60};
  case TileIndicatorType::DoorNormal:
    return {"door", "d", 160, 110, 60};
  case TileIndicatorType::DoorNormalAlt:
    return {"alt", "da", 180, 130, 80};
  case TileIndicatorType::DoorLocked:
    return {"locked", "dl", 210, 55, 55};
  case TileIndicatorType::DoorQuest:
    return {"quest", "dq", 220, 180, 40};
  case TileIndicatorType::DoorMagic:
    return {"magic", "dm", 80, 150, 255};
  case TileIndicatorType::DoorArchway:
    return {"arch", "ar", 160, 160, 175};
  case TileIndicatorType::DoorWindow:
    return {"window", "wi", 120, 200, 220};
  case TileIndicatorType::DoorHatchWindow:
    return {"hatch", "hw", 140, 160, 120};
  case TileIndicatorType::None:
  default:
    return {"", "", 0, 0, 0};
  }
}

[[nodiscard]] constexpr bool
isTechnicalIndicator(TileIndicatorType type) noexcept {
  return type == TileIndicatorType::TechInvisibleStair ||
         type == TileIndicatorType::TechInvisibleWalkable ||
         type == TileIndicatorType::TechInvisibleWall ||
         type == TileIndicatorType::TechPrimalLight;
}

[[nodiscard]] constexpr bool
isDoorIndicator(TileIndicatorType type) noexcept {
  const auto v = static_cast<uint8_t>(type);
  return v >= static_cast<uint8_t>(TileIndicatorType::DoorNormal) &&
         v <= static_cast<uint8_t>(TileIndicatorType::DoorHatchWindow);
}

[[nodiscard]] constexpr bool
isGpuTileIndicator(TileIndicatorType type) noexcept {
  const auto v = static_cast<uint8_t>(type);
  return v >= static_cast<uint8_t>(TileIndicatorType::HouseEntry) &&
         v <= static_cast<uint8_t>(TileIndicatorType::NpcSpawn);
}

// Exact 7-row 32-bit pixel masks shared with shaders/tile_batch.frag,
// shaders/sprite_batch.frag, and RME Redux indicator_shader.h.
[[nodiscard]] constexpr std::array<uint32_t, 7>
getTileIndicatorBitmapMask(TileIndicatorType type) noexcept {
  switch (type) {
  case TileIndicatorType::HouseEntry:
    return {0x00008000u, 0x0001C000u, 0x014C8C80u, 0x01549540u,
            0x014495C0u, 0x01849440u, 0x01051580u};
  case TileIndicatorType::Spawn:
    return {0x00000000u, 0x00000000u, 0x01A266C0u, 0x02A28A20u,
            0x02AACA40u, 0x02AAA680u, 0x0294C260u};
  case TileIndicatorType::TownTemple:
    return {0x00000100u, 0x00000380u, 0x00689100u, 0x00A8A900u,
            0x00AAA900u, 0x00AAA900u, 0x00A51200u};
  case TileIndicatorType::Waypoint:
    return {0x01000000u, 0x03800000u, 0x011A9A20u, 0x012AA220u,
            0x012AB2A0u, 0x011B2AA0u, 0x020A3140u};
  case TileIndicatorType::TechInvisibleStair:
    return {0x00081000u, 0x00003800u, 0x00699300u, 0x00AA1080u,
            0x002B1100u, 0x002A9200u, 0x002B2180u};
  case TileIndicatorType::TechInvisibleWalkable:
    return {0x00140000u, 0x00140000u, 0x0054D100u, 0x00351100u,
            0x00359500u, 0x00555500u, 0x00558A00u};
  case TileIndicatorType::TechInvisibleWall:
    return {0x00200880u, 0x00200880u, 0x00AC4980u, 0x0062AA80u,
            0x0062AA80u, 0x00A2AA80u, 0x00AC4980u};
  case TileIndicatorType::TechPrimalLight:
    return {0x00210500u, 0x00710100u, 0x00236500u, 0x00255500u,
            0x00255500u, 0x00256500u, 0x00454500u};
  case TileIndicatorType::InvalidGround:
  case TileIndicatorType::InvalidItem:
  case TileIndicatorType::InvalidZone:
    return {0x02280020u, 0x02080000u, 0x0329A9A0u, 0x02AA2AA0u,
            0x02AB2AA0u, 0x02AAAAA0u, 0x032B12A0u};
  case TileIndicatorType::NpcSpawn:
    return {0x00000000u, 0x00000000u, 0x0018CC00u, 0x00055400u,
            0x00055400u, 0x0004D400u, 0x00185400u};
  case TileIndicatorType::None:
  case TileIndicatorType::ZonePZ:
  case TileIndicatorType::ZoneNoPvP:
  case TileIndicatorType::ZoneNoLogout:
  case TileIndicatorType::ZonePvP:
  case TileIndicatorType::House:
  case TileIndicatorType::GuildHall:
  case TileIndicatorType::OptionalBorder:
  case TileIndicatorType::Eraser:
  case TileIndicatorType::DoorNormal:
  case TileIndicatorType::DoorNormalAlt:
  case TileIndicatorType::DoorLocked:
  case TileIndicatorType::DoorQuest:
  case TileIndicatorType::DoorMagic:
  case TileIndicatorType::DoorArchway:
  case TileIndicatorType::DoorWindow:
  case TileIndicatorType::DoorHatchWindow:
  default:
    return {0u, 0u, 0u, 0u, 0u, 0u, 0u};
  }
}

// Per-instance uint32_t flags layout shared by TileInstance, SpriteInstance,
// shaders/tile_batch.{vert,frag}, and shaders/sprite_batch.{vert,frag}.
namespace TileRenderFlags {

inline constexpr uint32_t INDICATOR_MASK = 0x000Fu;
inline constexpr uint32_t IS_GROUND = 0x0010u;
inline constexpr uint32_t IS_BORDER = 0x0020u;
inline constexpr uint32_t IS_BLOCKING = 0x0040u;
inline constexpr uint32_t IS_HOUSE_TILE = 0x0080u;
inline constexpr uint32_t IS_SELECTED = 0x0100u;

} // namespace TileRenderFlags

} // namespace MapEditor::Core
