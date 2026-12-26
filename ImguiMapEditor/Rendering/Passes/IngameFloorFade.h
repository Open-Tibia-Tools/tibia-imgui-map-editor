#pragma once

#include <array>
#include <cstdint>

namespace MapEditor {
namespace Rendering {

struct FloorFadeUpdate {
  int first_visible_floor = 7;
  int last_visible_floor = 7;
  int render_start_z = 7;
  int render_end_z = 7;
};

/**
 * OTClient-style per-floor fading and transparency state machine for
 * IngamePreviewRenderer (isolated from main editor viewport rendering).
 */
class IngameFloorFade {
public:
  static constexpr int MAX_Z = 15;
  static constexpr float ALPHA_EPSILON = 0.001f;
  static constexpr float OPAQUE_THRESHOLD = 1.0f - ALPHA_EPSILON;

  IngameFloorFade();

  void reset() noexcept;

  FloorFadeUpdate update(int fade_duration_ms,
                         int first_visible_floor, int last_visible_floor,
                         int cam_x, int cam_y, int cam_z, int64_t now_ms,
                         int unclipped_first_floor) noexcept;

  [[nodiscard]] float getFloorAlpha(int z) const noexcept;
  [[nodiscard]] bool isFloorFadingOut(int z) const noexcept;
  [[nodiscard]] int getCachedFirstVisibleFloor() const noexcept {
    return cached_first_visible_;
  }
  [[nodiscard]] int getCachedLastVisibleFloor() const noexcept {
    return cached_last_visible_;
  }

private:
  static constexpr int NUM_FLOORS = MAX_Z + 1;
  static constexpr int TELEPORT_SNAP_THRESHOLD = 3;

  void snapTo(int first_visible, int last_visible, int64_t now_ms) noexcept;

  bool initialized_ = false;
  int last_cam_x_ = 0;
  int last_cam_y_ = 0;
  int last_cam_z_ = -1;
  int cached_first_visible_ = 7;
  int cached_last_visible_ = 7;
  std::array<float, NUM_FLOORS> floor_alphas_{};
  std::array<float, NUM_FLOORS> floor_targets_{};
  std::array<int64_t, NUM_FLOORS> floor_fade_start_ms_{};
  std::array<int64_t, NUM_FLOORS> floor_fade_duration_ms_{};
};

} // namespace Rendering
} // namespace MapEditor
