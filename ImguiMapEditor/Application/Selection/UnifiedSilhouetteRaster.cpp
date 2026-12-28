#include "Application/Selection/UnifiedSilhouetteRaster.h"

#include "Brushes/BrushRegistry.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace MapEditor::AppLogic::SilhouetteRaster {

void TargetBlockGrid::reset(int full_w, int full_h) {
  block_w = (full_w + 31) >> 5;
  block_h = (full_h + 31) >> 5;
  blocks.assign(static_cast<size_t>(block_w) * static_cast<size_t>(block_h),
                0u);
}

void TargetBlockGrid::markRect(int cx0, int cy0, int cx1, int cy1) {
  if (cx0 >= cx1 || cy0 >= cy1 || block_w <= 0 || block_h <= 0) {
    return;
  }
  const int bx0 = std::max(0, cx0 >> 5);
  const int bx1 = std::min(block_w - 1, (cx1 - 1) >> 5);
  const int by0 = std::max(0, cy0 >> 5);
  const int by1 = std::min(block_h - 1, (cy1 - 1) >> 5);
  if (bx0 > bx1 || by0 > by1) {
    return;
  }
  const size_t span = static_cast<size_t>(bx1 - bx0 + 1);
  for (int by = by0; by <= by1; ++by) {
    std::fill_n(blocks.data() + static_cast<size_t>(by) *
                                    static_cast<size_t>(block_w) +
                    static_cast<size_t>(bx0),
                span, uint8_t{1u});
  }
}

bool TargetBlockGrid::hasAnyTargetInRect(int cx0, int cy0, int cx1,
                                         int cy1) const noexcept {
  if (cx0 >= cx1 || cy0 >= cy1 || block_w <= 0 || block_h <= 0) {
    return false;
  }
  const int bx0 = std::max(0, cx0 >> 5);
  const int bx1 = std::min(block_w - 1, (cx1 - 1) >> 5);
  const int by0 = std::max(0, cy0 >> 5);
  const int by1 = std::min(block_h - 1, (cy1 - 1) >> 5);
  if (bx0 > bx1 || by0 > by1) {
    return false;
  }
  if (bx0 == bx1 && by0 == by1) {
    return blocks[static_cast<size_t>(by0) * block_w + bx0] != 0u;
  }
  for (int by = by0; by <= by1; ++by) {
    const uint8_t *row =
        blocks.data() + static_cast<size_t>(by) * block_w + bx0;
    const int n = bx1 - bx0 + 1;
    for (int i = 0; i < n; ++i) {
      if (row[i] != 0u) {
        return true;
      }
    }
  }
  return false;
}

Rendering::SpriteAlphaMaskCache::MaskView
RasterViewCache::get(const Rendering::SpriteAlphaMaskCache &cache,
                     uint32_t sid) noexcept {
  if (sid != 0u && sid == last_sid) {
    return last_view;
  }
  last_sid = sid;
  last_view = cache.getMaskView(sid);
  return last_view;
}

bool isSimpleUnit32Ground(
    const Domain::ItemType *type,
    const Rendering::SpriteDimensionsResolver &dims) noexcept {
  if (!type || type->width > 1 || type->height > 1 ||
      type->draw_offset_x != 0 || type->draw_offset_y != 0 ||
      type->elevationPixels() != 0u || type->frames > 1 ||
      type->pattern_x > 1 || type->pattern_y > 1 || type->pattern_z > 1 ||
      type->layers > 1 || type->sprite_ids.size() != 1u ||
      type->sprite_ids[0] == 0u) {
    return false;
  }
  const auto [pw, ph] = dims.resolve(type->sprite_ids[0]);
  return pw == 32u && ph == 32u;
}

bool tryResolveSimpleGroundSprite(
    const Domain::Tile &tile, const Services::ClientDataService *client_data,
    const Rendering::SpriteDimensionsResolver &dims,
    const Domain::ItemType *&out_type, uint32_t &out_sprite_id) {
  if (!tile.hasGround() || tile.getItemCount() != 0 || tile.hasCreature()) {
    return false;
  }
  const Domain::Item *ground = tile.getGround();
  if (!ground) {
    return false;
  }
  const Domain::ItemType *type =
      ground->getType()
          ? ground->getType()
          : (client_data
                 ? client_data->getItemTypeByServerId(ground->getServerId())
                 : nullptr);
  if (!isSimpleUnit32Ground(type, dims)) {
    return false;
  }
  out_type = type;
  out_sprite_id = type->sprite_ids[0];
  return true;
}

