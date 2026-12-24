#include "MagicWandSelector.h"
#include "Application/Selection/MagicWandMatcher.h"
#include "Application/Selection/MagicWandPreviewContour.h"
#include "Application/Selection/MagicWandTargetResolver.h"
#include "Application/Selection/SpriteContourBuilder.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/SelectionSettings.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace MapEditor::AppLogic {

using namespace Domain::Selection;

namespace {

uint64_t packZXY(const Domain::Position &p) noexcept {
  const uint64_t zx = (static_cast<uint64_t>(static_cast<uint16_t>(p.z)) << 48) |
                      (static_cast<uint64_t>(static_cast<uint32_t>(p.x) & 0xFFFFFFu) << 24) |
                      static_cast<uint64_t>(static_cast<uint32_t>(p.y) & 0xFFFFFFu);
  return zx;
}

SelectionEntry pickMagicWandSeed(Domain::ChunkedMap *map,
                                 const ISelectionStrategy &strategy,
                                 const Domain::Position &click_pos,
                                 const glm::vec2 &pixel_offset,
                                 const SelectionPickContext &pick_ctx) {
  SelectionEntry hit = strategy.selectAt(map, click_pos, pixel_offset, pick_ctx);
  if (hit.isValid()) {
    return hit;
  }

  const Domain::SelectionFloorScope scope =
      pick_ctx.selection_settings ? pick_ctx.selection_settings->floor_scope
                                  : Domain::SelectionFloorScope::CurrentFloor;
  const bool show_all =
      pick_ctx.view_settings ? pick_ctx.view_settings->show_all_floors : true;
  if (scope == Domain::SelectionFloorScope::CurrentFloor || !show_all) {
    return hit;
  }

  const int16_t active_floor = static_cast<int16_t>(std::clamp<int>(
      click_pos.z, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR));
  const Core::FloorVisibilityMode vis_mode =
      pick_ctx.view_settings ? pick_ctx.view_settings->floor_visibility_mode
                             : Core::FloorVisibilityMode::ClientVisible;
  const auto vis_range = Rendering::FloorIterator::calculateRangeWithToggle(
      active_floor, true, vis_mode);
  const float base_off =
      Rendering::FloorIterator::getFloorOffset(active_floor, active_floor);

  for (int16_t z = static_cast<int16_t>(active_floor + 1);
       z <= static_cast<int16_t>(vis_range.start_z); ++z) {
    const float delta_px =
        Rendering::FloorIterator::getFloorOffset(active_floor, z) - base_off;
    const float wx =
        static_cast<float>(click_pos.x) * Config::Rendering::TILE_SIZE +
        pixel_offset.x + delta_px;
    const float wy =
        static_cast<float>(click_pos.y) * Config::Rendering::TILE_SIZE +
        pixel_offset.y + delta_px;
    const int32_t bx =
        static_cast<int32_t>(std::floor(wx / Config::Rendering::TILE_SIZE));
    const int32_t by =
        static_cast<int32_t>(std::floor(wy / Config::Rendering::TILE_SIZE));
    const glm::vec2 boff(
        wx - static_cast<float>(bx) * Config::Rendering::TILE_SIZE,
        wy - static_cast<float>(by) * Config::Rendering::TILE_SIZE);
    SelectionPickContext lower_ctx = pick_ctx;
    lower_ctx.current_floor = z;
    hit = strategy.selectAt(map, {bx, by, z}, boff, lower_ctx);
    if (hit.isValid()) {
      return hit;
    }
  }
  return SelectionEntry::invalid();
}

size_t selectFromResolvedTarget(
    Domain::ChunkedMap *map,
    Services::Selection::SelectionService &selection_service,
    const SelectionEntry &hit, const Domain::Position &click_pos,
    const SelectionPickContext &pick_ctx, Domain::MagicWandMode mode,
    const MagicWandSelector::ViewportTileBounds &raw_bounds, bool additive,
    const Brushes::BrushRegistry *registry,
    const Services::ClientDataService *client_data, bool constrain_to_room) {
  if (!map) return 0;
  std::vector<SelectionEntry> matched;
  const MagicWandTarget target = MagicWandMatcher::collectMatches(
      *map, hit, click_pos, pick_ctx, mode, raw_bounds, constrain_to_room,
      registry, client_data, matched);
  if (!target.isValid()) {
    if (!additive) selection_service.clear();
    return 0;
  }
  if (matched.empty()) return 0;

  Services::Selection::SelectionService::BatchScope batch(selection_service);
  if (!additive) {
    selection_service.clear();
    for (const auto &entry : matched) selection_service.addEntity(entry);
    return matched.size();
  }
  bool all_already_selected = true;
  for (const auto &entry : matched) {
    if (!selection_service.isSelected(entry.id)) {
      all_already_selected = false;
      break;
    }
  }
  for (const auto &entry : matched) {
    if (all_already_selected) selection_service.removeEntity(entry.id);
    else selection_service.addEntity(entry);
  }
  return matched.size();
}

void populatePreviewCache(
    const Domain::ChunkedMap &map, const SelectionEntry &hit,
    const Domain::Position &click_pos, const SelectionPickContext &pick_ctx,
    Domain::MagicWandMode mode,
    const MagicWandSelector::ViewportTileBounds &raw_bounds, bool additive,
    const Brushes::BrushRegistry *registry,
    const Services::ClientDataService *client_data, bool constrain_to_room,
    MagicWandPreviewCache &cache) {
  const auto clamped = MagicWandMatcher::clampBounds(map, raw_bounds);
  const Domain::SelectionFloorScope floor_scope =
      pick_ctx.selection_settings ? pick_ctx.selection_settings->floor_scope
                                  : Domain::SelectionFloorScope::CurrentFloor;
  const bool compensated =
      pick_ctx.selection_settings ? pick_ctx.selection_settings->compensated
                                  : true;
  const bool show_all_floors =
      pick_ctx.view_settings ? pick_ctx.view_settings->show_all_floors : true;
  const Core::FloorVisibilityMode vis_mode =
      pick_ctx.view_settings ? pick_ctx.view_settings->floor_visibility_mode
                             : Core::FloorVisibilityMode::ClientVisible;
  const int16_t active_floor = static_cast<int16_t>(std::clamp<int>(
      pick_ctx.current_floor, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR));
  const bool visual_similarity =
      pick_ctx.selection_settings &&
      pick_ctx.selection_settings->magic_wand_visual_similarity;
  const int visual_similarity_threshold =
      pick_ctx.selection_settings
          ? std::clamp(pick_ctx.selection_settings
                           ->magic_wand_visual_similarity_threshold,
                       50, 95)
          : 75;
  const bool build_hatch =
      pick_ctx.build_hover_hatch ||
      (pick_ctx.selection_settings &&
       pick_ctx.selection_settings->hover_highlight_hatch);
  const int hatch_period_px =
      SpriteContourBuilder::computeHatchPeriodPx(pick_ctx.zoom);
  const int mask_step = MagicWandPreviewContour::computeMaskStep(pick_ctx.zoom);

  const uint64_t sprite_cache_generation =
      pick_ctx.sprite_manager ? pick_ctx.sprite_manager->getCacheGeneration()
                              : 0u;
  const size_t alpha_mask_count =
      pick_ctx.sprite_manager
          ? pick_ctx.sprite_manager->getAlphaMaskCache().size()
          : 0u;
  const bool show_creatures =
      pick_ctx.view_settings ? pick_ctx.view_settings->show_creatures : true;
  const bool show_spawns =
      pick_ctx.view_settings ? pick_ctx.view_settings->show_spawns : true;
  const bool animate_items =
      pick_ctx.view_settings ? pick_ctx.view_settings->animate_items : true;
  const bool animate_creatures =
      pick_ctx.view_settings ? pick_ctx.view_settings->animate_creatures : true;

  const bool env_match =
      cache.has_key && cache.map == &map && cache.client_data == client_data &&
      cache.registry == registry &&
      cache.sprite_manager == pick_ctx.sprite_manager &&
      cache.map_mutation_epoch == pick_ctx.map_mutation_epoch &&
      cache.sprite_cache_generation == sprite_cache_generation &&
      cache.alpha_mask_count == alpha_mask_count &&
      cache.mode == mode && cache.floor_scope == floor_scope &&
      cache.vis_mode == vis_mode && cache.active_floor == active_floor &&
      cache.compensated == compensated &&
      cache.show_all_floors == show_all_floors &&
      cache.show_creatures == show_creatures &&
      cache.show_spawns == show_spawns &&
      cache.animate_items == animate_items &&
      cache.animate_creatures == animate_creatures &&
      cache.constrain_to_room == constrain_to_room &&
      cache.visual_similarity == visual_similarity &&
      cache.visual_similarity_threshold == visual_similarity_threshold &&
      cache.extract_cpu_segments == pick_ctx.extract_cpu_segments &&
      (!pick_ctx.extract_cpu_segments ||
       (cache.build_hatch == build_hatch &&
        cache.hatch_period_px == hatch_period_px)) &&
      cache.mask_step == mask_step && cache.bounds == clamped;

  if (env_match &&
      ((cache.seed_entity_id == hit.id && cache.click_pos == click_pos) ||
       (mode == Domain::MagicWandMode::Neighbour && cache.preview.valid &&
        hit.isValid() && cache.cached_entry_ids.contains(hit.id)))) {
    cache.preview.additive = additive;
    return;
  }

  cache.has_key = true;
  cache.map = &map;
  cache.client_data = client_data;
  cache.registry = registry;
  cache.sprite_manager = pick_ctx.sprite_manager;
  cache.map_mutation_epoch = pick_ctx.map_mutation_epoch;
  cache.sprite_cache_generation = sprite_cache_generation;
  cache.alpha_mask_count = alpha_mask_count;
  cache.seed_entity_id = hit.id;
  cache.click_pos = click_pos;
  cache.mode = mode;
  cache.floor_scope = floor_scope;
  cache.vis_mode = vis_mode;
  cache.active_floor = active_floor;
  cache.compensated = compensated;
  cache.show_all_floors = show_all_floors;
  cache.show_creatures = show_creatures;
  cache.show_spawns = show_spawns;
  cache.animate_items = animate_items;
  cache.animate_creatures = animate_creatures;
  cache.constrain_to_room = constrain_to_room;
  cache.visual_similarity = visual_similarity;
  cache.visual_similarity_threshold = visual_similarity_threshold;
  cache.build_hatch = build_hatch;
  cache.hatch_period_px = hatch_period_px;
  cache.mask_step = mask_step;
  cache.extract_cpu_segments = pick_ctx.extract_cpu_segments;
  cache.bounds = clamped;

  cache.cached_entry_ids.clear();
  cache.preview = {};
  cache.preview.additive = additive;
  cache.preview.mode = mode;
  const MagicWandTarget target = MagicWandMatcher::collectMatches(
      map, hit, click_pos, pick_ctx, mode, clamped, constrain_to_room, registry,
      client_data, cache.preview.entries);
  if (!target.isValid() || cache.preview.entries.empty()) return;

  cache.preview.valid = true;
  cache.preview.revision = cache.next_revision++;
  cache.preview.origin = target.origin;
  cache.preview.target_label = target.displayLabel();

  cache.cached_entry_ids.reserve(cache.preview.entries.size() * 2u);
  Core::FlatHashSet<uint64_t> unique_tiles;
  unique_tiles.reserve(cache.preview.entries.size() * 2u);
  uint16_t floor_mask = 0u;
  cache.preview.tiles.reserve(cache.preview.entries.size());
  for (const auto &entry : cache.preview.entries) {
    cache.cached_entry_ids.insert(entry.id);
    const Domain::Position p = entry.getPosition();
    if (unique_tiles.insert(packZXY(p))) {
      cache.preview.tiles.push_back(p);
      if (p.z >= 0 && p.z < 16) {
        floor_mask |= static_cast<uint16_t>(1u << p.z);
      }
    }
  }
  size_t floor_count = 0;
  for (int z = 0; z < 16; ++z) {
    if ((floor_mask & (1u << z)) != 0u) ++floor_count;
  }
  cache.preview.floor_count = floor_count;
  std::sort(cache.preview.tiles.begin(), cache.preview.tiles.end(),
            [](const Domain::Position &a, const Domain::Position &b) {
              if (a.z != b.z) return a.z < b.z;
              return (a.y != b.y) ? (a.y < b.y) : (a.x < b.x);
            });
  SelectionPickContext contour_ctx = pick_ctx;
  contour_ctx.search_range_override = TilePartCollector::computeSearchRange(
      client_data, pick_ctx.sprite_manager, 8, &cache.search_range_cache);
  MagicWandPreviewContour::build(map, target, cache.preview, client_data,
                                 contour_ctx, registry);
}

} // namespace

