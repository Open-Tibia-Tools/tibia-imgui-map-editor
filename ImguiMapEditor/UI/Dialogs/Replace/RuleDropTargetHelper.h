#pragma once

#include "Services/Replace/RuleModel.h"
#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"

#include <cstddef>
#include <cstdint>
#include <imgui.h>

namespace MapEditor::UI::Dialogs {

struct ActiveRuleDragInfo {
  bool is_item_drag = false;
  size_t item_count = 0u;
  bool is_rule_cell_drag = false;
  Services::Replace::CellColumn cell_column =
      Services::Replace::CellColumn::Source;
  uint16_t cell_item_id = 0u;
};

/**
 * Peeks the active ImGui drag-drop payload for Replace Tool item or rule-cell
 * drags without consuming it.
 */
[[nodiscard]] ActiveRuleDragInfo peekActiveRuleDrag() noexcept;

/**
 * Emits a TME_RULE_CELL drag source for an existing Source or Target rule cell.
 */
void emitRuleCellDragSource(size_t row, Services::Replace::CellColumn col,
                            size_t idx, uint16_t item_id);

/**
 * Handles single-item swap drop directly onto a specific Target cell.
 * Multi-item drags (count > 1) intentionally yield to the full-column Target
 * drop zone so all N items append to the row without overwriting targets[idx].
 */
[[nodiscard]] bool acceptTargetCellSwapDrop(size_t row, size_t target_idx,
                                            bool &hovering_swap_out,
                                            ReplaceActionList &actions_out);

/**
 * Registers a full-column drag-drop target covering the entire IF FOUND or THEN
 * area of a rule row and draws live drop feedback ("+ Add N item(s) to Rule #k").
 * Returns true if the column is currently hovered with a compatible drag payload.
 */
bool handleRuleColumnDropTarget(ImGuiID target_id, ImVec2 rect_min,
                                ImVec2 rect_max, size_t row,
                                Services::Replace::DropZone zone,
                                bool accepts_drop,
                                ReplaceActionList &actions_out);

/**
 * Renders the bottom new-rule drop zone with live hover feedback
 * ("+ Create N new rule(s)") when dragging compatible payloads.
 */
void renderNewRuleDropZoneBanner(bool empty_rules,
                                 ReplaceActionList &actions_out);

} // namespace MapEditor::UI::Dialogs
