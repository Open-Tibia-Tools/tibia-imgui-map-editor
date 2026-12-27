#pragma once

#include "Domain/Replace/ReplaceTypes.h"
#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"
#include "UI/Widgets/PaletteTooltipCard.h"

#include <cstdint>
#include <imgui.h>

namespace MapEditor::Brushes {
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::UI::Dialogs {

/**
 * Stateless similarity score pill and hover tooltip breakdown renderer shared
 * by ReplaceItemGridWidget for OKLab Hybrid V2 Smart Suggestions.
 */
[[nodiscard]] float similarityScoreStripHeight();

void drawSimilarityScoreCaption(ImDrawList *dl, ImVec2 strip_min,
                                ImVec2 strip_max, float score);

[[nodiscard]] TooltipFooterBanner
buildSimilarityTooltipBanner(const ReplaceDialogRenderContext &ctx,
                             const Domain::Replace::SimilarItemMatch &match);

void renderFallbackTooltip(const ReplaceDialogRenderContext &ctx,
                           uint16_t item_id, const Brushes::IBrush *brush,
                           const Domain::Replace::SimilarItemMatch *match);

} // namespace MapEditor::UI::Dialogs
