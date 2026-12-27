#pragma once

#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include <cstdint>

namespace MapEditor::Rendering {

/**
 * Shared hangable hook accumulator used identically across cached/dynamic tile
 * renderers, in-game preview, preview overlay, and pixel-perfect hit testing.
 * Priority: DAT hookSouth > DAT hookEast > wall_hook_fallback 1 (south) >
 * wall_hook_fallback 2 (east) > 0.
 */
struct ResolvedTileHooks {
  bool hook_south = false;
  bool hook_east = false;
  uint8_t wall_hook_fallback = 0u;

  void accumulate(const Domain::ItemType *type, uint16_t server_id,
                  const Services::ClientDataService *client_data,
                  bool allow_wall_fallback = true) noexcept {
    if (!type) {
      return;
    }
    hook_south |= type->hookSouth();
    hook_east |= type->hookEast();
    if (allow_wall_fallback && wall_hook_fallback != 1u && client_data &&
        server_id != 0u) {
      const uint8_t fb = client_data->getWallHookFallback(server_id);
      if (fb == 1u || (fb == 2u && wall_hook_fallback == 0u)) {
        wall_hook_fallback = fb;
      }
    }
  }

  void finalize(bool allow_wall_fallback = true) noexcept {
    if (allow_wall_fallback && !hook_south && !hook_east) {
      hook_south = (wall_hook_fallback == 1u);
      hook_east = (wall_hook_fallback == 2u);
    }
  }
};

} // namespace MapEditor::Rendering
