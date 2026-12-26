#include "Rendering/Light/PreviewLightMap.h"
#include "Rendering/Light/LightColorPalette.h"
#include "Rendering/Light/LightOverlay.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <glm/vec2.hpp>
#include <glm/vec4.hpp>

namespace MapEditor::Rendering {

namespace {

struct PaletteRgbFloat {
  float r = 0.0f;
  float g = 0.0f;
  float b = 0.0f;
};

const std::array<PaletteRgbFloat, 256> &paletteTable() {
  static const std::array<PaletteRgbFloat, 256> table = []() {
    std::array<PaletteRgbFloat, 256> out{};
    for (int i = 0; i < 256; ++i) {
      LightColorPalette::from8bitFloat(static_cast<uint8_t>(i), out[i].r,
                                       out[i].g, out[i].b);
    }
    return out;
  }();
  return table;
}

} // namespace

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
  texture_dirty_ = true;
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

  const auto &pal = paletteTable();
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
        const float dx = center_x - light.px;
        const float dy = center_y - light.py;
        const float dist_sq = dx * dx + dy * dy;
        const float radius_px = static_cast<float>(light.intensity) * tile_size_f;
        if (dist_sq > radius_px * radius_px) {
          continue;
        }

        const float dist_norm = std::sqrt(dist_sq) * inv_tile_size;
        float intensity = (-dist_norm + static_cast<float>(light.intensity)) * 0.2f;
        if (intensity < 0.01f) {
          continue;
        }
        if (intensity > 1.0f) {
          intensity = 1.0f;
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
  texture_dirty_ = true;
}

void PreviewLightMap::uploadAndRender(LightOverlay &overlay,
                                      float src_x_px, float src_y_px,
                                      float src_w_px, float src_h_px,
                                      int viewport_w, int viewport_h) {
  if (grid_w_ <= 0 || grid_h_ <= 0 || pixels_.empty() ||
      src_w_px <= 0.0f || src_h_px <= 0.0f ||
      viewport_w <= 0 || viewport_h <= 0) {
    return;
  }

  if (!texture_.initialize()) {
    return;
  }
  if (texture_dirty_) {
    texture_.upload(pixels_, grid_w_, grid_h_);
    texture_dirty_ = false;
  }

  // Align texel centers with tile centers in the top-down ortho FBO used by
  // IngamePreviewRenderer, supporting arbitrary sub-rect cropping via dest_rect
  // while keeping LightTexture's half-texel UV clamp intact.
  const float total_w_px =
      static_cast<float>(grid_w_) * static_cast<float>(tile_size_px_);
  const float total_h_px =
      static_cast<float>(grid_h_) * static_cast<float>(tile_size_px_);
  const float scale_x = static_cast<float>(viewport_w) / src_w_px;
  const float scale_y = static_cast<float>(viewport_h) / src_h_px;

  const glm::vec4 dest_rect(
      -src_x_px * scale_x,
      -src_y_px * scale_y,
      total_w_px * scale_x,
      total_h_px * scale_y);

  overlay.apply(texture_.getTextureId(), dest_rect,
                glm::vec2(static_cast<float>(viewport_w),
                          static_cast<float>(viewport_h)),
                texture_.getUvScale(), texture_.getUvMin(),
                texture_.getUvMax());
}

void PreviewLightMap::getTexelRGB(int x, int y, uint8_t &r, uint8_t &g,
                                  uint8_t &b) const noexcept {
  if (x < 0 || y < 0 || x >= grid_w_ || y >= grid_h_) {
    r = g = b = 0;
    return;
  }
  const size_t px_idx =
      (static_cast<size_t>(y) * static_cast<size_t>(grid_w_) +
       static_cast<size_t>(x)) *
      4u;
  if (px_idx + 2u >= pixels_.size()) {
    r = g = b = 0;
    return;
  }
  r = pixels_[px_idx + 0];
  g = pixels_[px_idx + 1];
  b = pixels_[px_idx + 2];
}

} // namespace MapEditor::Rendering
