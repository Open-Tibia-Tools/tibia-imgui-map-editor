#pragma once

#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuStagingRing.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <unordered_map>

struct SDL_Window;

namespace MapEditor {
namespace Domain {
class ClientVersion;
struct Position;
} // namespace Domain
namespace Rendering {
class MapRenderer;
class RenderState;
class TeleportPreviewRenderer;
} // namespace Rendering
namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services
} // namespace MapEditor

namespace MapEditor::Rendering {

/**
 * Manages the SDL_GPU device/pipeline/staging lifecycle, MapRenderer,
 * TeleportPreviewRenderer, and per-session RenderStates.
 */
class RenderingManager {
public:
  RenderingManager();
  ~RenderingManager();

  RenderingManager(const RenderingManager &) = delete;
  RenderingManager &operator=(const RenderingManager &) = delete;

  // === SDL_GPU Lifecycle ===
  [[nodiscard]] bool initializeGpu(void *native_window_handle);
  [[nodiscard]] bool initializeGpu(SDL_Window *window);
  [[nodiscard]] bool initializeGpu(SDL_Window *window,
                                   const GpuDevice::Options &opts);
  void shutdownGpu() noexcept;
  [[nodiscard]] bool isGpuInitialized() const noexcept;

  [[nodiscard]] GpuDevice *getGpuDevice() noexcept {
    return gpu_device_.isValid() ? &gpu_device_ : nullptr;
  }
  [[nodiscard]] const GpuDevice *getGpuDevice() const noexcept {
    return gpu_device_.isValid() ? &gpu_device_ : nullptr;
  }
  [[nodiscard]] GpuPipelineCache *getPipelineCache() noexcept {
    return pipeline_cache_.isInitialized() ? &pipeline_cache_ : nullptr;
  }
  [[nodiscard]] const GpuPipelineCache *getPipelineCache() const noexcept {
    return pipeline_cache_.isInitialized() ? &pipeline_cache_ : nullptr;
  }
  [[nodiscard]] GpuStagingRing *getStagingRing() noexcept {
    return staging_ring_.isInitialized() ? &staging_ring_ : nullptr;
  }
  [[nodiscard]] const GpuStagingRing *getStagingRing() const noexcept {
    return staging_ring_.isInitialized() ? &staging_ring_ : nullptr;
  }
  [[nodiscard]] GpuFrameContext *getFrameContext() noexcept {
    return isGpuInitialized() ? &frame_context_ : nullptr;
  }
  [[nodiscard]] const GpuFrameContext *getFrameContext() const noexcept {
    return isGpuInitialized() ? &frame_context_ : nullptr;
  }

  [[nodiscard]] bool beginSwapchainFrame(void *native_window_handle);
  void flushPendingOverlayUploads();
  [[nodiscard]] bool beginSwapchainRenderPass(float clear_r, float clear_g,
                                              float clear_b, float clear_a);
  void endSwapchainRenderPassAndSubmit();

  /**
   * Factory method to create a MapRenderer.
   * Ensures rendering components are created in the rendering layer.
   */
  std::unique_ptr<MapRenderer>
  createRenderer(Services::ClientDataService *client_data,
                 Services::SpriteManager *sprite_manager);

  void setRenderer(std::unique_ptr<MapRenderer> renderer,
                   Services::SpriteManager *sprite_manager = nullptr);

  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *tech_items);
  void setClientVersion(const Domain::ClientVersion *client) noexcept;
  [[nodiscard]] const Domain::ClientVersion *getClientVersion() const noexcept {
    return client_version_;
  }
  void setCurrentHouseId(uint32_t house_id);
  void setShaderDirectory(std::filesystem::path shader_directory);

  MapRenderer *getRenderer() const { return renderer_.get(); }

  [[nodiscard]] TeleportPreviewRenderer *getOrCreateTeleportPreview();

  bool hasRenderer() const { return renderer_ != nullptr; }

  void invalidateCache();
  void release();

  // === Session Render State Management ===
  using SessionID = uint64_t;

  RenderState *createRenderState(SessionID session_id,
                                 Services::ClientDataService *client_data);
  void destroyRenderState(SessionID session_id);
  RenderState *getRenderState(SessionID session_id) const;
  void invalidateTiles(SessionID session_id,
                       std::span<const Domain::Position> positions);

private:
  SDL_Window *claimed_window_ = nullptr;
  SDL_GPUCommandBuffer *active_cmd_ = nullptr;
  SDL_GPURenderPass *active_swapchain_pass_ = nullptr;
  GpuDevice gpu_device_;
  GpuPipelineCache pipeline_cache_;
  GpuStagingRing staging_ring_;
  GpuFrameContext frame_context_;

  // Render states and renderers declared after GPU device/caches so reverse
  // destruction order releases GPU children before device shutdown.
  std::unordered_map<SessionID, std::unique_ptr<RenderState>> session_states_;
  std::unique_ptr<MapRenderer> renderer_;
  std::unique_ptr<TeleportPreviewRenderer> teleport_preview_;

  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  const Domain::ClientVersion *client_version_ = nullptr;
  uint32_t current_house_id_ = 0;
  std::filesystem::path shader_directory_;
};

} // namespace MapEditor::Rendering
