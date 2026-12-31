#pragma once

#include "Rendering/Core/GpuHandles.h"
#include <SDL3/SDL_gpu.h>
#include <cstdint>

namespace MapEditor::Rendering {

class GpuTexture {
public:
  GpuTexture() noexcept = default;
  ~GpuTexture() = default;

  GpuTexture(const GpuTexture &) = delete;
  GpuTexture &operator=(const GpuTexture &) = delete;
  GpuTexture(GpuTexture &&) noexcept = default;
  GpuTexture &operator=(GpuTexture &&) noexcept = default;

  [[nodiscard]] bool create2D(
      SDL_GPUDevice *device, uint32_t width, uint32_t height,
      SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
      SDL_GPUTextureUsageFlags usage = SDL_GPU_TEXTUREUSAGE_SAMPLER,
      uint32_t mip_levels = 1u);

  [[nodiscard]] bool create2DArray(
      SDL_GPUDevice *device, uint32_t width, uint32_t height, uint32_t layers,
      SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
      SDL_GPUTextureUsageFlags usage = SDL_GPU_TEXTUREUSAGE_SAMPLER,
      uint32_t mip_levels = 1u);

  void reset() noexcept;
  [[nodiscard]] GpuTextureHandle releaseHandle() noexcept;

  [[nodiscard]] SDL_GPUTexture *handle() const noexcept {
    return texture_.get();
  }
  [[nodiscard]] bool isValid() const noexcept { return texture_.isValid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return isValid(); }

  [[nodiscard]] uint32_t width() const noexcept { return width_; }
  [[nodiscard]] uint32_t height() const noexcept { return height_; }
  [[nodiscard]] uint32_t layers() const noexcept { return layers_; }
  [[nodiscard]] uint32_t mipLevels() const noexcept { return mip_levels_; }
  [[nodiscard]] SDL_GPUTextureFormat format() const noexcept { return format_; }
  [[nodiscard]] SDL_GPUTextureType type() const noexcept { return type_; }
  [[nodiscard]] SDL_GPUTextureUsageFlags usage() const noexcept {
    return usage_;
  }

private:
  [[nodiscard]] bool createInternal(SDL_GPUDevice *device,
                                    SDL_GPUTextureType type, uint32_t width,
                                    uint32_t height, uint32_t layers,
                                    SDL_GPUTextureFormat format,
                                    SDL_GPUTextureUsageFlags usage,
                                    uint32_t mip_levels);

  GpuTextureHandle texture_;
  uint32_t width_ = 0;
  uint32_t height_ = 0;
  uint32_t layers_ = 0;
  uint32_t mip_levels_ = 0;
  SDL_GPUTextureFormat format_ = SDL_GPU_TEXTUREFORMAT_INVALID;
  SDL_GPUTextureType type_ = SDL_GPU_TEXTURETYPE_2D;
  SDL_GPUTextureUsageFlags usage_ = 0;
};

} // namespace MapEditor::Rendering
