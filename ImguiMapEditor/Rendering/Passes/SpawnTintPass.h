#pragma once
#include "Domain/ChunkedMap.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Overlays/OverlayCollector.h"
#include "Rendering/Visibility/ChunkVisibilityManager.h"
#include "Services/ViewSettings.h"
#include <SDL3/SDL_gpu.h>
#include <glm/glm.hpp>

namespace MapEditor {

namespace Services {
class SpriteManager;
}

namespace Rendering {

/**
 * Renders spawn-related overlays:
 * - Magenta tint for tiles within spawn radius
 * - GPU TileIndicatorType::Spawn badge at spawn center tiles
 *
 * Extracted from TileRenderer for better separation of concerns.
 */
class SpawnTintPass {
public:
  SpawnTintPass(SpriteBatch &batch, Services::SpriteManager &sprites);

  /**
   * Queue GPU spawn center indicator (TileIndicatorType::Spawn) at spawn tile.
   * @param screen_x Screen X position
   * @param screen_y Screen Y position
   * @param size Tile size in pixels
   * @param alpha Base alpha for rendering
   */
  void queueCenterIndicator(float screen_x, float screen_y, float size,
                            float alpha, bool is_npc = false);

  /**
   * Render spawn overlays (optional radius tints and GPU center indicators)
   * using collected data. Uses World Coordinates (unscaled) to match the
   * TerrainPass MVP matrix.
   */
  void renderFromCollector(const OverlayCollector &collector, int floor_z,
                           float floor_offset, float alpha,
                           bool draw_radius_tint = true,
                           SDL_GPUCopyPass *copy_pass = nullptr);

  /**
   * Collect all spawns within the visible area (plus radius) into the overlay
   * collector. Used for calculating the spawn radius overlay tint.
   *
   * @param map The map to query
   * @param floor_z The current floor being rendered
   * @param bounds Visible bounds of the viewport
   * @param collector The overlay collector to populate
   * @param settings View settings (to check if spawns/radius are enabled)
   * @param buffer Reusable buffer for chunk pointers to avoid allocations
   */
  static void collectVisibleSpawns(const Domain::ChunkedMap &map, int floor_z,
                                   const VisibleBounds &bounds,
                                   OverlayCollector &collector,
                                   const Services::ViewSettings &settings,
                                   std::vector<Domain::Chunk *> &buffer);

private:
  SpriteBatch &sprite_batch_;
  Services::SpriteManager &sprite_manager_;
};

} // namespace Rendering
} // namespace MapEditor
