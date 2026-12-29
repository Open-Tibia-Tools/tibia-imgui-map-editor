#pragma once
#include "Rendering/Light/LightManager.h"
#include "Rendering/Overlays/OverlayCollector.h"
#include "Rendering/Tile/ChunkSpriteCache.h"
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace MapEditor {

namespace Domain {
struct ChunkCoord;
struct Position;
}

namespace Services {
class ClientDataService;
}

namespace Rendering {

class GpuDevice;
class GpuPipelineCache;

/**
 * Per-session rendering state.
 *
 * Extracted from MapRenderer to enable independent render caches per
 * EditorSession. Each open map tab owns its own RenderState, preventing cache
 * conflicts when switching between maps that share the same coordinate space.
 *
 * USAGE:
 *   MapRenderer::render(map, *session.getRenderState(), width, height);
 */
class RenderState {
public:
  explicit RenderState(Services::ClientDataService *client_data = nullptr,
                       std::filesystem::path shader_directory = {});
  ~RenderState();

  // Non-copyable, movable
  RenderState(const RenderState &) = delete;
  RenderState &operator=(const RenderState &) = delete;
  RenderState(RenderState &&) = default;
  RenderState &operator=(RenderState &&) = default;

  bool ensureGpuInitialized(GpuDevice &device, GpuPipelineCache &pipelines);
  void releaseGpuResources() noexcept;

  // === Per-session chunk cache ===
  ChunkSpriteCache chunk_cache;

  // === Per-session lighting ===
  std::unique_ptr<LightManager> light_manager;

  // === Per-session overlay data (collected during render) ===
  OverlayCollector overlay_collector;

  // === State tracking for cache invalidation ===
  float last_zoom = 0.0f;
  uint8_t last_ambient_light = 255;
  uint8_t last_effective_ambient_level = 255;
  uint8_t last_effective_ambient_color = 215;
  int last_lighting_floor = -1;
  int8_t last_show_all_floors = -1;
  int8_t last_floor_visibility_mode = -1;

  // === Invalidation methods ===

  /**
   * Invalidate all cached data.
   * Called on map switch, major settings change.
   */
  void invalidateAll();

  /**
   * Invalidate a specific chunk.
   * Called when a tile in this chunk is modified.
   */
  void invalidateChunk(int32_t chunk_x, int32_t chunk_y, int8_t floor);

  /**
   * Invalidate light at a specific position.
   */
  void invalidateLight(int32_t x, int32_t y);

  /**
   * Invalidate render data touched by concrete tile positions.
   */
  void invalidateTiles(std::span<const Domain::Position> positions);

  /**
   * Invalidate render and lighting caches directly by chunk coordinates
   * without sorting per-tile positions.
   */
  void invalidateChunks(std::span<const Domain::ChunkCoord> chunks);

private:
  struct InvalidateChunkKey {
    int32_t x = 0;
    int32_t y = 0;
    int8_t z = 0;
  };
  std::vector<InvalidateChunkKey> invalidate_chunks_scratch_;
};

} // namespace Rendering
} // namespace MapEditor
