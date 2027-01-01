#pragma once

#include "Core/Config.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <string>

namespace MapEditor::Rendering {

/**
 * Pure minimap camera, zoom-step, and coordinate-transform model.
 * Keeps SDL_GPU rendering code decoupled from viewport math.
 */
struct MinimapViewport {
  static constexpr int NUM_ZOOM_STEPS = 16;
  static constexpr int DEFAULT_ZOOM_STEP = 8; // 1:1 (1.0 tile/pixel)
  static constexpr std::array<double, NUM_ZOOM_STEPS> kZoomFactors = {
      16.0, 12.0, 8.0, 6.0, 4.0, 3.0, 2.0, 1.5,
      1.0, 0.75, 0.5, 0.375, 0.25, 0.1875, 0.125, 0.0625};

  struct VisibleWorldRect {
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
  };

  double center_x = 0.0;
  double center_y = 0.0;
  int16_t floor = 7;
  int zoom_step = DEFAULT_ZOOM_STEP;
  int view_width = 0;
  int view_height = 0;

  [[nodiscard]] static VisibleWorldRect
  computeVisibleWorldRect(double cx, double cy, int vw, int vh,
                          double tpp) noexcept {
    const double half_w = static_cast<double>(vw) * 0.5 * tpp;
    const double half_h = static_cast<double>(vh) * 0.5 * tpp;
    return {cx - half_w, cy - half_h, cx + half_w, cy + half_h};
  }

  [[nodiscard]] double getTilesPerPixel() const noexcept {
    return kZoomFactors[static_cast<size_t>(zoom_step)];
  }

  [[nodiscard]] VisibleWorldRect getVisibleWorldRect() const noexcept {
    return computeVisibleWorldRect(center_x, center_y, view_width, view_height,
                                   getTilesPerPixel());
  }

  [[nodiscard]] bool setViewportSize(int vw, int vh) noexcept {
    if (vw > 0 && vh > 0 && (vw != view_width || vh != view_height)) {
      view_width = vw;
      view_height = vh;
      return true;
    }
    return false;
  }

  [[nodiscard]] bool setViewCenter(double x, double y) noexcept {
    if (std::abs(center_x - x) > 1e-6 || std::abs(center_y - y) > 1e-6) {
      center_x = x;
      center_y = y;
      return true;
    }
    return false;
  }

  [[nodiscard]] bool panByPixels(double dx, double dy) noexcept {
    const double tpp = getTilesPerPixel();
    return setViewCenter(center_x - dx * tpp, center_y - dy * tpp);
  }

  [[nodiscard]] bool setFloor(int16_t next_floor) noexcept {
    next_floor = std::clamp<int16_t>(next_floor, Config::Map::MIN_FLOOR,
                                     Config::Map::MAX_FLOOR);
    if (floor != next_floor) {
      floor = next_floor;
      return true;
    }
    return false;
  }

  [[nodiscard]] bool setZoomStep(int step) noexcept {
    step = std::clamp(step, 0, NUM_ZOOM_STEPS - 1);
    if (zoom_step != step) {
      zoom_step = step;
      return true;
    }
    return false;
  }

  [[nodiscard]] bool zoomAtScreenPoint(int delta_steps, double local_x,
                                       double local_y) noexcept {
    const int new_step =
        std::clamp(zoom_step + delta_steps, 0, NUM_ZOOM_STEPS - 1);
    if (new_step == zoom_step) {
      return false;
    }
    const double old_tpp = kZoomFactors[static_cast<size_t>(zoom_step)];
    const double new_tpp = kZoomFactors[static_cast<size_t>(new_step)];
    const double off_x = local_x - static_cast<double>(view_width) * 0.5;
    const double off_y = local_y - static_cast<double>(view_height) * 0.5;
    const double world_x = center_x + off_x * old_tpp;
    const double world_y = center_y + off_y * old_tpp;
    zoom_step = new_step;
    center_x = world_x - off_x * new_tpp;
    center_y = world_y - off_y * new_tpp;
    return true;
  }

  [[nodiscard]] bool syncZoomToViewport(double vis_tiles_w, double vis_tiles_h,
                                        int vw, int vh) noexcept {
    if (vis_tiles_w <= 0.0 || vis_tiles_h <= 0.0 || vw <= 0 || vh <= 0) {
      return false;
    }
    const double base_tpp = std::max(vis_tiles_w / static_cast<double>(vw),
                                     vis_tiles_h / static_cast<double>(vh));
    const double target_tpp = base_tpp * 1.15;
    int best_step = 0;
    for (int i = NUM_ZOOM_STEPS - 1; i >= 0; --i) {
      if (kZoomFactors[static_cast<size_t>(i)] >= target_tpp) {
        best_step = i;
        break;
      }
    }
    return setZoomStep(best_step);
  }

  [[nodiscard]] std::string getZoomLabel() const {
    return std::to_string(zoom_step + 1);
  }

  [[nodiscard]] std::string getZoomRatioString() const {
    const double tpp = getTilesPerPixel();
    if (tpp >= 1.0) {
      const int ratio = static_cast<int>(std::lround(tpp));
      return (std::abs(tpp - ratio) < 0.01) ? std::format("1:{}", ratio)
                                            : std::format("1:{:.1f}", tpp);
    }
    const double ppt = 1.0 / tpp;
    const int mag = static_cast<int>(std::lround(ppt));
    return (std::abs(ppt - mag) < 0.01) ? std::format("x{}", mag)
                                        : std::format("x{:.1f}", ppt);
  }

  void screenToWorld(double sx, double sy, int32_t &world_x,
                     int32_t &world_y) const noexcept {
    const VisibleWorldRect vis = getVisibleWorldRect();
    const double tpp = getTilesPerPixel();
    world_x = static_cast<int32_t>(std::floor(vis.min_x + sx * tpp));
    world_y = static_cast<int32_t>(std::floor(vis.min_y + sy * tpp));
  }

  void worldToScreen(double world_x, double world_y, float &sx,
                     float &sy) const noexcept {
    const VisibleWorldRect vis = getVisibleWorldRect();
    const double tpp = getTilesPerPixel();
    sx = static_cast<float>((world_x - vis.min_x) / tpp);
    sy = static_cast<float>((world_y - vis.min_y) / tpp);
  }

  void worldToScreen(int32_t world_x, int32_t world_y, int &sx,
                     int &sy) const noexcept {
    float fx = 0.0f;
    float fy = 0.0f;
    worldToScreen(static_cast<double>(world_x), static_cast<double>(world_y),
                  fx, fy);
    sx = static_cast<int>(std::lround(fx));
    sy = static_cast<int>(std::lround(fy));
  }
};

} // namespace MapEditor::Rendering
