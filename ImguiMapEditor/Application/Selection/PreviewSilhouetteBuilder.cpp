#include "Application/Selection/PreviewSilhouetteBuilder.h"

#include "Application/Selection/MagicWandPreviewContour.h"
#include "Application/Selection/SpriteContourBuilder.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace MapEditor::AppLogic {

namespace {

using Services::Preview::PreviewItemRole;

struct TargetBounds {
  int min_x = std::numeric_limits<int>::max();
  int min_y = std::numeric_limits<int>::max();
  int max_x = std::numeric_limits<int>::lowest();
  int max_y = std::numeric_limits<int>::lowest();

  void include(const Rendering::SpritePartRect &p) noexcept {
    const int pw = (p.texW > 0)
                       ? static_cast<int>(p.texW)
                       : std::max(0, static_cast<int>(std::lround(p.width)));
    const int ph = (p.texH > 0)
                       ? static_cast<int>(p.texH)
                       : std::max(0, static_cast<int>(std::lround(p.height)));
    if (pw <= 0 || ph <= 0) {
      return;
    }
    const int l = static_cast<int>(std::lround(p.left));
    const int t = static_cast<int>(std::lround(p.top));
    min_x = std::min(min_x, l);
    min_y = std::min(min_y, t);
    max_x = std::max(max_x, l + pw);
    max_y = std::max(max_y, t + ph);
  }

  [[nodiscard]] bool valid() const noexcept {
    return min_x < max_x && min_y < max_y;
  }

  [[nodiscard]] bool fitsRigidUnclipped(int step, int max_dim,
                                        size_t max_pixels) const noexcept {
    if (!valid()) {
      return false;
    }
    const int s = std::max(1, step);
    const int w = (max_x - min_x + s - 1) / s;
    const int h = (max_y - min_y + s - 1) / s;
    return w > 0 && h > 0 && w <= max_dim && h <= max_dim &&
           static_cast<size_t>(w) * static_cast<size_t>(h) <= max_pixels;
  }
};

[[nodiscard]] bool isPrimaryTargetPart(
    const PreviewSilhouettePartInput &p) noexcept {
  return !p.is_occluder && !p.is_invalid &&
         (p.role == PreviewItemRole::Primary ||
          p.role == PreviewItemRole::AutoBorderDelta);
}

[[nodiscard]] bool isAlertTargetPart(
    const PreviewSilhouettePartInput &p) noexcept {
  if (p.is_occluder) {
    return false;
  }
  return p.role == PreviewItemRole::Doomed ||
         (p.is_invalid && (p.role == PreviewItemRole::Primary ||
                           p.role == PreviewItemRole::AutoBorderDelta));
}

[[nodiscard]] bool isOccluderPart(
    const PreviewSilhouettePartInput &p) noexcept {
  return p.is_occluder || p.role == PreviewItemRole::ContextExisting ||
         p.role == PreviewItemRole::Surviving;
}

[[nodiscard]] const Rendering::SpriteAlphaMaskCache *
resolveAlphaCache(const PreviewSilhouetteRequest &req) noexcept {
  if (req.alpha_cache_override) {
    return req.alpha_cache_override;
  }
  return req.sprite_manager ? &req.sprite_manager->getAlphaMaskCache()
                            : nullptr;
}

[[nodiscard]] bool predecodeMissingTargetSprites(
    const PreviewSilhouetteRequest &req,
    const Rendering::SpriteAlphaMaskCache *alpha_cache,
    std::vector<uint32_t> &missing_ids) {
  missing_ids.clear();
  if (!alpha_cache) {
    return false;
  }

  bool exceeded_cap = false;
  for (const auto &p : req.parts) {
    if (!isPrimaryTargetPart(p) && !isAlertTargetPart(p)) {
      continue;
    }
    const uint32_t sid = p.part.spriteId;
    if (sid == 0u || alpha_cache->hasMask(sid)) {
      continue;
    }
    if (std::find(missing_ids.begin(), missing_ids.end(), sid) !=
        missing_ids.end()) {
      continue;
    }
    if (missing_ids.size() >=
        PreviewSilhouetteBuilder::kMaxSyncPredecodeSprites) {
      exceeded_cap = true;
      break;
    }
    missing_ids.push_back(sid);
  }

  // Always predecode up to kMaxSyncPredecodeSprites even when more than 64
  // unique cold sprites are present so large previews refine progressively
  // across frames instead of stalling with zero decoded masks.
  if (req.sprite_manager) {
    for (const uint32_t sid : missing_ids) {
      (void)req.sprite_manager->ensureAlphaMaskLoaded(sid);
    }
  }
  return exceeded_cap;
}

} // namespace

