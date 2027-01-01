#include "Rendering/Core/GpuDevice.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_properties.h>
#include <cstring>
#include <new>
#include <spdlog/spdlog.h>
#include <utility>

#include "Rendering/Core/SpriteUploadStager.h"

namespace MapEditor::Rendering {

GpuDevice::GpuDevice() noexcept = default;
GpuDevice::~GpuDevice() { shutdown(); }

GpuDevice::GpuDevice(GpuDevice &&other) noexcept
    : device_(std::exchange(other.device_, nullptr)),
      nearest_clamp_(std::move(other.nearest_clamp_)),
      linear_clamp_(std::move(other.linear_clamp_)),
      atlas_mip_clamp_(std::move(other.atlas_mip_clamp_)),
      deferred_textures_(std::move(other.deferred_textures_)),
      frame_texture_stager_(std::move(other.frame_texture_stager_)),
      frame_texture_uploads_open_(
          std::exchange(other.frame_texture_uploads_open_, false)),
      frame_epoch_(std::exchange(other.frame_epoch_, 0u)) {}

GpuDevice &GpuDevice::operator=(GpuDevice &&other) noexcept {
  if (this != &other) {
    shutdown();
    device_ = std::exchange(other.device_, nullptr);
    nearest_clamp_ = std::move(other.nearest_clamp_);
    linear_clamp_ = std::move(other.linear_clamp_);
    atlas_mip_clamp_ = std::move(other.atlas_mip_clamp_);
    deferred_textures_ = std::move(other.deferred_textures_);
    frame_texture_stager_ = std::move(other.frame_texture_stager_);
    frame_texture_uploads_open_ =
        std::exchange(other.frame_texture_uploads_open_, false);
    frame_epoch_ = std::exchange(other.frame_epoch_, 0u);
  }
  return *this;
}

bool GpuDevice::initialize() { return initialize(Options{}); }

bool GpuDevice::initialize(const Options &options) {
  if (device_ != nullptr) {
    shutdown();
  }

  const SDL_PropertiesID props = SDL_CreateProperties();
  if (props == 0) {
    spdlog::error("GpuDevice: SDL_CreateProperties failed: {}", SDL_GetError());
    return false;
  }

  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN,
                         true);
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXIL_BOOLEAN,
                         true);
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN,
                         true);
  SDL_SetBooleanProperty(
      props, SDL_PROP_GPU_DEVICE_CREATE_D3D12_ALLOW_FEWER_RESOURCE_SLOTS_BOOLEAN,
      true);
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN,
                         options.debug_mode);
  if (!options.driver_name.empty()) {
    SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING,
                          options.driver_name.c_str());
  }

  device_ = SDL_CreateGPUDeviceWithProperties(props);
  SDL_DestroyProperties(props);

  if (device_ == nullptr) {
    spdlog::error("GpuDevice: SDL_CreateGPUDeviceWithProperties failed: {}",
                  SDL_GetError());
    return false;
  }

  if (!createSharedSamplers()) {
    shutdown();
    return false;
  }

  for (auto &slot : deferred_textures_) {
    slot.reserve(64u);
  }

  spdlog::info("GpuDevice initialized: driver='{}', shader_formats=0x{:x}, "
               "debug_mode={}",
               getDriverName(), static_cast<uint32_t>(getShaderFormats()),
               options.debug_mode);
  return true;
}

bool GpuDevice::createSharedSamplers() {
  SDL_GPUSamplerCreateInfo nearest_info{};
  nearest_info.min_filter = SDL_GPU_FILTER_NEAREST;
  nearest_info.mag_filter = SDL_GPU_FILTER_NEAREST;
  nearest_info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
  nearest_info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
  nearest_info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
  nearest_info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
  nearest_info.compare_op = SDL_GPU_COMPAREOP_NEVER;
  nearest_info.min_lod = 0.0f;
  nearest_info.max_lod = 16.0f;

  nearest_clamp_.reset(device_, SDL_CreateGPUSampler(device_, &nearest_info));
  if (!nearest_clamp_) {
    spdlog::error("GpuDevice: failed to create nearestClamp sampler: {}",
                  SDL_GetError());
    return false;
  }

  SDL_GPUSamplerCreateInfo linear_info = nearest_info;
  linear_info.min_filter = SDL_GPU_FILTER_LINEAR;
  linear_info.mag_filter = SDL_GPU_FILTER_LINEAR;
  linear_info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;

  linear_clamp_.reset(device_, SDL_CreateGPUSampler(device_, &linear_info));
  if (!linear_clamp_) {
    spdlog::error("GpuDevice: failed to create linearClamp sampler: {}",
                  SDL_GetError());
    return false;
  }

  SDL_GPUSamplerCreateInfo atlas_mip_info = nearest_info;
  atlas_mip_info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
  atlas_mip_info.min_lod = 0.0f;
  atlas_mip_info.max_lod = 5.0f;

  atlas_mip_clamp_.reset(device_,
                         SDL_CreateGPUSampler(device_, &atlas_mip_info));
  if (!atlas_mip_clamp_) {
    spdlog::error("GpuDevice: failed to create atlasMipClamp sampler: {}",
                  SDL_GetError());
    return false;
  }

  return true;
}

