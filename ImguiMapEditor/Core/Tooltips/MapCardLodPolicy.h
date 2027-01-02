#pragma once

#include "Core/Config.h"
#include <cmath>
#include <cstdint>

namespace MapEditor::Core::Tooltips {

enum class MapCardZoomTier : uint8_t {
  Hidden = 0,        // zoom < 0.20f (or non-finite / <= 0)
  Macro = 1,         // [0.20f, 0.33f): Waypoint, TownTemple, House, Zone
  Item = 2,          // [0.33f, 0.67f): adds TileAttribute (no container grid)
  ContainerGrid = 3, // >= 0.67f: adds 5-col container sprite grid (max 33 slots)
};

inline constexpr float kMacroZoomThreshold = Config::Rendering::LOD::THRESHOLD;
inline constexpr float kItemZoomThreshold = 0.33f;
inline constexpr float kContainerGridZoomThreshold = 0.67f;

[[nodiscard]] inline MapCardZoomTier
resolveMapCardZoomTier(float zoom) noexcept {
  if (!std::isfinite(zoom) || zoom <= 0.0f || zoom < kMacroZoomThreshold) {
    return MapCardZoomTier::Hidden;
  }
  if (zoom < kItemZoomThreshold) {
    return MapCardZoomTier::Macro;
  }
  if (zoom < kContainerGridZoomThreshold) {
    return MapCardZoomTier::Item;
  }
  return MapCardZoomTier::ContainerGrid;
}

[[nodiscard]] constexpr bool
isMapCardTierVisible(MapCardZoomTier active_tier,
                     MapCardZoomTier min_tier) noexcept {
  return active_tier != MapCardZoomTier::Hidden &&
         min_tier != MapCardZoomTier::Hidden &&
         static_cast<uint8_t>(active_tier) >= static_cast<uint8_t>(min_tier);
}

} // namespace MapEditor::Core::Tooltips
