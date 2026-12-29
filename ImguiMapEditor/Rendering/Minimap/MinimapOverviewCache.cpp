#include "Rendering/Minimap/MinimapOverviewCache.h"

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/MinimapColorTable.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Services/Map/MinimapTileColor.h"
#include <SDL3/SDL_error.h>
#include <algorithm>
#include <cstring>
#include <limits>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {

namespace {
constexpr uint32_t kUnseenVersion = std::numeric_limits<uint32_t>::max();
} // namespace

void MinimapOverviewCache::touchLru(PageEntry &entry, const PageKey &key) {
  lru_order_.erase(entry.lru_it);
  lru_order_.push_front(key);
  entry.lru_it = lru_order_.begin();
}

void MinimapOverviewCache::evictIfNeeded() {
  while (entries_.size() > MAX_PAGES && !lru_order_.empty()) {
    const PageKey oldest = lru_order_.back();
    lru_order_.pop_back();
    entries_.erase(oldest);
  }
}

bool MinimapOverviewCache::buildAndUploadNewPage(
    SDL_GPUDevice *device, SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
    PageEntry &entry, const std::vector<Domain::Chunk *> &chunks,
    int32_t page_wx0, int32_t page_wy0,
    const Services::ClientDataService *client_data) {
  if (device == nullptr || copy_pass == nullptr) {
    return false;
  }
  if (!entry.texture.create2D(device, static_cast<uint32_t>(TEX_SIZE),
                              static_cast<uint32_t>(TEX_SIZE),
                              SDL_GPU_TEXTUREFORMAT_R8_UNORM,
                              SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
    return false;
  }

  constexpr uint32_t kTexBytes =
      static_cast<uint32_t>(TEX_SIZE) * static_cast<uint32_t>(TEX_SIZE);
  page_buf_.assign(kTexBytes, 0u);

  std::array<uint8_t, 16> ov_buf{};
  for (const Domain::Chunk *chunk : chunks) {
    if (!chunk) {
      continue;
    }
    const int32_t local_cx = (chunk->world_x - page_wx0) / CHUNK_SIZE;
    const int32_t local_cy = (chunk->world_y - page_wy0) / CHUNK_SIZE;
    if (local_cx < 0 || local_cx >= CHUNKS_PER_PAGE_SIDE || local_cy < 0 ||
        local_cy >= CHUNKS_PER_PAGE_SIDE) {
      continue;
    }

    const int slot = local_cy * CHUNKS_PER_PAGE_SIDE + local_cx;
    const uint32_t ver = chunk->getContentVersion();
    const bool has_tiles = chunk->getNonEmptyCount() > 0;
    entry.chunk_versions[slot] = ver;
    entry.chunk_nonempty[slot] = static_cast<uint8_t>(has_tiles);
    if (!has_tiles) {
      continue;
    }

    buildChunkOverview(*chunk, client_data, ov_buf);
    const size_t base_x = static_cast<size_t>(local_cx) * TEXELS_PER_CHUNK;
    const size_t base_y = static_cast<size_t>(local_cy) * TEXELS_PER_CHUNK;
    for (int ty = 0; ty < TEXELS_PER_CHUNK; ++ty) {
      std::memcpy(
          page_buf_.data() + (base_y + static_cast<size_t>(ty)) * TEX_SIZE +
              base_x,
          ov_buf.data() + static_cast<size_t>(ty) * TEXELS_PER_CHUNK,
          static_cast<size_t>(TEXELS_PER_CHUNK));
    }
  }

  const GpuStagingRing::Allocation alloc = staging.allocate(kTexBytes, 512u);
  if (!alloc.isValid()) {
    entry.texture.reset();
    return false;
  }
  std::memcpy(alloc.cpu_ptr, page_buf_.data(), kTexBytes);
  staging.unmapAll();

  SDL_GPUTextureTransferInfo src{};
  src.transfer_buffer = alloc.transfer_buffer;
  src.offset = alloc.offset;
  src.pixels_per_row = static_cast<Uint32>(TEX_SIZE);
  src.rows_per_layer = static_cast<Uint32>(TEX_SIZE);

  SDL_GPUTextureRegion dst{};
  dst.texture = entry.texture.handle();
  dst.mip_level = 0u;
  dst.layer = 0u;
  dst.x = 0u;
  dst.y = 0u;
  dst.z = 0u;
  dst.w = static_cast<Uint32>(TEX_SIZE);
  dst.h = static_cast<Uint32>(TEX_SIZE);
  dst.d = 1u;

  SDL_UploadToGPUTexture(copy_pass, &src, &dst, false);
  return true;
}

bool MinimapOverviewCache::uploadOverviewRect(SDL_GPUCopyPass *copy_pass,
                                              GpuStagingRing &staging,
                                              SDL_GPUTexture *texture,
                                              int32_t dst_x, int32_t dst_y,
                                              const uint8_t *data) const {
  if (copy_pass == nullptr || texture == nullptr || data == nullptr) {
    return false;
  }

  constexpr uint32_t kSrcRowBytes = static_cast<uint32_t>(TEXELS_PER_CHUNK);
  constexpr uint32_t kDstRowBytes = 256u; // D3D12 texture row pitch alignment
  constexpr uint32_t kTotalBytes =
      kDstRowBytes * static_cast<uint32_t>(TEXELS_PER_CHUNK);

  const GpuStagingRing::Allocation alloc = staging.allocate(kTotalBytes, 512u);
  if (!alloc.isValid()) {
    return false;
  }

  auto *dst_ptr = static_cast<uint8_t *>(alloc.cpu_ptr);
  for (uint32_t row = 0u; row < static_cast<uint32_t>(TEXELS_PER_CHUNK);
       ++row) {
    std::memcpy(dst_ptr + static_cast<size_t>(row) * kDstRowBytes,
                data + static_cast<size_t>(row) * kSrcRowBytes, kSrcRowBytes);
  }
  staging.unmapAll();

  SDL_GPUTextureTransferInfo src{};
  src.transfer_buffer = alloc.transfer_buffer;
  src.offset = alloc.offset;
  src.pixels_per_row = kDstRowBytes;
  src.rows_per_layer = static_cast<Uint32>(TEXELS_PER_CHUNK);

  SDL_GPUTextureRegion dst{};
  dst.texture = texture;
  dst.mip_level = 0u;
  dst.layer = 0u;
  dst.x = static_cast<Uint32>(dst_x);
  dst.y = static_cast<Uint32>(dst_y);
  dst.z = 0u;
  dst.w = static_cast<Uint32>(TEXELS_PER_CHUNK);
  dst.h = static_cast<Uint32>(TEXELS_PER_CHUNK);
  dst.d = 1u;

  SDL_UploadToGPUTexture(copy_pass, &src, &dst, false);
  return true;
}

void MinimapOverviewCache::buildChunkOverview(
    const Domain::Chunk &chunk, const Services::ClientDataService *client_data,
    std::array<uint8_t, 16> &out_texels) {
  tile_colors_.fill(0);
  chunk.forEachTileWithCoords([&](const Domain::Tile *tile, int lx, int ly) {
    if (!tile) {
      return;
    }
    tile_colors_[static_cast<size_t>(ly) * CHUNK_SIZE + lx] =
        Services::resolveTileMinimapColor(*tile, client_data);
  });

  std::array<uint8_t, 216> counts{};
  std::array<uint8_t, 64> used{};

  for (int by = 0; by < TEXELS_PER_CHUNK; ++by) {
    for (int bx = 0; bx < TEXELS_PER_CHUNK; ++bx) {
      size_t used_count = 0;
      uint8_t best_color = 0;
      uint8_t best_count = 0;

      const int y0 = by * BLOCK_TILES;
      const int x0 = bx * BLOCK_TILES;
      for (int ty = 0; ty < BLOCK_TILES; ++ty) {
        const size_t row = static_cast<size_t>(y0 + ty) * CHUNK_SIZE + x0;
        for (int tx = 0; tx < BLOCK_TILES; ++tx) {
          const uint8_t c = tile_colors_[row + tx];
          if (!Domain::MinimapColorTable::isVisible(c)) {
            continue;
          }
          if (counts[c] == 0) {
            used[used_count++] = c;
          }
          const uint8_t next = ++counts[c];
          if (next > best_count) {
            best_count = next;
            best_color = c;
          }
        }
      }

      for (size_t i = 0; i < used_count; ++i) {
        counts[used[i]] = 0;
      }
      out_texels[static_cast<size_t>(by) * TEXELS_PER_CHUNK + bx] = best_color;
    }
  }
}

void MinimapOverviewCache::syncChunkUploads(
    SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging, PageEntry &entry,
    const std::vector<Domain::Chunk *> &chunks, int32_t page_wx0,
    int32_t page_wy0, const Services::ClientDataService *client_data) {
  if (seen_slot_.size() != static_cast<size_t>(CHUNKS_PER_PAGE)) {
    seen_slot_.assign(static_cast<size_t>(CHUNKS_PER_PAGE), 0);
  } else {
    std::fill(seen_slot_.begin(), seen_slot_.end(), static_cast<uint8_t>(0));
  }

  SDL_GPUTexture *tex = entry.texture.handle();
  if (tex == nullptr || copy_pass == nullptr) {
    return;
  }

  std::array<uint8_t, 16> ov_buf{};
  for (const Domain::Chunk *chunk : chunks) {
    if (!chunk) {
      continue;
    }
    const int32_t local_cx = (chunk->world_x - page_wx0) / CHUNK_SIZE;
    const int32_t local_cy = (chunk->world_y - page_wy0) / CHUNK_SIZE;
    if (local_cx < 0 || local_cx >= CHUNKS_PER_PAGE_SIDE || local_cy < 0 ||
        local_cy >= CHUNKS_PER_PAGE_SIDE) {
      continue;
    }

    const int slot = local_cy * CHUNKS_PER_PAGE_SIDE + local_cx;
    seen_slot_[slot] = 1;

    const uint32_t ver = chunk->getContentVersion();
    const bool has_tiles = chunk->getNonEmptyCount() > 0;
    if (entry.chunk_versions[slot] == ver &&
        entry.chunk_nonempty[slot] == static_cast<uint8_t>(has_tiles)) {
      continue;
    }

    if (!has_tiles) {
      if (uploadOverviewRect(copy_pass, staging, tex,
                             local_cx * TEXELS_PER_CHUNK,
                             local_cy * TEXELS_PER_CHUNK,
                             zeros_chunk_.data())) {
        entry.chunk_versions[slot] = ver;
        entry.chunk_nonempty[slot] = 0;
      }
      continue;
    }

    buildChunkOverview(*chunk, client_data, ov_buf);
    if (uploadOverviewRect(copy_pass, staging, tex,
                           local_cx * TEXELS_PER_CHUNK,
                           local_cy * TEXELS_PER_CHUNK, ov_buf.data())) {
      entry.chunk_versions[slot] = ver;
      entry.chunk_nonempty[slot] = 1;
    }
  }

  for (int slot = 0; slot < CHUNKS_PER_PAGE; ++slot) {
    if (seen_slot_[slot] || entry.chunk_nonempty[slot] == 0) {
      continue;
    }
    const int local_cx = slot % CHUNKS_PER_PAGE_SIDE;
    const int local_cy = slot / CHUNKS_PER_PAGE_SIDE;
    if (uploadOverviewRect(copy_pass, staging, tex, local_cx * TEXELS_PER_CHUNK,
                           local_cy * TEXELS_PER_CHUNK, zeros_chunk_.data())) {
      entry.chunk_versions[slot] = kUnseenVersion;
      entry.chunk_nonempty[slot] = 0;
    }
  }
}

SDL_GPUTexture *MinimapOverviewCache::syncAndGetPage(
    SDL_GPUDevice *device, SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
    const Domain::ChunkedMap &map,
    const Services::ClientDataService *client_data, uint64_t map_key,
    int16_t floor, int32_t page_x, int32_t page_y, bool allow_dirty_refresh) {
  if (device == nullptr) {
    return nullptr;
  }
  if (device_ != device) {
    clear();
    device_ = device;
  }

  const PageKey key{map_key, floor, page_x, page_y};
  const int32_t page_wx0 = page_x * WORLD_PAGE_SIZE;
  const int32_t page_wy0 = page_y * WORLD_PAGE_SIZE;

  auto it = entries_.find(key);
  if (it != entries_.end()) {
    touchLru(it->second, key);
    if (!allow_dirty_refresh || copy_pass == nullptr) {
      return it->second.texture.handle();
    }
    scratch_chunks_.clear();
    map.getVisibleChunks(page_wx0, page_wy0, page_wx0 + WORLD_PAGE_SIZE - 1,
                         page_wy0 + WORLD_PAGE_SIZE - 1, floor,
                         scratch_chunks_);
    syncChunkUploads(copy_pass, staging, it->second, scratch_chunks_, page_wx0,
                     page_wy0, client_data);
    return it->second.texture.handle();
  }

  if (copy_pass == nullptr) {
    return nullptr;
  }

  scratch_chunks_.clear();
  map.getVisibleChunks(page_wx0, page_wy0, page_wx0 + WORLD_PAGE_SIZE - 1,
                       page_wy0 + WORLD_PAGE_SIZE - 1, floor, scratch_chunks_);

  bool any_nonempty = false;
  for (const Domain::Chunk *c : scratch_chunks_) {
    if (c && c->getNonEmptyCount() > 0) {
      any_nonempty = true;
      break;
    }
  }
  if (!any_nonempty) {
    return nullptr;
  }

  lru_order_.push_front(key);
  auto [ins_it, inserted] = entries_.emplace(key, PageEntry{});
  (void)inserted;
  PageEntry &entry = ins_it->second;
  entry.chunk_versions.assign(static_cast<size_t>(CHUNKS_PER_PAGE),
                              kUnseenVersion);
  entry.chunk_nonempty.assign(static_cast<size_t>(CHUNKS_PER_PAGE), 0);
  entry.lru_it = lru_order_.begin();

  if (!buildAndUploadNewPage(device, copy_pass, staging, entry, scratch_chunks_,
                             page_wx0, page_wy0, client_data)) {
    lru_order_.erase(entry.lru_it);
    entries_.erase(ins_it);
    return nullptr;
  }
  evictIfNeeded();
  return entry.texture.handle();
}

SDL_GPUTexture *MinimapOverviewCache::syncAndGetPage(
    GpuDevice &device, SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
    const Domain::ChunkedMap &map,
    const Services::ClientDataService *client_data, uint64_t map_key,
    int16_t floor, int32_t page_x, int32_t page_y, bool allow_dirty_refresh) {
  return syncAndGetPage(device.handle(), copy_pass, staging, map, client_data,
                        map_key, floor, page_x, page_y, allow_dirty_refresh);
}

SDL_GPUTexture *MinimapOverviewCache::syncAndGetPage(
    GpuDevice &device, const Domain::ChunkedMap &map,
    const Services::ClientDataService *client_data, uint64_t map_key,
    int16_t floor, int32_t page_x, int32_t page_y, bool allow_dirty_refresh) {
  SDL_GPUDevice *raw_dev = device.handle();
  if (raw_dev == nullptr) {
    return nullptr;
  }
  if (device_ == raw_dev && !allow_dirty_refresh) {
    const PageKey key{map_key, floor, page_x, page_y};
    if (auto it = entries_.find(key); it != entries_.end()) {
      touchLru(it->second, key);
      return it->second.texture.handle();
    }
  }

  GpuStagingRing staging;
  if (!staging.initialize(raw_dev, 512u * 1024u)) {
    return nullptr;
  }
  SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(raw_dev);
  if (cmd == nullptr) {
    spdlog::error("MinimapOverviewCache: SDL_AcquireGPUCommandBuffer failed: "
                  "{}",
                  SDL_GetError());
    return nullptr;
  }
  SDL_GPUCopyPass *copy_pass = SDL_BeginGPUCopyPass(cmd);
  if (copy_pass == nullptr) {
    SDL_CancelGPUCommandBuffer(cmd);
    return nullptr;
  }

  SDL_GPUTexture *result =
      syncAndGetPage(raw_dev, copy_pass, staging, map, client_data, map_key,
                     floor, page_x, page_y, allow_dirty_refresh);
  SDL_EndGPUCopyPass(copy_pass);
  staging.unmapAll();
  if (!SDL_SubmitGPUCommandBuffer(cmd)) {
    spdlog::error("MinimapOverviewCache: SDL_SubmitGPUCommandBuffer failed: {}",
                  SDL_GetError());
    return nullptr;
  }
  return result;
}

void MinimapOverviewCache::evictMap(uint64_t map_key) {
  for (auto it = entries_.begin(); it != entries_.end();) {
    if (it->first.map_key == map_key) {
      lru_order_.erase(it->second.lru_it);
      it = entries_.erase(it);
    } else {
      ++it;
    }
  }
}

void MinimapOverviewCache::clear() {
  entries_.clear();
  lru_order_.clear();
  device_ = nullptr;
}

} // namespace MapEditor::Rendering
