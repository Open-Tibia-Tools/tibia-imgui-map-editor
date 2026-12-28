#include "Presentation/Overlays/MissingGroundOverlay.h"

#include "Brushes/BrushRegistry.h"
#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/ITileOverrideProvider.h"
#include "Domain/Position.h"
#include "Domain/Zones/IZoneStore.h"
#include "Services/ClientDataService.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include <algorithm>
#include <bit>
#include <cstdint>

namespace MapEditor::Rendering {
namespace {

constexpr int32_t kDefaultMaxCoord = 65535;
constexpr size_t kInitialChunkBufferReserve = 512u;
constexpr size_t kInitialCandidateReserve = 1024u;

[[nodiscard]] constexpr uint64_t packChunkKey(int32_t cx, int32_t cy,
                                              int16_t floor) noexcept {
  return (static_cast<uint64_t>(static_cast<uint16_t>(floor)) << 48) |
         (static_cast<uint64_t>(static_cast<uint32_t>(cx) & 0xFFFFFFu) << 24) |
         static_cast<uint64_t>(static_cast<uint32_t>(cy) & 0xFFFFFFu);
}

[[nodiscard]] uint64_t
hashTownTemples(const std::vector<Domain::ChunkedMap::Town> &towns) noexcept {
  uint64_t h = 14695981039346656037ULL;
  constexpr uint64_t kPrime = 1099511628211ULL;
  h ^= static_cast<uint64_t>(towns.size());
  h *= kPrime;
  for (const auto &town : towns) {
    h ^= town.temple_position.pack();
    h *= kPrime;
  }
  return h;
}

} // namespace

void MissingGroundOverlay::invalidateCache() noexcept {
  classifier_.reset();
  cached_map_ = nullptr;
  cached_client_data_ = nullptr;
  cached_catalog_epoch_ = 0;
  cached_brush_registry_ = nullptr;
  cached_registry_epoch_ = 0;
  cached_towns_hash_ = 0;
  cached_zone_store_ = nullptr;
  cached_map_width_ = 0;
  cached_map_height_ = 0;
  cached_zone_store_non_empty_ = false;
  cached_zone_map_revision_ = 0;
  cached_zone_mutation_epoch_ = 0;
  clearChunkCache();
}

void MissingGroundOverlay::clearChunkCache() noexcept {
  chunk_masks_.clear();
  chunk_buffer_.clear();
  candidate_keys_.clear();
  candidate_chunks_.clear();
  override_chunks_.clear();
  override_positions_.clear();
}

void MissingGroundOverlay::ensureScratchCapacity() {
  if (scratch_reserved_) {
    return;
  }
  chunk_masks_.reserve(kMaxCachedChunks);
  chunk_buffer_.reserve(kInitialChunkBufferReserve);
  candidate_keys_.reserve(kInitialCandidateReserve);
  candidate_chunks_.reserve(kInitialCandidateReserve);
  override_chunks_.reserve(16);
  override_positions_.reserve(64);
  scratch_reserved_ = true;
}

void MissingGroundOverlay::syncClassifierAndInvalidation(
    const Domain::ChunkedMap &map,
    const Services::ClientDataService *client_data,
    const Brushes::BrushRegistry *brush_registry,
    uint64_t map_mutation_epoch) {
  const Domain::ItemDefinitionStore *item_store =
      client_data ? &client_data->getItemDefinitionStore() : nullptr;
  const uint64_t catalog_epoch =
      client_data ? client_data->getCatalogEpoch() : 0u;
  const uint64_t registry_epoch =
      brush_registry ? brush_registry->getMutationEpoch() : 0u;
  const uint64_t towns_hash = hashTownTemples(map.getTowns());
  const Domain::IZoneStore *zone_store = map.getZoneStore();
  const bool zone_store_non_empty =
      zone_store != nullptr && !zone_store->empty();
  const uint32_t map_revision = map.getRevision();
  const uint16_t map_width = map.getWidth();
  const uint16_t map_height = map.getHeight();

  const bool needs_full_prepare =
      !classifier_.isPreparedFor(item_store, brush_registry) ||
      cached_client_data_ != client_data ||
      cached_catalog_epoch_ != catalog_epoch ||
      cached_brush_registry_ != brush_registry ||
      cached_registry_epoch_ != registry_epoch;

  if (needs_full_prepare) {
    classifier_.prepare(map, item_store, brush_registry);
    chunk_masks_.clear();
    cached_map_ = &map;
    cached_client_data_ = client_data;
    cached_catalog_epoch_ = catalog_epoch;
    cached_brush_registry_ = brush_registry;
    cached_registry_epoch_ = registry_epoch;
    cached_towns_hash_ = towns_hash;
    cached_zone_store_ = zone_store;
    cached_map_width_ = map_width;
    cached_map_height_ = map_height;
    cached_zone_store_non_empty_ = zone_store_non_empty;
    cached_zone_map_revision_ = map_revision;
    cached_zone_mutation_epoch_ = map_mutation_epoch;
    return;
  }

  bool flush_masks = false;
  if (cached_map_ != &map || cached_towns_hash_ != towns_hash ||
      cached_zone_store_ != zone_store) {
    classifier_.refreshMapMetadata(map);
    cached_map_ = &map;
    cached_towns_hash_ = towns_hash;
    cached_zone_store_ = zone_store;
    flush_masks = true;
  }

  if (cached_map_width_ != map_width || cached_map_height_ != map_height) {
    cached_map_width_ = map_width;
    cached_map_height_ = map_height;
    flush_masks = true;
  }

  // IZoneStore edits do not bump Chunk::content_version_, so invalidate masks
  // whenever a non-empty zone store changes revision/epoch or transitions
  // between empty and non-empty.
  if (zone_store_non_empty != cached_zone_store_non_empty_ ||
      (zone_store_non_empty && (map_revision != cached_zone_map_revision_ ||
                                map_mutation_epoch !=
                                    cached_zone_mutation_epoch_))) {
    flush_masks = true;
  }
  cached_zone_store_non_empty_ = zone_store_non_empty;
  cached_zone_map_revision_ = map_revision;
  cached_zone_mutation_epoch_ = map_mutation_epoch;

  if (flush_masks) {
    chunk_masks_.clear();
  }
}

void MissingGroundOverlay::collectCandidateChunks(
    const Domain::ChunkedMap &map, int16_t floor, int32_t start_x,
    int32_t start_y, int32_t end_x, int32_t end_y, int32_t max_map_x,
    int32_t max_map_y) {
  chunk_buffer_.clear();
  const int32_t query_end_x = std::min(max_map_x, end_x + 1);
  const int32_t query_end_y = std::min(max_map_y, end_y + 1);
  map.getVisibleChunks(start_x, start_y, query_end_x, query_end_y, floor,
                       chunk_buffer_);

  candidate_keys_.clear();
  candidate_chunks_.clear();
  if (chunk_buffer_.empty()) {
    return;
  }

  const int32_t min_cx = start_x >> 5;
  const int32_t max_cx = end_x >> 5;
  const int32_t min_cy = start_y >> 5;
  const int32_t max_cy = end_y >> 5;

  auto tryAdd = [&](int32_t cx, int32_t cy) {
    if (cx < min_cx || cx > max_cx || cy < min_cy || cy > max_cy) {
      return;
    }
    const uint64_t key = packChunkKey(cx, cy, floor);
    if (candidate_keys_.insert(key)) {
      candidate_chunks_.push_back(ChunkCoord{.cx = cx, .cy = cy});
    }
  };

  for (const Domain::Chunk *chunk : chunk_buffer_) {
    if (!chunk || chunk->isEmpty()) {
      continue;
    }
    const int32_t pcx = chunk->world_x >> 5;
    const int32_t pcy = chunk->world_y >> 5;
    tryAdd(pcx, pcy);
    // Barriers on row 0 / col 0 of (pcx, pcy) can occlude upstream nullptr
    // voids on row 31 / col 31 of the adjacent NW/N/W chunks.
    tryAdd(pcx - 1, pcy);
    tryAdd(pcx, pcy - 1);
    tryAdd(pcx - 1, pcy - 1);
  }
}

const MissingGroundOverlay::CachedChunkMask &
MissingGroundOverlay::resolveChunkMask(const Domain::ChunkedMap &map,
                                       int32_t cx, int32_t cy, int16_t floor) {
  std::array<uint32_t, 9> versions{};
  uint16_t present_mask = 0;
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      const size_t idx = static_cast<size_t>((dy + 1) * 3 + (dx + 1));
      if (const Domain::Chunk *nb = map.getChunk(cx + dx, cy + dy, floor)) {
        versions[idx] = nb->getContentVersion();
        present_mask |= static_cast<uint16_t>(1u << idx);
      }
    }
  }

  const uint64_t key = packChunkKey(cx, cy, floor);
  CachedChunkMask *entry = chunk_masks_.find(key);
  if (entry == nullptr) {
    if (chunk_masks_.size() >= kMaxCachedChunks) {
      chunk_masks_.clear();
    }
    entry = chunk_masks_.tryEmplace(key).first;
  }

  if (!entry->initialized || entry->neighbor_present_mask != present_mask ||
      entry->neighbor_versions != versions) {
    entry->has_any =
        classifier_.evaluateChunkMask(map, cx, cy, floor, entry->words);
    entry->neighbor_versions = versions;
    entry->neighbor_present_mask = present_mask;
    entry->initialized = true;
  }
  return *entry;
}

