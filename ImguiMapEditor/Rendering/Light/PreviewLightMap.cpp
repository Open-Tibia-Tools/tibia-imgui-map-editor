#include "Rendering/Light/PreviewLightMap.h"
#include "Rendering/Light/LightColorPalette.h"
#include "Rendering/Light/LightCompute.h"
#include <algorithm>

namespace MapEditor::Rendering {

void PreviewLightMap::beginFrame(int grid_w, int grid_h, int tile_size_px,
                                 uint8_t ambient_intensity,
                                 uint8_t ambient_color) {
  grid_w_ = std::max(0, grid_w);
  grid_h_ = std::max(0, grid_h);
  tile_size_px_ = std::max(1, tile_size_px);
  ambient_intensity_ = ambient_intensity;
  ambient_color_ = ambient_color;
  last_reset_light_count_ = 0;
  lights_.clear();

  const size_t area =
      static_cast<size_t>(grid_w_) * static_cast<size_t>(grid_h_);
  tile_light_start_.assign(area, 0u);
  pixels_.resize(area * 4u);
  pixels_dirty_ = true;
}

void PreviewLightMap::resetShade(int grid_x, int grid_y) {
  if (grid_x < 0 || grid_y < 0 || grid_x >= grid_w_ || grid_y >= grid_h_) {
    return;
  }
  const size_t index =
      static_cast<size_t>(grid_y) * static_cast<size_t>(grid_w_) +
      static_cast<size_t>(grid_x);
  if (tile_light_start_[index] != lights_.size()) {
    tile_light_start_[index] = lights_.size();
    pixels_dirty_ = true;
  }
  last_reset_light_count_ = lights_.size();
}

void PreviewLightMap::addLight(float pixel_x, float pixel_y, uint8_t intensity,
                               uint8_t color) {
  if (intensity == 0) {
    return;
  }

  // Only merge with the immediately preceding light if no resetShade() barrier
  // occurred in between, so upper-floor lights are never absorbed below a reset.
  if (lights_.size() > last_reset_light_count_) {
    Entry &prev = lights_.back();
    if (prev.px == pixel_x && prev.py == pixel_y && prev.color == color) {
      const uint8_t merged = std::max(prev.intensity, intensity);
      if (merged != prev.intensity) {
        prev.intensity = merged;
        pixels_dirty_ = true;
      }
      return;
    }
  }

  lights_.push_back(Entry{pixel_x, pixel_y, intensity, color});
  pixels_dirty_ = true;
}

void PreviewLightMap::resolvePixels() {
  if (grid_w_ <= 0 || grid_h_ <= 0 || !pixels_dirty_) {
    return;
  }

  const auto &pal = LightColorPalette::floatTable();
  const auto &amb = pal[ambient_color_];
  const float amb_scale = static_cast<float>(ambient_intensity_) / 255.0f;
  const int base_r = std::clamp(static_cast<int>(amb.r * amb_scale * 255.0f), 0, 255);
  const int base_g = std::clamp(static_cast<int>(amb.g * amb_scale * 255.0f), 0, 255);
  const int base_b = std::clamp(static_cast<int>(amb.b * amb_scale * 255.0f), 0, 255);

  const float tile_size_f = static_cast<float>(tile_size_px_);
  const float inv_tile_size = 1.0f / tile_size_f;
  const size_t light_count = lights_.size();

  for (int y = 0; y < grid_h_; ++y) {
    const float center_y = (static_cast<float>(y) + 0.5f) * tile_size_f;
    const size_t row_base =
        static_cast<size_t>(y) * static_cast<size_t>(grid_w_);

    for (int x = 0; x < grid_w_; ++x) {
      const float center_x = (static_cast<float>(x) + 0.5f) * tile_size_f;
      const size_t index = row_base + static_cast<size_t>(x);

      int r = base_r;
      int g = base_g;
      int b = base_b;

      for (size_t i = tile_light_start_[index]; i < light_count; ++i) {
        const Entry &light = lights_[i];
        const float dx_tiles = (center_x - light.px) * inv_tile_size;
        const float dy_tiles = (center_y - light.py) * inv_tile_size;
        const float intensity = computeLightAttenuationSq(
            dx_tiles * dx_tiles + dy_tiles * dy_tiles,
            static_cast<float>(light.intensity));
        if (intensity <= 0.0f) {
          continue;
        }

        const auto &lc = pal[light.color];
        r = std::max(r, static_cast<int>(lc.r * intensity * 255.0f));
        g = std::max(g, static_cast<int>(lc.g * intensity * 255.0f));
        b = std::max(b, static_cast<int>(lc.b * intensity * 255.0f));
      }

      const size_t px_idx = index * 4u;
      pixels_[px_idx + 0] = static_cast<uint8_t>(std::min(r, 255));
      pixels_[px_idx + 1] = static_cast<uint8_t>(std::min(g, 255));
      pixels_[px_idx + 2] = static_cast<uint8_t>(std::min(b, 255));
      pixels_[px_idx + 3] = 255u;
    }
  }
  pixels_dirty_ = false;
}

} // namespace MapEditor::Rendering
