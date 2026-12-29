#pragma once

#include "Rendering/Core/GpuTexture.h"
#include <SDL3/SDL_gpu.h>
#include <array>
#include <cstdint>
#include <list>
#include <unordered_map>
#include <vector>

namespace MapEditor {
namespace Domain {
class Chunk;
class ChunkedMap;
} // namespace Domain

namespace Services {
class ClientDataService;
}

namespace Rendering {

class GpuDevice;
class GpuStagingRing;

/**
 * Sparse GPU page cache for minimap rendering (SDL_GPU).
 * Each page is a 512x512 R8_UNORM texture covering 16x16 chunks (32x32 tiles each).
 * Empty pages are never allocated. Only chunks whose content_version changed
 * are uploaded via 32x32 SDL_UploadToGPUTexture sub-rects.
 */
class MinimapPageCache {
public:
  static constexpr int32_t CHUNK_SIZE = 32;
  static constexpr int32_t CHUNKS_PER_PAGE_SIDE = 16;
  static constexpr int32_t CHUNKS_PER_PAGE =
      CHUNKS_PER_PAGE_SIDE * CHUNKS_PER_PAGE_SIDE;
  static constexpr int32_t PAGE_SIZE = CHUNK_SIZE * CHUNKS_PER_PAGE_SIDE; // 512
  static constexpr size_t MAX_PAGES = 256; // ~64 MB VRAM cap

  static constexpr int32_t floorDiv(int32_t a, int32_t b) noexcept {
    return (a >= 0) ? (a / b) : ((a - (b - 1)) / b);
  }

  MinimapPageCache() = default;
  ~MinimapPageCache() = default;

  MinimapPageCache(const MinimapPageCache &) = delete;
  MinimapPageCache &operator=(const MinimapPageCache &) = delete;

  /**
   * Look up or build/sync a 512x512 R8_UNORM page texture for
   * (map_key, floor, page_x, page_y). Returns nullptr if the page contains no
   * non-empty chunks (empty void is never allocated).
   */
  [[nodiscard]] SDL_GPUTexture *syncAndGetPage(
      SDL_GPUDevice *device, SDL_GPUCopyPass *copy_pass,
      GpuStagingRing &staging, const Domain::ChunkedMap &map,
      const Services::ClientDataService *client_data, uint64_t map_key,
      int16_t floor, int32_t page_x, int32_t page_y, bool allow_dirty_refresh);

  [[nodiscard]] SDL_GPUTexture *syncAndGetPage(
      GpuDevice &device, SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
      const Domain::ChunkedMap &map,
      const Services::ClientDataService *client_data, uint64_t map_key,
      int16_t floor, int32_t page_x, int32_t page_y, bool allow_dirty_refresh);

  [[nodiscard]] SDL_GPUTexture *syncAndGetPage(
      GpuDevice &device, const Domain::ChunkedMap &map,
      const Services::ClientDataService *client_data, uint64_t map_key,
      int16_t floor, int32_t page_x, int32_t page_y, bool allow_dirty_refresh);

  void evictMap(uint64_t map_key);
  void clear();

  [[nodiscard]] size_t getCachedPageCount() const noexcept {
    return entries_.size();
  }

private:
  struct PageKey {
    uint64_t map_key = 0;
    int16_t floor = 0;
    int32_t page_x = 0;
    int32_t page_y = 0;

    bool operator==(const PageKey &o) const noexcept = default;
  };

  struct PageKeyHash {
    size_t operator()(const PageKey &k) const noexcept {
      size_t h = static_cast<size_t>(k.map_key ^ (k.map_key >> 32));
      h ^= static_cast<size_t>(k.floor) + 0x9e3779b9u + (h << 6) + (h >> 2);
      h ^= static_cast<size_t>(static_cast<uint32_t>(k.page_x)) + 0x9e3779b9u +
           (h << 6) + (h >> 2);
      h ^= static_cast<size_t>(static_cast<uint32_t>(k.page_y)) + 0x9e3779b9u +
           (h << 6) + (h >> 2);
      return h;
    }
  };

  struct PageEntry {
    GpuTexture texture;
    std::array<uint32_t, CHUNKS_PER_PAGE> chunk_versions{};
    std::array<uint8_t, CHUNKS_PER_PAGE> chunk_nonempty{};
    std::list<PageKey>::iterator lru_it;
  };

  void touchLru(PageEntry &entry, const PageKey &key);
  void evictIfNeeded();
  [[nodiscard]] bool buildAndUploadNewPage(
      SDL_GPUDevice *device, SDL_GPUCopyPass *copy_pass,
      GpuStagingRing &staging, PageEntry &entry,
      const std::vector<Domain::Chunk *> &chunks, int32_t page_wx0,
      int32_t page_wy0, const Services::ClientDataService *client_data);
  [[nodiscard]] bool uploadChunkRect(SDL_GPUCopyPass *copy_pass,
                                     GpuStagingRing &staging,
                                     SDL_GPUTexture *texture, int32_t dst_x,
                                     int32_t dst_y, const uint8_t *data) const;
  void syncChunkUploads(SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
                        PageEntry &entry,
                        const std::vector<Domain::Chunk *> &chunks,
                        int32_t page_wx0, int32_t page_wy0,
                        const Services::ClientDataService *client_data);

  SDL_GPUDevice *device_ = nullptr;
  std::unordered_map<PageKey, PageEntry, PageKeyHash> entries_;
  std::list<PageKey> lru_order_;

  std::vector<Domain::Chunk *> scratch_chunks_;
  std::array<uint8_t, CHUNK_SIZE * CHUNK_SIZE> chunk_buf_{};
  std::array<uint8_t, CHUNK_SIZE * CHUNK_SIZE> zeros_chunk_{};
  std::array<uint8_t, CHUNKS_PER_PAGE> seen_slot_{};
  std::vector<uint8_t> page_buf_;
};

} // namespace Rendering
} // namespace MapEditor
