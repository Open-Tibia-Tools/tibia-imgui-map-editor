#include "Rendering/Core/GpuReadback.h"

#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuHandles.h"
#include <SDL3/SDL_error.h>
#include <cstring>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering::GpuReadback {

bool downloadTextureRgba(GpuDevice &device, SDL_GPUTexture *texture,
                         uint32_t width, uint32_t height,
                         std::vector<uint8_t> &out_rgba, uint32_t layer,
                         uint32_t mip_level) {
  return downloadTextureRgba(device.handle(), texture, width, height, out_rgba,
                             layer, mip_level);
}

bool downloadTextureRgba(SDL_GPUDevice *device, SDL_GPUTexture *texture,
                         uint32_t width, uint32_t height,
                         std::vector<uint8_t> &out_rgba, uint32_t layer,
                         uint32_t mip_level) {
  if (device == nullptr || texture == nullptr || width == 0u || height == 0u) {
    return false;
  }

  const uint64_t row_bytes_64 = static_cast<uint64_t>(width) * 4u;
  const uint64_t bytes_per_row_64 = (row_bytes_64 + 255u) & ~uint64_t(255u);
  const uint64_t total_download_bytes = bytes_per_row_64 * height;
  if (total_download_bytes == 0u || total_download_bytes > UINT32_MAX) {
    return false;
  }

  const uint32_t row_bytes = static_cast<uint32_t>(row_bytes_64);
  const uint32_t bytes_per_row = static_cast<uint32_t>(bytes_per_row_64);
  const uint32_t pixels_per_row = bytes_per_row / 4u;

  SDL_GPUTransferBufferCreateInfo tb_info{};
  tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
  tb_info.size = static_cast<Uint32>(total_download_bytes);
  GpuTransferBuffer download_buf(
      device, SDL_CreateGPUTransferBuffer(device, &tb_info));
  if (!download_buf) {
    spdlog::error(
        "GpuReadback::downloadTextureRgba: transfer buffer failed: {}",
        SDL_GetError());
    return false;
  }

  SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device);
  if (cmd == nullptr) {
    spdlog::error(
        "GpuReadback::downloadTextureRgba: SDL_AcquireGPUCommandBuffer "
        "failed: {}",
        SDL_GetError());
    return false;
  }

  SDL_GPUCopyPass *copy_pass = SDL_BeginGPUCopyPass(cmd);
  if (copy_pass == nullptr) {
    SDL_CancelGPUCommandBuffer(cmd);
    return false;
  }

  SDL_GPUTextureRegion src{};
  src.texture = texture;
  src.mip_level = mip_level;
  src.layer = layer;
  src.x = 0u;
  src.y = 0u;
  src.z = 0u;
  src.w = width;
  src.h = height;
  src.d = 1u;

  SDL_GPUTextureTransferInfo dst{};
  dst.transfer_buffer = download_buf.get();
  dst.offset = 0u;
  dst.pixels_per_row = pixels_per_row;
  dst.rows_per_layer = height;

  SDL_DownloadFromGPUTexture(copy_pass, &src, &dst);
  SDL_EndGPUCopyPass(copy_pass);

  GpuFence fence(device, SDL_SubmitGPUCommandBufferAndAcquireFence(cmd));
  if (!fence) {
    spdlog::error(
        "GpuReadback::downloadTextureRgba: submit & acquire fence failed: {}",
        SDL_GetError());
    return false;
  }

  SDL_GPUFence *raw_fence = fence.get();
  if (!SDL_WaitForGPUFences(device, true, &raw_fence, 1u)) {
    spdlog::error(
        "GpuReadback::downloadTextureRgba: SDL_WaitForGPUFences failed: {}",
        SDL_GetError());
    return false;
  }

  const void *mapped =
      SDL_MapGPUTransferBuffer(device, download_buf.get(), false);
  if (mapped == nullptr) {
    spdlog::error(
        "GpuReadback::downloadTextureRgba: SDL_MapGPUTransferBuffer failed: {}",
        SDL_GetError());
    return false;
  }

  out_rgba.resize(static_cast<size_t>(row_bytes) * height);
  const auto *src_bytes = static_cast<const uint8_t *>(mapped);
  if (bytes_per_row == row_bytes) {
    std::memcpy(out_rgba.data(), src_bytes, out_rgba.size());
  } else {
    for (uint32_t y = 0u; y < height; ++y) {
      std::memcpy(out_rgba.data() + static_cast<size_t>(y) * row_bytes,
                  src_bytes + static_cast<size_t>(y) * bytes_per_row,
                  row_bytes);
    }
  }

  SDL_UnmapGPUTransferBuffer(device, download_buf.get());
  return true;
}

} // namespace MapEditor::Rendering::GpuReadback
