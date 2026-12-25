#pragma once
#include "Application/Selection/ISelectionStrategy.h"
#include "Services/Selection/SelectionPreviewTypes.h"
#include <cstddef>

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

namespace AppLogic {

using Services::Selection::MagicWandPreview;
struct MagicWandTarget;

/**
 * Builds cached, depth-occluded sprite silhouettes (and optional 45-degree
 * diagonal hatch segments) for Magic Wand previews at ALL zoom levels.
 *
 * Uses a single unified forward-painter mask with adaptive integer downsampling
 * so GroundBrushes with overhanging borders, walls, multi-floor selections, and
 * far-zoom views render as one seamless silhouette occluded by unselected
 * foreground sprites and higher visible floors. Scattered non-ground selections
 * up to kMaxPerEntitySilhouettes exceeding full-res bounds fall back to exact
 * per-entity silhouettes.
 */
struct MagicWandPreviewContour {
  static constexpr size_t kMaxPerEntitySilhouettes = 512u;
  static constexpr size_t kMaxUnifiedEntries = 65536u;
  static constexpr int kMaxUnifiedMaskDim = 1600;
  static constexpr size_t kMaxUnifiedMaskPixels = 1'600'000u;

  [[nodiscard]] static int computeMaskStep(float zoom) noexcept;

  [[nodiscard]] static bool
  shouldUseSilhouettes(const MagicWandTarget &target, size_t entry_count,
                       const SelectionPickContext &pick_ctx) noexcept;

  static void build(const Domain::ChunkedMap &map,
                    const MagicWandTarget &target, MagicWandPreview &preview,
                    const Services::ClientDataService *client_data,
                    const SelectionPickContext &pick_ctx,
                    const Brushes::BrushRegistry *registry = nullptr);
};

} // namespace AppLogic
} // namespace MapEditor
