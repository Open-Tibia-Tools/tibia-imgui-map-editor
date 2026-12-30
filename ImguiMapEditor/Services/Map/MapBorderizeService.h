#pragma once

#include "Core/Jobs/ITimeSlicedTask.h"
#include "Domain/Position.h"
#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
} // namespace History
} // namespace Domain

namespace Services {

class BrushSettingsService;
class ClientDataService;

struct MapBorderizeTaskResult {
  size_t mutated_tiles = 0;
  std::vector<Domain::Position> mutated_positions;
  std::vector<Domain::Position> restored_positions;
};

struct BorderizeMapTaskRequest {
  Domain::ChunkedMap *map = nullptr;
  Domain::History::HistoryManager *history = nullptr;
  MapEditor::Brushes::BrushRegistry *registry = nullptr;
  const ClientDataService *client_data = nullptr;
  const BrushSettingsService *brush_settings = nullptr;
  std::shared_ptr<MapBorderizeTaskResult> result;
  std::function<void(std::span<const Domain::Position>)>
      on_positions_invalidated;
};

struct RandomizeMapTaskRequest {
  Domain::ChunkedMap *map = nullptr;
  Domain::History::HistoryManager *history = nullptr;
  MapEditor::Brushes::BrushRegistry *registry = nullptr;
  const ClientDataService *client_data = nullptr;
  std::shared_ptr<MapBorderizeTaskResult> result;
  std::function<void(std::span<const Domain::Position>)>
      on_positions_invalidated;
};

/**
 * Map-wide ground borderize and ground randomize utility service.
 * All mutating operations record a single undoable HistoryManager operation and
 * optionally report mutated tile positions for precise renderer invalidation.
 */
class MapBorderizeService {
public:
  /**
   * Re-borderize all ground tiles (and border-adjacent void tiles) across the
   * entire map in a single undoable HistoryManager operation.
   * Respects experimental autoborder config when brush_settings is provided.
   *
   * @return Number of tiles whose state changed.
   */
  static size_t borderizeMap(
      Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
      MapEditor::Brushes::BrushRegistry &registry,
      const ClientDataService *client_data = nullptr,
      const BrushSettingsService *brush_settings = nullptr,
      std::vector<Domain::Position> *out_mutated_tiles = nullptr);

  /**
   * Randomize all ground tiles across the entire map belonging to multi-item
   * GroundBrushes with isReRandomizable() == true, mutating server_id in place
   * to preserve item attributes, in a single undoable HistoryManager operation.
   *
   * @return Number of tiles whose ground item changed.
   */
  static size_t randomizeMap(
      Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
      MapEditor::Brushes::BrushRegistry &registry,
      const ClientDataService *client_data = nullptr,
      std::vector<Domain::Position> *out_mutated_tiles = nullptr);

  /**
   * Chunk-sliced Track B task wrapping map-wide borderize in a single
   * HistoryManager operation; cancel() rolls back via rollbackOperation() and
   * invalidates restored positions.
   */
  [[nodiscard]] static std::unique_ptr<Core::Jobs::ITimeSlicedTask>
  createBorderizeMapTask(BorderizeMapTaskRequest request);

  /**
   * Chunk-sliced Track B task wrapping map-wide randomize in a single
   * HistoryManager operation; cancel() rolls back via rollbackOperation() and
   * invalidates restored positions.
   */
  [[nodiscard]] static std::unique_ptr<Core::Jobs::ITimeSlicedTask>
  createRandomizeMapTask(RandomizeMapTaskRequest request);
};

} // namespace Services
} // namespace MapEditor