SilhouetteMaskRole classifyGroundRole(const Domain::Selection::EntityId &id,
                                      const Domain::ItemType *type,
                                      const Domain::Item *item,
                                      const Brushes::BrushRegistry *registry) {
  if (id.type == Domain::Selection::EntityType::Ground) {
    return SilhouetteMaskRole::Target;
  }
  if (id.type == Domain::Selection::EntityType::Item && item) {
    const bool is_border =
        registry
            ? registry->isRegisteredBorderItem(
                  static_cast<uint16_t>(item->getServerId()))
            : (type && type->isBorder());
    if (is_border) {
      return SilhouetteMaskRole::SurfaceCutout;
    }
  }
  return SilhouetteMaskRole::Occluder;
}

void rasterizeSolidRect(int ox, int oy, int pw, int ph, int min_x, int min_y,
                        int mask_w, int mask_h, int step,
                        std::vector<uint8_t> &mask, TargetBlockGrid &grid,
                        uint8_t value, int &t_min_x, int &t_min_y, int &t_max_x,
                        int &t_max_y, const RasterPixelMeta &meta) {
  const int lx = ox - min_x;
  const int ly = oy - min_y;
  const int cx0 = std::max(0, lx / step);
  const int cy0 = std::max(0, ly / step);
  const int cx1 = std::min(mask_w, (lx + pw + step - 1) / step);
  const int cy1 = std::min(mask_h, (ly + ph + step - 1) / step);
  if (cx0 >= cx1 || cy0 >= cy1) {
    return;
  }
  const size_t span_w = static_cast<size_t>(cx1 - cx0);
  if (value == 1u) {
    t_min_x = std::min(t_min_x, cx0);
    t_min_y = std::min(t_min_y, cy0);
    t_max_x = std::max(t_max_x, cx1 - 1);
    t_max_y = std::max(t_max_y, cy1 - 1);
    grid.markRect(cx0, cy0, cx1, cy1);
  }
  for (int my = cy0; my < cy1; ++my) {
    const size_t row_off = static_cast<size_t>(my) * mask_w;
    uint8_t *row = mask.data() + row_off;
    if (value == 1u) {
      std::fill_n(row + cx0, span_w, uint8_t{1u});
      if (meta.group_ids) {
        std::fill_n(meta.group_ids + row_off + cx0, span_w, meta.group_id);
      }
      if (meta.depth_keys) {
        std::fill_n(meta.depth_keys + row_off + cx0, span_w, meta.depth_key);
      }
    } else if (meta.depth_keys && value == 2u) {
      const uint32_t *drow = meta.depth_keys + row_off;
      for (int mx = cx0; mx < cx1; ++mx) {
        if (row[mx] == 1u) {
          row[mx] = resolveNonTargetMaskValue(value, drow[mx], meta.depth_key);
        }
      }
    } else {
      for (int mx = cx0; mx < cx1; ++mx) {
        if (row[mx] == 1u) {
          row[mx] = value;
        }
      }
    }
  }
}

