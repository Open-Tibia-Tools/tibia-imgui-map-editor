#pragma once
#include "Domain/Position.h"
#include "UI/Widgets/Properties/PropertyPanelRenderer.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

// Forward declarations for new renderers
namespace MapEditor::UI::BrowseTile {
class ItemsListRenderer;
class SpawnCreatureRenderer;
enum class ToolbarAction;
} // namespace MapEditor::UI::BrowseTile

namespace MapEditor {
namespace Services::Selection {
class SelectionService;
}

namespace Domain {
class Tile;
class Item;
class ChunkedMap;
} // namespace Domain

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace Core {
class IMapDocumentView;
class ISessionHistoryView;
class ISessionUiState;
}

namespace UI {

/**
 * Dockable widget to browse items on the selected tile.
 *
 * Features:
 * - Two-column layout: items list (left), tile properties (right)
 * - Shows ground item + stacked items
 * - Displays tile flags, position, house/spawn associations
 * - Prepared for future properties panel integration
 */
class BrowseTileWindow {
public:
  BrowseTileWindow();
  ~BrowseTileWindow();

  /**
   * Set map and client data sources (called on tab switch)
   */
  void setMap(Domain::ChunkedMap *map, Services::ClientDataService *clientData,
              Services::SpriteManager *spriteManager);
  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *techItems);

  /**
   * Set narrow document & history session views for item/tile edits (undo/redo)
   */
  void setSession(Core::IMapDocumentView *document,
                  Core::ISessionHistoryView *history);
  void setSelectRawCallback(std::function<void(uint16_t)> cb) {
    on_select_raw_ = std::move(cb);
  }
  void setCanSwitchDoorCallback(
      std::function<bool(const Domain::Position &, const Domain::Item *)> cb) {
    can_switch_door_ = std::move(cb);
  }
  void setSwitchDoorCallback(
      std::function<bool(const Domain::Position &, const Domain::Item *)> cb) {
    on_switch_door_ = std::move(cb);
  }
  void setDoorOpenStateCallback(
      std::function<std::optional<bool>(const Domain::Position &,
                                        const Domain::Item *)>
          cb) {
    get_door_open_state_ = std::move(cb);
  }

  /**
   * Set current selection (called when selection changes)
   */
  void setSelection(const Services::Selection::SelectionService *selection);

  /**
   * Render the window
   * @param p_visible Optional visibility flag for ImGui to manage
   */
  void render(bool *p_visible = nullptr);

  // Window visibility
  bool isVisible() const { return visible_; }
  void setVisible(bool visible) { visible_ = visible; }
  void toggleVisible() { visible_ = !visible_; }

  // Session state persistence
  void saveState(Core::ISessionUiState &ui_state);
  void restoreState(const Core::ISessionUiState &ui_state);

  // Programmatic selection (for syncing with map viewport clicks)
  void selectItemByServerId(uint16_t server_id);
  void selectSpawn();
  void selectCreature();

private:
  void renderItemsColumn();
  void renderPropertiesColumn();
  void handleToolbarAction(BrowseTile::ToolbarAction action,
                           const Domain::Item *toolbar_item);
  void renderFooter() const;
  void renderTileProperties();
  void refreshFromSelection();
  void ensureRenderersInitialized();

  Domain::ChunkedMap *map_ = nullptr;                  // Non-owning
  Services::ClientDataService *client_data_ = nullptr; // Non-owning
  Services::SpriteManager *sprite_manager_ = nullptr;  // Non-owning
  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  const Services::Selection::SelectionService *selection_ =
      nullptr; // Non-owning

  // Cached tile data (refreshed when selection changes)
  Domain::Position current_pos_;
  const Domain::Tile *current_tile_ = nullptr;

  // Item selection state
  int selected_index_ = -1;     // Index in display list, -1 = none, 0 = ground
  bool spawn_selected_ = false; // True if spawn row selected
  bool creature_selected_ = false; // True if creature row selected

  // Narrow session views for undo/redo & tile mutation notifications
  Core::IMapDocumentView *document_ = nullptr;
  Core::ISessionHistoryView *history_ = nullptr;
  std::function<void(uint16_t)> on_select_raw_;
  std::function<bool(const Domain::Position &, const Domain::Item *)>
      can_switch_door_;
  std::function<bool(const Domain::Position &, const Domain::Item *)>
      on_switch_door_;
  std::function<std::optional<bool>(const Domain::Position &,
                                    const Domain::Item *)>
      get_door_open_state_;

  // Property panel renderer for right column
  Properties::PropertyPanelRenderer property_renderer_;

  // Delegated Renderers
  std::unique_ptr<BrowseTile::ItemsListRenderer> items_list_renderer_;
  std::unique_ptr<BrowseTile::SpawnCreatureRenderer> spawn_creature_renderer_;

  // Helper to get the currently selected item
  Domain::Item *getSelectedItem();

  bool visible_ = true;
};

} // namespace UI
} // namespace MapEditor
