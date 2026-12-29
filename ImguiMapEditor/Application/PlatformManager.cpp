#include "Application/PlatformManager.h"
#include "Services/StoragePaths.h"
#include <nfd.hpp>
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

  if (NFD::Init() != NFD_OKAY) {
    spdlog::error("Failed to initialize Native File Dialog.");
    return false;
  }
  nfd_initialized_ = true;

  return true;
}

void PlatformManager::shutdown() {
  if (shutdown_) {
    return;
  }
  shutdown_ = true;

  if (nfd_initialized_) {
    NFD::Quit();
    nfd_initialized_ = false;
  }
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
