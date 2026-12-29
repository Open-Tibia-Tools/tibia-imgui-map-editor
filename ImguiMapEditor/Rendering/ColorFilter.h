#pragma once
#include "Core/Config.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Tile/TileColor.h"
#include "Services/ViewSettings.h"

#include <array>


namespace MapEditor {
namespace Rendering {

/**
 * Pure algorithm class for tile/item color filtering.
 *
 * Blocking, house, and special tile flag overlays are rendered cleanly outside
 * chunk VBO vertices (GPU shader uniforms and TileFlagOverlay), so
 * calculateGroundColor intentionally returns neutral white. Border inheritance
 * and item density heat-map tinting remain here.
 *
 * CONCERN: Color calculation algorithms only. No GPU calls, no rendering.
 */
class ColorFilter {
public:
  /**
   * Calculate ground vertex color.
   *
   * Returns white (1, 1, 1) because blocking, house, and tile flag overlays
   * are applied via GPU shader uniforms and TileFlagOverlay without rebuilding
   * chunk VBOs.
   */
  static TileColor calculateGroundColor(const Domain::Tile & /*tile*/,
                                        const Services::ViewSettings & /*settings*/,
                                        uint32_t /*current_house_id*/ = 0) {
    return TileColor(1.0f, 1.0f, 1.0f);
  }

  /**
   * Calculate item color based on item type and ground color.
   *
   * RME Logic (from DrawTile):
   * - Borders inherit ground color
   * - Non-borders reset to white (or apply house shader if enabled)
   *
   * @param item The item being rendered
   * @param groundColor Color calculated for ground
   * @param isBorder Whether item is a border
   * @return TileColor with RGB values 0.0-1.0
   */
  static TileColor calculateItemColor(const Domain::ItemType *itemType,
                                      const TileColor &groundColor,
                                      bool isBorder) {
    if (isBorder) {
      // Borders use same color as ground
      return groundColor;
    }
    // Non-borders reset to white
    return TileColor(1.0f, 1.0f, 1.0f);
  }

  /**
   * Apply item highlight color tinting based on item count.
   *
   * RME Logic (from DrawTile):
   * Uses factor array [0.75, 0.6, 0.48, 0.40, 0.33] based on item count 1-5+.
   * Reduces R and G channels to show tile density as yellow->brown heat map.
   * Excludes tiles where topmost item is a border.
   *
   * @param color Current tile color
   * @param item_count Number of items on tile
   * @param topmost_is_border Whether the topmost item is a border (skip
   * highlighting)
   * @return Modified TileColor
   */
  static TileColor applyItemHighlight(TileColor color, size_t item_count,
                                      bool topmost_is_border) {
    if (item_count == 0 || topmost_is_border) {
      return color;
    }

    // RME factor array: more items = darker
    static constexpr std::array<float, 5> factor = {0.75f, 0.6f, 0.48f, 0.40f, 0.33f};
    size_t idx = (item_count < 5 ? item_count : 5) - 1;

    color.r *= factor[idx];
    color.g *= factor[idx];

    return color;
  }
};

} // namespace Rendering
} // namespace MapEditor
