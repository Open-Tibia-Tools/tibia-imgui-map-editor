#pragma once

#include "Core/BrushId.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Services/AppSettings.h"
#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"
#include "UI/Dialogs/Replace/ReplaceGridSelectionState.h"
#include "UI/Dialogs/Replace/ReplaceGridToolbar.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "UI/Widgets/PaletteTooltipCard.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Brushes {
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::UI::Dialogs {

/**
 * Reusable virtualized item & brush grid widget for the Replace Tool.
 * Supports ImGuiListClipper justified layout (with active drag-row pinning),
 * PaletteSlotRenderer slots, similarity score captions, deferred mouse-up
 * Ctrl/Shift/Ctrl+A multi-select (via ReplaceGridSelectionState),
 * "TME_ITEM_DRAG" multi-item & brush-item drag sources, and PaletteTooltipCard.
 */
class ReplaceItemGridWidget {
public:
  ReplaceItemGridWidget() = default;
  ~ReplaceItemGridWidget() = default;

  void reset() noexcept;
  void clearSelection() noexcept { selection_.clear(); }

  [[nodiscard]] size_t selectedCount() const noexcept {
    return selection_.selectedCount();
  }
  [[nodiscard]] bool hasMultiSelection() const noexcept {
    return selection_.hasMultiSelection();
  }
  [[nodiscard]] size_t filteredCount() const noexcept {
    return entries_.size();
  }

  void renderItems(
      const char *child_id, const ReplaceDialogRenderContext &ctx,
      const ReplaceGridToolbarState &toolbar,
      std::span<const uint16_t> item_ids, bool allow_drag,
      std::string_view empty_message, uint16_t *clicked_item_out = nullptr,
      ReplaceActionList *actions_out = nullptr,
      GridActionContext action_ctx = GridActionContext::librarySources(),
      uint64_t source_epoch = 0u);

  void renderMatches(
      const char *child_id, const ReplaceDialogRenderContext &ctx,
      const ReplaceGridToolbarState &toolbar,
      std::span<const Domain::Replace::SimilarItemMatch> matches,
      bool show_score_chips, bool allow_drag, std::string_view empty_message,
      uint16_t *clicked_item_out = nullptr,
      ReplaceActionList *actions_out = nullptr,
      GridActionContext action_ctx = GridActionContext::librarySources());

  void renderBrushes(const char *child_id,
                     const ReplaceDialogRenderContext &ctx,
                     const ReplaceGridToolbarState &toolbar,
                     std::span<const Core::BrushId> brush_ids,
                     std::string_view empty_message,
                     Core::BrushId *selected_brush_id_in_out = nullptr,
                     std::span<const uint16_t> drag_scope_filter_sorted = {},
                     bool *reset_filter_clicked_out = nullptr,
                     const char *reset_filter_label = nullptr);

private:
  struct FilteredEntry {
    uint16_t item_id = 0u;
    Core::BrushId brush_id = Core::InvalidBrushId;
    Domain::Replace::SimilarItemMatch match{};
    bool has_score = false;
    std::string label;
  };

  struct CacheFingerprint {
    uint8_t mode = 0u; // 1=items, 2=matches, 3=brushes
    const void *data_ptr = nullptr;
    size_t source_size = 0u;
    uint64_t sample_hash = 0u;
    uint64_t catalog_epoch = 0u;
    uint64_t brush_epoch = 0u;
    Services::PaletteSortKey sort_key = Services::PaletteSortKey::Default;
    Services::PaletteSortDirection sort_dir =
        Services::PaletteSortDirection::Ascending;
    std::string filter_text;

    [[nodiscard]] bool matches(uint8_t in_mode, const void *in_ptr,
                               size_t in_size, uint64_t in_hash,
                               uint64_t in_cat_epoch, uint64_t in_brush_epoch,
                               Services::PaletteSortKey in_key,
                               Services::PaletteSortDirection in_dir,
                               std::string_view in_filter) const noexcept;
  };

  [[nodiscard]] bool prepareSyncCache(uint8_t mode, const void *data_ptr,
                                      size_t source_size, uint64_t sample_hash,
                                      const ReplaceDialogRenderContext &ctx,
                                      const ReplaceGridToolbarState &toolbar,
                                      std::string_view query,
                                      bool &preserve_selection_out);

  void syncItemEntries(const ReplaceDialogRenderContext &ctx,
                       const ReplaceGridToolbarState &toolbar,
                       std::span<const uint16_t> item_ids,
                       uint64_t source_epoch);

  void syncMatchEntries(
      const ReplaceDialogRenderContext &ctx,
      const ReplaceGridToolbarState &toolbar,
      std::span<const Domain::Replace::SimilarItemMatch> matches);

  void syncBrushEntries(const ReplaceDialogRenderContext &ctx,
                        const ReplaceGridToolbarState &toolbar,
                        std::span<const Core::BrushId> brush_ids);

  void finalizeSyncedEntries(const ReplaceGridToolbarState &toolbar,
                             bool is_brush_mode,
                             const std::vector<uint16_t> &prev_selected_ids,
                             uint16_t prev_anchor_id);

  void handleItemDragDropSource(int index, int row, const FilteredEntry &entry,
                                const ReplaceDialogRenderContext &ctx);
  void handleBrushDragDropSource(
      int row, const Brushes::IBrush *brush,
      const ReplaceDialogRenderContext &ctx,
      std::span<const uint16_t> drag_scope_filter_sorted);
  void renderItemContextMenu(int index, const FilteredEntry &entry,
                             const GridActionContext &action_ctx,
                             ReplaceActionList *actions_out);

  struct EntriesGridOptions {
    bool is_brush_mode = false;
    bool show_score_chips = false;
    bool allow_drag = false;
  };

  void renderEntriesGrid(const char *child_id,
                         const ReplaceDialogRenderContext &ctx,
                         const ReplaceGridToolbarState &toolbar,
                         const EntriesGridOptions &opts,
                         std::string_view empty_message,
                         uint16_t *clicked_item_out,
                         Core::BrushId *selected_brush_id_in_out,
                         ReplaceActionList *actions_out,
                         const GridActionContext &action_ctx,
                         std::span<const uint16_t> drag_scope_filter_sorted,
                         bool *reset_filter_clicked_out,
                         const char *reset_filter_label);

  void renderHoverTooltip(const ReplaceDialogRenderContext &ctx,
                          const PaletteSlotColors &slot_colors,
                          const FilteredEntry *hovered_entry,
                          bool wheel_scrolled, int64_t anim_elapsed_ms);

  bool cache_valid_ = false;
  CacheFingerprint fingerprint_{};
  std::vector<FilteredEntry> entries_;
  std::vector<uint16_t> entry_item_ids_;
  ReplaceGridSelectionState selection_;
  std::vector<uint16_t> drag_ids_scratch_;
  int active_drag_row_ = -1;
  PaletteTooltipCard tooltip_card_;
};

} // namespace MapEditor::UI::Dialogs
