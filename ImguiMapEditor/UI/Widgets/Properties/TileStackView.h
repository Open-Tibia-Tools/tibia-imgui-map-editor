#pragma once

#include "UI/Widgets/Properties/TileStackTypes.h"
#include <cstddef>
#include <cstdint>
#include <imgui.h>
#include <optional>
#include <vector>

namespace MapEditor::Domain {
class Item;
} // namespace MapEditor::Domain

namespace MapEditor::UI::Properties {

/**
 * Shared pure-UI tile item stack & entities view used by both:
 * - Floating BrowseFieldDialog popup (4-icon toolbar + bordered entities box)
 * - Dockable BrowseTileWindow (no top toolbar + inline entities below divider)
 *
 * Emits typed TileStackAction and never mutates ChunkedMap.
 */
class TileStackView {
public:
  static constexpr int kToolbarButtonCount = 4;

  void reset(uint64_t initial_selected_instance_id = 0u) noexcept {
    selected_instance_id_ = initial_selected_instance_id;
    pressed_instance_id_ = 0u;
    press_start_time_ = 0.0;
    last_stacked_count_ = 0u;
    pressed_submenu_header_id_ = 0;
    rows_.clear();
  }

  void setSelectedInstanceId(uint64_t instance_id) noexcept {
    selected_instance_id_ = instance_id;
  }

  [[nodiscard]] uint64_t getSelectedInstanceId() const noexcept {
    return selected_instance_id_;
  }
  [[nodiscard]] size_t getItemCount() const noexcept { return rows_.size(); }
  [[nodiscard]] bool isSelectedRowBorder() const noexcept;
  [[nodiscard]] bool canMoveSelectedUp() const noexcept;
  [[nodiscard]] bool canMoveSelectedDown() const noexcept;

  [[nodiscard]] TileStackAction render(const TileStackRenderContext &ctx,
                                       const TileStackViewOptions &opts,
                                       float available_height = 0.0f);

  // Returns an action for the currently selected item if Enter or Delete was
  // pressed (called by host window when focused and no popup/input is active).
  [[nodiscard]] TileStackAction checkItemKeyboardShortcuts() const noexcept;

private:
  struct RowEntry {
    const Domain::Item *item = nullptr;
    uint64_t instance_id = 0;
    size_t stack_index = 0;
    bool is_ground = false;
    bool is_border = false;
  };

  struct DropIndicator {
    float y = 0.0f;
    float min_x = 0.0f;
    float max_x = 0.0f;
  };

  void rebuildRows(const TileStackRenderContext &ctx,
                   const TileStackViewOptions &opts);
  [[nodiscard]] const RowEntry *findSelectedRow() const noexcept;
  [[nodiscard]] const RowEntry *findRowByInstanceId(uint64_t id) const noexcept;
  [[nodiscard]] bool canReorderUp(const RowEntry &row) const noexcept;
  [[nodiscard]] bool canReorderDown(const RowEntry &row,
                                    size_t stacked_count) const noexcept;

  void renderToolbar(const RowEntry *selected_row, size_t stacked_count,
                     TileStackAction &action);
  void renderRow(const RowEntry &row, size_t stacked_count,
                 uint64_t active_drag_id, bool &any_row_pressed,
                 std::optional<DropIndicator> &drop_indicator,
                 const TileStackRenderContext &ctx,
                 const TileStackViewOptions &opts, TileStackAction &action);

  uint64_t selected_instance_id_ = 0u;
  uint64_t pressed_instance_id_ = 0u;
  double press_start_time_ = 0.0;
  size_t last_stacked_count_ = 0u;
  ImGuiID pressed_submenu_header_id_ = 0;
  std::vector<RowEntry> rows_;
};

} // namespace MapEditor::UI::Properties
