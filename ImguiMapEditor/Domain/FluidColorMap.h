#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace MapEditor::Domain {

// Fluid ID dialect used by a server family for fluid containers and splashes.
enum class FluidMapping : uint8_t {
  Tfs = 0,    // TFS 8.0..10.98 (bit-packed 0..43, color = fluid & 7)
  Canary = 1, // Canary / Crystal 12.x..15.x (sequential 0..20, 21+ loops mod 21)
  Srv = 2,    // SRV / classic 7.x (sequential 0..12, >=13 -> 0)
};

// Standard TFS / OTServ fluid subtype IDs (FluidMapping::Tfs)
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

// Sequential fluid subtype IDs for Canary (0..20) and SRV (0..12)
namespace SequentialFluids {
inline constexpr uint16_t kNone = 0;
inline constexpr uint16_t kWater = 1;
inline constexpr uint16_t kWine = 2;
inline constexpr uint16_t kBeer = 3;
inline constexpr uint16_t kMud = 4;
inline constexpr uint16_t kBlood = 5;
inline constexpr uint16_t kSlime = 6;
inline constexpr uint16_t kOil = 7;
inline constexpr uint16_t kUrine = 8;
inline constexpr uint16_t kMilk = 9;
inline constexpr uint16_t kManafluid = 10;
inline constexpr uint16_t kLifefluid = 11;
inline constexpr uint16_t kLemonade = 12;
inline constexpr uint16_t kRum = 13;
inline constexpr uint16_t kFruitJuice = 14;
inline constexpr uint16_t kCoconutMilk = 15;
inline constexpr uint16_t kMead = 16;
inline constexpr uint16_t kTea = 17;
inline constexpr uint16_t kInk = 18;
inline constexpr uint16_t kCandy = 19;
inline constexpr uint16_t kChocolate = 20;
inline constexpr uint16_t kCanaryCount = 21;
inline constexpr uint16_t kSrvMax = 12;
} // namespace SequentialFluids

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

struct FluidXmlEntry {
  uint16_t id = 0;
  std::string_view name;
};

