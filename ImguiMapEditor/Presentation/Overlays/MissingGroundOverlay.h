#pragma once

#include "Core/FlatHashMap.h"
#include "Domain/Position.h"
#include "Services/Search/MissingGroundClassifier.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <imgui.h>
#include <utility>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class Chunk;
class ChunkedMap;
class ICoordinateTransformer;
class ITileOverrideProvider;
class IZoneStore;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
} // namespace MapEditor::Services

namespace MapEditor::Rendering {

/**
 * Renders RME Redux "Show Missing Ground" indicators ("no" / "ground" on
 * #FFCC00 translucent yellow wash) for missing-ground tiles on the active
 * floor, including upstream unallocated (nullptr) OccludedBehindBarrier voids.
 *
 * Uses a two-tier zero-allocation cache:
 * - Tier 1: persistent Services::Search::MissingGroundClassifier rebuilt only
 *   when (ClientDataService, catalog_epoch, BrushRegistry, registry_epoch)
 *   changes, with lightweight refreshMapMetadata() on map/town changes.
 * - Tier 2: per-32x32-chunk 1024-bit mask cache keyed by (cx, cy, floor) and
 *   validated against the 3x3 neighbor chunks' Chunk::getContentVersion().
 */
class MissingGroundOverlay {
public:
  static constexpr float kMinZoom = 0.1f; // Redux kZoomLODCutoff = 10%
  static constexpr size_t kMaxCachedChunks = 1024u;

  MissingGroundOverlay() = default;

  void render(ImDrawList *draw_list,
              const Domain::ICoordinateTransformer &camera,
              const Domain::ChunkedMap *map,
              const Services::ClientDataService *client_data,
              const Brushes::BrushRegistry *brush_registry, int16_t floor,
              uint64_t map_mutation_epoch, bool show_missing_ground,
              bool show_as_minimap,
              const Domain::ITileOverrideProvider *tile_overrides = nullptr);

  void invalidateCache() noexcept;

private:
  struct ChunkCoord {
    int32_t cx = 0;
    int32_t cy = 0;
  };

  struct CachedChunkMask {
    std::array<uint64_t, 16> words{};
    std::array<uint32_t, 9> neighbor_versions{};
    uint16_t neighbor_present_mask = 0;
    bool has_any = false;
    bool initialized = false;
  };

  void ensureScratchCapacity();
  void clearChunkCache() noexcept;
  void syncClassifierAndInvalidation(
      const Domain::ChunkedMap &map,
      const Services::ClientDataService *client_data,
      const Brushes::BrushRegistry *brush_registry,
      uint64_t map_mutation_epoch);
  void collectCandidateChunks(const Domain::ChunkedMap &map, int16_t floor,
                              int32_t start_x, int32_t start_y, int32_t end_x,
                              int32_t end_y, int32_t max_map_x,
                              int32_t max_map_y);
  [[nodiscard]] const CachedChunkMask &
  resolveChunkMask(const Domain::ChunkedMap &map, int32_t cx, int32_t cy,
                   int16_t floor);
  void renderChunkMask(
      ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
      int32_t cx, int32_t cy, int16_t floor, const CachedChunkMask &entry,
      int32_t start_x, int32_t start_y, int32_t end_x, int32_t end_y,
      float tile_px, float zoom,
      const Domain::ITileOverrideProvider *tile_overrides) const;

  void renderOverrideMissingGround(
      ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
      int16_t floor, int32_t start_x, int32_t start_y, int32_t end_x,
      int32_t end_y, float tile_px, float zoom,
      const Domain::ITileOverrideProvider &tile_overrides);

  Services::Search::MissingGroundClassifier classifier_;

  // Tier 1 invalidation keys
  const Domain::ChunkedMap *cached_map_ = nullptr;
  const Services::ClientDataService *cached_client_data_ = nullptr;
  uint64_t cached_catalog_epoch_ = 0;
  const Brushes::BrushRegistry *cached_brush_registry_ = nullptr;
  uint64_t cached_registry_epoch_ = 0;
  uint64_t cached_towns_hash_ = 0;
  const Domain::IZoneStore *cached_zone_store_ = nullptr;
  uint16_t cached_map_width_ = 0;
  uint16_t cached_map_height_ = 0;
  bool cached_zone_store_non_empty_ = false;
  uint32_t cached_zone_map_revision_ = 0;
  uint64_t cached_zone_mutation_epoch_ = 0;
  bool scratch_reserved_ = false;

  // Tier 2 per-chunk cache & reusable scratch buffers (zero per-frame allocs)
  Core::FlatHashMap<uint64_t, CachedChunkMask> chunk_masks_;
  std::vector<Domain::Chunk *> chunk_buffer_;
  Core::FlatHashSet<uint64_t> candidate_keys_;
  std::vector<ChunkCoord> candidate_chunks_;
  std::vector<std::pair<int32_t, int32_t>> override_chunks_;
  std::vector<Domain::Position> override_positions_;
};

} // namespace MapEditor::Rendering