MagicWandSelector::ViewportTileBounds
MagicWandSelector::computeViewportBounds(
    const Domain::ICoordinateTransformer &camera, int tgt_floor) {
  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  const Domain::Position tl = camera.screenToTile(vp_pos);
  const Domain::Position br = camera.screenToTile(vp_pos + vp_size);
  ViewportTileBounds bounds{};
  bounds.min_x = std::min(tl.x, br.x) - 1;
  bounds.max_x = std::max(tl.x, br.x) + 1;
  bounds.min_y = std::min(tl.y, br.y) - 1;
  bounds.max_y = std::max(tl.y, br.y) + 1;
  const int cur_floor = camera.getCurrentFloor();
  if (tgt_floor != cur_floor) {
    const float cur_off =
        Rendering::FloorIterator::getFloorOffset(cur_floor, cur_floor);
    const float tgt_off =
        Rendering::FloorIterator::getFloorOffset(cur_floor, tgt_floor);
    const int32_t shift_tiles =
        static_cast<int32_t>((tgt_off - cur_off) / Config::Rendering::TILE_SIZE);
    bounds.min_x += shift_tiles;
    bounds.max_x += shift_tiles;
    bounds.min_y += shift_tiles;
    bounds.max_y += shift_tiles;
  }
  return bounds;
}

