#include "Rendering/Frame/RenderingManager.h"

#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Passes/TeleportPreviewRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_video.h>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Rendering {

RenderingManager::RenderingManager() = default;

RenderingManager::~RenderingManager() { shutdownGpu(); }

bool RenderingManager::initializeGpu(SDL_Window *window) {
  return initializeGpu(window, GpuDevice::Options{});
}

bool RenderingManager::initializeGpu(SDL_Window *window,
                                     const GpuDevice::Options &opts) {
  if (isGpuInitialized()) {
    shutdownGpu();
  }

  if (!gpu_device_.initialize(opts)) {
    spdlog::error("RenderingManager::initializeGpu: GpuDevice init failed");
    return false;
  }

  if (window != nullptr) {
    if (!SDL_ClaimWindowForGPUDevice(gpu_device_.handle(), window)) {
      spdlog::error("RenderingManager::initializeGpu: "
                    "SDL_ClaimWindowForGPUDevice failed: {}",
                    SDL_GetError());
      shutdownGpu();
      return false;
    }
    claimed_window_ = window;
  }

  if (!pipeline_cache_.initialize(gpu_device_.handle(), shader_directory_)) {
    spdlog::error("RenderingManager::initializeGpu: GpuPipelineCache init "
                  "failed");
    shutdownGpu();
    return false;
  }

  if (!staging_ring_.initialize(gpu_device_.handle())) {
    spdlog::error("RenderingManager::initializeGpu: GpuStagingRing init "
                  "failed");
    shutdownGpu();
    return false;
  }

  for (auto &[id, state] : session_states_) {
    if (state) {
      (void)state->ensureGpuInitialized(gpu_device_, pipeline_cache_);
    }
  }

  spdlog::info("RenderingManager: SDL_GPU initialized (driver='{}')",
               gpu_device_.getDriverName());
  return true;
}

void RenderingManager::shutdownGpu() noexcept {
  if (gpu_device_.isValid()) {
    (void)gpu_device_.waitForIdle();
  }
  if (teleport_preview_) {
    teleport_preview_->releaseGpuResources();
    teleport_preview_.reset();
  }
  if (renderer_) {
    renderer_->releaseGpuResources();
    renderer_.reset();
  }
  for (auto &[id, state] : session_states_) {
    if (state) {
      state->releaseGpuResources();
    }
  }
  frame_context_.endFrame();
  staging_ring_.shutdown();
  pipeline_cache_.shutdown();
  if (claimed_window_ != nullptr && gpu_device_.isValid()) {
    SDL_ReleaseWindowFromGPUDevice(gpu_device_.handle(), claimed_window_);
  }
  claimed_window_ = nullptr;
  gpu_device_.shutdown();
}

bool RenderingManager::isGpuInitialized() const noexcept {
  return gpu_device_.isValid() && pipeline_cache_.isInitialized() &&
         staging_ring_.isInitialized();
}

std::unique_ptr<MapRenderer>
RenderingManager::createRenderer(Services::ClientDataService *client_data,
                                 Services::SpriteManager *sprite_manager) {
  spdlog::info("[RenderingManager] createRenderer() FACTORY called:");
  spdlog::info("  - client_data: {}", client_data ? "valid" : "null");
  spdlog::info("  - sprite_manager: {}", sprite_manager ? "valid" : "null");

  auto renderer = std::make_unique<MapRenderer>(client_data, sprite_manager);
  if (!shader_directory_.empty()) {
    renderer->setShaderDirectory(shader_directory_);
  }
  renderer->setTechnicalItemRegistry(technical_items_);
  renderer->setClientVersion(client_version_);
  renderer->setCurrentHouseId(current_house_id_);
  if (isGpuInitialized()) {
    if (sprite_manager != nullptr) {
      sprite_manager->setGpuDevice(&gpu_device_);
    }
    (void)renderer->initialize(gpu_device_, pipeline_cache_, staging_ring_);
  } else {
    (void)renderer->initialize();
  }
  return renderer;
}

