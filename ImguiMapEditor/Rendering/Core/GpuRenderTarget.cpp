#include "Rendering/Core/GpuRenderTarget.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_properties.h>
#include <glm/gtc/matrix_transform.hpp>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {

void GpuRenderTarget::setDevice(SDL_GPUDevice *device) noexcept {
  if (device_ != device) {
    reset();
    device_ = device;
  }
}

void GpuRenderTarget::setClearColorHint(float r, float g, float b,
                                        float a) noexcept {
  clear_color_hint_ = SDL_FColor{r, g, b, a};
}

void GpuRenderTarget::reset() noexcept {
  texture_.reset();
  phys_w_ = 0;
  phys_h_ = 0;
  logical_w_ = 0.0f;
  logical_h_ = 0.0f;
  projection_ = glm::mat4(1.0f);
}

bool GpuRenderTarget::resize(int width, int height) {
  return resize(width, height, static_cast<float>(width),
                static_cast<float>(height));
}

bool GpuRenderTarget::resize(int phys_width, int phys_height,
                             float logical_width, float logical_height) {
  if (device_ == nullptr || phys_width <= 0 || phys_height <= 0 ||
      logical_width <= 0.0f || logical_height <= 0.0f) {
    return false;
  }

  if (phys_width == phys_w_ && phys_height == phys_h_ &&
      logical_width == logical_w_ && logical_height == logical_h_ &&
      texture_.isValid()) {
    return true;
  }

  if (phys_width != phys_w_ || phys_height != phys_h_ || !texture_.isValid()) {
    const SDL_PropertiesID props = SDL_CreateProperties();
    if (props != 0) {
      SDL_SetFloatProperty(props,
                           SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_R_FLOAT,
                           clear_color_hint_.r);
      SDL_SetFloatProperty(props,
                           SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_G_FLOAT,
                           clear_color_hint_.g);
      SDL_SetFloatProperty(props,
                           SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_B_FLOAT,
                           clear_color_hint_.b);
      SDL_SetFloatProperty(props,
                           SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_A_FLOAT,
                           clear_color_hint_.a);
    }

    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = FORMAT;
    info.usage =
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width = static_cast<Uint32>(phys_width);
    info.height = static_cast<Uint32>(phys_height);
    info.layer_count_or_depth = 1u;
    info.num_levels = 1u;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    info.props = props;

    GpuTextureHandle created(device_, SDL_CreateGPUTexture(device_, &info));
    if (props != 0) {
      SDL_DestroyProperties(props);
    }
    if (!created) {
      spdlog::error("GpuRenderTarget::resize({}x{}): SDL_CreateGPUTexture "
                    "failed: {}",
                    phys_width, phys_height, SDL_GetError());
      return false;
    }
    texture_ = std::move(created);
  }

  phys_w_ = phys_width;
  phys_h_ = phys_height;
  logical_w_ = logical_width;
  logical_h_ = logical_height;
  projection_ =
      glm::ortho(0.0f, logical_w_, logical_h_, 0.0f, -1.0f, 1.0f);
  view_ = glm::mat4(1.0f);
  return true;
}

bool GpuRenderTarget::resize(SDL_GPUDevice *device, int width, int height) {
  setDevice(device);
  return resize(width, height);
}

bool GpuRenderTarget::resize(SDL_GPUDevice *device, int phys_width,
                             int phys_height, float logical_width,
                             float logical_height) {
  setDevice(device);
  return resize(phys_width, phys_height, logical_width, logical_height);
}

SDL_GPUColorTargetInfo
GpuRenderTarget::makeClearColorTargetInfo(float r, float g, float b, float a,
                                          bool cycle) const noexcept {
  SDL_GPUColorTargetInfo info{};
  info.texture = texture_.get();
  info.mip_level = 0u;
  info.layer_or_depth_plane = 0u;
  info.clear_color = SDL_FColor{r, g, b, a};
  info.load_op = SDL_GPU_LOADOP_CLEAR;
  info.store_op = SDL_GPU_STOREOP_STORE;
  info.cycle = cycle;
  return info;
}

SDL_GPUColorTargetInfo
GpuRenderTarget::makeLoadColorTargetInfo() const noexcept {
  SDL_GPUColorTargetInfo info{};
  info.texture = texture_.get();
  info.mip_level = 0u;
  info.layer_or_depth_plane = 0u;
  info.load_op = SDL_GPU_LOADOP_LOAD;
  info.store_op = SDL_GPU_STOREOP_STORE;
  info.cycle = false;
  return info;
}

} // namespace MapEditor::Rendering
