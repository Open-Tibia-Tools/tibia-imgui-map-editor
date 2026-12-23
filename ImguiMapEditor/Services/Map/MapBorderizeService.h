#pragma once

#include "Domain/Position.h"
#include <cstddef>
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
      const MapEditor::Brushes::BrushRegistry &registry,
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
      const MapEditor::Brushes::BrushRegistry &registry,
      const ClientDataService *client_data = nullptr,
      std::vector<Domain::Position> *out_mutated_tiles = nullptr);
};

} // namespace Services
} // namespace MapEditor
