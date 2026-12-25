#pragma once

#include "Core/Config.h"
#include "Core/FloorVisibilityMode.h"
#include <algorithm>
#include <optional>

namespace MapEditor::Core {

/**
 * Floor range calculated for multi-floor iteration and visibility (RME
 * painter's algorithm).
 */
struct FloorVisibilityRange {
  int start_z;     ///< First floor to visit (highest Z, furthest back)
  int end_z;       ///< Main floor being viewed
  int super_end_z; ///< Last floor for underground cutoff
};

/**
 * Pure algorithm class for floor iteration and parallax math.
 * Matches RME_Readonly's MapDrawer::SetupVars() floor calculation.
 *
 * Lives in Core/ so Services/, Rendering/, and UI/ share one source of truth
 * with zero Rendering dependencies.
 */
class FloorIterator {
public:
  static constexpr float TILE_SIZE = Config::Rendering::TILE_SIZE;

  [[nodiscard]] static FloorVisibilityRange calculateRange(
      int current_floor,
      FloorVisibilityMode mode = FloorVisibilityMode::ClientVisible) noexcept {
    current_floor = std::clamp(current_floor,
                               static_cast<int>(Config::Map::MIN_FLOOR),
                               static_cast<int>(Config::Map::MAX_FLOOR));
    FloorVisibilityRange range{};
    if (mode == FloorVisibilityMode::AllVisible) {
      range.start_z = Config::Map::MAX_FLOOR;
      range.end_z = current_floor;
      range.super_end_z = current_floor;
      return range;
    }

    if (current_floor <= Config::Map::GROUND_LAYER) {
      range.start_z = Config::Map::GROUND_LAYER;
      range.end_z = current_floor;
      range.super_end_z = 0;
    } else {
      range.start_z =
          std::min(static_cast<int>(Config::Map::MAX_FLOOR), current_floor + 2);
      range.end_z = current_floor;
      range.super_end_z = 8;
    }

    return range;
  }

  [[nodiscard]] static float getFloorOffset(int current_floor,
                                            int tile_z) noexcept {
    if (tile_z <= Config::Map::GROUND_LAYER) {
      return static_cast<float>(Config::Map::GROUND_LAYER - tile_z) * TILE_SIZE;
    }
    return static_cast<float>(current_floor - tile_z) * TILE_SIZE;
  }

  [[nodiscard]] static bool shouldDrawShade(int map_z,
                                            const FloorVisibilityRange &range,
                                            bool show_shade) noexcept {
    return show_shade && map_z == range.end_z && range.start_z != range.end_z;
  }

  [[nodiscard]] static bool
  shouldRenderFloor(int map_z, const FloorVisibilityRange &range) noexcept {
    return map_z >= range.end_z;
  }

  [[nodiscard]] static FloorVisibilityRange calculateRangeWithToggle(
      int current_floor, bool show_all_floors,
      FloorVisibilityMode mode = FloorVisibilityMode::ClientVisible) noexcept {
    if (!show_all_floors) {
      current_floor = std::clamp(current_floor,
                                 static_cast<int>(Config::Map::MIN_FLOOR),
                                 static_cast<int>(Config::Map::MAX_FLOOR));
      FloorVisibilityRange range{};
      range.start_z = current_floor;
      range.end_z = current_floor;
      range.super_end_z = current_floor;
      return range;
    }
    return calculateRange(current_floor, mode);
  }

  [[nodiscard]] static std::optional<int>
  getGhostHigherFloor(int current_floor, bool ghost_higher_enabled) noexcept {
    if (!ghost_higher_enabled || current_floor <= Config::Map::MIN_FLOOR ||
        current_floor > Config::Map::MAX_FLOOR) {
      return std::nullopt;
    }
    return current_floor - 1;
  }

  [[nodiscard]] static std::optional<int>
  getGhostLowerFloor(int current_floor, bool ghost_lower_enabled) noexcept {
    if (!ghost_lower_enabled || current_floor < Config::Map::MIN_FLOOR ||
        current_floor >= Config::Map::MAX_FLOOR) {
      return std::nullopt;
    }
    return current_floor + 1;
  }

  /// Ghost floor alpha (RME uses 96/255 ~= 0.38)
  static constexpr float GHOST_ALPHA = 96.0f / 255.0f;
};

} // namespace MapEditor::Core