void RenderingManager::setRenderer(std::unique_ptr<MapRenderer> renderer,
                                   Services::SpriteManager * /*sprite_manager*/) {
  if (teleport_preview_) {
    teleport_preview_->releaseGpuResources();
    teleport_preview_.reset();
  }
  renderer_ = std::move(renderer);
  if (renderer_) {
    renderer_->setTechnicalItemRegistry(technical_items_);
    renderer_->setClientVersion(client_version_);
    renderer_->setCurrentHouseId(current_house_id_);
  }
  spdlog::info("RenderingManager: Renderer set ({})",
               renderer_ ? "valid" : "null");
}

void RenderingManager::setTechnicalItemRegistry(
    const Services::TechnicalItemRegistry *tech_items) {
  technical_items_ = tech_items;
  if (renderer_) {
    renderer_->setTechnicalItemRegistry(tech_items);
  }
}

void RenderingManager::setClientVersion(
    const Domain::ClientVersion *client) noexcept {
  client_version_ = client;
  if (renderer_) {
    renderer_->setClientVersion(client);
  }
}

void RenderingManager::setCurrentHouseId(uint32_t house_id) {
  current_house_id_ = house_id;
  if (renderer_) {
    renderer_->setCurrentHouseId(house_id);
  }
}

void RenderingManager::setShaderDirectory(
    std::filesystem::path shader_directory) {
  shader_directory_ = std::move(shader_directory);
  if (renderer_) {
    renderer_->setShaderDirectory(shader_directory_);
  }
}

TeleportPreviewRenderer *RenderingManager::getOrCreateTeleportPreview() {
  if (teleport_preview_) {
    return teleport_preview_.get();
  }
  if (!isGpuInitialized() || !renderer_ || !renderer_->getSpriteBatch() ||
      !renderer_->getSpriteManager()) {
    return nullptr;
  }
  teleport_preview_ = std::make_unique<TeleportPreviewRenderer>(
      gpu_device_, pipeline_cache_, staging_ring_,
      *renderer_->getSpriteBatch(), *renderer_->getSpriteManager(),
      renderer_->getClientData());
  return teleport_preview_.get();
}

void RenderingManager::invalidateCache() {
  if (teleport_preview_) {
    teleport_preview_->invalidate();
  }
  for (auto &[id, state] : session_states_) {
    if (state) {
      state->invalidateAll();
    }
  }
  spdlog::debug("RenderingManager: All caches invalidated");
}

void RenderingManager::release() {
  if (teleport_preview_) {
    teleport_preview_->releaseGpuResources();
    teleport_preview_.reset();
  }
  if (renderer_) {
    spdlog::info("RenderingManager: Releasing renderer");
    renderer_->releaseGpuResources();
    renderer_.reset();
  }
  client_version_ = nullptr;
  session_states_.clear();
}

RenderState *
RenderingManager::createRenderState(SessionID session_id,
                                    Services::ClientDataService *client_data) {
  spdlog::info("RenderingManager: Creating RenderState for session {}",
               session_id);
  auto state = std::make_unique<RenderState>(client_data, shader_directory_);
  if (isGpuInitialized()) {
    (void)state->ensureGpuInitialized(gpu_device_, pipeline_cache_);
  }
  auto *ptr = state.get();
  session_states_[session_id] = std::move(state);
  return ptr;
}

void RenderingManager::destroyRenderState(SessionID session_id) {
  spdlog::info("RenderingManager: Destroying RenderState for session {}",
               session_id);
  if (teleport_preview_) {
    teleport_preview_->invalidateForSession(session_id);
  }
  session_states_.erase(session_id);
}

RenderState *RenderingManager::getRenderState(SessionID session_id) const {
  auto it = session_states_.find(session_id);
  if (it != session_states_.end()) {
    return it->second.get();
  }
  return nullptr;
}

void RenderingManager::invalidateTiles(
    SessionID session_id, std::span<const Domain::Position> positions) {
  if (auto *state = getRenderState(session_id)) {
    state->invalidateTiles(positions);
  }
}

} // namespace MapEditor::Rendering
