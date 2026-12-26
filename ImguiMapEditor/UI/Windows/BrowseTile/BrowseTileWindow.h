#pragma once

#include "Core/Config.h"
#include "Core/INotificationSink.h"
#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Windows/BrowseTile/TileEntityInspector.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
} // namespace Brushes

namespace Core {
class IMapDocumentView;
class ISessionHistoryView;
class ISessionUiState;
struct TeleportPreviewProvider;
} // namespace Core

namespace Domain {
class ChunkedMap;
class Tile;
} // namespace Domain

namespace Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
struct ViewSettings;
namespace Properties {
class PropertyUniquenessIndex;
} // namespace Properties
namespace Selection {
class SelectionService;
} // namespace Selection
} // namespace Services

namespace UI {

namespace BrowseTile {
class ItemsListRenderer;
class SpawnCreatureRenderer;
struct ItemListAction;
enum class SpawnCreatureActionKind : uint8_t;
} // namespace BrowseTile

/**
 * Dockable Tile Properties inspector panel ("Window -> Tile Properties", Ctrl+B).
 *
 * Pure UI view coordinating ItemsListRenderer (left-top), SpawnCreatureRenderer
 * (left-bottom), and TileEntityInspector (right column, CommitOnDeactivate).
 * All cross-layer actions route through designated-initializer Callbacks.
 */
class BrowseTileWindow {
public:
  struct Callbacks {
    std::function<void(const Services::Properties::PropertyTarget &)>
        on_open_properties;
    std::function<void(const Domain::Position &, uint64_t,
                       std::optional<size_t>)>
        on_open_container_add;
    std::function<bool(const Domain::Position &, uint64_t, size_t)>
        on_remove_container_item;
    std::function<void(const Domain::Position &)> on_jump_to_pos;
    std::function<void(const Services::Properties::PropertyTarget &)>
        on_pick_teleport_on_map;
    std::function<bool(const Domain::Position &, uint64_t)> on_rotate_item;
    std::function<bool(const Domain::Position &, uint64_t)> on_switch_door;
    std::function<void(uint16_t)> on_select_raw;
    std::function<void(Core::NotificationLevel, std::string_view)> on_notify;
  };

  BrowseTileWindow();
  ~BrowseTileWindow();

  void setMap(Domain::ChunkedMap *map, Services::ClientDataService *client_data,
              Services::SpriteManager *sprite_manager);
  void setSession(Core::IMapDocumentView *document,
                  Core::ISessionHistoryView *history);
  void setSelection(const Services::Selection::SelectionService *selection);
  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *tech_items);
  void setBrushRegistry(const Brushes::BrushRegistry *brushes);
  void setAppSettings(const Services::AppSettings *app_settings);
  void setViewSettings(const Services::ViewSettings *view_settings);
  void setUniquenessIndex(
      Services::Properties::PropertyUniquenessIndex *uniqueness_index);
  void setTeleportPreviewProvider(
      const Core::TeleportPreviewProvider *provider);
  void setCallbacks(Callbacks callbacks);

  void render(bool *p_visible = nullptr);

  [[nodiscard]] bool isVisible() const noexcept { return visible_; }
  void setVisible(bool visible) noexcept { visible_ = visible; }
  void toggleVisible() noexcept { visible_ = !visible_; }
  void requestFocus() noexcept { focus_requested_ = true; }

  void saveState(Core::ISessionUiState &ui_state);
  void restoreState(const Core::ISessionUiState &ui_state);

  // Deferred ABA selection: focuses the requested entity on the next sync/render.
  void selectEntityByInstanceId(uint64_t instance_id) noexcept {
    pending_select_instance_id_ = instance_id;
  }

  // Read-only inspection accessors
  [[nodiscard]] const Domain::Position &getCurrentPosition() const noexcept {
    return current_pos_;
  }
  [[nodiscard]] const Services::Properties::PropertyTarget &
  getSelectedTarget() const noexcept {
    return selected_target_;
  }
  [[nodiscard]] const Services::Properties::ItemPropertyEdit &
  getItemEdit() const noexcept {
    return inspector_.getItemEdit();
  }
  [[nodiscard]] const Services::Properties::CreaturePropertyEdit &
  getCreatureEdit() const noexcept {
    return inspector_.getCreatureEdit();
  }
  [[nodiscard]] const Services::Properties::SpawnPropertyEdit &
  getSpawnEdit() const noexcept {
    return inspector_.getSpawnEdit();
  }
  [[nodiscard]] const Services::Properties::ValidationResult &
  getValidation() const noexcept {
    return inspector_.getValidation();
  }
  [[nodiscard]] bool hasPendingSelection() const noexcept {
    return pending_select_instance_id_ != 0u;
  }

private:
  void resetInspectorState() noexcept;
  void refreshFromSelection();
  [[nodiscard]] BrowseTile::TileEntityInspector::Context
  buildInspectorContext() const;
  void renderItemsColumn();
  void renderPropertiesColumn();
  void renderTileProperties();
  void renderFooter() const;
  void handleItemListAction(const BrowseTile::ItemListAction &action);
  void handleSpawnCreatureAction(BrowseTile::SpawnCreatureActionKind action);
  void deleteTarget(const Services::Properties::PropertyTarget &target);
  void ensureRenderersInitialized();
  [[nodiscard]] std::optional<size_t>
  findSelectedItemStackIndex() const noexcept;

  Domain::ChunkedMap *map_ = nullptr;
  Services::ClientDataService *client_data_ = nullptr;
  Services::SpriteManager *sprite_manager_ = nullptr;
  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  const Brushes::BrushRegistry *brushes_ = nullptr;
  const Services::AppSettings *app_settings_ = nullptr;
  const Services::ViewSettings *view_settings_ = nullptr;
  Services::Properties::PropertyUniquenessIndex *uniqueness_index_ = nullptr;
  const Core::TeleportPreviewProvider *teleport_preview_provider_ = nullptr;
  const Services::Selection::SelectionService *selection_ = nullptr;
  Core::IMapDocumentView *document_ = nullptr;
  Core::ISessionHistoryView *history_ = nullptr;
  Callbacks callbacks_{};

  Domain::Position current_pos_{-1, -1, -1};
  const Domain::Tile *current_tile_ = nullptr;
  Services::Properties::PropertyTarget selected_target_{};
  uint64_t pending_select_instance_id_ = 0;

  BrowseTile::TileEntityInspector inspector_;
  std::unique_ptr<BrowseTile::ItemsListRenderer> items_list_renderer_;
  std::unique_ptr<BrowseTile::SpawnCreatureRenderer> spawn_creature_renderer_;

  bool visible_ = true;
  bool focus_requested_ = false;
  int32_t max_spawn_radius_ = Config::Spawn::MAX_RADIUS;
};

} // namespace UI
} // namespace MapEditor
