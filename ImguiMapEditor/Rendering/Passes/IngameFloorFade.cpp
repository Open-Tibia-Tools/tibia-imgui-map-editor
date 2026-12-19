#include "Rendering/Passes/IngameFloorFade.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace MapEditor {
namespace Rendering {

IngameFloorFade::IngameFloorFade() { reset(); }

void IngameFloorFade::reset() noexcept {
  initialized_ = false;
  last_mode_ = Domain::FloorViewMode::Fade;
  last_cam_x_ = 0;
  last_cam_y_ = 0;
  last_cam_z_ = -1;
  cached_first_visible_ = 7;
  cached_last_visible_ = 7;
  floor_alphas_.fill(0.0f);
  floor_targets_.fill(0.0f);
  floor_fade_start_ms_.fill(0);
  floor_fade_duration_ms_.fill(0);
}

void IngameFloorFade::snapTo(int first_visible, int last_visible,
                             int64_t now_ms) noexcept {
  for (int z = 0; z < NUM_FLOORS; ++z) {
    const float alpha = (z >= first_visible && z <= last_visible) ? 1.0f : 0.0f;
    floor_alphas_[z] = alpha;
    floor_targets_[z] = alpha;
    floor_fade_start_ms_[z] = now_ms;
    floor_fade_duration_ms_[z] = 0;
  }
}

void IngameFloorFade::setTransparentModeAlphas(int first_visible,
                                               int last_visible,
                                               int unclipped_first_floor,
                                               int64_t now_ms) noexcept {
  for (int z = 0; z < NUM_FLOORS; ++z) {
    float alpha = 0.0f;
    if (z >= unclipped_first_floor && z < first_visible) {
      alpha = TRANSPARENT_FAR_ALPHA;
    } else if (z >= first_visible && z <= last_visible) {
      alpha = 1.0f;
    }
    floor_alphas_[z] = alpha;
    floor_targets_[z] = alpha;
    floor_fade_start_ms_[z] = now_ms;
    floor_fade_duration_ms_[z] = 0;
  }
}

FloorFadeUpdate IngameFloorFade::update(Domain::FloorViewMode mode,
                                        int fade_duration_ms,
                                        int first_visible_floor,
                                        int last_visible_floor, int cam_x,
                                        int cam_y, int cam_z, int64_t now_ms,
                                        int unclipped_first_floor) noexcept {
  const int first_vis = std::clamp(first_visible_floor, 0, MAX_Z);
  const int last_vis = std::clamp(last_visible_floor, first_vis, MAX_Z);
  const int unclipped_first = std::clamp(unclipped_first_floor, 0, first_vis);
  const int clamped_dur = std::max(0, fade_duration_ms);

  const int dx = std::abs(cam_x - last_cam_x_);
  const int dy = std::abs(cam_y - last_cam_y_);
  const bool teleported = !initialized_ || cam_z != last_cam_z_ ||
                          std::max(dx, dy) >= TELEPORT_SNAP_THRESHOLD;
  const bool mode_changed = (last_mode_ != mode);

  if (mode == Domain::FloorViewMode::AlwaysTransparent) {
    setTransparentModeAlphas(first_vis, last_vis, unclipped_first, now_ms);
    cached_first_visible_ = first_vis;
    cached_last_visible_ = last_vis;
    last_mode_ = mode;
    last_cam_x_ = cam_x;
    last_cam_y_ = cam_y;
    last_cam_z_ = cam_z;
    initialized_ = true;
    return FloorFadeUpdate{first_vis, last_vis, last_vis, unclipped_first};
  }

  if (mode != Domain::FloorViewMode::Fade || clamped_dur == 0 || teleported ||
      mode_changed) {
    snapTo(first_vis, last_vis, now_ms);
    cached_first_visible_ = first_vis;
    cached_last_visible_ = last_vis;
    last_mode_ = mode;
    last_cam_x_ = cam_x;
    last_cam_y_ = cam_y;
    last_cam_z_ = cam_z;
    initialized_ = true;
    return FloorFadeUpdate{first_vis, last_vis, last_vis, first_vis};
  }

  // Advance any active fades to `now_ms` before handling reversals so the
  // shift calculation matches OTClient Kondra OTCv8 exact continuity.
  for (int z = 0; z < NUM_FLOORS; ++z) {
    const float target = floor_targets_[z];
    if (std::abs(floor_alphas_[z] - target) <= ALPHA_EPSILON) {
      floor_alphas_[z] = target;
      continue;
    }
    const int64_t dur = std::max<int64_t>(1, floor_fade_duration_ms_[z]);
    const int64_t elapsed = std::max<int64_t>(0, now_ms - floor_fade_start_ms_[z]);
    const float progress =
        std::clamp(static_cast<float>(elapsed) / static_cast<float>(dur), 0.0f, 1.0f);
    floor_alphas_[z] = (target > 0.5f) ? progress : (1.0f - progress);
    if (progress >= 1.0f) {
      floor_alphas_[z] = target;
    }
  }

  // Apply new visibility targets with reversal shift = max(0, duration - elapsed).
  const int64_t dur = std::max<int64_t>(1, static_cast<int64_t>(clamped_dur));
  for (int z = 0; z < NUM_FLOORS; ++z) {
    const float target = (z >= first_vis && z <= last_vis) ? 1.0f : 0.0f;
    if (z > last_vis) {
      floor_alphas_[z] = 0.0f;
      floor_targets_[z] = 0.0f;
      floor_fade_start_ms_[z] = now_ms;
      floor_fade_duration_ms_[z] = 0;
      continue;
    }

    if (std::abs(target - floor_targets_[z]) > ALPHA_EPSILON) {
      const float current = std::clamp(floor_alphas_[z], 0.0f, 1.0f);
      const float completed = (target > 0.5f) ? current : (1.0f - current);
      const int64_t shift = static_cast<int64_t>(
          std::llround(completed * static_cast<float>(dur)));
      floor_targets_[z] = target;
      floor_fade_start_ms_[z] = now_ms - shift;
      floor_fade_duration_ms_[z] = dur;
    }
  }

  // Extend render_end_z upward to include any upper roof still fading out.
  int render_end_z = first_vis;
  for (int z = unclipped_first; z < first_vis; ++z) {
    if (floor_alphas_[z] > ALPHA_EPSILON) {
      render_end_z = z;
      break;
    }
  }

  cached_first_visible_ = first_vis;
  cached_last_visible_ = last_vis;
  last_mode_ = mode;
  last_cam_x_ = cam_x;
  last_cam_y_ = cam_y;
  last_cam_z_ = cam_z;
  initialized_ = true;

  return FloorFadeUpdate{first_vis, last_vis, last_vis, render_end_z};
}

float IngameFloorFade::getFloorAlpha(int z) const noexcept {
  if (z < 0 || z > MAX_Z) {
    return 0.0f;
  }
  return floor_alphas_[z];
}

bool IngameFloorFade::isFloorFadingOut(int z) const noexcept {
  if (z < 0 || z > MAX_Z) {
    return false;
  }
  if (last_mode_ != Domain::FloorViewMode::Fade) {
    return false;
  }
  const float alpha = floor_alphas_[z];
  return z < cached_first_visible_ && alpha > 0.0f && alpha < 1.0f;
}

bool IngameFloorFade::isFloorTransparentMode(int z) const noexcept {
  if (z < 0 || z > MAX_Z) {
    return false;
  }
  return last_mode_ == Domain::FloorViewMode::AlwaysTransparent &&
         z < cached_first_visible_;
}

} // namespace Rendering
} // namespace MapEditor