// Maps server fluid type IDs to client sprite pattern color indices (0..7).
// Temporary default = FluidMapping::Tfs keeps existing callers compiling until Wave 4.
[[nodiscard]] constexpr uint8_t serverFluidToSpritePattern(
    uint16_t server_fluid,
    FluidMapping mapping = FluidMapping::Tfs) noexcept {
  switch (mapping) {
  case FluidMapping::Tfs: {
    switch (server_fluid) {
    case LIQUID_NONE:
    case LIQUID_INK:
      return 0; // Transparent / Empty / Black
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
  case FluidMapping::Canary: {
    // Canary/Crystal utils_definitions.hpp: 0..20, 21+ loops 0..20.
    constexpr std::array<uint8_t, SequentialFluids::kCanaryCount> kCanaryColor = {
        0, // 0: None
        1, // 1: Water (Blue)
        7, // 2: Wine (Purple)
        3, // 3: Beer (Brown/Orange)
        3, // 4: Mud (Brown/Orange)
        2, // 5: Blood (Red)
        4, // 6: Slime (Green)
        3, // 7: Oil (Brown/Orange)
        5, // 8: Urine (Yellow)
        6, // 9: Milk (White)
        7, // 10: Manafluid (Purple)
        2, // 11: Lifefluid (Red)
        5, // 12: Lemonade (Yellow)
        3, // 13: Rum (Brown/Orange)
        5, // 14: Fruit Juice (Yellow)
        6, // 15: Coconut Milk (White)
        3, // 16: Mead (Brown/Orange)
        3, // 17: Tea (Brown/Orange)
        0, // 18: Ink (Black/Other)
        2, // 19: Candy (Red with white pieces)
        3, // 20: Chocolate (Brown)
    };
    return kCanaryColor[server_fluid % SequentialFluids::kCanaryCount];
  }
  case FluidMapping::Srv: {
    // SRV classic sequential 0..12, >=13 -> 0.
    constexpr std::array<uint8_t, SequentialFluids::kSrvMax + 1u> kSrvColor = {
        0, // 0: None
        1, // 1: Water (Blue)
        7, // 2: Wine (Purple)
        3, // 3: Beer (Brown)
        3, // 4: Mud (Brown)
        2, // 5: Blood (Red)
        4, // 6: Slime (Green)
        3, // 7: Oil (Brown)
        5, // 8: Urine (Yellow)
        6, // 9: Milk (White)
        7, // 10: Manafluid (Purple)
        2, // 11: Lifefluid (Red)
        5, // 12: Lemonade (Yellow)
    };
    return (server_fluid <= SequentialFluids::kSrvMax) ? kSrvColor[server_fluid]
                                                       : uint8_t{0};
  }
  }
  return 0;
}

// Maps server fluid type IDs to sprite pattern slot indices, accounting for
// extended 4x3 (12-pattern) modern fluid sheets where dedicated slots exist:
//   0..7  = classic color groups (Empty, Blue, Red, Brown, Green, Yellow, White, Purple)
//   8     = Black / Ink (Canary 18, TFS LIQUID_INK 8)
//   9     = Dark Brown / Chocolate (Canary 20)
//   10    = Pink-Red with sprinkles / Candy (Canary 19)
//   11    = Blank dummy sprite (never selected)
// Classic 8-pattern (4x2) sheets fall back cleanly to 0..7 color groups.
[[nodiscard]] constexpr uint8_t serverFluidToSpritePatternForSlots(
    uint16_t server_fluid, uint16_t pattern_slot_count,
    FluidMapping mapping = FluidMapping::Tfs) noexcept {
  if (pattern_slot_count >= 11u) {
    if (mapping == FluidMapping::Canary) {
      const uint16_t wrapped =
          static_cast<uint16_t>(server_fluid % SequentialFluids::kCanaryCount);
      if (wrapped == SequentialFluids::kInk) {
        return 8u;
      }
      if (wrapped == SequentialFluids::kChocolate) {
        return 9u;
      }
      if (wrapped == SequentialFluids::kCandy) {
        return 10u;
      }
    } else if (mapping == FluidMapping::Tfs && server_fluid == LIQUID_INK) {
      return 8u;
    }
  }
  return serverFluidToSpritePattern(server_fluid, mapping);
}

// All 22 canonical TFS/RME fluid types grouped by color.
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

// All 20 Canary / Crystal sequential fluid types grouped by color.
inline constexpr std::array<FluidTypeInfo, 20> kCanaryValidFluidTypes = {{
    // Blue
    {SequentialFluids::kWater, "Water", FluidColorGroup::Blue},
    // Red
    {SequentialFluids::kBlood, "Blood", FluidColorGroup::Red},
    {SequentialFluids::kLifefluid, "Lifefluid", FluidColorGroup::Red},
    {SequentialFluids::kCandy, "Candy", FluidColorGroup::Red},
    // Brown
    {SequentialFluids::kBeer, "Beer", FluidColorGroup::Brown},
    {SequentialFluids::kChocolate, "Chocolate", FluidColorGroup::Brown},
    {SequentialFluids::kMead, "Mead", FluidColorGroup::Brown},
    {SequentialFluids::kMud, "Mud", FluidColorGroup::Brown},
    {SequentialFluids::kOil, "Oil", FluidColorGroup::Brown},
    {SequentialFluids::kRum, "Rum", FluidColorGroup::Brown},
    {SequentialFluids::kTea, "Tea", FluidColorGroup::Brown},
    // Green
    {SequentialFluids::kSlime, "Slime", FluidColorGroup::Green},
    // Yellow
    {SequentialFluids::kFruitJuice, "Fruit Juice", FluidColorGroup::Yellow},
    {SequentialFluids::kLemonade, "Lemonade", FluidColorGroup::Yellow},
    {SequentialFluids::kUrine, "Urine", FluidColorGroup::Yellow},
    // White
    {SequentialFluids::kCoconutMilk, "Coconut Milk", FluidColorGroup::White},
    {SequentialFluids::kMilk, "Milk", FluidColorGroup::White},
    // Purple
    {SequentialFluids::kManafluid, "Manafluid", FluidColorGroup::Purple},
    {SequentialFluids::kWine, "Wine", FluidColorGroup::Purple},
    // Other
    {SequentialFluids::kInk, "Ink", FluidColorGroup::Other},
}};

// All 12 SRV sequential fluid types grouped by color.
inline constexpr std::array<FluidTypeInfo, 12> kSrvValidFluidTypes = {{
    // Blue
    {SequentialFluids::kWater, "Water", FluidColorGroup::Blue},
    // Red
    {SequentialFluids::kBlood, "Blood", FluidColorGroup::Red},
    {SequentialFluids::kLifefluid, "Lifefluid", FluidColorGroup::Red},
    // Brown
    {SequentialFluids::kBeer, "Beer", FluidColorGroup::Brown},
    {SequentialFluids::kMud, "Mud", FluidColorGroup::Brown},
    {SequentialFluids::kOil, "Oil", FluidColorGroup::Brown},
    // Green
    {SequentialFluids::kSlime, "Slime", FluidColorGroup::Green},
    // Yellow
    {SequentialFluids::kLemonade, "Lemonade", FluidColorGroup::Yellow},
    {SequentialFluids::kUrine, "Urine", FluidColorGroup::Yellow},
    // White
    {SequentialFluids::kMilk, "Milk", FluidColorGroup::White},
    // Purple
    {SequentialFluids::kManafluid, "Manafluid", FluidColorGroup::Purple},
    {SequentialFluids::kWine, "Wine", FluidColorGroup::Purple},
}};

[[nodiscard]] constexpr std::span<const FluidTypeInfo>
validFluidTypesForMapping(FluidMapping mapping = FluidMapping::Tfs) noexcept {
  switch (mapping) {
  case FluidMapping::Tfs:
    return kValidFluidTypes;
  case FluidMapping::Canary:
    return kCanaryValidFluidTypes;
  case FluidMapping::Srv:
    return kSrvValidFluidTypes;
  }
  return kValidFluidTypes;
}

[[nodiscard]] constexpr std::string_view
fluidIdToName(uint16_t fluid_id,
              FluidMapping mapping = FluidMapping::Tfs) noexcept {
  if (fluid_id == LIQUID_NONE) {
    return "None";
  }
  for (const auto &entry : validFluidTypesForMapping(mapping)) {
    if (entry.id == fluid_id) {
      return entry.name;
    }
  }
  return "Unknown";
}

namespace FluidDetail {

enum class CanonicalFluid : uint8_t {
  Unknown = 0,
  None,
  Water,
  Wine,
  Beer,
  Mud,
  Blood,
  Slime,
  Oil,
  Urine,
  Milk,
  Manafluid,
  Lifefluid,
  Lemonade,
  Rum,
  FruitJuice,
  CoconutMilk,
  Mead,
  Tea,
  Ink,
  Candy,
  Chocolate,
  Lava,
  Swamp,
};

[[nodiscard]] constexpr CanonicalFluid
toCanonicalFluid(uint16_t fluid_id, FluidMapping mapping) noexcept {
  if (fluid_id == 0u) {
    return CanonicalFluid::None;
  }
  switch (mapping) {
  case FluidMapping::Tfs:
    switch (fluid_id) {
    case LIQUID_WATER:
    case LIQUID_WATER2: return CanonicalFluid::Water;
    case LIQUID_BLOOD: return CanonicalFluid::Blood;
    case LIQUID_BEER: return CanonicalFluid::Beer;
    case LIQUID_SLIME:
    case LIQUID_SLIME2: return CanonicalFluid::Slime;
    case LIQUID_LEMONADE: return CanonicalFluid::Lemonade;
    case LIQUID_MILK: return CanonicalFluid::Milk;
    case LIQUID_MANAFLUID: return CanonicalFluid::Manafluid;
    case LIQUID_INK: return CanonicalFluid::Ink;
    case LIQUID_LIFEFLUID: return CanonicalFluid::Lifefluid;
    case LIQUID_OIL: return CanonicalFluid::Oil;
    case LIQUID_URINE: return CanonicalFluid::Urine;
    case LIQUID_COCONUT_MILK: return CanonicalFluid::CoconutMilk;
    case LIQUID_WINE: return CanonicalFluid::Wine;
    case LIQUID_MUD: return CanonicalFluid::Mud;
    case LIQUID_FRUIT_JUICE: return CanonicalFluid::FruitJuice;
    case LIQUID_LAVA: return CanonicalFluid::Lava;
    case LIQUID_RUM: return CanonicalFluid::Rum;
    case LIQUID_SWAMP: return CanonicalFluid::Swamp;
    case LIQUID_TEA: return CanonicalFluid::Tea;
    case LIQUID_MEAD: return CanonicalFluid::Mead;
    default: return CanonicalFluid::Unknown;
    }
  case FluidMapping::Canary:
  case FluidMapping::Srv: {
    const uint16_t id = (mapping == FluidMapping::Canary)
                            ? static_cast<uint16_t>(fluid_id % SequentialFluids::kCanaryCount)
                            : fluid_id;
    if (mapping == FluidMapping::Srv && id > SequentialFluids::kSrvMax) {
      return CanonicalFluid::None;
    }
    switch (id) {
    case SequentialFluids::kNone: return CanonicalFluid::None;
    case SequentialFluids::kWater: return CanonicalFluid::Water;
    case SequentialFluids::kWine: return CanonicalFluid::Wine;
    case SequentialFluids::kBeer: return CanonicalFluid::Beer;
    case SequentialFluids::kMud: return CanonicalFluid::Mud;
    case SequentialFluids::kBlood: return CanonicalFluid::Blood;
    case SequentialFluids::kSlime: return CanonicalFluid::Slime;
    case SequentialFluids::kOil: return CanonicalFluid::Oil;
    case SequentialFluids::kUrine: return CanonicalFluid::Urine;
    case SequentialFluids::kMilk: return CanonicalFluid::Milk;
    case SequentialFluids::kManafluid: return CanonicalFluid::Manafluid;
    case SequentialFluids::kLifefluid: return CanonicalFluid::Lifefluid;
    case SequentialFluids::kLemonade: return CanonicalFluid::Lemonade;
    case SequentialFluids::kRum: return CanonicalFluid::Rum;
    case SequentialFluids::kFruitJuice: return CanonicalFluid::FruitJuice;
    case SequentialFluids::kCoconutMilk: return CanonicalFluid::CoconutMilk;
    case SequentialFluids::kMead: return CanonicalFluid::Mead;
    case SequentialFluids::kTea: return CanonicalFluid::Tea;
    case SequentialFluids::kInk: return CanonicalFluid::Ink;
    case SequentialFluids::kCandy: return CanonicalFluid::Candy;
    case SequentialFluids::kChocolate: return CanonicalFluid::Chocolate;
    default: return CanonicalFluid::Unknown;
    }
  }
  }
  return CanonicalFluid::Unknown;
}

[[nodiscard]] constexpr uint16_t
primaryIdForSpriteColor(uint8_t color, FluidMapping mapping) noexcept {
  constexpr std::array<uint16_t, 8> kTfsPrimary = {
      LIQUID_NONE, LIQUID_WATER, LIQUID_BLOOD, LIQUID_BEER,
      LIQUID_SLIME, LIQUID_LEMONADE, LIQUID_MILK, LIQUID_MANAFLUID};
  constexpr std::array<uint16_t, 8> kSeqPrimary = {
      SequentialFluids::kNone, SequentialFluids::kWater,
      SequentialFluids::kBlood, SequentialFluids::kBeer,
      SequentialFluids::kSlime, SequentialFluids::kLemonade,
      SequentialFluids::kMilk, SequentialFluids::kWine};
  const uint8_t c = static_cast<uint8_t>(color & 7u);
  return (mapping == FluidMapping::Tfs) ? kTfsPrimary[c] : kSeqPrimary[c];
}

[[nodiscard]] constexpr bool iequalsFluidAscii(std::string_view a,
                                               std::string_view b) noexcept {
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t i = 0; i < a.size(); ++i) {
    unsigned char ca = static_cast<unsigned char>(a[i]);
    unsigned char cb = static_cast<unsigned char>(b[i]);
    if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca + ('a' - 'A'));
    if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb + ('a' - 'A'));
    if (ca != cb) {
      return false;
    }
  }
  return true;
}

} // namespace FluidDetail

