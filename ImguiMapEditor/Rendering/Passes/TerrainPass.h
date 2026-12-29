#pragma once

#include "Rendering/Core/IRenderPass.h"
#include "Rendering/Tile/ChunkSpriteCache.h"
#include "Rendering/Visibility/VisibleBounds.h"
#include <SDL3/SDL_gpu.h>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <utility>
#include <vector>

namespace MapEditor {

namespace Domain {
class Chunk;
}

namespace Services {
class SpriteManager;
}

namespace Rendering {

class TileRenderer;
class ChunkVisibilityManager;
class SpriteBatch;
class ShadeRenderer;
class SpawnTintPass;
class ChunkRenderingStrategy;
class FrameDataCollector;

/**
 * Main rendering pass for the map terrain.
 * Renders visible floors, tiles, objects, and creatures using the "Painter's
 * Algorithm" (Back-to-front, bottom-to-top) across two-phase SDL_GPU prepare/record.
 */
class TerrainPass : public IRenderPass {
public:
  TerrainPass(TileRenderer &tile_renderer, ChunkVisibilityManager &visibility,
              SpriteBatch &batch, Services::SpriteManager &sprite_manager,
              FrameDataCollector &frame_data_collector);
  ~TerrainPass() override;

  void prepare(SDL_GPUCopyPass *copy_pass,
               const RenderContext &context) override;

  void record(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
              SDL_GPUTextureFormat target_format,
              const RenderContext &context) override;

  void setLODMode(bool enabled) override;

  void setClassicSelectionShade(bool enabled) noexcept {
    classic_selection_shade_ = enabled;
  }
  [[nodiscard]] bool isClassicSelectionShadeEnabled() const noexcept {
    return classic_selection_shade_;
  }
  [[nodiscard]] uint32_t getLastChunkCount() const noexcept {
    return last_chunk_count_;
  }

private:
  enum class ChunkBatchMode : uint8_t { None, Tile, Sprite };

  struct FloorPrepareState {
    int floor = 7;
    float floor_offset = 0.0f;
    VisibleBounds floor_bounds{};
    uint64_t view_key = 0;
    bool animate_items = false;
    bool animate_creatures = false;
    bool is_main_floor = false;
    bool collect_tooltips = false;
    bool show_spawn_overlays = false;
  };

  bool is_lod_active_ = false;
  bool classic_selection_shade_ = true;
  uint32_t last_chunk_count_ = 0;

  TileRenderer &tile_renderer_;
  ChunkVisibilityManager &chunk_visibility_;
  SpriteBatch &sprite_batch_;
  Services::SpriteManager &sprite_manager_;
  FrameDataCollector &frame_data_collector_;

  std::unique_ptr<ShadeRenderer> shade_renderer_;
  std::unique_ptr<SpawnTintPass> spawn_tint_pass_;
  std::unique_ptr<ChunkRenderingStrategy> chunk_strategy_;

  struct RenderChunkSlot {
    Domain::Chunk *chunk = nullptr; // nullptr for virtual-only void chunks
    int32_t chunk_x = 0;
    int32_t chunk_y = 0;
  };
  struct SlabDrawRun {
    uint32_t slab_index = 0;
    uint32_t offset_cmds = 0;
    uint32_t cmd_count = 0;
    uint32_t total_instances = 0;
  };
  struct TileBatchRun {
    glm::vec2 floor_offset{0.0f, 0.0f};
    size_t first_slab_run = 0;
    size_t slab_run_count = 0;
  };
  struct DrawOp {
    enum class Kind : uint8_t { SpriteSegment, TileBatch };
    Kind kind = Kind::SpriteSegment;
    uint32_t index = 0;
  };

  std::vector<std::pair<int32_t, int32_t>> virtual_override_chunks_scratch_;
  std::vector<RenderChunkSlot> render_chunks_scratch_;
  std::vector<SlabDrawRun> slab_runs_scratch_;
  std::vector<TileBatchRun> tile_batches_scratch_;
  std::vector<DrawOp> draw_ops_scratch_;

  void closeActiveSpriteSegment(bool &segment_open);
  void ensureSpriteSegmentOpen(const RenderContext &context,
                               bool &segment_open);
  [[nodiscard]] FloorPrepareState
  buildFloorPrepareState(const RenderContext &context, int floor) const;
  void collectFloorRenderChunks(SDL_GPUCopyPass *copy_pass,
                                const RenderContext &context,
                                const FloorPrepareState &floor_state);
  void prepareFloorChunks(SDL_GPUCopyPass *copy_pass,
                          const RenderContext &context,
                          const FloorPrepareState &floor_state,
                          bool &segment_open);
  void appendCachedChunkDraw(const RenderContext &context,
                             const FloorPrepareState &floor_state,
                             const Domain::Chunk &chunk,
                             const ChunkSpriteCache::CachedChunk *cached,
                             ChunkBatchMode &batch_mode,
                             size_t &current_tile_batch);
  void prepareFloorOverlays(SDL_GPUCopyPass *copy_pass,
                            const RenderContext &context,
                            const FloorPrepareState &floor_state,
                            bool &segment_open);
  void prepareMainFloor(SDL_GPUCopyPass *copy_pass,
                        const RenderContext &context, int floor,
                        bool &segment_open);
};

} // namespace Rendering
} // namespace MapEditor
