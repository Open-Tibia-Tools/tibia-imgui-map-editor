#pragma once

#include "Rendering/Core/GpuStagingRing.h"
#include <SDL3/SDL_gpu.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

namespace MapEditor::Rendering {

struct PendingMinimapTextureUpload {
  SDL_GPUTransferBuffer *transfer_buffer = nullptr;
  uint32_t transfer_offset = 0u;
  uint32_t pixels_per_row = 0u;
  uint32_t rows_per_layer = 0u;
  SDL_GPUTexture *texture = nullptr;
  uint32_t dst_x = 0u;
  uint32_t dst_y = 0u;
  uint32_t dst_w = 0u;
  uint32_t dst_h = 0u;
};

/**
 * Stages an R8_UNORM texture sub-rect into GpuStagingRing with 256-byte row
 * pitch alignment (D3D12 friendly) and appends a deferred upload command.
 * Callers must unmap staging once after all staging finishes and before
 * opening SDL_BeginGPUCopyPass.
 */
[[nodiscard]] inline bool stageAlignedR8TextureRect(
    GpuStagingRing &staging,
    std::vector<PendingMinimapTextureUpload> &out_uploads,
    SDL_GPUTexture *texture, uint32_t dst_x, uint32_t dst_y, uint32_t width,
    uint32_t height, const uint8_t *src_data, size_t src_row_stride) {
  if (texture == nullptr || src_data == nullptr || width == 0u ||
      height == 0u) {
    return false;
  }

  const uint64_t dst_row_pitch_64 =
      (static_cast<uint64_t>(width) + 255ULL) & ~255ULL;
  const uint64_t total_bytes_64 =
      dst_row_pitch_64 * static_cast<uint64_t>(height);
  if (dst_row_pitch_64 > std::numeric_limits<uint32_t>::max() ||
      total_bytes_64 == 0u ||
      total_bytes_64 > std::numeric_limits<uint32_t>::max()) {
    return false;
  }
  const auto dst_row_pitch = static_cast<uint32_t>(dst_row_pitch_64);

  const GpuStagingRing::Allocation alloc =
      staging.allocate(static_cast<uint32_t>(total_bytes_64), 512u);
  if (!alloc.isValid()) {
    return false;
  }

  auto *dst_ptr = static_cast<uint8_t *>(alloc.cpu_ptr);
  if (dst_row_pitch == width && src_row_stride == width) {
    std::memcpy(dst_ptr, src_data, static_cast<size_t>(width) * height);
  } else {
    for (uint32_t row = 0u; row < height; ++row) {
      std::memcpy(dst_ptr + static_cast<size_t>(row) * dst_row_pitch,
                  src_data + static_cast<size_t>(row) * src_row_stride, width);
    }
  }

  out_uploads.push_back(PendingMinimapTextureUpload{
      .transfer_buffer = alloc.transfer_buffer,
      .transfer_offset = alloc.offset,
      .pixels_per_row = dst_row_pitch,
      .rows_per_layer = height,
      .texture = texture,
      .dst_x = dst_x,
      .dst_y = dst_y,
      .dst_w = width,
      .dst_h = height,
  });
  return true;
}

inline void encodeMinimapTextureUploads(
    SDL_GPUCopyPass *copy_pass,
    std::span<const PendingMinimapTextureUpload> uploads) {
  for (const PendingMinimapTextureUpload &u : uploads) {
    const SDL_GPUTextureTransferInfo src{
        .transfer_buffer = u.transfer_buffer,
        .offset = u.transfer_offset,
        .pixels_per_row = u.pixels_per_row,
        .rows_per_layer = u.rows_per_layer,
    };
    const SDL_GPUTextureRegion dst{
        .texture = u.texture,
        .mip_level = 0u,
        .layer = 0u,
        .x = u.dst_x,
        .y = u.dst_y,
        .z = 0u,
        .w = u.dst_w,
        .h = u.dst_h,
        .d = 1u,
    };
    SDL_UploadToGPUTexture(copy_pass, &src, &dst, false);
  }
}

} // namespace MapEditor::Rendering
