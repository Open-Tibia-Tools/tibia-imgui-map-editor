#include "OverlayRenderer.h"
#include "Core/Config.h"

namespace MapEditor {
namespace Rendering {

void OverlayRenderer::render(ImDrawList *draw_list,
                             const Domain::ICoordinateTransformer &camera,
                             Domain::ChunkedMap *map,
                             const Services::ViewSettings &settings,
                             const OverlayCollector *collector) {
  if (!draw_list || !map || settings.show_as_minimap) {
    return;
  }

  // PERFORMANCE: Skip detailed overlays at very low zoom (LOD mode)
  // At <=20% zoom, tiles are ~6px and overlays are illegible anyway
  const bool skip_detailed_overlays =
      (camera.getZoom() <= Config::Performance::OVERLAY_ZOOM_THRESHOLD);

  const glm::vec2 viewport_pos = camera.getViewportPos();
  const glm::vec2 viewport_size = camera.getViewportSize();
  draw_list->PushClipRect(ImVec2(viewport_pos.x, viewport_pos.y),
                          ImVec2(viewport_pos.x + viewport_size.x,
                                 viewport_pos.y + viewport_size.y),
                          true);

  if (collector && !skip_detailed_overlays) {
    spawn_renderer_.renderFromCollector(draw_list, camera, collector, settings,
                                        settings.show_spawns);

    if (settings.show_tooltips) {
      tooltip_renderer_.renderFromCollector(draw_list, camera,
                                            collector->tooltips);
    }
  }

  draw_list->PopClipRect();
}

void OverlayRenderer::setLODMode(bool enabled) noexcept {
  spawn_renderer_.setLODMode(enabled);
  tooltip_renderer_.setLODMode(enabled);
}

} // namespace Rendering
} // namespace MapEditor
