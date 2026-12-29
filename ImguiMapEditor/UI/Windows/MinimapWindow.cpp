#include "MinimapWindow.h"
#include "Core/INotificationSink.h"
#include "Core/TextureHandle.h"
#include "Domain/ChunkedMap.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Services/Map/MinimapExportService.h"
#include "Services/ViewSettings.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ImGuiTexture.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <filesystem>
#include <format>
#include <string>
#include <utility>
#include <vector>

namespace MapEditor {
namespace UI {

void MinimapWindow::setMap(Domain::ChunkedMap *map,
                           Services::ClientDataService *client_data) {
  if (current_map_ == map && current_client_data_ == client_data) {
    return;
  }
  current_map_ = map;
  current_client_data_ = client_data;

  if (map) {
    data_source_ =
        std::make_unique<Rendering::ChunkedMapMinimapSource>(map, client_data);
    renderer_.setDataSource(data_source_.get());
    renderer_.forceRefresh();
    has_synced_once_ = false;
  } else {
    data_source_.reset();
    renderer_.setDataSource(nullptr);
    has_synced_once_ = false;
  }
}

void MinimapWindow::forgetMap(const Domain::ChunkedMap *map) {
  if (!map) {
    return;
  }
  renderer_.forgetMap(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(map)));
  if (current_map_ == map) {
    current_map_ = nullptr;
    current_client_data_ = nullptr;
    data_source_.reset();
    renderer_.setDataSource(nullptr);
    has_synced_once_ = false;
  }
}

void MinimapWindow::setGpuContext(Rendering::GpuDevice *device,
                                  Rendering::GpuPipelineCache *pipelines,
                                  Rendering::GpuStagingRing *staging,
                                  Rendering::GpuFrameContext *frame_ctx) {
  if (gpu_device_ != device || pipeline_cache_ != pipelines ||
      staging_ring_ != staging) {
    renderer_.shutdown();
  }
  gpu_device_ = device;
  pipeline_cache_ = pipelines;
  staging_ring_ = staging;
  frame_ctx_ = frame_ctx;
}

void MinimapWindow::releaseGpuResources() {
  renderer_.shutdown();
  gpu_device_ = nullptr;
  pipeline_cache_ = nullptr;
  staging_ring_ = nullptr;
  frame_ctx_ = nullptr;
}

void MinimapWindow::centerOnCamera() {
  renderer_.setViewCenter(main_vis_center_x_, main_vis_center_y_);
  renderer_.setFloor(main_camera_floor_);
  tracking_main_camera_ = true;
}

void MinimapWindow::syncWithCamera(float vis_center_x, float vis_center_y,
                                   int16_t cam_floor, float vis_tiles_w,
                                   float vis_tiles_h) {
  main_vis_center_x_ = vis_center_x;
  main_vis_center_y_ = vis_center_y;
  main_vis_tiles_w_ = vis_tiles_w;
  main_vis_tiles_h_ = vis_tiles_h;
  main_camera_floor_ = cam_floor;

  if (just_restored_) {
    last_synced_cam_x_ = vis_center_x;
    last_synced_cam_y_ = vis_center_y;
    last_synced_floor_ = cam_floor;
    has_synced_once_ = true;
    just_restored_ = false;
    return;
  }

  const bool moved =
      !has_synced_once_ ||
      std::abs(vis_center_x - last_synced_cam_x_) > 0.01f ||
      std::abs(vis_center_y - last_synced_cam_y_) > 0.01f ||
      cam_floor != last_synced_floor_;

  if (moved) {
    last_synced_cam_x_ = vis_center_x;
    last_synced_cam_y_ = vis_center_y;
    last_synced_floor_ = cam_floor;
    has_synced_once_ = true;
    if (tracking_main_camera_) {
      renderer_.setViewCenter(vis_center_x, vis_center_y);
      renderer_.setFloor(cam_floor);
    }
  }
}

void MinimapWindow::saveState(Domain::MinimapViewState &state) const {
  state.center_x = renderer_.getCenterX();
  state.center_y = renderer_.getCenterY();
  state.floor = renderer_.getFloor();
  state.zoom_step = renderer_.getZoomStep();
  state.show_all_floors = renderer_.isShowAllFloors();
  state.tracking_main_camera = tracking_main_camera_;
  state.sync_camera_zoom = sync_camera_zoom_;
  state.initialized = true;
}

void MinimapWindow::restoreState(const Domain::MinimapViewState &state) {
  if (!state.initialized) {
    tracking_main_camera_ = true;
    sync_camera_zoom_ = false;
    has_synced_once_ = false;
    just_restored_ = false;
    return;
  }
  renderer_.setViewCenter(state.center_x, state.center_y);
  renderer_.setFloor(state.floor);
  renderer_.setZoomStep(state.zoom_step);
  renderer_.setShowAllFloors(state.show_all_floors);
  tracking_main_camera_ = state.tracking_main_camera;
  sync_camera_zoom_ = state.sync_camera_zoom;
  just_restored_ = true;
}

void MinimapWindow::render(bool *p_visible) {
  if (p_visible && !*p_visible) {
    return;
  }

  if (view_settings_) {
    renderer_.setUpdateDelayMs(view_settings_->minimap_update_delay_ms);
    renderer_.setFloorVisibilityMode(view_settings_->floor_visibility_mode);
  }

  ImGui::SetNextWindowSize(ImVec2(300, 320), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSizeConstraints(ImVec2(220, 200),
                                      ImVec2(FLT_MAX, FLT_MAX));

  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
  if (ImGui::Begin(ICON_FA_MAP " Minimap###MinimapWindow", p_visible, flags)) {
    renderToolbar();
    ImGui::Separator();
    renderCanvasAndOverlays();
  }
  ImGui::End();
}

void MinimapWindow::renderCanvasAndOverlays() {
  const float footer_h = ImGui::GetTextLineHeight() + 6.0f;
  const ImVec2 avail = ImGui::GetContentRegionAvail();
  const int canvas_w = std::max(1, static_cast<int>(avail.x));
  const int canvas_h = std::max(1, static_cast<int>(avail.y - footer_h));
  last_canvas_w_ = canvas_w;
  last_canvas_h_ = canvas_h;

  const ImVec2 canvas_pos = ImGui::GetCursorScreenPos();
  const ImVec2 canvas_size(static_cast<float>(canvas_w),
                           static_cast<float>(canvas_h));
  const ImVec2 canvas_max(canvas_pos.x + canvas_size.x,
                          canvas_pos.y + canvas_size.y);

  // InvisibleButton owns mouse drag so floating ImGui windows never drag along.
  ImGui::InvisibleButton("##MinimapCanvas", canvas_size,
                         ImGuiButtonFlags_MouseButtonLeft |
                             ImGuiButtonFlags_MouseButtonMiddle |
                             ImGuiButtonFlags_MouseButtonRight);
  const bool hovered = ImGui::IsItemHovered();
  ImGuiIO &io = ImGui::GetIO();

  // Render minimap image into canvas rect (SDL_GPU top-down UV 0..1).
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(canvas_pos, canvas_max, true);

  if (data_source_) {
    if (sync_camera_zoom_ && main_vis_tiles_w_ > 0.0f &&
        main_vis_tiles_h_ > 0.0f) {
      renderer_.syncZoomToViewport(main_vis_tiles_w_, main_vis_tiles_h_,
                                   canvas_w, canvas_h);
    }
    renderer_.setFramebufferScale(io.DisplayFramebufferScale.x,
                                  io.DisplayFramebufferScale.y);
    if (!renderer_.isInitialized() && gpu_device_ != nullptr &&
        gpu_device_->isValid() && pipeline_cache_ != nullptr &&
        pipeline_cache_->isInitialized() && staging_ring_ != nullptr &&
        staging_ring_->isInitialized()) {
      (void)renderer_.initialize(*gpu_device_, *pipeline_cache_, *staging_ring_);
    }
    if (renderer_.isInitialized() && frame_ctx_ != nullptr &&
        frame_ctx_->commandBuffer() != nullptr) {
      renderer_.update(*frame_ctx_, canvas_w, canvas_h);
    }
    const Core::TextureHandle tex_handle = renderer_.getTextureHandle();
    if (tex_handle.isValid()) {
      UI::addImageNearest(dl, tex_handle, canvas_pos, canvas_max,
                          ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f));
    }

    // 1. Subtle gray map bounds border [0..W, 0..H]
    int32_t map_w = 0;
    int32_t map_h = 0;
    data_source_->getNominalMapDimensions(map_w, map_h);
    if (map_w > 0 && map_h > 0) {
      float bx0 = 0.0f, by0 = 0.0f, bx1 = 0.0f, by1 = 0.0f;
      renderer_.worldToScreen(0.0, 0.0, bx0, by0);
      renderer_.worldToScreen(static_cast<double>(map_w),
                              static_cast<double>(map_h), bx1, by1);
      dl->AddRect(ImVec2(canvas_pos.x + bx0, canvas_pos.y + by0),
                  ImVec2(canvas_pos.x + bx1, canvas_pos.y + by1),
                  IM_COL32(115, 115, 115, 150), 0.0f, 0, 1.0f);
    }

    // 2. Hollow white main-camera viewport rectangle (no markers)
    const bool show_box = !view_settings_ || view_settings_->show_minimap_view_box;
    if (show_box && main_vis_tiles_w_ > 0.0f && main_vis_tiles_h_ > 0.0f) {
      float vx0 = 0.0f, vy0 = 0.0f, vx1 = 0.0f, vy1 = 0.0f;
      renderer_.worldToScreen(main_vis_center_x_ - main_vis_tiles_w_ * 0.5,
                              main_vis_center_y_ - main_vis_tiles_h_ * 0.5, vx0,
                              vy0);
      renderer_.worldToScreen(main_vis_center_x_ + main_vis_tiles_w_ * 0.5,
                              main_vis_center_y_ + main_vis_tiles_h_ * 0.5, vx1,
                              vy1);
      float rw = vx1 - vx0;
      float rh = vy1 - vy0;
      const float cx = (vx0 + vx1) * 0.5f;
      const float cy = (vy0 + vy1) * 0.5f;
      if (rw < 4.0f) {
        rw = 4.0f;
      }
      if (rh < 4.0f) {
        rh = 4.0f;
      }
      const ImVec2 p0(canvas_pos.x + cx - rw * 0.5f,
                      canvas_pos.y + cy - rh * 0.5f);
      const ImVec2 p1(canvas_pos.x + cx + rw * 0.5f,
                      canvas_pos.y + cy + rh * 0.5f);
      dl->AddRect(ImVec2(p0.x - 1.0f, p0.y - 1.0f),
                  ImVec2(p1.x + 1.0f, p1.y + 1.0f), IM_COL32(0, 0, 0, 170),
                  0.0f, 0, 1.0f);
      dl->AddRect(p0, p1, IM_COL32(255, 255, 255, 235), 0.0f, 0, 1.5f);
    }
  } else {
    dl->AddRectFilled(canvas_pos, canvas_max, IM_COL32(0, 0, 0, 255));
  }
  dl->PopClipRect();

  // Map-canvas-matching controls: MMB drag pan, LMB click jump, Wheel zoom, Ctrl+Wheel floor.
  if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
    mmb_panning_ = true;
  }
  if (mmb_panning_) {
    if (ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
      if (std::abs(io.MouseDelta.x) > 0.0f || std::abs(io.MouseDelta.y) > 0.0f) {
        renderer_.panByPixels(io.MouseDelta.x, io.MouseDelta.y);
        tracking_main_camera_ = false;
      }
      ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    } else {
      mmb_panning_ = false;
    }
  }

