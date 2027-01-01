#include "Rendering/Minimap/MinimapOverviewCache.h"

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/MinimapColorTable.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Services/Map/MinimapTileColor.h"
#include <algorithm>
#include <cstring>
#include <limits>

namespace MapEditor::Rendering {

namespace {

constexpr uint32_t kUnseenOverviewVersion = std::numeric_limits<uint32_t>::max();
constexpr int32_t kSuperchunksPerPageSide =
    MinimapOverviewCache::CHUNKS_PER_PAGE_SIDE /
    Domain::ChunkedFloor::SUPERCHUNK_DIM; // 4
constexpr int32_t kSuperchunkWorldSpan =
    Domain::ChunkedFloor::SUPERCHUNK_DIM *
    MinimapOverviewCache::CHUNK_SIZE; // 1024
constexpr int32_t kFlatOverviewPagesPerSide =
    Domain::ChunkedFloor::FLAT_CHUNK_LIMIT /
    MinimapOverviewCache::CHUNKS_PER_PAGE_SIDE; // 16

[[nodiscard]] constexpr bool isFlatOverviewPage(int32_t page_x,
                                                int32_t page_y) noexcept {
  return page_x >= 0 && page_x < kFlatOverviewPagesPerSide && page_y >= 0 &&
         page_y < kFlatOverviewPagesPerSide;
}

void snapshotSuperchunkVersions(
    const Domain::ChunkedMap &map, int16_t floor, int32_t page_x,
    int32_t page_y, std::array<uint64_t, 16> &out_versions) noexcept {
  if (!isFlatOverviewPage(page_x, page_y)) {
    out_versions.fill(0u);
    return;
  }
  for (int32_t sy = 0; sy < kSuperchunksPerPageSide; ++sy) {
    for (int32_t sx = 0; sx < kSuperchunksPerPageSide; ++sx) {
      out_versions[static_cast<size_t>(sy * kSuperchunksPerPageSide + sx)] =
          map.getSuperchunkContentVersion(page_x * kSuperchunksPerPageSide + sx,
                                          page_y * kSuperchunksPerPageSide + sy,
                                          floor);
    }
  }
}

} // namespace

void MinimapOverviewCache::beginUploadBatch() {
  pending_slots_.clear();
  pending_pages_.clear();
}

void MinimapOverviewCache::commitUploadBatch() {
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
    if (pc.flat_page) {
      if (pc.newly_created) {
        entry->synced_superchunk_versions = pc.superchunk_versions;
      } else {
        for (size_t s = 0; s < 16u; ++s) {
          if ((pc.superchunk_commit_mask & (1u << s)) != 0u) {
            entry->synced_superchunk_versions[s] = pc.superchunk_versions[s];
          }
        }
      }
    } else if (pc.all_slots_staged) {
      entry->synced_overflow_version = pc.overflow_version;
    }
    if (pc.all_slots_staged) {
      entry->synced_floor_version = pc.floor_version;
    }
    entry->pending_in_batch = false;
  }
  pending_slots_.clear();
  pending_pages_.clear();
  table_.evictIfNeeded();
}

