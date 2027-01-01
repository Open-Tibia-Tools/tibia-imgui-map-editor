#pragma once

#include "Core/CanvasToolTypes.h"
#include "Core/HighlightSettings.h"
#include "Domain/SelectionSettings.h"
#include "UI/Map/IMapOverlayHost.h"
#include <cstdint>
#include <glm/glm.hpp>

struct ImDrawList;

namespace MapEditor {

namespace Brushes {
class BrushController;
} // namespace Brushes

namespace Core {
class IEditorSessionView;
class IMapInputHandler;
} // namespace Core

namespace Domain {
class ChunkedMap;
class ITileOverrideProvider;
} // namespace Domain

namespace Rendering {
struct AnimationTicks;
class ISelectionDataProvider;
class MapRenderer;
class RenderState;
} // namespace Rendering

namespace Services {
struct ViewSettings;
namespace Preview {
class PreviewTileOverrideProvider;
} // namespace Preview
} // namespace Services

namespace UI {

class IconTextureCache;
class MapPanelInput;
class MapViewCamera;

/**
 * Non-owning frame inputs supplied by MapPanel to assemble overlay requests
 * without bloating MapPanel.cpp.
 */
struct MapPanelOverlayBuildContext {
  const MapViewCamera *camera = nullptr;
  const MapPanelInput *input = nullptr;
  Core::IEditorSessionView *session = nullptr;
  Rendering::MapRenderer *renderer = nullptr;
  const Services::ViewSettings *view_settings = nullptr;
  const Domain::SelectionSettings *selection_settings = nullptr;
  const Core::HighlightSettings *highlight_settings = nullptr;
  Brushes::BrushController *brush_controller = nullptr;
  const Core::IMapInputHandler *input_controller = nullptr;
  const Rendering::ISelectionDataProvider *selection_provider = nullptr;
  const IconTextureCache *icon_texture_cache = nullptr;
  uint32_t active_house_id = 0u;
};

struct CanvasCursorState {
  bool is_hovered = false;
  bool any_popup_open = false;
  bool teleport_picking = false;
  bool brush_stroke_active = false;
};

/**
 * Stateless helper assembling Selection / World / Preview / Status overlay
 * requests and canvas cursor presentation for MapPanel.
 */
class MapPanelOverlayBuilder {
public:
  [[nodiscard]] static uint32_t
  resolveActiveHouseId(Brushes::BrushController *brush_controller);

  [[nodiscard]] static SelectionOverlayRequest buildSelectionOverlayRequest(
      const MapPanelOverlayBuildContext &ctx, ImDrawList *draw_list,
      const Domain::ChunkedMap *map,
      const Rendering::AnimationTicks *anim_ticks, const glm::vec2 &mouse_pos,
      bool is_camera_moving);

  [[nodiscard]] static WorldOverlayRequest buildWorldOverlayRequest(
      const MapPanelOverlayBuildContext &ctx, ImDrawList *draw_list,
      Domain::ChunkedMap *map, Rendering::RenderState &state,
      const Rendering::AnimationTicks *anim_ticks,
      const Domain::ITileOverrideProvider *effective_overrides);

  [[nodiscard]] static PreviewOverlayRequest buildPreviewOverlayRequest(
      const MapPanelOverlayBuildContext &ctx, ImDrawList *draw_list,
      const Domain::ChunkedMap *map,
      const Rendering::AnimationTicks *anim_ticks,
      const Services::Preview::PreviewTileOverrideProvider *preview_overrides,
      const Domain::ITileOverrideProvider *effective_overrides);

  [[nodiscard]] static StatusOverlayRequest buildStatusOverlayRequest(
      const MapPanelOverlayBuildContext &ctx, ImDrawList *draw_list,
      bool show_cursor_in_status);

  /**
   * Renders teleport-pick overlay or active tool cursor badge/icon.
   * Returns true when the canvas should display the crosshair cursor.
   */
  [[nodiscard]] static bool presentCanvasCursor(
      const MapPanelOverlayBuildContext &ctx, ImDrawList *draw_list,
      Domain::ChunkedMap *map, IMapOverlayHost *overlay_host,
      const Core::ActiveCanvasToolState &tool_state, const glm::vec2 &mouse_pos,
      const CanvasCursorState &cursor_state);
};

} // namespace UI
} // namespace MapEditor
