#include "Rendering/Minimap/MinimapPageCache.h"

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Services/Map/MinimapTileColor.h"
#include <SDL3/SDL_error.h>
#include <cstring>
#include <limits>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {

namespace {
constexpr uint32_t kUnseenVersion = std::numeric_limits<uint32_t>::max();
} // namespace

void MinimapPageCache::touchLru(PageEntry &entry, const PageKey &key) {
  lru_order_.erase(entry.lru_it);
  lru_order_.push_front(key);
  entry.lru_it = lru_order_.begin();
}

void MinimapPageCache::evictIfNeeded() {
  while (entries_.size() > MAX_PAGES && !lru_order_.empty()) {
    const PageKey oldest = lru_order_.back();
    lru_order_.pop_back();
    entries_.erase(oldest);
  }
}

bool MinimapPageCache::buildAndUploadNewPage(
    SDL_GPUDevice *device, SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
    PageEntry &entry, const std::vector<Domain::Chunk *> &chunks,
    int32_t page_wx0, int32_t page_wy0,
    const Services::ClientDataService *client_data) {
  if (device == nullptr || copy_pass == nullptr) {
    return false;
  }
  if (!entry.texture.create2D(device, static_cast<uint32_t>(PAGE_SIZE),
                              static_cast<uint32_t>(PAGE_SIZE),
                              SDL_GPU_TEXTUREFORMAT_R8_UNORM,
                              SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
    return false;
  }

  constexpr uint32_t kPageBytes =
      static_cast<uint32_t>(PAGE_SIZE) * static_cast<uint32_t>(PAGE_SIZE);
  page_buf_.assign(kPageBytes, 0u);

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

    const size_t base_x = static_cast<size_t>(local_cx) * CHUNK_SIZE;
    const size_t base_y = static_cast<size_t>(local_cy) * CHUNK_SIZE;
    chunk->forEachTileWithCoords(
        [&](const Domain::Tile *tile, int lx, int ly) {
          if (!tile) {
            return;
          }
          page_buf_[(base_y + static_cast<size_t>(ly)) * PAGE_SIZE + base_x +
                    static_cast<size_t>(lx)] =
              Services::resolveTileMinimapColor(*tile, client_data);
        });
  }

  const GpuStagingRing::Allocation alloc = staging.allocate(kPageBytes, 512u);
  if (!alloc.isValid()) {
    entry.texture.reset();
    return false;
  }
  std::memcpy(alloc.cpu_ptr, page_buf_.data(), kPageBytes);
  staging.unmapAll();

  SDL_GPUTextureTransferInfo src{};
  src.transfer_buffer = alloc.transfer_buffer;
  src.offset = alloc.offset;
  src.pixels_per_row = static_cast<Uint32>(PAGE_SIZE);
  src.rows_per_layer = static_cast<Uint32>(PAGE_SIZE);

  SDL_GPUTextureRegion dst{};
  dst.texture = entry.texture.handle();
  dst.mip_level = 0u;
  dst.layer = 0u;
  dst.x = 0u;
  dst.y = 0u;
  dst.z = 0u;
  dst.w = static_cast<Uint32>(PAGE_SIZE);
  dst.h = static_cast<Uint32>(PAGE_SIZE);
  dst.d = 1u;

  SDL_UploadToGPUTexture(copy_pass, &src, &dst, false);
  return true;
}

bool MinimapPageCache::uploadChunkRect(SDL_GPUCopyPass *copy_pass,
                                       GpuStagingRing &staging,
                                       SDL_GPUTexture *texture, int32_t dst_x,
                                       int32_t dst_y,
                                       const uint8_t *data) const {
  if (copy_pass == nullptr || texture == nullptr || data == nullptr) {
    return false;
  }

  constexpr uint32_t kSrcRowBytes = static_cast<uint32_t>(CHUNK_SIZE);
  constexpr uint32_t kDstRowBytes = 256u; // D3D12 texture row pitch alignment
  constexpr uint32_t kTotalBytes =
      kDstRowBytes * static_cast<uint32_t>(CHUNK_SIZE);

  const GpuStagingRing::Allocation alloc = staging.allocate(kTotalBytes, 512u);
  if (!alloc.isValid()) {
    return false;
  }

  auto *dst_ptr = static_cast<uint8_t *>(alloc.cpu_ptr);
  for (uint32_t row = 0u; row < static_cast<uint32_t>(CHUNK_SIZE); ++row) {
    std::memcpy(dst_ptr + static_cast<size_t>(row) * kDstRowBytes,
                data + static_cast<size_t>(row) * kSrcRowBytes, kSrcRowBytes);
  }
  staging.unmapAll();

  SDL_GPUTextureTransferInfo src{};
  src.transfer_buffer = alloc.transfer_buffer;
  src.offset = alloc.offset;
  src.pixels_per_row = kDstRowBytes;
  src.rows_per_layer = static_cast<Uint32>(CHUNK_SIZE);

  SDL_GPUTextureRegion dst{};
  dst.texture = texture;
  dst.mip_level = 0u;
  dst.layer = 0u;
  dst.x = static_cast<Uint32>(dst_x);
  dst.y = static_cast<Uint32>(dst_y);
  dst.z = 0u;
  dst.w = static_cast<Uint32>(CHUNK_SIZE);
  dst.h = static_cast<Uint32>(CHUNK_SIZE);
  dst.d = 1u;

  SDL_UploadToGPUTexture(copy_pass, &src, &dst, false);
  return true;
}

