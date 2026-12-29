#pragma once

#include "Controllers/WindowController.h"
#include "Platform/ImGuiBackend.h"
#include "Platform/SdlFileDialogService.h"
#include "Platform/SdlPlatformPaths.h"
#include "Platform/SdlSystemLauncher.h"
#include "Services/ConfigService.h"
#include "Services/StoragePaths.h"

namespace MapEditor {

namespace Rendering {
class GpuDevice;
}

class PlatformManager {
public:
  PlatformManager();
  ~PlatformManager();

  PlatformManager(const PlatformManager &) = delete;
  PlatformManager &operator=(const PlatformManager &) = delete;

  /// Initialize SDL3 window and file dialog service.
  /// Must be called after SettingsRegistry is loaded and before GpuDevice init.
  bool initializeWindow(Services::ConfigService &config);

  /// Initialize ImGui SDL3 + SDL_GPU3 backend after GpuDevice creation.
  bool initializeImGui(Rendering::GpuDevice &gpu_device,
                       Services::ConfigService &config,
                       Platform::ImGuiBackendConfig backend_config = {});

  /// Shutdown ImGui backend (must run BEFORE RenderingManager::shutdownGpu()).
  void shutdownImGui();

  /// Shutdown SDL3 window and platform paths (must run AFTER shutdownGpu()).
  void shutdownWindow();

  /// Shutdown all platform components (ImGui then Window).
  void shutdown();

  /// Update window state. Returns false if frame should be skipped.
  bool update();

  /// Check if application should close (window close request)
  bool shouldClose() const;

  /// Save window state to config
  void saveWindowState(Services::ConfigService &config) const;

  Platform::SdlWindow &getWindow() { return window_controller_.getWindow(); }
  const Platform::SdlWindow &getWindow() const {
    return window_controller_.getWindow();
  }

  Platform::ImGuiBackend &getImGuiBackend() { return imgui_backend_; }
  const Platform::ImGuiBackend &getImGuiBackend() const {
    return imgui_backend_;
  }

  Core::IFileDialogService &getFileDialogService() noexcept {
    return file_dialog_service_;
  }
  Core::ISystemLauncher &getSystemLauncher() noexcept {
    return system_launcher_;
  }
  const Core::IPlatformPaths &getPlatformPaths() const noexcept {
    return platform_paths_;
  }
  Services::StoragePaths getStoragePaths() const noexcept {
    return Services::StoragePaths(&platform_paths_);
  }

private:
  Platform::SdlPlatformPaths platform_paths_;
  Core::WindowController window_controller_;
  Platform::ImGuiBackend imgui_backend_;
  Platform::SdlFileDialogService file_dialog_service_;
  Platform::SdlSystemLauncher system_launcher_;
  bool window_initialized_ = false;
};

} // namespace MapEditor
