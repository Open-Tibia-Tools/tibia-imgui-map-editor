#pragma once

#include <cstdint>

namespace MapEditor::Domain {

// Standard OTServ / Tibia fluid subtype IDs
inline constexpr uint16_t LIQUID_NONE = 0;
inline constexpr uint16_t LIQUID_WATER = 1;
inline constexpr uint16_t LIQUID_BLOOD = 2;
inline constexpr uint16_t LIQUID_BEER = 3;
inline constexpr uint16_t LIQUID_SLIME = 4;
inline constexpr uint16_t LIQUID_LEMONADE = 5;
inline constexpr uint16_t LIQUID_MILK = 6;
inline constexpr uint16_t LIQUID_MANAFLUID = 7;
inline constexpr uint16_t LIQUID_INK = 8;
inline constexpr uint16_t LIQUID_WATER2 = 9;
inline constexpr uint16_t LIQUID_LIFEFLUID = 10;
inline constexpr uint16_t LIQUID_OIL = 11;
inline constexpr uint16_t LIQUID_SLIME2 = 12;
inline constexpr uint16_t LIQUID_URINE = 13;
inline constexpr uint16_t LIQUID_COCONUT_MILK = 14;
inline constexpr uint16_t LIQUID_WINE = 15;
inline constexpr uint16_t LIQUID_MUD = 19;
inline constexpr uint16_t LIQUID_FRUIT_JUICE = 21;
inline constexpr uint16_t LIQUID_LAVA = 26;
inline constexpr uint16_t LIQUID_RUM = 27;
inline constexpr uint16_t LIQUID_SWAMP = 28;
inline constexpr uint16_t LIQUID_TEA = 35;
inline constexpr uint16_t LIQUID_MEAD = 43;

// Maps OTServ server fluid type IDs to client sprite pattern color indices (0..7).
// Matches RME Redux Item::ServerFluidToSpritePattern.
[[nodiscard]] constexpr uint8_t
serverFluidToSpritePattern(uint16_t server_fluid) noexcept {
  switch (server_fluid) {
  case LIQUID_NONE:
  case LIQUID_INK:
    return 0; // Transparent / Empty
  case LIQUID_WATER:
  case LIQUID_WATER2:
    return 1; // Blue
  case LIQUID_BLOOD:
  case LIQUID_LIFEFLUID:
  case LIQUID_LAVA:
    return 2; // Red
  case LIQUID_BEER:
  case LIQUID_OIL:
  case LIQUID_MUD:
  case LIQUID_RUM:
  case LIQUID_TEA:
  case LIQUID_MEAD:
    return 3; // Brown
  case LIQUID_SLIME:
  case LIQUID_SLIME2:
  case LIQUID_SWAMP:
    return 4; // Green
  case LIQUID_LEMONADE:
  case LIQUID_URINE:
  case LIQUID_FRUIT_JUICE:
    return 5; // Yellow
  case LIQUID_MILK:
  case LIQUID_COCONUT_MILK:
    return 6; // White
  case LIQUID_MANAFLUID:
  case LIQUID_WINE:
    return 7; // Purple
  default:
    return static_cast<uint8_t>(server_fluid & 7u);
  }
}

} // namespace MapEditor::Domain
