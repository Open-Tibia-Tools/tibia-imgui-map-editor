#pragma once

#include "Domain/Replace/ReplaceTypes.h"
#include "Services/AppSettings.h"
#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"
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
 * Supports ImGuiListClipper justified layout, PaletteSlotRenderer slots,
 * P01 similarity score captions below tiles, Ctrl/Shift multi-select,
 * "TME_ITEM_DRAG" source payloads, and PaletteTooltipCard hover previews.
 */
class ReplaceItemGridWidget {
public:
  ReplaceItemGridWidget() = default;
  ~ReplaceItemGridWidget() = default;

  void reset() noexcept;

  void renderItems(const char *child_id, const ReplaceDialogRenderContext &ctx,
                   const ReplaceGridToolbarState &toolbar,
                   std::span<const uint16_t> item_ids, bool allow_drag,
                   std::string_view empty_message,
                   uint16_t *clicked_item_out = nullptr);

  void renderMatches(const char *child_id,
                     const ReplaceDialogRenderContext &ctx,
                     const ReplaceGridToolbarState &toolbar,
                     std::span<const Domain::Replace::SimilarItemMatch> matches,
                     bool show_score_chips, bool allow_drag,
                     std::string_view empty_message,
                     uint16_t *clicked_item_out = nullptr);

  void renderBrushes(const char *child_id,
                     const ReplaceDialogRenderContext &ctx,
                     const ReplaceGridToolbarState &toolbar,
                     std::span<const Brushes::IBrush *const> brushes,
                     std::string_view empty_message,
                     const Brushes::IBrush **selected_brush_in_out = nullptr);

private:
  struct FilteredEntry {
    uint16_t item_id = 0u;
    const Brushes::IBrush *brush = nullptr;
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
                                      std::string_view query);

  void syncItemEntries(const ReplaceDialogRenderContext &ctx,
                       const ReplaceGridToolbarState &toolbar,
                       std::span<const uint16_t> item_ids);

  void syncMatchEntries(
      const ReplaceDialogRenderContext &ctx,
      const ReplaceGridToolbarState &toolbar,
      std::span<const Domain::Replace::SimilarItemMatch> matches);

  void syncBrushEntries(const ReplaceDialogRenderContext &ctx,
                        const ReplaceGridToolbarState &toolbar,
                        std::span<const Brushes::IBrush *const> brushes);

  void finalizeSyncedEntries(const ReplaceGridToolbarState &toolbar,
                             bool is_brush_mode);

  void handleCellDragDropSource(int index, const FilteredEntry &entry);

  void renderEntriesGrid(const char *child_id,
                         const ReplaceDialogRenderContext &ctx,
                         const ReplaceGridToolbarState &toolbar,
                         bool is_brush_mode, bool show_score_chips,
                         bool allow_drag, std::string_view empty_message,
                         uint16_t *clicked_item_out,
                         const Brushes::IBrush **selected_brush_in_out);

  void handleItemSelectionClick(int index);
  void renderHoverTooltip(const ReplaceDialogRenderContext &ctx,
                          const PaletteSlotColors &slot_colors,
                          const FilteredEntry *hovered_entry,
                          bool wheel_scrolled, int64_t anim_elapsed_ms);

  bool cache_valid_ = false;
  CacheFingerprint fingerprint_{};
  std::vector<FilteredEntry> entries_;
  std::vector<uint8_t> selected_flags_;
  std::vector<uint16_t> drag_ids_scratch_;
  int selection_anchor_ = -1;
  PaletteTooltipCard tooltip_card_;
};

} // namespace MapEditor::UI::Dialogs
