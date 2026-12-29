#pragma once

#include <SDL3/SDL_gpu.h>
#include <utility>

namespace MapEditor::Rendering {

template <typename T, void (*ReleaseFn)(SDL_GPUDevice *, T *)>
class GpuResourceHandle {
public:
  GpuResourceHandle() noexcept = default;
  GpuResourceHandle(SDL_GPUDevice *device, T *handle) noexcept
      : device_(device), handle_(handle) {}

  ~GpuResourceHandle() { reset(); }

  GpuResourceHandle(const GpuResourceHandle &) = delete;
  GpuResourceHandle &operator=(const GpuResourceHandle &) = delete;

  GpuResourceHandle(GpuResourceHandle &&other) noexcept
      : device_(std::exchange(other.device_, nullptr)),
        handle_(std::exchange(other.handle_, nullptr)) {}

  GpuResourceHandle &operator=(GpuResourceHandle &&other) noexcept {
    if (this != &other) {
      reset();
      device_ = std::exchange(other.device_, nullptr);
      handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
  }

  void reset(SDL_GPUDevice *device = nullptr, T *handle = nullptr) noexcept {
    if (handle_ != nullptr && device_ != nullptr) {
      ReleaseFn(device_, handle_);
    }
    device_ = device;
    handle_ = handle;
  }

  [[nodiscard]] T *release() noexcept {
    device_ = nullptr;
    return std::exchange(handle_, nullptr);
  }

  [[nodiscard]] T *get() const noexcept { return handle_; }
  [[nodiscard]] SDL_GPUDevice *device() const noexcept { return device_; }
  [[nodiscard]] bool isValid() const noexcept {
    return device_ != nullptr && handle_ != nullptr;
  }
  [[nodiscard]] explicit operator bool() const noexcept { return isValid(); }

  void swap(GpuResourceHandle &other) noexcept {
    std::swap(device_, other.device_);
    std::swap(handle_, other.handle_);
  }

private:
  SDL_GPUDevice *device_ = nullptr;
  T *handle_ = nullptr;
};

using GpuBuffer = GpuResourceHandle<SDL_GPUBuffer, SDL_ReleaseGPUBuffer>;
using GpuTextureHandle =
    GpuResourceHandle<SDL_GPUTexture, SDL_ReleaseGPUTexture>;
using GpuTransferBuffer =
    GpuResourceHandle<SDL_GPUTransferBuffer, SDL_ReleaseGPUTransferBuffer>;
using GpuShader = GpuResourceHandle<SDL_GPUShader, SDL_ReleaseGPUShader>;
using GpuGraphicsPipeline =
    GpuResourceHandle<SDL_GPUGraphicsPipeline, SDL_ReleaseGPUGraphicsPipeline>;
using GpuComputePipeline =
    GpuResourceHandle<SDL_GPUComputePipeline, SDL_ReleaseGPUComputePipeline>;
using GpuSampler = GpuResourceHandle<SDL_GPUSampler, SDL_ReleaseGPUSampler>;
using GpuFence = GpuResourceHandle<SDL_GPUFence, SDL_ReleaseGPUFence>;

} // namespace MapEditor::Rendering
