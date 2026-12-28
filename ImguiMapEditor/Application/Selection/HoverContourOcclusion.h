#pragma once
#include "Application/Selection/ISelectionStrategy.h"
#include <cstdint>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
}

namespace Rendering {
class SpriteAlphaMaskCache;
}

namespace Services {
class ClientDataService;
class SpriteManager;
} // namespace Services

namespace AppLogic {

/**
 * Computes a depth-occluded hover silhouette contour for a picked entity by
 * clipping its alpha-mask outer edges against opaque pixels of foreground
 * sprites drawn in front of it (same tile higher layers, front diagonal
 * neighbor tiles, and higher visible floors).
 */
struct HoverContourOcclusion {
  static void buildOccludedContour(
      const Domain::ChunkedMap &map, HoverTargetInfo &hit,
      const Services::ClientDataService *client_data,
      Services::SpriteManager *sprite_manager,
      const Rendering::SpriteAlphaMaskCache *fallback_cache,
      const SelectionPickContext &ctx, int16_t active_floor, int16_t front_z,
      int search_range);

  /**
   * Builds a solid-rect UnifiedMaskData for fallback hover rectangles
   * (spawns, missing alpha masks, minimap mode).
   */
  static void buildRectMask(HoverTargetInfo &hit, float zoom = 1.0f);
};

} // namespace AppLogic
} // namespace MapEditor