void rasterizeOpaquePart(int pl, int pt, int vw, int vh, int min_x, int min_y,
                         int mask_w, int mask_h, int step, int sel_radius,
                         bool is_sel, uint8_t val, std::vector<uint8_t> &mask,
                         TargetBlockGrid &grid, int &t_min_x, int &t_min_y,
                         int &t_max_x, int &t_max_y,
                         const RasterPixelMeta &meta) {
  const int ox = pl - min_x;
  const int oy = pt - min_y;
  const int pad_r = is_sel ? sel_radius : 0;
  int cx0 = std::max(0, (ox - pad_r) / step);
  int cy0 = std::max(0, (oy - pad_r) / step);
  int cx1 = std::min(mask_w, (ox + vw + step - 1) / step);
  int cy1 = std::min(mask_h, (oy + vh + step - 1) / step);
  if (!is_sel) {
    if (t_max_x < t_min_x || t_max_y < t_min_y) {
      return;
    }
    cx0 = std::max(cx0, t_min_x);
    cy0 = std::max(cy0, t_min_y);
    cx1 = std::min(cx1, t_max_x + 1);
    cy1 = std::min(cy1, t_max_y + 1);
  }
  if (cx0 >= cx1 || cy0 >= cy1) {
    return;
  }
  if (step == 1) {
    cx0 = std::max(cx0, ox);
    cx1 = std::min(cx1, ox + vw);
    cy0 = std::max(cy0, oy);
    cy1 = std::min(cy1, oy + vh);
  } else {
    const int r = is_sel ? sel_radius : 0;
    const int half = step / 2;
    while (cx0 < cx1 && (cx0 * step + half - ox) < -r) {
      ++cx0;
    }
    while (cx1 > cx0 && ((cx1 - 1) * step + half - ox) >= vw + r) {
      --cx1;
    }
    while (cy0 < cy1 && (cy0 * step + half - oy) < -r) {
      ++cy0;
    }
    while (cy1 > cy0 && ((cy1 - 1) * step + half - oy) >= vh + r) {
      --cy1;
    }
  }
  if (cx0 >= cx1 || cy0 >= cy1) {
    return;
  }
  const size_t span_w = static_cast<size_t>(cx1 - cx0);
  if (is_sel) {
    t_min_x = std::min(t_min_x, cx0);
    t_min_y = std::min(t_min_y, cy0);
    t_max_x = std::max(t_max_x, cx1 - 1);
    t_max_y = std::max(t_max_y, cy1 - 1);
    grid.markRect(cx0, cy0, cx1, cy1);
    for (int my = cy0; my < cy1; ++my) {
      const size_t off =
          static_cast<size_t>(my) * static_cast<size_t>(mask_w) + cx0;
      std::fill_n(mask.data() + off, span_w, uint8_t{1u});
      if (meta.group_ids) std::fill_n(meta.group_ids + off, span_w, meta.group_id);
      if (meta.depth_keys) std::fill_n(meta.depth_keys + off, span_w, meta.depth_key);
    }
    return;
  }
  if (!grid.hasAnyTargetInRect(cx0, cy0, cx1, cy1)) {
    return;
  }
  for (int my = cy0; my < cy1; ++my) {
    const size_t off = static_cast<size_t>(my) * mask_w + cx0;
    uint8_t *row = mask.data() + off;
    if (std::memchr(row, 1u, span_w) == nullptr) {
      continue;
    }
    if (meta.depth_keys && val == 2u) {
      const uint32_t *drow = meta.depth_keys + off;
      for (size_t i = 0; i < span_w; ++i) {
        if (row[i] == 1u) {
          row[i] = resolveNonTargetMaskValue(val, drow[i], meta.depth_key);
        }
      }
    } else {
      for (size_t i = 0; i < span_w; ++i) {
        if (row[i] == 1u) {
          row[i] = val;
        }
      }
    }
  }
}

