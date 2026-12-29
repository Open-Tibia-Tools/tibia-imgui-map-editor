#pragma once

#include "Rendering/Core/GpuHandles.h"
#include <SDL3/SDL_gpu.h>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor::Rendering {

class SpriteUploadStager {
public:
  static constexpr uint32_t DEFAULT_CHUNK_SIZE = 4u * 1024u * 1024u; // 4 MiB

  SpriteUploadStager() noexcept = default;
  ~SpriteUploadStager();

  SpriteUploadStager(const SpriteUploadStager &) = delete;
  SpriteUploadStager &operator=(const SpriteUploadStager &) = delete;
  SpriteUploadStager(SpriteUploadStager &&) noexcept = default;
  SpriteUploadStager &operator=(SpriteUploadStager &&) noexcept = default;

  [[nodiscard]] bool initialize(SDL_GPUDevice *device,
                                uint32_t chunk_size_bytes = DEFAULT_CHUNK_SIZE);
  void shutdown() noexcept;

  [[nodiscard]] bool beginBatch(bool cycle = true);

  [[nodiscard]] bool stageRegion(SDL_GPUTexture *dst_texture, uint32_t x,
                                 uint32_t y, uint32_t w, uint32_t h,
                                 const void *pixel_data,
                                 uint32_t bytes_per_pixel = 4u,
                                 uint32_t layer = 0u, uint32_t mip_level = 0u);

  void flush(SDL_GPUCopyPass *copy_pass);
  void reset() noexcept;

  [[nodiscard]] bool isInitialized() const noexcept {
    return device_ != nullptr;
  }
  [[nodiscard]] size_t pendingCount() const noexcept { return uploads_.size(); }
  [[nodiscard]] size_t chunkCount() const noexcept { return chunks_.size(); }

private:
  struct Chunk {
    GpuTransferBuffer buffer;
    uint32_t capacity = 0u;
    uint32_t used = 0u;
    void *mapped_ptr = nullptr;
  };

  struct StagedUpload {
    size_t chunk_index = 0u;
    SDL_GPUTexture *dst_texture = nullptr;
    uint32_t layer = 0u;
    uint32_t mip_level = 0u;
    uint32_t x = 0u;
    uint32_t y = 0u;
    uint32_t w = 0u;
    uint32_t h = 0u;
    uint32_t src_offset = 0u;
    uint32_t pixels_per_row = 0u;
    uint32_t rows_per_layer = 0u;
  };

  [[nodiscard]] bool appendChunk(uint32_t min_capacity, bool map_now,
                                 bool cycle);
  [[nodiscard]] bool ensureChunkMapped(Chunk &chunk, bool cycle);
  void unmapAll() noexcept;

  SDL_GPUDevice *device_ = nullptr;
  uint32_t chunk_size_bytes_ = DEFAULT_CHUNK_SIZE;
  bool batch_cycle_ = true;
  std::vector<Chunk> chunks_;
  std::vector<StagedUpload> uploads_;
};

} // namespace MapEditor::Rendering
