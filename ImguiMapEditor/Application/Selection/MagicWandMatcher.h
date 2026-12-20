#pragma once
#include "Application/Selection/MagicWandSelector.h"
#include "Application/Selection/MagicWandTargetResolver.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/SelectionMode.h"
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
}

namespace Domain {
class ChunkedMap;
}

namespace Services {
class ClientDataService;
}

namespace AppLogic {

/**
 * Multi-floor target matcher for Magic Wand (Viewport and 2D/3D Neighbour BFS).
 * Honors SelectionFloorScope, FloorVisibilityMode, Compensate Selection,
 * and optional per-floor room constraint (with WallBrush exempted).
 */
struct MagicWandMatcher {
  [[nodiscard]] static MagicWandSelector::ViewportTileBounds
  clampBounds(const Domain::ChunkedMap &map,
              const MagicWandSelector::ViewportTileBounds &raw) noexcept;

  [[nodiscard]] static MagicWandTarget collectMatches(
      const Domain::ChunkedMap &map,
      const Domain::Selection::SelectionEntry &hit,
      const Domain::Position &click_pos, const SelectionPickContext &pick_ctx,
      Domain::MagicWandMode mode,
      const MagicWandSelector::ViewportTileBounds &raw_bounds,
      bool constrain_to_room, const Brushes::BrushRegistry *registry,
      const Services::ClientDataService *client_data,
      std::vector<Domain::Selection::SelectionEntry> &matched);
};

} // namespace AppLogic
} // namespace MapEditor
