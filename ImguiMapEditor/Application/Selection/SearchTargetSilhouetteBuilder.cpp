#include "Application/Selection/SearchTargetSilhouetteBuilder.h"

#include "Application/Selection/MagicWandPreviewContour.h"
#include "Application/Selection/UnifiedSilhouetteRaster.h"
#include "Brushes/BrushRegistry.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include <cmath>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor::AppLogic {

using Domain::Selection::EntityId;
using Domain::Selection::EntityType;
using Resolution = SearchTargetSilhouetteResult::Resolution;

namespace {

struct SingleTargetClassifyData {
  EntityId target_id{};
  const Brushes::BrushRegistry *brush_registry = nullptr;
  bool is_ground_target = false;
};

[[nodiscard]] SilhouetteMaskRole
classifyOccludedTarget(const EntityId &id, const Domain::ItemType *type,
                       const Domain::Item *item, const void *raw_user) {
  const auto *data = static_cast<const SingleTargetClassifyData *>(raw_user);
  if (id == data->target_id) {
    return SilhouetteMaskRole::Target;
  }
  if (data->is_ground_target) {
    if (SilhouetteRaster::classifyGroundRole(id, type, item,
                                             data->brush_registry) ==
        SilhouetteMaskRole::SurfaceCutout) {
      return SilhouetteMaskRole::SurfaceCutout;
    }
  }
  return SilhouetteMaskRole::Occluder;
}

[[nodiscard]] SilhouetteMaskRole
classifyUnoccludedTarget(const EntityId &id,
                         const Domain::ItemType * /*type*/,
                         const Domain::Item * /*item*/, const void *raw_user) {
  const auto *data = static_cast<const SingleTargetClassifyData *>(raw_user);
  return (id == data->target_id) ? SilhouetteMaskRole::Target
                                 : SilhouetteMaskRole::Ignore;
}

[[nodiscard]] bool itemTreeContainsInstanceId(const Domain::Item &root,
                                              uint64_t target_id,
                                              bool &out_was_nested) {
  if (root.getInstanceId() == target_id) {
    out_was_nested = false;
    return true;
  }
  if (!root.isContainer()) {
    return false;
  }

  std::vector<std::pair<const Domain::Item *, uint16_t>> bfs_queue;
  bfs_queue.reserve(16);
  bfs_queue.emplace_back(&root, uint16_t{0u});

  for (size_t head = 0; head < bfs_queue.size(); ++head) {
    const auto [container, depth] = bfs_queue[head];
    const auto next_depth = static_cast<uint16_t>(depth + 1u);
    for (const auto &child : container->getContainerItems()) {
      if (!child) {
        continue;
      }
      if (child->getInstanceId() == target_id) {
        out_was_nested = true;
        return true;
      }
      if (next_depth < SearchTargetSilhouetteBuilder::kMaxContainerBfsDepth &&
          child->isContainer()) {
        bfs_queue.emplace_back(child.get(), next_depth);
      }
    }
  }
  return false;
}

void ensureTargetAlphaMasks(const Domain::Tile &tile,
                            const ResolvedSearchTarget &resolved,
                            const Services::ClientDataService *client_data,
                            Services::SpriteManager *sprite_manager,
                            const SelectionPickContext &pick_ctx,
                            bool show_creatures) {
  if (!sprite_manager) {
    return;
  }
  const auto &alpha_cache = sprite_manager->getAlphaMaskCache();
  const auto dims =
      TilePartCollector::makeDimsResolver(client_data, sprite_manager, nullptr);
  TilePartCollector collector(client_data, &alpha_cache, pick_ctx, dims,
                              show_creatures);
  collector.visitTileClassified(
      tile, resolved.id.position, 0.0f, 0.0f, /*fallback_frame0=*/false,
      [&](const EntityId &id, const Domain::ItemType * /*type*/,
          const Domain::Item * /*item*/) {
        return (id == resolved.id) ? SilhouetteMaskRole::Target
                                   : SilhouetteMaskRole::Ignore;
      },
      [](const EntityId & /*id*/, SilhouetteMaskRole role,
         const Domain::ItemType * /*type*/, float /*sx*/, float /*sy*/,
         float /*elev*/, const Rendering::SpriteDimensionsResolver & /*d*/) {
        return role == SilhouetteMaskRole::Target;
      },
      [&](const EntityId & /*id*/, SilhouetteMaskRole /*role*/,
          const Domain::ItemType * /*type*/, const Domain::Item * /*item*/,
          const std::vector<Rendering::SpritePartRect> &parts) {
        for (const auto &part : parts) {
          if (part.spriteId != 0u) {
            (void)sprite_manager->ensureAlphaMaskLoaded(part.spriteId);
          }
        }
      });
}

void countMaskCells(const UnifiedMaskData &mask, size_t &out_visible,
                    size_t &out_occluded) noexcept {
  out_visible = 0;
  out_occluded = 0;
  for (uint8_t bits : mask.packed_r8) {
    if ((bits & UnifiedMaskData::kBitVisible) != 0u) {
      ++out_visible;
    } else if ((bits & UnifiedMaskData::kBitOccluded) != 0u) {
      ++out_occluded;
    }
  }
}

[[nodiscard]] bool hasAnimatedClientItem(const IO::ClientItem *data) noexcept {
  return data != nullptr &&
         (data->frames > 1 || data->idle_frames > 1 || data->walk_frames > 1);
}

[[nodiscard]] bool
isTargetEntityAnimated(const Domain::Tile &tile,
                       const ResolvedSearchTarget &resolved,
                       const Services::ClientDataService *client_data,
                       bool animate_items, bool animate_creatures,
                       float zoom) noexcept {
  const float safe_zoom = (zoom > 0.0f) ? zoom : 1.0f;
  if (safe_zoom < Config::Rendering::ANIMATION_ZOOM_THRESHOLD) {
    return false;
  }

  if (resolved.id.type == EntityType::Ground) {
    if (!animate_items) {
      return false;
    }
    const auto *type =
        TilePartCollector::lookupItemType(tile.getGround(), client_data);
    return type != nullptr && type->frames > 1;
  }

  if (resolved.id.type == EntityType::Item) {
    if (!animate_items) {
      return false;
    }
    const auto &items = tile.getItems();
    if (resolved.id.stack_index >= items.size()) {
      return false;
    }
    const auto *type = TilePartCollector::lookupItemType(
        items[resolved.id.stack_index].get(), client_data);
    return type != nullptr && type->frames > 1;
  }

  if (resolved.id.type == EntityType::Creature) {
    const Domain::Creature *creature = tile.getCreature();
    if (!creature || !client_data) {
      return false;
    }
    Domain::Outfit outfit{};
    if (creature->outfit.lookType > 0 || creature->outfit.lookItem > 0) {
      outfit = creature->outfit;
    } else if (const auto *ct = client_data->getCreatureType(
                   creature->name, creature->is_npc)) {
      outfit = ct->outfit;
    } else {
      return false;
    }
    if (outfit.lookType == 0 && outfit.lookItem > 0) {
      if (!animate_items) {
        return false;
      }
      const Domain::ItemType *item_type =
          client_data->getItemTypeByServerId(outfit.lookItem);
      if (!item_type) {
        item_type = client_data->getItemTypeByClientId(outfit.lookItem);
      }
      return item_type != nullptr && item_type->frames > 1;
    }
    if (!animate_creatures || Rendering::LODPolicy::isLodActive(safe_zoom)) {
      return false;
    }
    const IO::ClientItem *outfit_data =
        outfit.lookType > 0 ? client_data->getOutfitData(outfit.lookType)
                            : nullptr;
    const IO::ClientItem *mount_data =
        outfit.lookMount > 0 ? client_data->getOutfitData(outfit.lookMount)
                             : nullptr;
    return hasAnimatedClientItem(outfit_data) ||
           hasAnimatedClientItem(mount_data);
  }

  return false;
}

void transferSilhouetteToResult(UnifiedSilhouetteResult &src,
                                bool extract_cpu_segments,
                                SearchTargetSilhouetteResult &out) noexcept {
  out.mask = std::move(src.mask);
  if (extract_cpu_segments) {
    out.contour_segments = std::move(src.contour_segments);
    out.hatch_segments = std::move(src.hatch_segments);
  }
}

} // namespace

