#include "Application/Selection/SelectionSilhouetteBuilder.h"

#include "Application/Selection/MagicWandPreviewContour.h"
#include "Application/Selection/SilhouetteTargetUtils.h"
#include "Application/Selection/UnifiedSilhouetteRaster.h"
#include "Brushes/BrushRegistry.h"
#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/ClientDataService.h"
#include "Services/TechnicalItemRegistry.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>
#include <span>
#include <utility>

namespace MapEditor::AppLogic {

using Domain::Selection::EntityId;
using Domain::Selection::EntityType;
using Resolution = SelectionSilhouetteResult::Resolution;

namespace {

constexpr float kTileSize = Config::Rendering::TILE_SIZE;

struct SelectionClassifyData {
  const Rendering::ISelectionDataProvider *provider = nullptr;
  const Brushes::BrushRegistry *brush_registry = nullptr;
};

struct BuildPlan {
  int16_t front_z = 7;
  int16_t min_vis_z = 7;
  int16_t back_z = 7;
  float delta_lo = 0.0f;
  float delta_hi = 0.0f;
  int search_range = 4;
  Domain::Position sel_min{};
  Domain::Position sel_max{};
  Domain::Position base_origin{};
  Domain::ViewportTileBounds pad_tiles{};
  size_t sel_count = 0;
  size_t visible_tiles = 0;
  bool use_viewport_clip = false;
};

[[nodiscard]] bool
isEntitySelected(const Rendering::ISelectionDataProvider *provider,
                 const EntityId &id) noexcept {
  if (!provider) return false;
  switch (id.type) {
  case EntityType::Ground: return provider->isGroundSelected(id.position);
  case EntityType::Item: return provider->isItemSelected(id.position, id.stack_index);
  case EntityType::Creature: return provider->isCreatureSelected(id.position);
  case EntityType::Spawn: return provider->isSpawnSelected(id.position);
  }
  return false;
}

[[nodiscard]] SilhouetteMaskRole
classifyOccludedSelection(const EntityId &id, const Domain::ItemType *type,
                          const Domain::Item *item, const void *raw_user) {
  const auto *data = static_cast<const SelectionClassifyData *>(raw_user);
  if (isEntitySelected(data->provider, id)) return SilhouetteMaskRole::Target;
  if (id.type == EntityType::Item && item &&
      data->provider->isGroundSelected(id.position) &&
      SilhouetteRaster::classifyGroundRole(id, type, item,
                                           data->brush_registry) ==
          SilhouetteMaskRole::SurfaceCutout) {
    return SilhouetteMaskRole::SurfaceCutout;
  }
  return SilhouetteMaskRole::Occluder;
}

[[nodiscard]] SilhouetteMaskRole
classifyUnoccludedSelection(const EntityId &id, const Domain::ItemType *,
                            const Domain::Item *, const void *raw_user) {
  const auto *data = static_cast<const SelectionClassifyData *>(raw_user);
  return isEntitySelected(data->provider, id) ? SilhouetteMaskRole::Target
                                              : SilhouetteMaskRole::Ignore;
}

[[nodiscard]] bool selectionChunkHasTarget(int32_t cx, int32_t cy, int16_t z,
                                           const void *raw_user) {
  const auto *data = static_cast<const SelectionClassifyData *>(raw_user);
  return data->provider && data->provider->hasSelectionInChunk(cx, cy, z);
}

void countMaskCells(const UnifiedMaskData &mask, size_t &out_visible,
                    size_t &out_occluded) noexcept {
  out_visible = 0;
  out_occluded = 0;
  for (uint8_t bits : mask.packed_r8) {
    if ((bits & UnifiedMaskData::kBitVisible) != 0u) ++out_visible;
    else if ((bits & UnifiedMaskData::kBitOccluded) != 0u) ++out_occluded;
  }
}

void syncPredecodeTileSprites(
    TilePartCollector &collector, const Domain::Tile &tile,
    const Domain::Position &pos,
    const Rendering::ISelectionDataProvider *provider,
    Services::SpriteManager *sprite_manager,
    const Rendering::SpriteAlphaMaskCache *alpha_cache,
    std::vector<uint32_t> &predecode_ids) {
  collector.visitTileClassified(
      tile, pos, 0.0f, 0.0f, /*fallback_frame0=*/false,
      [provider](const EntityId &id, const Domain::ItemType *,
                 const Domain::Item *) {
        return isEntitySelected(provider, id) ? SilhouetteMaskRole::Target
                                              : SilhouetteMaskRole::Ignore;
      },
      [](const EntityId &, SilhouetteMaskRole role, const Domain::ItemType *,
         float, float, float, const Rendering::SpriteDimensionsResolver &) {
        return role == SilhouetteMaskRole::Target;
      },
      [&](const EntityId &, SilhouetteMaskRole, const Domain::ItemType *,
          const Domain::Item *,
          const std::vector<Rendering::SpritePartRect> &parts) {
        predecodeSpriteParts(
            parts, sprite_manager, alpha_cache, predecode_ids,
            SelectionSilhouetteBuilder::kMaxSyncPredecodeSprites);
      });
}

void inspectSelectedTiles(
    const SelectionSilhouetteRequest &req, const SelectionPickContext &pick_ctx,
    std::span<const Domain::Position> tiles, bool show_creatures,
    bool check_animated, bool animate_items, bool animate_creatures,
    float safe_zoom, std::vector<Domain::Position> &out_synthetic,
    std::vector<uint32_t> &predecode_ids, bool &out_has_animated) {
  out_synthetic.clear();
  predecode_ids.clear();
  out_has_animated = false;

  const auto *provider = req.selection_provider;
  const auto *alpha_cache =
      req.sprite_manager ? &req.sprite_manager->getAlphaMaskCache() : nullptr;
  const auto dims = TilePartCollector::makeDimsResolver(
      req.client_data, req.sprite_manager, nullptr);
  TilePartCollector collector(req.client_data, alpha_cache, pick_ctx, dims,
                              show_creatures);
  const bool zoom_allows_anim =
      safe_zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;

  for (const Domain::Position &pos : tiles) {
    bool added_synthetic = false;
    auto markSynthetic = [&]() {
      if (!added_synthetic) {
        out_synthetic.push_back(pos);
        added_synthetic = true;
      }
    };
    if (provider->isSpawnSelected(pos) ||
        (provider->isAreaTileSelected(pos) &&
         !provider->isGroundSelected(pos))) {
      markSynthetic();
    }
    const Domain::Tile *tile = req.map->getTile(pos);
    if (!tile) continue;

    auto inspectItem = [&](const Domain::Item *item) {
      const Domain::ItemType *t = TilePartCollector::lookupItemType(item, req.client_data);
      if (isItemSyntheticIndicator(item, t, req.client_data, req.technical_items)) {
        markSynthetic();
      }
      if (check_animated && !out_has_animated && animate_items &&
          zoom_allows_anim && t && t->frames > 1) {
        out_has_animated = true;
      }
    };
    if (provider->isGroundSelected(pos)) inspectItem(tile->getGround());
    const auto &items = tile->getItems();
    for (uint32_t idx = 0; idx < static_cast<uint32_t>(items.size()); ++idx) {
      if (provider->isItemSelected(pos, idx)) inspectItem(items[idx].get());
    }
    if (show_creatures && provider->isCreatureSelected(pos) && tile->hasCreature()) {
      const Domain::Creature *cr = tile->getCreature();
      if (req.client_data &&
          !Domain::hasAppearance(req.client_data->resolveCreatureDisplayOutfit(
              cr->outfit, cr->name, cr->is_npc))) {
        markSynthetic();
      }
      if (check_animated && !out_has_animated && zoom_allows_anim &&
          isCreatureAnimatedOnTile(*tile, req.client_data, animate_items,
                                   animate_creatures, safe_zoom)) {
        out_has_animated = true;
      }
    }
    if (req.sprite_manager && alpha_cache &&
        predecode_ids.size() <
            SelectionSilhouetteBuilder::kMaxSyncPredecodeSprites) {
      syncPredecodeTileSprites(collector, *tile, pos, provider,
                               req.sprite_manager, alpha_cache, predecode_ids);
    }
  }
}

void collectViewportSelectedTiles(
    const Domain::ChunkedMap &map,
    const Rendering::ISelectionDataProvider &provider,
    const Domain::Position &sel_min, const Domain::Position &sel_max,
    int16_t front_z, int16_t min_vis_z, int16_t back_z,
    const Domain::ViewportTileBounds &vp_tiles,
    const Domain::ViewportTileBounds &pad_tiles,
    std::vector<Domain::Position> &out_padded_tiles, size_t &out_visible_count,
    bool &out_exceeded_cap) {
  out_padded_tiles.clear();
  out_visible_count = 0;
  out_exceeded_cap = false;
  const float active_off = Rendering::FloorIterator::getFloorOffset(front_z, front_z);

  for (int16_t z = min_vis_z; z <= back_z; ++z) {
    const float delta_px =
        Rendering::FloorIterator::getFloorOffset(front_z, z) - active_off;
    const int32_t shift = static_cast<int32_t>(std::lround(delta_px / kTileSize));
    const int32_t vp_fx0 = vp_tiles.min_x + shift;
    const int32_t vp_fx1 = vp_tiles.max_x + shift;
    const int32_t vp_fy0 = vp_tiles.min_y + shift;
    const int32_t vp_fy1 = vp_tiles.max_y + shift;

    int32_t fx0 = std::max(pad_tiles.min_x + shift, sel_min.x);
    int32_t fx1 = std::min(pad_tiles.max_x + shift, sel_max.x);
    int32_t fy0 = std::max(pad_tiles.min_y + shift, sel_min.y);
    int32_t fy1 = std::min(pad_tiles.max_y + shift, sel_max.y);
    if (map.getWidth() > 0) {
      fx0 = std::max<int32_t>(0, fx0);
      fx1 = std::min<int32_t>(static_cast<int32_t>(map.getWidth()) - 1, fx1);
    }
    if (map.getHeight() > 0) {
      fy0 = std::max<int32_t>(0, fy0);
      fy1 = std::min<int32_t>(static_cast<int32_t>(map.getHeight()) - 1, fy1);
    }
    if (fx0 > fx1 || fy0 > fy1) continue;

    for (int32_t cy = fy0 >> 5; cy <= (fy1 >> 5); ++cy) {
      const int32_t y0 = std::max(fy0, cy << 5);
      const int32_t y1 = std::min(fy1, (cy << 5) + Domain::Chunk::SIZE - 1);
      for (int32_t cx = fx0 >> 5; cx <= (fx1 >> 5); ++cx) {
        if (!provider.hasSelectionInChunk(cx, cy, z)) continue;
        const int32_t x0 = std::max(fx0, cx << 5);
        const int32_t x1 = std::min(fx1, (cx << 5) + Domain::Chunk::SIZE - 1);
        for (int32_t y = y0; y <= y1; ++y) {
          for (int32_t x = x0; x <= x1; ++x) {
            const Domain::Position pos{x, y, z};
            if (!provider.hasSelectionAt(pos)) continue;
            if (x >= vp_fx0 && x <= vp_fx1 && y >= vp_fy0 && y <= vp_fy1) {
              if (++out_visible_count >
                  SelectionSilhouetteBuilder::kViewportMaxVisibleTiles) {
                out_exceeded_cap = true;
                return;
              }
            }
            if (out_padded_tiles.size() <
                SelectionSilhouetteBuilder::kViewportMaxVisibleTiles * 2u) {
              out_padded_tiles.push_back(pos);
            }
          }
        }
      }
    }
  }
}

void transferResult(UnifiedSilhouetteResult &src, bool extract_cpu_segments,
                    SelectionSilhouetteResult &out) noexcept {
  out.mask = std::move(src.mask);
  if (extract_cpu_segments) {
    out.contour_segments = std::move(src.contour_segments);
    out.hatch_segments = std::move(src.hatch_segments);
  }
}

[[nodiscard]] bool
viewportContainedIn(const Domain::ViewportTileBounds &inner,
                    const Domain::ViewportTileBounds &outer) noexcept {
  return inner.min_x >= outer.min_x && inner.max_x <= outer.max_x &&
         inner.min_y >= outer.min_y && inner.max_y <= outer.max_y;
}

[[nodiscard]] SelectionSilhouetteCache::EnvKey
makeEnvKey(const SelectionSilhouetteRequest &req, float safe_zoom) noexcept {
  const auto *vs = req.view_settings;
  const bool item_anim_zoom =
      safe_zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;
  return SelectionSilhouetteCache::EnvKey{
      .map = req.map,
      .selection_provider = req.selection_provider,
      .client_data = req.client_data,
      .sprite_manager = req.sprite_manager,
      .brush_registry = req.brush_registry,
      .technical_items = req.technical_items,
      .selection_revision = req.selection_provider->getSelectionRevision(),
      .selection_count = req.selection_provider->getSelectionCount(),
      .unique_tile_count = req.selection_provider->getUniqueTileCount(),
      .map_mutation_epoch = req.map_mutation_epoch,
      .registry_epoch =
          req.brush_registry ? req.brush_registry->getMutationEpoch() : 0u,
      .sprite_cache_generation =
          req.sprite_manager ? req.sprite_manager->getCacheGeneration() : 0u,
      .active_floor = req.active_floor,
      .show_all_floors = vs ? vs->show_all_floors : true,
      .vis_mode = vs ? vs->floor_visibility_mode
                     : Core::FloorVisibilityMode::ClientVisible,
      .show_creatures = vs ? vs->show_creatures : true,
      .show_as_minimap = vs ? vs->show_as_minimap : false,
      .animate_items = vs ? vs->animate_items : true,
      .animate_creatures = vs ? vs->animate_creatures : true,
      .item_anim_zoom_active = item_anim_zoom,
      .creature_anim_zoom_active =
          item_anim_zoom && !Rendering::LODPolicy::isLodActive(safe_zoom),
      .mask_step = MagicWandPreviewContour::computeMaskStep(safe_zoom),
      .extract_cpu_segments = req.extract_cpu_segments,
      .build_hatch = req.build_hatch,
  };
}

[[nodiscard]] bool resolveTierAndCollectTiles(
    const SelectionSilhouetteRequest &req, float safe_zoom,
    SelectionSilhouetteCache &sc, SelectionSilhouetteResult &out,
    BuildPlan &plan) {
  const auto *vs = req.view_settings;
  const auto vis_range = Rendering::FloorIterator::calculateRangeWithToggle(
      req.active_floor, vs ? vs->show_all_floors : true,
      vs ? vs->floor_visibility_mode : Core::FloorVisibilityMode::ClientVisible);
  plan.front_z = static_cast<int16_t>(vis_range.end_z);
  const int16_t vis_bottom_z = static_cast<int16_t>(vis_range.start_z);

  plan.sel_min = req.selection_provider->getMinBound();
  plan.sel_max = req.selection_provider->getMaxBound();
  if (plan.sel_max.z < plan.front_z || plan.sel_min.z > vis_bottom_z) {
    return false;
  }

  plan.min_vis_z = std::max(plan.front_z, plan.sel_min.z);
  plan.back_z = std::min(vis_bottom_z, plan.sel_max.z);
  plan.sel_count = req.selection_provider->getSelectionCount();
  const size_t unique_tiles = req.selection_provider->getUniqueTileCount();

  if ((vs && vs->show_as_minimap) || !req.sprite_manager ||
      (unique_tiles >= SelectionSilhouetteBuilder::kFarZoomLodMinTiles &&
       safe_zoom <= SelectionSilhouetteBuilder::kFarZoomLodThreshold)) {
    out.resolution = Resolution::PerimeterAndWashLod;
    out.tier = SelectionSilhouetteTier::PerimeterAndWashLod;
    out.visible_selected_tiles = unique_tiles;
    return false;
  }

  const float active_off =
      Rendering::FloorIterator::getFloorOffset(plan.front_z, plan.front_z);
  const float d0 =
      Rendering::FloorIterator::getFloorOffset(plan.front_z, plan.min_vis_z) - active_off;
  const float d1 =
      Rendering::FloorIterator::getFloorOffset(plan.front_z, plan.back_z) - active_off;
  plan.delta_lo = std::min(d0, d1);
  plan.delta_hi = std::max(d0, d1);

  const int64_t parallax_span = static_cast<int64_t>(std::lround(plan.delta_hi - plan.delta_lo));
  const int64_t span_w =
      (static_cast<int64_t>(plan.sel_max.x) - plan.sel_min.x + 1) * 32 + parallax_span + 64;
  const int64_t span_h =
      (static_cast<int64_t>(plan.sel_max.y) - plan.sel_min.y + 1) * 32 + parallax_span + 64;
  plan.search_range = TilePartCollector::computeSearchRange(
      req.client_data, req.sprite_manager, 8, &sc.search_range_cache);

  if (unique_tiles <= SelectionSilhouetteBuilder::kUnclippedMaxTiles &&
      span_w <= SelectionSilhouetteBuilder::kUnclippedMaxWorldDim &&
      span_h <= SelectionSilhouetteBuilder::kUnclippedMaxWorldDim) {
    sc.scratch_seed_tiles.clear();
    sc.scratch_seed_tiles.reserve(unique_tiles);
    for (int16_t z = plan.min_vis_z; z <= plan.back_z; ++z) {
      req.selection_provider->forEachPositionOnFloor(
          z, [&sc](const Domain::Position &pos) { sc.scratch_seed_tiles.push_back(pos); });
    }
    if (sc.scratch_seed_tiles.empty()) return false;
    plan.base_origin = {plan.sel_min.x, plan.sel_min.y, plan.front_z};
    plan.visible_tiles = sc.scratch_seed_tiles.size();
    plan.use_viewport_clip = false;
    out.tier = SelectionSilhouetteTier::UnclippedSprite;
    return true;
  }

  if (!req.has_viewport_bounds ||
      req.viewport_tiles.min_x > req.viewport_tiles.max_x ||
      req.viewport_tiles.min_y > req.viewport_tiles.max_y) {
    out.resolution = Resolution::PerimeterAndWashLod;
    out.tier = SelectionSilhouetteTier::PerimeterAndWashLod;
    out.visible_selected_tiles = unique_tiles;
    return false;
  }

  constexpr int kPad = SelectionSilhouetteBuilder::kPanHysteresisTiles;
  plan.pad_tiles = {req.viewport_tiles.min_x - kPad, req.viewport_tiles.min_y - kPad,
                    req.viewport_tiles.max_x + kPad, req.viewport_tiles.max_y + kPad};
  bool exceeded_cap = false;
  collectViewportSelectedTiles(*req.map, *req.selection_provider, plan.sel_min,
                               plan.sel_max, plan.front_z, plan.min_vis_z,
                               plan.back_z, req.viewport_tiles, plan.pad_tiles,
                               sc.scratch_seed_tiles, plan.visible_tiles,
                               exceeded_cap);
  if (exceeded_cap) {
    out.resolution = Resolution::PerimeterAndWashLod;
    out.tier = SelectionSilhouetteTier::PerimeterAndWashLod;
    out.visible_selected_tiles =
        SelectionSilhouetteBuilder::kViewportMaxVisibleTiles + 1u;
    return false;
  }
  sc.has_cached_clip_bounds = true;
  sc.cached_clip_tiles = plan.pad_tiles;
  out.tier = SelectionSilhouetteTier::ViewportClippedSprite;
  if (plan.visible_tiles == 0u && sc.scratch_seed_tiles.empty()) return false;
  plan.base_origin = {plan.pad_tiles.min_x, plan.pad_tiles.min_y, plan.front_z};
  plan.use_viewport_clip = true;
  return true;
}

void runOccludedOrXrayPasses(const SelectionSilhouetteRequest &req,
                             const BuildPlan &plan, UnifiedSilhouetteInput &in,
                             SelectionSilhouetteCache &sc,
                             SelectionSilhouetteResult &out) {
  const bool pass1_ok =
      UnifiedSilhouetteMask::build(in, sc.scratch_pass1, &sc.silhouette_scratch);
  size_t p1_vis = 0, p1_occ = 0;
  if (pass1_ok) countMaskCells(sc.scratch_pass1.mask, p1_vis, p1_occ);
  const size_t p1_total = p1_vis + p1_occ;
  const bool needs_xray =
      (plan.sel_count <= SelectionSilhouetteBuilder::kMaxXrayEntities) &&
      (!pass1_ok ||
       (p1_occ > 0u &&
        (p1_vis < SelectionSilhouetteBuilder::kMinVisiblePixels ||
         p1_vis * 100u < p1_total * SelectionSilhouetteBuilder::kMinVisiblePercent)));

  if (!needs_xray) {
    out.had_missing_masks = sc.scratch_pass1.had_missing_masks;
    if (!pass1_ok || p1_vis == 0u) return;
    out.resolution = Resolution::SpriteSilhouette;
    out.visible_pixel_count = p1_vis;
    out.unoccluded_pixel_count = p1_total;
    transferResult(sc.scratch_pass1, req.extract_cpu_segments, out);
    return;
  }

  in.front_z = plan.min_vis_z;
  in.back_z = plan.back_z;
  in.search_range = 4;
  in.build_hatch = req.build_hatch || req.extract_cpu_segments;
  in.classify_fn = &classifyUnoccludedSelection;

  const bool pass2_ok =
      UnifiedSilhouetteMask::build(in, sc.scratch_pass2, &sc.silhouette_scratch);
  size_t p2_vis = 0, p2_occ = 0;
  if (pass2_ok) countMaskCells(sc.scratch_pass2.mask, p2_vis, p2_occ);
  out.had_missing_masks =
      sc.scratch_pass1.had_missing_masks || sc.scratch_pass2.had_missing_masks;
  if (!pass2_ok || p2_vis == 0u) return;

  out.resolution = Resolution::SpriteSilhouette;
  out.is_xray_fallback = true;
  out.visible_pixel_count = pass1_ok ? p1_vis : 0u;
  out.unoccluded_pixel_count = p2_vis;
  transferResult(sc.scratch_pass2, req.extract_cpu_segments, out);
}

} // namespace

void SelectionSilhouetteCache::clear() noexcept {
  has_key = false;
  env_key = {};
  alpha_mask_count = 0;
  has_animated_targets = false;
  anim_item_bucket = 0;
  anim_creature_bucket = 0;
  zoom_q = 100;
  was_coarse_motion = false;
  tier = SelectionSilhouetteTier::None;
  has_cached_clip_bounds = false;
  cached_clip_tiles = {};
  last_viewport_tiles = {};
  silhouette_scratch.clear();
  scratch_pass1.resetForBuild();
  scratch_pass2.resetForBuild();
  scratch_seed_tiles.clear();
  scratch_synthetic_tiles.clear();
  scratch_predecode_ids.clear();
  result.reset();
}

void SelectionSilhouetteBuilder::build(
    const SelectionSilhouetteRequest &req, SelectionSilhouetteResult &out,
    SelectionSilhouetteCache *scratch_cache) {
  out.reset();
  if (!req.map || !req.selection_provider ||
      !req.selection_provider->hasSelection()) {
    return;
  }

  SelectionSilhouetteCache local_cache;
  SelectionSilhouetteCache &sc = scratch_cache ? *scratch_cache : local_cache;
  sc.has_cached_clip_bounds = false;

  const float safe_zoom = (req.zoom > 0.0f) ? req.zoom : 1.0f;
  BuildPlan plan{};
  if (!resolveTierAndCollectTiles(req, safe_zoom, sc, out, plan)) return;
  out.visible_selected_tiles = plan.visible_tiles;

  const auto *vs = req.view_settings;
  SelectionPickContext pick_ctx{};
  pick_ctx.view_settings = vs;
  pick_ctx.sprite_manager = req.sprite_manager;
  pick_ctx.current_floor = plan.front_z;
  pick_ctx.zoom = safe_zoom;
  pick_ctx.anim_time_ms = req.anim_item_ms;
  pick_ctx.anim_creature_ms = req.anim_creature_ms;
  pick_ctx.allow_lazy_decode = false;
  pick_ctx.map_mutation_epoch = req.map_mutation_epoch;
  pick_ctx.extract_cpu_segments = req.extract_cpu_segments;
  pick_ctx.build_hover_hatch = req.build_hatch;
  pick_ctx.fluid_mapping = req.map->getFormatProfile().fluid_mapping;

  bool has_animated = false;
  inspectSelectedTiles(req, pick_ctx, sc.scratch_seed_tiles,
                       vs ? vs->show_creatures : true,
                       plan.visible_tiles <= kMaxAnimatedSpriteTiles,
                       vs ? vs->animate_items : true,
                       vs ? vs->animate_creatures : true, safe_zoom,
                       sc.scratch_synthetic_tiles, sc.scratch_predecode_ids,
                       has_animated);
  out.has_animated_targets = has_animated;

  SelectionClassifyData classify_data{req.selection_provider, req.brush_registry};
  UnifiedSilhouetteInput in;
  in.map = req.map;
  in.client_data = req.client_data;
  in.pick_ctx = &pick_ctx;
  in.base_origin = plan.base_origin;
  in.active_floor = plan.front_z;
  in.front_z = plan.front_z;
  in.back_z = plan.back_z;
  in.search_range = plan.search_range;
  in.extract_cpu_segments = req.extract_cpu_segments;
  in.build_hatch = req.build_hatch;
  in.synthetic_solid_tiles = sc.scratch_synthetic_tiles;
  in.classify_fn = &classifyOccludedSelection;
  in.chunk_has_target_fn = &selectionChunkHasTarget;
  in.user_data = &classify_data;

  if (plan.use_viewport_clip) {
    const int64_t clip_w =
        (static_cast<int64_t>(plan.pad_tiles.max_x) - plan.pad_tiles.min_x + 1) * 32;
    const int64_t clip_h =
        (static_cast<int64_t>(plan.pad_tiles.max_y) - plan.pad_tiles.min_y + 1) * 32;
    const int64_t overhang = static_cast<int64_t>(plan.search_range) * 32;
    const int64_t d_hi = static_cast<int64_t>(std::lround(plan.delta_hi));
    const int64_t d_lo = static_cast<int64_t>(std::lround(plan.delta_lo));
    const int64_t rel_x0 =
        (static_cast<int64_t>(plan.sel_min.x) - plan.base_origin.x) * 32 - d_hi - overhang;
    const int64_t rel_y0 =
        (static_cast<int64_t>(plan.sel_min.y) - plan.base_origin.y) * 32 - d_hi - overhang;
    const int64_t rel_x1 =
        (static_cast<int64_t>(plan.sel_max.x) + 1 - plan.base_origin.x) * 32 - d_lo;
    const int64_t rel_y1 =
        (static_cast<int64_t>(plan.sel_max.y) + 1 - plan.base_origin.y) * 32 - d_lo;

    in.has_viewport_clip_px = true;
    in.clip_max_x = static_cast<int>(clip_w);
    in.clip_max_y = static_cast<int>(clip_h);
    in.use_explicit_bounds_px = true;
    in.explicit_min_x = static_cast<int>(std::clamp<int64_t>(rel_x0, 0, clip_w));
    in.explicit_min_y = static_cast<int>(std::clamp<int64_t>(rel_y0, 0, clip_h));
    in.explicit_max_x = static_cast<int>(std::clamp<int64_t>(rel_x1, 0, clip_w));
    in.explicit_max_y = static_cast<int>(std::clamp<int64_t>(rel_y1, 0, clip_h));
    in.max_mask_dim_override = kViewportMaxMaskDim;
    in.max_mask_pixels_override = kViewportMaxMaskPixels;
    if (req.camera_moving) {
      in.min_step_override =
          std::max(MagicWandPreviewContour::computeMaskStep(safe_zoom) * 2, 4);
      out.is_coarse_motion = true;
    }
  } else {
    in.seed_tiles = sc.scratch_seed_tiles;
  }

  runOccludedOrXrayPasses(req, plan, in, sc, out);
}

SelectionSilhouetteResult
SelectionSilhouetteBuilder::build(const SelectionSilhouetteRequest &req) {
  SelectionSilhouetteResult res;
  build(req, res, nullptr);
  return res;
}

const SelectionSilhouetteResult &
SelectionSilhouetteBuilder::updateCached(const SelectionSilhouetteRequest &req,
                                         SelectionSilhouetteCache &cache) {
  if (!req.map || !req.selection_provider ||
      !req.selection_provider->hasSelection()) {
    if (cache.has_key) cache.clear();
    return cache.result;
  }

  const float safe_zoom = (req.zoom > 0.0f) ? req.zoom : 1.0f;
  const SelectionSilhouetteCache::EnvKey next_key = makeEnvKey(req, safe_zoom);
  const size_t pre_mask_count =
      req.sprite_manager ? req.sprite_manager->getAlphaMaskCache().size() : 0u;
  const int zoom_q = static_cast<int>(std::lround(safe_zoom * 100.0f));
  const int64_t anim_item_bucket = req.anim_item_ms / kAnimatedBucketMs;
  const int64_t anim_creature_bucket = req.anim_creature_ms / kAnimatedBucketMs;
  const bool cpu_hatch_zoom_sensitive =
      req.extract_cpu_segments && (req.build_hatch || cache.result.is_xray_fallback);

  const bool env_match =
      cache.has_key && cache.env_key == next_key &&
      (!cache.result.had_missing_masks || cache.alpha_mask_count == pre_mask_count) &&
      (!cpu_hatch_zoom_sensitive || cache.zoom_q == zoom_q) &&
      (!cache.has_animated_targets ||
       (cache.anim_item_bucket == anim_item_bucket &&
        cache.anim_creature_bucket == anim_creature_bucket));

  if (env_match) {
    if (cache.tier == SelectionSilhouetteTier::UnclippedSprite ||
        cache.tier == SelectionSilhouetteTier::None) {
      return cache.result;
    }
    if (cache.tier == SelectionSilhouetteTier::ViewportClippedSprite) {
      const bool clip_covers =
          req.has_viewport_bounds && cache.has_cached_clip_bounds &&
          viewportContainedIn(req.viewport_tiles, cache.cached_clip_tiles);
      if (clip_covers && (!cache.was_coarse_motion || req.camera_moving)) {
        return cache.result;
      }
    } else if (cache.tier == SelectionSilhouetteTier::PerimeterAndWashLod) {
      const bool forced_lod =
          next_key.show_as_minimap || !req.sprite_manager ||
          (next_key.unique_tile_count >= kFarZoomLodMinTiles &&
           safe_zoom <= kFarZoomLodThreshold);
      if (forced_lod ||
          (req.has_viewport_bounds && req.viewport_tiles == cache.last_viewport_tiles)) {
        return cache.result;
      }
    }
  }

  build(req, cache.result, &cache);
  if (cache.result.mask.isValid()) {
    cache.result.mask.revision = cache.next_revision++;
  }

  cache.has_key = true;
  cache.env_key = next_key;
  cache.alpha_mask_count =
      req.sprite_manager ? req.sprite_manager->getAlphaMaskCache().size() : 0u;
  cache.has_animated_targets = cache.result.has_animated_targets;
  cache.anim_item_bucket = anim_item_bucket;
  cache.anim_creature_bucket = anim_creature_bucket;
  cache.zoom_q = zoom_q;
  cache.was_coarse_motion = cache.result.is_coarse_motion;
  cache.tier = cache.result.tier;
  cache.last_viewport_tiles = req.viewport_tiles;
  return cache.result;
}

} // namespace MapEditor::AppLogic