void GpuDevice::shutdown() noexcept {
  frame_texture_uploads_open_ = false;
  if (device_ == nullptr) {
    if (frame_texture_stager_) {
      frame_texture_stager_->shutdown();
      frame_texture_stager_.reset();
    }
    flushDeferredReleases();
    return;
  }

  SDL_WaitForGPUIdle(device_);
  if (frame_texture_stager_) {
    frame_texture_stager_->shutdown();
    frame_texture_stager_.reset();
  }
  flushDeferredReleases();
  atlas_mip_clamp_.reset();
  nearest_clamp_.reset();
  linear_clamp_.reset();
  SDL_DestroyGPUDevice(device_);
  device_ = nullptr;
}

void GpuDevice::deferReleaseTexture(GpuTextureHandle &&texture) noexcept {
  if (!texture.isValid()) {
    return;
  }
  if (device_ == nullptr || texture.device() != device_) {
    texture.reset();
    return;
  }
  try {
    deferred_textures_[frame_epoch_ % kDeferredRingSlots].push_back(
        std::move(texture));
  } catch (const std::bad_alloc &) {
    texture.reset();
  }
}

void GpuDevice::advanceFrameAndCollectDeferred() noexcept {
  ++frame_epoch_;
  deferred_textures_[frame_epoch_ % kDeferredRingSlots].clear();
}

void GpuDevice::flushDeferredReleases() noexcept {
  for (auto &slot : deferred_textures_) {
    slot.clear();
  }
}

size_t GpuDevice::pendingDeferredTextureCount() const noexcept {
  size_t total = 0u;
  for (const auto &slot : deferred_textures_) {
    total += slot.size();
  }
  return total;
}

bool GpuDevice::beginFrameTextureUploads() {
  if (device_ == nullptr) {
    frame_texture_uploads_open_ = false;
    return false;
  }
  if (!frame_texture_stager_) {
    try {
      frame_texture_stager_ = std::make_unique<SpriteUploadStager>();
    } catch (const std::bad_alloc &) {
      spdlog::error("GpuDevice::beginFrameTextureUploads: allocation failed");
      frame_texture_uploads_open_ = false;
      return false;
    }
    if (!frame_texture_stager_->initialize(
            device_, SpriteUploadStager::DEFAULT_CHUNK_SIZE)) {
      frame_texture_stager_.reset();
      frame_texture_uploads_open_ = false;
      return false;
    }
  }
  if (!frame_texture_stager_->beginBatch(true)) {
    frame_texture_uploads_open_ = false;
    return false;
  }
  frame_texture_uploads_open_ = true;
  return true;
}

bool GpuDevice::hasPendingFrameTextureUploads() const noexcept {
  return frame_texture_stager_ && frame_texture_stager_->pendingCount() > 0u;
}

void GpuDevice::flushFrameTextureUploads(SDL_GPUCopyPass *copy_pass) {
  if (frame_texture_stager_) {
    frame_texture_stager_->flush(copy_pass);
  }
  frame_texture_uploads_open_ = false;
}

void GpuDevice::endFrameTextureUploads() noexcept {
  frame_texture_uploads_open_ = false;
  if (frame_texture_stager_) {
    frame_texture_stager_->reset();
  }
}

bool GpuDevice::uploadOrStageTexture(SDL_GPUTexture *texture, const void *data,
                                     uint32_t width, uint32_t height,
                                     uint32_t bytes_per_pixel, uint32_t layer,
                                     uint32_t mip_level, uint32_t x,
                                     uint32_t y) {
  if (frame_texture_uploads_open_ && frame_texture_stager_) {
    if (device_ == nullptr || texture == nullptr || data == nullptr ||
        width == 0u || height == 0u || bytes_per_pixel == 0u) {
      return false;
    }
    return frame_texture_stager_->stageRegion(
        texture, x, y, width, height, data, bytes_per_pixel, layer, mip_level);
  }
  return uploadTextureImmediate(texture, data, width, height, bytes_per_pixel,
                                layer, mip_level, x, y);
}

std::string_view GpuDevice::getDriverName() const noexcept {
  if (device_ == nullptr) {
    return {};
  }
  const char *name = SDL_GetGPUDeviceDriver(device_);
  return name != nullptr ? std::string_view(name) : std::string_view{};
}

SDL_GPUShaderFormat GpuDevice::getShaderFormats() const noexcept {
  if (device_ == nullptr) {
    return SDL_GPU_SHADERFORMAT_INVALID;
  }
  return SDL_GetGPUShaderFormats(device_);
}

bool GpuDevice::waitForIdle() const noexcept {
  if (device_ == nullptr) {
    return false;
  }
  return SDL_WaitForGPUIdle(device_);
}

