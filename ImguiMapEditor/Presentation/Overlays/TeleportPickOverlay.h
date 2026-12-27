#pragma once

#include <glm/glm.hpp>
#include <imgui.h>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
class ICoordinateTransformer;
} // namespace Domain

namespace Presentation {

/**
 * Renders the live hovered-tile highlight + crosshair reticle ticks + compact
 * coordinate badge on the map canvas while Teleport "Pick from map" mode is
 * active. Zero per-frame heap allocations.
 */
class TeleportPickOverlay {
public:
  TeleportPickOverlay() = default;

  void render(ImDrawList *draw_list,
              const Domain::ICoordinateTransformer &camera,
              const Domain::ChunkedMap *map, const glm::vec2 &mouse_pos) const;
};

} // namespace Presentation
} // namespace MapEditor
