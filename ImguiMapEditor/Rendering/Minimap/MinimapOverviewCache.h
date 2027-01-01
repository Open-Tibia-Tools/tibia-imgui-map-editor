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
 * Coarse LOD overview cache for zoomed-out minimap rendering (tiles_per_pixel >= 6).
 * Each page is a 512x512 R8_UNORM texture covering 4096x4096 world tiles (128x128 chunks).
 * Each 32x32 chunk maps to 4x4 texels (8x8 tiles per texel, dominant non-zero color).
 * Flat pages track 4x4 superchunk versions independently of overflow-chunk edits, and
 * version metadata commits transactionally after CopyPass/submit succeeds.
 */
class MinimapOverviewCache {
public:
  static constexpr int32_t CHUNK_SIZE = 32;
  static constexpr int32_t BLOCK_TILES = 8; // 8x8 tiles per overview texel
  static constexpr int32_t TEXELS_PER_CHUNK = CHUNK_SIZE / BLOCK_TILES; // 4
  static constexpr int32_t CHUNKS_PER_PAGE_SIDE = 128;
  static constexpr int32_t CHUNKS_PER_PAGE =
      CHUNKS_PER_PAGE_SIDE * CHUNKS_PER_PAGE_SIDE;
  static constexpr int32_t TEX_SIZE =
      CHUNKS_PER_PAGE_SIDE * TEXELS_PER_CHUNK; // 512
  static constexpr int32_t WORLD_PAGE_SIZE =
      CHUNKS_PER_PAGE_SIDE * CHUNK_SIZE; // 4096
  static constexpr size_t MAX_PAGES = 64; // ~16 MB VRAM cap

  MinimapOverviewCache() = default;
  ~MinimapOverviewCache() = default;

  MinimapOverviewCache(const MinimapOverviewCache &) = delete;
  MinimapOverviewCache &operator=(const MinimapOverviewCache &) = delete;

  void beginUploadBatch();
  void commitUploadBatch();
  void abortUploadBatch();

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
    uint64_t synced_overflow_version = 0u;
    std::array<uint64_t, 16> synced_superchunk_versions{};
    std::vector<uint32_t> chunk_versions; // CHUNKS_PER_PAGE
    std::vector<uint8_t> chunk_nonempty;  // CHUNKS_PER_PAGE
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
    uint64_t overflow_version = 0u;
    std::array<uint64_t, 16> superchunk_versions{};
    uint16_t superchunk_commit_mask = 0u;
    bool flat_page = false;
    bool newly_created = false;
    bool all_slots_staged = false;
  };

  [[nodiscard]] bool buildAndUploadNewPage(
      SDL_GPUDevice *device, GpuStagingRing &staging,
      std::vector<PendingMinimapTextureUpload> &out_uploads, PageEntry &entry,
      const std::vector<Domain::Chunk *> &chunks, int32_t page_wx0,
      int32_t page_wy0, const Services::ClientDataService *client_data);
  [[nodiscard]] bool stageChunkSubBlock(
      GpuStagingRing &staging,
      std::vector<PendingMinimapTextureUpload> &out_uploads,
      const PageEntry &entry, const std::vector<Domain::Chunk *> &chunks,
      int32_t page_wx0, int32_t page_wy0, int32_t cx0, int32_t cy0,
      int32_t cx1, int32_t cy1,
      const Services::ClientDataService *client_data);
  void buildChunkOverview(const Domain::Chunk &chunk,
                          const Services::ClientDataService *client_data,
                          std::array<uint8_t, 16> &out_texels);

  MinimapLruPageTable<PageEntry, MAX_PAGES> table_;
  std::vector<PendingSlotCommit> pending_slots_;
  std::vector<PendingPageCommit> pending_pages_;

  std::vector<Domain::Chunk *> scratch_chunks_;
  std::array<uint8_t, CHUNK_SIZE * CHUNK_SIZE> tile_colors_{};
  std::array<uint8_t, 16> zeros_chunk_{};
  std::vector<uint8_t> seen_slot_;
  std::vector<uint8_t> page_buf_;
};

} // namespace Rendering
} // namespace MapEditor