void MissingGroundOverlay::renderChunkMask(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    int32_t cx, int32_t cy, int16_t floor, const CachedChunkMask &entry,
    int32_t start_x, int32_t start_y, int32_t end_x, int32_t end_y,
    float tile_px, float zoom,
    const Domain::ITileOverrideProvider *tile_overrides) const {
  const bool chunk_has_overrides =
      tile_overrides != nullptr &&
      tile_overrides->hasOverridesInChunk(cx, cy, floor);
  const int32_t base_wx = cx << 5;
  const int32_t base_wy = cy << 5;
  for (size_t word_idx = 0; word_idx < entry.words.size(); ++word_idx) {
    uint64_t word = entry.words[word_idx];
    while (word != 0u) {
      const uint32_t bit = static_cast<uint32_t>(
          (word_idx << 6) | static_cast<size_t>(std::countr_zero(word)));
      word &= (word - 1u);
      const int32_t wx = base_wx + static_cast<int32_t>(bit & 31u);
      const int32_t wy = base_wy + static_cast<int32_t>(bit >> 5);
      if (wx < start_x || wx > end_x || wy < start_y || wy > end_y) {
        continue;
      }
      if (chunk_has_overrides) {
        const Domain::TileOverrideView view =
            tile_overrides->resolveOverride(wx, wy, floor);
        if (view.kind == Domain::TileOverrideKind::Delete) {
          continue;
        }
        if (view.kind == Domain::TileOverrideKind::Replace &&
            (!view.tile || view.tile->hasGround() || view.tile->isEmpty())) {
          continue;
        }
      }
      const glm::vec2 s = camera.tileToScreen(Domain::Position{wx, wy, floor});
      UI::drawMissingGroundTileIndicator(
          draw_list, ImVec2(s.x, s.y), ImVec2(s.x + tile_px, s.y + tile_px),
          zoom);
    }
  }
}

