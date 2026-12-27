#include "BucketRegionPreview.h"

#include "Application/Selection/MagicWandPreviewContour.h"
#include "Application/Selection/UnifiedSilhouetteRaster.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/HouseBrush.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/BrushSettingsService.h"
#include "Services/Map/Fill/BucketRegionInternal.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include "Services/Map/Fill/ScatterEraseFillStrategies.h"
#include "Services/Map/Fill/SurfaceFillStrategies.h"
#include "Services/Map/GroundFloodFillTarget.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace MapEditor::AppLogic {

namespace Fill = Services::Map::Fill;
using Domain::Selection::EntityId;
using Domain::Selection::EntityType;

namespace {

struct BucketMaskUserData {
  const BucketRegionResult *region = nullptr;
  const Core::FlatHashSet<EntityId, Domain::Selection::EntityIdHash>
      *entity_set = nullptr;
  const Brushes::BrushRegistry *registry = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  const Domain::ChunkedMap *map = nullptr;
  const Brushes::IBrush *brush = nullptr;
  bool leave_unique_items = true;
  const Services::Map::GroundPatchMatcher *ground_matcher = nullptr;
};

SilhouetteMaskRole classifyBucketEntity(const EntityId &id,
                                        const Domain::ItemType *type,
                                        const Domain::Item *item,
                                        const void *raw_user) {
  const auto *data = static_cast<const BucketMaskUserData *>(raw_user);
  const auto *region = data->region;
  const Domain::Position &pos = id.position;
  const bool onFloor =
      !region->tiles.empty() && pos.z == region->tiles.front().z;
  const auto &b = region->clamped_bounds;
  const bool inGuard =
      onFloor && region->viewport_clipped && !region->selection_masked &&
      data->map != nullptr && region->guard_match != BucketGuardMatch::None &&
      (pos.x < b.min_x || pos.x > b.max_x || pos.y < b.min_y ||
       pos.y > b.max_y) &&
      pos.x >= b.min_x - 1 && pos.x <= b.max_x + 1 && pos.y >= b.min_y - 1 &&
      pos.y <= b.max_y + 1 && region->target_bitset.hasNeighbor8(pos.x, pos.y);

  if (!region->is_ground_like) {
    if (data->entity_set && data->entity_set->contains(id)) {
      return SilhouetteMaskRole::Target;
    }
    if (inGuard && id.type == EntityType::Item && item && data->registry) {
      const auto gm = region->guard_match;
      if (gm == BucketGuardMatch::BorderOnly) {
        const auto *gt = region->constrained_to_room ? data->map->getTile(pos)
                                                     : nullptr;
        const bool blocked =
            gt && Fill::isWallOrDoorTile(*gt, data->registry, data->client_data);
        return (!blocked && data->ground_matcher &&
                data->ground_matcher->itemBelongsToTargetBorder(*item))
                   ? SilhouetteMaskRole::Target
                   : SilhouetteMaskRole::Occluder;
      }
      if (gm == BucketGuardMatch::WallBrush && region->source_surface_brush) {
        const auto *wb = Fill::resolveBaseWallBrush(*item, *data->registry);
        return (wb && (wb == region->source_surface_brush ||
                       region->source_surface_brush->ownsItem(item)))
                   ? SilhouetteMaskRole::Target
                   : SilhouetteMaskRole::Occluder;
      }
      if (gm == BucketGuardMatch::WallAny) {
        return Fill::resolveBaseWallBrush(*item, *data->registry)
                   ? SilhouetteMaskRole::Target
                   : SilhouetteMaskRole::Occluder;
      }
      if (gm == BucketGuardMatch::SurfaceBrush &&
          region->source_surface_brush) {
        return region->source_surface_brush->ownsItem(item)
                   ? SilhouetteMaskRole::Target
                   : SilhouetteMaskRole::Occluder;
      }
      if (gm == BucketGuardMatch::EraserItem) {
        return (item->getServerId() == region->source_match_item_id &&
                !(data->leave_unique_items && item->hasSpecialAttributes()))
                   ? SilhouetteMaskRole::Target
                   : SilhouetteMaskRole::Occluder;
      }
    }
    return SilhouetteMaskRole::Occluder;
  }

  if (onFloor && region->target_bitset.contains(pos.x, pos.y)) {
    return SilhouetteRaster::classifyGroundRole(id, type, item, data->registry);
  }
  if (inGuard) {
    if (const auto *t = data->map->getTile(pos)) {
      bool match = false;
      const auto gm = region->guard_match;
      if (gm == BucketGuardMatch::GroundPatch) {
        match = data->ground_matcher && data->ground_matcher->matchesGround(t);
      } else if (gm == BucketGuardMatch::RoomFloorSameGround &&
                 t->hasGround() &&
                 !Fill::isWallOrDoorTile(*t, data->registry,
                                         data->client_data)) {
        const auto *gb =
            data->registry
                ? Brushes::GroundBrush::resolveGroundBrush(*data->registry, *t)
                : nullptr;
        match = region->source_ground_brush
                    ? (gb == region->source_ground_brush)
                    : (!gb &&
                       t->getGround()->getServerId() == region->raw_ground_id);
      } else if (gm == BucketGuardMatch::RoomFloorAnyGround && data->brush &&
                 t->hasGround() &&
                 !Fill::isWallOrDoorTile(*t, data->registry,
                                         data->client_data)) {
        match = Fill::BucketInternal::roomPredicateMatches(
            *data->map, *t, pos, *data->brush, region->erase_mode);
      } else if (gm == BucketGuardMatch::EraserGround && t->hasGround()) {
        match = t->getGround()->getServerId() == region->source_match_item_id &&
                !(data->leave_unique_items &&
                  t->getGround()->hasSpecialAttributes());
      }
      if (match) {
        return SilhouetteRaster::classifyGroundRole(id, type, item,
                                                    data->registry);
      }
    }
  }
  if (id.type == EntityType::Item && item && !region->selection_masked &&
      region->source_ground_brush && onFloor && data->registry) {
    const uint16_t sid = static_cast<uint16_t>(item->getServerId());
    if (data->registry->isRegisteredBorderItem(sid) &&
        region->source_ground_brush->isBorderItem(sid) &&
        region->target_bitset.hasNeighbor8(pos.x, pos.y)) {
      return SilhouetteMaskRole::Target;
    }
  }
  return SilhouetteMaskRole::Occluder;
}

bool canReuseBucketRegion(
    const BucketRegionResult &region, const Domain::Position &cursorPos,
    uint16_t hoveredItemId, const Brushes::IBrush *brush,
    const Brushes::BrushRegistry *registry,
    const Services::ClientDataService *clientData, bool leaveUniqueItems,
    const Domain::ChunkedMap &liveMap, const Domain::Position &liveCursor,
    uint16_t liveHoveredItemId) {
  if (liveCursor == cursorPos && liveHoveredItemId == hoveredItemId) {
    return true;
  }
  if (!region.valid || liveCursor.z != cursorPos.z) {
    return false;
  }
  if (region.selection_masked) {
    return region.target_bitset.contains(liveCursor.x, liveCursor.y);
  }
  const auto *tile = liveMap.getTile(liveCursor);
  if (brush && brush->getType() == Brushes::BrushType::Ground) {
    if (!region.border_only_swap && liveHoveredItemId == 0 &&
        !(region.has_synthetic_void_tiles && tile &&
          tile->getItemCount() > 0)) {
      if (!region.target_bitset.contains(liveCursor.x, liveCursor.y)) {
        return false;
      }
      if (region.constrained_to_room && tile &&
          Fill::isWallOrDoorTile(*tile, registry, clientData)) {
        return false;
      }
      return true;
    }
    if (!registry) {
      return false;
    }
    Services::Map::GroundFloodFillOptions opts;
    opts.constrain_to_room = region.constrained_to_room;
    opts.client_data = clientData;
    opts.max_radius = Fill::kDefaultMaxFloodRadius;
    opts.hovered_item_id = liveHoveredItemId;
    const auto seed = Services::Map::resolveGroundFillSeed(
        liveMap, *registry, clientData, liveCursor,
        *static_cast<const Brushes::GroundBrush *>(brush), &opts);
    if (region.border_only_swap) {
      return seed.kind == Services::Map::GroundFillSeed::Kind::BorderOnly &&
             seed.sourceBrush == region.source_ground_brush &&
             region.target_bitset.contains(seed.seedPos.x, seed.seedPos.y);
    }
    return seed.kind == Services::Map::GroundFillSeed::Kind::GroundPatch &&
           seed.sourceBrush == region.source_ground_brush &&
           seed.rawGroundId == region.raw_ground_id &&
           seed.matchEmpty == region.has_synthetic_void_tiles &&
           region.target_bitset.contains(seed.seedPos.x, seed.seedPos.y);
  }
  if (!region.target_bitset.contains(liveCursor.x, liveCursor.y)) {
    return false;
  }
  if (brush &&
      (brush->getType() == Brushes::BrushType::Carpet ||
       brush->getType() == Brushes::BrushType::Table) &&
      registry &&
      Fill::resolveTopSurfaceBrush(tile, *registry, brush->getType()) !=
          region.source_surface_brush) {
    return false;
  }
  if (brush && brush->getType() == Brushes::BrushType::Eraser) {
    uint32_t liveMatchId = 0;
    bool liveMatchGround = false;
    if (!Fill::resolveTopEraserTarget(tile, registry, leaveUniqueItems,
                                      region.super_erase, liveMatchId,
                                      liveMatchGround)) {
      return false;
    }
    return liveMatchId == region.source_match_item_id &&
           liveMatchGround == region.source_match_ground;
  }
  return true;
}

struct BrushKeyParams {
  uint32_t house_id = 0;
  uint32_t flag_bits = 0;
  uint16_t zone_id = 0;
  bool leave_unique_items = true;
  bool zero_thickness = false;
};

BrushKeyParams extractBrushKeyParams(const BucketPreviewRequest &req) {
  BrushKeyParams p;
  p.leave_unique_items =
      !req.brush_settings || req.brush_settings->getEraserLeaveUniqueItems();
  if (req.brush->getType() == Brushes::BrushType::House) {
    p.house_id = static_cast<const Brushes::HouseBrush *>(req.brush)->getHouseId();
  } else if (req.brush->getType() == Brushes::BrushType::Flag) {
    p.flag_bits = static_cast<uint32_t>(
        static_cast<const Brushes::FlagBrush *>(req.brush)->getFlag());
  } else if (req.brush->getType() == Brushes::BrushType::Zone) {
    p.zone_id = static_cast<const Brushes::ZoneBrush *>(req.brush)->getZoneId();
  } else if (req.brush->getType() == Brushes::BrushType::Doodad) {
    const auto *db = static_cast<const Brushes::DoodadBrush *>(req.brush);
    const bool use_custom =
        req.brush_settings && req.brush_settings->getUseCustomThickness();
    const float thick =
        use_custom
            ? std::clamp(req.brush_settings->getCustomThicknessMod(), 0.0f, 1.0f)
            : std::clamp(db->getThickness(), 0.0f, 1.0f);
    p.zero_thickness =
        (thick <= 0.0f) && (use_custom || db->getThicknessDenominator() > 0);
  }
  return p;
}

void swapActiveWithStandby(BucketRegionPreviewCache &cache,
                           BucketRegionPreviewCache::StandbySlot &slot,
                           bool active_fresh) {
  std::swap(cache.region, slot.region);
  std::swap(cache.target_entity_set, slot.target_entity_set);
  std::swap(cache.preview, slot.preview);
  std::swap(cache.cursor_pos, slot.cursor_pos);
  std::swap(cache.hovered_item_id, slot.hovered_item_id);
  std::swap(cache.alpha_mask_count, slot.alpha_mask_count);
  std::swap(cache.silhouette_result.had_missing_masks, slot.had_missing_masks);
  slot.occupied = active_fresh &&
                  (slot.region.valid || !slot.preview.badge_text.empty());
  slot.last_use_order = ++cache.use_clock;
}

void parkActiveIntoStandby(BucketRegionPreviewCache &cache) {
  if (!cache.region.valid) {
    return;
  }
  size_t victim = 0;
  for (size_t i = 0; i < BucketRegionPreviewCache::kStandbySlotCount; ++i) {
    if (!cache.standby_slots[i].occupied) {
      victim = i;
      break;
    }
    if (cache.standby_slots[i].last_use_order <
        cache.standby_slots[victim].last_use_order) {
      victim = i;
    }
  }
  auto &slot = cache.standby_slots[victim];
  std::swap(cache.region, slot.region);
  std::swap(cache.target_entity_set, slot.target_entity_set);
  std::swap(cache.preview, slot.preview);
  slot.cursor_pos = cache.cursor_pos;
  slot.hovered_item_id = cache.hovered_item_id;
  slot.alpha_mask_count = cache.alpha_mask_count;
  slot.had_missing_masks = cache.silhouette_result.had_missing_masks;
  slot.occupied = true;
  slot.last_use_order = ++cache.use_clock;
}

bool tryReuseCachedRegion(const BucketPreviewRequest &req,
                          BucketRegionPreviewCache &cache, size_t mask_count) {
  const bool active_fresh = !cache.silhouette_result.had_missing_masks ||
                            cache.alpha_mask_count == mask_count;
  if (active_fresh &&
      cache.canReuseAtCursor(*req.map, req.cursor_pos, req.hovered_item_id)) {
    return true;
  }
  for (auto &slot : cache.standby_slots) {
    if (!slot.occupied) {
      continue;
    }
    if (slot.had_missing_masks && slot.alpha_mask_count != mask_count) {
      continue;
    }
    if (canReuseBucketRegion(slot.region, slot.cursor_pos, slot.hovered_item_id,
                             cache.brush, cache.registry, cache.client_data,
                             cache.leave_unique_items, *req.map, req.cursor_pos,
                             req.hovered_item_id)) {
      swapActiveWithStandby(cache, slot, active_fresh);
      cache.preview.revision = cache.next_revision++;
      if (cache.preview.unified_mask.isValid()) {
        cache.preview.unified_mask.revision = cache.preview.revision;
      }
      return true;
    }
  }
  if (active_fresh) {
    parkActiveIntoStandby(cache);
  }
  return false;
}

bool rebuildBucketSilhouette(const BucketPreviewRequest &req,
                             const Domain::ViewportTileBounds &clamped,
                             bool show_all, Core::FloorVisibilityMode vis_mode,
                             bool leave_unique,
                             BucketRegionPreviewCache &cache) {
  SelectionPickContext pick_ctx{};
  pick_ctx.view_settings = req.view_settings;
  pick_ctx.sprite_manager = req.sprite_manager;
  pick_ctx.current_floor = req.active_floor;
  pick_ctx.zoom = req.zoom;
  pick_ctx.anim_time_ms = req.anim_item_ms;
  pick_ctx.anim_creature_ms = req.anim_creature_ms;
  pick_ctx.allow_lazy_decode = false;
  pick_ctx.map_mutation_epoch = req.map_mutation_epoch;
  pick_ctx.build_hover_hatch = req.build_hatch;
  pick_ctx.extract_cpu_segments = req.extract_cpu_segments;
  if (req.map) {
    pick_ctx.fluid_mapping = req.map->getFormatProfile().fluid_mapping;
  }

  const auto fr = Rendering::FloorIterator::calculateRangeWithToggle(
      req.active_floor, show_all, vis_mode);
  const int16_t target_z = cache.region.tiles.front().z;
  const int16_t front_z =
      std::min<int16_t>(static_cast<int16_t>(fr.end_z), target_z);
  const int16_t back_z = target_z;

  std::optional<Services::Map::GroundPatchMatcher> guard_matcher;
  if (cache.region.viewport_clipped && !cache.region.selection_masked &&
      (cache.region.guard_match == BucketGuardMatch::GroundPatch ||
       cache.region.guard_match == BucketGuardMatch::BorderOnly) &&
      (cache.region.source_ground_brush || cache.region.raw_ground_id != 0)) {
    guard_matcher.emplace(*req.registry, req.client_data,
                          cache.region.source_ground_brush,
                          cache.region.raw_ground_id, false);
  }
  BucketMaskUserData user_data{&cache.region,
                               &cache.target_entity_set,
                               req.registry,
                               req.client_data,
                               req.map,
                               req.brush,
                               leave_unique,
                               guard_matcher ? &*guard_matcher : nullptr};
  UnifiedSilhouetteInput sil_in;
  sil_in.map = req.map;
  sil_in.client_data = req.client_data;
  sil_in.pick_ctx = &pick_ctx;
  sil_in.base_origin = cache.preview.origin;
  sil_in.active_floor = req.active_floor;
  sil_in.front_z = front_z;
  sil_in.back_z = back_z;
  sil_in.search_range = TilePartCollector::computeSearchRange(
      req.client_data, req.sprite_manager, 8, &cache.search_range_cache);
  sil_in.disallow_downsample =
      !cache.region.is_ground_like &&
      cache.region.target_entities.size() <=
          MagicWandPreviewContour::kMaxPerEntitySilhouettes;
  sil_in.extract_cpu_segments = req.extract_cpu_segments;
  sil_in.build_hatch = req.build_hatch;
  sil_in.has_viewport_clip_px =
      (clamped.min_x <= clamped.max_x && clamped.min_y <= clamped.max_y);
  if (sil_in.has_viewport_clip_px) {
    const float ts = Config::Rendering::TILE_SIZE;
    sil_in.clip_min_x =
        static_cast<int>((clamped.min_x - cache.preview.origin.x) * ts);
    sil_in.clip_min_y =
        static_cast<int>((clamped.min_y - cache.preview.origin.y) * ts);
    sil_in.clip_max_x =
        static_cast<int>((clamped.max_x + 1 - cache.preview.origin.x) * ts);
    sil_in.clip_max_y =
        static_cast<int>((clamped.max_y + 1 - cache.preview.origin.y) * ts);
  }
  sil_in.seed_tiles = cache.region.tiles;
  sil_in.synthetic_solid_tiles = cache.region.synthetic_solid_tiles;
  sil_in.classify_fn = &classifyBucketEntity;
  sil_in.user_data = &user_data;

  if (!UnifiedSilhouetteMask::build(sil_in, cache.silhouette_result)) {
    return false;
  }
  cache.silhouette_result.mask.revision = cache.preview.revision;
  cache.preview.unified_mask = std::move(cache.silhouette_result.mask);
  if (req.extract_cpu_segments) {
    cache.preview.contour_segments =
        std::move(cache.silhouette_result.contour_segments);
    cache.preview.hatch_segments =
        std::move(cache.silhouette_result.hatch_segments);
  }
  cache.preview.use_sprite_silhouettes = true;
  return true;
}

} // namespace

