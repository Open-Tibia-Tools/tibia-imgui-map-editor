#pragma once
#include <cstddef>
#include <cstdint>

namespace MapEditor {
namespace Rendering {

/**
 * Compact 32-byte per-tile instance data for ID-based GPU caching.
 *
 * CRITICAL ARCHITECTURE PRINCIPLE:
 * Stores ONLY stable data independent of async sprite loading state.
 * The sprite_id is resolved to UV coordinates in the GPU shader via
 * SpriteAtlasLUT, and [0, 1] RGBA tint is packed as UBYTE4_NORM for 33%
 * lower VRAM footprint and vertex/upload bandwidth.
 *
 * GPU vertex layout:
 *   location 2: aRect (x, y, w, h)              [FLOAT4, offset 0]
 *   location 3: aSpriteId (uint32)              [UINT,   offset 16]
 *   location 4: aTint (packed RGBA8 -> float4)  [UBYTE4_NORM, offset 24]
 *   location 5: aFlags (uint32)                 [UINT,   offset 20]
 *   location 6: aHouseId (uint32)               [UINT,   offset 28]
 */
struct TileInstance {
  // Screen position (top-left corner)
  float x = 0.0f;
  float y = 0.0f;

  // Size in pixels
  float w = 0.0f;
  float h = 0.0f;

  // Sprite ID - resolved to UV in shader via SpriteAtlasLUT (4-byte aligned
  // for tile_patch.comp.hlsl RWByteAddressBuffer writes)
  uint32_t sprite_id = 0;

  // Flags for shader-side decisions (Core::TileRenderFlags):
  // Bit 0-3: TileIndicatorType (0 = regular sprite, 1..11 = GPU indicator)
  // Bit 4: IS_GROUND, Bit 5: IS_BORDER, Bit 6: IS_BLOCKING,
  // Bit 7: IS_HOUSE_TILE, Bit 8: IS_SELECTED, Bit 9: IS_HIGHLIGHTED
  uint32_t flags = 0;

  // Packed RGBA8 color tint (R=bits 0..7, G=8..15, B=16..23, A=24..31),
  // unpacked in hardware by UBYTE4_NORM vertex fetch.
  uint32_t rgba8 = 0xFFFFFFFFu;

  // House ID for shader-side active/inactive house overlay
  uint32_t house_id = 0;

  // Flag bit positions
  static constexpr uint32_t FLAG_SELECTED = 1u << 8;
  static constexpr uint32_t FLAG_HIGHLIGHTED = 1u << 9;
  static constexpr uint32_t FLAG_INDICATOR_MASK = 0x000Fu;

  [[nodiscard]] static constexpr uint32_t toUnorm8(float v) noexcept {
    const float clamped = (v <= 0.0f) ? 0.0f : ((v >= 1.0f) ? 1.0f : v);
    return static_cast<uint32_t>(clamped * 255.0f + 0.5f);
  }

  [[nodiscard]] static constexpr float quantizeUnorm8(float v) noexcept {
    return static_cast<float>(toUnorm8(v)) / 255.0f;
  }

  [[nodiscard]] static constexpr uint32_t packRgba8(float r, float g, float b,
                                                    float a) noexcept {
    return toUnorm8(r) | (toUnorm8(g) << 8u) | (toUnorm8(b) << 16u) |
           (toUnorm8(a) << 24u);
  }
};

static_assert(sizeof(TileInstance) == 32,
              "TileInstance must be 32 bytes for GPU alignment");
static_assert(offsetof(TileInstance, sprite_id) % 4u == 0u,
              "TileInstance::sprite_id must be 4-byte aligned for compute patch");

} // namespace Rendering
} // namespace MapEditor
