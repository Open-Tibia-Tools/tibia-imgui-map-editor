#pragma once
/**
 * @file BorderLookupService.h
 * @brief Provides border type lookups for ground brush auto-bordering.
 *
 * The 256-entry lookup table maps 8-neighbor bitmasks to packed border types.
 * Up to 4 border types can be packed into a single uint32_t value.
 */

#include "Brushes/Enums/BrushEnums.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor {
namespace Services {
namespace Brushes {

using ::MapEditor::Brushes::EdgeType;
using ::MapEditor::Brushes::TileNeighbor;

/**
 * Lookup service for auto-border calculation.
 *
 * Uses a 256-entry table (indexed by TileNeighbor bitmask) to determine
 * which border types to place based on neighboring tiles.
 */
class BorderLookupService {
public:
  struct UnpackedEdges {
    std::array<EdgeType, 4> edges{};
    uint8_t count = 0;

    [[nodiscard]] const EdgeType *begin() const noexcept { return edges.data(); }
    [[nodiscard]] const EdgeType *end() const noexcept {
      return edges.data() + count;
    }
    [[nodiscard]] bool empty() const noexcept { return count == 0; }
    [[nodiscard]] size_t size() const noexcept { return count; }
    [[nodiscard]] EdgeType operator[](size_t index) const noexcept {
      return edges[index];
    }
  };

  BorderLookupService();

  /**
   * Get packed border types for neighbor configuration.
   * @param neighbors 8-bit TileNeighbor bitmask
   * @return Packed value: (type1) | (type2 << 8) | (type3 << 16) | (type4 <<
   * 24)
   */
  [[nodiscard]] uint32_t getBorderTypes(TileNeighbor neighbors) const noexcept;

  /**
   * Unpack border types from packed value with zero heap allocations.
   */
  [[nodiscard]] static UnpackedEdges unpackFast(uint32_t packed) noexcept;

  /**
   * Unpack border types from packed value.
   * @param packed The packed border value
   * @return Vector of 0-4 EdgeType values (excludes None)
   */
  static std::vector<EdgeType> unpack(uint32_t packed);

};

} // namespace Brushes
} // namespace Services
} // namespace MapEditor
