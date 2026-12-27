#pragma once

#include "Domain/FluidColorMap.h"
#include "Domain/ItemType.h"
#include "Domain/SubtypePattern.h"
#include <algorithm>
#include <cstdint>
#include <optional>

namespace MapEditor::Utils {

struct PatternCoord {
  uint8_t x = 0;
  uint8_t y = 0;
  uint8_t z = 0;
};

struct MapPatternContext {
  int tile_x = 0;
  int tile_y = 0;
  int tile_z = 0;
  uint16_t subtype = 0;
  bool has_subtype = false;
  bool hook_south = false;
  bool hook_east = false;
  uint8_t fallback_wall_pattern = 0;
  Domain::FluidMapping fluid_mapping = Domain::FluidMapping::Tfs;
};

[[nodiscard]] inline uint8_t euclidModU8(int value, uint8_t modulus) noexcept {
  const int m = std::max<int>(1, modulus);
  int r = value % m;
  if (r < 0) {
    r += m;
  }
  return static_cast<uint8_t>(r);
}

[[nodiscard]] inline PatternCoord
calculateMapPattern(const Domain::ItemType &type,
                    const MapPatternContext &ctx) noexcept {
  const uint8_t pat_x = std::max<uint8_t>(1, type.pattern_x);
  const uint8_t pat_y = std::max<uint8_t>(1, type.pattern_y);
  const uint8_t pat_z = std::max<uint8_t>(1, type.pattern_z);

  if (type.isHangable()) {
    uint8_t px = ctx.hook_south ? 1u : (ctx.hook_east ? 2u : ctx.fallback_wall_pattern);
    if (px >= pat_x) {
      px = 0;
    }
    return PatternCoord{px, 0, 0};
  }

  if (type.isFluidContainer() || type.isSplash()) {
    const uint16_t fluid = ctx.has_subtype ? ctx.subtype : Domain::LIQUID_NONE;
    const uint16_t slot_count = static_cast<uint16_t>(pat_x) * pat_y;
    const uint8_t idx = Domain::serverFluidToSpritePatternForSlots(
        fluid, slot_count, ctx.fluid_mapping);
    const auto pxy = Domain::resolveSubtypePattern(idx, pat_x, pat_y);
    return PatternCoord{pxy.x, pxy.y, 0};
  }

  if (type.isStackable()) {
    const uint16_t count = ctx.has_subtype ? ctx.subtype : 1u;
    const uint8_t idx = Domain::stackableCountToIndex(count);
    const auto pxy = Domain::resolveSubtypePattern(idx, pat_x, pat_y);
    return PatternCoord{pxy.x, pxy.y, 0};
  }

  return PatternCoord{
      euclidModU8(ctx.tile_x, pat_x),
      euclidModU8(ctx.tile_y, pat_y),
      euclidModU8(ctx.tile_z, pat_z),
  };
}

[[nodiscard]] inline PatternCoord
calculateUiPattern(
    const Domain::ItemType &type,
    std::optional<uint16_t> subtype = std::nullopt,
    Domain::FluidMapping fluid_mapping = Domain::FluidMapping::Tfs) noexcept {
  const uint8_t pat_x = std::max<uint8_t>(1, type.pattern_x);
  const uint8_t pat_y = std::max<uint8_t>(1, type.pattern_y);

  if (type.isHangable()) {
    return PatternCoord{static_cast<uint8_t>((pat_x > 1) ? 1u : 0u), 0, 0};
  }

  if (type.isFluidContainer() || type.isSplash()) {
    const uint16_t fluid = subtype.value_or(Domain::LIQUID_WATER);
    const uint16_t slot_count = static_cast<uint16_t>(pat_x) * pat_y;
    const uint8_t idx = Domain::serverFluidToSpritePatternForSlots(
        fluid, slot_count, fluid_mapping);
    const auto pxy = Domain::resolveSubtypePattern(idx, pat_x, pat_y);
    return PatternCoord{pxy.x, pxy.y, 0};
  }

  if (type.isStackable()) {
    const uint8_t idx = subtype.has_value()
                            ? Domain::stackableCountToIndex(*subtype)
                            : Domain::representativeStackIndex(pat_x);
    const auto pxy = Domain::resolveSubtypePattern(idx, pat_x, pat_y);
    return PatternCoord{pxy.x, pxy.y, 0};
  }

  return PatternCoord{0, 0, 0};
}

} // namespace MapEditor::Utils
