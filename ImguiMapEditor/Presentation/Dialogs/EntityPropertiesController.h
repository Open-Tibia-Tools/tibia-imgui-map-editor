#pragma once

#include "Core/Config.h"
#include "Core/TeleportPreviewTypes.h"
#include "Domain/Position.h"
#include "Presentation/Dialogs/ContainerSessionActions.h"
#include "Services/Properties/ContainerEditSession.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include "UI/Map/MapContextAction.h"
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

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
class ChunkedMap;
} // namespace Domain

namespace Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
namespace Properties {
class PropertyUniquenessIndex;
} // namespace Properties
} // namespace Services

namespace Presentation {

/**
 * Value-ownable Presentation controller for the non-modal EntityPropertiesWindow.
 *
 * Coordinates:
 * - Item, Container (FE-5 Tibia Backpack-Stack via ContainerEditSession),
 *   Creature, and Spawn property editing with ABA + map_mutation_epoch_ sync.
 * - Exclusive FindItemDialog ConfirmOnly item picker ownership.
 * - FE-3 Teleport Eyedropper map-pick mode + compact floating viewport banner.
 * - BE-1 Map-wide UID conflict warning + "Go To Conflict" camera jump while
 *   keeping EntityPropertiesWindow open.
 * - Pattern A confirmation warning queue with safe Esc -> Cancelled semantics.
 */
class EntityPropertiesController {
public:
  using SessionID = uint64_t;
  using JumpToPositionCallback = std::function<void(const Domain::Position &)>;

  struct OpenContext {
    UI::EntityPropertiesWindow *window = nullptr;
    UI::ConfirmationDialog *confirm_dialog = nullptr;
    UI::Dialogs::FindItemDialog *find_item_dialog = nullptr;
    const Domain::ChunkedMap *map = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    const Brushes::BrushRegistry *brushes = nullptr;
    Services::Properties::PropertyUniquenessIndex *uniqueness_index = nullptr;
    SessionID session_id = 0;
    uint64_t map_mutation_epoch = 0;
    bool show_notifications = true;
  };

  struct ProcessContext {
    UI::EntityPropertiesWindow *window = nullptr;
    UI::ConfirmationDialog *confirm_dialog = nullptr;
    UI::Dialogs::FindItemDialog *find_item_dialog = nullptr;
    Core::IMapDocumentView *document = nullptr;
    Core::ISessionHistoryView *history = nullptr;
    Services::ClientDataService *client_data = nullptr;
    Services::SpriteManager *sprite_manager = nullptr;
    const Brushes::BrushRegistry *brushes = nullptr;
    const Brushes::BrushController *brush_controller = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
    const Services::AppSettings *app_settings = nullptr;
    Services::Properties::PropertyUniquenessIndex *uniqueness_index = nullptr;
    SessionID active_session_id = 0;
    int32_t max_spawn_radius = Config::Spawn::MAX_RADIUS;
    JumpToPositionCallback on_jump_to_pos;
    std::function<bool(const UI::MapContextAction &)> on_context_action;
    Core::TeleportPreviewProvider teleport_preview_provider{};
    bool show_notifications = true;
  };

  [[nodiscard]] bool
  openForTarget(const Services::Properties::PropertyTarget &target,
                const OpenContext &ctx);

  void cancel(UI::EntityPropertiesWindow *window = nullptr,
              UI::ConfirmationDialog *confirm_dialog = nullptr,
              UI::Dialogs::FindItemDialog *find_item_dialog = nullptr) noexcept;

  void cancelIfSession(
      SessionID session_id, UI::EntityPropertiesWindow *window = nullptr,
      UI::ConfirmationDialog *confirm_dialog = nullptr,
      UI::Dialogs::FindItemDialog *find_item_dialog = nullptr) noexcept;

  void processFrame(const ProcessContext &ctx);

  // Processes a typed WindowAction (invoked by processFrame on UI interaction).
  void handleWindowAction(const UI::EntityPropertiesWindow::WindowAction &action,
                          const ProcessContext &ctx);

  // Handles FindItemDialog results exclusively when ownsFindItemPicker() is true.
  // Returns true if the result belonged to this controller and was consumed.
  [[nodiscard]] bool handleFindItemResult(
      const UI::Dialogs::FindItemDialogResult &result,
      const Services::ClientDataService *client_data = nullptr,
      const Domain::ChunkedMap *map = nullptr,
      const Brushes::BrushRegistry *brushes = nullptr,
      bool show_notifications = true);

  [[nodiscard]] bool
  handleFindItemResult(const UI::Dialogs::FindItemDialogResult &result,
                       const ProcessContext &ctx);

  struct DirectContainerPickRequest {
    SessionID session_id = 0;
    Domain::Position pos{};
    uint64_t container_instance_id = 0;
    std::optional<size_t> insert_index;
  };

  // Opens FindItemDialog in ConfirmOnly mode to add an item directly to a
  // container (used by dockable BrowseTileWindow inline ContainerGridWidget).
  void requestDirectContainerItemPick(
      const DirectContainerPickRequest &req,
      UI::Dialogs::FindItemDialog *find_item_dialog,
      const Services::AppSettings *app_settings = nullptr);

