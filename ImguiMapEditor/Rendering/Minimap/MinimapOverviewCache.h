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
 * Coarse LOD overview cache for zoomed-out minimap rendering (tiles_per_pixel >= 6).
 * Each page is a 512x512 R8_UNORM texture covering 4096x4096 world tiles (128x128 chunks).
 * Each 32x32 chunk maps to 4x4 texels (8x8 tiles per texel, dominant non-zero color).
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
    std::vector<uint32_t> chunk_versions; // CHUNKS_PER_PAGE
    std::vector<uint8_t> chunk_nonempty;  // CHUNKS_PER_PAGE
    std::list<PageKey>::iterator lru_it;
  };

  void touchLru(PageEntry &entry, const PageKey &key);
  void evictIfNeeded();
  [[nodiscard]] bool buildAndUploadNewPage(
      SDL_GPUDevice *device, SDL_GPUCopyPass *copy_pass,
      GpuStagingRing &staging, PageEntry &entry,
      const std::vector<Domain::Chunk *> &chunks, int32_t page_wx0,
      int32_t page_wy0, const Services::ClientDataService *client_data);
  [[nodiscard]] bool uploadOverviewRect(SDL_GPUCopyPass *copy_pass,
                                        GpuStagingRing &staging,
                                        SDL_GPUTexture *texture, int32_t dst_x,
                                        int32_t dst_y,
                                        const uint8_t *data) const;
  void syncChunkUploads(SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
                        PageEntry &entry,
                        const std::vector<Domain::Chunk *> &chunks,
                        int32_t page_wx0, int32_t page_wy0,
                        const Services::ClientDataService *client_data);
  void buildChunkOverview(const Domain::Chunk &chunk,
                          const Services::ClientDataService *client_data,
                          std::array<uint8_t, 16> &out_texels);

  SDL_GPUDevice *device_ = nullptr;
  std::unordered_map<PageKey, PageEntry, PageKeyHash> entries_;
  std::list<PageKey> lru_order_;

  std::vector<Domain::Chunk *> scratch_chunks_;
  std::array<uint8_t, CHUNK_SIZE * CHUNK_SIZE> tile_colors_{};
  std::array<uint8_t, 16> zeros_chunk_{};
  std::vector<uint8_t> seen_slot_;
  std::vector<uint8_t> page_buf_;
};

} // namespace Rendering
} // namespace MapEditor
