#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace MapEditor {
namespace IO {

/**
 * Canonical flag values (8.60+ format as baseline)
 *
 * All version-specific readers transform their raw flag bytes to these
 * canonical values using consteval 256-entry lookup tables (FLAG_TABLE_GEN1..6).
 */
namespace CanonicalFlags {
    // Basic properties
    constexpr uint8_t GROUND = 0;
    constexpr uint8_t GROUND_BORDER = 1;
    constexpr uint8_t ON_BOTTOM = 2;
    constexpr uint8_t ON_TOP = 3;
    constexpr uint8_t CONTAINER = 4;
    constexpr uint8_t STACKABLE = 5;
    constexpr uint8_t FORCE_USE = 6;
    constexpr uint8_t MULTI_USE = 7;
    constexpr uint8_t WRITABLE = 8;
    constexpr uint8_t WRITABLE_ONCE = 9;
    constexpr uint8_t FLUID_CONTAINER = 10;
    constexpr uint8_t FLUID = 11;
    constexpr uint8_t UNPASSABLE = 12;
    constexpr uint8_t UNMOVEABLE = 13;
    constexpr uint8_t BLOCK_MISSILE = 14;
    constexpr uint8_t BLOCK_PATHFINDER = 15;
    constexpr uint8_t PICKUPABLE = 16;
    constexpr uint8_t HANGABLE = 17;
    constexpr uint8_t HOOK_SOUTH = 18;
    constexpr uint8_t HOOK_EAST = 19;
    constexpr uint8_t ROTATABLE = 20;
    constexpr uint8_t HAS_LIGHT = 21;
    constexpr uint8_t DONT_HIDE = 22;
    constexpr uint8_t TRANSLUCENT = 23;
    constexpr uint8_t HAS_OFFSET = 24;
    constexpr uint8_t HAS_ELEVATION = 25;
    constexpr uint8_t LYING_OBJECT = 26;
    constexpr uint8_t ANIMATE_ALWAYS = 27;
    constexpr uint8_t MINI_MAP = 28;
    constexpr uint8_t LENS_HELP = 29;
    constexpr uint8_t FULL_GROUND = 30;
    constexpr uint8_t IGNORE_LOOK = 31;

    // Extended flags (8.60+)
    constexpr uint8_t CLOTH = 32;
    constexpr uint8_t MARKET_ITEM = 33;
    constexpr uint8_t DEFAULT_ACTION = 34;
    constexpr uint8_t WRAPPABLE = 35;
    constexpr uint8_t UNWRAPPABLE = 36;
    constexpr uint8_t TOP_EFFECT = 37;

    // 10.50+ / extended additions
    constexpr uint8_t HAS_BONES = 0x27; // 39 (8 int16_t offsets: N/S/E/W x,y)
    constexpr uint8_t USABLE = 41;

    // Special flags (high values to avoid collision)
    constexpr uint8_t FLOOR_CHANGE = 252;
    constexpr uint8_t NO_MOVE_ANIMATION = 253;
    constexpr uint8_t CHARGEABLE = 254;
    constexpr uint8_t LAST = 255;

    struct FlagWireEntry {
        uint8_t wire_byte;
        uint8_t canonical_flag;
    };

    template <size_t N>
    consteval std::array<uint8_t, 256> buildFlagLookup(const std::array<FlagWireEntry, N>& entries) {
        std::array<uint8_t, 256> table{};
        table.fill(LAST); // 0xFF sentinel for unmapped wire bytes
        for (const auto& entry : entries) {
            table[entry.wire_byte] = entry.canonical_flag;
        }
        return table;
    }

    // Gen 1 (<= 7.30): no GROUND_BORDER, no HANGABLE/HOOKs, MultiUse=0x05, ForceUse=0x06
    inline constexpr std::array<uint8_t, 256> FLAG_TABLE_GEN1 = buildFlagLookup(std::array{
        FlagWireEntry{0x00, GROUND},
        FlagWireEntry{0x01, ON_BOTTOM},
        FlagWireEntry{0x02, ON_TOP},
        FlagWireEntry{0x03, CONTAINER},
        FlagWireEntry{0x04, STACKABLE},
        FlagWireEntry{0x05, MULTI_USE},
        FlagWireEntry{0x06, FORCE_USE},
        FlagWireEntry{0x07, WRITABLE},
        FlagWireEntry{0x08, WRITABLE_ONCE},
        FlagWireEntry{0x09, FLUID_CONTAINER},
        FlagWireEntry{0x0A, FLUID},
        FlagWireEntry{0x0B, UNPASSABLE},
        FlagWireEntry{0x0C, UNMOVEABLE},
        FlagWireEntry{0x0D, BLOCK_MISSILE},
        FlagWireEntry{0x0E, BLOCK_PATHFINDER},
        FlagWireEntry{0x0F, PICKUPABLE},
        FlagWireEntry{0x10, HAS_LIGHT},
        FlagWireEntry{0x11, FLOOR_CHANGE},
        FlagWireEntry{0x12, FULL_GROUND},
        FlagWireEntry{0x13, HAS_ELEVATION},
        FlagWireEntry{0x14, HAS_OFFSET},
        FlagWireEntry{0x16, MINI_MAP},
        FlagWireEntry{0x17, ROTATABLE},
        FlagWireEntry{0x18, LYING_OBJECT},
        FlagWireEntry{0x19, ANIMATE_ALWAYS},
        FlagWireEntry{0x1A, LENS_HELP},
        FlagWireEntry{0x24, WRAPPABLE},
        FlagWireEntry{0x25, UNWRAPPABLE},
        FlagWireEntry{0x26, TOP_EFFECT},
    });