// Translates a fluid subtype ID across TFS / Canary / SRV mappings while
// preserving exact semantic identity where available and sprite color otherwise.
[[nodiscard]] constexpr uint16_t
translateFluidId(uint16_t fluid_id, FluidMapping from,
                 FluidMapping to) noexcept {
  if (from == to || fluid_id == LIQUID_NONE) {
    return fluid_id;
  }
  const auto canonical = FluidDetail::toCanonicalFluid(fluid_id, from);
  switch (to) {
  case FluidMapping::Tfs:
    switch (canonical) {
    case FluidDetail::CanonicalFluid::None: return LIQUID_NONE;
    case FluidDetail::CanonicalFluid::Water: return LIQUID_WATER;
    case FluidDetail::CanonicalFluid::Wine: return LIQUID_WINE;
    case FluidDetail::CanonicalFluid::Beer: return LIQUID_BEER;
    case FluidDetail::CanonicalFluid::Mud: return LIQUID_MUD;
    case FluidDetail::CanonicalFluid::Blood: return LIQUID_BLOOD;
    case FluidDetail::CanonicalFluid::Slime: return LIQUID_SLIME;
    case FluidDetail::CanonicalFluid::Oil: return LIQUID_OIL;
    case FluidDetail::CanonicalFluid::Urine: return LIQUID_URINE;
    case FluidDetail::CanonicalFluid::Milk: return LIQUID_MILK;
    case FluidDetail::CanonicalFluid::Manafluid: return LIQUID_MANAFLUID;
    case FluidDetail::CanonicalFluid::Lifefluid: return LIQUID_LIFEFLUID;
    case FluidDetail::CanonicalFluid::Lemonade: return LIQUID_LEMONADE;
    case FluidDetail::CanonicalFluid::Rum: return LIQUID_RUM;
    case FluidDetail::CanonicalFluid::FruitJuice: return LIQUID_FRUIT_JUICE;
    case FluidDetail::CanonicalFluid::CoconutMilk: return LIQUID_COCONUT_MILK;
    case FluidDetail::CanonicalFluid::Mead: return LIQUID_MEAD;
    case FluidDetail::CanonicalFluid::Tea: return LIQUID_TEA;
    case FluidDetail::CanonicalFluid::Ink: return LIQUID_INK;
    case FluidDetail::CanonicalFluid::Candy: return LIQUID_BLOOD;
    case FluidDetail::CanonicalFluid::Chocolate: return LIQUID_BEER;
    case FluidDetail::CanonicalFluid::Lava: return LIQUID_LAVA;
    case FluidDetail::CanonicalFluid::Swamp: return LIQUID_SWAMP;
    case FluidDetail::CanonicalFluid::Unknown: break;
    }
    break;
  case FluidMapping::Canary:
    switch (canonical) {
    case FluidDetail::CanonicalFluid::None: return SequentialFluids::kNone;
    case FluidDetail::CanonicalFluid::Water: return SequentialFluids::kWater;
    case FluidDetail::CanonicalFluid::Wine: return SequentialFluids::kWine;
    case FluidDetail::CanonicalFluid::Beer: return SequentialFluids::kBeer;
    case FluidDetail::CanonicalFluid::Mud: return SequentialFluids::kMud;
    case FluidDetail::CanonicalFluid::Blood: return SequentialFluids::kBlood;
    case FluidDetail::CanonicalFluid::Slime: return SequentialFluids::kSlime;
    case FluidDetail::CanonicalFluid::Oil: return SequentialFluids::kOil;
    case FluidDetail::CanonicalFluid::Urine: return SequentialFluids::kUrine;
    case FluidDetail::CanonicalFluid::Milk: return SequentialFluids::kMilk;
    case FluidDetail::CanonicalFluid::Manafluid: return SequentialFluids::kManafluid;
    case FluidDetail::CanonicalFluid::Lifefluid: return SequentialFluids::kLifefluid;
    case FluidDetail::CanonicalFluid::Lemonade: return SequentialFluids::kLemonade;
    case FluidDetail::CanonicalFluid::Rum: return SequentialFluids::kRum;
    case FluidDetail::CanonicalFluid::FruitJuice: return SequentialFluids::kFruitJuice;
    case FluidDetail::CanonicalFluid::CoconutMilk: return SequentialFluids::kCoconutMilk;
    case FluidDetail::CanonicalFluid::Mead: return SequentialFluids::kMead;
    case FluidDetail::CanonicalFluid::Tea: return SequentialFluids::kTea;
    case FluidDetail::CanonicalFluid::Ink: return SequentialFluids::kInk;
    case FluidDetail::CanonicalFluid::Candy: return SequentialFluids::kCandy;
    case FluidDetail::CanonicalFluid::Chocolate: return SequentialFluids::kChocolate;
    case FluidDetail::CanonicalFluid::Lava: return SequentialFluids::kBlood;
    case FluidDetail::CanonicalFluid::Swamp: return SequentialFluids::kSlime;
    case FluidDetail::CanonicalFluid::Unknown: break;
    }
    break;
  case FluidMapping::Srv:
    switch (canonical) {
    case FluidDetail::CanonicalFluid::None: return SequentialFluids::kNone;
    case FluidDetail::CanonicalFluid::Water: return SequentialFluids::kWater;
    case FluidDetail::CanonicalFluid::Wine: return SequentialFluids::kWine;
    case FluidDetail::CanonicalFluid::Beer: return SequentialFluids::kBeer;
    case FluidDetail::CanonicalFluid::Mud: return SequentialFluids::kMud;
    case FluidDetail::CanonicalFluid::Blood: return SequentialFluids::kBlood;
    case FluidDetail::CanonicalFluid::Slime: return SequentialFluids::kSlime;
    case FluidDetail::CanonicalFluid::Oil: return SequentialFluids::kOil;
    case FluidDetail::CanonicalFluid::Urine: return SequentialFluids::kUrine;
    case FluidDetail::CanonicalFluid::Milk: return SequentialFluids::kMilk;
    case FluidDetail::CanonicalFluid::Manafluid: return SequentialFluids::kManafluid;
    case FluidDetail::CanonicalFluid::Lifefluid: return SequentialFluids::kLifefluid;
    case FluidDetail::CanonicalFluid::Lemonade: return SequentialFluids::kLemonade;
    case FluidDetail::CanonicalFluid::Rum: return SequentialFluids::kBeer;
    case FluidDetail::CanonicalFluid::FruitJuice: return SequentialFluids::kLemonade;
    case FluidDetail::CanonicalFluid::CoconutMilk: return SequentialFluids::kMilk;
    case FluidDetail::CanonicalFluid::Mead: return SequentialFluids::kBeer;
    case FluidDetail::CanonicalFluid::Tea: return SequentialFluids::kBeer;
    case FluidDetail::CanonicalFluid::Ink: return SequentialFluids::kNone;
    case FluidDetail::CanonicalFluid::Candy: return SequentialFluids::kBlood;
    case FluidDetail::CanonicalFluid::Chocolate: return SequentialFluids::kBeer;
    case FluidDetail::CanonicalFluid::Lava: return SequentialFluids::kBlood;
    case FluidDetail::CanonicalFluid::Swamp: return SequentialFluids::kSlime;
    case FluidDetail::CanonicalFluid::Unknown: break;
    }
    break;
  }
  return FluidDetail::primaryIdForSpriteColor(
      serverFluidToSpritePattern(fluid_id, from), to);
}

