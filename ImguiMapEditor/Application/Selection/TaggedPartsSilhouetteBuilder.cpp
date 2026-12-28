#include "Application/Selection/TaggedPartsSilhouetteBuilder.h"

#include "Application/Selection/MagicWandPreviewContour.h"
#include "Application/Selection/UnifiedSilhouetteRaster.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace MapEditor::AppLogic::SilhouetteRaster {

namespace {

[[nodiscard]] std::pair<int, int>
resolveRectSizePx(const Rendering::SpritePartRect &p) noexcept {
  const int pw = (p.texW > 0)
                     ? static_cast<int>(p.texW)
                     : std::max(0, static_cast<int>(std::lround(p.width)));
  const int ph = (p.texH > 0)
                     ? static_cast<int>(p.texH)
                     : std::max(0, static_cast<int>(std::lround(p.height)));
  return {pw, ph};
}

} // namespace

bool buildFromTaggedParts(const TaggedPartsMaskInput &in,
                          UnifiedSilhouetteResult &out,
                          UnifiedSilhouetteScratch *scratch) {
  out.resetForBuild();
  if (in.parts.empty() && in.solid_rects.empty()) {
    return false;
  }

  int min_x = std::numeric_limits<int>::max();
  int min_y = std::numeric_limits<int>::max();
  int max_x = std::numeric_limits<int>::lowest();
  int max_y = std::numeric_limits<int>::lowest();

  auto includeRect = [&](const Rendering::SpritePartRect &p) {
    const auto [pw, ph] = resolveRectSizePx(p);
    if (pw <= 0 || ph <= 0) {
      return;
    }
    const int l = static_cast<int>(std::lround(p.left));
    const int t = static_cast<int>(std::lround(p.top));
    min_x = std::min(min_x, l);
    min_y = std::min(min_y, t);
    max_x = std::max(max_x, l + pw);
    max_y = std::max(max_y, t + ph);
  };

  for (const auto &tp : in.parts) {
    if (tp.role != SilhouetteMaskRole::Target) {
      continue;
    }
    if (!tp.is_solid_rect && tp.part.spriteId == 0u) {
      continue;
    }
    includeRect(tp.part);
  }
  for (const auto &sr : in.solid_rects) {
    includeRect(sr);
  }
  if (min_x >= max_x || min_y >= max_y) {
    return false;
  }

  bool clipped = false;
  if (in.has_viewport_clip_px) {
    min_x = std::max(min_x, in.clip_min_x);
    min_y = std::max(min_y, in.clip_min_y);
    max_x = std::min(max_x, in.clip_max_x);
    max_y = std::min(max_y, in.clip_max_y);
    if (min_x >= max_x || min_y >= max_y) {
      return false;
    }
    clipped = true;
  }

  const int out_world_w = max_x - min_x;
  const int out_world_h = max_y - min_y;
  const int max_dim = std::max(64, in.max_mask_dim);
  const size_t max_pixels =
      (in.max_mask_pixels > 0u) ? in.max_mask_pixels : 1'500'000u;
  int step = std::max(std::clamp(in.min_step, 1, 32),
                      MagicWandPreviewContour::computeMaskStep(in.zoom));
  auto dimFor = [](int d, int s) noexcept { return (d + s - 1) / s; };
  while (step < 32) {
    const int mw = dimFor(out_world_w, step);
    const int mh = dimFor(out_world_h, step);
    if (mw <= max_dim && mh <= max_dim &&
        static_cast<size_t>(mw) * static_cast<size_t>(mh) <= max_pixels) {
      break;
    }
    ++step;
  }

  const int guard = clipped ? 1 : 0;
  const int out_w = dimFor(out_world_w, step);
  const int out_h = dimFor(out_world_h, step);
  const int full_min_x = min_x - guard * step;
  const int full_min_y = min_y - guard * step;
  const int full_w = out_w + 2 * guard;
  const int full_h = out_h + 2 * guard;
  if (out_w <= 0 || out_h <= 0 || full_w > max_dim + 2 ||
      full_h > max_dim + 2) {
    return false;
  }

  auto &mask = scratch ? scratch->raw_mask : out.scratch_raw_mask;
  mask.assign(static_cast<size_t>(full_w) * static_cast<size_t>(full_h), 0u);

  TargetBlockGrid target_grid;
  if (scratch) {
    target_grid.blocks.swap(scratch->target_blocks);
  }
  target_grid.reset(full_w, full_h);

  int t_min_x = full_w;
  int t_min_y = full_h;
  int t_max_x = -1;
  int t_max_y = -1;
  bool had_missing_masks = false;
  RasterViewCache view_cache;

  for (const auto &tp : in.parts) {
    if (tp.role == SilhouetteMaskRole::Ignore) {
      continue;
    }
    if (tp.is_solid_rect) {
      const auto [pw, ph] = resolveRectSizePx(tp.part);
      if (pw <= 0 || ph <= 0) {
        continue;
      }
      const uint8_t val =
          (tp.role == SilhouetteMaskRole::Target)
              ? 1u
              : ((tp.role == SilhouetteMaskRole::SurfaceCutout) ? 0u : 2u);
      rasterizeSolidRect(static_cast<int>(std::lround(tp.part.left)),
                         static_cast<int>(std::lround(tp.part.top)), pw, ph,
                         full_min_x, full_min_y, full_w, full_h, step, mask,
                         target_grid, val, t_min_x, t_min_y, t_max_x, t_max_y);
      continue;
    }
    if (!in.alpha_cache) {
      if (tp.role == SilhouetteMaskRole::Target && tp.part.spriteId != 0u) {
        had_missing_masks = true;
      }
      continue;
    }
    rasterizePartsRole(std::span<const Rendering::SpritePartRect>(&tp.part, 1u),
                       *in.alpha_cache, view_cache, full_min_x, full_min_y,
                       full_w, full_h, step, mask, target_grid, tp.role,
                       t_min_x, t_min_y, t_max_x, t_max_y, had_missing_masks);
  }

  for (const auto &sr : in.solid_rects) {
    const auto [pw, ph] = resolveRectSizePx(sr);
    if (pw <= 0 || ph <= 0) {
      continue;
    }
    rasterizeSolidRect(static_cast<int>(std::lround(sr.left)),
                       static_cast<int>(std::lround(sr.top)), pw, ph,
                       full_min_x, full_min_y, full_w, full_h, step, mask,
                       target_grid, 1u, t_min_x, t_min_y, t_max_x, t_max_y);
  }

  if (scratch) {
    target_grid.blocks.swap(scratch->target_blocks);
  }

  out.had_missing_masks = had_missing_masks;
  if (t_max_x < t_min_x || t_max_y < t_min_y) {
    return false;
  }

  out.mask.origin = in.origin;
  buildPackedAndSegments(mask, full_w, full_h, guard, guard, out_w, out_h,
                         min_x, min_y, step, in.extract_cpu_segments,
                         in.build_hatch, std::max(1, in.hatch_period_px), out,
                         scratch);
  return out.mask.isValid();
}

} // namespace MapEditor::AppLogic::SilhouetteRaster
