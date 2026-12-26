#pragma once

#include "Core/BrushId.h"
#include "Domain/Replace/ReplaceTypes.h"

#include <cstdint>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Selection {
class SelectionService;
} // namespace MapEditor::Services::Selection

namespace MapEditor::Services::Replace {

/**
 * Single-pass collector of unique, sorted item server IDs and canonically
 * sorted catalog `Core::BrushId`s from a ViewportRegion or SelectionService
 * (ground + top-level tile items, matching RME Redux).
 */
class MapItemCollector {
public:
  struct CollectedMapScopeData {
    std::vector<uint16_t> item_ids;
    std::vector<Core::BrushId> brush_ids;
  };

  [[nodiscard]] static CollectedMapScopeData
  collectViewportScope(const Domain::ChunkedMap &map,
                       const Domain::Replace::ViewportRegion &viewport,
                       const Brushes::BrushRegistry *brush_registry = nullptr);

  [[nodiscard]] static CollectedMapScopeData collectSelectionScope(
      const Domain::ChunkedMap &map,
      const Services::Selection::SelectionService &selection,
      const Brushes::BrushRegistry *brush_registry = nullptr,
      Domain::Replace::SelectionTargetMode mode =
          Domain::Replace::SelectionTargetMode::SelectedEntities);

  [[nodiscard]] static std::vector<uint16_t>
  collectViewportItemIds(const Domain::ChunkedMap &map,
                         const Domain::Replace::ViewportRegion &viewport);

  [[nodiscard]] static std::vector<uint16_t> collectSelectionItemIds(
      const Domain::ChunkedMap &map,
      const Services::Selection::SelectionService &selection,
      Domain::Replace::SelectionTargetMode mode =
          Domain::Replace::SelectionTargetMode::SelectedEntities);
};

using CollectedMapScopeData = MapItemCollector::CollectedMapScopeData;

} // namespace MapEditor::Services::Replace
