#pragma once

#include "Core/IFileDialogService.h"
#include "Domain/MinimapViewState.h"
#include "Rendering/Minimap/MinimapRenderer.h"
#include <cstdint>
#include <functional>
#include <imgui.h>
#include <optional>
#include <utility>

namespace MapEditor {

namespace Core {
class IFileDialogService;
} // namespace Core

namespace Domain {
class ChunkedMap;
}

namespace Rendering {
class GpuDevice;
class GpuFrameContext;
class GpuPipelineCache;
class GpuStagingRing;
} // namespace Rendering

namespace Services {
class ClientDataService;
struct ViewSettings;
} // namespace Services

namespace UI {

using ViewportSyncCallback =
    std::function<void(int32_t x, int32_t y, int16_t z)>;

/**
 * Floating/dockable ImGui minimap window matching main map canvas controls:
 * - LMB click: jump main camera to tile on minimap floor
 * - MMB drag: pan minimap (pauses auto-follow until main canvas moves)
 * - Scroll wheel: cursor-anchored zoom across 16 steps
 * - Ctrl+Scroll wheel: step minimap floor independently (+wheel deeper)
 * - RMB click: lightweight context menu
 * - Focused Arrow keys / PageUp / PageDown: pan / step floor
 * Renders only the map bounds border and main-camera viewport rectangle (no markers).
 */
class MinimapWindow {
public:
  MinimapWindow() = default;
  ~MinimapWindow() = default;

  void setMap(Domain::ChunkedMap *map, const Services::ClientDataService *client_data);
  void forgetMap(const Domain::ChunkedMap *map);
  void setGpuContext(Rendering::GpuDevice *device,
                     Rendering::GpuPipelineCache *pipelines,
                     Rendering::GpuStagingRing *staging,
                     Rendering::GpuFrameContext *frame_ctx);
  void releaseGpuResources();

  void setViewSettings(Services::ViewSettings *settings) {
    view_settings_ = settings;
  }
  void setViewportSyncCallback(ViewportSyncCallback callback) {
    viewport_sync_callback_ = std::move(callback);
  }
  void setExportMinimapCallback(std::function<void()> callback) {
    on_export_minimap_ = std::move(callback);
  }
  void setFileDialogService(Core::IFileDialogService *service) noexcept {
    file_dialog_service_ = service;
  }

  void syncWithCamera(float vis_center_x, float vis_center_y, int16_t cam_floor,
                      float vis_tiles_w, float vis_tiles_h);

  void render(bool *p_visible = nullptr);

  void saveState(Domain::MinimapViewState &state) const;
  void restoreState(const Domain::MinimapViewState &state);

  [[nodiscard]] Rendering::MinimapRenderer &getRenderer() noexcept {
    return renderer_;
  }
  void forceRefresh() noexcept { renderer_.forceRefresh(); }

private:
  [[nodiscard]] bool isActivelyFollowingCamera() const noexcept {
    return auto_follow_camera_ &&
           detach_axes_ == Domain::MinimapDetachAxis::None;
  }
  void jumpMainCameraTo(int32_t world_x, int32_t world_y, int16_t floor);
  void panMinimapByPixels(double dx, double dy);
  void stepMinimapFloor(int delta);
  void renderToolbar();
  void renderCanvasAndOverlays();
  void renderCanvasOverlays(ImDrawList *dl, ImVec2 canvas_pos) const;
  void handleCanvasInput(ImVec2 canvas_pos, bool hovered);
  void renderContextMenu();
  void renderFooter(bool hovered, int32_t hover_x, int32_t hover_y) const;
  void savePngSnapshot();
  void recenterOnMainCamera();
  void enableFollowAndRecenter();

  Rendering::MinimapRenderer renderer_;
  Rendering::GpuDevice *gpu_device_ = nullptr;
  Rendering::GpuPipelineCache *pipeline_cache_ = nullptr;
  Rendering::GpuStagingRing *staging_ring_ = nullptr;
  Rendering::GpuFrameContext *frame_ctx_ = nullptr;
  Domain::ChunkedMap *current_map_ = nullptr;
  uint64_t current_map_id_ = 0u;
  const Services::ClientDataService *current_client_data_ = nullptr;
  Services::ViewSettings *view_settings_ = nullptr;
  Core::IFileDialogService *file_dialog_service_ = nullptr;
  Core::ScopedOwner file_dialog_owner_;

  ViewportSyncCallback viewport_sync_callback_;
  std::function<void()> on_export_minimap_;

  // Main camera state (parallax-adjusted visible center & span in tiles)
  std::optional<Domain::MinimapCameraSnapshot> main_camera_;
  std::optional<Domain::MinimapCameraSnapshot> last_synced_camera_;
  float main_vis_tiles_w_ = 0.0f;
  float main_vis_tiles_h_ = 0.0f;

  bool auto_follow_camera_ = true;
  Domain::MinimapDetachAxis detach_axes_ = Domain::MinimapDetachAxis::None;
  bool sync_camera_zoom_ = false;

  // Canvas & interaction state
  int last_canvas_w_ = 256;
  int last_canvas_h_ = 256;
  bool mmb_panning_ = false;

  // Context menu target tile
  int32_t rmb_world_x_ = 0;
  int32_t rmb_world_y_ = 0;
  int16_t rmb_floor_ = 7;
};

} // namespace UI
} // namespace MapEditor
