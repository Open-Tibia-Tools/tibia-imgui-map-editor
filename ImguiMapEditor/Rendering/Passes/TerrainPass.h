#pragma once

#include "Rendering/Core/IRenderPass.h"
#include <cstdint>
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
 * Algorithm" (Back-to-front, bottom-to-top).
 */
class TerrainPass : public IRenderPass {
public:
  TerrainPass(TileRenderer &tile_renderer, ChunkVisibilityManager &visibility,
              SpriteBatch &batch, Services::SpriteManager &sprite_manager,
              FrameDataCollector &frame_data_collector);
  ~TerrainPass() override;

  void render(const RenderContext &context) override;

  /**
   * Enable/disable LOD mode to force simplified rendering (e.g. forced
   * batching).
   */
  void setLODMode(bool enabled) override;

  /**
   * Enable/disable Classic 0.5x selection darkening in TerrainPass.
   * When false (Modern mode), selection is suppressed during terrain rendering
   * so chunk VBOs never rebuild on selection changes while preserving exact
   * renderCached == renderDynamic parity.
   */
  void setClassicSelectionShade(bool enabled) noexcept {
    classic_selection_shade_ = enabled;
  }
  [[nodiscard]] bool isClassicSelectionShadeEnabled() const noexcept {
    return classic_selection_shade_;
  }

private:
  bool is_lod_active_ = false;
  bool classic_selection_shade_ = true;

  bool was_lod_active_ = false;
  int last_floor_ = -100;
  bool was_show_all_floors_ = false;

  TileRenderer &tile_renderer_;
  ChunkVisibilityManager &chunk_visibility_;
  SpriteBatch &sprite_batch_;
  Services::SpriteManager &sprite_manager_;
  FrameDataCollector &frame_data_collector_;

  // Components owned by this pass
  std::unique_ptr<ShadeRenderer> shade_renderer_;
  std::unique_ptr<SpawnTintPass> spawn_tint_pass_;
  std::unique_ptr<ChunkRenderingStrategy> chunk_strategy_;

  struct RenderChunkSlot {
    Domain::Chunk *chunk = nullptr; // nullptr for virtual-only void chunks
    int32_t chunk_x = 0;
    int32_t chunk_y = 0;
  };
  std::vector<std::pair<int32_t, int32_t>> virtual_override_chunks_scratch_;
  std::vector<RenderChunkSlot> render_chunks_scratch_;

  // Helper for rendering a single floor
  void renderMainFloor(const RenderContext &context, int floor);
};

} // namespace Rendering
} // namespace MapEditor
