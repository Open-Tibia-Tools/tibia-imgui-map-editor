#pragma once

#include <cstdint>

namespace MapEditor::Rendering::SilhouetteRaster {

/**
 * Optional per-pixel metadata written/checked during forward-painter
 * silhouette rasterization (layer-group seam IDs and packed 32-bit tile depth
 * keys for same-diagonal NE occluder cutouts).
 */
struct RasterPixelMeta {
  uint8_t *group_ids = nullptr;
  uint8_t group_id = 0u;
  uint32_t *depth_keys = nullptr;
  uint32_t depth_key = 0u;
};

/// Mask covering the floor (bits 31..28) and diagonal (bits 27..14) fields.
inline constexpr uint32_t kDepthKeyFloorDiagMask = 0xFFFFC000u;

/**
 * Packs (tx, ty, tz) into a collision-free 32-bit depth key:
 *   [31..28] floor z (4 bits, 0..15)
 *   [27..14] diagonal (tx + ty) mod 16384 (14 bits)
 *   [13.. 0] tile x mod 16384 (14 bits)
 *
 * Uses unsigned addition before masking to avoid signed integer overflow UB.
 */
[[nodiscard]] constexpr uint32_t
packTileDepthKey(int32_t tx, int32_t ty, int16_t tz) noexcept {
  const uint32_t uz = static_cast<uint32_t>(static_cast<uint16_t>(tz)) & 0x0Fu;
  const uint32_t udiag =
      (static_cast<uint32_t>(tx) + static_cast<uint32_t>(ty)) & 0x3FFFu;
  const uint32_t ux = static_cast<uint32_t>(tx) & 0x3FFFu;
  return (uz << 28) | (udiag << 14) | ux;
}

/**
 * Resolves the mask value written when a non-target sprite overlaps a target
 * pixel. When `non_sel_val == 2u` (Occluder) and the occluder lies on the exact
 * same floor and same 2.5D diagonal as the target on a different tile (a
 * strictly NE neighbor), converts it to `0u` (cutout) so the visible boundary
 * closes cleanly without bleeding over the untouched neighbor.
 */
[[nodiscard]] constexpr uint8_t
resolveNonTargetMaskValue(uint8_t non_sel_val, uint32_t target_key,
                          uint32_t occ_key) noexcept {
  if (non_sel_val == 2u &&
      ((target_key & kDepthKeyFloorDiagMask) ==
       (occ_key & kDepthKeyFloorDiagMask)) &&
      target_key != occ_key) {
    return 0u;
  }
  return non_sel_val;
}

} // namespace MapEditor::Rendering::SilhouetteRaster