size_t MagicWandSelector::select(
    Domain::ChunkedMap *map,
    Services::Selection::SelectionService &selection_service,
    const ISelectionStrategy &strategy, const Domain::Position &click_pos,
    const glm::vec2 &pixel_offset, const SelectionPickContext &pick_ctx,
    Domain::MagicWandMode mode, const ViewportTileBounds &viewport_bounds,
    bool additive, const Brushes::BrushRegistry *brush_registry,
    const Services::ClientDataService *client_data, bool constrain_to_room) {
  if (!map) return 0;
  const SelectionEntry hit =
      pickMagicWandSeed(map, strategy, click_pos, pixel_offset, pick_ctx);
  return selectFromResolvedTarget(map, selection_service, hit, click_pos,
                                  pick_ctx, mode, viewport_bounds, additive,
                                  brush_registry, client_data,
                                  constrain_to_room);
}

size_t MagicWandSelector::select(
    Domain::ChunkedMap *map,
    Services::Selection::SelectionService &selection_service,
    const ISelectionStrategy &strategy,
    const Domain::ICoordinateTransformer &camera,
    const Domain::Position &click_pos, const glm::vec2 &pixel_offset,
    const SelectionPickContext &pick_ctx, Domain::MagicWandMode mode,
    bool additive, const Brushes::BrushRegistry *brush_registry,
    const Services::ClientDataService *client_data, bool constrain_to_room) {
  if (!map) return 0;
  const SelectionEntry hit =
      pickMagicWandSeed(map, strategy, click_pos, pixel_offset, pick_ctx);
  return selectFromResolvedTarget(
      map, selection_service, hit, click_pos, pick_ctx, mode,
      computeViewportBounds(camera, click_pos.z), additive, brush_registry,
      client_data, constrain_to_room);
}