  if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
      viewport_sync_callback_) {
    int32_t wx = 0, wy = 0;
    renderer_.screenToWorld(io.MousePos.x - canvas_pos.x,
                            io.MousePos.y - canvas_pos.y, wx, wy);
    viewport_sync_callback_(wx, wy, renderer_.getFloor());
  }

  if (ImGui::IsWindowFocused()) {
    constexpr double kKeyPanPx = 32.0;
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) {
      renderer_.panByPixels(kKeyPanPx, 0.0);
      tracking_main_camera_ = false;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) {
      renderer_.panByPixels(-kKeyPanPx, 0.0);
      tracking_main_camera_ = false;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
      renderer_.panByPixels(0.0, kKeyPanPx);
      tracking_main_camera_ = false;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
      renderer_.panByPixels(0.0, -kKeyPanPx);
      tracking_main_camera_ = false;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) {
      renderer_.setFloor(static_cast<int16_t>(renderer_.getFloor() - 1));
      tracking_main_camera_ = false;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) {
      renderer_.setFloor(static_cast<int16_t>(renderer_.getFloor() + 1));
      tracking_main_camera_ = false;
    }
  }

  if (hovered && io.MouseWheel != 0.0f) {
    if (io.KeyCtrl) {
      // Redux convention: +wheel steps deeper (toward 15), -wheel higher (toward 0).
      const int step = (io.MouseWheel > 0.0f) ? 1 : -1;
      renderer_.setFloor(static_cast<int16_t>(renderer_.getFloor() + step));
      tracking_main_camera_ = false;
    } else {
      const int delta = (io.MouseWheel > 0.0f) ? 1 : -1;
      renderer_.zoomAtScreenPoint(delta, io.MousePos.x - canvas_pos.x,
                                  io.MousePos.y - canvas_pos.y);
      tracking_main_camera_ = false;
      sync_camera_zoom_ = false;
    }
  }

  if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    renderer_.screenToWorld(io.MousePos.x - canvas_pos.x,
                            io.MousePos.y - canvas_pos.y, rmb_world_x_,
                            rmb_world_y_);
    rmb_floor_ = renderer_.getFloor();
  }

  renderContextMenu();

  int32_t hover_x = 0;
  int32_t hover_y = 0;
  if (hovered) {
    renderer_.screenToWorld(io.MousePos.x - canvas_pos.x,
                            io.MousePos.y - canvas_pos.y, hover_x, hover_y);
  }
  renderFooter(hovered, hover_x, hover_y);
}

