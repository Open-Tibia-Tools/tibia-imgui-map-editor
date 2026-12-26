#pragma once

#include "Rendering/Light/LightTexture.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor::Rendering {

class LightOverlay;

/**
 * Per-frame OTClient-style LightView lightmap for the Ingame Preview viewport.
 *
 * Uses an append-only light list plus per-texel start indices (resetShade) so
 * opaque upper floors block lower-floor lights at covered texels, matching
 * OTClient's LightView::resetShade / updatePixels algorithm.
 */
class PreviewLightMap {
public:
  PreviewLightMap() = default;
  ~PreviewLightMap() = default;

  PreviewLightMap(const PreviewLightMap &) = delete;
  PreviewLightMap &operator=(const PreviewLightMap &) = delete;

  void beginFrame(int grid_w, int grid_h, int tile_size_px,
                  uint8_t ambient_intensity, uint8_t ambient_color);
  void resetShade(int grid_x, int grid_y);
  void addLight(float pixel_x, float pixel_y, uint8_t intensity, uint8_t color);
  void resolvePixels();
  void uploadAndRender(LightOverlay &overlay,
                       float src_x_px, float src_y_px,
                       float src_w_px, float src_h_px,
                       int viewport_w, int viewport_h);

  // Read-only test/diagnostic helpers:
  int getWidth() const noexcept { return grid_w_; }
  int getHeight() const noexcept { return grid_h_; }
  const std::vector<uint8_t> &getPixels() const noexcept { return pixels_; }
  void getTexelRGB(int x, int y, uint8_t &r, uint8_t &g, uint8_t &b) const noexcept;

private:
  struct Entry {
    float px = 0.0f;
    float py = 0.0f;
    uint8_t intensity = 0;
    uint8_t color = 0;
  };

  int grid_w_ = 0;
  int grid_h_ = 0;
  int tile_size_px_ = 32;
  uint8_t ambient_intensity_ = 250;
  uint8_t ambient_color_ = 215;

  std::vector<Entry> lights_;
  std::vector<size_t> tile_light_start_;
  std::vector<uint8_t> pixels_;
  size_t last_reset_light_count_ = 0;
  bool pixels_dirty_ = true;
  bool texture_dirty_ = true;

  LightTexture texture_;
};

} // namespace MapEditor::Rendering
