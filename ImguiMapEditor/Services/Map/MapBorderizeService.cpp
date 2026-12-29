#include "Services/Map/MapBorderizeService.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Selection/SelectionActions.h"
#include "Utils/PositionUtils.h"
#include <cstdint>
#include <vector>

namespace MapEditor::Services {

size_t MapBorderizeService::borderizeMap(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    Brushes::BrushRegistry &registry, const ClientDataService *client_data,
    const BrushSettingsService *brush_settings,
    std::vector<Domain::Position> *out_mutated_tiles) {
  std::vector<Domain::Position> candidates;
  candidates.reserve(map.getTileCount());

  map.forEachTile([&](const Domain::Tile *tile) {
    if (!tile) {
      return;
    }
    const Domain::Position pos = tile->getPosition();
    candidates.push_back(pos);

    if (const auto *gb =
            Brushes::GroundBrush::resolveGroundBrush(registry, *tile);
        gb && gb->getRules().hasOuterZilchBorderRule()) {
      for (int32_t dy = -1; dy <= 1; ++dy) {
        for (int32_t dx = -1; dx <= 1; ++dx) {
          if (dx == 0 && dy == 0) {
            continue;
          }
          const int64_t nx = static_cast<int64_t>(pos.x) + dx;
          const int64_t ny = static_cast<int64_t>(pos.y) + dy;
          if (!Utils::isWithinMapBounds(map, nx, ny, pos.z)) {
            continue;
          }
          const Domain::Position npos(static_cast<int32_t>(nx),
                                      static_cast<int32_t>(ny), pos.z);
          if (!map.getTile(npos)) {
            candidates.push_back(npos);
          }
        }
      }
    }
  });

  if (candidates.empty()) {
    return 0;
  }

  history.beginOperation("Borderize map", Domain::History::ActionType::Other);

  const size_t mutated_count = Selection::SelectionActions::borderizeTiles(
      map, registry, candidates, out_mutated_tiles,
      {.expand_neighbors = false,
       .align_structures = false,
       .borderize_ground = true},
      nullptr, &history, brush_settings, client_data);

  if (mutated_count == 0) {
    history.cancelOperation();
    return 0;
  }

  map.markChanged();
  history.endOperation(&map);
  return mutated_count;
}

size_t MapBorderizeService::randomizeMap(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    Brushes::BrushRegistry &registry, const ClientDataService *client_data,
    std::vector<Domain::Position> *out_mutated_tiles) {
  std::vector<Domain::Position> candidates;
  candidates.reserve(map.getTileCount());

  map.forEachTile([&](const Domain::Tile *tile) {
    if (tile && tile->hasGround()) {
      candidates.push_back(tile->getPosition());
    }
  });

  if (candidates.empty()) {
    return 0;
  }

  history.beginOperation("Randomize map", Domain::History::ActionType::Other);

  const size_t mutated_count = Selection::SelectionActions::randomizeGroundTiles(
      map, registry, candidates, client_data, &history, out_mutated_tiles);

  if (mutated_count == 0) {
    history.cancelOperation();
    return 0;
  }

  map.markChanged();
  history.endOperation(&map);
  return mutated_count;
}

} // namespace MapEditor::Services
