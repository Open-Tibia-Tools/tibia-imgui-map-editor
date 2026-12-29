#include "Rendering/Light/LightTexture.h"

#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Core/GpuStagingRing.h"
#include <SDL3/SDL_error.h>
#include <algorithm>
#include <cstring>
#include <limits>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {

namespace {

[[nodiscard]] constexpr int alignUp256(int v) noexcept {
  return (v + 255) & ~255;
}

[[nodiscard]] bool copyRowsAligned256(uint8_t *dst, const uint8_t *src,
                                      uint32_t w, uint32_t h,
                                      uint32_t &out_dst_row_bytes,
                                      uint32_t &out_total_bytes) noexcept {
  const uint64_t src_row_64 = static_cast<uint64_t>(w) * 4u;
  const uint64_t dst_row_64 = (src_row_64 + 255u) & ~uint64_t(255u);
  const uint64_t total_64 = dst_row_64 * h;
  if (total_64 == 0u ||
      total_64 > static_cast<uint64_t>(std::numeric_limits<uint32_t>::max())) {
    return false;
  }
  out_dst_row_bytes = static_cast<uint32_t>(dst_row_64);
  out_total_bytes = static_cast<uint32_t>(total_64);

  if (dst == nullptr || src == nullptr) {
    return true;
  }

  const uint32_t src_row_bytes = static_cast<uint32_t>(src_row_64);
  if (out_dst_row_bytes == src_row_bytes) {
    std::memcpy(dst, src, out_total_bytes);
  } else {
    for (uint32_t row = 0u; row < h; ++row) {
      std::memcpy(dst + static_cast<size_t>(row) * out_dst_row_bytes,
                  src + static_cast<size_t>(row) * src_row_bytes,
                  src_row_bytes);
    }
  }
  return true;
}

} // namespace

bool LightTexture::initialize(GpuDevice &device) {
  return initialize(device.handle());
}

bool LightTexture::initialize(SDL_GPUDevice *device) {
  if (device == nullptr) {
    return false;
  }
  if (initialized_ && device_ == device) {
    return true;
  }
  shutdown();
  device_ = device;
  initialized_ = true;
  return true;
}

void LightTexture::shutdown() noexcept {
  texture_.reset();
  device_ = nullptr;
  width_ = 0;
  height_ = 0;
  alloc_width_ = 0;
  alloc_height_ = 0;
  initialized_ = false;
}

