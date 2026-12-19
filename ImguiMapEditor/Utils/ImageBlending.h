#pragma once
#include <algorithm>
#include <cstdint>

namespace MapEditor {
namespace Utils {

/**
 * Utility for RGBA pixel blending operations.
 * Used by compositing functions to blend sprite tiles onto canvases.
 */
namespace ImageBlending {

/**
 * Blend a source RGBA pixel onto a destination RGBA pixel.
 * Uses standard alpha compositing (src over dst).
 *
 * @param src Pointer to source RGBA pixel (4 bytes)
 * @param dst Pointer to destination RGBA pixel (4 bytes, modified in-place)
 */
inline void blendPixel(const uint8_t *src, uint8_t *dst) {
  const uint8_t src_a = src[3];

  // Fully transparent - no change
  if (src_a == 0) {
    return;
  }

  // Fully opaque - direct copy
  if (src_a == 255) {
    dst[0] = src[0];
    dst[1] = src[1];
    dst[2] = src[2];
    dst[3] = 255;
    return;
  }

  // Straight-alpha Porter-Duff source-over blend (preserves resulting alpha)
  const float sa = src_a / 255.0f;
  const float da = dst[3] / 255.0f;
  const float out_a = sa + da * (1.0f - sa);
  if (out_a <= 0.0f) {
    dst[0] = dst[1] = dst[2] = dst[3] = 0;
    return;
  }
  const float da_term = da * (1.0f - sa);
  const float inv_out_a = 1.0f / out_a;
  dst[0] = static_cast<uint8_t>(
      std::clamp((src[0] * sa + dst[0] * da_term) * inv_out_a + 0.5f, 0.0f, 255.0f));
  dst[1] = static_cast<uint8_t>(
      std::clamp((src[1] * sa + dst[1] * da_term) * inv_out_a + 0.5f, 0.0f, 255.0f));
  dst[2] = static_cast<uint8_t>(
      std::clamp((src[2] * sa + dst[2] * da_term) * inv_out_a + 0.5f, 0.0f, 255.0f));
  dst[3] = static_cast<uint8_t>(
      std::clamp(out_a * 255.0f + 0.5f, 0.0f, 255.0f));
}

/**
 * Copy a variable-size sprite tile onto a larger canvas with alpha blending.
 *
 * @param src Source sprite RGBA data (src_w * src_h * 4 bytes)
 * @param src_w Width of source sprite in pixels
 * @param src_h Height of source sprite in pixels
 * @param dst Destination canvas RGBA data
 * @param dst_width Width of destination canvas in pixels
 * @param dest_x X offset in destination canvas
 * @param dest_y Y offset in destination canvas
 * @param dst_height Height of destination canvas in pixels (defaults to
 * dst_width for square)
 */
inline void blendSpriteTile(const uint8_t *src, int src_w, int src_h,
                            uint8_t *dst, int dst_width, int dest_x, int dest_y,
                            int dst_height = -1) {
  if (!src || !dst || src_w <= 0 || src_h <= 0 || dst_width <= 0)
    return;
  if (dst_height < 0)
    dst_height = dst_width; // Default to square canvas

  for (int y = 0; y < src_h; ++y) {
    // Bounds check: skip rows outside destination
    if (dest_y + y < 0 || dest_y + y >= dst_height)
      continue;

    for (int x = 0; x < src_w; ++x) {
      // Bounds check: skip columns outside destination
      if (dest_x + x < 0 || dest_x + x >= dst_width)
        continue;

      const int src_idx = (y * src_w + x) * 4;
      const int dst_idx = ((dest_y + y) * dst_width + (dest_x + x)) * 4;
      blendPixel(src + src_idx, dst + dst_idx);
    }
  }
}

/**
 * Copy a 32x32 sprite tile onto a larger canvas with alpha blending.
 *
 * @param src Source sprite RGBA data (32x32 = 4096 bytes)
 * @param dst Destination canvas RGBA data
 * @param dst_width Width of destination canvas in pixels
 * @param dest_x X offset in destination canvas
 * @param dest_y Y offset in destination canvas
 * @param dst_height Height of destination canvas in pixels (defaults to
 * dst_width for square)
 */
inline void blendSpriteTile(const uint8_t *src, uint8_t *dst, int dst_width,
                            int dest_x, int dest_y, int dst_height = -1) {
  blendSpriteTile(src, 32, 32, dst, dst_width, dest_x, dest_y, dst_height);
}

} // namespace ImageBlending
} // namespace Utils
} // namespace MapEditor