bool GpuDevice::uploadBufferImmediate(SDL_GPUBuffer *buffer, const void *data,
                                      uint32_t size_bytes,
                                      uint32_t dst_offset) const {
  if (device_ == nullptr || buffer == nullptr || data == nullptr ||
      size_bytes == 0) {
    return false;
  }

  SDL_GPUTransferBufferCreateInfo tb_info{};
  tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  tb_info.size = size_bytes;
  GpuTransferBuffer staging(device_,
                            SDL_CreateGPUTransferBuffer(device_, &tb_info));
  if (!staging) {
    spdlog::error("GpuDevice::uploadBufferImmediate: transfer buffer failed: {}",
                  SDL_GetError());
    return false;
  }

  void *mapped = SDL_MapGPUTransferBuffer(device_, staging.get(), false);
  if (mapped == nullptr) {
    spdlog::error("GpuDevice::uploadBufferImmediate: map failed: {}",
                  SDL_GetError());
    return false;
  }
  std::memcpy(mapped, data, size_bytes);
  SDL_UnmapGPUTransferBuffer(device_, staging.get());

  SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device_);
  if (cmd == nullptr) {
    spdlog::error("GpuDevice::uploadBufferImmediate: cmd buffer failed: {}",
                  SDL_GetError());
    return false;
  }

  SDL_GPUCopyPass *copy_pass = SDL_BeginGPUCopyPass(cmd);
  if (copy_pass == nullptr) {
    SDL_CancelGPUCommandBuffer(cmd);
    return false;
  }

  SDL_GPUTransferBufferLocation src{};
  src.transfer_buffer = staging.get();
  src.offset = 0;

  SDL_GPUBufferRegion dst{};
  dst.buffer = buffer;
  dst.offset = dst_offset;
  dst.size = size_bytes;

  SDL_UploadToGPUBuffer(copy_pass, &src, &dst, false);
  SDL_EndGPUCopyPass(copy_pass);

  return SDL_SubmitGPUCommandBuffer(cmd);
}

bool GpuDevice::uploadTextureImmediate(SDL_GPUTexture *texture,
                                       const void *data, uint32_t width,
                                       uint32_t height,
                                       uint32_t bytes_per_pixel, uint32_t layer,
                                       uint32_t mip_level, uint32_t x,
                                       uint32_t y) const {
  if (texture == nullptr || data == nullptr || width == 0 || height == 0 ||
      bytes_per_pixel == 0) {
    return false;
  }

  const uint64_t total_bytes =
      static_cast<uint64_t>(width) * height * bytes_per_pixel;
  if (total_bytes == 0 || total_bytes > UINT32_MAX) {
    return false;
  }

  SDL_GPUTextureRegion region{};
  region.texture = texture;
  region.mip_level = mip_level;
  region.layer = layer;
  region.x = x;
  region.y = y;
  region.z = 0;
  region.w = width;
  region.h = height;
  region.d = 1;

  return uploadTextureImmediate(region, data, static_cast<uint32_t>(total_bytes),
                                width, height);
}

bool GpuDevice::uploadTextureImmediate(const SDL_GPUTextureRegion &region,
                                       const void *data, uint32_t size_bytes,
                                       uint32_t pixels_per_row,
                                       uint32_t rows_per_layer) const {
  if (device_ == nullptr || region.texture == nullptr || data == nullptr ||
      size_bytes == 0 || region.w == 0 || region.h == 0 || region.d == 0) {
    return false;
  }

  SDL_GPUTransferBufferCreateInfo tb_info{};
  tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  tb_info.size = size_bytes;
  GpuTransferBuffer staging(device_,
                            SDL_CreateGPUTransferBuffer(device_, &tb_info));
  if (!staging) {
    spdlog::error(
        "GpuDevice::uploadTextureImmediate: transfer buffer failed: {}",
        SDL_GetError());
    return false;
  }

  void *mapped = SDL_MapGPUTransferBuffer(device_, staging.get(), false);
  if (mapped == nullptr) {
    spdlog::error("GpuDevice::uploadTextureImmediate: map failed: {}",
                  SDL_GetError());
    return false;
  }
  std::memcpy(mapped, data, size_bytes);
  SDL_UnmapGPUTransferBuffer(device_, staging.get());

  SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device_);
  if (cmd == nullptr) {
    spdlog::error("GpuDevice::uploadTextureImmediate: cmd buffer failed: {}",
                  SDL_GetError());
    return false;
  }

  SDL_GPUCopyPass *copy_pass = SDL_BeginGPUCopyPass(cmd);
  if (copy_pass == nullptr) {
    SDL_CancelGPUCommandBuffer(cmd);
    return false;
  }

  SDL_GPUTextureTransferInfo src{};
  src.transfer_buffer = staging.get();
  src.offset = 0;
  src.pixels_per_row = pixels_per_row;
  src.rows_per_layer = rows_per_layer;

  SDL_UploadToGPUTexture(copy_pass, &src, &region, false);
  SDL_EndGPUCopyPass(copy_pass);

  return SDL_SubmitGPUCommandBuffer(cmd);
}

} // namespace MapEditor::Rendering
