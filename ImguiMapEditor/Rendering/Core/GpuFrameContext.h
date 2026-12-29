#pragma once

#include <SDL3/SDL_gpu.h>
#include <cstdint>
#include <functional>
#include <vector>

namespace MapEditor::Rendering {

class GpuStagingRing;

class GpuFrameContext {
public:
  using OverlayUploadFn =
      std::function<void(SDL_GPUCopyPass *, GpuStagingRing &)>;

  GpuFrameContext() noexcept = default;
  ~GpuFrameContext() = default;

  GpuFrameContext(const GpuFrameContext &) = delete;
  GpuFrameContext &operator=(const GpuFrameContext &) = delete;
  GpuFrameContext(GpuFrameContext &&) noexcept = default;
  GpuFrameContext &operator=(GpuFrameContext &&) noexcept = default;

  void beginFrame(SDL_GPUDevice *device, SDL_GPUCommandBuffer *cmd,
                  GpuStagingRing *staging_ring,
                  SDL_GPUTexture *swapchain_texture = nullptr,
                  uint32_t swapchain_width = 0, uint32_t swapchain_height = 0,
                  SDL_GPUTextureFormat swapchain_format =
                      SDL_GPU_TEXTUREFORMAT_INVALID) noexcept;

  void setSwapchainTarget(SDL_GPUTexture *swapchain_texture,
                          uint32_t swapchain_width, uint32_t swapchain_height,
                          SDL_GPUTextureFormat swapchain_format) noexcept;

  void endFrame() noexcept;

  void enqueueOverlayUpload(OverlayUploadFn fn);
  bool flushPendingOverlayUploads();

  [[nodiscard]] SDL_GPURenderPass *beginSwapchainRenderPass(
      const SDL_GPUColorTargetInfo &color_target,
      const SDL_GPUDepthStencilTargetInfo *depth_stencil_target = nullptr);
  void endSwapchainRenderPass() noexcept;

  void setActiveSwapchainRenderPass(SDL_GPURenderPass *pass) noexcept {
    active_swapchain_pass_ = pass;
  }

  [[nodiscard]] SDL_GPUDevice *device() const noexcept { return device_; }
  [[nodiscard]] SDL_GPUCommandBuffer *commandBuffer() const noexcept {
    return cmd_;
  }
  [[nodiscard]] SDL_GPUTexture *swapchainTexture() const noexcept {
    return swapchain_texture_;
  }
  [[nodiscard]] uint32_t swapchainWidth() const noexcept {
    return swapchain_width_;
  }
  [[nodiscard]] uint32_t swapchainHeight() const noexcept {
    return swapchain_height_;
  }
  [[nodiscard]] SDL_GPUTextureFormat swapchainFormat() const noexcept {
    return swapchain_format_;
  }
  [[nodiscard]] GpuStagingRing *stagingRing() const noexcept {
    return staging_ring_;
  }
  [[nodiscard]] SDL_GPURenderPass *activeSwapchainRenderPass() const noexcept {
    return active_swapchain_pass_;
  }
  [[nodiscard]] size_t pendingOverlayUploadCount() const noexcept {
    return pending_overlay_uploads_.size();
  }

private:
  SDL_GPUDevice *device_ = nullptr;
  SDL_GPUCommandBuffer *cmd_ = nullptr;
  SDL_GPUTexture *swapchain_texture_ = nullptr;
  uint32_t swapchain_width_ = 0;
  uint32_t swapchain_height_ = 0;
  SDL_GPUTextureFormat swapchain_format_ = SDL_GPU_TEXTUREFORMAT_INVALID;
  GpuStagingRing *staging_ring_ = nullptr;
  SDL_GPURenderPass *active_swapchain_pass_ = nullptr;
  std::vector<OverlayUploadFn> pending_overlay_uploads_;
};

} // namespace MapEditor::Rendering