void BucketRegionPreviewCache::clear() noexcept {
  has_key = false;
  map = nullptr;
  client_data = nullptr;
  registry = nullptr;
  sprite_manager = nullptr;
  brush = nullptr;
  map_mutation_epoch = 0;
  registry_epoch = 0;
  sprite_cache_generation = 0;
  alpha_mask_count = 0;
  selection_revision = 0;
  selection_masked = false;
  house_id = 0;
  flag_bits = 0;
  zone_id = 0;
  leave_unique_items = true;
  zero_thickness = false;
  active_floor = 7;
  show_all_floors = true;
  vis_mode = Core::FloorVisibilityMode::ClientVisible;
  show_creatures = true;
  animate_items = true;
  animate_creatures = true;
  ignore_room_walls = false;
  erase_mode = false;
  hovered_item_id = 0;
  build_hatch = true;
  extract_cpu_segments = false;
  mask_step = 1;
  zoom_q = 100;
  cursor_pos = {};
  bounds = {};
  region.reset();
  target_entity_set.clear();
  silhouette_result.resetForBuild();
  preview = {};
  for (auto &slot : standby_slots) {
    slot.occupied = false;
    slot.last_use_order = 0;
    slot.alpha_mask_count = 0;
    slot.had_missing_masks = false;
    slot.cursor_pos = {};
    slot.hovered_item_id = 0;
    slot.region.reset();
    slot.target_entity_set.clear();
    slot.preview = {};
  }
  use_clock = 0;
}