void MissingGroundOverlay::renderOverrideMissingGround(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    int16_t floor, int32_t start_x, int32_t start_y, int32_t end_x,
    int32_t end_y, float tile_px, float zoom,
    const Domain::ITileOverrideProvider &tile_overrides) {
  override_chunks_.clear();
  tile_overrides.collectOverrideChunks(start_x >> 5, start_y >> 5, end_x >> 5,
                                       end_y >> 5, floor, override_chunks_);
  if (override_chunks_.empty()) {
    return;
  }
  if (override_chunks_.size() > 1u) {
    std::sort(override_chunks_.begin(), override_chunks_.end());
    override_chunks_.erase(
        std::unique(override_chunks_.begin(), override_chunks_.end()),
        override_chunks_.end());
  }

  for (const auto &[cx, cy] : override_chunks_) {
    const uint64_t key = packChunkKey(cx, cy, floor);
    const CachedChunkMask *cached =
        candidate_keys_.contains(key) ? chunk_masks_.find(key) : nullptr;
    const int32_t base_wx = cx << 5;
    const int32_t base_wy = cy << 5;
    override_positions_.clear();
    tile_overrides.collectOverridePositionsInChunk(cx, cy, floor,
                                                   override_positions_);
    for (const Domain::Position &pos : override_positions_) {
      if (pos.z != floor || pos.x < start_x || pos.x > end_x ||
          pos.y < start_y || pos.y > end_y) {
        continue;
      }
      const Domain::TileOverrideView view =
          tile_overrides.resolveOverride(pos.x, pos.y, floor);
      if (view.kind != Domain::TileOverrideKind::Replace || !view.tile ||
          view.tile->hasGround() || view.tile->isEmpty()) {
        continue;
      }
      if (cached && cached->initialized && cached->has_any) {
        const int32_t lx = pos.x - base_wx;
        const int32_t ly = pos.y - base_wy;
        if (lx >= 0 && lx < Domain::Chunk::SIZE && ly >= 0 &&
            ly < Domain::Chunk::SIZE) {
          const uint32_t bit = static_cast<uint32_t>((ly << 5) | lx);
          if ((cached->words[bit >> 6] & (uint64_t{1} << (bit & 63u))) != 0u) {
            continue; // Already drawn by renderChunkMask
          }
        }
      }
      const glm::vec2 s = camera.tileToScreen(pos);
      UI::drawMissingGroundTileIndicator(
          draw_list, ImVec2(s.x, s.y), ImVec2(s.x + tile_px, s.y + tile_px),
          zoom);
    }
  }
}

