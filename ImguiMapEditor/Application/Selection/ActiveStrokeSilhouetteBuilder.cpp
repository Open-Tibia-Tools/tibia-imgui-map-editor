#include "Application/Selection/ActiveStrokeSilhouetteBuilder.h"

#include "Application/Selection/MagicWandPreviewContour.h"
#include "Application/Selection/SilhouetteTargetUtils.h"
#include "Core/RenderLodPolicy.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/CompositeTileOverrideProvider.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "Domain/Tile.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/ActiveStrokeDiffTracker.h"
#include "Services/TechnicalItemRegistry.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace MapEditor::AppLogic {

namespace {

using Domain::Selection::EntityId;
using Domain::Selection::EntityType;
using Services::Preview::ActiveStrokeDiffTracker;
using Services::Preview::ActiveStrokeTile;
using Services::Preview::PreviewItemRole;

constexpr float kTileSize = Config::Rendering::TILE_SIZE;
constexpr int kMaxSpriteOverhangPx = 128;

[[nodiscard]] constexpr int32_t floorDivTilePx(int32_t world_px) noexcept {
  constexpr int32_t kDim = Config::Rendering::TILE_DIMENSION;
  const int32_t q = world_px / kDim;
  const int32_t r = world_px % kDim;
  return (r < 0) ? (q - 1) : q;
}

[[nodiscard]] bool isPrimaryStrokeRole(PreviewItemRole role) noexcept {
  return role == PreviewItemRole::Primary ||
         role == PreviewItemRole::AutoBorderDelta;
}

[[nodiscard]] PreviewItemRole
resolveLiveEntityRole(const ActiveStrokeTile &st, const EntityId &id) noexcept {
  switch (id.type) {
  case EntityType::Ground: return st.ground_role;
  case EntityType::Creature:
    return (id.stack_index == 1u) ? st.npc_role : st.monster_role;
  case EntityType::Item:
    return (id.stack_index < st.item_roles.size())
               ? st.item_roles[id.stack_index]
               : PreviewItemRole::ContextExisting;
  case EntityType::Spawn: break;
  }
  return PreviewItemRole::ContextExisting;
}

struct StrokePassContext {
  const ActiveStrokeDiffTracker *tracker = nullptr;
  const StrokeAlertTileOverrideProvider *alert_overrides = nullptr;
};

[[nodiscard]] SilhouetteMaskRole
classifyStrokePrimary(const EntityId &id, const Domain::ItemType *,
                      const Domain::Item *, const void *raw_user) {
  const auto *ctx = static_cast<const StrokePassContext *>(raw_user);
  if (!ctx || !ctx->tracker) return SilhouetteMaskRole::Occluder;
  const ActiveStrokeTile *st = ctx->tracker->findCachedTile(id.position);
  if (!st || !st->has_primary) return SilhouetteMaskRole::Occluder;
  return isPrimaryStrokeRole(resolveLiveEntityRole(*st, id))
             ? SilhouetteMaskRole::Target
             : SilhouetteMaskRole::Occluder;
}

[[nodiscard]] SilhouetteMaskRole
classifyStrokeAlert(const EntityId &id, const Domain::ItemType *,
                    const Domain::Item *, const void *raw_user) {
  const auto *ctx = static_cast<const StrokePassContext *>(raw_user);
  if (!ctx || !ctx->alert_overrides) return SilhouetteMaskRole::Occluder;
  const auto *entry = ctx->alert_overrides->findEntry(id.position);
  if (!entry) return SilhouetteMaskRole::Occluder;
  switch (id.type) {
  case EntityType::Ground:
    return entry->ground_is_doomed ? SilhouetteMaskRole::Target
                                   : SilhouetteMaskRole::Occluder;
  case EntityType::Creature: {
    const bool doomed =
        (id.stack_index == 1u) ? entry->npc_is_doomed : entry->monster_is_doomed;
    return doomed ? SilhouetteMaskRole::Target : SilhouetteMaskRole::Occluder;
  }
  case EntityType::Item:
    return ctx->alert_overrides->isItemDoomed(*entry, id.stack_index)
               ? SilhouetteMaskRole::Target
               : SilhouetteMaskRole::Occluder;
  case EntityType::Spawn: break;
  }
  return SilhouetteMaskRole::Occluder;
}

[[nodiscard]] bool isPrimaryStrokeTarget(const EntityId &id, const Domain::ItemType *t,
                                         const Domain::Item *it, const void *u) {
  return classifyStrokePrimary(id, t, it, u) == SilhouetteMaskRole::Target;
}
[[nodiscard]] bool isAlertStrokeTarget(const EntityId &id, const Domain::ItemType *t,
                                       const Domain::Item *it, const void *u) {
  return classifyStrokeAlert(id, t, it, u) == SilhouetteMaskRole::Target;
}

[[nodiscard]] uint8_t classifyStrokeGroup(const EntityId &id, const Domain::ItemType *t,
                                          const Domain::Item *, const void *u) noexcept {
  const auto *ctx = static_cast<const StrokePassContext *>(u);
  return classifyLayerGroup(id, t, ctx && ctx->tracker && ctx->tracker->useClosedOuterSilhouette());
}

[[nodiscard]] bool strokeChunkHasTarget(int32_t cx, int32_t cy, int16_t z, const void *u) {
  const auto *ctx = static_cast<const StrokePassContext *>(u);
  return ctx && ctx->tracker && ctx->tracker->hasTargetsInChunk(cx, cy, z);
}

[[nodiscard]] int clampI64ToInt(int64_t v) noexcept {
  return static_cast<int>(std::clamp<int64_t>(
      v, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
}

struct StrokePlan {
  ActiveStrokeSilhouetteTier tier = ActiveStrokeSilhouetteTier::None;
  int16_t front_z = Config::Map::GROUND_LAYER, vis_back_z = Config::Map::GROUND_LAYER;
  int16_t back_z = Config::Map::GROUND_LAYER;
  Domain::Position base_origin{};
  bool use_viewport_clip = false;
  int clip_min_x = 0, clip_min_y = 0, clip_max_x = 0, clip_max_y = 0;
  int shared_step = 1;
};

using B = ActiveStrokeSilhouetteBuilder;
using Tier = ActiveStrokeSilhouetteTier;

[[nodiscard]] bool resolveStrokePlan(const ActiveStrokeSilhouetteRequest &req,
                                     float safe_zoom, bool show_all_floors,
                                     Core::FloorVisibilityMode vis_mode,
                                     bool show_as_minimap,
                                     StrokePlan &plan) noexcept {
  plan = {};
  const auto *tracker = req.tracker;
  if (!tracker || !tracker->isActive() || !tracker->hasChanges()) return false;
  const auto vis = Rendering::FloorIterator::calculateRangeWithToggle(
      req.active_floor, show_all_floors, vis_mode);
  plan.front_z = static_cast<int16_t>(vis.end_z);
  plan.vis_back_z = static_cast<int16_t>(vis.start_z);
  const Domain::Position min_t = tracker->getWorldMinTile();
  const Domain::Position max_t = tracker->getWorldMaxTile();
  if (max_t.z < plan.front_z || min_t.z > plan.vis_back_z) return false;

  if (show_as_minimap || !req.sprite_manager ||
      !Core::RenderLodPolicy::isSpriteSilhouetteAllowed(safe_zoom)) {
    plan.tier = Tier::PerimeterAndWashLod;
    return false;
  }

  const int16_t min_vis_z = std::max(plan.front_z, min_t.z);
  plan.back_z = std::min(plan.vis_back_z, max_t.z);
  const float off_a =
      Rendering::FloorIterator::getFloorOffset(req.active_floor, req.active_floor);
  const float d0 =
      Rendering::FloorIterator::getFloorOffset(req.active_floor, min_vis_z) - off_a;
  const float d1 =
      Rendering::FloorIterator::getFloorOffset(req.active_floor, plan.back_z) - off_a;
  const int64_t p_span = static_cast<int64_t>(std::lround(std::abs(d1 - d0)));
  const int64_t span_w =
      (static_cast<int64_t>(max_t.x) - min_t.x + 1) * 32 + p_span + 64;
  const int64_t span_h =
      (static_cast<int64_t>(max_t.y) - min_t.y + 1) * 32 + p_span + 64;
  const int base_step = MagicWandPreviewContour::computeMaskStep(safe_zoom);

  if (tracker->tileCount() <= B::kUnclippedMaxTiles &&
      span_w <= B::kUnclippedMaxWorldDim &&
      span_h <= B::kUnclippedMaxWorldDim) {
    const Domain::Position first = tracker->getFirstTouchedTile();
    plan.tier = Tier::UnclippedSprite;
    plan.base_origin = {first.x, first.y, plan.back_z};
    plan.shared_step = computeSharedStep(
        static_cast<int>(span_w), static_cast<int>(span_h), base_step,
        B::kViewportMaxMaskDim, B::kViewportMaxMaskPixels);
    return true;
  }

  if (!req.has_viewport_clip_world_px ||
      req.vp_clip_min_x >= req.vp_clip_max_x ||
      req.vp_clip_min_y >= req.vp_clip_max_y) {
    plan.tier = Tier::PerimeterAndWashLod;
    return false;
  }

  const int32_t origin_tx = floorDivTilePx(req.vp_clip_min_x);
  const int32_t origin_ty = floorDivTilePx(req.vp_clip_min_y);
  auto relClip = [](int32_t vp, int32_t ot) noexcept {
    return clampI64ToInt(static_cast<int64_t>(vp) - static_cast<int64_t>(ot) * 32);
  };
  plan.tier = Tier::ViewportClippedSprite;
  plan.base_origin = {origin_tx, origin_ty, plan.back_z};
  plan.use_viewport_clip = true;
  plan.clip_min_x = relClip(req.vp_clip_min_x, origin_tx);
  plan.clip_min_y = relClip(req.vp_clip_min_y, origin_ty);
  plan.clip_max_x = relClip(req.vp_clip_max_x, origin_tx);
  plan.clip_max_y = relClip(req.vp_clip_max_y, origin_ty);
  plan.shared_step = computeSharedStep(
      plan.clip_max_x - plan.clip_min_x, plan.clip_max_y - plan.clip_min_y,
      base_step, B::kViewportMaxMaskDim, B::kViewportMaxMaskPixels);
  return true;
}

[[nodiscard]] ActiveStrokeSilhouetteCache::EnvKey
makeEnvKey(const ActiveStrokeSilhouetteRequest &req, float safe_zoom,
           bool use_clip_key, bool has_animated_targets,
           bool had_missing_masks) noexcept {
  const auto *vs = req.view_settings;
  const auto *alpha_cache =
      req.sprite_manager ? &req.sprite_manager->getAlphaMaskCache() : nullptr;
  const bool clip_key = use_clip_key && req.has_viewport_clip_world_px;
  return ActiveStrokeSilhouetteCache::EnvKey{
      .map = req.map,
      .tracker = req.tracker,
      .replace_overrides = req.replace_overrides,
      .client_data = req.client_data,
      .stroke_revision = req.tracker ? req.tracker->getRevision() : 0u,
      .replace_overrides_revision =
          req.replace_overrides ? req.replace_overrides->getOverrideRevision() : 0u,
      .map_mutation_epoch = req.map_mutation_epoch,
      .sprite_cache_generation =
          req.sprite_manager ? req.sprite_manager->getCacheGeneration() : 0u,
      .alpha_mask_count =
          (had_missing_masks && alpha_cache) ? alpha_cache->size() : 0u,
      .active_floor = req.active_floor,
      .show_all_floors = vs ? vs->show_all_floors : true,
      .vis_mode =
          vs ? vs->floor_visibility_mode : Core::FloorVisibilityMode::ClientVisible,
      .show_creatures = vs ? vs->show_creatures : true,
      .show_as_minimap = vs ? vs->show_as_minimap : false,
      .animate_items = vs ? vs->animate_items : true,
      .animate_creatures = vs ? vs->animate_creatures : true,
      .zoom_allows_anim = safe_zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD,
      .lod_active = Rendering::LODPolicy::isLodActive(safe_zoom),
      .far_zoom_lod = !Core::RenderLodPolicy::isSpriteSilhouetteAllowed(safe_zoom),
      .mask_step = MagicWandPreviewContour::computeMaskStep(safe_zoom),
      .zoom_q = req.extract_cpu_segments
                    ? static_cast<int>(std::lround(safe_zoom * 100.0f))
                    : 0,
      .extract_cpu_segments = req.extract_cpu_segments,
      .has_clip_key = clip_key,
      .clip_min_x = clip_key ? req.vp_clip_min_x : 0,
      .clip_min_y = clip_key ? req.vp_clip_min_y : 0,
      .clip_max_x = clip_key ? req.vp_clip_max_x : 0,
      .clip_max_y = clip_key ? req.vp_clip_max_y : 0,
      .anim_item_bucket = has_animated_targets ? (req.anim_item_ms / 100) : 0,
      .anim_creature_bucket =
          has_animated_targets ? (req.anim_creature_ms / 100) : 0,
  };
}

struct StrokeSeedSummary {
  bool exceeded_visible_cap = false;
  bool has_doomed = false;
  bool has_erase_aftermath = false;
  bool has_animated_targets = false;
  bool predecode_exceeded_cap = false;
  bool predecode_decoded_any = false;
};

void collectSeedsAndInspect(
    const ActiveStrokeSilhouetteRequest &req, const StrokePlan &plan,
    const SelectionPickContext &pick_ctx, bool show_creatures,
    bool animate_items, bool animate_creatures, float safe_zoom,
    ActiveStrokeSilhouetteCache &sc, StrokeSeedSummary &summary) {
  sc.primary_seeds.clear();
  sc.alert_seeds.clear();
  sc.primary_synthetic.clear();
  sc.alert_synthetic.clear();
  sc.predecode_ids.clear();
  sc.alert_overrides.clear();
  summary = {};

  auto *tracker = req.tracker;
  const auto &touched_mask = tracker->getTouchedMask();
  const float active_off =
      Rendering::FloorIterator::getFloorOffset(req.active_floor, req.active_floor);
  const bool zoom_allows_anim =
      safe_zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;

  const int16_t z_lo = std::max(plan.front_z, touched_mask.getMinTile().z);
  const int16_t z_hi = std::min(plan.vis_back_z, touched_mask.getMaxTile().z);

  if (plan.use_viewport_clip) {
    size_t visible_stroke_tiles = 0u;
    for (int16_t z = z_lo; z <= z_hi; ++z) {
      const int32_t dpx = static_cast<int32_t>(std::lround(
          Rendering::FloorIterator::getFloorOffset(req.active_floor, z) -
          active_off));
      const int32_t vis_min_x = floorDivTilePx(req.vp_clip_min_x + dpx);
      const int32_t vis_max_x = floorDivTilePx(req.vp_clip_max_x + dpx - 1);
      const int32_t vis_min_y = floorDivTilePx(req.vp_clip_min_y + dpx);
      const int32_t vis_max_y = floorDivTilePx(req.vp_clip_max_y + dpx - 1);
      visible_stroke_tiles += touched_mask.popcountInBounds(
          vis_min_x, vis_min_y, vis_max_x, vis_max_y, z,
          B::kViewportMaxVisibleTiles + 1u - visible_stroke_tiles);
      if (visible_stroke_tiles > B::kViewportMaxVisibleTiles) {
        summary.exceeded_visible_cap = true;
        return;
      }
    }

    // Only materialize & inspect tiles inside the overhang-expanded clip rect.
    for (int16_t z = z_lo; z <= z_hi; ++z) {
      const int32_t dpx = static_cast<int32_t>(std::lround(
          Rendering::FloorIterator::getFloorOffset(req.active_floor, z) -
          active_off));
      const int32_t pad_min_x = floorDivTilePx(req.vp_clip_min_x + dpx);
      const int32_t pad_max_x =
          floorDivTilePx(req.vp_clip_max_x + dpx + kMaxSpriteOverhangPx - 1);
      const int32_t pad_min_y = floorDivTilePx(req.vp_clip_min_y + dpx);
      const int32_t pad_max_y =
          floorDivTilePx(req.vp_clip_max_y + dpx + kMaxSpriteOverhangPx - 1);
      if (pad_min_x > pad_max_x || pad_min_y > pad_max_y) continue;

      const int32_t cx0 = Domain::floorDivChunk(pad_min_x);
      const int32_t cx1 = Domain::floorDivChunk(pad_max_x);
      const int32_t cy0 = Domain::floorDivChunk(pad_min_y);
      const int32_t cy1 = Domain::floorDivChunk(pad_max_y);
      for (int32_t cy = cy0; cy <= cy1; ++cy) {
        for (int32_t cx = cx0; cx <= cx1; ++cx) {
          const auto *ch = touched_mask.findChunk(cx, cy, z);
          if (!ch || ch->count == 0u) continue;
          const int32_t bx = cx * Domain::Chunk::SIZE;
          const int32_t by = cy * Domain::Chunk::SIZE;
          const int ly0 = std::max(0, pad_min_y - by);
          const int ly1 = std::min(31, pad_max_y - by);
          for (int ly = ly0; ly <= ly1; ++ly) {
            uint32_t word = ch->rows[static_cast<size_t>(ly)];
            while (word != 0u) {
              const int lx = std::countr_zero(word);
              word &= (word - 1u);
              const int32_t wx = bx + lx;
              if (wx < pad_min_x || wx > pad_max_x) continue;
              const Domain::Position pos{wx, by + ly, z};
              const ActiveStrokeTile *st = tracker->findTile(pos);
              if (!st) continue;
              if (st->has_primary) sc.primary_seeds.push_back(pos);
              if (st->has_alert) sc.alert_seeds.push_back(pos);
            }
          }
        }
      }
    }
  } else {
    touched_mask.forEachPosition([&](const Domain::Position &pos) {
      if (pos.z < plan.front_z || pos.z > plan.vis_back_z) return;
      const ActiveStrokeTile *st = tracker->findTile(pos);
      if (!st) return;
      if (st->has_primary) sc.primary_seeds.push_back(pos);
      if (st->has_alert) sc.alert_seeds.push_back(pos);
    });
  }

  if (!sc.alert_seeds.empty()) {
    sc.alert_overrides.rebuild(*req.map, req.replace_overrides, req.client_data,
                               *tracker, sc.alert_seeds);
  }

  const auto *alpha_cache =
      req.sprite_manager ? &req.sprite_manager->getAlphaMaskCache() : nullptr;
  const auto dims = TilePartCollector::makeDimsResolver(
      req.client_data, req.sprite_manager, nullptr);
  TilePartCollector collector(req.client_data, alpha_cache, pick_ctx, dims,
                              show_creatures);
  const StrokePassContext p_ctx{tracker, nullptr};
  const StrokePassContext a_ctx{tracker, &sc.alert_overrides};

  auto checkCreature = [&](const Domain::Creature &cr, bool &synth) {
    if (isCreatureMissingAppearance(cr, req.client_data)) synth = true;
    if (!summary.has_animated_targets && zoom_allows_anim &&
        isCreatureAnimated(cr, req.client_data, animate_items,
                           animate_creatures, safe_zoom)) {
      summary.has_animated_targets = true;
    }
  };
  auto checkItem = [&](const Domain::Item *it, bool &synth) {
    inspectTargetItem(it, TilePartCollector::lookupItemType(it, req.client_data),
                      req.client_data, req.technical_items, animate_items,
                      zoom_allows_anim, synth, summary.has_animated_targets);
  };
  auto predecode = [&](const Domain::Tile &tile, const Domain::Position &pos,
                       SilhouetteTargetPredicateFn pred, const void *ctx) {
    predecodeTileTargets(collector, tile, pos, pred, ctx, req.sprite_manager,
                         alpha_cache, sc.predecode_ids,
                         B::kMaxSyncPredecodeSprites,
                         summary.predecode_exceeded_cap,
                         summary.predecode_decoded_any);
  };

  for (const Domain::Position &pos : sc.primary_seeds) {
    const ActiveStrokeTile *st = tracker->findCachedTile(pos);
    const Domain::Tile *tile =
        resolveEffectiveLiveTile(*req.map, req.replace_overrides, pos);
    if (!st || !tile) continue;
    bool synth = false;
    if (tile->hasGround() && isPrimaryStrokeRole(st->ground_role)) {
      checkItem(tile->getGround(), synth);
    }
    const auto &items = tile->getItems();
    for (size_t i = 0, n = std::min(items.size(), st->item_roles.size()); i < n; ++i) {
      if (isPrimaryStrokeRole(st->item_roles[i])) checkItem(items[i].get(), synth);
    }
    if (show_creatures) {
      if (const auto *m = tile->getMonster(); m && isPrimaryStrokeRole(st->monster_role)) {
        checkCreature(*m, synth);
      }
      if (const auto *npc = tile->getNpc(); npc && isPrimaryStrokeRole(st->npc_role)) {
        checkCreature(*npc, synth);
      }
    }
    if (synth) sc.primary_synthetic.push_back(pos);
    predecode(*tile, pos, &isPrimaryStrokeTarget, &p_ctx);
  }

  for (const Domain::Position &pos : sc.alert_seeds) {
    const ActiveStrokeTile *st = tracker->findCachedTile(pos);
    if (!st) continue;
    bool synth = false, has_removed = false;
    if (st->removed_ground) { has_removed = true; checkItem(&*st->removed_ground, synth); }
    for (const auto &it : st->removed_items) { has_removed = true; checkItem(&it, synth); }
    if (show_creatures && st->removed_monster) {
      has_removed = true;
      checkCreature(*st->removed_monster, synth);
    }
    if (show_creatures && st->removed_npc) {
      has_removed = true;
      checkCreature(*st->removed_npc, synth);
    }
    if (has_removed) {
      summary.has_doomed = true;
    } else if (st->is_deleted_to_void) {
      summary.has_erase_aftermath = true;
      synth = true;
    }
    if (synth) sc.alert_synthetic.push_back(pos);
    if (const auto *entry = sc.alert_overrides.findEntry(pos)) {
      predecode(entry->tile, pos, &isAlertStrokeTarget, &a_ctx);
    }
  }
}

} // namespace

void ActiveStrokeSilhouetteCache::clear() noexcept {
  has_key = needs_progressive_predecode = false;
  key = {};
  silhouette_scratch.clear();
  alert_overrides.clear();
  primary_seeds.clear(); alert_seeds.clear();
  primary_synthetic.clear(); alert_synthetic.clear();
  predecode_ids.clear();
  primary_groups.clear(); alert_groups.clear();
  result.reset();
}

void ActiveStrokeSilhouetteBuilder::build(
    const ActiveStrokeSilhouetteRequest &req, ActiveStrokeSilhouetteResult &out,
    ActiveStrokeSilhouetteCache *scratch_host) {
  out.reset();
  if (!req.map || !req.tracker || !req.tracker->isActive() ||
      !req.tracker->hasChanges()) {
    return;
  }

  const float safe_zoom = (req.zoom > 0.0f) ? req.zoom : 1.0f;
  const auto *vs = req.view_settings;
  StrokePlan plan{};
  if (!resolveStrokePlan(
          req, safe_zoom, vs ? vs->show_all_floors : true,
          vs ? vs->floor_visibility_mode : Core::FloorVisibilityMode::ClientVisible,
          vs ? vs->show_as_minimap : false, plan)) {
    out.tier = plan.tier;
    out.active = (plan.tier == Tier::PerimeterAndWashLod);
    return;
  }
  out.tier = plan.tier;

  SelectionPickContext pick_ctx{};
  pick_ctx.view_settings = vs;
  pick_ctx.sprite_manager = req.sprite_manager;
  pick_ctx.current_floor = req.active_floor;
  pick_ctx.zoom = safe_zoom;
  pick_ctx.anim_time_ms = req.anim_item_ms;
  pick_ctx.anim_creature_ms = req.anim_creature_ms;
  pick_ctx.allow_lazy_decode = false;
  pick_ctx.map_mutation_epoch = req.map_mutation_epoch;
  pick_ctx.fluid_mapping = req.map->getFormatProfile().fluid_mapping;

  ActiveStrokeSilhouetteCache local_cache;
  ActiveStrokeSilhouetteCache &sc = scratch_host ? *scratch_host : local_cache;
  StrokeSeedSummary summary{};
  collectSeedsAndInspect(req, plan, pick_ctx, vs ? vs->show_creatures : true,
                         vs ? vs->animate_items : true,
                         vs ? vs->animate_creatures : true, safe_zoom, sc,
                         summary);
  if (summary.exceeded_visible_cap) {
    out.tier = Tier::PerimeterAndWashLod;
    out.active = true;
    return;
  }

  const int search_range = TilePartCollector::computeSearchRange(
      req.client_data, req.sprite_manager, 8, &sc.search_range_cache);
  const int close_rad =
      req.tracker->useClosedOuterSilhouette() ? kCarpetHoleCloseRadiusPx : 0;

  auto runPass = [&](bool is_alert, int min_step,
                     UnifiedSilhouetteResult &dst) -> bool {
    auto &groups = is_alert ? sc.alert_groups : sc.primary_groups;
    const auto &seeds = is_alert ? sc.alert_seeds : sc.primary_seeds;
    const auto &synth = is_alert ? sc.alert_synthetic : sc.primary_synthetic;
    groups.clear();
    if (seeds.empty() && synth.empty()) return false;

    const bool use_alert_ov = is_alert && sc.alert_overrides.isActive();
    Domain::CompositeTileOverrideProvider composite(
        use_alert_ov ? &sc.alert_overrides : nullptr, req.replace_overrides);
    const Domain::ITileOverrideProvider *eff_ov =
        use_alert_ov
            ? (req.replace_overrides
                   ? static_cast<const Domain::ITileOverrideProvider *>(&composite)
                   : static_cast<const Domain::ITileOverrideProvider *>(
                         &sc.alert_overrides))
            : req.replace_overrides;

    StrokePassContext ctx{req.tracker, is_alert ? &sc.alert_overrides : nullptr};
    UnifiedSilhouetteInput in{};
    in.map = req.map; in.tile_override = eff_ov; in.client_data = req.client_data;
    in.pick_ctx = &pick_ctx; in.base_origin = plan.base_origin;
    in.active_floor = req.active_floor; in.front_z = plan.front_z; in.back_z = plan.back_z;
    in.search_range = search_range; in.extract_cpu_segments = req.extract_cpu_segments;
    in.has_viewport_clip_px = plan.use_viewport_clip;
    in.clip_min_x = plan.clip_min_x; in.clip_min_y = plan.clip_min_y;
    in.clip_max_x = plan.clip_max_x; in.clip_max_y = plan.clip_max_y;
    in.max_mask_dim_override = kViewportMaxMaskDim;
    in.max_mask_pixels_override = kViewportMaxMaskPixels;
    in.min_step_override = min_step;
    in.seed_tiles = seeds; in.synthetic_solid_tiles = synth;
    in.classify_fn = is_alert ? &classifyStrokeAlert : &classifyStrokePrimary;
    in.classify_group_fn = &classifyStrokeGroup;
    in.chunk_has_target_fn = &strokeChunkHasTarget;
    in.cutout_same_diag_ne_occluders = true;
    in.close_target_holes_radius_px = close_rad;
    in.user_data = &ctx; in.out_packed_groups = &groups;
    const bool ok = UnifiedSilhouetteMask::build(in, dst, &sc.silhouette_scratch);
    out.had_missing_masks |= dst.had_missing_masks;
    return ok && dst.mask.isValid();
  };

  if (!sc.primary_seeds.empty() || !sc.primary_synthetic.empty()) {
    out.has_primary = runPass(false, plan.shared_step, out.primary);
  }
  if (!sc.alert_seeds.empty() || !sc.alert_synthetic.empty()) {
    const PreviewAlertKind kind =
        summary.has_doomed
            ? PreviewAlertKind::DoomedEntities
            : (summary.has_erase_aftermath ? PreviewAlertKind::LiveEraseAftermath
                                           : PreviewAlertKind::None);
    if (kind != PreviewAlertKind::None) {
      const int alert_step =
          out.has_primary ? std::max(plan.shared_step, out.primary.mask.step)
                          : plan.shared_step;
      if (runPass(true, alert_step, out.alert)) {
        out.has_alert = true;
        out.alert_kind = kind;
      }
    }
  }

  // Guarantee identical step across Pass 1 and Pass 2 for seam suppression.
  if (out.has_primary && out.has_alert &&
      out.primary.mask.step != out.alert.mask.step) {
    const int unified_step =
        std::max(out.primary.mask.step, out.alert.mask.step);
    if (out.primary.mask.step < unified_step) {
      out.has_primary = runPass(false, unified_step, out.primary);
    } else if (out.alert.mask.step < unified_step) {
      out.has_alert = runPass(true, unified_step, out.alert);
    }
  }

  if (out.has_primary && out.has_alert &&
      out.alert_kind == PreviewAlertKind::DoomedEntities) {
    suppressGroundDoomedBorderSeam(out.primary, sc.primary_groups, out.alert,
                                   sc.alert_groups, req.extract_cpu_segments,
                                   &sc.silhouette_scratch);
  }

  out.had_missing_masks |= summary.predecode_exceeded_cap;
  out.has_animated_targets = summary.has_animated_targets;
  out.active = out.has_primary || out.has_alert;
  if (scratch_host) {
    scratch_host->needs_progressive_predecode =
        summary.predecode_exceeded_cap && summary.predecode_decoded_any;
  }
}

const ActiveStrokeSilhouetteResult &
ActiveStrokeSilhouetteBuilder::updateCached(
    const ActiveStrokeSilhouetteRequest &req,
    ActiveStrokeSilhouetteCache &cache) {
  if (!req.map || !req.tracker || !req.tracker->isActive() ||
      !req.tracker->hasChanges()) {
    if (cache.has_key || cache.result.active) cache.clear();
    return cache.result;
  }

  const float safe_zoom = (req.zoom > 0.0f) ? req.zoom : 1.0f;
  auto isVpSensitive = [](Tier t) noexcept {
    return t == Tier::ViewportClippedSprite || t == Tier::PerimeterAndWashLod;
  };
  const auto lookup_key = makeEnvKey(
      req, safe_zoom, cache.has_key && isVpSensitive(cache.result.tier),
      cache.result.has_animated_targets, cache.result.had_missing_masks);
  if (cache.has_key && !cache.needs_progressive_predecode &&
      cache.key == lookup_key) {
    return cache.result;
  }

  build(req, cache.result, &cache);
  if (cache.result.has_primary && cache.result.primary.mask.isValid()) {
    cache.result.primary.mask.revision = cache.next_revision++;
  }
  if (cache.result.has_alert && cache.result.alert.mask.isValid()) {
    cache.result.alert.mask.revision = cache.next_revision++;
  }

  cache.has_key = true;
  cache.key = makeEnvKey(req, safe_zoom, isVpSensitive(cache.result.tier),
                         cache.result.has_animated_targets,
                         cache.result.had_missing_masks);
  return cache.result;
}

} // namespace MapEditor::AppLogic
