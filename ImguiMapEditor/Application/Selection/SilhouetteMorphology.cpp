#include "Application/Selection/SilhouetteMorphology.h"

#include "Application/Selection/SilhouetteTypes.h"
#include "Core/Config.h"
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace MapEditor::AppLogic {

namespace {

template <bool IsDilate>
void slidingWindow1D(const uint8_t *src, size_t src_outer_stride,
                     size_t src_inner_stride, uint8_t *dst,
                     size_t dst_outer_stride, size_t dst_inner_stride,
                     int outer_len, int inner_len, int rad) noexcept {
  const int init_end = std::min(inner_len - 1, rad);
  const int threshold = IsDilate ? 1 : (2 * rad + 1);
  for (int o = 0; o < outer_len; ++o) {
    const uint8_t *srow = src + static_cast<size_t>(o) * src_outer_stride;
    uint8_t *drow = dst + static_cast<size_t>(o) * dst_outer_stride;
    int count = 0;
    for (int k = 0; k <= init_end; ++k) {
      count += (srow[static_cast<size_t>(k) * src_inner_stride] == 1u) ? 1 : 0;
    }
    for (int i = 0; i < inner_len; ++i) {
      drow[static_cast<size_t>(i) * dst_inner_stride] =
          (count >= threshold) ? 1u : 0u;
      const int out_i = i - rad;
      const int in_i = i + 1 + rad;
      if (out_i >= 0) {
        count -=
            (srow[static_cast<size_t>(out_i) * src_inner_stride] == 1u) ? 1 : 0;
      }
      if (in_i < inner_len) {
        count +=
            (srow[static_cast<size_t>(in_i) * src_inner_stride] == 1u) ? 1 : 0;
      }
    }
  }
}

} // namespace

void closeTargetMask(const CloseTargetMaskParams &p) {
  if (!p.mask || p.rad <= 0 || p.full_w <= 0 || p.full_h <= 0 ||
      p.t_max_x < p.t_min_x || p.t_max_y < p.t_min_y) {
    return;
  }
  const size_t full_cells =
      static_cast<size_t>(p.full_w) * static_cast<size_t>(p.full_h);
  if (p.mask->size() < full_cells) {
    return;
  }

  const int rx0 = std::max(0, p.t_min_x - p.rad);
  const int ry0 = std::max(0, p.t_min_y - p.rad);
  const int rx1 = std::min(p.full_w, p.t_max_x + 1 + p.rad);
  const int ry1 = std::min(p.full_h, p.t_max_y + 1 + p.rad);
  const int rw = rx1 - rx0;
  const int rh = ry1 - ry0;
  if (rw <= 0 || rh <= 0) {
    return;
  }

  const size_t sub_cells = static_cast<size_t>(rw) * static_cast<size_t>(rh);
  SilhouetteMorphologyScratch local_scratch;
  SilhouetteMorphologyScratch &s = p.scratch ? *p.scratch : local_scratch;
  s.buf_a.resize(sub_cells);
  s.buf_b.resize(sub_cells);
  uint8_t *buf_a = s.buf_a.data();
  uint8_t *buf_b = s.buf_b.data();
  const size_t full_w = static_cast<size_t>(p.full_w);
  const size_t rw_sz = static_cast<size_t>(rw);

  // Separable Chebyshev closing: erode_V(erode_H(dilate_V(dilate_H(mask==1)))).
  const uint8_t *mask_sub =
      p.mask->data() + static_cast<size_t>(ry0) * full_w + rx0;
  slidingWindow1D<true>(mask_sub, full_w, 1u, buf_a, rw_sz, 1u, rh, rw, p.rad);
  slidingWindow1D<true>(buf_a, 1u, rw_sz, buf_b, 1u, rw_sz, rw, rh, p.rad);
  slidingWindow1D<false>(buf_b, rw_sz, 1u, buf_a, rw_sz, 1u, rh, rw, p.rad);
  slidingWindow1D<false>(buf_a, 1u, rw_sz, buf_b, 1u, rw_sz, rw, rh, p.rad);

  // Seal empty (0u) gap pixels inside [t_min_x..t_max_x] x [t_min_y..t_max_y].
  constexpr float kTileSize = Config::Rendering::TILE_SIZE;
  const int lx_start = std::max(0, p.t_min_x - rx0);
  const int lx_end = std::min(rw - 1, p.t_max_x - rx0);
  const int ly_start = std::max(0, p.t_min_y - ry0);
  const int ly_end = std::min(rh - 1, p.t_max_y - ry0);
  uint8_t *mask_data = p.mask->data();

  for (int ly = ly_start; ly <= ly_end; ++ly) {
    const int gy = ry0 + ly;
    const size_t full_row = static_cast<size_t>(gy) * full_w;
    const uint8_t *closed_row = buf_b + static_cast<size_t>(ly) * rw_sz;
    const int32_t ty =
        p.depth_keys
            ? (p.base_pos.y +
               static_cast<int32_t>(std::floor(
                   (static_cast<float>(p.full_min_y + gy * p.step) +
                    p.delta_px) /
                   kTileSize)))
            : 0;
    for (int lx = lx_start; lx <= lx_end; ++lx) {
      if (closed_row[lx] == 0u) continue;
      const int gx = rx0 + lx;
      const size_t idx = full_row + static_cast<size_t>(gx);
      if (mask_data[idx] != 0u) continue;
      mask_data[idx] = 1u;
      if (p.group_ids) p.group_ids[idx] = p.fill_group_id;
      if (p.depth_keys) {
        const int32_t tx =
            p.base_pos.x +
            static_cast<int32_t>(std::floor(
                (static_cast<float>(p.full_min_x + gx * p.step) + p.delta_px) /
                kTileSize));
        p.depth_keys[idx] =
            SilhouetteRaster::packTileDepthKey(tx, ty, p.target_z);
      }
    }
  }
}

} // namespace MapEditor::AppLogic
