#include "Rendering/Core/GpuFrameContext.h"

#include "Rendering/Core/GpuStagingRing.h"
#include <SDL3/SDL_error.h>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Rendering {

void GpuFrameContext::beginFrame(SDL_GPUDevice *device,
                                 SDL_GPUCommandBuffer *cmd,
                                 GpuStagingRing *staging_ring,
                                 SDL_GPUTexture *swapchain_texture,
                                 uint32_t swapchain_width,
                                 uint32_t swapchain_height,
                                 SDL_GPUTextureFormat swapchain_format) noexcept {
  device_ = device;
  cmd_ = cmd;
  staging_ring_ = staging_ring;
  swapchain_texture_ = swapchain_texture;
  swapchain_width_ = swapchain_width;
  swapchain_height_ = swapchain_height;
  swapchain_format_ = swapchain_format;
  active_swapchain_pass_ = nullptr;
  pending_overlay_uploads_.clear();
}

void GpuFrameContext::setSwapchainTarget(
    SDL_GPUTexture *swapchain_texture, uint32_t swapchain_width,
    uint32_t swapchain_height, SDL_GPUTextureFormat swapchain_format) noexcept {
  swapchain_texture_ = swapchain_texture;
  swapchain_width_ = swapchain_width;
  swapchain_height_ = swapchain_height;
  swapchain_format_ = swapchain_format;
}

void GpuFrameContext::endFrame() noexcept {
  endSwapchainRenderPass();
  pending_overlay_uploads_.clear();
  device_ = nullptr;
  cmd_ = nullptr;
  swapchain_texture_ = nullptr;
  swapchain_width_ = 0;
  swapchain_height_ = 0;
  swapchain_format_ = SDL_GPU_TEXTUREFORMAT_INVALID;
  staging_ring_ = nullptr;
}

void GpuFrameContext::enqueueOverlayUpload(OverlayUploadFn fn) {
  if (fn) {
    pending_overlay_uploads_.push_back(std::move(fn));
  }
}

bool GpuFrameContext::flushPendingOverlayUploads() {
  if (pending_overlay_uploads_.empty()) {
    return true;
  }
  if (cmd_ == nullptr || staging_ring_ == nullptr) {
    spdlog::error(
        "GpuFrameContext::flushPendingOverlayUploads: invalid frame state");
    pending_overlay_uploads_.clear();
    return false;
  }
  if (active_swapchain_pass_ != nullptr) {
    spdlog::error("GpuFrameContext::flushPendingOverlayUploads: cannot open "
                  "copy pass while render pass is active");
    return false;
  }

  staging_ring_->unmapAll();

  SDL_GPUCopyPass *copy_pass = SDL_BeginGPUCopyPass(cmd_);
  if (copy_pass == nullptr) {
    spdlog::error("GpuFrameContext::flushPendingOverlayUploads: "
                  "SDL_BeginGPUCopyPass failed: {}",
                  SDL_GetError());
    return false;
  }

  auto uploads = std::move(pending_overlay_uploads_);
  pending_overlay_uploads_.clear();
  for (const auto &upload : uploads) {
    if (upload) {
      upload(copy_pass, *staging_ring_);
    }
  }

  SDL_EndGPUCopyPass(copy_pass);
  return true;
}

SDL_GPURenderPass *GpuFrameContext::beginSwapchainRenderPass(
    const SDL_GPUColorTargetInfo &color_target,
    const SDL_GPUDepthStencilTargetInfo *depth_stencil_target) {
  if (cmd_ == nullptr || active_swapchain_pass_ != nullptr) {
    return nullptr;
  }
  active_swapchain_pass_ =
      SDL_BeginGPURenderPass(cmd_, &color_target, 1u, depth_stencil_target);
  return active_swapchain_pass_;
}

void GpuFrameContext::endSwapchainRenderPass() noexcept {
  if (active_swapchain_pass_ != nullptr) {
    SDL_EndGPURenderPass(active_swapchain_pass_);
    active_swapchain_pass_ = nullptr;
  }
}

} // namespace MapEditor::Rendering
