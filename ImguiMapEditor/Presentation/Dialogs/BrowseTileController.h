#pragma once

#include "Core/Config.h"
#include "Domain/Position.h"
#include "Presentation/Dialogs/ValidationWarningQueue.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Map/MapContextAction.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include <cstdint>
#include <functional>
#include <optional>

namespace MapEditor {

namespace Brushes {
class BrushController;
class BrushRegistry;
} // namespace Brushes

namespace Core {
class IMapDocumentView;
class ISessionHistoryView;
} // namespace Core

namespace Domain {
struct SelectionSettings;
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
} // namespace Services

namespace Presentation {

/**
 * Value-ownable Presentation controller for the dockable BrowseTileWindow
 * ("Tile Properties"). Orchestrates view rendering and owns ALL map/history
 * mutations, validation warning confirmations (with "Go To Conflict" camera
 * jump), and session-scoped cleanup.
 */
class BrowseTileController {
public:
  using SessionID = uint64_t;

  struct ProcessContext {
    UI::BrowseTileWindow *window = nullptr;
    UI::ConfirmationDialog *confirm_dialog = nullptr;
    Core::IMapDocumentView *document = nullptr;
    Core::ISessionHistoryView *history = nullptr;
    Services::ClientDataService *client_data = nullptr;
    Services::SpriteManager *sprite_manager = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
    const Brushes::BrushRegistry *brushes = nullptr;
    Brushes::BrushRegistry *mutable_brushes = nullptr;
    const Brushes::BrushController *brush_controller = nullptr;
    const Services::AppSettings *app_settings = nullptr;
    const Services::ViewSettings *view_settings = nullptr;
    const Domain::SelectionSettings *selection_settings = nullptr;
    Services::Properties::PropertyUniquenessIndex *uniqueness_index = nullptr;
    SessionID active_session_id = 0;
    int32_t max_spawn_radius = Config::Spawn::MAX_RADIUS;
    bool *p_visible = nullptr;

    std::function<void(const Services::Properties::PropertyTarget &)>
        on_open_properties;
    std::function<void(const Domain::Position &)> on_jump_to_pos;
    std::function<void(const Services::Properties::PropertyTarget &)>
        on_pick_teleport_on_map;
    std::function<void(const Domain::Position &, uint64_t)>
        on_open_container_add;
    std::function<void(uint16_t)> on_select_raw;
    std::function<bool(const UI::MapContextAction &)> on_context_action;
    bool show_notifications = true;
  };

  void cancel(UI::ConfirmationDialog *confirm_dialog = nullptr) noexcept;
  void cancelIfSession(
      SessionID session_id,
      UI::ConfirmationDialog *confirm_dialog = nullptr) noexcept;

  void processFrame(const ProcessContext &ctx);

  [[nodiscard]] bool hasPendingWarning() const noexcept {
    return warning_queue_.hasPending();
  }

private:
  struct PendingItemCommit {
    SessionID session_id = 0;
    Services::Properties::PropertyTarget target{};
    Services::Properties::ItemPropertyCapabilities caps{};
    Services::Properties::ItemPropertyEdit edit{};
  };

  void handleFrameAction(const UI::BrowseTileWindow::FrameAction &action,
                         const ProcessContext &ctx);
  void handleStackAction(const UI::Properties::TileStackAction &action,
                         const ProcessContext &ctx);
  void handleInspectorAction(
      const UI::BrowseTile::TileEntityInspector::InspectorAction &action,
      const ProcessContext &ctx);
  void deleteTarget(const Services::Properties::PropertyTarget &target,
                    const ProcessContext &ctx);
  void submitItemCommit(const ProcessContext &ctx);
  void commitItemPlan(const PendingItemCommit &commit,
                      const ProcessContext &ctx);
  void submitCreatureCommit(const ProcessContext &ctx);
  void submitSpawnCommit(const ProcessContext &ctx);
  void deleteSpawnCreature(
      const Services::Properties::PropertyTarget &creature_target,
      const ProcessContext &ctx);
  void processConfirmationDialog(UI::ConfirmationDialog &dlg,
                                 const ProcessContext &ctx);
  [[nodiscard]] UI::BrowseTile::TileEntityInspector::Context
  buildInspectorContext(const ProcessContext &ctx, const Domain::Position &pos,
                        const Domain::Tile *tile) const noexcept;
  [[nodiscard]] std::optional<size_t>
  findSelectedItemStackIndex(const Domain::Tile *tile,
                             const Services::Properties::PropertyTarget &target)
      const noexcept;

  ValidationWarningQueue warning_queue_{};
  std::optional<PendingItemCommit> pending_item_commit_;
  UI::ConfirmationDialog fallback_confirm_{};
};

} // namespace Presentation
} // namespace MapEditor