void PreviewSilhouetteCache::clear() noexcept {
  has_key = false;
  is_rigid_unclipped = false;
  cached_origin = {};
  last_anchor = {};
  has_last_anchor = false;
  view_floor = Config::Map::GROUND_LAYER;
  provider_id = 0;
  content_revision = 0;
  parts_revision = 0;
  map_revision = 0;
  sprite_cache_generation = 0;
  alpha_mask_count = 0;
  primary_tile_count = 0;
  erase_rect_count = 0;
  mask_step = 1;
  zoom_q = 100;
  has_viewport_clip_px = false;
  clip_min_x = 0;
  clip_min_y = 0;
  clip_max_x = 0;
  clip_max_y = 0;
  extract_cpu_segments = false;
  build_hatch = false;
  anchor_invariant_rigid = false;
  has_occluders = false;
  force_perimeter_lod = false;
  result.reset();
}

void PreviewSilhouetteBuilder::build(const PreviewSilhouetteRequest &req,
                                     PreviewSilhouetteResult &out,
                                     PreviewSilhouetteCache *scratch_host,
                                     bool anchor_moved,
                                     bool *out_used_rigid_unclipped) {
  out.reset();
  if (out_used_rigid_unclipped) {
    *out_used_rigid_unclipped = false;
  }

  const size_t effective_tiles =
      std::max(req.primary_tile_count, req.erase_footprint_rects.size());
  const float safe_zoom = (req.zoom > 0.0f) ? req.zoom : 1.0f;
  const float tile_px = Config::Rendering::TILE_SIZE * safe_zoom;

  if (req.force_perimeter_lod || effective_tiles > kMaxSpritePrimaryTiles ||
      tile_px < kMinSpriteTilePx) {
    if (!req.parts.empty() || !req.solid_rects.empty() ||
        !req.erase_footprint_rects.empty() || effective_tiles > 0u) {
      out.resolution = PreviewSilhouetteResult::Resolution::PerimeterOnlyLod;
    }
    return;
  }

  if (req.parts.empty() && req.solid_rects.empty() &&
      req.erase_footprint_rects.empty()) {
    return;
  }

  std::vector<SilhouetteRaster::TaggedSpritePart> local_primary_tagged;
  std::vector<SilhouetteRaster::TaggedSpritePart> local_alert_tagged;
  std::vector<Rendering::SpritePartRect> local_primary_solid;
  std::vector<Rendering::SpritePartRect> local_alert_solid;
  std::vector<uint32_t> local_missing;
  UnifiedSilhouetteScratch local_scratch;

  auto &primary_tagged =
      scratch_host ? scratch_host->primary_tagged : local_primary_tagged;
  auto &alert_tagged =
      scratch_host ? scratch_host->alert_tagged : local_alert_tagged;
  auto &primary_solid =
      scratch_host ? scratch_host->primary_solid : local_primary_solid;
  auto &alert_solid =
      scratch_host ? scratch_host->alert_solid : local_alert_solid;
  auto &missing_sprites =
      scratch_host ? scratch_host->missing_sprites : local_missing;
  UnifiedSilhouetteScratch *scratch =
      scratch_host ? &scratch_host->scratch : &local_scratch;

  primary_tagged.clear();
  alert_tagged.clear();
  primary_solid.clear();
  alert_solid.clear();

  const Rendering::SpriteAlphaMaskCache *alpha_cache = resolveAlphaCache(req);
  bool had_missing_fallback =
      predecodeMissingTargetSprites(req, alpha_cache, missing_sprites);

  bool has_primary_target = false;
  bool has_alert_invalid = false;
  bool has_alert_doomed = false;
  bool has_erase_footprint = !req.erase_footprint_rects.empty();
  TargetBounds all_target_bounds;

  primary_tagged.reserve(req.parts.size());
  for (const auto &p : req.parts) {
    if (isPrimaryTargetPart(p)) {
      const bool missing =
          (p.part.spriteId != 0u) &&
          (!alpha_cache || !alpha_cache->hasMask(p.part.spriteId));
      if (missing) {
        had_missing_fallback = true;
      }
      primary_tagged.push_back(SilhouetteRaster::TaggedSpritePart{
          .part = p.part,
          .role = SilhouetteMaskRole::Target,
          .is_solid_rect = missing,
      });
      has_primary_target = true;
      all_target_bounds.include(p.part);
    } else if (isOccluderPart(p)) {
      primary_tagged.push_back(SilhouetteRaster::TaggedSpritePart{
          .part = p.part,
          .role = SilhouetteMaskRole::Occluder,
          .is_solid_rect = false,
      });
    }

    if (isAlertTargetPart(p)) {
      if (p.role == PreviewItemRole::Doomed) {
        has_alert_doomed = true;
      } else {
        has_alert_invalid = true;
      }
    }
  }

  for (const auto &sr : req.solid_rects) {
    const bool is_alert =
        sr.is_invalid || sr.role == PreviewItemRole::Doomed;
    if (is_alert) {
      alert_solid.push_back(sr.rect);
      if (sr.role == PreviewItemRole::Doomed) {
        has_alert_doomed = true;
      } else {
        has_alert_invalid = true;
      }
      all_target_bounds.include(sr.rect);
    } else if (sr.role == PreviewItemRole::Primary ||
               sr.role == PreviewItemRole::AutoBorderDelta) {
      primary_solid.push_back(sr.rect);
      has_primary_target = true;
      all_target_bounds.include(sr.rect);
    }
  }

  for (const auto &er : req.erase_footprint_rects) {
    alert_solid.push_back(er);
    all_target_bounds.include(er);
  }

  const bool has_alert_sprite_targets = has_alert_doomed || has_alert_invalid;
  if (has_alert_sprite_targets) {
    alert_tagged.reserve(req.parts.size());
    for (const auto &p : req.parts) {
      if (isAlertTargetPart(p)) {
        const bool missing =
            (p.part.spriteId != 0u) &&
            (!alpha_cache || !alpha_cache->hasMask(p.part.spriteId));
        if (missing) {
          had_missing_fallback = true;
        }
        alert_tagged.push_back(SilhouetteRaster::TaggedSpritePart{
            .part = p.part,
            .role = SilhouetteMaskRole::Target,
            .is_solid_rect = missing,
        });
        all_target_bounds.include(p.part);
      } else if (isOccluderPart(p) || isPrimaryTargetPart(p)) {
        alert_tagged.push_back(SilhouetteRaster::TaggedSpritePart{
            .part = p.part,
            .role = SilhouetteMaskRole::Occluder,
            .is_solid_rect = false,
        });
      }
    }
  }

  const bool has_alert_any = has_alert_sprite_targets || has_erase_footprint;
  if (!has_primary_target && !has_alert_any) {
    return;
  }

  const int base_step = MagicWandPreviewContour::computeMaskStep(safe_zoom);
  const bool use_coarse_motion =
      anchor_moved && effective_tiles > kFullResMaxPrimaryTiles;
  const int min_step = use_coarse_motion ? std::max(base_step, 2) : base_step;
  const int hatch_period_px =
      SpriteContourBuilder::computeHatchPeriodPx(safe_zoom);

  const bool can_rigid_unclipped =
      req.anchor_invariant_rigid && !req.has_occluders &&
      all_target_bounds.fitsRigidUnclipped(min_step, kMaxPreviewMaskDim,
                                           kMaxPreviewMaskPixels);
  const bool use_clip = req.has_viewport_clip_px && !can_rigid_unclipped;
  if (out_used_rigid_unclipped) {
    *out_used_rigid_unclipped = can_rigid_unclipped;
  }

  bool built_any = false;
  if (has_primary_target) {
    SilhouetteRaster::TaggedPartsMaskInput p_in{};
    p_in.origin = req.origin;
    p_in.parts = primary_tagged;
    p_in.solid_rects = primary_solid;
    p_in.alpha_cache = alpha_cache;
    p_in.zoom = safe_zoom;
    p_in.has_viewport_clip_px = use_clip;
    p_in.clip_min_x = req.clip_min_x;
    p_in.clip_min_y = req.clip_min_y;
    p_in.clip_max_x = req.clip_max_x;
    p_in.clip_max_y = req.clip_max_y;
    p_in.max_mask_dim = kMaxPreviewMaskDim;
    p_in.max_mask_pixels = kMaxPreviewMaskPixels;
    p_in.min_step = min_step;
    p_in.extract_cpu_segments = req.extract_cpu_segments;
    p_in.build_hatch = req.build_hatch;
    p_in.hatch_period_px = hatch_period_px;

    if (SilhouetteRaster::buildFromTaggedParts(p_in, out.primary, scratch)) {
      built_any = true;
    }
    out.had_missing_masks |= out.primary.had_missing_masks;
  }

  if (has_alert_any) {
    const PreviewAlertKind alert_kind =
        has_alert_doomed
            ? PreviewAlertKind::DoomedEntities
            : (has_erase_footprint ? PreviewAlertKind::LiveEraseAftermath
                                   : PreviewAlertKind::InvalidPlacement);
    const bool needs_hatch =
        alert_kind == PreviewAlertKind::DoomedEntities ||
        alert_kind == PreviewAlertKind::LiveEraseAftermath;

    SilhouetteRaster::TaggedPartsMaskInput a_in{};
    a_in.origin = req.origin;
    a_in.parts = alert_tagged;
    a_in.solid_rects = alert_solid;
    a_in.alpha_cache = alpha_cache;
    a_in.zoom = safe_zoom;
    a_in.has_viewport_clip_px = use_clip;
    a_in.clip_min_x = req.clip_min_x;
    a_in.clip_min_y = req.clip_min_y;
    a_in.clip_max_x = req.clip_max_x;
    a_in.clip_max_y = req.clip_max_y;
    a_in.max_mask_dim = kMaxPreviewMaskDim;
    a_in.max_mask_pixels = kMaxPreviewMaskPixels;
    a_in.min_step = min_step;
    a_in.extract_cpu_segments = req.extract_cpu_segments;
    a_in.build_hatch =
        req.build_hatch || (req.extract_cpu_segments && needs_hatch);
    a_in.hatch_period_px =
        (alert_kind == PreviewAlertKind::LiveEraseAftermath)
            ? (hatch_period_px * 2)
            : hatch_period_px;

    if (SilhouetteRaster::buildFromTaggedParts(a_in, out.alert, scratch)) {
      built_any = true;
      out.alert_kind = alert_kind;
      out.alert_needs_hatch = needs_hatch;
    }
    out.had_missing_masks |= out.alert.had_missing_masks;
  }

  out.had_missing_masks |= had_missing_fallback;
  out.is_coarse_motion = use_coarse_motion;
  if (built_any) {
    out.resolution = PreviewSilhouetteResult::Resolution::SpriteSilhouette;
  }
}

