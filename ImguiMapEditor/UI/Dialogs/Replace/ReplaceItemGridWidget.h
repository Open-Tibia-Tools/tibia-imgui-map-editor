#pragma once

#include "Domain/Replace/ReplaceTypes.h"
#include "Services/AppSettings.h"
#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "UI/Widgets/PaletteTooltipCard.h"

#include <array>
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
 * Shared toolbar state for ReplaceLibraryPanel and SmartSuggestionsPanel grids.
 */
struct ReplaceGridToolbarState {
  Services::PaletteSortKey sort_key = Services::PaletteSortKey::Default;
  Services::PaletteSortDirection sort_dir =
      Services::PaletteSortDirection::Ascending;
  int tile_size = 32;
  int grid_spacing = 4;
  bool show_labels = false;
  bool show_brush_indicator = true;
  bool show_similarity_scores = true; // P01
  std::array<char, 128> filter_buf{};

  [[nodiscard]] std::string_view filterText() const noexcept {
    return std::string_view(filter_buf.data());
  }

  void clearFilter() noexcept { filter_buf[0] = '\0'; }
};

/**
 * Renders the compact square icon-only toolbar (Sort Asc/Desc, Labels, Size,
 * Brush Indicator, Grid Spacing, optional P01 Similarity Score %, and Search).
 * Returns true if any view/filter state changed.
 */
bool renderReplaceGridToolbar(const char *id_prefix,
                              ReplaceGridToolbarState &state,
                              bool show_score_toggle,
                              bool *view_prefs_changed_out = nullptr);

/**
 * Reusable virtualized item & brush grid widget for the Replace Tool.
 * Supports ImGuiListClipper justified layout, PaletteSlotRenderer slots,
 * P01 similarity score micro-chips, Ctrl/Shift multi-select, "TME_ITEM_DRAG"
 * source payloads, and PaletteTooltipCard hover previews.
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
    float score = -1.0f;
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

  void sortFilteredEntries(const ReplaceDialogRenderContext &ctx,
                           const ReplaceGridToolbarState &toolbar,
                           bool is_brush_mode);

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
