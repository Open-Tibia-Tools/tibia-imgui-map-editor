#pragma once

#include "Domain/Replace/ReplaceTypes.h"
#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"

#include <cstdint>
#include <imgui.h>

namespace MapEditor::Brushes {
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::UI::Dialogs {

/**
 * Stateless similarity score pill and hover tooltip breakdown renderer shared
 * by ReplaceItemGridWidget across the 3 classic Redux tabs and the OKLab
 * Hybrid V2 tab.
 */
[[nodiscard]] float similarityScoreStripHeight();

void drawSimilarityScoreCaption(ImDrawList *dl, ImVec2 strip_min,
                                ImVec2 strip_max, float score);

void renderSimilarityTooltipBand(const ReplaceDialogRenderContext &ctx,
                                 const Domain::Replace::SimilarItemMatch &match);

void renderFallbackTooltip(const ReplaceDialogRenderContext &ctx,
                           uint16_t item_id, const Brushes::IBrush *brush,
                           const Domain::Replace::SimilarItemMatch *match);

} // namespace MapEditor::UI::Dialogs
