#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "Core/UiAnimationMode.h"
#include "Domain/Search/FindItemFilter.h"
#include "Services/AppSettings.h"
#include "Services/Search/ItemCatalogService.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "UI/Widgets/PaletteTooltipCard.h"

namespace MapEditor::Brushes {
class BrushRegistry;
} // namespace MapEditor::Brushes

namespace MapEditor::Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace MapEditor::Services

namespace MapEditor::UI::Widgets::Search {

/**
 * Display and interaction configuration for FindItemResultsView.
 */
struct FindItemResultsViewOptions {
  bool grid_mode = true;
  int tile_size = Services::SearchFinderSettings::DEFAULT_TILE_SIZE;
  int grid_spacing = Services::SearchFinderSettings::DEFAULT_GRID_SPACING;
  bool show_labels = false;
  bool show_brush_indicator = true;
  bool show_decay_markers = true;
  bool allow_right_double_click = true;
  UiAnimationMode animation_mode = UiAnimationMode::OnHover;
  bool tooltips_enabled = true;
  int tooltip_delay_ms = Services::AppSettings::DEFAULT_PALETTE_TOOLTIP_DELAY_MS;
  int tooltip_tile_size =
      Services::AppSettings::DEFAULT_PALETTE_TOOLTIP_TILE_SIZE;
};

/**
 * Non-owning per-frame render inputs for FindItemResultsView.
 * Never caches ItemType* or CreatureType* pointers across frames.
 */
struct FindItemResultsViewContext {
  const std::vector<Services::Search::CatalogEntry> *entries = nullptr;
  std::span<const size_t> filtered_indices{};
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Brushes::BrushRegistry *brush_registry = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  FindItemResultsViewOptions options{};
  uint64_t results_revision = 0;
};

/**
 * User interaction event emitted by FindItemResultsView::render().
 */
enum class FindItemViewEvent : uint8_t {
  None = 0,
  SelectionChanged,
  DoubleLeftActivate,
  DoubleRightSelect,
};

/**
 * Virtualized List & Grid catalog viewer for FindItemDialog.
 * Synchronizes selection by value-only FindItemSelectionKey across view modes,
 * supports keyboard navigation even while search text has focus, and enforces
 * an ImGui RMB-release guard on double-right-click selection.
 */
class FindItemResultsView {
public:
  FindItemResultsView() = default;
  ~FindItemResultsView() = default;

  /**
   * Renders either the virtualized List table or justified Grid view and
   * returns any selection/activation event from this frame.
   */
  [[nodiscard]] FindItemViewEvent render(const FindItemResultsViewContext &ctx);

  /**
   * Handles Up/Down/Left/Right/PgUp/PgDn/Home/End navigation keys and scrolls
   * the newly selected entry into view. Set allow_horizontal_and_ends=false
   * while a non-empty text input has focus so Left/Right/Home/End still edit
   * text while Up/Down/PgUp/PgDn navigate results.
   */
  bool handleNavigationKey(const FindItemResultsViewContext &ctx,
                           bool allow_horizontal_and_ends);

  /**
   * Synchronizes the internal selected position with filtered_indices and
   * selected_key_. Automatically selects index 0 when the prior key is absent
   * from a non-empty result list.
   */
  void syncSelection(const FindItemResultsViewContext &ctx);

  void setSelectedKey(Domain::Search::FindItemSelectionKey key);

  [[nodiscard]] const Domain::Search::FindItemSelectionKey &
  selectedKey() const noexcept {
    return selected_key_;
  }

  [[nodiscard]] int selectedPosition() const noexcept { return selected_pos_; }

  [[nodiscard]] const Services::Search::CatalogEntry *
  selectedEntry(const FindItemResultsViewContext &ctx) const noexcept;

  void requestScrollToSelection() noexcept { scroll_to_selection_ = true; }

  /**
   * Clears transient hover, tooltip, and pending RMB state (preserves any
   * active 1-frame canvas RMB suppression window).
   */
  void reset() noexcept;

  /**
   * True while an RMB double-click release is pending or during the 1-frame
   * post-dismissal guard so MapPanel does not open its context menu on release.
   */
  [[nodiscard]] bool shouldSuppressCanvasRightClick() const noexcept;

private:
  void renderEmptyState() const;
  void renderListView(const FindItemResultsViewContext &ctx,
                      const PaletteSlotColors &slot_colors,
                      FindItemViewEvent &out_event,
                      const Services::Search::CatalogEntry *&hovered_out,
                      bool &wheel_scrolled_out);
  void renderGridView(const FindItemResultsViewContext &ctx,
                      const PaletteSlotColors &slot_colors,
                      FindItemViewEvent &out_event,
                      const Services::Search::CatalogEntry *&hovered_out);
  void handleItemMouseInteraction(const FindItemResultsViewContext &ctx,
                                  int pos, bool hovered, bool left_clicked,
                                  FindItemViewEvent &out_event);
  void renderGridHoverPill(const Services::Search::CatalogEntry &entry,
                           ImVec2 win_min, ImVec2 win_max) const;
  void renderHoverTooltip(const FindItemResultsViewContext &ctx,
                          const PaletteSlotColors &slot_colors,
                          const Services::Search::CatalogEntry *hovered_entry,
                          bool wheel_scrolled);
  void selectPosition(const FindItemResultsViewContext &ctx, int pos,
                      bool scroll_into_view);

  Domain::Search::FindItemSelectionKey selected_key_{};
  int selected_pos_ = -1;
  uint64_t last_results_revision_ = 0;
  uint64_t last_catalog_epoch_ = 0;
  const Services::ClientDataService *last_client_data_ = nullptr;
  bool last_grid_mode_ = true;

  int last_grid_columns_ = 1;
  int last_page_rows_ = 6;
  bool scroll_to_selection_ = false;

  bool pending_rmb_select_ = false;
  int suppress_canvas_rmb_until_frame_ = -1;
  int64_t anim_elapsed_ms_ = 0;

  PaletteTooltipCard tooltip_card_;
};

} // namespace MapEditor::UI::Widgets::Search