void MagicWandSelector::computePreview(
    const Domain::ChunkedMap *map, const ISelectionStrategy &strategy,
    const Domain::Position &click_pos, const glm::vec2 &pixel_offset,
    const SelectionPickContext &pick_ctx, Domain::MagicWandMode mode,
    const ViewportTileBounds &viewport_bounds, bool additive,
    const Brushes::BrushRegistry *brush_registry,
    const Services::ClientDataService *client_data, bool constrain_to_room,
    MagicWandPreviewCache &cache) {
  if (!map) {
    cache.clear();
    return;
  }
  const SelectionEntry hit =
      pickMagicWandSeed(const_cast<Domain::ChunkedMap *>(map), strategy,
                        click_pos, pixel_offset, pick_ctx);
  populatePreviewCache(*map, hit, click_pos, pick_ctx, mode, viewport_bounds,
                       additive, brush_registry, client_data, constrain_to_room,
                       cache);
}

void MagicWandSelector::computePreview(
    const Domain::ChunkedMap *map, const ISelectionStrategy &strategy,
    const Domain::ICoordinateTransformer &camera,
    const Domain::Position &click_pos, const glm::vec2 &pixel_offset,
    const SelectionPickContext &pick_ctx, Domain::MagicWandMode mode,
    bool additive, const Brushes::BrushRegistry *brush_registry,
    const Services::ClientDataService *client_data, bool constrain_to_room,
    MagicWandPreviewCache &cache) {
  if (!map) {
    cache.clear();
    return;
  }
  const SelectionEntry hit =
      pickMagicWandSeed(const_cast<Domain::ChunkedMap *>(map), strategy,
                        click_pos, pixel_offset, pick_ctx);
  populatePreviewCache(*map, hit, click_pos, pick_ctx, mode,
                       computeViewportBounds(camera, click_pos.z), additive,
                       brush_registry, client_data, constrain_to_room, cache);
}

} // namespace MapEditor::AppLogic
