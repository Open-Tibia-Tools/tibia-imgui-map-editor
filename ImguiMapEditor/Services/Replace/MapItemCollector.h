#pragma once

#include "Domain/Replace/ReplaceTypes.h"

#include <cstdint>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Selection {
class SelectionService;
} // namespace MapEditor::Services::Selection

namespace MapEditor::Services::Replace {

/**
 * Collects unique, sorted item server IDs from a ViewportRegion or
 * SelectionService (ground + top-level tile items, matching RME Redux).
 */
class MapItemCollector {
public:
  [[nodiscard]] static std::vector<uint16_t>
  collectViewportItemIds(const Domain::ChunkedMap &map,
                         const Domain::Replace::ViewportRegion &viewport);

  [[nodiscard]] static std::vector<uint16_t> collectSelectionItemIds(
      const Domain::ChunkedMap &map,
      const Services::Selection::SelectionService &selection,
      Domain::Replace::SelectionTargetMode mode =
          Domain::Replace::SelectionTargetMode::SelectedEntities);
};

} // namespace MapEditor::Services::Replace