// Auto-detects Tfs vs Canary vs Srv fluid mapping from items.xml id < 100 entries.
// Returns std::nullopt when entries provide insufficient distinguishing evidence.
[[nodiscard]] constexpr std::optional<FluidMapping>
detectFluidMapping(std::span<const FluidXmlEntry> entries) noexcept {
  int tfs_score = 0;
  int seq_score = 0;
  bool has_canary_ext = false;

  for (const auto &entry : entries) {
    if (entry.id == 0u || entry.id >= 100u || entry.name.empty()) {
      continue;
    }
    using FluidDetail::iequalsFluidAscii;
    switch (entry.id) {
    case 2:
      if (iequalsFluidAscii(entry.name, "blood") ||
          iequalsFluidAscii(entry.name, "lifefluid")) {
        tfs_score += 3;
      } else if (iequalsFluidAscii(entry.name, "wine")) {
        seq_score += 3;
      }
      break;
    case 4:
      if (iequalsFluidAscii(entry.name, "slime")) {
        tfs_score += 2;
      } else if (iequalsFluidAscii(entry.name, "mud")) {
        seq_score += 2;
      }
      break;
    case 5:
      if (iequalsFluidAscii(entry.name, "lemonade")) {
        tfs_score += 2;
      } else if (iequalsFluidAscii(entry.name, "blood")) {
        seq_score += 2;
      }
      break;
    case 6:
      if (iequalsFluidAscii(entry.name, "milk")) {
        tfs_score += 2;
      } else if (iequalsFluidAscii(entry.name, "slime")) {
        seq_score += 2;
      }
      break;
    case 12:
      if (iequalsFluidAscii(entry.name, "lemonade")) {
        seq_score += 2;
      } else if (iequalsFluidAscii(entry.name, "slime")) {
        tfs_score += 2;
      }
      break;
    case 13:
      if (iequalsFluidAscii(entry.name, "rum")) {
        seq_score += 2;
        has_canary_ext = true;
      } else if (iequalsFluidAscii(entry.name, "urine")) {
        tfs_score += 2;
      }
      break;
    case 15:
      if (iequalsFluidAscii(entry.name, "wine")) {
        tfs_score += 3;
      } else if (iequalsFluidAscii(entry.name, "coconut milk")) {
        seq_score += 2;
        has_canary_ext = true;
      }
      break;
    case 16:
    case 17:
    case 18:
    case 19:
    case 20:
      if ((entry.id == 16 && iequalsFluidAscii(entry.name, "mead")) ||
          (entry.id == 17 && iequalsFluidAscii(entry.name, "tea")) ||
          (entry.id == 18 && iequalsFluidAscii(entry.name, "ink")) ||
          (entry.id == 19 && (iequalsFluidAscii(entry.name, "candyfluid") ||
                              iequalsFluidAscii(entry.name, "candy"))) ||
          (entry.id == 20 && iequalsFluidAscii(entry.name, "chocolate"))) {
        seq_score += 3;
        has_canary_ext = true;
      } else if (entry.id == 19 && iequalsFluidAscii(entry.name, "mud")) {
        tfs_score += 3;
      }
      break;
    default:
      if (entry.id == 14 && iequalsFluidAscii(entry.name, "fruit juice")) {
        seq_score += 2;
        has_canary_ext = true;
      } else if (entry.id == 14 && iequalsFluidAscii(entry.name, "coconut milk")) {
        tfs_score += 2;
      } else if (entry.id >= 21u) {
        tfs_score += 2;
      }
      break;
    }
  }

  if (tfs_score == 0 && seq_score == 0) {
    return std::nullopt;
  }
  if (tfs_score > seq_score) {
    return FluidMapping::Tfs;
  }
  if (seq_score > tfs_score) {
    return has_canary_ext ? FluidMapping::Canary : FluidMapping::Srv;
  }
  return std::nullopt;
}

} // namespace MapEditor::Domain
