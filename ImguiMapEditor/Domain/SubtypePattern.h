#pragma once

#include <cstdint>

namespace MapEditor::Domain {

struct PatternXY {
  uint8_t x = 0;
  uint8_t y = 0;
};

// Maps stackable item count to sprite pattern slot index (0..7).
// Matches RME Redux SubtypePattern::FromCount.
[[nodiscard]] constexpr uint8_t
stackableCountToIndex(uint16_t count) noexcept {
  if (count <= 1) {
    return 0;
  }
  if (count == 2) {
    return 1;
  }
  if (count == 3) {
    return 2;
  }
  if (count == 4) {
    return 3;
  }
  if (count < 10) {
    return 4;
  }
  if (count < 25) {
    return 5;
  }
  if (count < 50) {
    return 6;
  }
  return 7;
}

// Representative stack index used in palettes/tilesets when no subtype is specified.
[[nodiscard]] constexpr uint8_t
representativeStackIndex(uint8_t pat_x) noexcept {
  return (pat_x >= 3) ? 2 : 0;
}

// Maps linear subtype pattern index onto (pattern_x, pattern_y).
[[nodiscard]] constexpr PatternXY resolveSubtypePattern(uint32_t idx,
                                                        uint8_t pat_x,
                                                        uint8_t pat_y) noexcept {
  const uint32_t px = pat_x > 0 ? pat_x : 1u;
  const uint32_t py = pat_y > 0 ? pat_y : 1u;
  return PatternXY{
      static_cast<uint8_t>(idx % px),
      static_cast<uint8_t>((idx / px) % py),
  };
}

} // namespace MapEditor::Domain
