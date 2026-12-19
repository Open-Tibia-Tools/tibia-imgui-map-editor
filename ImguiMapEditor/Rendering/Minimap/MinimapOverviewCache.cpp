#include "MinimapOverviewCache.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/MinimapColorTable.h"
#include "Services/Map/MinimapTileColor.h"
#include <algorithm>
#include <limits>

namespace MapEditor {
namespace Rendering {

namespace {
constexpr uint32_t kUnseenVersion = std::numeric_limits<uint32_t>::max();
}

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

void MinimapOverviewCache::allocatePageTexture(PageEntry &entry) {
  if (zeros_page_.empty()) {
    zeros_page_.assign(static_cast<size_t>(TEX_SIZE) * TEX_SIZE, 0);
  }
  entry.texture.create();
  glBindTexture(GL_TEXTURE_2D, entry.texture.get());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);

  GLint prev_align = 4;
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &prev_align);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R8UI, TEX_SIZE, TEX_SIZE, 0, GL_RED_INTEGER,
               GL_UNSIGNED_BYTE, zeros_page_.data());
  glPixelStorei(GL_UNPACK_ALIGNMENT, prev_align);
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
    PageEntry &entry, const std::vector<Domain::Chunk *> &chunks,
    int32_t page_wx0, int32_t page_wy0,
    const Services::ClientDataService *client_data) {
  if (seen_slot_.size() != static_cast<size_t>(CHUNKS_PER_PAGE)) {
    seen_slot_.assign(static_cast<size_t>(CHUNKS_PER_PAGE), 0);
  } else {
    std::fill(seen_slot_.begin(), seen_slot_.end(), static_cast<uint8_t>(0));
  }

  GLint prev_align = 4;
  bool bound = false;
  auto ensureBound = [&]() {
    if (!bound) {
      glGetIntegerv(GL_UNPACK_ALIGNMENT, &prev_align);
      glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
      glBindTexture(GL_TEXTURE_2D, entry.texture.get());
      bound = true;
    }
  };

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

    ensureBound();
    if (!has_tiles) {
      glTexSubImage2D(GL_TEXTURE_2D, 0, local_cx * TEXELS_PER_CHUNK,
                      local_cy * TEXELS_PER_CHUNK, TEXELS_PER_CHUNK,
                      TEXELS_PER_CHUNK, GL_RED_INTEGER, GL_UNSIGNED_BYTE,
                      zeros_chunk_.data());
      entry.chunk_versions[slot] = ver;
      entry.chunk_nonempty[slot] = 0;
      continue;
    }

    buildChunkOverview(*chunk, client_data, ov_buf);
    glTexSubImage2D(GL_TEXTURE_2D, 0, local_cx * TEXELS_PER_CHUNK,
                    local_cy * TEXELS_PER_CHUNK, TEXELS_PER_CHUNK,
                    TEXELS_PER_CHUNK, GL_RED_INTEGER, GL_UNSIGNED_BYTE,
                    ov_buf.data());
    entry.chunk_versions[slot] = ver;
    entry.chunk_nonempty[slot] = 1;
  }

  for (int slot = 0; slot < CHUNKS_PER_PAGE; ++slot) {
    if (seen_slot_[slot] || entry.chunk_nonempty[slot] == 0) {
      continue;
    }
    ensureBound();
    const int local_cx = slot % CHUNKS_PER_PAGE_SIDE;
    const int local_cy = slot / CHUNKS_PER_PAGE_SIDE;
    glTexSubImage2D(GL_TEXTURE_2D, 0, local_cx * TEXELS_PER_CHUNK,
                    local_cy * TEXELS_PER_CHUNK, TEXELS_PER_CHUNK,
                    TEXELS_PER_CHUNK, GL_RED_INTEGER, GL_UNSIGNED_BYTE,
                    zeros_chunk_.data());
    entry.chunk_versions[slot] = kUnseenVersion;
    entry.chunk_nonempty[slot] = 0;
  }

  if (bound) {
    glPixelStorei(GL_UNPACK_ALIGNMENT, prev_align);
  }
}

GLuint MinimapOverviewCache::syncAndGetPage(
    const Domain::ChunkedMap &map,
    const Services::ClientDataService *client_data, uint64_t map_key,
    int16_t floor, int32_t page_x, int32_t page_y, bool allow_dirty_refresh) {
  const PageKey key{map_key, floor, page_x, page_y};
  const int32_t page_wx0 = page_x * WORLD_PAGE_SIZE;
  const int32_t page_wy0 = page_y * WORLD_PAGE_SIZE;

  auto it = entries_.find(key);
  if (it != entries_.end()) {
    touchLru(it->second, key);
    if (!allow_dirty_refresh) {
      return it->second.texture.get();
    }
    scratch_chunks_.clear();
    map.getVisibleChunks(page_wx0, page_wy0, page_wx0 + WORLD_PAGE_SIZE - 1,
                         page_wy0 + WORLD_PAGE_SIZE - 1, floor,
                         scratch_chunks_);
    syncChunkUploads(it->second, scratch_chunks_, page_wx0, page_wy0,
                     client_data);
    return it->second.texture.get();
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
    return 0;
  }

  lru_order_.push_front(key);
  auto [ins_it, inserted] = entries_.emplace(key, PageEntry{});
  (void)inserted;
  PageEntry &entry = ins_it->second;
  entry.chunk_versions.assign(static_cast<size_t>(CHUNKS_PER_PAGE),
                              kUnseenVersion);
  entry.chunk_nonempty.assign(static_cast<size_t>(CHUNKS_PER_PAGE), 0);
  entry.lru_it = lru_order_.begin();

  allocatePageTexture(entry);
  syncChunkUploads(entry, scratch_chunks_, page_wx0, page_wy0, client_data);
  evictIfNeeded();
  return entry.texture.get();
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
}

} // namespace Rendering
} // namespace MapEditor
