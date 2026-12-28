#include "HoverContourOcclusion.h"
#include "Application/Selection/SpriteContourBuilder.h"
#include "Application/Selection/TaggedPartsSilhouetteBuilder.h"
#include "Application/Selection/TilePartCollector.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor::AppLogic {

using namespace Domain::Selection;

void HoverContourOcclusion::buildRectMask(HoverTargetInfo &hit, float zoom) {
  if (!hit.isValid()) {
    hit.mask.clear();
    return;
  }
  const float w = hit.rect_max_local_px.x - hit.rect_min_local_px.x;
  const float h = hit.rect_max_local_px.y - hit.rect_min_local_px.y;
  if (!(w > 0.0f) || !(h > 0.0f)) {
    hit.mask.clear();
    return;
  }
  Rendering::SpritePartRect rect{};
  rect.left = hit.rect_min_local_px.x;
  rect.top = hit.rect_min_local_px.y;
  rect.width = w;
  rect.height = h;
  SilhouetteRaster::TaggedPartsMaskInput in{};
  in.origin = hit.entry.getPosition();
  in.solid_rects = std::span<const Rendering::SpritePartRect>(&rect, 1u);
  in.zoom = (zoom > 0.0f) ? zoom : 1.0f;
  in.min_step = 1;
  in.max_mask_dim = 512;
  in.max_mask_pixels = 262'144u;
  in.extract_cpu_segments = false;
  in.build_hatch = false;
  UnifiedSilhouetteResult res;
  if (SilhouetteRaster::buildFromTaggedParts(in, res) && res.mask.isValid()) {
    res.mask.revision = 1u;
    hit.mask = std::move(res.mask);
  } else {
    hit.mask.clear();
  }
}

