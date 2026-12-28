#include "UnifiedSilhouetteMask.h"

#include "Application/Selection/MagicWandPreviewContour.h"
#include "Application/Selection/SpriteContourBuilder.h"
#include "Application/Selection/TilePartCollector.h"
#include "Application/Selection/UnifiedSilhouetteRaster.h"
#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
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
  [[nodiscard]] bool valid() const noexcept {
    return min_x < max_x && min_y < max_y;
  }
};

struct MaskGridLayout {
  int step = 1;
  int guard = 0;
  int out_min_x = 0;
  int out_min_y = 0;
  int out_w = 0;
  int out_h = 0;
  int full_min_x = 0;
  int full_min_y = 0;
  int full_max_x = 0;
  int full_max_y = 0;
  int full_w = 0;
  int full_h = 0;
};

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
  for (const Domain::Position &pos : in.seed_tiles) {
    if (pos.z < in.front_z || pos.z > vis_bottom_z) {
      continue;
    }
    const float delta_px =
        Rendering::FloorIterator::getFloorOffset(in.active_floor, pos.z) -
        active_off;
    const float sx =
        static_cast<float>(pos.x - base_pos.x) * kTileSize - delta_px;
    const float sy =
        static_cast<float>(pos.y - base_pos.y) * kTileSize - delta_px;
    if (in.has_viewport_clip_px &&
        (sx + 160.0f < in.clip_min_x || sx - 160.0f > in.clip_max_x ||
         sy + 160.0f < in.clip_min_y || sy - 160.0f > in.clip_max_y)) {
      continue;
    }
    const Domain::Tile *tile = in.map->getTile(pos);
    if (!tile) {
      continue;
    }
    const Domain::ItemType *g_type = nullptr;
    uint32_t g_sprite_id = 0;
    if (tryResolveSimpleGroundSprite(*tile, in.client_data, dims, g_type,
                                     g_sprite_id)) {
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
            const Domain::ItemType *type, float shift_x, float shift_y,
            float /*elev*/, const Rendering::SpriteDimensionsResolver &d) {
          if (role != SilhouetteMaskRole::Target) {
            return false;
          }
          if (id.type == Domain::Selection::EntityType::Ground && type &&
              type->width <= 1 && type->height <= 1 &&
              type->draw_offset_x == 0 && type->draw_offset_y == 0 &&
              type->elevationPixels() == 0u && type->frames <= 1 &&
              type->pattern_x <= 1 && type->pattern_y <= 1 &&
              type->pattern_z <= 1 && type->layers <= 1 &&
              type->sprite_ids.size() == 1 && type->sprite_ids[0] != 0) {
            const auto [pw, ph] = d.resolve(type->sprite_ids[0]);
            if (pw == 32u && ph == 32u) {
              const int l = static_cast<int>(std::lround(shift_x));
              const int t = static_cast<int>(std::lround(shift_y));
              bounds.include(l, t, l + 32, t + 32);
              return false;
            }
          }
          return true;
        },
        [&](const EntityId & /*id*/, SilhouetteMaskRole /*role*/,
            const Domain::ItemType * /*type*/, const Domain::Item * /*item*/,
            const std::vector<Rendering::SpritePartRect> &parts) {
          for (const auto &p : parts) {
            if (p.spriteId == 0 || p.texW == 0 || p.texH == 0) {
              continue;
            }
            const int l = static_cast<int>(std::lround(p.left));
            const int t = static_cast<int>(std::lround(p.top));
            bounds.include(l, t, l + static_cast<int>(p.texW),
                           t + static_cast<int>(p.texH));
          }
        });
  }
  for (const Domain::Position &pos : in.synthetic_solid_tiles) {
    if (pos.z < in.front_z || pos.z > vis_bottom_z) {
      continue;
    }
    const float delta_px =
        Rendering::FloorIterator::getFloorOffset(in.active_floor, pos.z) -
        active_off;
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
  int out_min_x = bounds.min_x;
  int out_min_y = bounds.min_y;
  int out_max_x = bounds.max_x;
  int out_max_y = bounds.max_y;
  bool clipped = false;
  if (in.has_viewport_clip_px) {
    out_min_x = std::max(out_min_x, in.clip_min_x);
    out_min_y = std::max(out_min_y, in.clip_min_y);
    out_max_x = std::min(out_max_x, in.clip_max_x);
    out_max_y = std::min(out_max_y, in.clip_max_y);
    if (out_min_x >= out_max_x || out_min_y >= out_max_y) {
      return false;
    }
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
  int step = MagicWandPreviewContour::computeMaskStep(in.pick_ctx->zoom);
  const bool use_zoomed_budget = in.has_viewport_clip_px &&
                                 !in.disallow_downsample &&
                                 in.pick_ctx->zoom < 0.95f;
  const int max_dim = use_zoomed_budget
                          ? MagicWandPreviewContour::kMaxUnifiedMaskDim
                          : UnifiedSilhouetteMask::kMaxMaskDim;
  const size_t max_pixels =
      use_zoomed_budget ? MagicWandPreviewContour::kMaxUnifiedMaskPixels
                        : UnifiedSilhouetteMask::kMaxMaskPixels;
  auto dimFor = [](int d, int s) noexcept { return (d + s - 1) / s; };
  while (step < 32) {
    const int mw = dimFor(out_world_w, step);
    const int mh = dimFor(out_world_h, step);
    if (mw <= max_dim && mh <= max_dim &&
        static_cast<size_t>(mw) * mh <= max_pixels) {
      break;
    }
    ++step;
  }
  layout.step = step;
  layout.guard = clipped ? 1 : 0;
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
  return layout.out_w > 0 && layout.out_h > 0 &&
         layout.full_w <= UnifiedSilhouetteMask::kMaxMaskDim + 2 &&
         layout.full_h <= UnifiedSilhouetteMask::kMaxMaskDim + 2;
}

void rasterizeFloors(const UnifiedSilhouetteInput &in,
                     const Domain::Position &base_pos, int16_t vis_bottom_z,
                     float active_off, int eff_search_range,
                     const MaskGridLayout &layout,
                     const Rendering::SpriteDimensionsResolver &dims,
                     const Rendering::SpriteAlphaMaskCache &alpha_cache,
                     TilePartCollector &collector, std::vector<uint8_t> &mask,
                     TargetBlockGrid &target_grid, int &t_min_x, int &t_min_y,
                     int &t_max_x, int &t_max_y, bool &had_missing_masks) {
  const float full_min_xf = static_cast<float>(layout.full_min_x);
  const float full_min_yf = static_cast<float>(layout.full_min_y);
  const float full_max_xf = static_cast<float>(layout.full_max_x);
  const float full_max_yf = static_cast<float>(layout.full_max_y);
  const int sel_radius = (layout.step > 1) ? std::min(layout.step / 2, 3) : 0;
  RasterViewCache view_cache;

  auto visitTileRaster = [&](const Domain::Tile &tile,
                             const Domain::Position &pos, float delta_px) {
    const float sx =
        static_cast<float>(pos.x - base_pos.x) * kTileSize - delta_px;
    const float sy =
        static_cast<float>(pos.y - base_pos.y) * kTileSize - delta_px;
    const Domain::ItemType *g_type = nullptr;
    uint32_t g_sprite_id = 0;
    if (tryResolveSimpleGroundSprite(tile, in.client_data, dims, g_type,
                                     g_sprite_id)) {
      if (sx + 32.0f <= full_min_xf || sx >= full_max_xf ||
          sy + 32.0f <= full_min_yf || sy >= full_max_yf) {
        return;
      }
      const EntityId gid(pos, Domain::Selection::EntityType::Ground, 0u);
      const SilhouetteMaskRole role =
          in.classify_fn(gid, g_type, tile.getGround(), in.user_data);
      if (role == SilhouetteMaskRole::Ignore) {
        return;
      }
      const int pl = static_cast<int>(std::lround(sx));
      const int pt = static_cast<int>(std::lround(sy));
      if (role != SilhouetteMaskRole::Target) {
        if (t_max_x < t_min_x || t_max_y < t_min_y) {
          return;
        }
        const int ox = pl - layout.full_min_x;
        const int oy = pt - layout.full_min_y;
        const int cx0 = std::max(t_min_x, std::max(0, ox / layout.step));
        const int cy0 = std::max(t_min_y, std::max(0, oy / layout.step));
        const int cx1 =
            std::min(t_max_x + 1,
                     std::min(layout.full_w, (ox + 32 + layout.step - 1) / layout.step));
        const int cy1 =
            std::min(t_max_y + 1,
                     std::min(layout.full_h, (oy + 32 + layout.step - 1) / layout.step));
        if (cx0 >= cx1 || cy0 >= cy1 ||
            !target_grid.hasAnyTargetInRect(cx0, cy0, cx1, cy1)) {
          return;
        }
      }
      const auto view = view_cache.get(alpha_cache, g_sprite_id);
      if (!view.isValid()) {
        had_missing_masks = true;
        return;
      }
      if (view.empty) {
        return;
      }
      if (view.all_opaque) {
        const bool is_sel = (role == SilhouetteMaskRole::Target);
        const uint8_t val =
            (role == SilhouetteMaskRole::SurfaceCutout) ? 0u : 2u;
        rasterizeOpaquePart(pl, pt, 32, 32, layout.full_min_x,
                            layout.full_min_y, layout.full_w, layout.full_h,
                            layout.step, sel_radius, is_sel, val, mask,
                            target_grid, t_min_x, t_min_y, t_max_x, t_max_y);
        return;
      }
      const Rendering::SpritePartRect single{g_sprite_id, sx, sy, 32.0f, 32.0f,
                                             32u, 32u};
      rasterizePartsRole(std::span<const Rendering::SpritePartRect>(&single, 1),
                         alpha_cache, view_cache, layout.full_min_x,
                         layout.full_min_y, layout.full_w, layout.full_h,
                         layout.step, mask, target_grid, role, t_min_x, t_min_y,
                         t_max_x, t_max_y, had_missing_masks);
      return;
    }
    collector.visitTileClassified(
        tile, pos, sx, sy, true,
        [&](const EntityId &id, const Domain::ItemType *type,
            const Domain::Item *item) {
          return in.classify_fn(id, type, item, in.user_data);
        },
        [&](const EntityId & /*id*/, SilhouetteMaskRole role,
            const Domain::ItemType *type, float shift_x, float shift_y,
            float elev, const Rendering::SpriteDimensionsResolver &d) {
          if (role == SilhouetteMaskRole::Ignore) {
            return false;
          }
          if (role == SilhouetteMaskRole::Target) {
            return TilePartCollector::mayItemOverlapAabb(
                type, shift_x, shift_y, elev, full_min_xf, full_min_yf,
                full_max_xf, full_max_yf, &d);
          }
          if (t_max_x < t_min_x || t_max_y < t_min_y) {
            return false;
          }
          const float targ_min_x =
              static_cast<float>(layout.full_min_x + t_min_x * layout.step);
          const float targ_min_y =
              static_cast<float>(layout.full_min_y + t_min_y * layout.step);
          const float targ_max_x =
              static_cast<float>(layout.full_min_x + (t_max_x + 1) * layout.step);
          const float targ_max_y =
              static_cast<float>(layout.full_min_y + (t_max_y + 1) * layout.step);
          return TilePartCollector::mayItemOverlapAabb(
              type, shift_x, shift_y, elev, targ_min_x, targ_min_y, targ_max_x,
              targ_max_y, &d);
        },
        [&](const EntityId & /*id*/, SilhouetteMaskRole role,
            const Domain::ItemType * /*type*/, const Domain::Item * /*item*/,
            const std::vector<Rendering::SpritePartRect> &parts) {
          rasterizePartsRole(parts, alpha_cache, view_cache, layout.full_min_x,
                             layout.full_min_y, layout.full_w, layout.full_h,
                             layout.step, mask, target_grid, role, t_min_x,
                             t_min_y, t_max_x, t_max_y, had_missing_masks);
        });
  };

  std::vector<Domain::Chunk *> chunks;
  for (int16_t z = vis_bottom_z; z >= in.front_z; --z) {
    const float delta_px =
        Rendering::FloorIterator::getFloorOffset(in.active_floor, z) -
        active_off;
    for (const Domain::Position &pos : in.synthetic_solid_tiles) {
      if (pos.z != z) {
        continue;
      }
      rasterizeSolidRect(
          static_cast<int>(std::lround(
              static_cast<float>(pos.x - base_pos.x) * kTileSize - delta_px)),
          static_cast<int>(std::lround(
              static_cast<float>(pos.y - base_pos.y) * kTileSize - delta_px)),
          32, 32, layout.full_min_x, layout.full_min_y, layout.full_w,
          layout.full_h, layout.step, mask, target_grid, 1u, t_min_x, t_min_y,
          t_max_x, t_max_y);
    }
    int32_t tx_min =
        base_pos.x +
        static_cast<int32_t>(std::floor((layout.full_min_x + delta_px) / kTileSize)) -
        1;
    int32_t tx_max =
        base_pos.x +
        static_cast<int32_t>(
            std::floor((layout.full_max_x - 1 + delta_px) / kTileSize)) +
        eff_search_range;
    int32_t ty_min =
        base_pos.y +
        static_cast<int32_t>(std::floor((layout.full_min_y + delta_px) / kTileSize)) -
        1;
    int32_t ty_max =
        base_pos.y +
        static_cast<int32_t>(
            std::floor((layout.full_max_y - 1 + delta_px) / kTileSize)) +
        eff_search_range;
    clampMapXY(*in.map, tx_min, tx_max, ty_min, ty_max);
    if (tx_min > tx_max || ty_min > ty_max) {
      continue;
    }

    chunks.clear();
    in.map->getVisibleChunks(tx_min, ty_min, tx_max, ty_max, z, chunks);
    std::sort(chunks.begin(), chunks.end(),
              [](const Domain::Chunk *a, const Domain::Chunk *b) {
                if (!a || !b) {
                  return a != nullptr;
                }
                const int32_t sa = a->world_x + a->world_y;
                const int32_t sb = b->world_x + b->world_y;
                return (sa != sb) ? (sa < sb) : (a->world_x < b->world_x);
              });
    for (const Domain::Chunk *c : chunks) {
      if (!c || c->isEmpty()) {
        continue;
      }
      const int32_t lx0 = std::max(0, tx_min - c->world_x);
      const int32_t ly0 = std::max(0, ty_min - c->world_y);
      const int32_t lx1 =
          std::min(Domain::Chunk::SIZE, tx_max - c->world_x + 1);
      const int32_t ly1 =
          std::min(Domain::Chunk::SIZE, ty_max - c->world_y + 1);
      c->forEachTileDiagonalInRegion(
          lx0, ly0, lx1, ly1, [&](const Domain::Tile *tile, int ix, int iy) {
            if (tile) {
              visitTileRaster(*tile, {c->world_x + ix, c->world_y + iy, z},
                              delta_px);
            }
          });
    }
  }
}

} // namespace

