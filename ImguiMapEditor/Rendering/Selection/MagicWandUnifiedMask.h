#pragma once
#include "Rendering/Selection/ISelectionStrategy.h"
#include "Services/Selection/SelectionPreviewTypes.h"
#include <cstdint>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
}

namespace Domain {
class ChunkedMap;
}

namespace Services {
class ClientDataService;
}

namespace Rendering {

using Services::Selection::MagicWandPreview;

/**
 * Rasterizes all visible selected entities of a Magic Wand preview into one
 * unified multi-floor forward-painter mask (with adaptive integer downsampling
 * for far zoom or large areas), occluded by unselected foreground items,
 * creatures, and higher visible floors.
 */
struct MagicWandUnifiedMask {
  [[nodiscard]] static bool
  build(const Domain::ChunkedMap &map, MagicWandPreview &preview,
        const Services::ClientDataService *client_data,
        const SelectionPickContext &contour_ctx, int16_t active_floor,
        int16_t front_z, int16_t back_z, bool is_ground,
        int search_range = 4,
        const Brushes::BrushRegistry *registry = nullptr);
};

} // namespace Rendering
} // namespace MapEditor
