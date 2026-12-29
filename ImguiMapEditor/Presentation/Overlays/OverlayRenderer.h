#pragma once
#include "Domain/ChunkedMap.h"
#include "Domain/ICoordinateTransformer.h"
#include "Presentation/Overlays/SpawnLabelOverlay.h"
#include "Presentation/Overlays/TooltipOverlay.h"
#include "Rendering/Overlays/OverlayCollector.h"
#include "Services/ViewSettings.h"
#include <imgui.h>

namespace MapEditor {
namespace Rendering {

/**
 * Coordinator for collected map overlay rendering (spawn radius borders and
 * tile attribute speech bubbles).
 */
class OverlayRenderer {
public:
  OverlayRenderer() = default;
  ~OverlayRenderer() = default;

  /**
   * Render all enabled collected overlays.
   */
  void render(ImDrawList *draw_list,
              const Domain::ICoordinateTransformer &camera,
              Domain::ChunkedMap *map, const Services::ViewSettings &settings,
              const OverlayCollector *collector = nullptr);

  /**
   * Set LOD mode to enable/disable simplified rendering.
   * Propagates to sub-renderers.
   */
  void setLODMode(bool enabled) noexcept;

private:
  SpawnLabelOverlay spawn_renderer_;
  Presentation::TooltipOverlay tooltip_renderer_;
};

} // namespace Rendering
} // namespace MapEditor
