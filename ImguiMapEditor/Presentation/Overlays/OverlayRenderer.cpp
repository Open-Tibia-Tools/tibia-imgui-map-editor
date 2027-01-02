#include "OverlayRenderer.h"
#include "Core/Tooltips/MapCardLodPolicy.h"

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

  const bool skip_detailed_overlays =
      (Core::Tooltips::resolveMapCardZoomTier(camera.getZoom()) ==
       Core::Tooltips::MapCardZoomTier::Hidden);

  const glm::vec2 viewport_pos = camera.getViewportPos();
  const glm::vec2 viewport_size = camera.getViewportSize();
  draw_list->PushClipRect(ImVec2(viewport_pos.x, viewport_pos.y),
                          ImVec2(viewport_pos.x + viewport_size.x,
                                 viewport_pos.y + viewport_size.y),
                          true);

  if (collector && !skip_detailed_overlays) {
    spawn_renderer_.renderFromCollector(draw_list, camera, collector, settings,
                                        settings.show_spawns);
  }

  draw_list->PopClipRect();
}

void OverlayRenderer::setLODMode(bool enabled) noexcept {
  spawn_renderer_.setLODMode(enabled);
}

} // namespace Rendering
} // namespace MapEditor
