#include "Rendering/Core/GpuTexture.h"

#include <SDL3/SDL_error.h>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Rendering {

bool GpuTexture::create2D(SDL_GPUDevice *device, uint32_t width,
                          uint32_t height, SDL_GPUTextureFormat format,
                          SDL_GPUTextureUsageFlags usage, uint32_t mip_levels) {
  return createInternal(device, SDL_GPU_TEXTURETYPE_2D, width, height, 1u,
                        format, usage, mip_levels);
}

bool GpuTexture::create2DArray(SDL_GPUDevice *device, uint32_t width,
                               uint32_t height, uint32_t layers,
                               SDL_GPUTextureFormat format,
                               SDL_GPUTextureUsageFlags usage,
                               uint32_t mip_levels) {
  return createInternal(device, SDL_GPU_TEXTURETYPE_2D_ARRAY, width, height,
                        layers, format, usage, mip_levels);
}

bool GpuTexture::createInternal(SDL_GPUDevice *device, SDL_GPUTextureType type,
                                uint32_t width, uint32_t height,
                                uint32_t layers, SDL_GPUTextureFormat format,
                                SDL_GPUTextureUsageFlags usage,
                                uint32_t mip_levels) {
  reset();
  if (device == nullptr || width == 0u || height == 0u || layers == 0u ||
      mip_levels == 0u || format == SDL_GPU_TEXTUREFORMAT_INVALID ||
      usage == 0u) {
    return false;
  }

  SDL_GPUTextureCreateInfo info{};
  info.type = type;
  info.format = format;
  info.usage = usage;
  info.width = width;
  info.height = height;
  info.layer_count_or_depth = layers;
  info.num_levels = mip_levels;
  info.sample_count = SDL_GPU_SAMPLECOUNT_1;

  GpuTextureHandle created(device, SDL_CreateGPUTexture(device, &info));
  if (!created) {
    spdlog::error("GpuTexture: SDL_CreateGPUTexture({}x{}x{}) failed: {}",
                  width, height, layers, SDL_GetError());
    return false;
  }

  texture_ = std::move(created);
  width_ = width;
  height_ = height;
  layers_ = layers;
  mip_levels_ = mip_levels;
  format_ = format;
  type_ = type;
  usage_ = usage;
  return true;
}

void GpuTexture::reset() noexcept {
  texture_.reset();
  width_ = 0u;
  height_ = 0u;
  layers_ = 0u;
  mip_levels_ = 0u;
  format_ = SDL_GPU_TEXTUREFORMAT_INVALID;
  type_ = SDL_GPU_TEXTURETYPE_2D;
  usage_ = 0u;
}

GpuTextureHandle GpuTexture::releaseHandle() noexcept {
  GpuTextureHandle out = std::move(texture_);
  width_ = 0u;
  height_ = 0u;
  layers_ = 0u;
  mip_levels_ = 0u;
  format_ = SDL_GPU_TEXTUREFORMAT_INVALID;
  type_ = SDL_GPU_TEXTURETYPE_2D;
  usage_ = 0u;
  return out;
}

} // namespace MapEditor::Rendering
