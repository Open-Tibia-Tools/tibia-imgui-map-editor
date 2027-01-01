#pragma once

#include <cstdint>
#include <optional>

namespace MapEditor::Domain {

struct MinimapCameraSnapshot {
  float center_x = 0.0f;
  float center_y = 0.0f;
  int16_t floor = 7;
};

enum class MinimapDetachAxis : uint8_t {
  None = 0u,
  Pan = 1u << 0,
  Floor = 1u << 1,
};

[[nodiscard]] constexpr MinimapDetachAxis
operator|(MinimapDetachAxis a, MinimapDetachAxis b) noexcept {
  return static_cast<MinimapDetachAxis>(static_cast<uint8_t>(a) |
                                        static_cast<uint8_t>(b));
}

[[nodiscard]] constexpr bool hasMinimapDetach(MinimapDetachAxis axes,
                                              MinimapDetachAxis bit) noexcept {
  return (static_cast<uint8_t>(axes) & static_cast<uint8_t>(bit)) != 0u;
}

struct MinimapViewState {
  double center_x = 0.0;
  double center_y = 0.0;
  int16_t floor = 7;
  int zoom_step = 8; // 0..15, step 8 == 1:1 (1.0 tile/px)
  bool show_all_floors = true;
  bool auto_follow_camera = true;
  bool sync_camera_zoom = false;
  MinimapDetachAxis detach_axes = MinimapDetachAxis::None;
  std::optional<MinimapCameraSnapshot> last_main_camera;
  bool initialized = false;
};

} // namespace MapEditor::Domain
