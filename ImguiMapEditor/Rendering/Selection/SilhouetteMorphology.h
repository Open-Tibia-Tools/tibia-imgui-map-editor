#pragma once

#include "Domain/Position.h"
#include <cstdint>
#include <vector>

namespace MapEditor::Rendering {

/**
 * Reusable scratch buffers for zero-allocation separable O(W*H) morphological
 * closing on silhouette masks.
 */
struct SilhouetteMorphologyScratch {
  std::vector<uint8_t> buf_a;
  std::vector<uint8_t> buf_b;

  void clear() noexcept {
    buf_a.clear();
    buf_b.clear();
  }
};

/**
 * Designated-initializer parameter bundle for closeTargetMask().
 *
 * Morphological closing is designed for single-floor target masks (e.g.
 * CarpetBrush): sealed interior gap pixels are stamped with
 * packTileDepthKey(tx, ty, target_z) using the single `target_z` floor.
 */
struct CloseTargetMaskParams {
  std::vector<uint8_t> *mask = nullptr;
  int full_w = 0;
  int full_h = 0;
  int rad = 0;
  int t_min_x = 0;
  int t_min_y = 0;
  int t_max_x = -1;
  int t_max_y = -1;
  uint8_t *group_ids = nullptr;
  uint8_t fill_group_id = 0u;
  uint32_t *depth_keys = nullptr;
  int full_min_x = 0;
  int full_min_y = 0;
  int step = 1;
  Domain::Position base_pos{};
  float delta_px = 0.0f;
  int16_t target_z = 0;
  SilhouetteMorphologyScratch *scratch = nullptr;
};

/**
 * Performs exact separable O(W*H) Chebyshev morphological closing
 * (erode(dilate(mask == 1u, rad), rad)) on the tight sub-rectangle around
 * [t_min_x..t_max_x] x [t_min_y..t_max_y].
 *
 * Only fills previously empty (0u) gap pixels inside the target bounding box
 * with 1u (preserving all original 1u pixels untouched), stamps fill_group_id
 * into group_ids (when non-null), and stamps packTileDepthKey(tx, ty, target_z)
 * into depth_keys (when non-null).
 */
void closeTargetMask(const CloseTargetMaskParams &params);

} // namespace MapEditor::Rendering
