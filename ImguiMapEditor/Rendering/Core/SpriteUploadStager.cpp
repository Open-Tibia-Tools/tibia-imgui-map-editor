#include "Rendering/Core/SpriteUploadStager.h"

#include <SDL3/SDL_error.h>
#include <algorithm>
#include <cstring>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Rendering {

namespace {

[[nodiscard]] uint32_t alignUp(uint32_t value, uint32_t alignment) noexcept {
  if (alignment <= 1u) {
    return value;
  }
  const uint32_t rem = value % alignment;
  return rem == 0u ? value : (value + (alignment - rem));
}

} // namespace

SpriteUploadStager::~SpriteUploadStager() { shutdown(); }

bool SpriteUploadStager::initialize(SDL_GPUDevice *device,
                                    uint32_t chunk_size_bytes) {
  shutdown();
  if (device == nullptr || chunk_size_bytes == 0u) {
    return false;
  }
  device_ = device;
  chunk_size_bytes_ = chunk_size_bytes;
  return appendChunk(chunk_size_bytes_, false, false);
}

void SpriteUploadStager::shutdown() noexcept {
  unmapAll();
  uploads_.clear();
  chunks_.clear();
  device_ = nullptr;
  batch_cycle_ = true;
}

bool SpriteUploadStager::appendChunk(uint32_t min_capacity, bool map_now,
                                     bool cycle) {
  if (device_ == nullptr || min_capacity == 0u) {
    return false;
  }
  const uint32_t capacity = std::max(chunk_size_bytes_, min_capacity);
  SDL_GPUTransferBufferCreateInfo info{};
  info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  info.size = capacity;

  GpuTransferBuffer buffer(device_, SDL_CreateGPUTransferBuffer(device_, &info));
  if (!buffer) {
    spdlog::error("SpriteUploadStager: failed to create {} byte transfer "
                  "buffer: {}",
                  capacity, SDL_GetError());
    return false;
  }

  Chunk chunk;
  chunk.buffer = std::move(buffer);
  chunk.capacity = capacity;
  chunk.used = 0u;
  chunk.mapped_ptr = nullptr;
  if (map_now && !ensureChunkMapped(chunk, cycle)) {
    return false;
  }
  chunks_.push_back(std::move(chunk));
  return true;
}

bool SpriteUploadStager::ensureChunkMapped(Chunk &chunk, bool cycle) {
  if (chunk.mapped_ptr != nullptr) {
    return true;
  }
  void *ptr = SDL_MapGPUTransferBuffer(device_, chunk.buffer.get(), cycle);
  if (ptr == nullptr) {
    spdlog::error("SpriteUploadStager: SDL_MapGPUTransferBuffer failed: {}",
                  SDL_GetError());
    return false;
  }
  chunk.mapped_ptr = ptr;
  return true;
}

void SpriteUploadStager::unmapAll() noexcept {
  if (device_ == nullptr) {
    return;
  }
  for (Chunk &chunk : chunks_) {
    if (chunk.mapped_ptr != nullptr && chunk.buffer) {
      SDL_UnmapGPUTransferBuffer(device_, chunk.buffer.get());
      chunk.mapped_ptr = nullptr;
    }
  }
}

bool SpriteUploadStager::beginBatch(bool cycle) {
  if (device_ == nullptr) {
    return false;
  }
  uploads_.clear();
  batch_cycle_ = cycle;
  if (chunks_.empty()) {
    return appendChunk(chunk_size_bytes_, true, cycle);
  }
  for (Chunk &chunk : chunks_) {
    chunk.used = 0u;
    if (!ensureChunkMapped(chunk, cycle)) {
      return false;
    }
  }
  return true;
}

bool SpriteUploadStager::stageRegion(SDL_GPUTexture *dst_texture, uint32_t x,
                                     uint32_t y, uint32_t w, uint32_t h,
                                     const void *pixel_data,
                                     uint32_t bytes_per_pixel, uint32_t layer,
                                     uint32_t mip_level) {
  if (device_ == nullptr || dst_texture == nullptr || pixel_data == nullptr ||
      w == 0u || h == 0u || bytes_per_pixel == 0u) {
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

  if (chunks_.empty() &&
      !appendChunk(std::max(chunk_size_bytes_, total_bytes), true,
                   batch_cycle_)) {
    return false;
  }

  size_t chosen_chunk = chunks_.size();
  uint32_t chosen_offset = 0u;
  constexpr uint32_t kOffsetAlign = 512u;

  for (size_t i = 0; i < chunks_.size(); ++i) {
    const uint32_t aligned_offset = alignUp(chunks_[i].used, kOffsetAlign);
    if (static_cast<uint64_t>(aligned_offset) + total_bytes <=
        chunks_[i].capacity) {
      if (!ensureChunkMapped(chunks_[i], batch_cycle_)) {
        return false;
      }
      chosen_chunk = i;
      chosen_offset = aligned_offset;
      break;
    }
  }

  if (chosen_chunk == chunks_.size()) {
    if (!appendChunk(total_bytes, true, batch_cycle_)) {
      return false;
    }
    chosen_chunk = chunks_.size() - 1u;
    chosen_offset = 0u;
  }

  Chunk &chunk = chunks_[chosen_chunk];
  auto *dst_ptr = static_cast<uint8_t *>(chunk.mapped_ptr) + chosen_offset;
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

  chunk.used = chosen_offset + total_bytes;
  uploads_.push_back(StagedUpload{
      .chunk_index = chosen_chunk,
      .dst_texture = dst_texture,
      .layer = layer,
      .mip_level = mip_level,
      .x = x,
      .y = y,
      .w = w,
      .h = h,
      .src_offset = chosen_offset,
      .pixels_per_row = pixels_per_row,
      .rows_per_layer = h,
  });
  return true;
}

void SpriteUploadStager::flush(SDL_GPUCopyPass *copy_pass) {
  unmapAll();
  if (copy_pass == nullptr || uploads_.empty()) {
    uploads_.clear();
    return;
  }

  for (const StagedUpload &u : uploads_) {
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = chunks_[u.chunk_index].buffer.get();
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

  uploads_.clear();
  for (Chunk &chunk : chunks_) {
    chunk.used = 0u;
  }
}

void SpriteUploadStager::reset() noexcept {
  unmapAll();
  uploads_.clear();
  if (chunks_.empty()) {
    return;
  }
  if (chunks_.size() > 1u) {
    chunks_.erase(chunks_.begin() + 1, chunks_.end());
  }
  chunks_.front().used = 0u;
  if (chunks_.front().capacity > chunk_size_bytes_) {
    chunks_.clear();
    (void)appendChunk(chunk_size_bytes_, false, false);
  }
}

} // namespace MapEditor::Rendering
