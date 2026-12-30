#pragma once

#include "Domain/Position.h"
#include "Presentation/Dialogs/ContainerSessionActions.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include <cstddef>
#include <cstdint>
#include <optional>

namespace MapEditor {

namespace Core {
class IMapDocumentView;
class ISessionHistoryView;
namespace UserFeedback {
class IFeedbackSink;
}
} // namespace Core

namespace Services {
struct AppSettings;
class ClientDataService;
namespace Properties {
class ContainerEditSession;
} // namespace Properties
} // namespace Services

namespace Presentation {

/**
 * Owns exclusive FindItemDialog ConfirmOnly item-picker state for both:
 * - FE-5 modal ContainerEditSession slot insertion (`AddAtSlot`)
 * - Dockable BrowseTileWindow direct container quick-add (`[+]`)
 */
class ContainerPickCoordinator {
public:
  using SessionID = uint64_t;

  struct DirectContainerPickRequest {
    SessionID session_id = 0;
    Domain::Position pos{};
    uint64_t container_instance_id = 0;
    std::optional<size_t> insert_index;
  };

  struct ContainerPickApplyContext {
    Services::Properties::ContainerEditSession *session = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    bool show_notifications = true;
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
  };

  struct DirectPickApplyContext {
    Core::IMapDocumentView *document = nullptr;
    Core::ISessionHistoryView *history = nullptr;
    SessionID active_session_id = 0;
    bool show_notifications = true;
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
  };

  struct ResultOutcome {
    bool consumed = false;
    bool added_to_session = false;
    bool added_direct = false;
  };

  [[nodiscard]] bool ownsPicker(bool modal_open) const noexcept {
    return (modal_open && pending_container_pick_.has_value()) ||
           pending_direct_pick_.has_value();
  }

  [[nodiscard]] bool hasDirectPickForSession(SessionID sid) const noexcept {
    return pending_direct_pick_.has_value() &&
           pending_direct_pick_->session_id == sid;
  }

  void requestContainerPick(
      const ContainerSessionActions::PendingItemPickRequest &req,
      UI::Dialogs::FindItemDialog *find_item_dialog,
      const Services::AppSettings *app_settings = nullptr);

  void requestDirectContainerPick(
      const DirectContainerPickRequest &req,
      UI::Dialogs::FindItemDialog *find_item_dialog,
      const Services::AppSettings *app_settings = nullptr);

  void
  syncOpenState(bool modal_open, SessionID active_session_id,
                const UI::Dialogs::FindItemDialog *find_item_dialog) noexcept;

  void cancel(UI::Dialogs::FindItemDialog *find_item_dialog) noexcept;

  [[nodiscard]] ResultOutcome
  handleResult(const UI::Dialogs::FindItemDialogResult &result, bool modal_open,
               const ContainerPickApplyContext &container_ctx,
               const DirectPickApplyContext &direct_ctx);

private:
  static void
  openPickupablePicker(UI::Dialogs::FindItemDialog *find_item_dialog,
                       const Services::AppSettings *app_settings);

  std::optional<ContainerSessionActions::PendingItemPickRequest>
      pending_container_pick_;
  std::optional<DirectContainerPickRequest> pending_direct_pick_;
};

} // namespace Presentation
} // namespace MapEditor