void SearchTargetSilhouetteCache::clear() noexcept {
  has_key = false;
  map = nullptr;
  client_data = nullptr;
  sprite_manager = nullptr;
  brush_registry = nullptr;
  map_mutation_epoch = 0;
  registry_epoch = 0;
  sprite_cache_generation = 0;
  alpha_mask_count = 0;
  target = {};
  active_floor = 7;
  show_all_floors = true;
  vis_mode = Core::FloorVisibilityMode::ClientVisible;
  show_creatures = true;
  animate_items = true;
  animate_creatures = true;
  item_anim_zoom_active = true;
  creature_anim_zoom_active = true;
  target_is_animated = false;
  anim_item_bucket = 0;
  anim_creature_bucket = 0;
  mask_step = 1;
  zoom_q = 100;
  extract_cpu_segments = false;
  build_hatch = false;
  scratch_pass1.resetForBuild();
  scratch_pass2.resetForBuild();
  result.reset();
}

std::optional<ResolvedSearchTarget>
SearchTargetSilhouetteBuilder::resolveTargetEntity(
    const Domain::Tile &tile, const Domain::Position &pos,
    uint64_t entity_instance_id) {
  if (entity_instance_id == 0u) {
    return std::nullopt;
  }

  if (const Domain::Creature *creature = tile.getCreature()) {
    if (creature->getInstanceId() == entity_instance_id) {
      return ResolvedSearchTarget{EntityId{pos, EntityType::Creature, 0u},
                                  false};
    }
  }

  bool from_container = false;
  if (const Domain::Item *ground = tile.getGround()) {
    if (itemTreeContainsInstanceId(*ground, entity_instance_id,
                                   from_container)) {
      return ResolvedSearchTarget{EntityId{pos, EntityType::Ground, 0u},
                                  from_container};
    }
  }

  const auto &items = tile.getItems();
  for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
    const Domain::Item *item = items[i].get();
    if (!item) {
      continue;
    }
    if (itemTreeContainsInstanceId(*item, entity_instance_id, from_container)) {
      return ResolvedSearchTarget{EntityId{pos, EntityType::Item, i},
                                  from_container};
    }
  }

  return std::nullopt;
}

