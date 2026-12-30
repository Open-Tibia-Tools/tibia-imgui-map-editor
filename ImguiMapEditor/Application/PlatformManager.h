#pragma once

#include "Application/AppStateManager.h"
#include "Controllers/WindowController.h"
#include "Platform/ImGuiBackend.h"
#include "Platform/SdlFileDialogService.h"
#include "Platform/SdlPlatformPaths.h"
#include "Platform/SdlSystemLauncher.h"
#include "Services/ConfigService.h"
#include "Services/StoragePaths.h"
#include "UI/Core/ImGuiContextData.h"
#include <cstdint>
#include <filesystem>
#include <string>

namespace MapEditor {

namespace AppLogic {
class EditorSession;
} // namespace AppLogic

namespace Rendering {
class GpuDevice;
}

namespace Services {
struct AppSettings;
}

class PlatformManager {
public:
  static constexpr const char *kBaseWindowTitle = "Tibia Map Editor";
  PlatformManager();
  ~PlatformManager();

  PlatformManager(const PlatformManager &) = delete;
  PlatformManager &operator=(const PlatformManager &) = delete;

  /// Initialize SDL3 window and file dialog service.
  /// Must be called after SettingsRegistry is loaded and before GpuDevice init.
  bool initializeWindow(Services::ConfigService &config);

  /// Initialize ImGui SDL3 + SDL_GPU3 backend after GpuDevice creation,
  /// attaching UI context data, theme, typography, and sampler hooks.
  bool initializeImGui(Rendering::GpuDevice &gpu_device,
                       Services::ConfigService &config,
                       const Services::AppSettings &app_settings);

  /// Apply theme, slot chrome style, and typography base size to active ImGui.
  void applyVisualSettings(const Services::AppSettings &app_settings);

  /// Shutdown ImGui backend (must run BEFORE RenderingManager::shutdownGpu()).
  void shutdownImGui();

  /// Shutdown SDL3 window and platform paths (must run AFTER shutdownGpu()).
  void shutdownWindow();

  /// Shutdown all platform components (ImGui then Window).
  void shutdown();

  /// Update window state. Returns false if frame should be skipped.
  bool update();

  /// Check whether the native OS window is destroyed.
  [[nodiscard]] bool isWindowDestroyed() const noexcept;

  /// Format OS window title for the given app state and active session.
  [[nodiscard]] static std::string
  formatWindowTitle(AppStateManager::State state,
                    const AppLogic::EditorSession *active_session);

  /// Synchronize OS window title with active state/session (zero allocations
  /// on steady-state frames when title inputs have not changed).
  void syncWindowTitle(AppStateManager::State state,
                       const AppLogic::EditorSession *active_session);
  [[nodiscard]] const std::string &lastSyncedWindowTitle() const noexcept {
    return last_window_title_;
  }
  [[nodiscard]] uint64_t windowTitleSyncCount() const noexcept {
    return title_sync_count_;
  }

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
  UI::ImGuiContextData imgui_context_data_;
  bool window_initialized_ = false;

  // Cached inputs for zero-allocation steady-state window title sync
  bool title_synced_ = false;
  AppStateManager::State last_title_state_ = AppStateManager::State::Startup;
  uint64_t last_title_session_id_ = 0u;
  bool last_title_modified_ = false;
  std::filesystem::path last_title_file_path_;
  std::string last_window_title_;
  uint64_t title_sync_count_ = 0u;
};

} // namespace MapEditor
