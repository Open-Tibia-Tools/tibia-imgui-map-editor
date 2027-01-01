#include "Rendering/Core/Texture.h"

#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuHandles.h"
#include <SDL3/SDL_error.h>
#include <cstring>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Rendering {

Texture::Texture(GpuDevice &device, uint32_t width, uint32_t height,
                 const uint8_t *rgba_data, SDL_GPUCopyPass *copy_pass) {
  (void)create(device, width, height, rgba_data, copy_pass);
}

Texture::~Texture() { reset(); }

Texture::Texture(Texture &&other) noexcept
    : gpu_texture_(std::move(other.gpu_texture_)),
      device_(std::exchange(other.device_, nullptr)) {}

Texture &Texture::operator=(Texture &&other) noexcept {
  if (this != &other) {
    reset();
    gpu_texture_ = std::move(other.gpu_texture_);
    device_ = std::exchange(other.device_, nullptr);
  }
  return *this;
}

bool Texture::isValid() const noexcept {
  return device_ != nullptr && device_->isValid() && gpu_texture_.isValid();
}

void Texture::reset() noexcept {
  if (device_ != nullptr && device_->isValid() && gpu_texture_.isValid() &&
      device_->isFrameTextureUploadsOpen()) {
    device_->deferReleaseTexture(gpu_texture_.releaseHandle());
  } else {
    gpu_texture_.reset();
  }
  device_ = nullptr;
}

GpuTextureHandle Texture::releaseGpuHandle() noexcept {
  device_ = nullptr;
  return gpu_texture_.releaseHandle();
}

bool Texture::create(GpuDevice &device, uint32_t width, uint32_t height,
                     const uint8_t *rgba_data, SDL_GPUCopyPass *copy_pass) {
  reset();
  if (!device.isValid() || width == 0u || height == 0u) {
    return false;
  }

  if (!gpu_texture_.create2D(device.handle(), width, height,
                             SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                             SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
    return false;
  }
  device_ = &device;

  if (rgba_data != nullptr && !uploadRgba(rgba_data, copy_pass)) {
    reset();
    return false;
  }
  return true;
}

void Texture::update(const uint8_t *rgba_data, SDL_GPUCopyPass *copy_pass) {
  if (!isValid() || rgba_data == nullptr) {
    return;
  }
  (void)uploadRgba(rgba_data, copy_pass);
}

bool Texture::uploadRgba(const uint8_t *rgba_data,
                         SDL_GPUCopyPass *copy_pass) {
  if (!isValid() || rgba_data == nullptr) {
    return false;
  }

  const uint32_t w = gpu_texture_.width();
  const uint32_t h = gpu_texture_.height();
  const uint64_t total_bytes_64 =
      static_cast<uint64_t>(w) * static_cast<uint64_t>(h) * 4u;
  if (total_bytes_64 == 0u || total_bytes_64 > UINT32_MAX) {
    return false;
  }
  const uint32_t total_bytes = static_cast<uint32_t>(total_bytes_64);

  if (copy_pass == nullptr) {
    return device_->uploadOrStageTexture(gpu_texture_.handle(), rgba_data, w, h,
                                         4u);
  }

  SDL_GPUTransferBufferCreateInfo tb_info{};
  tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  tb_info.size = total_bytes;
  GpuTransferBuffer staging(
      device_->handle(),
      SDL_CreateGPUTransferBuffer(device_->handle(), &tb_info));
  if (!staging) {
    spdlog::error("Texture::uploadRgba: transfer buffer creation failed: {}",
                  SDL_GetError());
    return false;
  }

  void *mapped =
      SDL_MapGPUTransferBuffer(device_->handle(), staging.get(), false);
  if (mapped == nullptr) {
    spdlog::error("Texture::uploadRgba: map failed: {}", SDL_GetError());
    return false;
  }
  std::memcpy(mapped, rgba_data, total_bytes);
  SDL_UnmapGPUTransferBuffer(device_->handle(), staging.get());

  SDL_GPUTextureTransferInfo src{};
  src.transfer_buffer = staging.get();
  src.offset = 0u;
  src.pixels_per_row = w;
  src.rows_per_layer = h;

  SDL_GPUTextureRegion dst{};
  dst.texture = gpu_texture_.handle();
  dst.mip_level = 0u;
  dst.layer = 0u;
  dst.x = 0u;
  dst.y = 0u;
  dst.z = 0u;
  dst.w = w;
  dst.h = h;
  dst.d = 1u;

  SDL_UploadToGPUTexture(copy_pass, &src, &dst, false);
  return true;
}

} // namespace MapEditor::Rendering
