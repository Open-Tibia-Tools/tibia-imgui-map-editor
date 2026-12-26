#pragma once

#include "Core/TileIndicatorTypes.h"
#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Widgets/PaletteSlotRenderer.h"

#include <cstdint>
#include <imgui.h>
#include <span>
#include <string_view>
#include <vector>

namespace MapEditor::Brushes {
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::UI::Dialogs {

struct ReplaceGridSlotVisuals {
  Utils::ResolvedBrushPreview preview{};
  Core::TileIndicatorType indicator = Core::TileIndicatorType::None;
  PaletteDogEarCategory dog_ear = PaletteDogEarCategory::DefaultRaw;
  bool show_decay = false;
};

/**
 * Collects deduplicated valid item IDs (>= 100) owned by `brush`.
 * When `scope_filter_sorted` is non-empty (sorted ascending), only IDs present
 * in that scope are kept.
 */
void collectBrushOwnedItemIds(const Brushes::IBrush *brush,
                              std::span<const uint16_t> scope_filter_sorted,
                              std::vector<uint16_t> &out);

[[nodiscard]] ReplaceGridSlotVisuals
resolveReplaceGridSlotVisuals(const ReplaceDialogRenderContext &ctx,
                              uint16_t item_id, const Brushes::IBrush *brush,
                              bool hovered, int64_t anim_ms);

void drawReplaceGridCaptionLabel(ImDrawList *dl, float x0, float x1, float y0,
                                 float y1, std::string_view label,
                                 const PaletteSlotColors &colors);

/**
 * Draws the 16-theme multi-select visual highlight (2px SC::InfoText() border
 * and compact top-right 12x12 SC::INFO check badge).
 */
void drawMultiSelectSlotOverlay(ImDrawList *dl, ImVec2 slot_min,
                                ImVec2 slot_max);

/**
 * Renders the rich drag preview inside BeginDragDropSource for 1..N items
 * (up to 4 20x20 sprites + "+k" overflow chip + count/item label).
 */
void renderMultiItemDragPreview(const ReplaceDialogRenderContext &ctx,
                                std::span<const uint16_t> item_ids,
                                std::string_view single_label);

/**
 * Renders the drag preview inside BeginDragDropSource when dragging a brush
 * as its owned items.
 */
void renderBrushDragPreview(const ReplaceDialogRenderContext &ctx,
                            const Brushes::IBrush *brush, size_t item_count,
                            bool scoped);

} // namespace MapEditor::UI::Dialogs