void rasterizePartsRole(std::span<const Rendering::SpritePartRect> parts,
                        const Rendering::SpriteAlphaMaskCache &cache,
                        RasterViewCache &view_cache, int min_x, int min_y,
                        int mask_w, int mask_h, int step,
                        std::vector<uint8_t> &mask, TargetBlockGrid &grid,
                        SilhouetteMaskRole role, int &t_min_x, int &t_min_y,
                        int &t_max_x, int &t_max_y, bool &had_missing_masks,
                        const RasterPixelMeta &meta) {
  const bool is_sel = (role == SilhouetteMaskRole::Target);
  const bool is_cutout = (role == SilhouetteMaskRole::SurfaceCutout);
  const uint8_t non_sel_val = is_cutout ? 0u : 2u;
  const int sel_radius = (step > 1) ? std::min(step / 2, 3) : 0;
  const int half = step / 2;

  for (const auto &p : parts) {
    if (p.spriteId == 0 || p.texW == 0 || p.texH == 0) {
      continue;
    }
    const int pl = static_cast<int>(std::lround(p.left));
    const int pt = static_cast<int>(std::lround(p.top));
    const int pw = static_cast<int>(p.texW);
    const int ph = static_cast<int>(p.texH);
    const int ox = pl - min_x;
    const int oy = pt - min_y;
    const int pad_r = is_sel ? sel_radius : 0;
    int cx0 = std::max(0, (ox - pad_r) / step);
    int cy0 = std::max(0, (oy - pad_r) / step);
    int cx1 = std::min(mask_w, (ox + pw + step - 1) / step);
    int cy1 = std::min(mask_h, (oy + ph + step - 1) / step);
    if (!is_sel) {
      if (t_max_x < t_min_x || t_max_y < t_min_y) {
        continue;
      }
      cx0 = std::max(cx0, t_min_x);
      cy0 = std::max(cy0, t_min_y);
      cx1 = std::min(cx1, t_max_x + 1);
      cy1 = std::min(cy1, t_max_y + 1);
      if (cx0 >= cx1 || cy0 >= cy1) {
        continue;
      }
      if (!grid.hasAnyTargetInRect(cx0, cy0, cx1, cy1)) {
        continue;
      }
    } else if (cx0 >= cx1 || cy0 >= cy1) {
      continue;
    }

    const auto view = view_cache.get(cache, p.spriteId);
    if (!view.isValid()) {
      had_missing_masks = true;
      continue;
    }
    if (view.empty) {
      continue;
    }
    if (view.all_opaque) {
      rasterizeOpaquePart(pl, pt, static_cast<int>(view.width),
                          static_cast<int>(view.height), min_x, min_y, mask_w,
                          mask_h, step, sel_radius, is_sel, non_sel_val, mask,
                          grid, t_min_x, t_min_y, t_max_x, t_max_y, meta);
      continue;
    }

    const size_t span_w = static_cast<size_t>(cx1 - cx0);
    const int px_start = (step == 1) ? (cx0 - ox) : (cx0 * step + half - ox);
    int py = (step == 1) ? (cy0 - oy) : (cy0 * step + half - oy);
    bool wrote_sel = false;
    int w_min_x = cx1;
    int w_min_y = cy1;
    int w_max_x = -1;
    int w_max_y = -1;
    for (int my = cy0; my < cy1; ++my, py += step) {
      const size_t row_off = static_cast<size_t>(my) * mask_w;
      uint8_t *row = mask.data() + row_off;
      if (step > 1 && (py < -sel_radius || py >= ph + sel_radius)) {
        continue;
      }
      if (!is_sel && std::memchr(row + cx0, 1u, span_w) == nullptr) {
        continue;
      }
      int px = px_start;
      for (int mx = cx0; mx < cx1; ++mx, px += step) {
        if (!is_sel && row[mx] != 1u) {
          continue;
        }
        const bool opaque = (is_sel && sel_radius > 0)
                                ? view.isOpaqueInRadius(px, py, sel_radius)
                                : view.isOpaque(px, py);
        if (!opaque) {
          continue;
        }
        if (is_sel) {
          row[mx] = 1u;
          if (meta.group_ids) meta.group_ids[row_off + mx] = meta.group_id;
          if (meta.depth_keys) meta.depth_keys[row_off + mx] = meta.depth_key;
          wrote_sel = true;
          w_min_x = std::min(w_min_x, mx);
          w_min_y = std::min(w_min_y, my);
          w_max_x = std::max(w_max_x, mx);
          w_max_y = std::max(w_max_y, my);
        } else {
          row[mx] = (meta.depth_keys && non_sel_val == 2u)
                        ? resolveNonTargetMaskValue(
                              non_sel_val, meta.depth_keys[row_off + mx],
                              meta.depth_key)
                        : non_sel_val;
        }
      }
    }
    if (wrote_sel) {
      t_min_x = std::min(t_min_x, w_min_x);
      t_min_y = std::min(t_min_y, w_min_y);
      t_max_x = std::max(t_max_x, w_max_x);
      t_max_y = std::max(t_max_y, w_max_y);
      grid.markRect(w_min_x, w_min_y, w_max_x + 1, w_max_y + 1);
    }
  }
}

