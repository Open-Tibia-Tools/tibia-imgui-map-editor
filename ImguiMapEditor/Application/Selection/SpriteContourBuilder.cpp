#include "SpriteContourBuilder.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace MapEditor::AppLogic {

int SpriteContourBuilder::computeHatchPeriodPx(float zoom) noexcept {
  if (zoom <= 0.0f || zoom >= 1.0f) {
    return kHatchPeriodPx;
  }
  return std::max(
      kHatchPeriodPx,
      static_cast<int>(std::lround(4.0f / std::max(zoom, 0.025f))));
}

void SpriteContourBuilder::appendRectPerimeter(
    const glm::vec2 &min_px, const glm::vec2 &max_px,
    std::vector<ContourSegment> &out_segments) {
  out_segments.reserve(out_segments.size() + 4);
  out_segments.push_back({min_px.x, min_px.y, max_px.x, min_px.y});
  out_segments.push_back({min_px.x, max_px.y, max_px.x, max_px.y});
  out_segments.push_back({min_px.x, min_px.y, min_px.x, max_px.y});
  out_segments.push_back({max_px.x, min_px.y, max_px.x, max_px.y});
}

void SpriteContourBuilder::appendRectHatch(
    const glm::vec2 &min_px, const glm::vec2 &max_px,
    std::vector<ContourSegment> &out_hatch_segments, int hatch_period_px) {
  const int period = std::max(1, hatch_period_px);
  const int x0 = static_cast<int>(std::lround(min_px.x));
  const int y0 = static_cast<int>(std::lround(min_px.y));
  const int x1 = static_cast<int>(std::lround(max_px.x));
  const int y1 = static_cast<int>(std::lround(max_px.y));
  if (x1 <= x0 || y1 <= y0) {
    return;
  }
  const int s_min = x0 + y0;
  const int s_max = (x1 - 1) + (y1 - 1);
  for (int s = s_min; s <= s_max; ++s) {
    if (((s % period) + period) % period != 0) {
      continue;
    }
    const int sx_min = std::max(x0, s - (y1 - 1));
    const int sx_max = std::min(x1 - 1, s - y0);
    if (sx_min <= sx_max) {
      const int sy_start = s - sx_min;
      const int sy_end = s - sx_max;
      out_hatch_segments.push_back({static_cast<float>(sx_min),
                                    static_cast<float>(sy_start + 1),
                                    static_cast<float>(sx_max + 1),
                                    static_cast<float>(sy_end)});
    }
  }
}

