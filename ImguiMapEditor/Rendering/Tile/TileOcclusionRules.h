#pragma once

#include "Domain/ItemType.h"
#include "Rendering/Sprites/SpriteManager.h"
#include <cstdint>

namespace MapEditor::Rendering {

// Returns true when a ground/border item occupies only its own 32x32 cell with
// no offset or elevation, so it is safe to draw in the flat ground-first pass.
[[nodiscard]] inline bool
isSingleTileSurface(const Domain::ItemType *type,
                    const Services::SpriteManager &sprite_manager) {
  if (!type || type->width > 1 || type->height > 1) return false;
  if (type->draw_offset_x != 0 || type->draw_offset_y != 0) return false;
  if (type->hasElevation()) return false;
  for (uint32_t sid : type->sprite_ids) {
    if (sid != 0) {
      const auto [pw, ph] = sprite_manager.getSpriteDimensions(sid);
      return pw <= 32u && ph <= 32u;
    }
  }
  return true;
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
  for (uint32_t sid : type->sprite_ids) {
    if (sid != 0) {
      const auto [pw, ph] = sprite_manager.getSpriteDimensions(sid);
      return pw > 32u || ph > 32u;
    }
  }
  return false;
}

} // namespace MapEditor::Rendering
