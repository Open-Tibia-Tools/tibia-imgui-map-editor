#pragma once

#include "Core/Config.h"
#include "Core/ScopedOwnerToken.h"
#include "Core/TeleportPreviewTypes.h"
#include "Domain/Position.h"
#include "Presentation/Dialogs/ContainerPickCoordinator.h"
#include "Presentation/Dialogs/EntityPropertyEditModel.h"
#include "Presentation/Dialogs/TeleportPickCoordinator.h"
#include "Presentation/Dialogs/ValidationWarningQueue.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include "UI/Map/MapContextAction.h"
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace MapEditor {

namespace Brushes {
class BrushController;
class BrushRegistry;
} // namespace Brushes

namespace Core {
class IMapDocumentView;
class ISessionHistoryView;
namespace UserFeedback {
class IFeedbackSink;
}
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
 * Delegates focused responsibilities to EntityPropertyEditModel,
 * ValidationWarningQueue, TeleportPickCoordinator, and ContainerPickCoordinator,
 * and holds zero cached raw UI window/dialog pointers.
 */
class EntityPropertiesController final {
public:
  using SessionID = uint64_t;
  using JumpToPositionCallback = std::function<void(const Domain::Position &)>;
  using DirectContainerPickRequest =
      ContainerPickCoordinator::DirectContainerPickRequest;

  struct OpenContext {
    UI::EntityPropertiesWindow *window = nullptr;
    UI::Dialogs::FindItemDialog *find_item_dialog = nullptr;
    const Domain::ChunkedMap *map = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    const Brushes::BrushRegistry *brushes = nullptr;
    Services::Properties::PropertyUniquenessIndex *uniqueness_index = nullptr;
    SessionID session_id = 0;
    uint64_t map_mutation_epoch = 0;
    bool show_notifications = true;
    Core::IMapDocumentView *document = nullptr;
    Core::ISessionHistoryView *history = nullptr;
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
  };

  struct ProcessContext {
    UI::EntityPropertiesWindow *window = nullptr;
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
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
  };

  void setFeedbackSink(Core::UserFeedback::IFeedbackSink *feedback) noexcept {
    feedback_sink_ = feedback;
  }

  [[nodiscard]] bool
  openForTarget(const Services::Properties::PropertyTarget &target,
                const OpenContext &ctx);

  void cancel(UI::EntityPropertiesWindow *window = nullptr,
              UI::Dialogs::FindItemDialog *find_item_dialog = nullptr);

  void cancelIfSession(
      SessionID session_id, UI::EntityPropertiesWindow *window = nullptr,
      UI::Dialogs::FindItemDialog *find_item_dialog = nullptr);

  void processFrame(const ProcessContext &ctx);

  void handleWindowAction(const UI::EntityPropertiesWindow::WindowAction &action,
                          const ProcessContext &ctx);

  [[nodiscard]] bool
  handleFindItemResult(const UI::Dialogs::FindItemDialogResult &result,
                       const ProcessContext &ctx);

  void requestDirectContainerItemPick(
      const DirectContainerPickRequest &req,
      UI::Dialogs::FindItemDialog *find_item_dialog,
      const Services::AppSettings *app_settings = nullptr);

  // FE-3 Teleport Eyedropper API
  [[nodiscard]] bool isPickingTeleportDestination() const noexcept {
    return open_ && teleport_pick_.isPicking();
  }
  void startTeleportPicking() noexcept {
    teleport_pick_.start(
        open_ &&
        model_.getTarget().kind == Services::Properties::PropertyTargetKind::Item &&
        model_.getActiveItemCapabilities().is_teleport);
  }
  [[nodiscard]] bool
  handleTeleportPickClick(const Domain::Position &pos);
  void cancelTeleportPicking() noexcept { teleport_pick_.cancelFromHotkey(); }

  // Exclusive FindItemDialog picker ownership query
  [[nodiscard]] bool ownsFindItemPicker() const noexcept {
    return container_pick_.ownsPicker(open_);
  }

  // State & inspection accessors
  [[nodiscard]] bool isOpen() const noexcept { return open_; }
  [[nodiscard]] SessionID activeSessionId() const noexcept {
    return session_id_;
  }
  [[nodiscard]] const Services::Properties::PropertyTarget &
  getTarget() const noexcept {
    return model_.getTarget();
  }
  [[nodiscard]] const Services::Properties::ItemPropertyEdit &
  getItemEdit() const noexcept {
    return model_.getItemEdit();
  }
  [[nodiscard]] Services::Properties::ItemPropertyEdit &
  getItemEditMutable() noexcept {
    return model_.getItemEditMutable();
  }
  [[nodiscard]] const Services::Properties::CreaturePropertyEdit &
  getCreatureEdit() const noexcept {
    return model_.getCreatureEdit();
  }
  [[nodiscard]] Services::Properties::CreaturePropertyEdit &
  getCreatureEditMutable() noexcept {
    return model_.getCreatureEditMutable();
  }
  [[nodiscard]] const Services::Properties::SpawnPropertyEdit &
  getSpawnEdit() const noexcept {
    return model_.getSpawnEdit();
  }
  [[nodiscard]] Services::Properties::SpawnPropertyEdit &
  getSpawnEditMutable() noexcept {
    return model_.getSpawnEditMutable();
  }
  [[nodiscard]] const Services::Properties::ContainerEditSession &
  getContainerSession() const noexcept {
    return model_.getContainerSession();
  }
  [[nodiscard]] const Services::Properties::ValidationResult &
  getValidation() const noexcept {
    return model_.getValidation();
  }
  [[nodiscard]] const std::string &getActiveItemSubtitle() const noexcept {
    return model_.getActiveItemSubtitle();
  }
  [[nodiscard]] bool hasPendingWarning() const noexcept {
    return warning_queue_.hasPending();
  }
  [[nodiscard]] bool hasPendingSwitchConfirmation() const noexcept {
    return switch_choice_pending_;
  }
  [[nodiscard]] bool hasUnsavedChanges() const;

private:
  [[nodiscard]] Core::UserFeedback::IFeedbackSink *effectiveFeedback(
      Core::UserFeedback::IFeedbackSink *frame_feedback = nullptr)
      const noexcept {
    if (frame_feedback) {
      return frame_feedback;
    }
    return last_feedback_ ? last_feedback_ : feedback_sink_;
  }
  void bindSessionFromProcess(const ProcessContext &ctx);
  [[nodiscard]] EntityPropertyEditModel::Context
  buildModelContext(const ProcessContext &ctx) const noexcept;
  [[nodiscard]] EntityPropertyEditModel::Context
  buildBoundModelContext() const noexcept;
  [[nodiscard]] ProcessContext buildBoundProcessContext() const;
  bool syncWithMapEpoch(const ProcessContext &ctx);
  void submitCommit(const ProcessContext &ctx);
  void requestSwitchTarget(const Services::Properties::PropertyTarget &next,
                           const ProcessContext &ctx);
  void openSwitchTarget(const Services::Properties::PropertyTarget &next,
                        const ProcessContext &ctx);
  void handleValidationWarningOutcome(
      const ValidationWarningQueue::Outcome &outcome);
  void commitToMap(const ProcessContext &ctx);

  struct BoundSessionRefs {
    UI::EntityPropertiesWindow *window = nullptr;
    UI::Dialogs::FindItemDialog *find_item_dialog = nullptr;
    Core::IMapDocumentView *document = nullptr;
    Core::ISessionHistoryView *history = nullptr;
    Services::ClientDataService *client_data = nullptr;
    const Services::ClientDataService *const_client_data = nullptr;
    const Brushes::BrushRegistry *brushes = nullptr;
    Services::Properties::PropertyUniquenessIndex *uniqueness_index = nullptr;
    JumpToPositionCallback on_jump_to_pos;
    int32_t max_spawn_radius = Config::Spawn::MAX_RADIUS;
    bool warn_duplicate_door_id = true;
    bool show_notifications = true;
  };

  bool open_ = false;
  bool pending_window_focus_ = false;
  bool pending_external_conflict_ = false;
  bool switch_choice_pending_ = false;
  SessionID session_id_ = 0;
  uint64_t last_mutation_epoch_ = 0;

  BoundSessionRefs bound_{};
  Core::UserFeedback::IFeedbackSink *feedback_sink_ = nullptr;
  Core::UserFeedback::IFeedbackSink *last_feedback_ = nullptr;
  Core::ScopedOwner feedback_owner_{};

  EntityPropertyEditModel model_{};
  ValidationWarningQueue warning_queue_{};
  TeleportPickCoordinator teleport_pick_{};
  ContainerPickCoordinator container_pick_{};
  std::optional<Services::Properties::PropertyTarget>
      pending_switch_after_commit_;
};

} // namespace Presentation
} // namespace MapEditor
