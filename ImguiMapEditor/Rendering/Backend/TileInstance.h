#pragma once
#include <cstdint>

namespace MapEditor {
namespace Rendering {

/**
 * Per-tile instance data for ID-based GPU caching.
 *
 * CRITICAL ARCHITECTURE PRINCIPLE:
 * This struct stores ONLY stable data that doesn't depend on async sprite
 * loading state. The sprite_id is resolved to UV coordinates in the GPU
 * shader via SpriteAtlasLUT, eliminating cache invalidation on sprite loads.
 *
 * GPU vertex layout:
 *   location 2: aRect (x, y, w, h)
 *   location 3: aSpriteId (uint32)
 *   location 4: aTint (r, g, b, a)
 *   location 5: aFlags (uint32)
 *   location 6: aHouseId (uint32)
 */
struct TileInstance {
  // Screen position (top-left corner)
  float x = 0.0f;
  float y = 0.0f;

  // Size in pixels
  float w = 0.0f;
  float h = 0.0f;

  // Sprite ID - resolved to UV in shader via SpriteAtlasLUT
  // This is the KEY change: we store the ID, not the resolved UV
  uint32_t sprite_id = 0;

  // Flags for shader-side decisions (Core::TileRenderFlags):
  // Bit 0-3: TileIndicatorType (0 = regular sprite, 1..11 = GPU indicator)
  // Bit 4: IS_GROUND, Bit 5: IS_BORDER, Bit 6: IS_BLOCKING,
  // Bit 7: IS_HOUSE_TILE, Bit 8: IS_SELECTED, Bit 9: IS_HIGHLIGHTED
  uint32_t flags = 0;

  // Color tint (lighting, selection highlight, etc.)
  float r = 1.0f;
  float g = 1.0f;
  float b = 1.0f;
  float a = 1.0f;

  // House ID for shader-side active/inactive house overlay (offset 40)
  uint32_t house_id = 0;
  // Padding to preserve 48-byte alignment (offset 44)
  uint32_t _pad1 = 0;

  // Flag bit positions
  static constexpr uint32_t FLAG_SELECTED = 1u << 8;
  static constexpr uint32_t FLAG_HIGHLIGHTED = 1u << 9;
  static constexpr uint32_t FLAG_INDICATOR_MASK = 0x000Fu;
};

static_assert(sizeof(TileInstance) == 48,
              "TileInstance must be 48 bytes for GPU alignment");

} // namespace Rendering
} // namespace MapEditor
