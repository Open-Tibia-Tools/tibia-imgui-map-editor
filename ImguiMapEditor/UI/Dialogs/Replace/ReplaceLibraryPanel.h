#pragma once

#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"
#include "UI/Dialogs/Replace/ReplaceItemGridWidget.h"

#include <cstdint>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::UI::Dialogs {

/**
 * Column 1 (ITEM LIBRARY) of the Replace Tool.
 * Hosts 4 tabs: Items, Brushes (top brush list keyed by const IBrush* + bottom
 * Related Items with Auto-Match & P10 Strict doors toggle), Viewport, Selection.
 */
class ReplaceLibraryPanel {
public:
  ReplaceLibraryPanel() = default;
  ~ReplaceLibraryPanel() = default;

  void clearBrushReferences() noexcept;
  void resetSessionState() noexcept;

  void render(const ReplaceDialogRenderContext &ctx,
              ReplaceDialogViewSettings &settings,
              bool *settings_dirty_out, ReplaceActionList &actions_out);

private:
  void syncToolbarFromSettings(const ReplaceDialogViewSettings &settings);
  void syncSettingsFromToolbar(ReplaceDialogViewSettings &settings) const;
  void syncBrushCatalogIfNeeded(const ReplaceDialogRenderContext &ctx);
  void rebuildRelatedItemsForSelectedBrush();

  void renderBrushesTab(const ReplaceDialogRenderContext &ctx,
                        ReplaceDialogViewSettings &settings,
                        bool *settings_dirty_out,
                        ReplaceActionList &actions_out);

  ReplaceGridToolbarState toolbar_{};
  ReplaceItemGridWidget items_grid_;
  ReplaceItemGridWidget brushes_grid_;
  ReplaceItemGridWidget related_grid_;
  ReplaceItemGridWidget viewport_grid_;
  ReplaceItemGridWidget selection_grid_;

  const Brushes::BrushRegistry *last_brush_registry_ = nullptr;
  uint64_t last_brush_epoch_ = 0u;
  std::vector<const Brushes::IBrush *> cached_brushes_;
  const Brushes::IBrush *selected_brush_ = nullptr;
  std::vector<uint16_t> related_item_ids_;

  float brush_split_ratio_ = 0.50f;
  bool viewport_lazy_requested_ = false;
};

} // namespace MapEditor::UI::Dialogs
