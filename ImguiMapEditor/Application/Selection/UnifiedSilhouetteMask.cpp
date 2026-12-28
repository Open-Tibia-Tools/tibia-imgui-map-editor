#include "UnifiedSilhouetteMask.h"

#include "Application/Selection/MagicWandPreviewContour.h"
#include "Application/Selection/SilhouetteMorphology.h"
#include "Application/Selection/SilhouetteTypes.h"
#include "Application/Selection/SpriteContourBuilder.h"
#include "Application/Selection/TilePartCollector.h"
#include "Application/Selection/UnifiedSilhouetteRaster.h"
#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ITileOverrideProvider.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <vector>

namespace MapEditor::AppLogic {

using Domain::Selection::EntityId;
using SilhouetteRaster::buildPackedAndSegments;
using SilhouetteRaster::isSimpleUnit32Ground;
using SilhouetteRaster::packTileDepthKey;
using SilhouetteRaster::RasterPixelMeta;
using SilhouetteRaster::RasterViewCache;
using SilhouetteRaster::rasterizeOpaquePart;
using SilhouetteRaster::rasterizePartsRole;
using SilhouetteRaster::rasterizeSolidRect;
using SilhouetteRaster::TargetBlockGrid;
using SilhouetteRaster::tryResolveSimpleGroundSprite;

namespace {

constexpr float kTileSize = Config::Rendering::TILE_SIZE;

struct PixelBounds {
  int min_x = std::numeric_limits<int>::max();
  int min_y = std::numeric_limits<int>::max();
  int max_x = std::numeric_limits<int>::lowest();
  int max_y = std::numeric_limits<int>::lowest();

