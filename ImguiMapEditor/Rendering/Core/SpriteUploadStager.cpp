#include "Rendering/Core/SpriteUploadStager.h"

#include <cstdint>
#include <cstring>

namespace MapEditor::Rendering {

SpriteUploadStager::~SpriteUploadStager() { shutdown(); }

bool SpriteUploadStager::initialize(SDL_GPUDevice *device,
                                    uint32_t chunk_size_bytes) {
  uploads_.clear();
  return ring_.initialize(device, chunk_size_bytes);
}

void SpriteUploadStager::shutdown() noexcept {
  uploads_.clear();
  ring_.shutdown();
}

bool SpriteUploadStager::beginBatch(bool cycle) {
  if (!ring_.isInitialized()) {
    return false;
  }
  uploads_.clear();
  ring_.rewindAll();
  return ring_.mapBatch(cycle);
}

bool SpriteUploadStager::stageRegion(SDL_GPUTexture *dst_texture, uint32_t x,
                                     uint32_t y, uint32_t w, uint32_t h,
                                     const void *pixel_data,
                                     uint32_t bytes_per_pixel, uint32_t layer,
                                     uint32_t mip_level) {
  if (!ring_.isInitialized() || dst_texture == nullptr ||
      pixel_data == nullptr || w == 0u || h == 0u || bytes_per_pixel == 0u) {
    return false;
  }

  const uint64_t src_row_bytes_64 = static_cast<uint64_t>(w) * bytes_per_pixel;
  const bool align_256 = (256u % bytes_per_pixel) == 0u;
  const uint64_t dst_row_bytes_64 =
      align_256 ? ((src_row_bytes_64 + 255u) & ~uint64_t(255u))
                : src_row_bytes_64;
  const uint64_t total_bytes_64 = dst_row_bytes_64 * h;
  if (total_bytes_64 == 0u || total_bytes_64 > UINT32_MAX) {
    return false;
  }

  const uint32_t src_row_bytes = static_cast<uint32_t>(src_row_bytes_64);
  const uint32_t dst_row_bytes = static_cast<uint32_t>(dst_row_bytes_64);
  const uint32_t total_bytes = static_cast<uint32_t>(total_bytes_64);
  const uint32_t pixels_per_row = dst_row_bytes / bytes_per_pixel;

  constexpr uint32_t kOffsetAlign = 512u;
  const GpuStagingRing::Allocation alloc =
      ring_.allocate(total_bytes, kOffsetAlign);
  if (!alloc.isValid()) {
    return false;
  }

  auto *dst_ptr = static_cast<uint8_t *>(alloc.cpu_ptr);
  const auto *src_ptr = static_cast<const uint8_t *>(pixel_data);

  if (dst_row_bytes == src_row_bytes) {
    std::memcpy(dst_ptr, src_ptr, total_bytes);
  } else {
    for (uint32_t row = 0u; row < h; ++row) {
      std::memcpy(dst_ptr + static_cast<size_t>(row) * dst_row_bytes,
                  src_ptr + static_cast<size_t>(row) * src_row_bytes,
                  src_row_bytes);
    }
  }

  uploads_.push_back(StagedUpload{
      .transfer_buffer = alloc.transfer_buffer,
      .dst_texture = dst_texture,
      .layer = layer,
      .mip_level = mip_level,
      .x = x,
      .y = y,
      .w = w,
      .h = h,
      .src_offset = alloc.offset,
      .pixels_per_row = pixels_per_row,
      .rows_per_layer = h,
  });
  return true;
}

void SpriteUploadStager::flush(SDL_GPUCopyPass *copy_pass) {
  ring_.unmapAll();
  if (copy_pass != nullptr && !uploads_.empty()) {
    for (const StagedUpload &u : uploads_) {
      SDL_GPUTextureTransferInfo src{};
      src.transfer_buffer = u.transfer_buffer;
      src.offset = u.src_offset;
      src.pixels_per_row = u.pixels_per_row;
      src.rows_per_layer = u.rows_per_layer;

      SDL_GPUTextureRegion dst{};
      dst.texture = u.dst_texture;
      dst.mip_level = u.mip_level;
      dst.layer = u.layer;
      dst.x = u.x;
      dst.y = u.y;
      dst.z = 0u;
      dst.w = u.w;
      dst.h = u.h;
      dst.d = 1u;

      SDL_UploadToGPUTexture(copy_pass, &src, &dst, false);
    }
  }

  uploads_.clear();
  ring_.rewindAll();
}

void SpriteUploadStager::reset() noexcept {
  uploads_.clear();
  ring_.reset();
}

} // namespace MapEditor::Rendering
