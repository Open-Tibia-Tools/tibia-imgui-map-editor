#pragma once

#include <array>
#include <cstdint>
#include <string_view>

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

enum class FluidColorGroup : uint8_t {
  Other = 0,
  Blue = 1,
  Red = 2,
  Brown = 3,
  Green = 4,
  Yellow = 5,
  White = 6,
  Purple = 7,
};

struct FluidTypeInfo {
  uint16_t id = LIQUID_NONE;
  std::string_view name;
  FluidColorGroup color_group = FluidColorGroup::Other;
};

// All 22 canonical RME Redux fluid types grouped by color.
inline constexpr std::array<FluidTypeInfo, 22> kValidFluidTypes = {{
    // Blue
    {LIQUID_WATER, "Water", FluidColorGroup::Blue},
    {LIQUID_WATER2, "Water (Alternative)", FluidColorGroup::Blue},
    // Red
    {LIQUID_BLOOD, "Blood", FluidColorGroup::Red},
    {LIQUID_LIFEFLUID, "Lifefluid", FluidColorGroup::Red},
    {LIQUID_LAVA, "Lava", FluidColorGroup::Red},
    // Brown
    {LIQUID_BEER, "Beer", FluidColorGroup::Brown},
    {LIQUID_MEAD, "Mead", FluidColorGroup::Brown},
    {LIQUID_MUD, "Mud", FluidColorGroup::Brown},
    {LIQUID_OIL, "Oil", FluidColorGroup::Brown},
    {LIQUID_RUM, "Rum", FluidColorGroup::Brown},
    {LIQUID_TEA, "Tea", FluidColorGroup::Brown},
    // Green
    {LIQUID_SLIME, "Slime", FluidColorGroup::Green},
    {LIQUID_SLIME2, "Slime (Alternative)", FluidColorGroup::Green},
    {LIQUID_SWAMP, "Swamp", FluidColorGroup::Green},
    // Yellow
    {LIQUID_FRUIT_JUICE, "Fruit Juice", FluidColorGroup::Yellow},
    {LIQUID_LEMONADE, "Lemonade", FluidColorGroup::Yellow},
    {LIQUID_URINE, "Urine", FluidColorGroup::Yellow},
    // White
    {LIQUID_COCONUT_MILK, "Coconut Milk", FluidColorGroup::White},
    {LIQUID_MILK, "Milk", FluidColorGroup::White},
    // Purple
    {LIQUID_MANAFLUID, "Manafluid", FluidColorGroup::Purple},
    {LIQUID_WINE, "Wine", FluidColorGroup::Purple},
    // Other
    {LIQUID_INK, "Ink", FluidColorGroup::Other},
}};

[[nodiscard]] constexpr std::string_view
fluidIdToName(uint16_t fluid_id) noexcept {
  if (fluid_id == LIQUID_NONE) {
    return "None";
  }
  for (const auto &entry : kValidFluidTypes) {
    if (entry.id == fluid_id) {
      return entry.name;
    }
  }
  return "Unknown";
}

} // namespace MapEditor::Domain
