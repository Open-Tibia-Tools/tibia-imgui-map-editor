#include "FloorScopeHelper.h"
#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Tile.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace MapEditor::AppLogic {

using namespace Domain::Selection;

SelectionFilter
buildSelectionFilter(const Services::ViewSettings *view_settings) noexcept {
  SelectionFilter filter = SelectionFilter::all();
  if (view_settings) {
    filter.include_creatures = view_settings->show_creatures;
    filter.include_spawns = view_settings->show_spawns;
  }
  return filter;
}

FloorRange getFloorRange(Domain::SelectionFloorScope scope,
                         int16_t current_floor, bool show_all_floors,
                         Core::FloorVisibilityMode vis_mode) noexcept {
  const int16_t clamped = std::clamp(current_floor, Config::Map::MIN_FLOOR,
                                     Config::Map::MAX_FLOOR);

  switch (scope) {
  case Domain::SelectionFloorScope::CurrentFloor:
    return {clamped, clamped};

  case Domain::SelectionFloorScope::AllFloors:
    return {Config::Map::MAX_FLOOR, clamped};

  case Domain::SelectionFloorScope::VisibleFloors: {
    const auto visible = Rendering::FloorIterator::calculateRangeWithToggle(
        clamped, show_all_floors, vis_mode);
    return {static_cast<int16_t>(visible.start_z),
            static_cast<int16_t>(visible.end_z)};
  }
  }

  return {clamped, clamped};
}

int32_t getCompensatedFloorShift(int16_t current_floor, int16_t target_floor,
                                 Domain::SelectionFloorScope scope,
                                 bool compensated) noexcept {
  if (!compensated || scope == Domain::SelectionFloorScope::CurrentFloor ||
      target_floor <= current_floor ||
      current_floor >= Config::Map::GROUND_LAYER) {
    return 0;
  }

  const int16_t clamped_target = std::min<int16_t>(
      target_floor, static_cast<int16_t>(Config::Map::GROUND_LAYER));
  return static_cast<int32_t>(current_floor - clamped_target);
}

std::optional<Domain::Position> findSelectedLowerFloorTile(
    const Services::Selection::SelectionService &selection_service,
    const Domain::Position &pos, const Services::ViewSettings *view_settings) {
  if (selection_service.isEmpty() || !view_settings ||
      !view_settings->show_all_floors) {
    return std::nullopt;
  }

  const int16_t active_floor = std::clamp(pos.z, Config::Map::MIN_FLOOR,
                                          Config::Map::MAX_FLOOR);
  const auto vis = Rendering::FloorIterator::calculateRangeWithToggle(
      active_floor, true, view_settings->floor_visibility_mode);
  const float base_off =
      Rendering::FloorIterator::getFloorOffset(active_floor, active_floor);
  for (int16_t z = static_cast<int16_t>(active_floor + 1);
       z <= static_cast<int16_t>(vis.start_z); ++z) {
    const float z_off = Rendering::FloorIterator::getFloorOffset(active_floor, z);
    const int32_t shift = static_cast<int32_t>(
        std::lround((z_off - base_off) / Config::Rendering::TILE_SIZE));
    const Domain::Position lower{pos.x + shift, pos.y + shift, z};
    if (selection_service.hasSelectionAt(lower)) {
      return lower;
    }
  }
  return std::nullopt;
}

bool hasSelectionInTileStack(
    const Domain::ChunkedMap * /*map*/,
    const Services::Selection::SelectionService &selection_service,
    const Domain::Position &pos, Domain::SelectionFloorScope scope,
    bool compensated, bool show_all_floors,
    const Services::ClientDataService * /*client_data*/,
    Core::FloorVisibilityMode vis_mode) {
  const FloorRange range =
      getFloorRange(scope, pos.z, show_all_floors, vis_mode);

  for (int16_t z = range.start_z; z >= range.end_z; --z) {
    const int32_t shift =
        getCompensatedFloorShift(pos.z, z, scope, compensated);
    const Domain::Position target_pos{pos.x + shift, pos.y + shift, z};
    if (selection_service.hasSelectionAt(target_pos)) {
      return true;
    }
  }
  return false;
}