void SpriteContourBuilder::build(
    std::span<const Rendering::SpritePartRect> parts,
    const Rendering::SpriteAlphaMaskCache *cache, glm::vec2 &io_min_px,
    glm::vec2 &io_max_px, std::vector<ContourSegment> &out_segments,
    std::span<const Rendering::SpritePartRect> occluder_parts,
    std::vector<ContourSegment> *out_hatch_segments, int hatch_period_px) {
  out_segments.clear();
  if (out_hatch_segments) {
    out_hatch_segments->clear();
  }
  const int period = std::max(1, hatch_period_px);
  auto emitFallback = [&]() {
    appendRectPerimeter(io_min_px, io_max_px, out_segments);
    if (out_hatch_segments) {
      appendRectHatch(io_min_px, io_max_px, *out_hatch_segments, period);
    }
  };
  if (parts.empty() || !cache) {
    emitFallback();
    return;
  }

  int min_x = std::numeric_limits<int>::max();
  int min_y = std::numeric_limits<int>::max();
  int max_x = std::numeric_limits<int>::lowest();
  int max_y = std::numeric_limits<int>::lowest();

  for (const auto &part : parts) {
    if (part.spriteId == 0 || part.texW == 0 || part.texH == 0) {
      continue;
    }
    const int left = static_cast<int>(std::lround(part.left));
    const int top = static_cast<int>(std::lround(part.top));
    min_x = std::min(min_x, left);
    min_y = std::min(min_y, top);
    max_x = std::max(max_x, left + static_cast<int>(part.texW));
    max_y = std::max(max_y, top + static_cast<int>(part.texH));
  }

  if (min_x >= max_x || min_y >= max_y) {
    emitFallback();
    return;
  }

  const int width = max_x - min_x;
  const int height = max_y - min_y;
  if (width <= 0 || height <= 0 || width > kMaxContourMaskDim ||
      height > kMaxContourMaskDim) {
    emitFallback();
    return;
  }

  const size_t mask_size =
      static_cast<size_t>(width) * static_cast<size_t>(height);
  std::vector<uint8_t> hit_mask(mask_size, 0u);
  int tight_min_x = width;
  int tight_min_y = height;
  int tight_max_x = -1;
  int tight_max_y = -1;

  for (const auto &part : parts) {
    if (part.spriteId == 0 || part.texW == 0 || part.texH == 0) {
      continue;
    }
    const auto view = cache->getMaskView(part.spriteId);
    if (!view.isValid() || view.empty) {
      continue;
    }
    const int ox = static_cast<int>(std::lround(part.left)) - min_x;
    const int oy = static_cast<int>(std::lround(part.top)) - min_y;
    const int pw = static_cast<int>(part.texW);
    const int ph = static_cast<int>(part.texH);
    const int x0 = std::max(0, ox);
    const int y0 = std::max(0, oy);
    const int x1 = std::min(width, ox + pw);
    const int y1 = std::min(height, oy + ph);
    if (x0 >= x1 || y0 >= y1) {
      continue;
    }
    if (view.all_opaque) {
      tight_min_x = std::min(tight_min_x, x0);
      tight_min_y = std::min(tight_min_y, y0);
      tight_max_x = std::max(tight_max_x, x1 - 1);
      tight_max_y = std::max(tight_max_y, y1 - 1);
      const size_t span_w = static_cast<size_t>(x1 - x0);
      for (int my = y0; my < y1; ++my) {
        std::fill_n(hit_mask.data() + static_cast<size_t>(my) *
                                          static_cast<size_t>(width) +
                        static_cast<size_t>(x0),
                    span_w, uint8_t{1u});
      }
      continue;
    }
    for (int my = y0; my < y1; ++my) {
      const size_t row_off = static_cast<size_t>(my) * static_cast<size_t>(width);
      const int py = my - oy;
      for (int mx = x0; mx < x1; ++mx) {
        if (view.isOpaque(mx - ox, py)) {
          hit_mask[row_off + static_cast<size_t>(mx)] = 1u;
          tight_min_x = std::min(tight_min_x, mx);
          tight_min_y = std::min(tight_min_y, my);
          tight_max_x = std::max(tight_max_x, mx);
          tight_max_y = std::max(tight_max_y, my);
        }
      }
    }
  }

  if (tight_max_x < tight_min_x || tight_max_y < tight_min_y) {
    emitFallback();
    return;
  }

  // Rasterize foreground occluder alpha masks into hit's mask space.
  std::vector<uint8_t> occ_mask;
  if (!occluder_parts.empty()) {
    occ_mask.assign(mask_size, 0u);
    for (const auto &occ : occluder_parts) {
      if (occ.spriteId == 0 || occ.texW == 0 || occ.texH == 0) {
        continue;
      }
      const auto view = cache->getMaskView(occ.spriteId);
      if (!view.isValid() || view.empty) {
        continue;
      }
      const int ox = static_cast<int>(std::lround(occ.left)) - min_x;
      const int oy = static_cast<int>(std::lround(occ.top)) - min_y;
      const int x0 = std::max(tight_min_x, ox);
      const int y0 = std::max(tight_min_y, oy);
      const int x1 = std::min(tight_max_x + 1, ox + static_cast<int>(occ.texW));
      const int y1 = std::min(tight_max_y + 1, oy + static_cast<int>(occ.texH));
      if (x0 >= x1 || y0 >= y1) {
        continue;
      }
      if (view.all_opaque) {
        for (int my = y0; my < y1; ++my) {
          const size_t row_off = static_cast<size_t>(my) * static_cast<size_t>(width);
          for (int mx = x0; mx < x1; ++mx) {
            const size_t idx = row_off + static_cast<size_t>(mx);
            if (hit_mask[idx] != 0u) occ_mask[idx] = 1u;
          }
        }
        continue;
      }
      for (int my = y0; my < y1; ++my) {
        const size_t row_off =
            static_cast<size_t>(my) * static_cast<size_t>(width);
        const int py = my - oy;
        for (int mx = x0; mx < x1; ++mx) {
          const size_t idx = row_off + static_cast<size_t>(mx);
          if (hit_mask[idx] != 0u && view.isOpaque(mx - ox, py)) {
            occ_mask[idx] = 1u;
          }
        }
      }
    }
  }

  auto at = [&](int x, int y) noexcept -> bool {
    if (x < 0 || x >= width || y < 0 || y >= height) {
      return false;
    }
    return hit_mask[static_cast<size_t>(y) * static_cast<size_t>(width) +
                    static_cast<size_t>(x)] != 0u;
  };
  auto isOccluded = [&](int x, int y) noexcept -> bool {
    return !occ_mask.empty() &&
           occ_mask[static_cast<size_t>(y) * static_cast<size_t>(width) +
                    static_cast<size_t>(x)] != 0u;
  };

  int vis_min_x = width;
  int vis_min_y = height;
  int vis_max_x = -1;
  int vis_max_y = -1;
  for (int y = tight_min_y; y <= tight_max_y; ++y) {
    for (int x = tight_min_x; x <= tight_max_x; ++x) {
      if (at(x, y) && !isOccluded(x, y)) {
        vis_min_x = std::min(vis_min_x, x);
        vis_min_y = std::min(vis_min_y, y);
        vis_max_x = std::max(vis_max_x, x);
        vis_max_y = std::max(vis_max_y, y);
      }
    }
  }
  if (vis_max_x >= vis_min_x && vis_max_y >= vis_min_y) {
    io_min_px = {static_cast<float>(min_x + vis_min_x),
                 static_cast<float>(min_y + vis_min_y)};
    io_max_px = {static_cast<float>(min_x + vis_max_x + 1),
                 static_cast<float>(min_y + vis_max_y + 1)};
  } else {
    io_min_px = {static_cast<float>(min_x + tight_min_x),
                 static_cast<float>(min_y + tight_min_y)};
    io_max_px = {static_cast<float>(min_x + tight_max_x + 1),
                 static_cast<float>(min_y + tight_max_y + 1)};
  }

  // Horizontal outer edges (top and bottom), clipped against foreground occluders.
  for (int y = tight_min_y; y <= tight_max_y; ++y) {
    int top_start = -1;
    int bot_start = -1;
    for (int x = tight_min_x; x <= tight_max_x + 1; ++x) {
      const bool cur = (x <= tight_max_x) && at(x, y);
      const bool occ = cur && isOccluded(x, y);
      const bool need_top = cur && !occ && !at(x, y - 1);
      const bool need_bot = cur && !occ && !at(x, y + 1);

      if (need_top && top_start < 0) {
        top_start = x;
      } else if (!need_top && top_start >= 0) {
        out_segments.push_back({static_cast<float>(min_x + top_start),
                                static_cast<float>(min_y + y),
                                static_cast<float>(min_x + x),
                                static_cast<float>(min_y + y)});
        top_start = -1;
      }

      if (need_bot && bot_start < 0) {
        bot_start = x;
      } else if (!need_bot && bot_start >= 0) {
        out_segments.push_back({static_cast<float>(min_x + bot_start),
                                static_cast<float>(min_y + y + 1),
                                static_cast<float>(min_x + x),
                                static_cast<float>(min_y + y + 1)});
        bot_start = -1;
      }
    }
  }

  // Vertical outer edges (left and right), clipped against foreground occluders.
  for (int x = tight_min_x; x <= tight_max_x; ++x) {
    int left_start = -1;
    int right_start = -1;
    for (int y = tight_min_y; y <= tight_max_y + 1; ++y) {
      const bool cur = (y <= tight_max_y) && at(x, y);
      const bool occ = cur && isOccluded(x, y);
      const bool need_left = cur && !occ && !at(x - 1, y);
      const bool need_right = cur && !occ && !at(x + 1, y);

      if (need_left && left_start < 0) {
        left_start = y;
      } else if (!need_left && left_start >= 0) {
        out_segments.push_back({static_cast<float>(min_x + x),
                                static_cast<float>(min_y + left_start),
                                static_cast<float>(min_x + x),
                                static_cast<float>(min_y + y)});
        left_start = -1;
      }

      if (need_right && right_start < 0) {
        right_start = y;
      } else if (!need_right && right_start >= 0) {
        out_segments.push_back({static_cast<float>(min_x + x + 1),
                                static_cast<float>(min_y + right_start),
                                static_cast<float>(min_x + x + 1),
                                static_cast<float>(min_y + y)});
        right_start = -1;
      }
    }
  }

  // NE-to-SW 45-degree diagonal hatch clipped strictly to visible pixels.
  if (out_hatch_segments && vis_max_x >= vis_min_x && vis_max_y >= vis_min_y) {
    const int s_min = (min_x + vis_min_x) + (min_y + vis_min_y);
    const int s_max = (min_x + vis_max_x) + (min_y + vis_max_y);
    for (int s = s_min; s <= s_max; ++s) {
      if (((s % period) + period) % period != 0) {
        continue;
      }
      const int local_s = s - min_x - min_y;
      const int x_lo = std::max(vis_min_x, local_s - vis_max_y);
      const int x_hi = std::min(vis_max_x, local_s - vis_min_y);
      int run_start = -1;
      for (int x = x_lo; x <= x_hi + 1; ++x) {
        bool vis = false;
        if (x <= x_hi) {
          const int y = local_s - x;
          vis = (y >= vis_min_y && y <= vis_max_y && at(x, y) &&
                 !isOccluded(x, y));
        }
        if (vis && run_start < 0) {
          run_start = x;
        } else if (!vis && run_start >= 0) {
          const int run_end = x - 1;
          const int y_start = local_s - run_start;
          const int y_end = local_s - run_end;
          out_hatch_segments->push_back({static_cast<float>(min_x + run_start),
                                         static_cast<float>(min_y + y_start + 1),
                                         static_cast<float>(min_x + run_end + 1),
                                         static_cast<float>(min_y + y_end)});
          run_start = -1;
        }
      }
    }
  }
}

} // namespace MapEditor::AppLogic
