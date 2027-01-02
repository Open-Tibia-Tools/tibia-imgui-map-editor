#pragma once

#include "Core/CanvasToolTypes.h"
#include "Core/HighlightSettings.h"
#include "Domain/ChunkedMap.h"
#include "Domain/CompositeTileOverrideProvider.h"
#include "Domain/Position.h"
#include "Domain/SelectionSettings.h"
#include "MapPanelInput.h"
#include "MapViewCamera.h"
#include "Rendering/Selection/SelectionDataProviderAdapter.h"
#include "Services/Preview/PreviewTileOverrideProvider.h"
#include "Services/ViewSettings.h"
#include "UI/Map/IMapOverlayHost.h"
#include "UI/Map/MapCardContextMenu.h"
#include "UI/Map/MapContextAction.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <utility>

struct ImDrawList;

namespace MapEditor {
namespace Domain {
namespace Replace {
struct ReplacePreviewSnapshot;
} // namespace Replace
} // namespace Domain
namespace Rendering {
class GpuDevice;
class GpuFrameContext;
class GpuPipelineCache;
class GpuStagingRing;
class MapRenderer;
class RenderState;
struct AnimationTicks;
class ISelectionDataProvider;
} // namespace Rendering
namespace Brushes {
class BrushController;
}
namespace Core {
class ICanvasModeService;
class IEditorSessionView;
class IMapInputHandler;
} // namespace Core
namespace Services {
class TechnicalItemRegistry;
}

namespace UI {

/**
 * Map canvas panel for displaying and interacting with the map.
 * Coordinates camera, input, and overlay rendering through extracted
 * sub-components.
 */
class MapPanel {
public:
  MapPanel();
  explicit MapPanel(std::unique_ptr<IMapOverlayHost> overlay_host);
  ~MapPanel();

  void render(Domain::ChunkedMap *map, Rendering::RenderState &state,
              Rendering::MapRenderer *renderer);

  void render(Domain::ChunkedMap *map, Rendering::RenderState &state,
              Rendering::MapRenderer *renderer,
              const Rendering::AnimationTicks *anim_ticks);

  /**
   * Read-Freeze rendering path: blits the last cached viewport texture under a
   * dimmed backdrop without reading ChunkedMap, overlays, or canvas input.
   */
  void renderFrozenViewport(Rendering::MapRenderer *renderer);

  // Camera access (delegates to MapViewCamera)
  glm::vec2 getCameraPosition() const { return camera_.getCameraPosition(); }
  int16_t getCurrentFloor() const {
    return static_cast<int16_t>(camera_.getCurrentFloor());
  }
  void setCameraPosition(float x, float y);
  /// Switch to pos.z (clamped) and center the viewport on tile pos with
  /// upper-floor parallax compensation, syncing ViewSettings and ViewState.
  void centerOnTile(const Domain::Position &pos);
  void setMapBounds(int32_t w, int32_t h) { camera_.setMapBounds(w, h); }
  float getZoom() const { return camera_.getZoom(); }
  void setZoom(float zoom);
  void zoomIn();
  void zoomOut();
  void zoomReset();
  void setCurrentFloor(int16_t floor);
  void floorUp();
  void floorDown();

  Domain::Position getCameraCenter() const { return camera_.getCameraCenter(); }

  // Viewport info
  glm::vec2 getViewportSize() const { return camera_.getViewportSize(); }
  glm::vec2 getViewportPos() const { return camera_.getViewportPos(); }
  [[nodiscard]] bool isViewportHovered() const noexcept { return is_hovered_; }
  [[nodiscard]] bool wantsCrosshairCursor() const noexcept {
    return wants_crosshair_cursor_;
  }

  // Coordinate transforms (delegates to MapViewCamera)
  Domain::Position screenToTile(const glm::vec2 &screen_pos) const {
    return camera_.screenToTile(screen_pos);
  }
  glm::vec2 tileToScreen(const Domain::Position &tile_pos) const {
    return camera_.tileToScreen(tile_pos);
  }

  // Dependency injection
  void setViewSettings(Services::ViewSettings &settings) {
    view_settings_ = &settings;
  }
  void setEditorSession(Core::IEditorSessionView *session);
  Core::IEditorSessionView *getEditorSession() const { return session_; }
  void resetInputState();
  [[nodiscard]] bool hasActiveInteraction() const noexcept {
    return input_.hasActiveInteraction();
  }
  void syncToolShortcuts(const ToolShortcutFrameState &frame_state);
  void setInputController(Core::IMapInputHandler *controller) {
    input_controller_ = controller;
  }
  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *tech_items);
  void setGpuContext(Rendering::GpuDevice *device,
                     Rendering::GpuPipelineCache *pipelines,
                     Rendering::GpuStagingRing *staging,
                     Rendering::GpuFrameContext *frame_ctx);
  void releaseGpuResources();
  void setActiveZoneId(uint16_t zone_id) noexcept;
  void setReplacePreview(
      const Domain::Replace::ReplacePreviewSnapshot *snapshot,
      bool hold_before = false) noexcept;
  void setSelectionSettings(Domain::SelectionSettings *settings) {
    selection_settings_ = settings;
  }
  void setHighlightSettings(
      const Core::HighlightSettings *settings) noexcept {
    highlight_settings_ = settings;
  }
  void setBrushController(Brushes::BrushController *brush_controller) {
    brush_controller_ = brush_controller;
    input_.setBrushController(brush_controller);
  }
  void setModeCoordinator(Core::ICanvasModeService *mode_coordinator) {
    mode_coordinator_ = mode_coordinator;
    input_.setModeCoordinator(mode_coordinator);
  }