void HoverContourOcclusion::buildOccludedContour(
    const Domain::ChunkedMap &map, HoverTargetInfo &hit,
    const Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager,
    const Rendering::SpriteAlphaMaskCache *fallback_cache,
    const SelectionPickContext &ctx, int16_t active_floor, int16_t front_z,
    int search_range) {
  if (!hit.isValid()) {
    return;
  }
  const int hatch_period = SpriteContourBuilder::computeHatchPeriodPx(ctx.zoom);
  auto emitRectFallback = [&]() {
    SpriteContourBuilder::appendRectPerimeter(
        hit.rect_min_local_px, hit.rect_max_local_px, hit.contour_segments);
    if (ctx.build_hover_hatch) {
      SpriteContourBuilder::appendRectHatch(
          hit.rect_min_local_px, hit.rect_max_local_px, hit.hatch_segments,
          hatch_period);
    }
    buildRectMask(hit, ctx.zoom);
  };
  if (hit.entry.getType() == EntityType::Spawn) {
    emitRectFallback();
    return;
  }

  const Rendering::SpriteAlphaMaskCache *alpha_cache =
      sprite_manager ? &sprite_manager->getAlphaMaskCache() : fallback_cache;
  const Domain::Position hit_pos = hit.entry.getPosition();
  const Domain::Tile *hit_tile = map.getTile(hit_pos);
  if (!hit_tile || !alpha_cache) {
    emitRectFallback();
    return;
  }

  TilePartCollector collector(
      client_data, alpha_cache, ctx,
      TilePartCollector::makeDimsResolver(client_data, sprite_manager,
                                          fallback_cache),
      ctx.view_settings ? ctx.view_settings->show_creatures : true);

  std::vector<Rendering::SpritePartRect> hit_parts;
  std::vector<Rendering::SpritePartRect> raw_same_tile_occ;
  hit_parts.reserve(16);
  raw_same_tile_occ.reserve(32);

  // Step A: collect hit parts and same-tile foreground occluders.
  collector.collectTileWithHit(*hit_tile, hit_pos, 0.0f, 0.0f, &hit.entry.id,
                               &hit_parts, raw_same_tile_occ, false, 0.0f, 0.0f,
                               0.0f, 0.0f);
  if (hit_parts.empty()) {
    emitRectFallback();
    return;
  }

  float hit_min_x = std::numeric_limits<float>::max();
  float hit_min_y = std::numeric_limits<float>::max();
  float hit_max_x = std::numeric_limits<float>::lowest();
  float hit_max_y = std::numeric_limits<float>::lowest();
  for (const auto &p : hit_parts) {
    hit_min_x = std::min(hit_min_x, p.left);
    hit_min_y = std::min(hit_min_y, p.top);
    hit_max_x = std::max(hit_max_x, p.left + static_cast<float>(p.texW));
    hit_max_y = std::max(hit_max_y, p.top + static_cast<float>(p.texH));
  }

  std::vector<Rendering::SpritePartRect> occluders;
  occluders.reserve(raw_same_tile_occ.size() + 32);
  for (const auto &p : raw_same_tile_occ) {
    if (TilePartCollector::overlapsAabb(p, hit_min_x, hit_min_y, hit_max_x,
                                        hit_max_y)) {
      occluders.push_back(p);
    }
  }

  constexpr float kTileSize = Config::Rendering::TILE_SIZE;

  // Step B: same-floor foreground tiles in painter's order.
  const int32_t min_tx =
      static_cast<int32_t>(std::floor(hit_min_x / kTileSize)) - 1;
  const int32_t max_tx =
      static_cast<int32_t>(std::floor((hit_max_x - 1.0f) / kTileSize)) +
      search_range;
  const int32_t min_ty =
      static_cast<int32_t>(std::floor(hit_min_y / kTileSize)) - 1;
  const int32_t max_ty =
      static_cast<int32_t>(std::floor((hit_max_y - 1.0f) / kTileSize)) +
      search_range;

  for (int32_t oy = min_ty; oy <= max_ty; ++oy) {
    for (int32_t ox = min_tx; ox <= max_tx; ++ox) {
      if (!((ox + oy > 0) || (ox + oy == 0 && ox > 0))) {
        continue;
      }
      const Domain::Position nb_pos{hit_pos.x + ox, hit_pos.y + oy, hit_pos.z};
      if (const Domain::Tile *nb = map.getTile(nb_pos)) {
        collector.collectTileWithHit(
            *nb, nb_pos, static_cast<float>(ox) * kTileSize,
            static_cast<float>(oy) * kTileSize, nullptr, nullptr, occluders,
            true, hit_min_x, hit_min_y, hit_max_x, hit_max_y);
      }
    }
  }

  // Step C: higher visible floors (oz < hit_pos.z) with parallax shift.
  const float hit_floor_off =
      Rendering::FloorIterator::getFloorOffset(active_floor, hit_pos.z);
  for (int16_t oz = front_z; oz < hit_pos.z; ++oz) {
    const float delta_px =
        Rendering::FloorIterator::getFloorOffset(active_floor, oz) -
        hit_floor_off;
    const int32_t min_fx =
        hit_pos.x +
        static_cast<int32_t>(std::floor((hit_min_x + delta_px) / kTileSize)) -
        1;
    const int32_t max_fx =
        hit_pos.x +
        static_cast<int32_t>(
            std::floor((hit_max_x - 1.0f + delta_px) / kTileSize)) +
        search_range;
    const int32_t min_fy =
        hit_pos.y +
        static_cast<int32_t>(std::floor((hit_min_y + delta_px) / kTileSize)) -
        1;
    const int32_t max_fy =
        hit_pos.y +
        static_cast<int32_t>(
            std::floor((hit_max_y - 1.0f + delta_px) / kTileSize)) +
        search_range;

    for (int32_t ty = min_fy; ty <= max_fy; ++ty) {
      for (int32_t tx = min_fx; tx <= max_fx; ++tx) {
        const Domain::Position upper_pos{tx, ty, oz};
        if (const Domain::Tile *upper = map.getTile(upper_pos)) {
          const float sx =
              static_cast<float>(tx - hit_pos.x) * kTileSize - delta_px;
          const float sy =
              static_cast<float>(ty - hit_pos.y) * kTileSize - delta_px;
          collector.collectTileWithHit(*upper, upper_pos, sx, sy, nullptr,
                                       nullptr, occluders, true, hit_min_x,
                                       hit_min_y, hit_max_x, hit_max_y);
        }
      }
    }
  }

  // Step D: build occluded outer silhouette contour (and optional hatch) for
  // CPU fallback & tests, plus packed GL_R8 UnifiedMaskData for GPU Slot 2.
  SpriteContourBuilder::build(hit_parts, alpha_cache, hit.rect_min_local_px,
                              hit.rect_max_local_px, hit.contour_segments,
                              occluders,
                              ctx.build_hover_hatch ? &hit.hatch_segments
                                                    : nullptr,
                              hatch_period);

  std::vector<SilhouetteRaster::TaggedSpritePart> tagged;
  tagged.reserve(hit_parts.size() + occluders.size());
  for (const auto &p : hit_parts) {
    tagged.push_back({p, SilhouetteMaskRole::Target, false});
  }
  for (const auto &occ : occluders) {
    tagged.push_back({occ, SilhouetteMaskRole::Occluder, false});
  }
  SilhouetteRaster::TaggedPartsMaskInput mask_in{};
  mask_in.origin = hit_pos;
  mask_in.parts = tagged;
  mask_in.alpha_cache = alpha_cache;
  mask_in.zoom = (ctx.zoom > 0.0f) ? ctx.zoom : 1.0f;
  mask_in.min_step = 1;
  mask_in.max_mask_dim = 512;
  mask_in.max_mask_pixels = 262'144u;
  mask_in.extract_cpu_segments = false;
  mask_in.build_hatch = false;
  UnifiedSilhouetteResult mask_res;
  if (SilhouetteRaster::buildFromTaggedParts(mask_in, mask_res) &&
      mask_res.mask.isValid()) {
    mask_res.mask.revision = 1u;
    hit.mask = std::move(mask_res.mask);
  } else if (mask_res.had_missing_masks && !hit.contour_segments.empty()) {
    // Sprite alpha masks were not decoded yet -> match rect fallback on GPU.
    buildRectMask(hit, ctx.zoom);
  } else {
    hit.mask.clear();
  }
}

} // namespace MapEditor::AppLogic