    // Gen 2 (7.40 - 7.54): adds HANGABLE/HOOK_SOUTH/HOOK_EAST, LENS_HELP at 0x1D
    inline constexpr std::array<uint8_t, 256> FLAG_TABLE_GEN2 = buildFlagLookup(std::array{
        FlagWireEntry{0x00, GROUND},
        FlagWireEntry{0x01, ON_BOTTOM},
        FlagWireEntry{0x02, ON_TOP},
        FlagWireEntry{0x03, CONTAINER},
        FlagWireEntry{0x04, STACKABLE},
        FlagWireEntry{0x05, MULTI_USE},
        FlagWireEntry{0x06, FORCE_USE},
        FlagWireEntry{0x07, WRITABLE},
        FlagWireEntry{0x08, WRITABLE_ONCE},
        FlagWireEntry{0x09, FLUID_CONTAINER},
        FlagWireEntry{0x0A, FLUID},
        FlagWireEntry{0x0B, UNPASSABLE},
        FlagWireEntry{0x0C, UNMOVEABLE},
        FlagWireEntry{0x0D, BLOCK_MISSILE},
        FlagWireEntry{0x0E, BLOCK_PATHFINDER},
        FlagWireEntry{0x0F, PICKUPABLE},
        FlagWireEntry{0x10, HAS_LIGHT},
        FlagWireEntry{0x11, FLOOR_CHANGE},
        FlagWireEntry{0x12, FULL_GROUND},
        FlagWireEntry{0x13, HAS_ELEVATION},
        FlagWireEntry{0x14, HAS_OFFSET},
        FlagWireEntry{0x16, MINI_MAP},
        FlagWireEntry{0x17, ROTATABLE},
        FlagWireEntry{0x18, LYING_OBJECT},
        FlagWireEntry{0x19, HANGABLE},
        FlagWireEntry{0x1A, HOOK_SOUTH},
        FlagWireEntry{0x1B, HOOK_EAST},
        FlagWireEntry{0x1C, ANIMATE_ALWAYS},
        FlagWireEntry{0x1D, LENS_HELP},
        FlagWireEntry{0x24, WRAPPABLE},
        FlagWireEntry{0x25, UNWRAPPABLE},
        FlagWireEntry{0x26, TOP_EFFECT},
    });

    // Gen 3 (7.55 - 7.72): adds GROUND_BORDER (0x01), FORCE_USE=0x06, MULTI_USE=0x07, DONT_HIDE=0x16, FLOOR_CHANGE=0x17
    inline constexpr std::array<uint8_t, 256> FLAG_TABLE_GEN3 = buildFlagLookup(std::array{
        FlagWireEntry{0x00, GROUND},
        FlagWireEntry{0x01, GROUND_BORDER},
        FlagWireEntry{0x02, ON_BOTTOM},
        FlagWireEntry{0x03, ON_TOP},
        FlagWireEntry{0x04, CONTAINER},
        FlagWireEntry{0x05, STACKABLE},
        FlagWireEntry{0x06, FORCE_USE},
        FlagWireEntry{0x07, MULTI_USE},
        FlagWireEntry{0x08, WRITABLE},
        FlagWireEntry{0x09, WRITABLE_ONCE},
        FlagWireEntry{0x0A, FLUID_CONTAINER},
        FlagWireEntry{0x0B, FLUID},
        FlagWireEntry{0x0C, UNPASSABLE},
        FlagWireEntry{0x0D, UNMOVEABLE},
        FlagWireEntry{0x0E, BLOCK_MISSILE},
        FlagWireEntry{0x0F, BLOCK_PATHFINDER},
        FlagWireEntry{0x10, PICKUPABLE},
        FlagWireEntry{0x11, HANGABLE},
        FlagWireEntry{0x12, HOOK_SOUTH},
        FlagWireEntry{0x13, HOOK_EAST},
        FlagWireEntry{0x14, ROTATABLE},
        FlagWireEntry{0x15, HAS_LIGHT},
        FlagWireEntry{0x16, DONT_HIDE},
        FlagWireEntry{0x17, FLOOR_CHANGE},
        FlagWireEntry{0x18, HAS_OFFSET},
        FlagWireEntry{0x19, HAS_ELEVATION},
        FlagWireEntry{0x1A, LYING_OBJECT},
        FlagWireEntry{0x1B, ANIMATE_ALWAYS},
        FlagWireEntry{0x1C, MINI_MAP},
        FlagWireEntry{0x1D, LENS_HELP},
        FlagWireEntry{0x1E, FULL_GROUND},
    });