bool UnifiedSilhouetteMask::build(const UnifiedSilhouetteInput &in,
                                  UnifiedSilhouetteResult &out) {
  out.resetForBuild();
  if (!in.map || !in.pick_ctx || !in.pick_ctx->sprite_manager ||
      !in.classify_fn) {
    return false;
  }
  const int eff_search_range = std::clamp(in.search_range, 4, 8);
  const int16_t vis_bottom_z =
      static_cast<int16_t>(std::max<int>(in.back_z, in.base_origin.z));
  const auto &alpha_cache = in.pick_ctx->sprite_manager->getAlphaMaskCache();
  const auto dims = TilePartCollector::makeDimsResolver(
      in.client_data, in.pick_ctx->sprite_manager, nullptr);

  TilePartCollector collector(
      in.client_data, &alpha_cache, *in.pick_ctx, dims,
      in.pick_ctx->view_settings ? in.pick_ctx->view_settings->show_creatures
                                 : true);

  const Domain::Position base_pos{in.base_origin.x, in.base_origin.y,
                                  in.active_floor};
  const float active_off =
      Rendering::FloorIterator::getFloorOffset(in.active_floor, in.active_floor);
  PixelBounds bounds;
  if (!computeTargetBounds(in, base_pos, vis_bottom_z, active_off, dims,
                           collector, bounds)) {
    return false;
  }
  MaskGridLayout layout;
  if (!computeGridLayout(in, bounds, layout)) {
    return false;
  }

  auto &mask = out.scratch_raw_mask;
  mask.assign(static_cast<size_t>(layout.full_w) * layout.full_h, 0u);
  TargetBlockGrid target_grid;
  target_grid.reset(layout.full_w, layout.full_h);
  int t_min_x = layout.full_w;
  int t_min_y = layout.full_h;
  int t_max_x = -1;
  int t_max_y = -1;
  bool had_missing_masks = false;

  rasterizeFloors(in, base_pos, vis_bottom_z, active_off, eff_search_range,
                  layout, dims, alpha_cache, collector, mask, target_grid,
                  t_min_x, t_min_y, t_max_x, t_max_y, had_missing_masks);

  out.had_missing_masks = had_missing_masks;
  if (t_max_x < t_min_x || t_max_y < t_min_y) {
    return false;
  }
  out.mask.origin = base_pos;
  buildPackedAndSegments(
      mask, layout.full_w, layout.full_h, layout.guard, layout.guard,
      layout.out_w, layout.out_h, layout.out_min_x, layout.out_min_y,
      layout.step, in.extract_cpu_segments, in.build_hatch,
      SpriteContourBuilder::computeHatchPeriodPx(in.pick_ctx->zoom), out);
  return out.mask.isValid();
}

} // namespace MapEditor::AppLogic