const PreviewSilhouetteResult &
PreviewSilhouetteBuilder::updateCached(const PreviewSilhouetteRequest &req,
                                       PreviewSilhouetteCache &cache) {
  const float safe_zoom = (req.zoom > 0.0f) ? req.zoom : 1.0f;
  const int mask_step = MagicWandPreviewContour::computeMaskStep(safe_zoom);
  const int zoom_q = static_cast<int>(std::lround(safe_zoom * 100.0f));
  const uint64_t spr_gen =
      req.sprite_manager ? req.sprite_manager->getCacheGeneration() : 0u;
  const Rendering::SpriteAlphaMaskCache *alpha_cache = resolveAlphaCache(req);
  const size_t mask_count = alpha_cache ? alpha_cache->size() : 0u;

  const bool anchor_moved =
      cache.has_last_anchor && (req.origin != cache.last_anchor);
  const bool cpu_hatch_zoom_sensitive =
      req.extract_cpu_segments &&
      (req.build_hatch || cache.result.alert_needs_hatch);

  const bool base_env_match =
      cache.has_key && cache.view_floor == req.view_floor &&
      cache.provider_id == req.provider_id &&
      cache.content_revision == req.content_revision &&
      cache.parts_revision == req.parts_revision &&
      cache.sprite_cache_generation == spr_gen &&
      (!cache.result.had_missing_masks ||
       cache.alpha_mask_count == mask_count) &&
      cache.primary_tile_count == req.primary_tile_count &&
      cache.erase_rect_count == req.erase_footprint_rects.size() &&
      cache.mask_step == mask_step &&
      (!cpu_hatch_zoom_sensitive || cache.zoom_q == zoom_q) &&
      cache.extract_cpu_segments == req.extract_cpu_segments &&
      cache.build_hatch == req.build_hatch &&
      cache.anchor_invariant_rigid == req.anchor_invariant_rigid &&
      cache.has_occluders == req.has_occluders &&
      cache.force_perimeter_lod == req.force_perimeter_lod;

  // Fast path 1: Rigid-body anchor translation for Paste / Drag (0 ms CPU,
  // 0 mask rebuilds, mask.revision unchanged; only mask.origin shifts).
  if (base_env_match && cache.is_rigid_unclipped &&
      req.anchor_invariant_rigid && !req.has_occluders &&
      !cache.result.is_coarse_motion && req.content_revision != 0u) {
    if (cache.result.primary.mask.isValid()) {
      cache.result.primary.mask.origin = req.origin;
    }
    if (cache.result.alert.mask.isValid()) {
      cache.result.alert.mask.origin = req.origin;
    }
    cache.result.reused_rigid_translation = (req.origin != cache.cached_origin);
    cache.cached_origin = req.origin;
    cache.last_anchor = req.origin;
    cache.has_last_anchor = true;
    return cache.result;
  }

  // Fast path 2: Exact stationary cache hit (zero CPU work on 60 FPS pulse).
  const bool needs_settle_sharpen =
      !anchor_moved && cache.result.is_coarse_motion;
  const bool exact_hit =
      base_env_match && !needs_settle_sharpen &&
      cache.cached_origin == req.origin &&
      cache.map_revision == req.map_revision &&
      cache.has_viewport_clip_px == req.has_viewport_clip_px &&
      (!req.has_viewport_clip_px ||
       (cache.clip_min_x == req.clip_min_x &&
        cache.clip_min_y == req.clip_min_y &&
        cache.clip_max_x == req.clip_max_x &&
        cache.clip_max_y == req.clip_max_y));
  if (exact_hit && req.content_revision != 0u) {
    cache.result.reused_rigid_translation = false;
    cache.last_anchor = req.origin;
    cache.has_last_anchor = true;
    return cache.result;
  }

  bool used_rigid_unclipped = false;
  build(req, cache.result, &cache, anchor_moved, &used_rigid_unclipped);
  if (cache.result.primary.mask.isValid()) {
    cache.result.primary.mask.revision = cache.next_revision++;
  }
  if (cache.result.alert.mask.isValid()) {
    cache.result.alert.mask.revision = cache.next_revision++;
  }

  cache.has_key = true;
  cache.is_rigid_unclipped = used_rigid_unclipped;
  cache.cached_origin = req.origin;
  cache.last_anchor = req.origin;
  cache.has_last_anchor = true;
  cache.view_floor = req.view_floor;
  cache.provider_id = req.provider_id;
  cache.content_revision = req.content_revision;
  cache.parts_revision = req.parts_revision;
  cache.map_revision = req.map_revision;
  cache.sprite_cache_generation = spr_gen;
  cache.alpha_mask_count = alpha_cache ? alpha_cache->size() : 0u;
  cache.primary_tile_count = req.primary_tile_count;
  cache.erase_rect_count = req.erase_footprint_rects.size();
  cache.mask_step = mask_step;
  cache.zoom_q = zoom_q;
  cache.has_viewport_clip_px = req.has_viewport_clip_px;
  cache.clip_min_x = req.clip_min_x;
  cache.clip_min_y = req.clip_min_y;
  cache.clip_max_x = req.clip_max_x;
  cache.clip_max_y = req.clip_max_y;
  cache.extract_cpu_segments = req.extract_cpu_segments;
  cache.build_hatch = req.build_hatch;
  cache.anchor_invariant_rigid = req.anchor_invariant_rigid;
  cache.has_occluders = req.has_occluders;
  cache.force_perimeter_lod = req.force_perimeter_lod;
  return cache.result;
}

} // namespace MapEditor::AppLogic
