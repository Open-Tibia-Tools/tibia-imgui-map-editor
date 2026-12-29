#pragma once

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/Position.h"
#include <cstddef>
#include <span>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
class BrushSystem;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
}
} // namespace Domain

namespace Services {
class ClientDataService;

namespace Selection {

/**
 * Dedicated collaborator for in-place selection entity transformations
 * (ground randomization and item/ground/door/creature rotation).
 */
class SelectionTransformActions {
public:
  static size_t randomizeGroundTiles(
      Domain::ChunkedMap &map, ::MapEditor::Brushes::BrushRegistry &registry,
      std::span<const Domain::Position> positions,
      const ClientDataService *client_data = nullptr,
      Domain::History::HistoryManager *history = nullptr,
      std::vector<Domain::Position> *out_mutated_tiles = nullptr);

  static size_t randomizeSelection(
      Core::IMapDocumentView &document,
      Core::ISessionHistoryView &history_view,
      ::MapEditor::Brushes::BrushSystem *brush_system);

  static size_t rotateSelection(Core::IMapDocumentView &document,
                                Core::ISessionHistoryView &history_view,
                                bool clockwise = true);
};

} // namespace Selection
} // namespace Services
} // namespace MapEditor
