#include "Application/PlatformManager.h"
#include "Services/StoragePaths.h"
#include <spdlog/spdlog.h>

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

bool PlatformManager::initialize(Services::ConfigService &config) {
  initializePaths();

  if (!window_controller_.initialize(config))
    return false;

  // Pass ImGui ini path to store layout in same folder as config.toml
  if (!imgui_backend_.initialize(window_controller_.getWindow(),
                                 config.getImGuiIniPath().c_str()))
    return false;

  file_dialog_service_.setWindow(&window_controller_.getWindow());

  return true;
}

void PlatformManager::shutdown() {
  if (shutdown_) {
    return;
  }
  shutdown_ = true;

  file_dialog_service_.setWindow(nullptr);
  imgui_backend_.shutdown();
  window_controller_.shutdown();
  if (paths_registered_) {
    Services::StoragePaths::setPlatformPaths(nullptr);
    paths_registered_ = false;
  }
}

bool PlatformManager::update() {
  return window_controller_.update();
}

bool PlatformManager::shouldClose() const {
  return window_controller_.shouldClose();
}

void PlatformManager::saveWindowState(Services::ConfigService &config) const {
  window_controller_.saveState(config);
}

} // namespace MapEditor
