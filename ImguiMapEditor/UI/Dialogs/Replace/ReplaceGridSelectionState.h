#pragma once

#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace MapEditor::UI::Dialogs {

/**
 * Configures multi-select action bar, RMB context menu, and double-click
 * quick-add behavior for a ReplaceItemGridWidget instance.
 */
struct GridActionContext {
  enum class Mode : uint8_t {
    LibrarySources = 0,
    SuggestionTargets = 1,
  };

  Mode mode = Mode::LibrarySources;
  std::optional<size_t> selected_rule_row{};

  [[nodiscard]] static constexpr GridActionContext
  librarySources(std::optional<size_t> selected_row = std::nullopt) noexcept {
    return {.mode = Mode::LibrarySources, .selected_rule_row = selected_row};
  }

  [[nodiscard]] static constexpr GridActionContext
  suggestionTargets(std::optional<size_t> selected_row) noexcept {
    return {.mode = Mode::SuggestionTargets,
            .selected_rule_row = selected_row};
  }
};

/**
 * Encapsulates the deferred mouse-up Ctrl/Shift/Ctrl+A multi-selection state
 * machine and contextual bottom selection bar for ReplaceItemGridWidget.
 */
class ReplaceGridSelectionState {
public:
  void reset() noexcept;
  void clear() noexcept;

  void rebuildForItemCount(size_t count,
                           std::span<const uint16_t> surviving_item_ids,
                           std::span<const uint16_t> prev_selected_ids,
                           uint16_t prev_anchor_id);

  [[nodiscard]] size_t selectedCount() const noexcept {
    return selected_count_;
  }
  [[nodiscard]] bool hasMultiSelection() const noexcept {
    return selected_count_ > 1u;
  }
  [[nodiscard]] bool isSelected(size_t index) const noexcept {
    return index < selected_flags_.size() && selected_flags_[index] != 0u;
  }
  [[nodiscard]] int anchor() const noexcept { return selection_anchor_; }

  void selectOnly(int index) noexcept;
  void setSelected(int index, bool on) noexcept;
  void selectRange(int from_idx, int to_idx, bool keep_existing) noexcept;
  void selectAll() noexcept;

  /**
   * Handles LMB down on item cell `index`. Defers single-click collapse (when
   * pressing an already-selected cell in a multi-selection) and Ctrl-deselect
   * until mouse release without drag.
   * Returns true if an intentional immediate single-click focus occurred.
   */
  [[nodiscard]] bool handleMouseDown(int index, bool key_ctrl,
                                     bool key_shift) noexcept;

  /**
   * Called when BeginDragDropSource begins dragging cell `index`.
   * Cancels any deferred mouse-up ops and ensures `index` is selected.
   */
  void onDragStarted(int index) noexcept;

  /**
   * Commits deferred single-collapse or Ctrl-deselect once LMB is released
   * without starting a drag. Returns the collapsed cell index if a deferred
   * single-click collapse happened (so caller can emit suggestion focus).
   */
  [[nodiscard]] std::optional<int> commitPendingMouseUpIfReleased(
      bool mouse_left_down) noexcept;

  void collectSelectedIds(std::span<const uint16_t> entry_item_ids,
                          std::vector<uint16_t> &out,
                          size_t max_count = 0u) const;

  void renderActionBar(std::span<const uint16_t> entry_item_ids,
                       const GridActionContext &action_ctx,
                       ReplaceActionList *actions_out);

private:
  std::vector<uint8_t> selected_flags_;
  size_t selected_count_ = 0u;
  int selection_anchor_ = -1;
  std::optional<int> pending_single_collapse_;
  std::optional<int> pending_ctrl_deselect_;
  bool drag_started_this_press_ = false;
};

} // namespace MapEditor::UI::Dialogs