void extractContourSegmentsFromPackedMask(
    const UnifiedMaskData &mask, std::vector<ContourSegment> &out_segments,
    UnifiedSilhouetteScratch *scratch) {
  out_segments.clear();
  if (!mask.isValid()) {
    return;
  }
  const int out_w = mask.width;
  const int out_h = mask.height;
  const int step = mask.step;
  auto wx = [&](int cx) noexcept {
    return static_cast<float>(mask.min_x + cx * step);
  };
  auto wy = [&](int cy) noexcept {
    return static_cast<float>(mask.min_y + cy * step);
  };

  int vis_min_x = out_w, vis_min_y = out_h, vis_max_x = -1, vis_max_y = -1;
  for (int y = 0; y < out_h; ++y) {
    const uint8_t *row =
        mask.packed_r8.data() + static_cast<size_t>(y) * out_w;
    int top_s = -1, bot_s = -1;
    for (int x = 0; x < out_w; ++x) {
      const uint8_t bits = row[x];
      const bool vis = (bits & UnifiedMaskData::kBitVisible) != 0u;
      const bool nt = vis && (bits & UnifiedMaskData::kBitEdgeTop) != 0u;
      const bool nb = vis && (bits & UnifiedMaskData::kBitEdgeBot) != 0u;
      if (vis) {
        vis_min_x = std::min(vis_min_x, x);
        vis_min_y = std::min(vis_min_y, y);
        vis_max_x = std::max(vis_max_x, x);
        vis_max_y = std::max(vis_max_y, y);
      }
      if (nt && top_s < 0) {
        top_s = x;
      } else if (!nt && top_s >= 0) {
        out_segments.push_back({wx(top_s), wy(y), wx(x), wy(y)});
        top_s = -1;
      }
      if (nb && bot_s < 0) {
        bot_s = x;
      } else if (!nb && bot_s >= 0) {
        out_segments.push_back({wx(bot_s), wy(y + 1), wx(x), wy(y + 1)});
        bot_s = -1;
      }
    }
    if (top_s >= 0) {
      out_segments.push_back({wx(top_s), wy(y), wx(out_w), wy(y)});
    }
    if (bot_s >= 0) {
      out_segments.push_back({wx(bot_s), wy(y + 1), wx(out_w), wy(y + 1)});
    }
  }
  if (vis_max_x < vis_min_x || vis_max_y < vis_min_y) {
    return;
  }

  const size_t vw = static_cast<size_t>(vis_max_x - vis_min_x + 1);
  std::vector<int> local_left;
  std::vector<int> local_right;
  auto &left_start = scratch ? scratch->vertical_left_start : local_left;
  auto &right_start = scratch ? scratch->vertical_right_start : local_right;
  left_start.assign(vw, -1);
  right_start.assign(vw, -1);
  for (int y = vis_min_y; y <= vis_max_y + 1; ++y) {
    for (int x = vis_min_x; x <= vis_max_x; ++x) {
      const size_t ci = static_cast<size_t>(x - vis_min_x);
      const uint8_t bits = (y <= vis_max_y) ? mask.at(x, y) : 0u;
      const bool nl = (bits & UnifiedMaskData::kBitEdgeLeft) != 0u;
      const bool nr = (bits & UnifiedMaskData::kBitEdgeRight) != 0u;
      if (nl && left_start[ci] < 0) {
        left_start[ci] = y;
      } else if (!nl && left_start[ci] >= 0) {
        out_segments.push_back({wx(x), wy(left_start[ci]), wx(x), wy(y)});
        left_start[ci] = -1;
      }
      if (nr && right_start[ci] < 0) {
        right_start[ci] = y;
      } else if (!nr && right_start[ci] >= 0) {
        out_segments.push_back(
            {wx(x + 1), wy(right_start[ci]), wx(x + 1), wy(y)});
        right_start[ci] = -1;
      }
    }
  }
}

