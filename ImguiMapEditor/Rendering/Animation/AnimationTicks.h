#pragma once

#include <cstdint>

namespace MapEditor {
namespace Rendering {

struct AnimationTicks {
  int64_t global_ms = 0;   // Paused/0 when animate_items is off
  int64_t creature_ms = 0; // Independent clock for creatures & UI

  static AnimationTicks calculate(int64_t frame_time_ms) {
    return {frame_time_ms, frame_time_ms};
  }
  static AnimationTicks calculate(int64_t tile_time_ms,
                                  int64_t creature_time_ms) {
    return {tile_time_ms, creature_time_ms};
  }
};

} // namespace Rendering
} // namespace MapEditor