  // Context menu state
  bool shouldShowContextMenu() const { return input_.shouldShowContextMenu(); }
  void clearContextMenuFlag() { input_.clearContextMenuFlag(); }
  void setSuppressRightClick(bool suppress) noexcept {
    input_.setSuppressRightClick(suppress);
  }
  Domain::Position getContextMenuPosition() const {
    return input_.getContextMenuPosition();
  }
  void closeCardContextMenu() noexcept { clearCardInteractionState(); }
  [[nodiscard]] MapContextAction takePendingCardAction() {
    return std::exchange(pending_card_action_, std::monostate{});
  }
  [[nodiscard]] MapContextAction
  renderCardContextMenu(const MapCardContextMenu::RenderContext &ctx);
  [[nodiscard]] std::span<const Core::Tooltips::MapCardSlotDescriptor>
  getRegisteredMapCardSlots() const noexcept;
  void setMapCardChordHudState(
      const Core::Tooltips::MapCardChordHudState &state) noexcept;
  [[nodiscard]] std::optional<uint8_t>
  consumeMapCardHudClickedSlot() noexcept {
    return std::exchange(last_hud_clicked_slot_, std::nullopt);
  }

private:
  struct FrameCapture {
    glm::vec2 mouse_pos{0.0f, 0.0f};
    bool any_popup_open = false;
    bool over_status_overlay = false;
    bool canvas_active = false;
  };

  struct PreviewSyncResult {
    const Services::Preview::PreviewTileOverrideProvider *preview_overrides =
        nullptr;
    const Domain::ITileOverrideProvider *effective_overrides = nullptr;
    bool show_preview = false;
    bool teleport_picking = false;
    bool brush_stroke_active = false;
  };

  void renderInternal(Domain::ChunkedMap *map, Rendering::RenderState &state,
                      Rendering::MapRenderer *renderer,
                      const Rendering::AnimationTicks *anim_ticks = nullptr);

  FrameCapture captureCanvasFrame(float x, float y, float w, float h);
  void handleFrameInput(const FrameCapture &frame,
                        const Rendering::AnimationTicks *anim_ticks,
                        Core::ActiveCanvasToolState &out_tool_state,
                        bool &out_tab_preview_active);
  void syncCameraSettings();
  PreviewSyncResult syncActivePreviewProvider(Domain::ChunkedMap *map,
                                              Rendering::MapRenderer *renderer,
                                              const FrameCapture &frame,
                                              bool tab_preview_active);
  void renderCanvas(Domain::ChunkedMap *map, Rendering::RenderState &state,
                    Rendering::MapRenderer *renderer,
                    const Rendering::AnimationTicks *anim_ticks,
                    const Rendering::ISelectionDataProvider *selection_provider,
                    uint32_t active_house_id,
                    const Domain::ITileOverrideProvider *tile_overrides);
  void renderBackground();
  void clearCardInteractionState() noexcept;

  MapViewCamera camera_;
  MapPanelInput input_;
  MapCardContextMenu card_context_menu_;
  std::unique_ptr<IMapOverlayHost> overlay_host_;

  std::optional<MapCardHitInfo> hovered_card_;
  bool hovered_card_blocks_lmb_ = false;
  std::optional<uint8_t> last_hud_clicked_slot_;
  MapContextAction pending_card_action_{};

  // Dependencies (non-owning)
  Rendering::GpuDevice *gpu_device_ = nullptr;
  Rendering::GpuPipelineCache *pipeline_cache_ = nullptr;
  Rendering::GpuStagingRing *staging_ring_ = nullptr;
  Rendering::GpuFrameContext *frame_ctx_ = nullptr;
  Services::ViewSettings *view_settings_ = nullptr;
  Core::IEditorSessionView *session_ = nullptr;
  Core::IMapInputHandler *input_controller_ = nullptr;
  Rendering::SelectionDataProviderAdapter selection_adapter_;
  Domain::SelectionSettings *selection_settings_ = nullptr;
  const Core::HighlightSettings *highlight_settings_ = nullptr;
  Brushes::BrushController *brush_controller_ = nullptr;
  Core::ICanvasModeService *mode_coordinator_ = nullptr;
  const Domain::Replace::ReplacePreviewSnapshot *replace_preview_ = nullptr;
  bool replace_preview_hold_before_ = false;
  std::shared_ptr<const Domain::ITileOverrideProvider> retained_tile_overrides_;
  Services::Preview::PreviewTileOverrideProvider preview_tile_overrides_;
  Domain::CompositeTileOverrideProvider composite_tile_overrides_;

  glm::vec2 last_cam_pos_{0.0f, 0.0f};
  float last_cam_zoom_ = 1.0f;
  bool has_last_cam_state_ = false;
  int camera_settle_frames_ = 0;

  bool is_hovered_ = false;
  bool is_focused_ = false;
  bool drag_preview_active_ = false;
  bool wants_crosshair_cursor_ = false;
};

} // namespace UI
} // namespace MapEditor
