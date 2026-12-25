#pragma once
#include <filesystem>
#include <imgui.h>
#include <memory>

// Forward declarations
namespace MapEditor {
namespace AppLogic {
class EditorSession;
}
namespace Services {
class TechnicalItemRegistry;
}
namespace Services::Selection {
class SelectionService;
}
namespace Presentation {
class PreviewOverlay;
}
namespace Rendering {
class DoorIndicatorOverlay;
class GridOverlay;
class HouseOverlay;
class ISelectionDataProvider;
class StatusOverlay;
class SelectionOverlay;
class OverlayRenderer;
class OverlaySpriteCache;
struct OverlayCollector;
class TileFlagOverlay;
class ZoneOverlay;
} // namespace Rendering
namespace Domain {
class ChunkedMap;
class ICoordinateTransformer;
}
} // namespace MapEditor

namespace MapEditor {
namespace Rendering {

class OverlayManager {
public:
  OverlayManager();
  ~OverlayManager();

  // Prevent copying
  OverlayManager(const OverlayManager &) = delete;
  OverlayManager &operator=(const OverlayManager &) = delete;

  /**
   * Render all active overlays.
   *
   * @param draw_list ImGui draw list to render to
   * @param camera The current map view camera
   * @param session The active editor session
   * @param is_hovered Whether the map window is hovered
   * @param framerate Current application framerate
   * @param input_state Helper struct or arguments for input-dependent overlays
   * (optional, for now passing args directly)
   */
  void render(ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
              const AppLogic::EditorSession *session, bool is_hovered,
              float framerate);

  // Accessors for specific overlays
  DoorIndicatorOverlay &getDoorIndicatorOverlay();
  GridOverlay &getGridOverlay();
  HouseOverlay &getHouseOverlay();
  StatusOverlay &getStatusOverlay();
  SelectionOverlay &getSelectionOverlay();
  Presentation::PreviewOverlay &getPreviewOverlay();
  TileFlagOverlay &getTileFlagOverlay();
  ZoneOverlay &getZoneOverlay();
  OverlayRenderer &getOverlayRenderer();

  /**
   * Set the Level of Detail (LOD) mode.
   * When enabled (low zoom), overlays may simplify or hide themselves.
   */
  void setLODMode(bool enabled);

  /**
   * Bind SelectionService for observer pattern.
   * Registers SelectionOverlay as an observer of selection changes.
   * Call with nullptr to unbind.
   */
  void bindSelectionService(Services::Selection::SelectionService *service);

  /**
   * Forward selection data provider to overlays that highlight selected entities.
   */
  void setSelectionProvider(const ISelectionDataProvider *provider);
  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *techItems);
  void setShaderDirectory(std::filesystem::path shader_directory);

private:
  std::unique_ptr<DoorIndicatorOverlay> door_indicator_overlay_;
  std::unique_ptr<GridOverlay> grid_overlay_;
  std::unique_ptr<HouseOverlay> house_overlay_;
  std::unique_ptr<StatusOverlay> status_overlay_;
  std::unique_ptr<SelectionOverlay> selection_overlay_;
  std::unique_ptr<Presentation::PreviewOverlay> preview_overlay_;
  std::unique_ptr<TileFlagOverlay> tile_flag_overlay_;
  std::unique_ptr<ZoneOverlay> zone_overlay_;
  std::unique_ptr<OverlayRenderer> overlay_renderer_;

  // Track bound selection service for cleanup
  Services::Selection::SelectionService *bound_selection_service_ = nullptr;
};

} // namespace Rendering
} // namespace MapEditor
