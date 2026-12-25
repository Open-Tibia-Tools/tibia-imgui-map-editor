#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "Core/UiAnimationMode.h"
#include "Domain/Position.h"
#include "Domain/Search/FindItemFilter.h"
#include "Domain/Search/SearchSessionState.h"
#include "Domain/Search/SearchTypes.h"
#include "Services/Search/SearchResultProjector.h"

namespace MapEditor::Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace MapEditor::Services

namespace MapEditor::UI::Panels {

/**
 * Emitted when the user activates a child search match (left-click,
 * double-click, Enter, or "Jump to Position"). Moves camera + floor without
 * altering map selection.
 */
struct JumpToEntryAction {
  Domain::Position position{};
  uint32_t item_id = 0;
  uint64_t entity_instance_id = 0;
  Domain::Search::SearchResultKind kind =
      Domain::Search::SearchResultKind::GenericItem;
  bool is_removed = false;
};

/**
 * Emitted to jump the camera + floor to an arbitrary map position (e.g.
 * "Jump to Teleport Destination").
 */
struct JumpToPositionAction {
  Domain::Position position{};
};

/**
 * Emitted from the right-click context menu ("Select Tile on Map").
 */
struct SelectTileAction {
  Domain::Position position{};
};

/**
 * Emitted from batch / group actions to select multiple deduplicated map tiles.
 */
struct SelectMultipleTilesAction {
  std::vector<Domain::Position> positions;
};

/**
 * Emitted after copying "x, y, z" to the clipboard so callers may display toast
 * feedback.
 */
struct CopyPositionAction {
  Domain::Position position{};
};

/**
 * Emitted after copying multiple newline-separated positions to the clipboard.
 */
struct CopyBatchPositionsAction {
  size_t count = 0;
};

/**
 * Emitted from the right-click context menu ("Open Properties...").
 * Callers resolve the live tile entity via (position, entity_instance_id).
 */
struct OpenPropertiesAction {
  Domain::Position position{};
  uint64_t entity_instance_id = 0;
  Domain::Search::SearchResultKind kind =
      Domain::Search::SearchResultKind::GenericItem;
  uint32_t item_id = 0;
  bool is_in_container = false;
};

/**
 * Emitted from the right-click context menu ("Select Brush in Palette").
 * Carries a FindItemSelectionKey (item server ID or creature name) plus is_npc.
 */
struct SelectInPaletteAction {
  Domain::Search::FindItemSelectionKey key{};
  bool is_npc = false;
};

/**
 * Emitted to clear editable properties on a single live map item instance.
 */
struct ClearItemPropertiesAction {
  Domain::Position position{};
  uint64_t entity_instance_id = 0;
  uint32_t item_id = 0;
  std::string item_name;
};

/**
 * Emitted from a group header or multi-selection context menu to clear
 * editable properties across multiple live item instances.
 */
struct ClearGroupPropertiesAction {
  std::vector<std::pair<Domain::Position, uint64_t>> targets;
  std::string group_title;
  bool is_multi_selection = false;
};

/**
 * Emitted when the user clicks the toolbar Refresh button.
 */
struct RefreshSearchAction {};

/**
 * Emitted when the user clicks the progress bar Cancel button.
 */
struct CancelSearchAction {};

/**
 * Emitted when the user clicks the toolbar "Find Item..." shortcut button.
 */
struct OpenFindItemAction {};

using SearchResultsPanelAction =
    std::variant<std::monostate, JumpToEntryAction, JumpToPositionAction,
                 SelectTileAction, SelectMultipleTilesAction,
                 CopyPositionAction, CopyBatchPositionsAction,
                 OpenPropertiesAction, SelectInPaletteAction,
                 ClearItemPropertiesAction, ClearGroupPropertiesAction,
                 RefreshSearchAction, CancelSearchAction, OpenFindItemAction>;

/**
 * Non-owning per-frame render context passed to SearchResultsPanel::render().
 */
struct SearchResultsPanelRenderContext {
  Domain::Search::SearchSessionState *state = nullptr;
  Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  uint64_t current_mutation_epoch = 0;
  UiAnimationMode animation_mode = UiAnimationMode::OnHover;
  int64_t elapsed_ms = 0;
};

/**
 * Dockable "Search Results" panel displaying grouped, virtualized,
 * variable-height search matches (38/44/74 px cards) with live filtering,
 * sorting, staleness-aware refresh, non-blocking scan progress, keyboard
 * navigation, and right-click actions.
 */
class SearchResultsPanel {
public:
  SearchResultsPanel() = default;
  ~SearchResultsPanel() = default;

  SearchResultsPanel(const SearchResultsPanel &) = delete;
  SearchResultsPanel &operator=(const SearchResultsPanel &) = delete;

  void open() noexcept {
    open_ = true;
    focus_requested_ = true;
  }

  void close() noexcept { open_ = false; }

  [[nodiscard]] bool isOpen() const noexcept { return open_; }

  void setOpen(bool open) noexcept { open_ = open; }

  void requestFocus() noexcept { focus_requested_ = true; }

  void invalidateProjection() noexcept { projector_.invalidate(); }

  [[nodiscard]] SearchResultsPanelAction
  render(const SearchResultsPanelRenderContext &ctx);

private:
  void syncSessionTracking(Domain::Search::SearchSessionState *state);
  void renderToolbar(const SearchResultsPanelRenderContext &ctx,
                     SearchResultsPanelAction &action);
  void renderProgressBar(const Domain::Search::SearchProgress &progress,
                         SearchResultsPanelAction &action);
  void renderResultList(const SearchResultsPanelRenderContext &ctx,
                        const Services::Search::RowHeights &row_heights,
                        float footer_reserve, bool panel_focused,
                        SearchResultsPanelAction &action);
  void handleKeyboardNavigation(Domain::Search::SearchSessionState &state,
                                const Services::Search::RowHeights &row_heights,
                                SearchResultsPanelAction &action);
  void renderStatusBar(const Domain::Search::SearchSessionState *state,
                       float status_bar_h, float status_line_h) const;

  bool open_ = false;
  bool focus_requested_ = false;
  bool filter_input_active_ = false;
  bool reset_scroll_to_top_ = false;
  bool pending_scroll_to_selection_ = false;

  const Domain::Search::SearchSessionState *last_state_ptr_ = nullptr;
  uint64_t last_results_version_ = 0;

  int32_t context_group_idx_ = -1;
  int32_t context_entry_idx_ = -1;

  std::array<char, 256> filter_buf_{};
  Services::Search::SearchResultProjector projector_;
};

} // namespace MapEditor::UI::Panels
