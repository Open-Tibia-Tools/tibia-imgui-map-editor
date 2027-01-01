#pragma once

#include "Domain/ItemType.h"
#include <cstdint>
#include <utility>
#include <vector>

namespace MapEditor {
namespace Rendering {

struct ItemAnimation {
  static int64_t euclideanModulo(int64_t a, int64_t m) noexcept;

  [[nodiscard]] static bool isAsync(const Domain::ItemType &item) noexcept;

  static int getPhase(const Domain::ItemType &item, int64_t global_ms,
                      int tile_x, int tile_y, int tile_z);

  static int getPhaseFromAnimation(
      int frames, bool has_animation_data, uint8_t animation_mode,
      int32_t loop_count, uint8_t start_frame,
      const std::vector<std::pair<uint32_t, uint32_t>> &durations,
      uint32_t total_duration, int64_t global_ms, int tile_x = 0,
      int tile_y = 0, int tile_z = 0) noexcept;

  static int getPhaseFromFrames(
      int frames, int64_t global_ms,
      const std::vector<std::pair<uint32_t, uint32_t>> *durations = nullptr,
      uint32_t total_dur = 0) noexcept;

private:
  static int64_t phaseDuration(
      const std::vector<std::pair<uint32_t, uint32_t>> &durations,
      size_t phase) noexcept;
  static int getPingPongPhase(int64_t raw_phase, int frames) noexcept;
};

} // namespace Rendering
} // namespace MapEditor