    // Gen 4 (7.80 - 8.54): inserts CHARGEABLE at 0x08, DONT_HIDE at 0x17, FLOOR_CHANGE at 0x18, IGNORE_LOOK at 0x20
    inline constexpr std::array<uint8_t, 256> FLAG_TABLE_GEN4 = buildFlagLookup(std::array{
        FlagWireEntry{0x00, GROUND},
        FlagWireEntry{0x01, GROUND_BORDER},
        FlagWireEntry{0x02, ON_BOTTOM},
        FlagWireEntry{0x03, ON_TOP},
        FlagWireEntry{0x04, CONTAINER},
        FlagWireEntry{0x05, STACKABLE},
        FlagWireEntry{0x06, FORCE_USE},
        FlagWireEntry{0x07, MULTI_USE},
        FlagWireEntry{0x08, CHARGEABLE},
        FlagWireEntry{0x09, WRITABLE},
        FlagWireEntry{0x0A, WRITABLE_ONCE},
        FlagWireEntry{0x0B, FLUID_CONTAINER},
        FlagWireEntry{0x0C, FLUID},
        FlagWireEntry{0x0D, UNPASSABLE},
        FlagWireEntry{0x0E, UNMOVEABLE},
        FlagWireEntry{0x0F, BLOCK_MISSILE},
        FlagWireEntry{0x10, BLOCK_PATHFINDER},
        FlagWireEntry{0x11, PICKUPABLE},
        FlagWireEntry{0x12, HANGABLE},
        FlagWireEntry{0x13, HOOK_SOUTH},
        FlagWireEntry{0x14, HOOK_EAST},
        FlagWireEntry{0x15, ROTATABLE},
        FlagWireEntry{0x16, HAS_LIGHT},
        FlagWireEntry{0x17, DONT_HIDE},
        FlagWireEntry{0x18, FLOOR_CHANGE},
        FlagWireEntry{0x19, HAS_OFFSET},
        FlagWireEntry{0x1A, HAS_ELEVATION},
        FlagWireEntry{0x1B, LYING_OBJECT},
        FlagWireEntry{0x1C, ANIMATE_ALWAYS},
        FlagWireEntry{0x1D, MINI_MAP},
        FlagWireEntry{0x1E, LENS_HELP},
        FlagWireEntry{0x1F, FULL_GROUND},
        FlagWireEntry{0x20, IGNORE_LOOK},
        FlagWireEntry{0x24, WRAPPABLE},
        FlagWireEntry{0x25, UNWRAPPABLE},
        FlagWireEntry{0x27, HAS_BONES},
    });

    // Gen 5 (8.55/8.60 - 9.86): canonical layout + CLOTH (0x20), MARKET_ITEM (0x21), HAS_BONES (0x27)
    inline constexpr std::array<uint8_t, 256> FLAG_TABLE_GEN5 = buildFlagLookup(std::array{
        FlagWireEntry{0x00, GROUND},
        FlagWireEntry{0x01, GROUND_BORDER},
        FlagWireEntry{0x02, ON_BOTTOM},
        FlagWireEntry{0x03, ON_TOP},
        FlagWireEntry{0x04, CONTAINER},
        FlagWireEntry{0x05, STACKABLE},
        FlagWireEntry{0x06, FORCE_USE},
        FlagWireEntry{0x07, MULTI_USE},
        FlagWireEntry{0x08, WRITABLE},
        FlagWireEntry{0x09, WRITABLE_ONCE},
        FlagWireEntry{0x0A, FLUID_CONTAINER},
        FlagWireEntry{0x0B, FLUID},
        FlagWireEntry{0x0C, UNPASSABLE},
        FlagWireEntry{0x0D, UNMOVEABLE},
        FlagWireEntry{0x0E, BLOCK_MISSILE},
        FlagWireEntry{0x0F, BLOCK_PATHFINDER},
        FlagWireEntry{0x10, PICKUPABLE},
        FlagWireEntry{0x11, HANGABLE},
        FlagWireEntry{0x12, HOOK_SOUTH},
        FlagWireEntry{0x13, HOOK_EAST},
        FlagWireEntry{0x14, ROTATABLE},
        FlagWireEntry{0x15, HAS_LIGHT},
        FlagWireEntry{0x16, DONT_HIDE},
        FlagWireEntry{0x17, TRANSLUCENT},
        FlagWireEntry{0x18, HAS_OFFSET},
        FlagWireEntry{0x19, HAS_ELEVATION},
        FlagWireEntry{0x1A, LYING_OBJECT},
        FlagWireEntry{0x1B, ANIMATE_ALWAYS},
        FlagWireEntry{0x1C, MINI_MAP},
        FlagWireEntry{0x1D, LENS_HELP},
        FlagWireEntry{0x1E, FULL_GROUND},
        FlagWireEntry{0x1F, IGNORE_LOOK},
        FlagWireEntry{0x20, CLOTH},
        FlagWireEntry{0x21, MARKET_ITEM},
        FlagWireEntry{0x27, HAS_BONES},
    });

