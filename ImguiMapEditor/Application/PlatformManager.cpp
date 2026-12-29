#include "Application/PlatformManager.h"
#include "Rendering/Core/GpuDevice.h"
#include "Services/StoragePaths.h"
#include <filesystem>
#include <system_error>
#include <utility>

namespace MapEditor {

PlatformManager::PlatformManager() = default;

PlatformManager::~PlatformManager() { shutdown(); }

void PlatformManager::initializePaths() {
  if (paths_registered_) {
    return;
  }
  Services::StoragePaths::setPlatformPaths(&platform_paths_);
  paths_registered_ = true;
}

bool PlatformManager::initializeWindow(Services::ConfigService &config) {
  initializePaths();
  if (window_initialized_) {
    return true;
  }

  if (!window_controller_.initialize(config)) {
    return false;
  }

  file_dialog_service_.setWindow(&window_controller_.getWindow());
  window_initialized_ = true;
  return true;
}

bool PlatformManager::initializeImGui(
    Rendering::GpuDevice &gpu_device, Services::ConfigService &config,
    Platform::ImGuiBackendConfig backend_config) {
  if (!window_initialized_) {
    return false;
  }
  if (backend_config.ini_path.empty()) {
    backend_config.ini_path = config.getImGuiIniPath();
  }
  if (backend_config.font_search_dirs.empty()) {
    if (const auto exe_dir = Services::StoragePaths::getExecutableDir();
        !exe_dir.empty()) {
      backend_config.font_search_dirs.push_back(exe_dir / "data" / "fonts");
    }
    std::error_code ec;
    if (const auto cwd = std::filesystem::current_path(ec);
        !ec && !cwd.empty()) {
      backend_config.font_search_dirs.push_back(cwd / "data" / "fonts");
    }
    if (const auto bundled_data = Services::StoragePaths::getBundledDataDir();
        !bundled_data.empty()) {
      backend_config.font_search_dirs.push_back(bundled_data / "fonts");
    }
  }
  return imgui_backend_.initialize(window_controller_.getWindow(), gpu_device,
                                   std::move(backend_config));
}

void PlatformManager::shutdownImGui() { imgui_backend_.shutdown(); }

void PlatformManager::shutdownWindow() {
  if (window_initialized_) {
    file_dialog_service_.setWindow(nullptr);
    window_controller_.shutdown();
    window_initialized_ = false;
  }
  if (paths_registered_) {
    Services::StoragePaths::setPlatformPaths(nullptr);
    paths_registered_ = false;
  }
}

void PlatformManager::shutdown() {
  shutdownImGui();
  shutdownWindow();
}

bool PlatformManager::update() { return window_controller_.update(); }

bool PlatformManager::shouldClose() const {
  return window_controller_.shouldClose();
}

void PlatformManager::saveWindowState(Services::ConfigService &config) const {
  window_controller_.saveState(config);
}

} // namespace MapEditor
