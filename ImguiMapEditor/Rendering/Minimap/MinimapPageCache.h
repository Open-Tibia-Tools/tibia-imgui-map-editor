#pragma once

#include "Rendering/Core/GpuTexture.h"
#include "Rendering/Minimap/MinimapLruPageTable.h"
#include "Rendering/Minimap/MinimapUploadBatch.h"
#include <SDL3/SDL_gpu.h>
#include <array>
#include <cstdint>
#include <list>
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
 * Empty pages are never allocated. Uses hierarchical floor/superchunk version
 * early-outs backed solely by Chunk::getContentVersion() and transactional
 * upload-batch commit/abort so failed staging/CopyPass never latches stale metadata.
 */
class MinimapPageCache {
public:
  static constexpr int32_t CHUNK_SIZE = 32;
  static constexpr int32_t CHUNKS_PER_PAGE_SIDE = 16;
  static constexpr int32_t CHUNKS_PER_PAGE =
      CHUNKS_PER_PAGE_SIDE * CHUNKS_PER_PAGE_SIDE;
  static constexpr int32_t PAGE_SIZE = CHUNK_SIZE * CHUNKS_PER_PAGE_SIDE; // 512
  // ~192 MB max VRAM cap (768 * 256 KB R8 pages) to prevent multi-floor
  // zoom-out LRU thrashing across 8-16 simultaneously visible floors.
  static constexpr size_t MAX_PAGES = 768;

  static constexpr int32_t floorDiv(int32_t a, int32_t b) noexcept {
    return minimapFloorDiv(a, b);
  }

  MinimapPageCache() = default;
  ~MinimapPageCache() = default;

  MinimapPageCache(const MinimapPageCache &) = delete;
  MinimapPageCache &operator=(const MinimapPageCache &) = delete;

  void beginUploadBatch();
  void commitUploadBatch();
  void abortUploadBatch();

  /**
   * Look up or build/sync a 512x512 R8_UNORM page texture for
   * (map_key, client_key, floor, page_x, page_y). Stages uploads into
   * out_uploads without unmapping staging. Sets inout_all_staged = false if
   * any texture creation or staging allocation fails.
   */
  [[nodiscard]] SDL_GPUTexture *syncAndGetPage(
      GpuDevice *device, GpuStagingRing &staging,
      std::vector<PendingMinimapTextureUpload> &out_uploads,
      const Domain::ChunkedMap &map,
      const Services::ClientDataService *client_data, uint64_t map_key,
      uint64_t client_key, int16_t floor, int32_t page_x, int32_t page_y,
      bool allow_dirty_refresh, bool &inout_all_staged);

  void evictMap(uint64_t map_key);
  void clear();

  [[nodiscard]] size_t getCachedPageCount() const noexcept {
    return table_.size();
  }

private:
  struct PageEntry {
    GpuTexture texture;
    uint64_t synced_floor_version = 0u;
    uint64_t synced_superchunk_version = 0u;
    uint64_t synced_overflow_version = 0u;
    std::array<uint32_t, CHUNKS_PER_PAGE> chunk_versions{};
    std::array<uint8_t, CHUNKS_PER_PAGE> chunk_nonempty{};
    bool pending_in_batch = false;
    std::list<MinimapPageKey>::iterator lru_it;
  };

  struct PendingSlotCommit {
    uint16_t slot = 0u;
    uint32_t version = 0u;
    uint8_t nonempty = 0u;
  };

  struct PendingPageCommit {
    MinimapPageKey key{};
    size_t slot_begin = 0u;
    size_t slot_end = 0u;
    uint64_t floor_version = 0u;
    uint64_t superchunk_version = 0u;
    uint64_t overflow_version = 0u;
    bool flat_page = false;
    bool newly_created = false;
    bool all_slots_staged = false;
  };

  [[nodiscard]] bool buildAndUploadNewPage(
      SDL_GPUDevice *device, GpuStagingRing &staging,
      std::vector<PendingMinimapTextureUpload> &out_uploads, PageEntry &entry,
      const std::vector<Domain::Chunk *> &chunks, int32_t page_wx0,
      int32_t page_wy0, const Services::ClientDataService *client_data);
  [[nodiscard]] bool stageChunkUploads(
      GpuStagingRing &staging,
      std::vector<PendingMinimapTextureUpload> &out_uploads,
      const PageEntry &entry, const std::vector<Domain::Chunk *> &chunks,
      int32_t page_wx0, int32_t page_wy0,
      const Services::ClientDataService *client_data);

  MinimapLruPageTable<PageEntry, MAX_PAGES> table_;
  std::vector<PendingSlotCommit> pending_slots_;
  std::vector<PendingPageCommit> pending_pages_;

  std::vector<Domain::Chunk *> scratch_chunks_;
  std::array<uint8_t, CHUNK_SIZE * CHUNK_SIZE> chunk_buf_{};
  std::array<uint8_t, CHUNK_SIZE * CHUNK_SIZE> zeros_chunk_{};
  std::array<uint8_t, CHUNKS_PER_PAGE> seen_slot_{};
  std::vector<uint8_t> page_buf_;
};

} // namespace Rendering
} // namespace MapEditor