void SearchTargetSilhouetteBuilder::build(
    const SearchTargetSilhouetteRequest &req, SearchTargetSilhouetteResult &out,
    TilePartCollector::SearchRangeCache *range_cache,
    UnifiedSilhouetteResult *scratch_pass1,
    UnifiedSilhouetteResult *scratch_pass2) {
  out.reset();
  if (!req.map) {
    return;
  }

  const bool show_all_floors =
      req.view_settings ? req.view_settings->show_all_floors : true;
  const Core::FloorVisibilityMode vis_mode =
      req.view_settings ? req.view_settings->floor_visibility_mode
                        : Core::FloorVisibilityMode::ClientVisible;
  const bool show_creatures =
      req.view_settings ? req.view_settings->show_creatures : true;

  const auto vis_range = Rendering::FloorIterator::calculateRangeWithToggle(
      req.active_floor, show_all_floors, vis_mode);
  const Domain::Position &pos = req.target.position;
  if (pos.z < vis_range.end_z || pos.z > vis_range.start_z) {
    return;
  }

  const Domain::Tile *tile = req.map->getTile(pos);
  if (req.target.entity_instance_id == 0u) {
    out.resolution = Resolution::FallbackTileOutline;
    return;
  }
  if (!tile) {
    out.resolution = Resolution::None;
    return;
  }

  const auto resolved =
      resolveTargetEntity(*tile, pos, req.target.entity_instance_id);
  if (!resolved.has_value()) {
    if (const Domain::Spawn *spawn = tile->getSpawn();
        spawn && spawn->getInstanceId() == req.target.entity_instance_id) {
      out.resolution = Resolution::FallbackTileOutline;
      return;
    }
    out.resolution = Resolution::None;
    return;
  }

  out.resolved_entity = resolved->id;
  out.resolved_from_container = resolved->from_container;

  if (!req.sprite_manager) {
    out.resolution = Resolution::FallbackTileOutline;
    return;
  }

  const int16_t eff_active_floor = static_cast<int16_t>(vis_range.end_z);
  const float safe_zoom = (req.zoom > 0.0f) ? req.zoom : 1.0f;

  SelectionPickContext pick_ctx{};
  pick_ctx.view_settings = req.view_settings;
  pick_ctx.sprite_manager = req.sprite_manager;
  pick_ctx.current_floor = eff_active_floor;
  pick_ctx.zoom = safe_zoom;
  pick_ctx.anim_time_ms = req.anim_item_ms;
  pick_ctx.anim_creature_ms = req.anim_creature_ms;
  pick_ctx.allow_lazy_decode = false;
  pick_ctx.map_mutation_epoch = req.map_mutation_epoch;
  pick_ctx.extract_cpu_segments = req.extract_cpu_segments;
  pick_ctx.build_hover_hatch = req.build_hatch;
  if (req.map) {
    pick_ctx.fluid_mapping = req.map->getFormatProfile().fluid_mapping;
  }

  // Decode only the target entity's 1-16 sprites on CPU before rasterization so
  // cold jumps produce an exact silhouette on Frame 1 with zero square flash.
  ensureTargetAlphaMasks(*tile, *resolved, req.client_data, req.sprite_manager,
                         pick_ctx, show_creatures);

  UnifiedSilhouetteResult local_pass1;
  UnifiedSilhouetteResult local_pass2;
  UnifiedSilhouetteResult &pass1 = scratch_pass1 ? *scratch_pass1 : local_pass1;
  UnifiedSilhouetteResult &pass2 = scratch_pass2 ? *scratch_pass2 : local_pass2;

  const Domain::Position seed_tile = pos;
  SingleTargetClassifyData classify_data{
      resolved->id,
      req.brush_registry,
      resolved->id.type == EntityType::Ground,
  };

  UnifiedSilhouetteInput in;
  in.map = req.map;
  in.client_data = req.client_data;
  in.pick_ctx = &pick_ctx;
  in.base_origin = {pos.x, pos.y, eff_active_floor};
  in.active_floor = eff_active_floor;
  in.front_z = eff_active_floor;
  in.back_z = pos.z;
  in.search_range = TilePartCollector::computeSearchRange(
      req.client_data, req.sprite_manager, 8, range_cache);
  in.disallow_downsample = false;
  in.extract_cpu_segments = req.extract_cpu_segments;
  in.build_hatch = req.build_hatch;
  in.seed_tiles = std::span<const Domain::Position>(&seed_tile, 1u);
  in.classify_fn = &classifyOccludedTarget;
  in.user_data = &classify_data;

  // Pass 1: Occluded silhouette respecting foreground items and upper floors.
  const bool pass1_ok = UnifiedSilhouetteMask::build(in, pass1);
  size_t pass1_visible = 0;
  size_t pass1_occluded = 0;
  if (pass1_ok) {
    countMaskCells(pass1.mask, pass1_visible, pass1_occluded);
  }
  const size_t pass1_total = pass1_visible + pass1_occluded;
  const bool needs_xray =
      !pass1_ok ||
      (pass1_occluded > 0u &&
       (pass1_visible < kMinVisiblePixels ||
        pass1_visible * 100u < pass1_total * kMinVisiblePercent));

  if (!needs_xray) {
    out.resolution = Resolution::ItemOrCreatureOutline;
    out.is_xray_fallback = false;
    out.had_missing_masks = pass1.had_missing_masks;
    out.visible_pixel_count = pass1_visible;
    out.unoccluded_pixel_count = pass1_total;
    transferSilhouetteToResult(pass1, req.extract_cpu_segments, out);
    return;
  }

  // Pass 2: Unoccluded X-ray silhouette for targets buried under walls/stacks.
  in.front_z = pos.z;
  in.back_z = pos.z;
  in.search_range = 4;
  in.build_hatch = req.build_hatch || req.extract_cpu_segments;
  in.classify_fn = &classifyUnoccludedTarget;

  const bool pass2_ok = UnifiedSilhouetteMask::build(in, pass2);
  size_t pass2_visible = 0;
  size_t pass2_occluded = 0;
  if (pass2_ok) {
    countMaskCells(pass2.mask, pass2_visible, pass2_occluded);
  }
  if (!pass2_ok || pass2_visible == 0u) {
    out.had_missing_masks = pass1.had_missing_masks || pass2.had_missing_masks;
    out.resolution = Resolution::FallbackTileOutline;
    return;
  }

  out.resolution = Resolution::ItemOrCreatureOutline;
  out.is_xray_fallback = true;
  out.had_missing_masks = pass1.had_missing_masks || pass2.had_missing_masks;
  out.visible_pixel_count = pass1_ok ? pass1_visible : 0u;
  out.unoccluded_pixel_count = pass2_visible;
  transferSilhouetteToResult(pass2, req.extract_cpu_segments, out);
}