void buildPackedAndSegments(const std::vector<uint8_t> &mask, int full_w,
                            int full_h, int out_x0, int out_y0, int out_w,
                            int out_h, int out_min_x, int out_min_y, int step,
                            bool extract_cpu_segments, bool build_hatch,
                            int hatch_period_px, UnifiedSilhouetteResult &out,
                            UnifiedSilhouetteScratch *scratch,
                            const uint8_t *group_ids,
                            std::vector<uint8_t> *out_packed_groups) {
  out.mask.min_x = out_min_x;
  out.mask.min_y = out_min_y;
  out.mask.width = out_w;
  out.mask.height = out_h;
  out.mask.step = step;
  const size_t out_cells = static_cast<size_t>(out_w) * out_h;
  out.mask.packed_r8.assign(out_cells, 0u);
  if (out_packed_groups) {
    out_packed_groups->assign(out_cells, 0u);
  }
  int vis_min_x = out_w, vis_min_y = out_h, vis_max_x = -1, vis_max_y = -1;
  auto isEdgeAgainst = [&](int nx, int ny, uint8_t my_g) noexcept -> bool {
    if (nx < 0 || nx >= full_w || ny < 0 || ny >= full_h) return true;
    const size_t idx = static_cast<size_t>(ny) * full_w + nx;
    const uint8_t nv = mask[idx];
    if (nv == 0u) return true;
    if (group_ids && nv == 1u) {
      const uint8_t ng = group_ids[idx];
      return ng != my_g && my_g > ng;
    }
    return false;
  };
  auto wx = [&](int cx) noexcept { return static_cast<float>(out_min_x + cx * step); };
  auto wy = [&](int cy) noexcept { return static_cast<float>(out_min_y + cy * step); };

  for (int y = 0; y < out_h; ++y) {
    const int gy = out_y0 + y;
    const size_t row_off = static_cast<size_t>(gy) * full_w;
    const size_t out_row = static_cast<size_t>(y) * out_w;
    uint8_t *dst = out.mask.packed_r8.data() + out_row;
    uint8_t *dst_g = out_packed_groups ? (out_packed_groups->data() + out_row) : nullptr;
    for (int x = 0; x < out_w; ++x) {
      const int gx = out_x0 + x;
      const uint8_t v = mask[row_off + gx];
      if (v == 2u) {
        dst[x] = UnifiedMaskData::kBitOccluded;
      } else if (v == 1u) {
        uint8_t bits = UnifiedMaskData::kBitVisible;
        const uint8_t my_g = group_ids ? group_ids[row_off + gx] : 0u;
        if (isEdgeAgainst(gx, gy - 1, my_g)) bits |= UnifiedMaskData::kBitEdgeTop;
        if (isEdgeAgainst(gx, gy + 1, my_g)) bits |= UnifiedMaskData::kBitEdgeBot;
        if (isEdgeAgainst(gx - 1, gy, my_g)) bits |= UnifiedMaskData::kBitEdgeLeft;
        if (isEdgeAgainst(gx + 1, gy, my_g)) bits |= UnifiedMaskData::kBitEdgeRight;
        dst[x] = bits;
        if (dst_g) dst_g[x] = my_g;
        vis_min_x = std::min(vis_min_x, x);
        vis_min_y = std::min(vis_min_y, y);
        vis_max_x = std::max(vis_max_x, x);
        vis_max_y = std::max(vis_max_y, y);
      }
    }
  }
  if (vis_max_x < vis_min_x || vis_max_y < vis_min_y) {
    out.mask.packed_r8.clear();
    out.mask.width = 0;
    out.mask.height = 0;
    if (out_packed_groups) {
      out_packed_groups->clear();
    }
    return;
  }
  out.mask.min_local_px = {wx(vis_min_x), wy(vis_min_y)};
  out.mask.max_local_px = {wx(vis_max_x + 1), wy(vis_max_y + 1)};
  if (!extract_cpu_segments) {
    return;
  }

  extractContourSegmentsFromPackedMask(out.mask, out.contour_segments, scratch);
  if (!build_hatch) {
    return;
  }
  const int period_cells = std::max(1, (hatch_period_px + step / 2) / step);
  const int phase = ((out_min_x + out_min_y) / step) % period_cells;
  for (int s = vis_min_x + vis_min_y; s <= vis_max_x + vis_max_y; ++s) {
    if ((((s + phase) % period_cells) + period_cells) % period_cells != 0) {
      continue;
    }
    const int x_lo = std::max(vis_min_x, s - vis_max_y);
    const int x_hi = std::min(vis_max_x, s - vis_min_y);
    int run_s = -1;
    for (int x = x_lo; x <= x_hi + 1; ++x) {
      const bool vis =
          (x <= x_hi) &&
          ((s - x) >= vis_min_y && (s - x) <= vis_max_y &&
           (out.mask.at(x, s - x) & UnifiedMaskData::kBitVisible) != 0u);
      if (vis && run_s < 0) {
        run_s = x;
      } else if (!vis && run_s >= 0) {
        out.hatch_segments.push_back(
            {wx(run_s), wy(s - run_s + 1), wx(x), wy(s - (x - 1))});
        run_s = -1;
      }
    }
  }
}

} // namespace MapEditor::AppLogic::SilhouetteRaster