void MinimapWindow::renderContextMenu() {
  if (!ImGui::BeginPopupContextItem("##MinimapContextMenu")) {
    return;
  }
  if (ImGui::MenuItem(ICON_FA_LOCATION_DOT " Jump Here", nullptr, false,
                      static_cast<bool>(viewport_sync_callback_))) {
    viewport_sync_callback_(rmb_world_x_, rmb_world_y_, rmb_floor_);
  }
  if (ImGui::MenuItem(ICON_FA_COPY " Copy Position")) {
    const std::string text =
        std::format("{}, {}, {}", rmb_world_x_, rmb_world_y_, rmb_floor_);
    ImGui::SetClipboardText(text.c_str());
    Core::notifyInfo(notification_sink_,
                     std::format("Copied position: {}", text), 1500);
  }
  ImGui::Separator();
  if (ImGui::MenuItem(ICON_FA_CROSSHAIRS " Center on Camera")) {
    centerOnCamera();
  }
  ImGui::Separator();
  ImGui::MenuItem("Follow Camera", nullptr, &tracking_main_camera_);
  ImGui::MenuItem("Sync Camera Zoom", nullptr, &sync_camera_zoom_);
  if (view_settings_) {
    ImGui::MenuItem("Show Viewport Box", nullptr,
                    &view_settings_->show_minimap_view_box);
  }
  ImGui::Separator();
  if (ImGui::MenuItem(ICON_FA_CAMERA " Save PNG Snapshot...", nullptr, false,
                      data_source_ != nullptr)) {
    savePngSnapshot();
  }
  if (ImGui::MenuItem(ICON_FA_FILE_EXPORT " Export Minimap...", nullptr, false,
                      static_cast<bool>(on_export_minimap_))) {
    on_export_minimap_();
  }
  ImGui::EndPopup();
}

