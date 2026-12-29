#include "Application/PlatformManager.h"
#include "Rendering/Core/GpuDevice.h"
#include "Services/StoragePaths.h"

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

bool PlatformManager::initializeImGui(Rendering::GpuDevice &gpu_device,
                                      Services::ConfigService &config) {
  if (!window_initialized_) {
    return false;
  }
  return imgui_backend_.initialize(window_controller_.getWindow(), gpu_device,
                                   config.getImGuiIniPath().c_str());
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
