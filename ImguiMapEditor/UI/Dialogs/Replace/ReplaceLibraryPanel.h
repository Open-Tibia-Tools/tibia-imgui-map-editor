#pragma once

#include "Brushes/Helpers/BrushCatalogHelpers.h"
#include "Core/BrushId.h"
#include "UI/Dialogs/Replace/ReplaceBrushSplitPane.h"
#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"
#include "UI/Dialogs/Replace/ReplaceItemGridWidget.h"
#include "UI/Helpers/AllItemsCatalogCache.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
} // namespace MapEditor::Brushes

namespace MapEditor::UI::Dialogs {

/**
 * Column 1 (ITEM LIBRARY) of the Replace Tool.
 * Hosts 4 tabs:
 *  - Items (shared AllItemsCatalogCache + Hide empty placeholders toggle),
 *  - Brushes (canonical category dropdown + ReplaceBrushSplitPane),
 *  - Viewport (inline [Items N | Brushes M] sub-tabs + scoped brush related items),
 *  - Selection (inline [Items N | Brushes M] sub-tabs + scoped brush related items).
 */
class ReplaceLibraryPanel {
public:
  ReplaceLibraryPanel() = default;
  ~ReplaceLibraryPanel() = default;

  void clearBrushReferences() noexcept;
  void resetSessionState() noexcept;
  bool clearMultiSelection() noexcept;

  void render(const ReplaceDialogRenderContext &ctx,
              ReplaceDialogViewSettings &settings, bool *settings_dirty_out,
              std::optional<size_t> selected_rule_row,
              ReplaceActionList &actions_out);

private:
  enum class ScopeSubTab : uint8_t {
    Items = 0,
    Brushes = 1,
  };

  struct ScopedBrushPaneState {
    ScopeSubTab sub_tab = ScopeSubTab::Items;
    ReplaceItemGridWidget items_grid;
    ReplaceItemGridWidget brushes_grid;
    ReplaceItemGridWidget related_grid;
    std::vector<Core::BrushId> valid_brush_ids;
    Core::BrushId selected_brush_id = Core::InvalidBrushId;
    Core::BrushId last_related_brush_id = Core::InvalidBrushId;
    std::vector<uint16_t> related_item_ids;
    uint64_t last_scope_items_epoch = 0u;
    size_t last_scope_items_size = 0u;
    uint64_t last_brush_epoch = 0u;

    void clearBrushes() noexcept;
    void resetSession() noexcept;
    bool clearMultiSelection() noexcept;
  };

  static constexpr size_t kBrushBucketCount =
      Brushes::Helpers::kReplaceCatalogBucketSpecs.size();

  void syncToolbarFromSettings(const ReplaceDialogViewSettings &settings);
  void syncSettingsFromToolbar(ReplaceDialogViewSettings &settings) const;
  void syncBrushCatalogIfNeeded(const ReplaceDialogRenderContext &ctx);
  void
  rebuildRelatedItemsForSelectedBrush(const Brushes::BrushRegistry *registry);

  void renderItemsTab(const ReplaceDialogRenderContext &ctx,
                      ReplaceDialogViewSettings &settings,
                      bool *settings_dirty_out,
                      std::optional<size_t> selected_rule_row,
                      ReplaceActionList &actions_out);
  void renderBrushesTab(const ReplaceDialogRenderContext &ctx,
                        ReplaceDialogViewSettings &settings,
                        bool *settings_dirty_out,
                        std::optional<size_t> selected_rule_row,
                        ReplaceActionList &actions_out);
  void renderScopedTab(const char *id_prefix, std::string_view scope_name,
                       bool show_refresh_button,
                       const ReplaceDialogRenderContext &ctx,
                       ReplaceDialogViewSettings &settings,
                       bool *settings_dirty_out,
                       std::optional<size_t> selected_rule_row,
                       std::span<const uint16_t> scope_items,
                       uint64_t scope_items_epoch,
                       std::span<const Core::BrushId> scope_brush_ids,
                       ScopedBrushPaneState &pane,
                       std::string_view empty_items_msg,
                       std::string_view empty_brushes_msg,
                       ReplaceActionList &actions_out);

  ReplaceGridToolbarState toolbar_{};
  AllItemsCatalogCache catalog_cache_;
  ReplaceBrushSplitPane brush_split_pane_;
  ReplaceItemGridWidget items_grid_;
  ReplaceItemGridWidget brushes_grid_;
  ReplaceItemGridWidget related_grid_;
  ScopedBrushPaneState viewport_pane_;
  ScopedBrushPaneState selection_pane_;

  const void *last_brush_registry_ = nullptr;
  uint64_t last_brush_epoch_ = 0u;
  std::vector<Core::BrushId> cached_brush_ids_;
  std::array<std::vector<Core::BrushId>, kBrushBucketCount>
      category_bucket_ids_{};
  int selected_category_ = -1; // -1 = All Brushes, 0..7 = bucket index
  Core::BrushId selected_brush_id_ = Core::InvalidBrushId;
  std::vector<uint16_t> related_item_ids_;

  bool viewport_lazy_requested_ = false;
};

} // namespace MapEditor::UI::Dialogs