void MissingGroundOverlay::render(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Domain::ChunkedMap *map,
    const Services::ClientDataService *client_data,
    const Brushes::BrushRegistry *brush_registry, int16_t floor,
    uint64_t map_mutation_epoch, bool show_missing_ground, bool show_as_minimap,
    const Domain::ITileOverrideProvider *tile_overrides) {
  if (!show_missing_ground) {
    if (!chunk_masks_.empty()) {
      clearChunkCache();
    }
    return;
  }

  const float zoom = camera.getZoom();
  if (!draw_list || !map || show_as_minimap || zoom < kMinZoom) {
    return;
  }

  ensureScratchCapacity();
  syncClassifierAndInvalidation(*map, client_data, brush_registry,
                                map_mutation_epoch);

  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  const Domain::Position tl = camera.screenToTile(vp_pos);
  const Domain::Position br = camera.screenToTile(vp_pos + vp_size);

  const int32_t max_map_x =
      (map->getWidth() > 0) ? (static_cast<int32_t>(map->getWidth()) - 1)
                            : kDefaultMaxCoord;
  const int32_t max_map_y =
      (map->getHeight() > 0) ? (static_cast<int32_t>(map->getHeight()) - 1)
                             : kDefaultMaxCoord;
  const int32_t raw_min_x = std::min(tl.x, br.x) - 1;
  const int32_t raw_max_x = std::max(tl.x, br.x) + 1;
  const int32_t raw_min_y = std::min(tl.y, br.y) - 1;
  const int32_t raw_max_y = std::max(tl.y, br.y) + 1;
  if (raw_max_x < 0 || raw_min_x > max_map_x || raw_max_y < 0 ||
      raw_min_y > max_map_y) {
    return;
  }

  const int32_t start_x = std::max<int32_t>(0, raw_min_x);
  const int32_t end_x = std::min<int32_t>(max_map_x, raw_max_x);
  const int32_t start_y = std::max<int32_t>(0, raw_min_y);
  const int32_t end_y = std::min<int32_t>(max_map_y, raw_max_y);

  collectCandidateChunks(*map, floor, start_x, start_y, end_x, end_y, max_map_x,
                         max_map_y);
  if (candidate_chunks_.empty() && !tile_overrides) {
    return;
  }

  const float tile_px = Config::Rendering::TILE_SIZE * zoom;
  for (const ChunkCoord &coord : candidate_chunks_) {
    const CachedChunkMask &entry =
        resolveChunkMask(*map, coord.cx, coord.cy, floor);
    if (!entry.has_any) {
      continue;
    }
    renderChunkMask(draw_list, camera, coord.cx, coord.cy, floor, entry,
                    start_x, start_y, end_x, end_y, tile_px, zoom,
                    tile_overrides);
  }

  if (tile_overrides) {
    renderOverrideMissingGround(draw_list, camera, floor, start_x, start_y,
                                end_x, end_y, tile_px, zoom, *tile_overrides);
  }
}

} // namespace MapEditor::Rendering