    // Gen 6 (10.10+ & 10.00): inserts NO_MOVE_ANIMATION at 0x10, DEFAULT_ACTION..TOP_EFFECT, HAS_BONES=0x27, USABLE=0xFE
    inline constexpr std::array<uint8_t, 256> FLAG_TABLE_GEN6 = buildFlagLookup(std::array{
        FlagWireEntry{0x00, GROUND},
        FlagWireEntry{0x01, GROUND_BORDER},
        FlagWireEntry{0x02, ON_BOTTOM},
        FlagWireEntry{0x03, ON_TOP},
        FlagWireEntry{0x04, CONTAINER},
        FlagWireEntry{0x05, STACKABLE},
        FlagWireEntry{0x06, FORCE_USE},
        FlagWireEntry{0x07, MULTI_USE},
        FlagWireEntry{0x08, WRITABLE},
        FlagWireEntry{0x09, WRITABLE_ONCE},
        FlagWireEntry{0x0A, FLUID_CONTAINER},
        FlagWireEntry{0x0B, FLUID},
        FlagWireEntry{0x0C, UNPASSABLE},
        FlagWireEntry{0x0D, UNMOVEABLE},
        FlagWireEntry{0x0E, BLOCK_MISSILE},
        FlagWireEntry{0x0F, BLOCK_PATHFINDER},
        FlagWireEntry{0x10, NO_MOVE_ANIMATION},
        FlagWireEntry{0x11, PICKUPABLE},
        FlagWireEntry{0x12, HANGABLE},
        FlagWireEntry{0x13, HOOK_SOUTH},
        FlagWireEntry{0x14, HOOK_EAST},
        FlagWireEntry{0x15, ROTATABLE},
        FlagWireEntry{0x16, HAS_LIGHT},
        FlagWireEntry{0x17, DONT_HIDE},
        FlagWireEntry{0x18, TRANSLUCENT},
        FlagWireEntry{0x19, HAS_OFFSET},
        FlagWireEntry{0x1A, HAS_ELEVATION},
        FlagWireEntry{0x1B, LYING_OBJECT},
        FlagWireEntry{0x1C, ANIMATE_ALWAYS},
        FlagWireEntry{0x1D, MINI_MAP},
        FlagWireEntry{0x1E, LENS_HELP},
        FlagWireEntry{0x1F, FULL_GROUND},
        FlagWireEntry{0x20, IGNORE_LOOK},
        FlagWireEntry{0x21, CLOTH},
        FlagWireEntry{0x22, MARKET_ITEM},
        FlagWireEntry{0x23, DEFAULT_ACTION},
        FlagWireEntry{0x24, WRAPPABLE},
        FlagWireEntry{0x25, UNWRAPPABLE},
        FlagWireEntry{0x26, TOP_EFFECT},
        FlagWireEntry{0x27, HAS_BONES},
        FlagWireEntry{0xFE, USABLE},
    });

    [[nodiscard]] constexpr const std::array<uint8_t, 256>& flagTableForGeneration(uint8_t generation) noexcept {
        switch (generation) {
            case 1u: return FLAG_TABLE_GEN1;
            case 2u: return FLAG_TABLE_GEN2;
            case 3u: return FLAG_TABLE_GEN3;
            case 4u: return FLAG_TABLE_GEN4;
            case 5u: return FLAG_TABLE_GEN5;
            default: return FLAG_TABLE_GEN6;
        }
    }
}

} // namespace IO
} // namespace MapEditor
