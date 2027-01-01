#pragma once

#include "Rendering/Core/IRenderPass.h"
#include "Rendering/Visibility/ChunkVisibilityManager.h"
#include <SDL3/SDL_gpu.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace MapEditor {

namespace Services {
class SpriteManager;
}

namespace Rendering {

class TileRenderer;
class SpriteBatch;
class ChunkRenderingStrategy;

/**
 * Renders ghost (transparent) floors above/below the current floor using
 * two-phase SDL_GPU execution.
 */
class GhostFloorRenderer : public IRenderPass {
public:
  GhostFloorRenderer(TileRenderer &tile_renderer, SpriteBatch &batch,
                     ChunkVisibilityManager &visibility,
                     Services::SpriteManager &sprites);
  ~GhostFloorRenderer() override;

  void prepare(SDL_GPUCopyPass *copy_pass,
               const RenderContext &context) override;

  void record(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
              SDL_GPUTextureFormat target_format,
              const RenderContext &context) override;

private:
  struct TileDrawRange {
    uint32_t slab_index = 0;
    uint32_t base_instance = 0;
    uint32_t instance_count = 0;
  };

  struct GhostFloorBatch {
    float floor_offset = 0.0f;
    float alpha = 1.0f;
    size_t first_range = 0;
    size_t range_count = 0;
  };

  void prepareSingleFloor(SDL_GPUCopyPass *copy_pass,
                          const RenderContext &context, int ghost_floor,
                          float alpha, uint64_t view_key, bool animate_items,
                          bool animate_creatures);

  TileRenderer &tile_renderer_;
  SpriteBatch &sprite_batch_;
  ChunkVisibilityManager &chunk_visibility_;
  Services::SpriteManager &sprite_manager_;
  std::unique_ptr<ChunkRenderingStrategy> chunk_strategy_;

  std::vector<GhostFloorBatch> ghost_floors_scratch_;
  std::vector<TileDrawRange> ghost_ranges_scratch_;

  static constexpr float TILE_SIZE = 32.0f;
};

} // namespace Rendering
} // namespace MapEditor