void MinimapPageCache::syncChunkUploads(
    SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging, PageEntry &entry,
    const std::vector<Domain::Chunk *> &chunks, int32_t page_wx0,
    int32_t page_wy0, const Services::ClientDataService *client_data) {
  seen_slot_.fill(0);
  SDL_GPUTexture *tex = entry.texture.handle();
  if (tex == nullptr || copy_pass == nullptr) {
    return;
  }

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
      if (uploadChunkRect(copy_pass, staging, tex, local_cx * CHUNK_SIZE,
                          local_cy * CHUNK_SIZE, zeros_chunk_.data())) {
        entry.chunk_versions[slot] = ver;
        entry.chunk_nonempty[slot] = 0;
      }
      continue;
    }

    chunk_buf_.fill(0);
    chunk->forEachTileWithCoords(
        [&](const Domain::Tile *tile, int lx, int ly) {
          if (!tile) {
            return;
          }
          chunk_buf_[static_cast<size_t>(ly) * CHUNK_SIZE + lx] =
              Services::resolveTileMinimapColor(*tile, client_data);
        });

    if (uploadChunkRect(copy_pass, staging, tex, local_cx * CHUNK_SIZE,
                        local_cy * CHUNK_SIZE, chunk_buf_.data())) {
      entry.chunk_versions[slot] = ver;
      entry.chunk_nonempty[slot] = 1;
    }
  }

  // Clear previously non-empty slots whose chunks were removed.
  for (int slot = 0; slot < CHUNKS_PER_PAGE; ++slot) {
    if (seen_slot_[slot] || entry.chunk_nonempty[slot] == 0) {
      continue;
    }
    const int local_cx = slot % CHUNKS_PER_PAGE_SIDE;
    const int local_cy = slot / CHUNKS_PER_PAGE_SIDE;
    if (uploadChunkRect(copy_pass, staging, tex, local_cx * CHUNK_SIZE,
                        local_cy * CHUNK_SIZE, zeros_chunk_.data())) {
      entry.chunk_versions[slot] = kUnseenVersion;
      entry.chunk_nonempty[slot] = 0;
    }
  }
}

SDL_GPUTexture *MinimapPageCache::syncAndGetPage(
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
  auto it = entries_.find(key);
  if (it != entries_.end()) {
    touchLru(it->second, key);
    if (!allow_dirty_refresh || copy_pass == nullptr) {
      return it->second.texture.handle();
    }
    const int32_t page_wx0 = page_x * PAGE_SIZE;
    const int32_t page_wy0 = page_y * PAGE_SIZE;
    scratch_chunks_.clear();
    map.getVisibleChunks(page_wx0, page_wy0, page_wx0 + PAGE_SIZE - 1,
                         page_wy0 + PAGE_SIZE - 1, floor, scratch_chunks_);
    syncChunkUploads(copy_pass, staging, it->second, scratch_chunks_, page_wx0,
                     page_wy0, client_data);
    return it->second.texture.handle();
  }

  if (copy_pass == nullptr) {
    return nullptr;
  }

  const int32_t page_wx0 = page_x * PAGE_SIZE;
  const int32_t page_wy0 = page_y * PAGE_SIZE;
  scratch_chunks_.clear();
  map.getVisibleChunks(page_wx0, page_wy0, page_wx0 + PAGE_SIZE - 1,
                       page_wy0 + PAGE_SIZE - 1, floor, scratch_chunks_);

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
  entry.chunk_versions.fill(kUnseenVersion);
  entry.chunk_nonempty.fill(0);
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

SDL_GPUTexture *MinimapPageCache::syncAndGetPage(
    GpuDevice &device, SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
    const Domain::ChunkedMap &map,
    const Services::ClientDataService *client_data, uint64_t map_key,
    int16_t floor, int32_t page_x, int32_t page_y, bool allow_dirty_refresh) {
  return syncAndGetPage(device.handle(), copy_pass, staging, map, client_data,
                        map_key, floor, page_x, page_y, allow_dirty_refresh);
}

SDL_GPUTexture *MinimapPageCache::syncAndGetPage(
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
    spdlog::error("MinimapPageCache: SDL_AcquireGPUCommandBuffer failed: {}",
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
    spdlog::error("MinimapPageCache: SDL_SubmitGPUCommandBuffer failed: {}",
                  SDL_GetError());
    return nullptr;
  }
  return result;
}

void MinimapPageCache::evictMap(uint64_t map_key) {
  for (auto it = entries_.begin(); it != entries_.end();) {
    if (it->first.map_key == map_key) {
      lru_order_.erase(it->second.lru_it);
      it = entries_.erase(it);
    } else {
      ++it;
    }
  }
}

void MinimapPageCache::clear() {
  entries_.clear();
  lru_order_.clear();
  device_ = nullptr;
}

} // namespace MapEditor::Rendering
