#pragma once

#include <cstdint>

#include "UI/Panels/SearchResultsPanel.h"

namespace MapEditor::UI::Widgets::Search {

/**
 * Renders the right-click context menu for a Search Results group header row.
 */
void renderGroupContextMenu(
    const char *popup_id, const Domain::Search::SearchSessionState &state,
    const Services::Search::SearchResultProjector &projector,
    int32_t group_index, Panels::SearchResultsPanelAction &action);

/**
 * Renders the right-click context menu for a Search Results child entry row.
 * Switches automatically to multi-selection actions when > 1 visible child
 * entries are selected.
 */
void renderChildContextMenu(
    const char *popup_id, const Domain::Search::SearchSessionState &state,
    const Services::Search::SearchResultProjector &projector,
    int32_t group_index, int32_t entry_index,
    Panels::SearchResultsPanelAction &action);

} // namespace MapEditor::UI::Widgets::Search