SearchTargetSilhouetteResult
SearchTargetSilhouetteBuilder::build(const SearchTargetSilhouetteRequest &req) {
  SearchTargetSilhouetteResult result;
  build(req, result);
  return result;
}

const SearchTargetSilhouetteResult &
SearchTargetSilhouetteBuilder::updateCached(
    const SearchTargetSilhouetteRequest &req,
    SearchTargetSilhouetteCache &cache) {
  if (!req.map) {
    cache.clear();
    return cache.result;
  }

  const auto *vs = req.view_settings;
  const bool show_all_floors = vs ? vs->show_all_floors : true;
  const Core::FloorVisibilityMode vis_mode =
      vs ? vs->floor_visibility_mode : Core::FloorVisibilityMode::ClientVisible;
  const bool show_creatures = vs ? vs->show_creatures : true;
  const bool animate_items = vs ? vs->animate_items : true;
  const bool animate_creatures = vs ? vs->animate_creatures : true;
  const float safe_zoom = (req.zoom > 0.0f) ? req.zoom : 1.0f;
  const bool item_anim_zoom =
      safe_zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;
  const bool creature_anim_zoom =
      item_anim_zoom && !Rendering::LODPolicy::isLodActive(safe_zoom);
  const uint64_t reg_epoch =
      req.brush_registry ? req.brush_registry->getMutationEpoch() : 0u;
  const uint64_t spr_gen =
      req.sprite_manager ? req.sprite_manager->getCacheGeneration() : 0u;
  const size_t pre_mask_count =
      req.sprite_manager ? req.sprite_manager->getAlphaMaskCache().size() : 0u;
  const int mask_step = MagicWandPreviewContour::computeMaskStep(safe_zoom);
  const int zoom_q = static_cast<int>(std::lround(safe_zoom * 100.0f));
  const int64_t anim_item_bucket = req.anim_item_ms / 50;
  const int64_t anim_creature_bucket = req.anim_creature_ms / 50;

  const bool cpu_hatch_zoom_sensitive =
      req.extract_cpu_segments &&
      (req.build_hatch || cache.result.is_xray_fallback);
  const bool cache_hit =
      cache.has_key && cache.map == req.map &&
      cache.client_data == req.client_data &&
      cache.sprite_manager == req.sprite_manager &&
      cache.brush_registry == req.brush_registry &&
      cache.map_mutation_epoch == req.map_mutation_epoch &&
      cache.registry_epoch == reg_epoch &&
      cache.sprite_cache_generation == spr_gen &&
      (!cache.result.had_missing_masks ||
       cache.alpha_mask_count == pre_mask_count) &&
      cache.target.position == req.target.position &&
      cache.target.entity_instance_id == req.target.entity_instance_id &&
      cache.target.item_id == req.target.item_id &&
      cache.target.is_creature == req.target.is_creature &&
      cache.target.epoch == req.target.epoch &&
      cache.active_floor == req.active_floor &&
      cache.show_all_floors == show_all_floors &&
      cache.vis_mode == vis_mode &&
      cache.show_creatures == show_creatures &&
      cache.animate_items == animate_items &&
      cache.animate_creatures == animate_creatures &&
      cache.item_anim_zoom_active == item_anim_zoom &&
      cache.creature_anim_zoom_active == creature_anim_zoom &&
      cache.extract_cpu_segments == req.extract_cpu_segments &&
      cache.build_hatch == req.build_hatch && cache.mask_step == mask_step &&
      (!cpu_hatch_zoom_sensitive || cache.zoom_q == zoom_q) &&
      (!cache.target_is_animated ||
       (cache.anim_item_bucket == anim_item_bucket &&
        cache.anim_creature_bucket == anim_creature_bucket));

  if (cache_hit) {
    return cache.result;
  }

  build(req, cache.result, &cache.search_range_cache, &cache.scratch_pass1,
        &cache.scratch_pass2);
  if (cache.result.mask.isValid()) {
    cache.result.mask.revision = cache.next_revision++;
  }

  bool is_animated = false;
  if (cache.result.resolution == Resolution::ItemOrCreatureOutline) {
    if (const Domain::Tile *tile = req.map->getTile(req.target.position)) {
      const ResolvedSearchTarget resolved{cache.result.resolved_entity,
                                          cache.result.resolved_from_container};
      is_animated =
          isTargetEntityAnimated(*tile, resolved, req.client_data,
                                 animate_items, animate_creatures, safe_zoom);
    }
  }

  cache.has_key = true;
  cache.map = req.map;
  cache.client_data = req.client_data;
  cache.sprite_manager = req.sprite_manager;
  cache.brush_registry = req.brush_registry;
  cache.map_mutation_epoch = req.map_mutation_epoch;
  cache.registry_epoch = reg_epoch;
  cache.sprite_cache_generation = spr_gen;
  cache.alpha_mask_count =
      req.sprite_manager ? req.sprite_manager->getAlphaMaskCache().size() : 0u;
  cache.target = req.target;
  cache.active_floor = req.active_floor;
  cache.show_all_floors = show_all_floors;
  cache.vis_mode = vis_mode;
  cache.show_creatures = show_creatures;
  cache.animate_items = animate_items;
  cache.animate_creatures = animate_creatures;
  cache.item_anim_zoom_active = item_anim_zoom;
  cache.creature_anim_zoom_active = creature_anim_zoom;
  cache.target_is_animated = is_animated;
  cache.anim_item_bucket = anim_item_bucket;
  cache.anim_creature_bucket = anim_creature_bucket;
  cache.mask_step = mask_step;
  cache.zoom_q = zoom_q;
  cache.extract_cpu_segments = req.extract_cpu_segments;
  cache.build_hatch = req.build_hatch;
  return cache.result;
}

} // namespace MapEditor::AppLogic
