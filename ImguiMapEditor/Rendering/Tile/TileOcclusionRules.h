#pragma once

#include "Domain/ItemType.h"
#include "Rendering/Sprites/SpriteManager.h"
#include <algorithm>
#include <cstdint>
#include <utility>

namespace MapEditor::Rendering {

// Scans all non-zero sprite_ids for maximum pixel dimensions (handles
// Protobuf appearances mixing 32x32 and 64x64 frames/patterns).
[[nodiscard]] inline std::pair<uint16_t, uint16_t>
maxItemSpriteDimensions(const Domain::ItemType &type,
                        const Services::SpriteManager &sprite_manager) {
  uint16_t max_w = 0u;
  uint16_t max_h = 0u;
  for (uint32_t sid : type.sprite_ids) {
    if (sid == 0u) {
      continue;
    }
    const auto [pw, ph] = sprite_manager.getSpriteDimensions(sid);
    max_w = std::max(max_w, pw);
    max_h = std::max(max_h, ph);
  }
  return {max_w, max_h};
}

// Returns true when a ground/border item occupies only its own 32x32 cell with
// no offset or elevation, so it is safe to draw in the flat ground-first pass.
[[nodiscard]] inline bool
isSingleTileSurface(const Domain::ItemType *type,
                    const Services::SpriteManager &sprite_manager) {
  if (!type || type->width > 1 || type->height > 1) return false;
  if (type->draw_offset_x != 0 || type->draw_offset_y != 0) return false;
  if (type->elevationPixels() > 0u) return false;
  const auto [max_w, max_h] = maxItemSpriteDimensions(*type, sprite_manager);
  return max_w <= 32u && max_h <= 32u;
}

// Returns true for blocking multi-tile common items (e.g. sandstone railings
// 1571/1573, fences, doors) that must occlude creatures on the same diagonal
// (x + y = const) rather than being clipped behind them.
[[nodiscard]] inline bool
isBlockingMultiTileCommon(const Domain::ItemType *type,
                          const Services::SpriteManager &sprite_manager) {
  if (!type || type->isGround() || type->isOnBottom() || type->isOnTop() ||
      !type->isBlocking() || type->isLyingObject()) {
    return false;
  }
  if (type->width > 1 || type->height > 1) return true;
  const auto [max_w, max_h] = maxItemSpriteDimensions(*type, sprite_manager);
  return max_w > 32u || max_h > 32u;
}

} // namespace MapEditor::Rendering