void MinimapOverviewCache::abortUploadBatch() {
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

bool MinimapOverviewCache::buildAndUploadNewPage(
    SDL_GPUDevice *device, GpuStagingRing &staging,
    std::vector<PendingMinimapTextureUpload> &out_uploads, PageEntry &entry,
    const std::vector<Domain::Chunk *> &chunks, int32_t page_wx0,
    int32_t page_wy0, const Services::ClientDataService *client_data) {
  if (device == nullptr) {
    return false;
  }
  if (!entry.texture.create2D(device, static_cast<uint32_t>(TEX_SIZE),
                              static_cast<uint32_t>(TEX_SIZE),
                              SDL_GPU_TEXTUREFORMAT_R8_UNORM,
                              SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
    return false;
  }

  constexpr size_t kTexBytes =
      static_cast<size_t>(TEX_SIZE) * static_cast<size_t>(TEX_SIZE);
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

    const auto slot_idx =
        static_cast<size_t>(local_cy * CHUNKS_PER_PAGE_SIDE + local_cx);
    const uint32_t ver = chunk->getContentVersion();
    const bool has_tiles = chunk->getNonEmptyCount() > 0;
    entry.chunk_versions[slot_idx] = ver;
    entry.chunk_nonempty[slot_idx] = static_cast<uint8_t>(has_tiles);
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

  if (!stageAlignedR8TextureRect(staging, out_uploads, entry.texture.handle(),
                                 0u, 0u, static_cast<uint32_t>(TEX_SIZE),
                                 static_cast<uint32_t>(TEX_SIZE),
                                 page_buf_.data(),
                                 static_cast<size_t>(TEX_SIZE))) {
    entry.texture.reset();
    return false;
  }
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
    tile_colors_[static_cast<size_t>(ly) * CHUNK_SIZE +
                 static_cast<size_t>(lx)] =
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
        const size_t row =
            static_cast<size_t>(y0 + ty) * CHUNK_SIZE + static_cast<size_t>(x0);
        for (int tx = 0; tx < BLOCK_TILES; ++tx) {
          const uint8_t c = tile_colors_[row + static_cast<size_t>(tx)];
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
      out_texels[static_cast<size_t>(by) * TEXELS_PER_CHUNK +
                 static_cast<size_t>(bx)] = best_color;
    }
  }
}

bool MinimapOverviewCache::stageChunkSubBlock(
    GpuStagingRing &staging,
    std::vector<PendingMinimapTextureUpload> &out_uploads,
    const PageEntry &entry, const std::vector<Domain::Chunk *> &chunks,
    int32_t page_wx0, int32_t page_wy0, int32_t cx0, int32_t cy0, int32_t cx1,
    int32_t cy1, const Services::ClientDataService *client_data) {
  SDL_GPUTexture *tex = entry.texture.handle();
  if (tex == nullptr) {
    return false;
  }

  const int32_t block_w = cx1 - cx0;
  const int32_t block_h = cy1 - cy0;
  const size_t block_slots = static_cast<size_t>(block_w) * block_h;
  if (seen_slot_.size() < block_slots) {
    seen_slot_.assign(block_slots, 0u);
  } else {
    std::fill_n(seen_slot_.begin(), block_slots, static_cast<uint8_t>(0u));
  }

  bool all_succeeded = true;
  std::array<uint8_t, 16> ov_buf{};
  for (const Domain::Chunk *chunk : chunks) {
    if (!chunk) {
      continue;
    }
    const int32_t local_cx = (chunk->world_x - page_wx0) / CHUNK_SIZE;
    const int32_t local_cy = (chunk->world_y - page_wy0) / CHUNK_SIZE;
    if (local_cx < cx0 || local_cx >= cx1 || local_cy < cy0 ||
        local_cy >= cy1) {
      continue;
    }

    const size_t seen_idx =
        static_cast<size_t>(local_cy - cy0) * block_w + (local_cx - cx0);
    seen_slot_[seen_idx] = 1u;

    const auto slot_idx =
        static_cast<size_t>(local_cy * CHUNKS_PER_PAGE_SIDE + local_cx);
    const uint32_t ver = chunk->getContentVersion();
    const bool has_tiles = chunk->getNonEmptyCount() > 0;
    if (entry.chunk_versions[slot_idx] == ver &&
        entry.chunk_nonempty[slot_idx] == static_cast<uint8_t>(has_tiles)) {
      continue;
    }

    const uint8_t *src = zeros_chunk_.data();
    if (has_tiles) {
      buildChunkOverview(*chunk, client_data, ov_buf);
      src = ov_buf.data();
    }

    if (stageAlignedR8TextureRect(
            staging, out_uploads, tex,
            static_cast<uint32_t>(local_cx * TEXELS_PER_CHUNK),
            static_cast<uint32_t>(local_cy * TEXELS_PER_CHUNK),
            static_cast<uint32_t>(TEXELS_PER_CHUNK),
            static_cast<uint32_t>(TEXELS_PER_CHUNK), src,
            static_cast<size_t>(TEXELS_PER_CHUNK))) {
      pending_slots_.push_back(PendingSlotCommit{
          .slot = static_cast<uint16_t>(slot_idx),
          .version = ver,
          .nonempty = static_cast<uint8_t>(has_tiles),
      });
    } else {
      all_succeeded = false;
    }
  }

  for (int32_t local_cy = cy0; local_cy < cy1; ++local_cy) {
    const size_t seen_row = static_cast<size_t>(local_cy - cy0) * block_w;
    const size_t slot_row = static_cast<size_t>(local_cy) * CHUNKS_PER_PAGE_SIDE;
    for (int32_t local_cx = cx0; local_cx < cx1; ++local_cx) {
      const size_t seen_idx = seen_row + static_cast<size_t>(local_cx - cx0);
      const size_t slot_idx = slot_row + static_cast<size_t>(local_cx);
      if (seen_slot_[seen_idx] || entry.chunk_nonempty[slot_idx] == 0) {
        continue;
      }
      if (stageAlignedR8TextureRect(
              staging, out_uploads, tex,
              static_cast<uint32_t>(local_cx * TEXELS_PER_CHUNK),
              static_cast<uint32_t>(local_cy * TEXELS_PER_CHUNK),
              static_cast<uint32_t>(TEXELS_PER_CHUNK),
              static_cast<uint32_t>(TEXELS_PER_CHUNK), zeros_chunk_.data(),
              static_cast<size_t>(TEXELS_PER_CHUNK))) {
        pending_slots_.push_back(PendingSlotCommit{
            .slot = static_cast<uint16_t>(slot_idx),
            .version = kUnseenOverviewVersion,
            .nonempty = 0u,
        });
      } else {
        all_succeeded = false;
      }
    }
  }

  return all_succeeded;
}

SDL_GPUTexture *MinimapOverviewCache::syncAndGetPage(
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
  const int32_t page_wx0 = page_x * WORLD_PAGE_SIZE;
  const int32_t page_wy0 = page_y * WORLD_PAGE_SIZE;
  const bool flat_page = isFlatOverviewPage(page_x, page_y);

  if (PageEntry *entry = table_.find(key)) {
    table_.touch(*entry, key);
    if (!allow_dirty_refresh || entry->pending_in_batch) {
      return entry->texture.handle();
    }

    const uint64_t floor_ver = map.getFloorContentVersion(floor);
    if (entry->synced_floor_version == floor_ver) {
      return entry->texture.handle();
    }

    if (flat_page) {
      const size_t slot_begin = pending_slots_.size();
      std::array<uint64_t, 16> next_sc_vers = entry->synced_superchunk_versions;
      uint16_t sc_commit_mask = 0u;
      bool any_sc_dirty = false;
      bool all_ok = true;

      for (int32_t sy = 0; sy < kSuperchunksPerPageSide; ++sy) {
        for (int32_t sx = 0; sx < kSuperchunksPerPageSide; ++sx) {
          const auto sc_slot =
              static_cast<size_t>(sy * kSuperchunksPerPageSide + sx);
          const int32_t sc_x = page_x * kSuperchunksPerPageSide + sx;
          const int32_t sc_y = page_y * kSuperchunksPerPageSide + sy;
          const uint64_t sc_ver =
              map.getSuperchunkContentVersion(sc_x, sc_y, floor);
          if (entry->synced_superchunk_versions[sc_slot] == sc_ver) {
            continue;
          }
          any_sc_dirty = true;
          const int32_t sc_wx0 = sc_x * kSuperchunkWorldSpan;
          const int32_t sc_wy0 = sc_y * kSuperchunkWorldSpan;
          scratch_chunks_.clear();
          map.getVisibleChunks(sc_wx0, sc_wy0, sc_wx0 + kSuperchunkWorldSpan - 1,
                               sc_wy0 + kSuperchunkWorldSpan - 1, floor,
                               scratch_chunks_);
          const int32_t cx0 = sx * Domain::ChunkedFloor::SUPERCHUNK_DIM;
          const int32_t cy0 = sy * Domain::ChunkedFloor::SUPERCHUNK_DIM;
          if (stageChunkSubBlock(staging, out_uploads, *entry, scratch_chunks_,
                                 page_wx0, page_wy0, cx0, cy0,
                                 cx0 + Domain::ChunkedFloor::SUPERCHUNK_DIM,
                                 cy0 + Domain::ChunkedFloor::SUPERCHUNK_DIM,
                                 client_data)) {
            next_sc_vers[sc_slot] = sc_ver;
            sc_commit_mask |= static_cast<uint16_t>(1u << sc_slot);
          } else {
            all_ok = false;
          }
        }
      }

      if (!any_sc_dirty) {
        entry->synced_floor_version = floor_ver;
        return entry->texture.handle();
      }
      if (!all_ok) {
        inout_all_staged = false;
      }
      entry->pending_in_batch = true;
      pending_pages_.push_back(PendingPageCommit{
          .key = key,
          .slot_begin = slot_begin,
          .slot_end = pending_slots_.size(),
          .floor_version = floor_ver,
          .overflow_version = 0u,
          .superchunk_versions = next_sc_vers,
          .superchunk_commit_mask = sc_commit_mask,
          .flat_page = true,
          .newly_created = false,
          .all_slots_staged = all_ok,
      });
      return entry->texture.handle();
    }

    const uint64_t ov_ver = map.getFloorOverflowContentVersion(floor);
    if (entry->synced_overflow_version == ov_ver) {
      entry->synced_floor_version = floor_ver;
      return entry->texture.handle();
    }

    scratch_chunks_.clear();
    map.getVisibleChunks(page_wx0, page_wy0, page_wx0 + WORLD_PAGE_SIZE - 1,
                         page_wy0 + WORLD_PAGE_SIZE - 1, floor,
                         scratch_chunks_);
    const size_t slot_begin = pending_slots_.size();
    const bool all_ok = stageChunkSubBlock(
        staging, out_uploads, *entry, scratch_chunks_, page_wx0, page_wy0, 0, 0,
        CHUNKS_PER_PAGE_SIDE, CHUNKS_PER_PAGE_SIDE, client_data);
    if (!all_ok) {
      inout_all_staged = false;
    }
    entry->pending_in_batch = true;
    pending_pages_.push_back(PendingPageCommit{
        .key = key,
        .slot_begin = slot_begin,
        .slot_end = pending_slots_.size(),
        .floor_version = floor_ver,
        .overflow_version = ov_ver,
        .superchunk_versions = {},
        .superchunk_commit_mask = 0u,
        .flat_page = false,
        .newly_created = false,
        .all_slots_staged = all_ok,
    });
    return entry->texture.handle();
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

  PageEntry &entry = table_.emplaceFront(key);
  entry.chunk_versions.assign(static_cast<size_t>(CHUNKS_PER_PAGE),
                              kUnseenOverviewVersion);
  entry.chunk_nonempty.assign(static_cast<size_t>(CHUNKS_PER_PAGE), 0);

  if (!buildAndUploadNewPage(device->handle(), staging, out_uploads, entry,
                             scratch_chunks_, page_wx0, page_wy0,
                             client_data)) {
    table_.erase(key);
    inout_all_staged = false;
    return nullptr;
  }

  std::array<uint64_t, 16> sc_vers{};
  snapshotSuperchunkVersions(map, floor, page_x, page_y, sc_vers);
  entry.pending_in_batch = true;
  pending_pages_.push_back(PendingPageCommit{
      .key = key,
      .slot_begin = 0u,
      .slot_end = 0u,
      .floor_version = map.getFloorContentVersion(floor),
      .overflow_version =
          flat_page ? 0u : map.getFloorOverflowContentVersion(floor),
      .superchunk_versions = sc_vers,
      .superchunk_commit_mask = 0xFFFFu,
      .flat_page = flat_page,
      .newly_created = true,
      .all_slots_staged = true,
  });
  return entry.texture.handle();
}

void MinimapOverviewCache::evictMap(uint64_t map_key) {
  table_.evictMap(map_key);
}

void MinimapOverviewCache::clear() {
  pending_slots_.clear();
  pending_pages_.clear();
  table_.clear();
}

} // namespace MapEditor::Rendering
