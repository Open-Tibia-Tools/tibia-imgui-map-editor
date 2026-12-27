#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "Domain/Search/FindItemFilter.h"
#include "Domain/Search/SearchTypes.h"
#include "Services/AppSettings.h"
#include "Services/Search/ItemCatalogService.h"
#include "UI/Widgets/Search/FindItemResultsView.h"

namespace MapEditor::Brushes {
class BrushRegistry;
} // namespace MapEditor::Brushes

namespace MapEditor::Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace MapEditor::Services

namespace MapEditor::UI::Dialogs {

/**
 * Typed action emitted when the user triggers "Search Map" (or double-left
 * clicks an entry in SearchAndSelect mode).
 */
struct SearchMapAction {
  Domain::Search::SearchScope scope = Domain::Search::SearchScope::Map;
  bool is_creature = false;
  uint32_t server_id = 0;
  std::string creature_name;
  std::string display_name;
};

/**
 * Typed action emitted when the user triggers "Search Filtered" in
 * SearchAndSelect mode. Contains ALL matching item IDs and creature names with
 * no arbitrary cap or confirmation prompt.
 */
struct SearchFilteredAction {
  Domain::Search::SearchQuery search_query;
};

/**
 * Typed action emitted when the user clicks "Select Item" or double-right
 * clicks an entry in SearchAndSelect mode. Closes the dialog so the caller
 * immediately activates the brush and jumps to it in the palette.
 */
struct SelectItemAction {
  bool is_creature = false;
  uint32_t server_id = 0;
  std::string creature_name;
  bool is_npc = false;
};

/**
 * Typed action emitted when the user confirms a choice in ConfirmOnly mode
 * (e.g. Selection -> Find Item on Selection, or reusable item pickers).
 */
struct ConfirmItemAction {
  Domain::Search::SearchScope scope = Domain::Search::SearchScope::Map;
  bool is_creature = false;
  uint32_t server_id = 0;
  std::string creature_name;
  std::string display_name;
  bool is_npc = false;
};

/**
 * Typed action emitted when the user cancels or closes the dialog.
 */
struct CancelledAction {};

using FindItemDialogResult =
    std::variant<std::monostate, SearchMapAction, SearchFilteredAction,
                 SelectItemAction, ConfirmItemAction, CancelledAction>;

/**
 * Non-owning per-frame render context for FindItemDialog.
 */
struct FindItemDialogRenderContext {
  Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Brushes::BrushRegistry *brush_registry = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  Services::Search::ItemCatalogService *catalog_service = nullptr;
  Services::AppSettings *app_settings = nullptr;
  bool *settings_dirty_out = nullptr;
};

/**
 * Dual-mode Search & Item Picker dialog ("Search for Item" / "Jump to Item" /
 * "Search on Selection"). Owned by value in DialogContainer; stores zero raw
 * ItemType* or CreatureType* pointers between frames.
 */
class FindItemDialog {
public:
  FindItemDialog() = default;
  ~FindItemDialog() = default;

  /**
   * Opens the dialog with the requested mode/constraints. When action_set is
   * SearchAndSelect and settings is non-null, restores persisted
   * SearchFinderSettings. ConfirmOnly always uses clean transient state.
   */
  void open(const Domain::Search::FindItemOpenOptions &options,
            const Services::AppSettings *settings = nullptr);

  /**
   * Closes the dialog immediately (e.g. on session unbind or client unload).
   * If settings is provided and the dialog was open in SearchAndSelect mode,
   * writes current finder state back to settings->searchFinder.
   */
  void close(Services::AppSettings *settings = nullptr);

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }

  [[nodiscard]] const Domain::Search::FindItemOpenOptions &
  openOptions() const noexcept {
    return options_;
  }
  [[nodiscard]] const std::vector<size_t> &filteredIndices() const noexcept {
    return filtered_indices_;
  }
  [[nodiscard]] size_t filteredResultCount() const noexcept {
    return filtered_indices_.size();
  }

  [[nodiscard]] bool shouldSuppressCanvasRightClick() const noexcept {
    return results_view_.shouldSuppressCanvasRightClick();
  }

  [[nodiscard]] bool consumeSettingsDirty() noexcept {
    const bool dirty = settings_dirty_;
    settings_dirty_ = false;
    return dirty;
  }

  [[nodiscard]] FindItemDialogResult
  render(const FindItemDialogRenderContext &ctx);

private:
  Services::Search::ItemCatalogService &
  resolveCatalog(const FindItemDialogRenderContext &ctx) noexcept;
  void enforceQueryConstraints() noexcept;
  void syncCatalogIfNeeded(const FindItemDialogRenderContext &ctx,
                           Services::Search::ItemCatalogService &catalog);
  void persistState(Services::AppSettings *settings,
                    bool *settings_dirty_out = nullptr);
  void resetFiltersAndQuery();
  [[nodiscard]] bool hasClearableCriteria() const noexcept;

  void renderLeftSidebar(float body_h, bool &search_input_active_out);
  void renderRightToolbar(const FindItemDialogRenderContext &ctx);
  void renderRightPane(const FindItemDialogRenderContext &ctx,
                       const Widgets::Search::FindItemResultsViewContext &view_ctx,
                       float body_h,
                       Widgets::Search::FindItemViewEvent &view_event_out);
  void renderFooter(const Widgets::Search::FindItemResultsViewContext &view_ctx,
                    Services::Search::ItemCatalogService &catalog,
                    FindItemDialogResult &result_out);

  [[nodiscard]] FindItemDialogResult
  emitSelectionAction(const Services::Search::CatalogEntry &entry,
                      bool is_select_item, bool is_confirm);
  [[nodiscard]] FindItemDialogResult
  emitSearchFilteredAction(const Services::Search::ItemCatalogService &catalog);
  [[nodiscard]] FindItemDialogResult
  triggerDefaultAction(const Widgets::Search::FindItemResultsViewContext &view_ctx);

  bool is_open_ = false;
  bool just_opened_ = false;
  bool focus_search_requested_ = false;
  bool pending_tab_sync_ = false;
  bool catalog_dirty_ = true;
  bool settings_dirty_ = false;

  Domain::Search::FindItemOpenOptions options_{};
  Domain::Search::FindItemQuery query_{};
  std::array<char, 256> query_buf_{};
  Services::SearchFinderSettings ui_state_{};
  bool fallback_decay_markers_ = true;

  bool has_session_state_ = false;
  Services::SearchFinderSettings session_state_{};

  const Services::ClientDataService *last_client_data_ = nullptr;
  uint64_t last_catalog_epoch_ = 0;
  uint64_t results_revision_ = 0;
  std::vector<size_t> filtered_indices_;

  Services::Search::ItemCatalogService fallback_catalog_;
  Widgets::Search::FindItemResultsView results_view_;
};

} // namespace MapEditor::UI::Dialogs