void MinimapWindow::renderFooter(bool hovered, int32_t hover_x,
                                 int32_t hover_y) {
  Typography::ScopedFont small_font(Typography::Role::Small);
  ImGui::Spacing();
  if (hovered) {
    ImGui::Text("X: %d  Y: %d  Z: %d", hover_x, hover_y, renderer_.getFloor());
  } else {
    ImGui::TextColored(SemanticColors::MutedText(), "Center: %d, %d, %d",
                       static_cast<int32_t>(std::lround(renderer_.getCenterX())),
                       static_cast<int32_t>(std::lround(renderer_.getCenterY())),
                       renderer_.getFloor());
  }
  const std::string ratio = renderer_.getZoomRatioString();
  const float rw = ImGui::CalcTextSize(ratio.c_str()).x;
  ImGui::SameLine(0.0f, 0.0f);
  const float avail_x = ImGui::GetContentRegionAvail().x;
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(8.0f, avail_x - rw));
  ImGui::TextColored(SemanticColors::MutedText(), "%s", ratio.c_str());
}

void MinimapWindow::savePngSnapshot() {
  std::vector<uint8_t> rgba;
  int w = 0;
  int h = 0;
  if (!renderer_.captureCleanRgba(rgba, w, h)) {
    Core::notifyError(notification_sink_,
                      "Failed to capture clean minimap snapshot.");
    return;
  }

  if (!file_dialog_service_) {
    Core::notifyError(notification_sink_,
                      "File dialog service is unavailable.");
    return;
  }

  Core::SaveFileDialogOptions opts;
  opts.filters = {{"PNG Image", "png"}};
  opts.default_filename = std::format("minimap_z{}.png", renderer_.getFloor());
  file_dialog_service_->showSaveFileDialog(
      opts, file_dialog_owner_.token(),
      [this, rgba = std::move(rgba), w, h](const Core::FileDialogResult &res) {
        if (!res.isSelected()) {
          return;
        }
        std::filesystem::path target = res.firstPath();
        if (target.extension().empty()) {
          target.replace_extension(".png");
        }
        std::string err;
        if (Services::MinimapExportService::saveCleanPng(target, rgba.data(), w,
                                                         h, &err)) {
          Core::notifySuccess(
              notification_sink_,
              std::format("Saved minimap snapshot: {}",
                          Utils::fromUtf8Path(target.filename())));
        } else {
          Core::notifyError(notification_sink_, err);
        }
      });
}

} // namespace UI
} // namespace MapEditor