  // FE-3 Teleport Eyedropper API
  [[nodiscard]] bool isPickingTeleportDestination() const noexcept {
    return open_ && picking_teleport_;
  }
  void startTeleportPicking() noexcept {
    if (open_ && target_.kind == Services::Properties::PropertyTargetKind::Item &&
        active_item_caps_.is_teleport) {
      picking_teleport_ = true;
    }
  }
  [[nodiscard]] bool handleTeleportPickClick(const Domain::Position &pos,
                                             const Domain::ChunkedMap *map = nullptr);
  void cancelTeleportPicking() noexcept {
    if (picking_teleport_) {
      picking_teleport_ = false;
      suppress_escape_this_frame_ = true;
    }
  }

  // Exclusive FindItemDialog picker ownership query
  [[nodiscard]] bool ownsFindItemPicker() const noexcept {
    return (open_ && pending_container_pick_.has_value()) ||
           pending_direct_pick_.has_value();
  }

  // State & inspection accessors
  [[nodiscard]] bool isOpen() const noexcept { return open_; }
  [[nodiscard]] SessionID activeSessionId() const noexcept {
    return session_id_;
  }
  [[nodiscard]] const Services::Properties::PropertyTarget &
  getTarget() const noexcept {
    return target_;
  }
  [[nodiscard]] const Services::Properties::ItemPropertyEdit &
  getItemEdit() const noexcept {
    return item_edit_;
  }
  [[nodiscard]] Services::Properties::ItemPropertyEdit &
  getItemEditMutable() noexcept {
    has_user_edits_ = true;
    return item_edit_;
  }
  [[nodiscard]] const Services::Properties::CreaturePropertyEdit &
  getCreatureEdit() const noexcept {
    return creature_edit_;
  }
  [[nodiscard]] Services::Properties::CreaturePropertyEdit &
  getCreatureEditMutable() noexcept {
    has_user_edits_ = true;
    return creature_edit_;
  }
  [[nodiscard]] const Services::Properties::SpawnPropertyEdit &
  getSpawnEdit() const noexcept {
    return spawn_edit_;
  }
  [[nodiscard]] Services::Properties::SpawnPropertyEdit &
  getSpawnEditMutable() noexcept {
    has_user_edits_ = true;
    return spawn_edit_;
  }
  [[nodiscard]] const Services::Properties::ContainerEditSession &
  getContainerSession() const noexcept {
    return container_session_;
  }
  [[nodiscard]] const Services::Properties::ValidationResult &
  getValidation() const noexcept {
    return validation_;
  }
  [[nodiscard]] const std::string &getActiveItemSubtitle() const noexcept {
    return active_item_subtitle_;
  }
  [[nodiscard]] bool hasPendingWarning() const noexcept {
    return pending_warning_index_ < pending_warnings_.size();
  }
  [[nodiscard]] bool hasPendingSwitchConfirmation() const noexcept {
    return pending_switch_target_.has_value();
  }

private:
  void syncActiveContainerItemState(
      const Domain::ChunkedMap &map,
      const Services::ClientDataService *client_data,
      const Brushes::BrushRegistry *brushes);
  bool syncWithMapEpoch(const ProcessContext &ctx);
  void submitCommit(const ProcessContext &ctx);
  void requestSwitchTarget(const Services::Properties::PropertyTarget &next,
                           const ProcessContext &ctx);
  void openSwitchTarget(const Services::Properties::PropertyTarget &next,
                        const ProcessContext &ctx);
  void showCurrentWarning(UI::ConfirmationDialog &dlg);
  void processConfirmationDialog(UI::ConfirmationDialog &dlg,
                                 const ProcessContext &ctx);
  void commitToMap(const ProcessContext &ctx);
  [[nodiscard]] Services::Properties::ItemValidationOptions
  buildValidationOptions(const ProcessContext &ctx) const noexcept;

  bool open_ = false;
  bool has_user_edits_ = false;
  bool picking_teleport_ = false;
  bool suppress_escape_this_frame_ = false;
  SessionID session_id_ = 0;
  uint64_t last_mutation_epoch_ = 0;

  Services::Properties::PropertyTarget target_{};
  Services::Properties::ItemPropertyCapabilities root_caps_{};
  Services::Properties::ItemPropertyCapabilities active_item_caps_{};
  Services::Properties::ItemPropertyEdit item_edit_{};
  Services::Properties::CreaturePropertyEdit creature_edit_{};
  Services::Properties::SpawnPropertyEdit spawn_edit_{};
  std::string window_title_;
  std::string active_item_subtitle_;

  Services::Properties::ContainerEditSession container_session_{};
  Services::Properties::ValidationResult validation_{};
  std::vector<Services::Properties::PropertyValidationIssue> pending_warnings_;
  size_t pending_warning_index_ = 0;
  std::optional<Services::Properties::PropertyTarget> pending_switch_target_;
  std::optional<ContainerSessionActions::PendingItemPickRequest>
      pending_container_pick_;
  std::optional<DirectContainerPickRequest> pending_direct_pick_;

  UI::EntityPropertiesWindow *active_window_ = nullptr;
  UI::ConfirmationDialog *active_confirm_ = nullptr;
  UI::Dialogs::FindItemDialog *active_find_item_ = nullptr;
  UI::ConfirmationDialog fallback_confirm_{};
};

} // namespace Presentation
} // namespace MapEditor