bool BucketRegionPreviewCache::canReuseAtCursor(
    const Domain::ChunkedMap &liveMap, const Domain::Position &liveCursor,
    uint16_t liveHoveredItemId) const {
  if (!has_key) {
    return false;
  }
  return canReuseBucketRegion(region, cursor_pos, hovered_item_id, brush,
                              registry, client_data, leave_unique_items,
                              liveMap, liveCursor, liveHoveredItemId);
}

bool BucketRegionPreview::update(const BucketPreviewRequest &req,
                                 BucketRegionPreviewCache &cache) {
  if (!req.map || !req.registry || !req.brush) {
    cache.clear();
    return false;
  }

  const auto clamped =
      Fill::clampViewportBounds(*req.map, req.viewport_bounds);
  const auto *vs = req.view_settings;
  const bool show_all = vs ? vs->show_all_floors : true;
  const auto vis_mode =
      vs ? vs->floor_visibility_mode : Core::FloorVisibilityMode::ClientVisible;
  const bool show_creatures = vs ? vs->show_creatures : true;
  const bool anim_items = vs ? vs->animate_items : true;
  const bool anim_creatures = vs ? vs->animate_creatures : true;
  const uint64_t reg_epoch = req.registry->getMutationEpoch();
  const uint64_t spr_gen =
      req.sprite_manager ? req.sprite_manager->getCacheGeneration() : 0u;
  const size_t mask_count =
      req.sprite_manager ? req.sprite_manager->getAlphaMaskCache().size() : 0u;
  const int mask_step = MagicWandPreviewContour::computeMaskStep(req.zoom);
  const int zoom_q = static_cast<int>(std::lround(req.zoom * 100.0f));
  const bool sel_masked = !req.selection_mask.empty();
  const BrushKeyParams bp = extractBrushKeyParams(req);

  const bool env_match =
      cache.has_key && cache.map == req.map &&
      cache.map_mutation_epoch == req.map_mutation_epoch &&
      cache.client_data == req.client_data && cache.registry == req.registry &&
      cache.registry_epoch == reg_epoch &&
      cache.sprite_manager == req.sprite_manager &&
      cache.sprite_cache_generation == spr_gen && cache.brush == req.brush &&
      cache.selection_masked == sel_masked &&
      (!sel_masked || cache.selection_revision == req.selection_revision) &&
      cache.house_id == bp.house_id && cache.flag_bits == bp.flag_bits &&
      cache.zone_id == bp.zone_id &&
      cache.leave_unique_items == bp.leave_unique_items &&
      cache.zero_thickness == bp.zero_thickness &&
      cache.active_floor == req.active_floor &&
      cache.show_all_floors == show_all && cache.vis_mode == vis_mode &&
      cache.show_creatures == show_creatures &&
      cache.animate_items == anim_items &&
      cache.animate_creatures == anim_creatures &&
      cache.ignore_room_walls == req.ignore_room_walls &&
      cache.erase_mode == req.erase_mode &&
      cache.build_hatch == req.build_hatch &&
      cache.extract_cpu_segments == req.extract_cpu_segments &&
      cache.mask_step == mask_step &&
      (!req.extract_cpu_segments || !req.build_hatch ||
       cache.zoom_q == zoom_q) &&
      cache.bounds == clamped;

  if (env_match) {
    if (tryReuseCachedRegion(req, cache, mask_count)) {
      return cache.preview.valid;
    }
  } else {
    for (auto &slot : cache.standby_slots) {
      slot.occupied = false;
    }
  }

  BucketRegionInput collect_in;
  collect_in.map = req.map;
  collect_in.registry = req.registry;
  collect_in.brush_settings = req.brush_settings;
  collect_in.client_data = req.client_data;
  collect_in.brush = req.brush;
  collect_in.cursor_pos = req.cursor_pos;
  collect_in.viewport_bounds = clamped;
  collect_in.ignore_room_walls = req.ignore_room_walls;
  collect_in.erase_mode = req.erase_mode;
  collect_in.hovered_item_id = req.hovered_item_id;
  collect_in.selection_mask = req.selection_mask;
  const bool has_region =
      BucketRegionCollector::collect(collect_in, cache.region);

  cache.has_key = true;
  cache.map = req.map;
  cache.client_data = req.client_data;
  cache.registry = req.registry;
  cache.sprite_manager = req.sprite_manager;
  cache.brush = req.brush;
  cache.map_mutation_epoch = req.map_mutation_epoch;
  cache.registry_epoch = reg_epoch;
  cache.sprite_cache_generation = spr_gen;
  cache.alpha_mask_count = mask_count;
  cache.selection_revision = req.selection_revision;
  cache.selection_masked = sel_masked;
  cache.house_id = bp.house_id;
  cache.flag_bits = bp.flag_bits;
  cache.zone_id = bp.zone_id;
  cache.leave_unique_items = bp.leave_unique_items;
  cache.zero_thickness = bp.zero_thickness;
  cache.active_floor = req.active_floor;
  cache.show_all_floors = show_all;
  cache.vis_mode = vis_mode;
  cache.show_creatures = show_creatures;
  cache.animate_items = anim_items;
  cache.animate_creatures = anim_creatures;
  cache.ignore_room_walls = req.ignore_room_walls;
  cache.erase_mode = req.erase_mode;
  cache.hovered_item_id = req.hovered_item_id;
  cache.build_hatch = req.build_hatch;
  cache.extract_cpu_segments = req.extract_cpu_segments;
  cache.mask_step = mask_step;
  cache.zoom_q = zoom_q;
  cache.cursor_pos = req.cursor_pos;
  cache.bounds = clamped;

  cache.preview = {};
  cache.preview.outside_selection_mask = cache.region.outside_selection_mask;
  cache.preview.visual_kind = cache.region.visual_kind;
  cache.preview.badge_text = cache.region.badge_text;
  cache.preview.badge_accent_argb = cache.region.badge_accent_argb;
  cache.preview.total_matched_count = cache.region.total_matched_count;
  cache.preview.viewport_clipped = cache.region.viewport_clipped;
  cache.preview.origin = {req.cursor_pos.x, req.cursor_pos.y, req.active_floor};
  cache.preview.revision = cache.next_revision++;

  if (!has_region || cache.region.tiles.empty()) {
    cache.silhouette_result.resetForBuild();
    cache.target_entity_set.clear();
    return false;
  }

  cache.preview.valid = true;
  cache.target_entity_set.clear();
  if (!cache.region.is_ground_like) {
    cache.target_entity_set.reserve(cache.region.target_entities.size() * 2u +
                                    1u);
    for (const auto &eid : cache.region.target_entities) {
      cache.target_entity_set.insert(eid);
    }
  }

  if (req.sprite_manager &&
      rebuildBucketSilhouette(req, clamped, show_all, vis_mode,
                              bp.leave_unique_items, cache)) {
    return true;
  }

  cache.preview.use_sprite_silhouettes = false;
  cache.preview.fallback_tiles = cache.region.tiles;
  return true;
}

} // namespace MapEditor::AppLogic
