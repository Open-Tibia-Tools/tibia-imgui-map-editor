#pragma once

#include "Domain/ItemType.h"

namespace MapEditor::Rendering {

/**
 * Shared hangable hook accumulator used identically across cached/dynamic tile
 * renderers, in-game preview, preview overlay, and pixel-perfect hit testing.
 * Uses explicit client DAT HookSouth / HookEast flags only (HookSouth > HookEast).
 */
struct ResolvedTileHooks {
  bool hook_south = false;
  bool hook_east = false;

  void accumulate(const Domain::ItemType *type) noexcept {
    if (!type) {
      return;
    }
    hook_south |= type->visualHookSouth();
    hook_east |= type->visualHookEast();
  }
};

} // namespace MapEditor::Rendering
