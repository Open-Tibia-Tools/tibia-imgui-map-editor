#pragma once

#include "Core/FlatHashMap.h"
#include <cstddef>
#include <cstdint>
#include <functional>

namespace MapEditor {
namespace Domain {

/**
 * Represents a 3D position in the map (x, y, z)
 * - x, y: horizontal coordinates
 * - z: floor level (0-15, where 7 is ground level)
 */
struct Position {
    int32_t x = 0;
    int32_t y = 0;
    int16_t z = 7;  // Ground floor by default

    constexpr Position() noexcept = default;
    constexpr Position(int32_t x, int32_t y, int16_t z) noexcept
        : x(x), y(y), z(z) {}

    constexpr bool operator==(const Position& other) const noexcept {
        return x == other.x && y == other.y && z == other.z;
    }

    constexpr bool operator!=(const Position& other) const noexcept {
        return !(*this == other);
    }

    constexpr bool operator<(const Position& other) const noexcept {
        if (z != other.z) return z < other.z;
        if (y != other.y) return y < other.y;
        return x < other.x;
    }

    // Check if position is valid (within map bounds)
    [[nodiscard]] constexpr bool isValid() const noexcept {
        return x >= 0 && y >= 0 && z >= 0 && z <= 15;
    }

    // Check if horizontal coordinates are strictly positive (placed Tibia
    // coordinates such as house entries and waypoints; 0 is the unset sentinel)
    [[nodiscard]] constexpr bool isPositive() const noexcept {
        return x > 0 && y > 0;
    }

    // Generate a well-mixed 64-bit SplitMix64 hash suitable for both
    // open-addressing (Core::FlatHashMap) and node-based hash containers.
    [[nodiscard]] constexpr uint64_t hash() const noexcept {
        const uint64_t xy =
            (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) |
            static_cast<uint64_t>(static_cast<uint32_t>(y));
        const uint64_t mixed =
            xy ^ (static_cast<uint64_t>(static_cast<uint16_t>(z)) *
                  0x9e3779b97f4a7c15ULL);
        return Core::splitMix64(mixed);
    }

    /**
     * Pack position into a single 64-bit value.
     * Layout:
     * - Bits 0-7:   z (8 bits)
     * - Bits 8-35:  y (28 bits)
     * - Bits 36-63: x (28 bits)
     *
     * Supports signed values for X/Y in range [-134,217,728, 134,217,727].
     * Z is truncated to 8 bits (0-255).
     */
    [[nodiscard]] constexpr uint64_t pack() const noexcept {
        const uint64_t x_part = (static_cast<uint64_t>(x) & 0xFFFFFFFULL) << 36;
        const uint64_t y_part = (static_cast<uint64_t>(y) & 0xFFFFFFFULL) << 8;
        const uint64_t z_part = static_cast<uint64_t>(z) & 0xFFULL;
        return x_part | y_part | z_part;
    }

    // Unpack a position from a 64-bit value
    [[nodiscard]] static constexpr Position unpack(uint64_t packed) noexcept {
        const int16_t z = static_cast<int16_t>(packed & 0xFFULL);

        uint32_t uy = static_cast<uint32_t>((packed >> 8) & 0xFFFFFFFULL);
        if ((uy & 0x08000000u) != 0u) {
            uy |= 0xF0000000u;
        }
        uint32_t ux = static_cast<uint32_t>((packed >> 36) & 0xFFFFFFFULL);
        if ((ux & 0x08000000u) != 0u) {
            ux |= 0xF0000000u;
        }

        return Position(static_cast<int32_t>(ux), static_cast<int32_t>(uy), z);
    }
};

struct PositionHash {
    [[nodiscard]] constexpr size_t operator()(const Position& pos) const noexcept {
        return static_cast<size_t>(pos.hash());
    }
};

struct ViewportTileBounds {
    int32_t min_x = 0;
    int32_t min_y = 0;
    int32_t max_x = 0;
    int32_t max_y = 0;

    bool operator==(const ViewportTileBounds &) const noexcept = default;
};

// Floor constants
constexpr int16_t FLOOR_MIN = 0;
constexpr int16_t FLOOR_MAX = 15;
constexpr int16_t FLOOR_GROUND = 7;

} // namespace Domain
} // namespace MapEditor

// Hash specialization for std::unordered_map / std::unordered_set
namespace std {
template<>
struct hash<MapEditor::Domain::Position> {
    [[nodiscard]] constexpr size_t operator()(const MapEditor::Domain::Position& pos) const noexcept {
        return static_cast<size_t>(pos.hash());
    }
};
} // namespace std