  void include(int l, int t, int r, int b) noexcept {
    min_x = std::min(min_x, l);
    min_y = std::min(min_y, t);
    max_x = std::max(max_x, r);
    max_y = std::max(max_y, b);
  }
  void includeParts(std::span<const Rendering::SpritePartRect> parts) noexcept {
    for (const auto &p : parts) {
      if (p.spriteId == 0u || p.texW == 0u || p.texH == 0u) continue;
      const int l = static_cast<int>(std::lround(p.left));
      const int top = static_cast<int>(std::lround(p.top));
      include(l, top, l + static_cast<int>(p.texW), top + static_cast<int>(p.texH));
    }
  }
  [[nodiscard]] bool valid() const noexcept { return min_x < max_x && min_y < max_y; }
};

struct MaskGridLayout {
  int step = 1, morph_rad = 0, guard = 0;
  int out_min_x = 0, out_min_y = 0, out_w = 0, out_h = 0;
  int full_min_x = 0, full_min_y = 0, full_max_x = 0, full_max_y = 0;
  int full_w = 0, full_h = 0;
};

enum class RasterStage : uint8_t {
  All = 0,
  TargetsOnly = 1,
  NonTargetsOnly = 2,
};

[[nodiscard]] bool tileHasAnyTarget(const Domain::Tile &tile,
                                    const Domain::Position &pos,
                                    const UnifiedSilhouetteInput &in,
                                    bool show_creatures) {
  if (const Domain::Item *g = tile.getGround()) {
    const Domain::ItemType *gt =
        TilePartCollector::lookupItemType(g, in.client_data);
    if (in.classify_fn(EntityId{pos, Domain::Selection::EntityType::Ground, 0u},
                       gt, g, in.user_data) == SilhouetteMaskRole::Target) {
      return true;
    }
  }
  const auto &items = tile.getItems();
  for (uint32_t i = 0u; i < static_cast<uint32_t>(items.size()); ++i) {
    const Domain::Item *it = items[i].get();
    if (!it) continue;
    const Domain::ItemType *itt =
        TilePartCollector::lookupItemType(it, in.client_data);
    if (in.classify_fn(EntityId{pos, Domain::Selection::EntityType::Item, i},
                       itt, it, in.user_data) == SilhouetteMaskRole::Target) {
      return true;
    }
  }
  if (show_creatures && tile.hasCreature()) {
    if (in.classify_fn(EntityId{pos, Domain::Selection::EntityType::Creature, 0u},
                       nullptr, nullptr, in.user_data) ==
        SilhouetteMaskRole::Target) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] constexpr bool chunkDiagonalBefore(int32_t ax, int32_t ay,
                                                 int32_t bx, int32_t by) noexcept {
  const int64_t sa = static_cast<int64_t>(ax) + static_cast<int64_t>(ay);
  const int64_t sb = static_cast<int64_t>(bx) + static_cast<int64_t>(by);
  return (sa != sb) ? (sa < sb) : (ax < bx);
}

[[nodiscard]] const Domain::Tile *
resolveEffectiveTile(const Domain::ChunkedMap &map,
                     const Domain::ITileOverrideProvider *tile_override,
                     const Domain::Position &pos) noexcept {
  if (tile_override) {
    const Domain::TileOverrideView view =
        tile_override->resolveOverride(pos.x, pos.y, pos.z);
    if (view.kind == Domain::TileOverrideKind::Replace) return view.tile;
    if (view.kind == Domain::TileOverrideKind::Delete) return nullptr;
  }
  return map.getTile(pos);
}

void clampMapXY(const Domain::ChunkedMap &map, int32_t &x0, int32_t &x1,
                int32_t &y0, int32_t &y1) noexcept {
  if (map.getWidth() > 0) {
    x0 = std::max<int32_t>(0, x0);
    x1 = std::min<int32_t>(static_cast<int32_t>(map.getWidth()) - 1, x1);
  }
  if (map.getHeight() > 0) {
    y0 = std::max<int32_t>(0, y0);
    y1 = std::min<int32_t>(static_cast<int32_t>(map.getHeight()) - 1, y1);
  }
}

bool computeTargetBounds(const UnifiedSilhouetteInput &in,
                         const Domain::Position &base_pos, int16_t vis_bottom_z,
                         float active_off,
                         const Rendering::SpriteDimensionsResolver &dims,
                         TilePartCollector &collector, PixelBounds &bounds) {
  if (in.use_explicit_bounds_px) {
    bounds.include(in.explicit_min_x, in.explicit_min_y, in.explicit_max_x,
                   in.explicit_max_y);
    return bounds.valid();
  }
  for (const Domain::Position &pos : in.seed_tiles) {
    if (pos.z < in.front_z || pos.z > vis_bottom_z) continue;
    const float delta_px =
        Rendering::FloorIterator::getFloorOffset(in.active_floor, pos.z) - active_off;
    const float sx = static_cast<float>(pos.x - base_pos.x) * kTileSize - delta_px;
    const float sy = static_cast<float>(pos.y - base_pos.y) * kTileSize - delta_px;
    if (in.has_viewport_clip_px &&
        (sx + 160.0f < in.clip_min_x || sx - 160.0f > in.clip_max_x ||
         sy + 160.0f < in.clip_min_y || sy - 160.0f > in.clip_max_y)) {
      continue;
    }
    const Domain::Tile *tile = resolveEffectiveTile(*in.map, in.tile_override, pos);
    if (!tile) continue;
    const Domain::ItemType *g_type = nullptr;
    uint32_t g_sprite_id = 0;
    if (tryResolveSimpleGroundSprite(*tile, in.client_data, dims, g_type, g_sprite_id)) {
      const EntityId gid(pos, Domain::Selection::EntityType::Ground, 0u);
      if (in.classify_fn(gid, g_type, tile->getGround(), in.user_data) ==
          SilhouetteMaskRole::Target) {
        const int l = static_cast<int>(std::lround(sx));
        const int t = static_cast<int>(std::lround(sy));
        bounds.include(l, t, l + 32, t + 32);
      }
      continue;
    }
    collector.visitTileClassified(
        *tile, pos, sx, sy, true,
        [&](const EntityId &id, const Domain::ItemType *type,
            const Domain::Item *item) {
          return in.classify_fn(id, type, item, in.user_data);
        },
        [&](const EntityId &id, SilhouetteMaskRole role,
            const Domain::ItemType *type, float shift_x, float shift_y, float,
            const Rendering::SpriteDimensionsResolver &d) {
          if (role != SilhouetteMaskRole::Target) return false;
          if (id.type == Domain::Selection::EntityType::Ground &&
              isSimpleUnit32Ground(type, d)) {
            const int l = static_cast<int>(std::lround(shift_x));
            const int t = static_cast<int>(std::lround(shift_y));
            bounds.include(l, t, l + 32, t + 32);
            return false;
          }
          return true;
        },
        [&](const EntityId &, SilhouetteMaskRole, const Domain::ItemType *,
            const Domain::Item *, const std::vector<Rendering::SpritePartRect> &parts) {
          bounds.includeParts(parts);
        });
  }
  for (const Domain::Position &pos : in.synthetic_solid_tiles) {
    if (pos.z < in.front_z || pos.z > vis_bottom_z) continue;
    const float delta_px =
        Rendering::FloorIterator::getFloorOffset(in.active_floor, pos.z) - active_off;
    const int l = static_cast<int>(std::lround(
        static_cast<float>(pos.x - base_pos.x) * kTileSize - delta_px));
    const int t = static_cast<int>(std::lround(
        static_cast<float>(pos.y - base_pos.y) * kTileSize - delta_px));
    bounds.include(l, t, l + 32, t + 32);
  }
  return bounds.valid();
}

bool computeGridLayout(const UnifiedSilhouetteInput &in,
                       const PixelBounds &bounds, MaskGridLayout &layout) {
  int out_min_x = bounds.min_x, out_min_y = bounds.min_y;
  int out_max_x = bounds.max_x, out_max_y = bounds.max_y;
  bool clipped = false;
  if (in.has_viewport_clip_px) {
    out_min_x = std::max(out_min_x, in.clip_min_x);
    out_min_y = std::max(out_min_y, in.clip_min_y);
    out_max_x = std::min(out_max_x, in.clip_max_x);
    out_max_y = std::min(out_max_y, in.clip_max_y);
    if (out_min_x >= out_max_x || out_min_y >= out_max_y) return false;
    clipped = true;
  }
  const int out_world_w = out_max_x - out_min_x;
  const int out_world_h = out_max_y - out_min_y;
  if (in.disallow_downsample &&
      (out_world_w > MagicWandPreviewContour::kMaxUnifiedMaskDim ||
       out_world_h > MagicWandPreviewContour::kMaxUnifiedMaskDim ||
       static_cast<size_t>(out_world_w) * out_world_h >
           MagicWandPreviewContour::kMaxUnifiedMaskPixels)) {
    return false;
  }
  int step = std::max(std::clamp(in.min_step_override, 1, 32),
                      MagicWandPreviewContour::computeMaskStep(in.pick_ctx->zoom));
  const bool zoomed_budget =
      in.has_viewport_clip_px && !in.disallow_downsample && in.pick_ctx->zoom < 0.95f;
  const int max_dim =
      (in.max_mask_dim_override > 0)
          ? in.max_mask_dim_override
          : (zoomed_budget ? MagicWandPreviewContour::kMaxUnifiedMaskDim
                           : UnifiedSilhouetteMask::kMaxMaskDim);
  const size_t max_pixels =
      (in.max_mask_pixels_override > 0)
          ? in.max_mask_pixels_override
          : (zoomed_budget ? MagicWandPreviewContour::kMaxUnifiedMaskPixels
                           : UnifiedSilhouetteMask::kMaxMaskPixels);
  auto dimFor = [](int d, int s) noexcept { return (d + s - 1) / s; };
  while (step < 32) {
    const int mw = dimFor(out_world_w, step), mh = dimFor(out_world_h, step);
    if (mw <= max_dim && mh <= max_dim && static_cast<size_t>(mw) * mh <= max_pixels) {
      break;
    }
    ++step;
  }
  layout.step = step;
  layout.morph_rad =
      (in.close_target_holes_radius_px > 0)
          ? std::max(1, (in.close_target_holes_radius_px + step - 1) / step)
          : 0;
  layout.guard = (clipped ? 1 : 0) + layout.morph_rad;
  layout.out_min_x = out_min_x;
  layout.out_min_y = out_min_y;
  layout.out_w = dimFor(out_world_w, step);
  layout.out_h = dimFor(out_world_h, step);
  layout.full_min_x = out_min_x - layout.guard * step;
  layout.full_min_y = out_min_y - layout.guard * step;
  layout.full_w = layout.out_w + 2 * layout.guard;
  layout.full_h = layout.out_h + 2 * layout.guard;
  layout.full_max_x = layout.full_min_x + layout.full_w * step;
  layout.full_max_y = layout.full_min_y + layout.full_h * step;
  const int dim_cap = std::max(UnifiedSilhouetteMask::kMaxMaskDim, max_dim);
  return layout.out_w > 0 && layout.out_h > 0 &&
         layout.full_w <= dim_cap + 2 * layout.guard &&
         layout.full_h <= dim_cap + 2 * layout.guard;
}

struct FloorRasterizer {
  const UnifiedSilhouetteInput &in;
  const Domain::Position &base_pos;
  const MaskGridLayout &layout;
  const Rendering::SpriteDimensionsResolver &dims;
  const Rendering::SpriteAlphaMaskCache &alpha_cache;
  TilePartCollector &collector;
  std::vector<uint8_t> &mask;
  TargetBlockGrid &target_grid;
  RasterViewCache view_cache{};
  int &t_min_x, &t_min_y, &t_max_x, &t_max_y;
  bool &had_missing_masks;
  float full_min_xf = 0.0f, full_min_yf = 0.0f;
  float full_max_xf = 0.0f, full_max_yf = 0.0f;
  int sel_radius = 0;
  uint8_t *group_ids = nullptr;
  uint32_t *depth_keys = nullptr;
  bool show_creatures = true;
  bool has_target_z = false;
  int16_t max_target_z = Config::Map::MIN_FLOOR;

  void recordTargetFloor(int16_t z) noexcept {
    max_target_z = has_target_z ? std::max(max_target_z, z) : z;
    has_target_z = true;
  }

  [[nodiscard]] uint8_t resolveGroupId(const EntityId &id,
                                       const Domain::ItemType *type,
                                       const Domain::Item *item) const noexcept {
    return (group_ids && in.classify_group_fn)
               ? in.classify_group_fn(id, type, item, in.user_data)
               : 0u;
  }

  [[nodiscard]] RasterPixelMeta makeMeta(const Domain::Position &pos,
                                         uint8_t grp) const noexcept {
    return {group_ids, grp, depth_keys,
            depth_keys ? packTileDepthKey(pos.x, pos.y, pos.z) : uint32_t{0u}};
  }

  void visitSimpleGround(const Domain::Tile &tile, const Domain::Position &pos,
                         const Domain::ItemType *g_type, uint32_t g_sprite_id,
                         float sx, float sy, RasterStage stage) {
    if (sx + 32.0f <= full_min_xf || sx >= full_max_xf ||
        sy + 32.0f <= full_min_yf || sy >= full_max_yf) {
      return;
    }
    const EntityId gid(pos, Domain::Selection::EntityType::Ground, 0u);
    const SilhouetteMaskRole role =
        in.classify_fn(gid, g_type, tile.getGround(), in.user_data);
    if (role == SilhouetteMaskRole::Ignore) return;
    if (stage == RasterStage::TargetsOnly && role != SilhouetteMaskRole::Target) {
      return;
    }
    if (stage == RasterStage::NonTargetsOnly && role == SilhouetteMaskRole::Target) {
      return;
    }
    const int pl = static_cast<int>(std::lround(sx));
    const int pt = static_cast<int>(std::lround(sy));
    if (role != SilhouetteMaskRole::Target) {
      if (t_max_x < t_min_x || t_max_y < t_min_y) return;
      const int ox = pl - layout.full_min_x, oy = pt - layout.full_min_y;
      const int cx0 = std::max(t_min_x, std::max(0, ox / layout.step));
      const int cy0 = std::max(t_min_y, std::max(0, oy / layout.step));
      const int cx1 = std::min(
          t_max_x + 1, std::min(layout.full_w, (ox + 32 + layout.step - 1) / layout.step));
      const int cy1 = std::min(
          t_max_y + 1, std::min(layout.full_h, (oy + 32 + layout.step - 1) / layout.step));
      if (cx0 >= cx1 || cy0 >= cy1 || !target_grid.hasAnyTargetInRect(cx0, cy0, cx1, cy1)) {
        return;
      }
    }
    const auto view = view_cache.get(alpha_cache, g_sprite_id);
    if (!view.isValid()) {
      had_missing_masks = true;
      return;
    }
    if (view.empty) return;
    if (role == SilhouetteMaskRole::Target) {
      recordTargetFloor(pos.z);
    }
    if (view.all_opaque) {
      const uint8_t val = (role == SilhouetteMaskRole::SurfaceCutout) ? 0u : 2u;
      const bool is_sel = (role == SilhouetteMaskRole::Target);
      const uint8_t grp =
          is_sel ? resolveGroupId(gid, g_type, tile.getGround()) : 0u;
      rasterizeOpaquePart(pl, pt, 32, 32, layout.full_min_x, layout.full_min_y,
                          layout.full_w, layout.full_h, layout.step, sel_radius,
                          is_sel, val, mask, target_grid, t_min_x, t_min_y,
                          t_max_x, t_max_y, makeMeta(pos, grp));
      return;
    }
    const Rendering::SpritePartRect single{g_sprite_id, sx, sy, 32.0f, 32.0f, 32u, 32u};
    const uint8_t grp = (role == SilhouetteMaskRole::Target)
                            ? resolveGroupId(gid, g_type, tile.getGround())
                            : 0u;
    rasterizePartsRole(std::span<const Rendering::SpritePartRect>(&single, 1),
                       alpha_cache, view_cache, layout.full_min_x, layout.full_min_y,
                       layout.full_w, layout.full_h, layout.step, mask, target_grid,
                       role, t_min_x, t_min_y, t_max_x, t_max_y, had_missing_masks,
                       makeMeta(pos, grp));
  }

  void visitTile(const Domain::Tile &tile, const Domain::Position &pos,
                 float delta_px, RasterStage stage) {
    const float sx = static_cast<float>(pos.x - base_pos.x) * kTileSize - delta_px;
    const float sy = static_cast<float>(pos.y - base_pos.y) * kTileSize - delta_px;
    const Domain::ItemType *g_type = nullptr;
    uint32_t g_sprite_id = 0;
    if (tryResolveSimpleGroundSprite(tile, in.client_data, dims, g_type, g_sprite_id)) {
      visitSimpleGround(tile, pos, g_type, g_sprite_id, sx, sy, stage);
      return;
    }
    bool passed_target =
        (stage != RasterStage::NonTargetsOnly) ||
        !tileHasAnyTarget(tile, pos, in, show_creatures);
    collector.visitTileClassified(
        tile, pos, sx, sy, true,
        [&](const EntityId &id, const Domain::ItemType *type,
            const Domain::Item *item) {
          const SilhouetteMaskRole raw =
              in.classify_fn(id, type, item, in.user_data);
          if (stage == RasterStage::TargetsOnly) {
            return (raw == SilhouetteMaskRole::Target)
                       ? SilhouetteMaskRole::Target
                       : SilhouetteMaskRole::Ignore;
          }
          if (stage == RasterStage::NonTargetsOnly) {
            if (raw == SilhouetteMaskRole::Target) {
              passed_target = true;
              return SilhouetteMaskRole::Ignore;
            }
            return passed_target ? raw : SilhouetteMaskRole::Ignore;
          }
          return raw;
        },
        [&](const EntityId &, SilhouetteMaskRole role,
            const Domain::ItemType *type, float shift_x, float shift_y,
            float elev, const Rendering::SpriteDimensionsResolver &d) {
          if (role == SilhouetteMaskRole::Ignore) return false;
          if (role == SilhouetteMaskRole::Target) {
            return TilePartCollector::mayItemOverlapAabb(
                type, shift_x, shift_y, elev, full_min_xf, full_min_yf,
                full_max_xf, full_max_yf, &d);
          }
          if (t_max_x < t_min_x || t_max_y < t_min_y) return false;
          const float tx0 = static_cast<float>(layout.full_min_x + t_min_x * layout.step);
          const float ty0 = static_cast<float>(layout.full_min_y + t_min_y * layout.step);
          const float tx1 =
              static_cast<float>(layout.full_min_x + (t_max_x + 1) * layout.step);
          const float ty1 =
              static_cast<float>(layout.full_min_y + (t_max_y + 1) * layout.step);
          return TilePartCollector::mayItemOverlapAabb(
              type, shift_x, shift_y, elev, tx0, ty0, tx1, ty1, &d);
        },
        [&](const EntityId &id, SilhouetteMaskRole role,
            const Domain::ItemType *type, const Domain::Item *item,
            const std::vector<Rendering::SpritePartRect> &parts) {
          if (role == SilhouetteMaskRole::Target && !parts.empty()) {
            recordTargetFloor(pos.z);
          }
          const uint8_t grp = (role == SilhouetteMaskRole::Target)
                                  ? resolveGroupId(id, type, item)
                                  : 0u;
          rasterizePartsRole(parts, alpha_cache, view_cache, layout.full_min_x,
                             layout.full_min_y, layout.full_w, layout.full_h,
                             layout.step, mask, target_grid, role, t_min_x,
                             t_min_y, t_max_x, t_max_y, had_missing_masks,
                             makeMeta(pos, grp));
        });
  }

  void visitOverrideChunk(const UnifiedSilhouetteScratch::ChunkVisit &visit,
                          int32_t world_x, int32_t world_y, int32_t lx0,
                          int32_t ly0, int32_t lx1, int32_t ly1, int16_t z,
                          float delta_px, RasterStage stage) {
    const int start_diag = lx0 + ly0, end_diag = (lx1 - 1) + (ly1 - 1);
    for (int diag = start_diag; diag <= end_diag; ++diag) {
      const int ix_min = std::max<int>(lx0, diag - (ly1 - 1));
      const int ix_max = std::min<int>(lx1 - 1, diag - ly0);
      for (int ix = ix_min; ix <= ix_max; ++ix) {
        const int iy = diag - ix;
        const int32_t wx = world_x + ix, wy = world_y + iy;
        const Domain::TileOverrideView view = in.tile_override->resolveOverride(wx, wy, z);
        if (view.kind == Domain::TileOverrideKind::Delete) continue;
        if (view.kind == Domain::TileOverrideKind::Replace) {
          if (view.tile) visitTile(*view.tile, {wx, wy, z}, delta_px, stage);
          continue;
        }
        if (visit.chunk) {
          if (const Domain::Tile *tile = visit.chunk->getTileUnsafe(ix, iy)) {
            visitTile(*tile, {wx, wy, z}, delta_px, stage);
          }
        }
      }
    }
  }
};

void buildFloorChunkVisits(const UnifiedSilhouetteInput &in, int32_t tx_min,
                           int32_t ty_min, int32_t tx_max, int32_t ty_max,
                           int16_t z, UnifiedSilhouetteScratch &sc) {
  auto &chunks = sc.chunks;
  auto &override_chunks = sc.override_chunks;
  auto &chunk_visits = sc.chunk_visits;
  chunks.clear();
  in.map->getVisibleChunks(tx_min, ty_min, tx_max, ty_max, z, chunks);
  chunk_visits.clear();
  for (const Domain::Chunk *c : chunks) {
    if (!c || c->isEmpty()) continue;
    const int32_t cx = Domain::floorDivChunk(c->world_x);
    const int32_t cy = Domain::floorDivChunk(c->world_y);
    const bool has_ov =
        in.tile_override && in.tile_override->hasOverridesInChunk(cx, cy, z);
    chunk_visits.push_back({c, cx, cy, has_ov});
  }
  if (in.tile_override) {
    const int32_t min_cx = Domain::floorDivChunk(tx_min);
    const int32_t max_cx = Domain::floorDivChunk(tx_max);
    const int32_t min_cy = Domain::floorDivChunk(ty_min);
    const int32_t max_cy = Domain::floorDivChunk(ty_max);
    override_chunks.clear();
    in.tile_override->collectOverrideChunks(min_cx, min_cy, max_cx, max_cy, z,
                                            override_chunks);
    for (const auto &[ocx, ocy] : override_chunks) {
      if (ocx < min_cx || ocx > max_cx || ocy < min_cy || ocy > max_cy) continue;
      chunk_visits.push_back({nullptr, ocx, ocy, true});
    }
  }
  if (chunk_visits.empty()) return;
  // Shared diagonal painter order (cx + cy, cx); real chunk sorts ahead of
  // virtual duplicate so in-place dedup preserves the real Chunk pointer.
  std::sort(chunk_visits.begin(), chunk_visits.end(),
            [](const auto &a, const auto &b) {
              if (a.cx != b.cx || a.cy != b.cy) {
                return chunkDiagonalBefore(a.cx, a.cy, b.cx, b.cy);
              }
              return (a.chunk != nullptr) && (b.chunk == nullptr);
            });
  if (!in.tile_override) return;
  size_t unique_count = 0u;
  for (size_t i = 0u; i < chunk_visits.size(); ++i) {
    if (unique_count > 0u &&
        chunk_visits[unique_count - 1u].cx == chunk_visits[i].cx &&
        chunk_visits[unique_count - 1u].cy == chunk_visits[i].cy) {
      chunk_visits[unique_count - 1u].has_override =
          chunk_visits[unique_count - 1u].has_override || chunk_visits[i].has_override;
    } else {
      chunk_visits[unique_count++] = chunk_visits[i];
    }
  }
  chunk_visits.resize(unique_count);
}

void rasterizeFloorRange(FloorRasterizer &rz, int16_t from_z, int16_t to_z,
                         float active_off, int eff_search_range,
                         RasterStage stage, UnifiedSilhouetteScratch &sc) {
  const auto &in = rz.in;
  const auto &layout = rz.layout;
  for (int16_t z = from_z; z >= to_z; --z) {
    const float delta_px =
        Rendering::FloorIterator::getFloorOffset(in.active_floor, z) - active_off;
    if (stage != RasterStage::NonTargetsOnly) {
      for (const Domain::Position &pos : in.synthetic_solid_tiles) {
        if (pos.z != z) continue;
        rz.recordTargetFloor(pos.z);
        rasterizeSolidRect(
            static_cast<int>(std::lround(
                static_cast<float>(pos.x - rz.base_pos.x) * kTileSize - delta_px)),
            static_cast<int>(std::lround(
                static_cast<float>(pos.y - rz.base_pos.y) * kTileSize - delta_px)),
            32, 32, layout.full_min_x, layout.full_min_y, layout.full_w,
            layout.full_h, layout.step, rz.mask, rz.target_grid, 1u, rz.t_min_x,
            rz.t_min_y, rz.t_max_x, rz.t_max_y, rz.makeMeta(pos, 1u));
      }
    }
    int32_t tx_min =
        rz.base_pos.x +
        static_cast<int32_t>(std::floor((layout.full_min_x + delta_px) / kTileSize)) - 1;
    int32_t tx_max =
        rz.base_pos.x +
        static_cast<int32_t>(std::floor((layout.full_max_x - 1 + delta_px) / kTileSize)) +
        eff_search_range;
    int32_t ty_min =
        rz.base_pos.y +
        static_cast<int32_t>(std::floor((layout.full_min_y + delta_px) / kTileSize)) - 1;
    int32_t ty_max =
        rz.base_pos.y +
        static_cast<int32_t>(std::floor((layout.full_max_y - 1 + delta_px) / kTileSize)) +
        eff_search_range;
    clampMapXY(*in.map, tx_min, tx_max, ty_min, ty_max);
    if (tx_min > tx_max || ty_min > ty_max) continue;

    buildFloorChunkVisits(in, tx_min, ty_min, tx_max, ty_max, z, sc);
    for (const auto &visit : sc.chunk_visits) {
      if (in.chunk_has_target_fn &&
          (stage == RasterStage::TargetsOnly || rz.t_max_x < rz.t_min_x) &&
          !in.chunk_has_target_fn(visit.cx, visit.cy, z, in.user_data)) {
        continue;
      }
      const int32_t wx = visit.cx * Domain::Chunk::SIZE;
      const int32_t wy = visit.cy * Domain::Chunk::SIZE;
      const int32_t lx0 = std::max(0, tx_min - wx), ly0 = std::max(0, ty_min - wy);
      const int32_t lx1 = std::min(Domain::Chunk::SIZE, tx_max - wx + 1);
      const int32_t ly1 = std::min(Domain::Chunk::SIZE, ty_max - wy + 1);
      if (lx0 >= lx1 || ly0 >= ly1) continue;
      if (!visit.has_override) {
        if (visit.chunk) {
          visit.chunk->forEachTileDiagonalInRegion(
              lx0, ly0, lx1, ly1, [&](const Domain::Tile *tile, int ix, int iy) {
                if (tile) rz.visitTile(*tile, {wx + ix, wy + iy, z}, delta_px, stage);
              });
        }
        continue;
      }
      rz.visitOverrideChunk(visit, wx, wy, lx0, ly0, lx1, ly1, z, delta_px, stage);
    }
  }
}

void rasterizeFloors(FloorRasterizer &rz, int16_t vis_bottom_z,
                     float active_off, int eff_search_range,
                     UnifiedSilhouetteScratch &sc) {
  const auto &in = rz.in;
  const auto &layout = rz.layout;
  if (layout.morph_rad <= 0) {
    rasterizeFloorRange(rz, vis_bottom_z, in.front_z, active_off,
                        eff_search_range, RasterStage::All, sc);
    return;
  }

  // Stage 1: Rasterize Targets only across all visible floors.
  rasterizeFloorRange(rz, vis_bottom_z, in.front_z, active_off,
                      eff_search_range, RasterStage::TargetsOnly, sc);
  if (rz.t_max_x < rz.t_min_x || rz.t_max_y < rz.t_min_y || !rz.has_target_z) {
    return;
  }

  // Stage 2: Exact separable morphological closing on the Target mask.
  // Designed for single-floor targets (e.g. CarpetBrush); if multi-floor
  // targets ever request closing, sealed gap depth keys stamp `close_z`
  // (deepest target floor clamped to visible range) and Stage 3 occludes
  // [close_z..front_z].
  const int16_t close_z = std::clamp(rz.max_target_z, in.front_z, vis_bottom_z);
  const float target_delta_px =
      Rendering::FloorIterator::getFloorOffset(in.active_floor, close_z) -
      active_off;
  closeTargetMask(CloseTargetMaskParams{
      .mask = &rz.mask,
      .full_w = layout.full_w,
      .full_h = layout.full_h,
      .rad = layout.morph_rad,
      .t_min_x = rz.t_min_x,
      .t_min_y = rz.t_min_y,
      .t_max_x = rz.t_max_x,
      .t_max_y = rz.t_max_y,
      .group_ids = rz.group_ids,
      .fill_group_id = 1u,
      .depth_keys = rz.depth_keys,
      .full_min_x = layout.full_min_x,
      .full_min_y = layout.full_min_y,
      .step = layout.step,
      .base_pos = rz.base_pos,
      .delta_px = target_delta_px,
      .target_z = close_z,
      .scratch = &sc.morphology_scratch,
  });
  rz.target_grid.markRect(rz.t_min_x, rz.t_min_y, rz.t_max_x + 1,
                          rz.t_max_y + 1);

  // Stage 3: Strict 2.5D painter occlusion from close_z up to front_z.
  rasterizeFloorRange(rz, close_z, in.front_z, active_off, eff_search_range,
                      RasterStage::NonTargetsOnly, sc);
}

} // namespace

bool UnifiedSilhouetteMask::build(const UnifiedSilhouetteInput &in,
                                  UnifiedSilhouetteResult &out,
                                  UnifiedSilhouetteScratch *scratch) {
  out.resetForBuild();
  if (!in.map || !in.pick_ctx || !in.pick_ctx->sprite_manager || !in.classify_fn) {
    return false;
  }
  const int eff_search_range = std::clamp(in.search_range, 4, 8);
  const int16_t vis_bottom_z =
      static_cast<int16_t>(std::max<int>(in.back_z, in.base_origin.z));
  const auto &alpha_cache = in.pick_ctx->sprite_manager->getAlphaMaskCache();
  const auto dims =
      TilePartCollector::makeDimsResolver(in.client_data, in.pick_ctx->sprite_manager, nullptr);
  const bool show_creatures =
      in.pick_ctx->view_settings ? in.pick_ctx->view_settings->show_creatures
                                 : true;
  TilePartCollector collector(in.client_data, &alpha_cache, *in.pick_ctx, dims,
                              show_creatures);

  const Domain::Position base_pos{in.base_origin.x, in.base_origin.y, in.active_floor};
  const float active_off =
      Rendering::FloorIterator::getFloorOffset(in.active_floor, in.active_floor);
  PixelBounds bounds;
  if (!computeTargetBounds(in, base_pos, vis_bottom_z, active_off, dims,
                           collector, bounds)) {
    return false;
  }
  MaskGridLayout layout;
  if (!computeGridLayout(in, bounds, layout)) return false;

  UnifiedSilhouetteScratch local_scratch;
  UnifiedSilhouetteScratch &sc = scratch ? *scratch : local_scratch;
  auto &mask = scratch ? scratch->raw_mask : out.scratch_raw_mask;
  const size_t full_cells = static_cast<size_t>(layout.full_w) * layout.full_h;
  mask.assign(full_cells, 0u);
  uint8_t *group_ids_ptr = nullptr;
  if (in.classify_group_fn != nullptr) {
    sc.group_ids.assign(full_cells, 0u);
    group_ids_ptr = sc.group_ids.data();
  }
  uint32_t *depth_keys_ptr = nullptr;
  if (in.cutout_same_diag_ne_occluders) {
    sc.depth_keys.assign(full_cells, 0u);
    depth_keys_ptr = sc.depth_keys.data();
  }
  TargetBlockGrid target_grid;
  target_grid.blocks.swap(sc.target_blocks);
  target_grid.reset(layout.full_w, layout.full_h);
  int t_min_x = layout.full_w, t_min_y = layout.full_h, t_max_x = -1, t_max_y = -1;
  bool had_missing_masks = false;

  FloorRasterizer rz{
      in, base_pos, layout, dims, alpha_cache, collector, mask, target_grid,
      {}, t_min_x, t_min_y, t_max_x, t_max_y, had_missing_masks,
      static_cast<float>(layout.full_min_x), static_cast<float>(layout.full_min_y),
      static_cast<float>(layout.full_max_x), static_cast<float>(layout.full_max_y),
      (layout.step > 1) ? std::min(layout.step / 2, 3) : 0,
      group_ids_ptr, depth_keys_ptr, show_creatures, false, Config::Map::MIN_FLOOR,
  };
  rasterizeFloors(rz, vis_bottom_z, active_off, eff_search_range, sc);

  target_grid.blocks.swap(sc.target_blocks);
  out.had_missing_masks = had_missing_masks;
  if (t_max_x < t_min_x || t_max_y < t_min_y) return false;
  out.mask.origin = base_pos;
  buildPackedAndSegments(
      mask, layout.full_w, layout.full_h, layout.guard, layout.guard,
      layout.out_w, layout.out_h, layout.out_min_x, layout.out_min_y, layout.step,
      in.extract_cpu_segments, in.build_hatch,
      SpriteContourBuilder::computeHatchPeriodPx(in.pick_ctx->zoom), out,
      &sc, group_ids_ptr);
  return out.mask.isValid();
}

} // namespace MapEditor::AppLogic
