#pragma once

#include "Brushes/Helpers/BrushCatalogHelpers.h"
#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"
#include "UI/Dialogs/Replace/ReplaceItemGridWidget.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace MapEditor::Brushes {
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::UI::Dialogs {

/**
 * Shared split-pane view for browsing Brushes on top + collapsible Related
 * Items (with [+All], Strict doors, and Auto-Match) on the bottom, plus helper
 * controls for the Brush category dropdown and Viewport/Selection sub-tab pill.
 */
class ReplaceBrushSplitPane {
public:
  struct RenderParams {
    const char *id_prefix = "brush_split";
    const ReplaceDialogRenderContext *ctx = nullptr;
    const ReplaceGridToolbarState *toolbar = nullptr;
    ReplaceDialogViewSettings *settings = nullptr;
    bool *settings_dirty_out = nullptr;
    ReplaceItemGridWidget *brushes_grid = nullptr;
    ReplaceItemGridWidget *related_grid = nullptr;
    std::span<const Brushes::IBrush *const> brushes{};
    const Brushes::IBrush **selected_brush_in_out = nullptr;
    std::span<const uint16_t> related_item_ids{};
    std::span<const uint16_t> drag_scope_filter_sorted{};
    std::string_view empty_brushes_msg{};
    std::string_view empty_related_msg{};
    bool *reset_category_clicked_out = nullptr;
    const char *reset_category_label = nullptr;
  };

  void render(const RenderParams &p, ReplaceActionList &actions_out);

  static void renderCategoryDropdown(
      int &selected_category_in_out, size_t total_brush_count,
      const std::array<std::vector<const Brushes::IBrush *>,
                       Brushes::Helpers::kReplaceCatalogBucketSpecs.size()>
          &category_buckets);

  static void renderScopeSubTabPill(const char *id_prefix,
                                    bool &brushes_active_in_out,
                                    size_t item_count, size_t brush_count,
                                    std::string_view scope_name,
                                    bool show_counts, float frame_h);

private:
  float split_ratio_ = 0.50f;
};

} // namespace MapEditor::UI::Dialogs
