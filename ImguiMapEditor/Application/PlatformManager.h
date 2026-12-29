#pragma once

#include "Controllers/WindowController.h"
#include "Platform/ImGuiBackend.h"
#include "Platform/SdlFileDialogService.h"
#include "Platform/SdlPlatformPaths.h"
#include "Platform/SdlSystemLauncher.h"
#include "Services/ConfigService.h"

namespace MapEditor {

class PlatformManager {
public:
  PlatformManager();
  ~PlatformManager();

  PlatformManager(const PlatformManager &) = delete;
  PlatformManager &operator=(const PlatformManager &) = delete;

  /// Register SDL3 platform paths with StoragePaths (safe before SettingsRegistry::load)
  void initializePaths();

  /// Initialize platform components (Window, ImGui)
  /// Must be called after SettingsRegistry is loaded
  bool initialize(Services::ConfigService &config);

  /// Shutdown platform components
  void shutdown();

  /// Update window state. Returns false if frame should be skipped.
  bool update();

  /// Check if application should close (window close request)
  bool shouldClose() const;

  /// Save window state to config
  void saveWindowState(Services::ConfigService &config) const;

  Platform::SdlWindow &getWindow() { return window_controller_.getWindow(); }
  const Platform::SdlWindow &getWindow() const { return window_controller_.getWindow(); }

  Platform::ImGuiBackend &getImGuiBackend() { return imgui_backend_; }
  const Platform::ImGuiBackend &getImGuiBackend() const { return imgui_backend_; }

  Core::IFileDialogService &getFileDialogService() noexcept {
    return file_dialog_service_;
  }
  Platform::SdlFileDialogService &getSdlFileDialogService() noexcept {
    return file_dialog_service_;
  }
  Core::ISystemLauncher &getSystemLauncher() noexcept {
    return system_launcher_;
  }

private:
  Platform::SdlPlatformPaths platform_paths_;
  Core::WindowController window_controller_;
  Platform::ImGuiBackend imgui_backend_;
  Platform::SdlFileDialogService file_dialog_service_;
  Platform::SdlSystemLauncher system_launcher_;
  bool paths_registered_ = false;
  bool shutdown_ = false;
};

} // namespace MapEditor