void selectTileStackAcrossFloors(
    Domain::ChunkedMap *map,
    Services::Selection::SelectionService &selection_service,
    const Domain::Position &pos, Domain::SelectionFloorScope scope,
    SelectionOperationMode mode, bool compensated, bool show_all_floors,
    const Services::ViewSettings *view_settings,
    const Services::ClientDataService * /*client_data*/,
    Core::FloorVisibilityMode vis_mode) {
  if (!map) {
    return;
  }

  Services::Selection::SelectionService::BatchScope batch(selection_service);
  if (mode == SelectionOperationMode::Replace) {
    selection_service.clear();
  }

  const FloorRange range =
      getFloorRange(scope, pos.z, show_all_floors, vis_mode);
  const SelectionFilter filter = buildSelectionFilter(view_settings);

  for (int16_t z = range.start_z; z >= range.end_z; --z) {
    const int32_t shift =
        getCompensatedFloorShift(pos.z, z, scope, compensated);
    const Domain::Position target_pos{pos.x + shift, pos.y + shift, z};

    if (mode == SelectionOperationMode::Subtract) {
      selection_service.deselectAt(target_pos, filter);
    } else if (const Domain::Tile *tile = map->getTile(target_pos)) {
      selection_service.addTileEntities(tile, filter);
    }
  }
}

void selectBoxRegion(Domain::ChunkedMap *map,
                     Services::Selection::SelectionService &selection_service,
                     int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y,
                     int16_t current_floor,
                     const Domain::SelectionSettings *selection_settings,
                     SelectionOperationMode mode,
                     const Services::ViewSettings *view_settings,
                     const Services::ClientDataService * /*client_data*/) {
  if (!map) {
    return;
  }

  if (min_x > max_x) {
    std::swap(min_x, max_x);
  }
  if (min_y > max_y) {
    std::swap(min_y, max_y);
  }

  const Domain::SelectionFloorScope scope =
      selection_settings ? selection_settings->floor_scope
                         : Domain::SelectionFloorScope::CurrentFloor;
  const bool compensated =
      selection_settings ? selection_settings->compensated : true;
  const bool show_all_floors =
      view_settings ? view_settings->show_all_floors : true;
  const Core::FloorVisibilityMode vis_mode =
      view_settings ? view_settings->floor_visibility_mode
                    : Core::FloorVisibilityMode::ClientVisible;

  const FloorRange range =
      getFloorRange(scope, current_floor, show_all_floors, vis_mode);
  const SelectionFilter filter = buildSelectionFilter(view_settings);

  Services::Selection::SelectionService::BatchScope batch(selection_service);
  if (mode == SelectionOperationMode::Replace) {
    selection_service.clear();
  }

  std::vector<Domain::Chunk *> chunks;
  std::vector<Domain::Position> subtract_positions;

  for (int16_t z = range.start_z; z >= range.end_z; --z) {
    const int32_t shift =
        getCompensatedFloorShift(current_floor, z, scope, compensated);
    const int32_t f_min_x = min_x + shift;
    const int32_t f_max_x = max_x + shift;
    const int32_t f_min_y = min_y + shift;
    const int32_t f_max_y = max_y + shift;

    if (mode == SelectionOperationMode::Subtract) {
      subtract_positions.clear();
      selection_service.forEachPositionOnFloor(z, [&](const Domain::Position &p) {
        if (p.x >= f_min_x && p.x <= f_max_x && p.y >= f_min_y &&
            p.y <= f_max_y) {
          subtract_positions.push_back(p);
        }
      });
      for (const auto &p : subtract_positions) {
        selection_service.deselectAt(p, filter);
      }
      continue;
    }

    chunks.clear();
    map->getVisibleChunks(f_min_x, f_min_y, f_max_x, f_max_y, z, chunks);
    for (const Domain::Chunk *chunk : chunks) {
      if (!chunk) {
        continue;
      }
      chunk->forEachTile([&](const Domain::Tile *tile) {
        if (!tile) {
          return;
        }
        const Domain::Position &p = tile->getPosition();
        if (p.x < f_min_x || p.x > f_max_x || p.y < f_min_y || p.y > f_max_y) {
          return;
        }
        selection_service.addTileEntities(tile, filter);
      });
    }
  }
}

} // namespace MapEditor::AppLogic
