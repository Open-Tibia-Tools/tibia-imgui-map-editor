#include "PixelPerfectSelectionStrategy.h"
#include "Application/Selection/HoverContourOcclusion.h"
#include "Application/Selection/PixelPerfectHitTester.h"
#include "Application/Selection/SmartSelectionStrategy.h"
#include "Application/Selection/SpriteContourBuilder.h"
#include "Application/Selection/TilePartCollector.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/SelectionSettings.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>

namespace MapEditor::AppLogic {

using namespace Domain::Selection;

PixelPerfectSelectionStrategy::PixelPerfectSelectionStrategy(
    Services::ClientDataService *client_data)
    : client_data_(client_data) {}

int PixelPerfectSelectionStrategy::computeSearchRange(
    const SelectionPickContext &ctx) const {
  const size_t item_count =
      client_data_ ? client_data_->getItemTypes().size() : 0u;
  const bool check_dims =
      (ctx.sprite_manager != nullptr) ||
      (client_data_ && client_data_->getSpriteSource() != nullptr);
  const uint64_t sprite_gen =
      ctx.sprite_manager ? ctx.sprite_manager->getCacheGeneration() : 0u;
  if (search_range_valid_ && item_count == cached_item_count_ &&
      check_dims == cached_check_dims_ &&
      sprite_gen == cached_sprite_cache_gen_) {
    return cached_search_range_;
  }

  const int range = TilePartCollector::computeSearchRange(
      client_data_, ctx.sprite_manager, 14);
  if (item_count > 0) {
    cached_search_range_ = range;
    cached_item_count_ = item_count;
    cached_check_dims_ = check_dims;
    cached_sprite_cache_gen_ = sprite_gen;
    search_range_valid_ = true;
  }
  return range;
}

SelectionEntry PixelPerfectSelectionStrategy::selectAt(
    const Domain::ChunkedMap *map, const Domain::Position &pos,
    const glm::vec2 &pixel_offset, const SelectionPickContext &ctx) const {
  return pickInternal(map, pos, pixel_offset, ctx).entry;
}

HoverTargetInfo PixelPerfectSelectionStrategy::pickHoverTarget(
    const Domain::ChunkedMap *map, const Domain::Position &pos,
    const glm::vec2 &pixel_offset, const SelectionPickContext &ctx) const {
  SelectionPickContext hover_ctx = ctx;
  hover_ctx.allow_lazy_decode = false;
  hover_ctx.build_hover_contour = true;
  hover_ctx.build_hover_hatch =
      ctx.selection_settings && ctx.selection_settings->hover_highlight_hatch;
  HoverTargetInfo hit = pickInternal(map, pos, pixel_offset, hover_ctx);
  if (!hit.isValid() && hover_ctx.view_settings &&
      hover_ctx.view_settings->show_as_minimap) {
    const SelectionEntry entry =
        SmartSelectionStrategy(client_data_).selectAt(map, pos, pixel_offset,
                                                      hover_ctx);
    if (entry.isValid()) {
      hit.entry = entry;
      hit.rect_min_local_px = {0.0f, 0.0f};
      hit.rect_max_local_px = {Config::Rendering::TILE_SIZE,
                               Config::Rendering::TILE_SIZE};
      SpriteContourBuilder::appendRectPerimeter(
          hit.rect_min_local_px, hit.rect_max_local_px, hit.contour_segments);
      if (hover_ctx.build_hover_hatch) {
        SpriteContourBuilder::appendRectHatch(
            hit.rect_min_local_px, hit.rect_max_local_px, hit.hatch_segments,
            SpriteContourBuilder::computeHatchPeriodPx(hover_ctx.zoom));
      }
    }
  }
  return hit;
}

HoverTargetInfo PixelPerfectSelectionStrategy::pickInternal(
    const Domain::ChunkedMap *map, const Domain::Position &pos,
    const glm::vec2 &pixel_offset, const SelectionPickContext &ctx) const {
  if (!map) {
    return HoverTargetInfo::invalid();
  }

  // Single-click & hover always pick strictly on active_floor (REDUX parity).
  const int16_t active_floor = static_cast<int16_t>(
      std::clamp<int>(pos.z, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR));
  const int16_t front_z = active_floor;
  const int16_t back_z = active_floor;

  const int search_range = computeSearchRange(ctx);
  const float base_floor_offset_px =
      Rendering::FloorIterator::getFloorOffset(active_floor, active_floor);
  const PixelPerfectHitTester tester(client_data_, ctx.sprite_manager,
                                     &fallback_mask_cache_, ctx);

  for (int16_t z = front_z; z <= back_z; ++z) {
    const float target_floor_offset_px =
        Rendering::FloorIterator::getFloorOffset(active_floor, z);
    const float delta_px = target_floor_offset_px - base_floor_offset_px;

    const float floor_world_x =
        static_cast<float>(pos.x) * Config::Rendering::TILE_SIZE +
        pixel_offset.x + delta_px;
    const float floor_world_y =
        static_cast<float>(pos.y) * Config::Rendering::TILE_SIZE +
        pixel_offset.y + delta_px;

    const int32_t base_x = static_cast<int32_t>(
        std::floor(floor_world_x / Config::Rendering::TILE_SIZE));
    const int32_t base_y = static_cast<int32_t>(
        std::floor(floor_world_y / Config::Rendering::TILE_SIZE));
    const glm::vec2 base_offset(
        floor_world_x - static_cast<float>(base_x) * Config::Rendering::TILE_SIZE,
        floor_world_y - static_cast<float>(base_y) * Config::Rendering::TILE_SIZE);

    // Reverse painter's diagonal sweep: (dx + dy) descending, dx descending.
    for (int diagonal = 2 * search_range; diagonal >= 0; --diagonal) {
      const int dx_max = std::min(search_range, diagonal);
      const int dx_min = std::max(0, diagonal - search_range);
      for (int dx = dx_max; dx >= dx_min; --dx) {
        const int dy = diagonal - dx;
        const Domain::Position candidate_pos{base_x + dx, base_y + dy, z};
        const Domain::Tile *tile = map->getTile(candidate_pos);
        if (!tile) {
          continue;
        }

        const glm::vec2 candidate_local_px =
            base_offset -
            glm::vec2(static_cast<float>(dx) * Config::Rendering::TILE_SIZE,
                      static_cast<float>(dy) * Config::Rendering::TILE_SIZE);
        const bool is_origin_tile = (dx == 0 && dy == 0);
        auto hit = tester.findHitOnTile(tile, candidate_pos, candidate_local_px,
                                        is_origin_tile);
        if (hit.isValid()) {
          if (ctx.build_hover_contour) {
            HoverContourOcclusion::buildOccludedContour(
                *map, hit, client_data_, ctx.sprite_manager,
                &fallback_mask_cache_, ctx, active_floor, front_z,
                search_range);
          }
          return hit;
        }
      }
    }
  }

  return HoverTargetInfo::invalid();
}

} // namespace MapEditor::AppLogic
