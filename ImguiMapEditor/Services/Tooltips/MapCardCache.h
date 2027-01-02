#pragma once

#include "Core/FlatHashMap.h"
#include "Core/Tooltips/MapCardFilterSlot.h"
#include "Core/Tooltips/MapCardLodPolicy.h"
#include "Services/Tooltips/MapCardRegistry.h"
#include "Services/Tooltips/MapCardTypes.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor::Domain {
class Chunk;
class ChunkedMap;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Tooltips {

/**
 * Two-tier region cache for modular map cards (zero steady-state allocations).
 * - Region window expands viewport bounds by kRegionMarginTiles (8) so small
 *   pans reuse cached cards without rebuilding.
 * - Chunk-local providers (TileAttribute) cache per chunk by
 *   Chunk::getContentVersion() (capped at kMaxCachedChunks = 512).
 * - Entity/map providers cache per region by their invalidationMask() epochs.
 * - Returned span is sorted deterministically by
 *   (anchor.z, anchor.y, anchor.x, sort_priority, collection_order).
 */
class MapCardCache {
public:
  static constexpr int32_t kRegionMarginTiles = 8;
  static constexpr size_t kMaxCachedChunks = 512u;

  MapCardCache() = default;

  void clear() noexcept;

  // Ensures cards covering `viewport_region` are up to date and returns the
  // sorted span of all assembled cards inside the cached window.
  [[nodiscard]] std::span<const MapCardEntry>
  ensureRegion(const MapCardRegistry &registry, const Domain::ChunkedMap &map,
               const ClientDataService *client_data,
               const ViewSettings &view_settings,
               const MapCardRuntimeFlags &flags,
               const MapCardRegion &viewport_region,
               Core::Tooltips::MapCardZoomTier zoom_tier);

  [[nodiscard]] size_t getProviderRebuildCount() const noexcept {
    return provider_rebuild_count_;
  }
  [[nodiscard]] size_t getChunkRebuildCount() const noexcept {
    return chunk_rebuild_count_;
  }
  [[nodiscard]] size_t getAssembleCount() const noexcept {
    return assemble_count_;
  }
  [[nodiscard]] const MapCardRegion &getCachedRegion() const noexcept {
    return cached_region_;
  }

private:
  struct EpochSnapshot {
    uint64_t floor_content_version = 0;
    uint64_t floor_overflow_version = 0;
    uint64_t houses_epoch = 0;
    uint64_t towns_epoch = 0;
    uint64_t waypoints_epoch = 0;
    uint64_t zones_epoch = 0;
    uint64_t catalog_epoch = 0;

    [[nodiscard]] bool matchesMask(const EpochSnapshot &other,
                                   uint32_t mask) const noexcept;
  };

  struct ChunkCacheKey {
    size_t provider_index = 0;
    uint64_t chunk_key = 0;

    [[nodiscard]] bool
    operator==(const ChunkCacheKey &) const noexcept = default;
  };

  struct ChunkCacheKeyHash {
    [[nodiscard]] size_t
    operator()(const ChunkCacheKey &k) const noexcept {
      return static_cast<size_t>(
          Core::splitMix64(k.chunk_key ^ (static_cast<uint64_t>(k.provider_index) *
                                          0x9e3779b97f4a7c15ULL)));
    }
  };

  struct CachedChunkCards {
    uint64_t content_version = 0;
    EpochSnapshot epochs{};
    Core::Tooltips::MapCardZoomTier zoom_tier =
        Core::Tooltips::MapCardZoomTier::Hidden;
    uint64_t last_used_frame = 0;
    std::vector<MapCardEntry> cards;
  };

  struct CachedProviderRegion {
    bool valid = false;
    MapCardRegion region{};
    EpochSnapshot epochs{};
    Core::Tooltips::MapCardZoomTier zoom_tier =
        Core::Tooltips::MapCardZoomTier::Hidden;
    std::vector<MapCardEntry> cards;
  };

  [[nodiscard]] static EpochSnapshot
  captureEpochs(const Domain::ChunkedMap &map,
                const ClientDataService *client_data, int16_t floor) noexcept;

  [[nodiscard]] static MapCardRegion
  expandRegion(const MapCardRegion &viewport) noexcept;

  void resetForContextChange(const Domain::ChunkedMap *map,
                             const ClientDataService *client_data,
                             uint64_t registry_epoch, int16_t floor,
                             Core::Tooltips::MapCardZoomTier zoom_tier);

  void pruneChunkCacheIfNeeded();

  const Domain::ChunkedMap *cached_map_ = nullptr;
  const ClientDataService *cached_client_data_ = nullptr;
  uint64_t cached_registry_epoch_ = 0;
  int16_t cached_floor_ = -1;
  Core::Tooltips::MapCardZoomTier cached_zoom_tier_ =
      Core::Tooltips::MapCardZoomTier::Hidden;
  uint64_t cached_enabled_mask_ = 0;
  Core::Tooltips::MapCardFilterState cached_filter_state_{};
  MapCardRegion cached_region_{};
  bool region_valid_ = false;
  uint64_t frame_counter_ = 0;

  std::vector<Domain::Chunk *> chunk_scratch_;
  std::vector<CachedProviderRegion> provider_regions_;
  Core::FlatHashMap<ChunkCacheKey, CachedChunkCards, ChunkCacheKeyHash>
      chunk_cards_;
  std::vector<MapCardEntry> assembled_cards_;

  size_t provider_rebuild_count_ = 0;
  size_t chunk_rebuild_count_ = 0;
  size_t assemble_count_ = 0;
};

} // namespace MapEditor::Services::Tooltips
