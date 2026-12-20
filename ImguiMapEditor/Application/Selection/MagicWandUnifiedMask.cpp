#include "MagicWandUnifiedMask.h"
#include "Application/Selection/MagicWandPreviewContour.h"
#include "Application/Selection/MagicWandSelector.h"
#include "Application/Selection/SpriteContourBuilder.h"
#include "Application/Selection/TilePartCollector.h"
#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>
#include <utility>
#include <vector>

namespace MapEditor::AppLogic {

using Domain::Selection::EntityId;
using Domain::Selection::EntityIdHash;

namespace {

constexpr float kTileSize = Config::Rendering::TILE_SIZE;

void rasterizeParts(const std::vector<Rendering::SpritePartRect> &parts,
                    const Rendering::SpriteAlphaMaskCache &cache, int min_x,
                    int min_y, int mask_w, int mask_h, int step,
                    std::vector<uint8_t> &mask, bool is_selected,
                    int &tight_min_x, int &tight_min_y, int &tight_max_x,
                    int &tight_max_y) {
  const int sel_radius = (step > 1) ? std::min(step / 2, 3) : 0;
  for (const auto &p : parts) {
    if (p.spriteId == 0 || p.texW == 0 || p.texH == 0 ||
        !cache.hasMask(p.spriteId)) {
      continue;
    }
    const int part_left = static_cast<int>(std::lround(p.left));
    const int part_top = static_cast<int>(std::lround(p.top));
    const int ox = part_left - min_x;
    const int oy = part_top - min_y;
    const int pw = static_cast<int>(p.texW);
    const int ph = static_cast<int>(p.texH);
    const int cx0 = std::max(0, ox / step);
    const int cy0 = std::max(0, oy / step);
    const int cx1 = std::min(mask_w, (ox + pw + step - 1) / step);
    const int cy1 = std::min(mask_h, (oy + ph + step - 1) / step);
    if (cx0 >= cx1 || cy0 >= cy1) continue;

    for (int my = cy0; my < cy1; ++my) {
      const size_t row = static_cast<size_t>(my) * static_cast<size_t>(mask_w);
      const int py = (step == 1) ? (my - oy) : (my * step + step / 2 - oy);
      if (step > 1 && (py < -sel_radius || py >= ph + sel_radius)) continue;
      for (int mx = cx0; mx < cx1; ++mx) {
        const size_t idx = row + static_cast<size_t>(mx);
        if (!is_selected && mask[idx] != 1u) continue;
        const int px = (step == 1) ? (mx - ox) : (mx * step + step / 2 - ox);
        const bool opaque =
            (is_selected && sel_radius > 0)
                ? cache.isPixelOpaqueInRadius(p.spriteId, px, py, sel_radius)
                : cache.isPixelOpaque(p.spriteId, px, py);
        if (!opaque) continue;
        if (is_selected) {
          mask[idx] = 1u;
          tight_min_x = std::min(tight_min_x, mx);
          tight_min_y = std::min(tight_min_y, my);
          tight_max_x = std::max(tight_max_x, mx);
          tight_max_y = std::max(tight_max_y, my);
        } else {
          mask[idx] = 2u;
        }
      }
    }
  }
}

void traceMask(const std::vector<uint8_t> &mask, int min_x, int min_y,
               int mask_w, int mask_h, int step, int tight_min_x,
               int tight_min_y, int tight_max_x, int tight_max_y,
               bool build_hatch, int hatch_period_px,
               MagicWandEntitySilhouette &out) {
  auto at = [&](int x, int y) noexcept -> uint8_t {
    if (x < 0 || x >= mask_w || y < 0 || y >= mask_h) return 0u;
    return mask[static_cast<size_t>(y) * static_cast<size_t>(mask_w) +
                static_cast<size_t>(x)];
  };
  auto wx = [&](int cx) noexcept { return static_cast<float>(min_x + cx * step); };
  auto wy = [&](int cy) noexcept { return static_cast<float>(min_y + cy * step); };

  int vis_min_x = mask_w, vis_min_y = mask_h, vis_max_x = -1, vis_max_y = -1;
  for (int y = tight_min_y; y <= tight_max_y; ++y) {
    for (int x = tight_min_x; x <= tight_max_x; ++x) {
      if (at(x, y) == 1u) {
        vis_min_x = std::min(vis_min_x, x);
        vis_min_y = std::min(vis_min_y, y);
        vis_max_x = std::max(vis_max_x, x);
        vis_max_y = std::max(vis_max_y, y);
      }
    }
  }
  if (vis_max_x >= vis_min_x && vis_max_y >= vis_min_y) {
    out.min_local_px = {wx(vis_min_x), wy(vis_min_y)};
    out.max_local_px = {wx(vis_max_x + 1), wy(vis_max_y + 1)};
  } else {
    out.min_local_px = {wx(tight_min_x), wy(tight_min_y)};
    out.max_local_px = {wx(tight_max_x + 1), wy(tight_max_y + 1)};
    return;
  }

  for (int y = vis_min_y; y <= vis_max_y; ++y) {
    int top_s = -1, bot_s = -1;
    for (int x = vis_min_x; x <= vis_max_x + 1; ++x) {
      const bool vis = (x <= vis_max_x) && (at(x, y) == 1u);
      const bool nt = vis && (at(x, y - 1) == 0u);
      const bool nb = vis && (at(x, y + 1) == 0u);
      if (nt && top_s < 0) top_s = x;
      else if (!nt && top_s >= 0) {
        out.contour_segments.push_back({wx(top_s), wy(y), wx(x), wy(y)});
        top_s = -1;
      }
      if (nb && bot_s < 0) bot_s = x;
      else if (!nb && bot_s >= 0) {
        out.contour_segments.push_back({wx(bot_s), wy(y + 1), wx(x), wy(y + 1)});
        bot_s = -1;
      }
    }
  }
  for (int x = vis_min_x; x <= vis_max_x; ++x) {
    int left_s = -1, right_s = -1;
    for (int y = vis_min_y; y <= vis_max_y + 1; ++y) {
      const bool vis = (y <= vis_max_y) && (at(x, y) == 1u);
      const bool nl = vis && (at(x - 1, y) == 0u);
      const bool nr = vis && (at(x + 1, y) == 0u);
      if (nl && left_s < 0) left_s = y;
      else if (!nl && left_s >= 0) {
        out.contour_segments.push_back({wx(x), wy(left_s), wx(x), wy(y)});
        left_s = -1;
      }
      if (nr && right_s < 0) right_s = y;
      else if (!nr && right_s >= 0) {
        out.contour_segments.push_back({wx(x + 1), wy(right_s), wx(x + 1), wy(y)});
        right_s = -1;
      }
    }
  }

  if (!build_hatch) return;
  const int period_cells = std::max(1, (hatch_period_px + step / 2) / step);
  const int s_min = vis_min_x + vis_min_y;
  const int s_max = vis_max_x + vis_max_y;
  const int phase = ((min_x + min_y) / step) % period_cells;
  for (int s = s_min; s <= s_max; ++s) {
    if ((((s + phase) % period_cells) + period_cells) % period_cells != 0) {
      continue;
    }
    const int x_lo = std::max(vis_min_x, s - vis_max_y);
    const int x_hi = std::min(vis_max_x, s - vis_min_y);
    int run_s = -1;
    for (int x = x_lo; x <= x_hi + 1; ++x) {
      bool vis = false;
      if (x <= x_hi) {
        const int y = s - x;
        vis = (y >= vis_min_y && y <= vis_max_y && at(x, y) == 1u);
      }
      if (vis && run_s < 0) run_s = x;
      else if (!vis && run_s >= 0) {
        const int run_e = x - 1;
        out.hatch_segments.push_back(
            {wx(run_s), wy(s - run_s + 1), wx(run_e + 1), wy(s - run_e)});
        run_s = -1;
      }
    }
  }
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

} // namespace

bool MagicWandUnifiedMask::build(
    const Domain::ChunkedMap &map, MagicWandPreview &preview,
    const Services::ClientDataService *client_data,
    const SelectionPickContext &contour_ctx, int16_t active_floor,
    int16_t front_z, int16_t back_z, bool is_ground, int search_range) {
  if (preview.entries.size() > MagicWandPreviewContour::kMaxUnifiedEntries ||
      !contour_ctx.sprite_manager) {
    return false;
  }
  const int eff_search_range = std::clamp(search_range, 4, 8);

  const int16_t vis_bottom_z =
      static_cast<int16_t>(std::max<int>(back_z, preview.origin.z));
  const auto &alpha_cache = contour_ctx.sprite_manager->getAlphaMaskCache();
  std::unordered_set<EntityId, EntityIdHash> selected_set;
  selected_set.reserve(preview.entries.size() * 2u);
  int16_t max_vis_matched_z = -1;
  for (const auto &entry : preview.entries) {
    const int16_t ez = entry.getPosition().z;
    if (ez >= front_z && ez <= vis_bottom_z) {
      selected_set.insert(entry.id);
      max_vis_matched_z = std::max(max_vis_matched_z, ez);
    }
  }
  if (selected_set.empty() || max_vis_matched_z < front_z) {
    return false;
  }

  TilePartCollector collector(
      client_data, &alpha_cache, contour_ctx,
      TilePartCollector::makeDimsResolver(client_data,
                                          contour_ctx.sprite_manager, nullptr),
      contour_ctx.view_settings ? contour_ctx.view_settings->show_creatures
                                : true);

  const Domain::Position base_pos{preview.origin.x, preview.origin.y,
                                  active_floor};
  const float active_off =
      Rendering::FloorIterator::getFloorOffset(active_floor, active_floor);
  int min_x = std::numeric_limits<int>::max();
  int min_y = std::numeric_limits<int>::max();
  int max_x = std::numeric_limits<int>::lowest();
  int max_y = std::numeric_limits<int>::lowest();

  for (const Domain::Position &pos : preview.tiles) {
    if (pos.z < front_z || pos.z > vis_bottom_z) continue;
    const Domain::Tile *tile = map.getTile(pos);
    if (!tile) continue;
    const float delta_px =
        Rendering::FloorIterator::getFloorOffset(active_floor, pos.z) -
        active_off;
    const float sx = static_cast<float>(pos.x - base_pos.x) * kTileSize - delta_px;
    const float sy = static_cast<float>(pos.y - base_pos.y) * kTileSize - delta_px;
    collector.visitTile(
        *tile, pos, sx, sy, true,
        [&](const EntityId &id,
            const std::vector<Rendering::SpritePartRect> &parts) {
          if (!selected_set.contains(id)) return;
          for (const auto &p : parts) {
            if (p.spriteId == 0 || p.texW == 0 || p.texH == 0) continue;
            const int l = static_cast<int>(std::lround(p.left));
            const int t = static_cast<int>(std::lround(p.top));
            min_x = std::min(min_x, l);
            min_y = std::min(min_y, t);
            max_x = std::max(max_x, l + static_cast<int>(p.texW));
            max_y = std::max(max_y, t + static_cast<int>(p.texH));
          }
        });
  }
  if (min_x >= max_x || min_y >= max_y) return false;

  const int width = max_x - min_x;
  const int height = max_y - min_y;
  const bool exceeds_full_res =
      width > MagicWandPreviewContour::kMaxUnifiedMaskDim ||
      height > MagicWandPreviewContour::kMaxUnifiedMaskDim ||
      static_cast<size_t>(width) * static_cast<size_t>(height) >
          MagicWandPreviewContour::kMaxUnifiedMaskPixels;
  if (!is_ground &&
      preview.entries.size() <=
          MagicWandPreviewContour::kMaxPerEntitySilhouettes &&
      exceeds_full_res) {
    return false;
  }

  int step = MagicWandPreviewContour::computeMaskStep(contour_ctx.zoom);
  auto dimFor = [&](int d, int s) noexcept { return (d + s - 1) / s; };
  while (step < 32) {
    const int mw = dimFor(width, step);
    const int mh = dimFor(height, step);
    if (mw <= MagicWandPreviewContour::kMaxUnifiedMaskDim &&
        mh <= MagicWandPreviewContour::kMaxUnifiedMaskDim &&
        static_cast<size_t>(mw) * static_cast<size_t>(mh) <=
            MagicWandPreviewContour::kMaxUnifiedMaskPixels) {
      break;
    }
    ++step;
  }
  const int mask_w = dimFor(width, step);
  const int mask_h = dimFor(height, step);
  if (mask_w <= 0 || mask_h <= 0 ||
      mask_w > MagicWandPreviewContour::kMaxUnifiedMaskDim ||
      mask_h > MagicWandPreviewContour::kMaxUnifiedMaskDim ||
      static_cast<size_t>(mask_w) * static_cast<size_t>(mask_h) >
          MagicWandPreviewContour::kMaxUnifiedMaskPixels) {
    return false;
  }

  std::vector<uint8_t> mask(
      static_cast<size_t>(mask_w) * static_cast<size_t>(mask_h), 0u);
  int tight_min_x = mask_w, tight_min_y = mask_h, tight_max_x = -1,
      tight_max_y = -1;
  std::vector<Domain::Chunk *> chunks;

  // Rasterize loaded chunks back-to-front in diagonal painter's order.
  for (int16_t z = max_vis_matched_z; z >= front_z; --z) {
    const float delta_px =
        Rendering::FloorIterator::getFloorOffset(active_floor, z) - active_off;
    int32_t tx_min =
        base_pos.x +
        static_cast<int32_t>(std::floor((min_x + delta_px) / kTileSize)) - 1;
    int32_t tx_max =
        base_pos.x +
        static_cast<int32_t>(std::floor((max_x - 1 + delta_px) / kTileSize)) +
        eff_search_range;
    int32_t ty_min =
        base_pos.y +
        static_cast<int32_t>(std::floor((min_y + delta_px) / kTileSize)) - 1;
    int32_t ty_max =
        base_pos.y +
        static_cast<int32_t>(std::floor((max_y - 1 + delta_px) / kTileSize)) +
        eff_search_range;
    clampMapXY(map, tx_min, tx_max, ty_min, ty_max);
    if (tx_min > tx_max || ty_min > ty_max) continue;

    chunks.clear();
    map.getVisibleChunks(tx_min, ty_min, tx_max, ty_max, z, chunks);
    if (chunks.empty()) continue;

    std::sort(chunks.begin(), chunks.end(),
              [](const Domain::Chunk *a, const Domain::Chunk *b) {
                if (!a || !b) return a != nullptr;
                const int32_t sa = a->world_x + a->world_y;
                const int32_t sb = b->world_x + b->world_y;
                return (sa != sb) ? (sa < sb) : (a->world_x < b->world_x);
              });

    for (const Domain::Chunk *c : chunks) {
      if (!c || c->isEmpty()) continue;
      const int32_t lx0 = std::max(0, tx_min - c->world_x);
      const int32_t ly0 = std::max(0, ty_min - c->world_y);
      const int32_t lx1 =
          std::min(Domain::Chunk::SIZE, tx_max - c->world_x + 1);
      const int32_t ly1 =
          std::min(Domain::Chunk::SIZE, ty_max - c->world_y + 1);
      c->forEachTileDiagonalInRegion(
          lx0, ly0, lx1, ly1, [&](const Domain::Tile *tile, int ix, int iy) {
            const int32_t tx = c->world_x + ix;
            const int32_t ty = c->world_y + iy;
            const Domain::Position pos{tx, ty, z};
            const float sx =
                static_cast<float>(tx - base_pos.x) * kTileSize - delta_px;
            const float sy =
                static_cast<float>(ty - base_pos.y) * kTileSize - delta_px;
            collector.visitTile(
                *tile, pos, sx, sy, true,
                [&](const EntityId &id,
                    const std::vector<Rendering::SpritePartRect> &parts) {
                  const bool is_sel = selected_set.contains(id);
                  if (!is_sel && tight_max_x < tight_min_x) return;
                  rasterizeParts(parts, alpha_cache, min_x, min_y, mask_w,
                                 mask_h, step, mask, is_sel, tight_min_x,
                                 tight_min_y, tight_max_x, tight_max_y);
                });
          });
    }
  }
  if (tight_max_x < tight_min_x || tight_max_y < tight_min_y) return false;

  MagicWandEntitySilhouette sil;
  sil.pos = base_pos;
  traceMask(mask, min_x, min_y, mask_w, mask_h, step, tight_min_x, tight_min_y,
            tight_max_x, tight_max_y, contour_ctx.build_hover_hatch,
            SpriteContourBuilder::computeHatchPeriodPx(contour_ctx.zoom), sil);
  preview.silhouettes.push_back(std::move(sil));
  preview.use_sprite_silhouettes = true;
  return true;
}

} // namespace MapEditor::AppLogic
