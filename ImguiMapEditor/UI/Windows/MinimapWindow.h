#pragma once

#include "Core/IFileDialogService.h"
#include "Domain/MinimapViewState.h"
#include "Rendering/Minimap/ChunkedMapMinimapSource.h"
#include "Rendering/Minimap/MinimapRenderer.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <imgui.h>
#include <memory>
#include <utility>

namespace MapEditor {

namespace Core {
class IFileDialogService;
class INotificationSink;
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
 * - MMB drag: pan minimap (detaches main-camera tracking)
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

  void setMap(Domain::ChunkedMap *map, Services::ClientDataService *client_data);
  void forgetMap(const Domain::ChunkedMap *map);
  void setGpuContext(Rendering::GpuDevice *device,
                     Rendering::GpuPipelineCache *pipelines,
                     Rendering::GpuStagingRing *staging,
                     Rendering::GpuFrameContext *frame_ctx);
  void releaseGpuResources();

  void setViewSettings(Services::ViewSettings *settings) {
    view_settings_ = settings;
  }
  void setShaderDirectory(std::filesystem::path /*shader_directory*/) {}
  void setViewportSyncCallback(ViewportSyncCallback callback) {
    viewport_sync_callback_ = std::move(callback);
  }
  void setExportMinimapCallback(std::function<void()> callback) {
    on_export_minimap_ = std::move(callback);
  }
  void setNotificationSink(Core::INotificationSink *sink) {
    notification_sink_ = sink;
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

private:
  void renderToolbar();
  void renderCanvasAndOverlays();
  void renderContextMenu();
  void renderFooter(bool hovered, int32_t hover_x, int32_t hover_y);
  void savePngSnapshot();
  void centerOnCamera();

  Rendering::MinimapRenderer renderer_;
  std::unique_ptr<Rendering::ChunkedMapMinimapSource> data_source_;
  Rendering::GpuDevice *gpu_device_ = nullptr;
  Rendering::GpuPipelineCache *pipeline_cache_ = nullptr;
  Rendering::GpuStagingRing *staging_ring_ = nullptr;
  Rendering::GpuFrameContext *frame_ctx_ = nullptr;
  Domain::ChunkedMap *current_map_ = nullptr;
  Services::ClientDataService *current_client_data_ = nullptr;
  Services::ViewSettings *view_settings_ = nullptr;
  Core::INotificationSink *notification_sink_ = nullptr;
  Core::IFileDialogService *file_dialog_service_ = nullptr;
  Core::ScopedFileDialogOwner file_dialog_owner_;

  ViewportSyncCallback viewport_sync_callback_;
  std::function<void()> on_export_minimap_;

  // Main camera state (parallax-adjusted visible center & span in tiles)
  float main_vis_center_x_ = 0.0f;
  float main_vis_center_y_ = 0.0f;
  float main_vis_tiles_w_ = 0.0f;
  float main_vis_tiles_h_ = 0.0f;
  int16_t main_camera_floor_ = 7;

  float last_synced_cam_x_ = 0.0f;
  float last_synced_cam_y_ = 0.0f;
  int16_t last_synced_floor_ = -1;
  bool has_synced_once_ = false;
  bool just_restored_ = false;
  bool tracking_main_camera_ = true;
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