bool LightTexture::ensureStorage(int width, int height) {
  if (!initialized_ || device_ == nullptr || width <= 0 || height <= 0) {
    return false;
  }

  if (!texture_.isValid() || width > alloc_width_ || height > alloc_height_) {
    const int new_alloc_w = alignUp256(std::max(width, alloc_width_));
    const int new_alloc_h = alignUp256(std::max(height, alloc_height_));
    if (!texture_.create2D(device_, static_cast<uint32_t>(new_alloc_w),
                           static_cast<uint32_t>(new_alloc_h),
                           SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                           SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
      spdlog::error("LightTexture: Failed to create {}x{} backing texture",
                    new_alloc_w, new_alloc_h);
      return false;
    }
    alloc_width_ = new_alloc_w;
    alloc_height_ = new_alloc_h;
    spdlog::debug("LightTexture: Backing storage grown to {}x{}", alloc_width_,
                  alloc_height_);
  }

  return true;
}

bool LightTexture::stageAndUploadRect(SDL_GPUCopyPass *copy_pass,
                                        GpuStagingRing &staging,
                                        const uint8_t *rgba_data, int x, int y,
                                        int w, int h) {
  if (copy_pass == nullptr || !texture_.isValid() || rgba_data == nullptr ||
      w <= 0 || h <= 0) {
    return false;
  }

  uint32_t dst_row_bytes = 0u;
  uint32_t total_bytes = 0u;
  if (!copyRowsAligned256(nullptr, nullptr, static_cast<uint32_t>(w),
                          static_cast<uint32_t>(h), dst_row_bytes,
                          total_bytes)) {
    return false;
  }

  const GpuStagingRing::Allocation alloc = staging.allocate(total_bytes, 512u);
  if (!alloc.isValid()) {
    spdlog::error("LightTexture: staging allocation of {} bytes failed",
                  total_bytes);
    return false;
  }

  (void)copyRowsAligned256(static_cast<uint8_t *>(alloc.cpu_ptr), rgba_data,
                           static_cast<uint32_t>(w), static_cast<uint32_t>(h),
                           dst_row_bytes, total_bytes);
  staging.unmapAll();

  SDL_GPUTextureTransferInfo src{};
  src.transfer_buffer = alloc.transfer_buffer;
  src.offset = alloc.offset;
  src.pixels_per_row = dst_row_bytes / 4u;
  src.rows_per_layer = static_cast<Uint32>(h);

  SDL_GPUTextureRegion dst{};
  dst.texture = texture_.handle();
  dst.mip_level = 0u;
  dst.layer = 0u;
  dst.x = static_cast<Uint32>(x);
  dst.y = static_cast<Uint32>(y);
  dst.z = 0u;
  dst.w = static_cast<Uint32>(w);
  dst.h = static_cast<Uint32>(h);
  dst.d = 1u;

  SDL_UploadToGPUTexture(copy_pass, &src, &dst, false);
  return true;
}

bool LightTexture::immediateUploadRect(SDL_GPUDevice *device,
                                       const uint8_t *rgba_data, int x, int y,
                                       int w, int h) {
  if (device == nullptr || !texture_.isValid() || rgba_data == nullptr ||
      w <= 0 || h <= 0) {
    return false;
  }

  uint32_t dst_row_bytes = 0u;
  uint32_t total_bytes = 0u;
  if (!copyRowsAligned256(nullptr, nullptr, static_cast<uint32_t>(w),
                          static_cast<uint32_t>(h), dst_row_bytes,
                          total_bytes)) {
    return false;
  }

  SDL_GPUTransferBufferCreateInfo tb_info{};
  tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  tb_info.size = total_bytes;
  GpuTransferBuffer staging(device,
                            SDL_CreateGPUTransferBuffer(device, &tb_info));
  if (!staging) {
    spdlog::error("LightTexture: transfer buffer creation failed: {}",
                  SDL_GetError());
    return false;
  }

  void *mapped = SDL_MapGPUTransferBuffer(device, staging.get(), false);
  if (mapped == nullptr) {
    spdlog::error("LightTexture: SDL_MapGPUTransferBuffer failed: {}",
                  SDL_GetError());
    return false;
  }
  (void)copyRowsAligned256(static_cast<uint8_t *>(mapped), rgba_data,
                           static_cast<uint32_t>(w), static_cast<uint32_t>(h),
                           dst_row_bytes, total_bytes);
  SDL_UnmapGPUTransferBuffer(device, staging.get());

  SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device);
  if (cmd == nullptr) {
    spdlog::error("LightTexture: SDL_AcquireGPUCommandBuffer failed: {}",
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
  src.offset = 0u;
  src.pixels_per_row = dst_row_bytes / 4u;
  src.rows_per_layer = static_cast<Uint32>(h);

  SDL_GPUTextureRegion dst{};
  dst.texture = texture_.handle();
  dst.mip_level = 0u;
  dst.layer = 0u;
  dst.x = static_cast<Uint32>(x);
  dst.y = static_cast<Uint32>(y);
  dst.z = 0u;
  dst.w = static_cast<Uint32>(w);
  dst.h = static_cast<Uint32>(h);
  dst.d = 1u;

  SDL_UploadToGPUTexture(copy_pass, &src, &dst, false);
  SDL_EndGPUCopyPass(copy_pass);
  return SDL_SubmitGPUCommandBuffer(cmd);
}

bool LightTexture::upload(SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
                          const std::vector<uint8_t> &buffer, int width,
                          int height) {
  if (width <= 0 || height <= 0) {
    return false;
  }
  const size_t required =
      static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
  if (buffer.size() < required) {
    return false;
  }
  return upload(copy_pass, staging, buffer.data(), width, height);
}

bool LightTexture::upload(SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
                          const uint8_t *rgba_data, int width, int height) {
  if (copy_pass == nullptr || rgba_data == nullptr || width <= 0 ||
      height <= 0) {
    return false;
  }
  if (!ensureStorage(width, height)) {
    return false;
  }
  if (!stageAndUploadRect(copy_pass, staging, rgba_data, 0, 0, width, height)) {
    return false;
  }
  width_ = width;
  height_ = height;
  return true;
}

bool LightTexture::upload(GpuDevice &device, const std::vector<uint8_t> &buffer,
                          int width, int height) {
  if (width <= 0 || height <= 0) {
    return false;
  }
  const size_t required =
      static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
  if (buffer.size() < required) {
    return false;
  }
  return upload(device, buffer.data(), width, height);
}

bool LightTexture::upload(GpuDevice &device, const uint8_t *rgba_data,
                          int width, int height) {
  if (!device.isValid() || rgba_data == nullptr || width <= 0 || height <= 0) {
    return false;
  }
  if (!initialized_ || device_ != device.handle()) {
    if (!initialize(device)) {
      return false;
    }
  }
  if (!ensureStorage(width, height)) {
    return false;
  }
  if (!immediateUploadRect(device_, rgba_data, 0, 0, width, height)) {
    return false;
  }
  width_ = width;
  height_ = height;
  return true;
}

bool LightTexture::uploadSubRect(SDL_GPUCopyPass *copy_pass,
                                 GpuStagingRing &staging,
                                 const uint8_t *rgba_data, int x, int y, int w,
                                 int h) {
  if (!initialized_ || !texture_.isValid() || copy_pass == nullptr ||
      rgba_data == nullptr || w <= 0 || h <= 0) {
    return false;
  }
  if (x < 0 || y < 0 || x + w > width_ || y + h > height_) {
    return false;
  }
  return stageAndUploadRect(copy_pass, staging, rgba_data, x, y, w, h);
}

bool LightTexture::uploadSubRect(GpuDevice &device, const uint8_t *rgba_data,
                                 int x, int y, int w, int h) {
  if (!initialized_ || !device.isValid() || device_ != device.handle() ||
      !texture_.isValid() || rgba_data == nullptr || w <= 0 || h <= 0) {
    return false;
  }
  if (x < 0 || y < 0 || x + w > width_ || y + h > height_) {
    return false;
  }
  return immediateUploadRect(device_, rgba_data, x, y, w, h);
}

} // namespace MapEditor::Rendering
