#include "Rendering/Minimap/MinimapPageCache.h"

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Services/Map/MinimapTileColor.h"
#include <cstdint>
#include <limits>

namespace MapEditor::Rendering {

namespace {

constexpr uint32_t kUnseenVersion = std::numeric_limits<uint32_t>::max();
constexpr int32_t kFlatPagesPerSide =
    Domain::ChunkedFloor::FLAT_CHUNK_LIMIT /
    MinimapPageCache::CHUNKS_PER_PAGE_SIDE; // 128

[[nodiscard]] constexpr bool isFlatPage(int32_t page_x,
                                        int32_t page_y) noexcept {
  return page_x >= 0 && page_x < kFlatPagesPerSide && page_y >= 0 &&
         page_y < kFlatPagesPerSide;
}

} // namespace

void MinimapPageCache::beginUploadBatch() {
  pending_slots_.clear();
  pending_pages_.clear();
}

void MinimapPageCache::commitUploadBatch() {
  for (const PendingPageCommit &pc : pending_pages_) {
    PageEntry *entry = table_.find(pc.key);
    if (!entry) {
      continue;
    }
    if (!pc.newly_created) {
      for (size_t i = pc.slot_begin; i < pc.slot_end; ++i) {
        const PendingSlotCommit &sc = pending_slots_[i];
        entry->chunk_versions[sc.slot] = sc.version;
        entry->chunk_nonempty[sc.slot] = sc.nonempty;
      }
    }
    if (pc.all_slots_staged) {
      entry->synced_floor_version = pc.floor_version;
      if (pc.flat_page) {
        entry->synced_superchunk_version = pc.superchunk_version;
      } else {
        entry->synced_overflow_version = pc.overflow_version;
      }
    }
    entry->pending_in_batch = false;
  }
  pending_slots_.clear();
  pending_pages_.clear();
  table_.evictIfNeeded();
}

void MinimapPageCache::abortUploadBatch() {
  for (const PendingPageCommit &pc : pending_pages_) {
    if (pc.newly_created) {
      table_.erase(pc.key);
    } else if (PageEntry *entry = table_.find(pc.key)) {
      entry->pending_in_batch = false;
    }
  }
  pending_slots_.clear();
  pending_pages_.clear();
}

bool MinimapPageCache::buildAndUploadNewPage(
    SDL_GPUDevice *device, GpuStagingRing &staging,
    std::vector<PendingMinimapTextureUpload> &out_uploads, PageEntry &entry,
    const std::vector<Domain::Chunk *> &chunks, int32_t page_wx0,
    int32_t page_wy0, const Services::ClientDataService *client_data) {
  if (device == nullptr) {
    return false;
  }
  if (!entry.texture.create2D(device, static_cast<uint32_t>(PAGE_SIZE),
                              static_cast<uint32_t>(PAGE_SIZE),
                              SDL_GPU_TEXTUREFORMAT_R8_UNORM,
                              SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
    return false;
  }

  constexpr size_t kPageBytes =
      static_cast<size_t>(PAGE_SIZE) * static_cast<size_t>(PAGE_SIZE);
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

    const auto slot_idx =
        static_cast<size_t>(local_cy * CHUNKS_PER_PAGE_SIDE + local_cx);
    const uint32_t ver = chunk->getContentVersion();
    const bool has_tiles = chunk->getNonEmptyCount() > 0;
    entry.chunk_versions[slot_idx] = ver;
    entry.chunk_nonempty[slot_idx] = static_cast<uint8_t>(has_tiles);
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

  if (!stageAlignedR8TextureRect(staging, out_uploads, entry.texture.handle(),
                                 0u, 0u, static_cast<uint32_t>(PAGE_SIZE),
                                 static_cast<uint32_t>(PAGE_SIZE),
                                 page_buf_.data(),
                                 static_cast<size_t>(PAGE_SIZE))) {
    entry.texture.reset();
    return false;
  }
  return true;
}

bool MinimapPageCache::stageChunkUploads(
    GpuStagingRing &staging,
    std::vector<PendingMinimapTextureUpload> &out_uploads,
    const PageEntry &entry, const std::vector<Domain::Chunk *> &chunks,
    int32_t page_wx0, int32_t page_wy0,
    const Services::ClientDataService *client_data) {
  seen_slot_.fill(0);
  SDL_GPUTexture *tex = entry.texture.handle();
  if (tex == nullptr) {
    return false;
  }

  bool all_succeeded = true;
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
    const auto slot_idx = static_cast<size_t>(slot);
    seen_slot_[slot_idx] = 1;

    const uint32_t ver = chunk->getContentVersion();
    const bool has_tiles = chunk->getNonEmptyCount() > 0;
    if (entry.chunk_versions[slot_idx] == ver &&
        entry.chunk_nonempty[slot_idx] == static_cast<uint8_t>(has_tiles)) {
      continue;
    }

    const uint8_t *src = zeros_chunk_.data();
    if (has_tiles) {
      chunk_buf_.fill(0);
      chunk->forEachTileWithCoords(
          [&](const Domain::Tile *tile, int lx, int ly) {
            if (!tile) {
              return;
            }
            chunk_buf_[static_cast<size_t>(ly) * CHUNK_SIZE +
                       static_cast<size_t>(lx)] =
                Services::resolveTileMinimapColor(*tile, client_data);
          });
      src = chunk_buf_.data();
    }

    if (stageAlignedR8TextureRect(
            staging, out_uploads, tex,
            static_cast<uint32_t>(local_cx * CHUNK_SIZE),
            static_cast<uint32_t>(local_cy * CHUNK_SIZE),
            static_cast<uint32_t>(CHUNK_SIZE),
            static_cast<uint32_t>(CHUNK_SIZE), src,
            static_cast<size_t>(CHUNK_SIZE))) {
      pending_slots_.push_back(PendingSlotCommit{
          .slot = static_cast<uint16_t>(slot),
          .version = ver,
          .nonempty = static_cast<uint8_t>(has_tiles),
      });
    } else {
      all_succeeded = false;
    }
  }

  for (int slot = 0; slot < CHUNKS_PER_PAGE; ++slot) {
    const auto slot_idx = static_cast<size_t>(slot);
    if (seen_slot_[slot_idx] || entry.chunk_nonempty[slot_idx] == 0) {
      continue;
    }
    const int local_cx = slot % CHUNKS_PER_PAGE_SIDE;
    const int local_cy = slot / CHUNKS_PER_PAGE_SIDE;
    if (stageAlignedR8TextureRect(
            staging, out_uploads, tex,
            static_cast<uint32_t>(local_cx * CHUNK_SIZE),
            static_cast<uint32_t>(local_cy * CHUNK_SIZE),
            static_cast<uint32_t>(CHUNK_SIZE),
            static_cast<uint32_t>(CHUNK_SIZE), zeros_chunk_.data(),
            static_cast<size_t>(CHUNK_SIZE))) {
      pending_slots_.push_back(PendingSlotCommit{
          .slot = static_cast<uint16_t>(slot),
          .version = kUnseenVersion,
          .nonempty = 0u,
      });
    } else {
      all_succeeded = false;
    }
  }

  return all_succeeded;
}

SDL_GPUTexture *MinimapPageCache::syncAndGetPage(
    GpuDevice *device, GpuStagingRing &staging,
    std::vector<PendingMinimapTextureUpload> &out_uploads,
    const Domain::ChunkedMap &map,
    const Services::ClientDataService *client_data, uint64_t map_key,
    uint64_t client_key, int16_t floor, int32_t page_x, int32_t page_y,
    bool allow_dirty_refresh, bool &inout_all_staged) {
  if (device == nullptr || !device->isValid()) {
    inout_all_staged = false;
    return nullptr;
  }
  table_.bindDevice(device);

  const MinimapPageKey key{map_key, client_key, floor, page_x, page_y};
  const bool flat_page = isFlatPage(page_x, page_y);

  if (PageEntry *entry = table_.find(key)) {
    table_.touch(*entry, key);
    if (!allow_dirty_refresh || entry->pending_in_batch) {
      return entry->texture.handle();
    }

    const uint64_t floor_ver = map.getFloorContentVersion(floor);
    if (entry->synced_floor_version == floor_ver) {
      return entry->texture.handle();
    }

    const uint64_t sc_ver =
        flat_page
            ? map.getSuperchunkContentVersion(page_x >> 1, page_y >> 1, floor)
            : 0u;
    const uint64_t ov_ver =
        flat_page ? 0u : map.getFloorOverflowContentVersion(floor);
    if ((flat_page && entry->synced_superchunk_version == sc_ver) ||
        (!flat_page && entry->synced_overflow_version == ov_ver)) {
      entry->synced_floor_version = floor_ver;
      return entry->texture.handle();
    }

    const int32_t page_wx0 = page_x * PAGE_SIZE;
    const int32_t page_wy0 = page_y * PAGE_SIZE;
    scratch_chunks_.clear();
    map.getVisibleChunks(page_wx0, page_wy0, page_wx0 + PAGE_SIZE - 1,
                         page_wy0 + PAGE_SIZE - 1, floor, scratch_chunks_);

    const size_t slot_begin = pending_slots_.size();
    const bool all_ok =
        stageChunkUploads(staging, out_uploads, *entry, scratch_chunks_,
                          page_wx0, page_wy0, client_data);
    if (!all_ok) {
      inout_all_staged = false;
    }
    entry->pending_in_batch = true;
    pending_pages_.push_back(PendingPageCommit{
        .key = key,
        .slot_begin = slot_begin,
        .slot_end = pending_slots_.size(),
        .floor_version = floor_ver,
        .superchunk_version = sc_ver,
        .overflow_version = ov_ver,
        .flat_page = flat_page,
        .newly_created = false,
        .all_slots_staged = all_ok,
    });
    return entry->texture.handle();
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

  PageEntry &entry = table_.emplaceFront(key);
  entry.chunk_versions.fill(kUnseenVersion);
  entry.chunk_nonempty.fill(0);

  if (!buildAndUploadNewPage(device->handle(), staging, out_uploads, entry,
                             scratch_chunks_, page_wx0, page_wy0,
                             client_data)) {
    table_.erase(key);
    inout_all_staged = false;
    return nullptr;
  }

  entry.pending_in_batch = true;
  pending_pages_.push_back(PendingPageCommit{
      .key = key,
      .slot_begin = 0u,
      .slot_end = 0u,
      .floor_version = map.getFloorContentVersion(floor),
      .superchunk_version =
          flat_page
              ? map.getSuperchunkContentVersion(page_x >> 1, page_y >> 1, floor)
              : 0u,
      .overflow_version =
          flat_page ? 0u : map.getFloorOverflowContentVersion(floor),
      .flat_page = flat_page,
      .newly_created = true,
      .all_slots_staged = true,
  });
  return entry.texture.handle();
}

void MinimapPageCache::evictMap(uint64_t map_key) {
  table_.evictMap(map_key);
}

void MinimapPageCache::clear() {
  pending_slots_.clear();
  pending_pages_.clear();
  table_.clear();
}

} // namespace MapEditor::Rendering
