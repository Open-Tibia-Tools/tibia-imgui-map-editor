#include "Presentation/Dialogs/ContainerPickCoordinator.h"

#include "Core/Feedback/IFeedbackSink.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/Search/FindItemFilter.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/ContainerEditSession.h"
#include "Services/Properties/PropertyApplier.h"
#include <spdlog/spdlog.h>
#include <utility>
#include <variant>

namespace MapEditor::Presentation {

using Services::Properties::ContainerEditSession;
using Services::Properties::PropertyApplier::addContainerItem;

void ContainerPickCoordinator::openPickupablePicker(
    UI::Dialogs::FindItemDialog *find_item_dialog,
    const Services::AppSettings *app_settings) {
  if (!find_item_dialog) {
    return;
  }
  Domain::Search::FindItemOpenOptions opts{};
  opts.window_title = "Add Item to Container";
  opts.action_set = Domain::Search::FindItemActionSet::ConfirmOnly;
  opts.only_pickupables = true;
  opts.include_creatures = false;
  find_item_dialog->open(opts, app_settings);
}

void ContainerPickCoordinator::requestContainerPick(
    const ContainerSessionActions::PendingItemPickRequest &req,
    UI::Dialogs::FindItemDialog *find_item_dialog,
    const Services::AppSettings *app_settings) {
  pending_direct_pick_.reset();
  pending_container_pick_ = req;
  openPickupablePicker(find_item_dialog, app_settings);
}

void ContainerPickCoordinator::requestDirectContainerPick(
    const DirectContainerPickRequest &req,
    UI::Dialogs::FindItemDialog *find_item_dialog,
    const Services::AppSettings *app_settings) {
  if (!find_item_dialog || !req.pos.isValid() ||
      req.container_instance_id == 0u) {
    return;
  }
  pending_container_pick_.reset();
  pending_direct_pick_ = req;
  openPickupablePicker(find_item_dialog, app_settings);
}

void ContainerPickCoordinator::syncOpenState(
    bool modal_open, SessionID active_session_id,
    const UI::Dialogs::FindItemDialog *find_item_dialog) noexcept {
  if (pending_direct_pick_.has_value()) {
    if (active_session_id != pending_direct_pick_->session_id ||
        (find_item_dialog && !find_item_dialog->isOpen())) {
      pending_direct_pick_.reset();
    }
  }
  if (pending_container_pick_.has_value()) {
    if (!modal_open || (find_item_dialog && !find_item_dialog->isOpen())) {
      pending_container_pick_.reset();
    }
  }
}

void ContainerPickCoordinator::cancel(
    UI::Dialogs::FindItemDialog *find_item_dialog) noexcept {
  if (pending_container_pick_.has_value() || pending_direct_pick_.has_value()) {
    if (find_item_dialog && find_item_dialog->isOpen()) {
      find_item_dialog->close();
    }
    pending_container_pick_.reset();
    pending_direct_pick_.reset();
  }
}

ContainerPickCoordinator::ResultOutcome ContainerPickCoordinator::handleResult(
    const UI::Dialogs::FindItemDialogResult &result, bool modal_open,
    const ContainerPickApplyContext &container_ctx,
    const DirectPickApplyContext &direct_ctx) {
  if (std::holds_alternative<std::monostate>(result)) {
    return {};
  }

  if (pending_direct_pick_.has_value()) {
    const auto pick = std::exchange(pending_direct_pick_, std::nullopt);
    if (const auto *confirmed =
            std::get_if<UI::Dialogs::ConfirmItemAction>(&result)) {
      bool added = false;
      if (!confirmed->is_creature && confirmed->server_id > 0u &&
          confirmed->server_id <= 0xFFFFu && direct_ctx.document &&
          direct_ctx.history && direct_ctx.document->getMap() &&
          direct_ctx.active_session_id == pick->session_id) {
        const auto res = addContainerItem(
            *direct_ctx.document, *direct_ctx.history, pick->pos,
            pick->container_instance_id,
            static_cast<uint16_t>(confirmed->server_id), pick->insert_index);
        added = res.applied;
        if (!res.applied && direct_ctx.show_notifications) {
          const char *msg =
              res.target_missing
                  ? "Target container no longer exists."
                  : (res.rejected_not_pickupable
                         ? "Only pickupable items can be placed inside a "
                           "container."
                         : "Container is full.");
          if (direct_ctx.feedback) {
            direct_ctx.feedback->postStatus({
                .severity = Core::UserFeedback::Severity::Warning,
                .summary = msg,
                .source = "Container",
            });
          } else {
            spdlog::warn("{}", msg);
          }
        }
      }
      return {.consumed = true, .added_direct = added};
    }
    return {.consumed = std::holds_alternative<UI::Dialogs::CancelledAction>(
                result)};
  }

  if (!modal_open || !pending_container_pick_.has_value()) {
    return {};
  }

  const auto pick = std::exchange(pending_container_pick_, std::nullopt);
  if (const auto *confirmed =
          std::get_if<UI::Dialogs::ConfirmItemAction>(&result)) {
    bool added = false;
    if (!confirmed->is_creature && confirmed->server_id > 0u &&
        confirmed->server_id <= 0xFFFFu && container_ctx.session &&
        container_ctx.session->isOpen()) {
      const uint16_t sid = static_cast<uint16_t>(confirmed->server_id);
      const Domain::ItemDefinitionStore *store =
          ContainerSessionActions::resolveItemStore(container_ctx.client_data);
      if (!ContainerEditSession::canPlaceInContainer(sid, store)) {
        if (container_ctx.show_notifications) {
          const char *msg =
              "Only pickupable items can be placed inside a container.";
          if (container_ctx.feedback) {
            container_ctx.feedback->postStatus({
                .severity = Core::UserFeedback::Severity::Warning,
                .summary = msg,
                .source = "Container",
            });
          } else {
            spdlog::warn("{}", msg);
          }
        }
      } else if (container_ctx.session->addItem(pick->container_path, sid,
                                                store, pick->insert_index)) {
        added = true;
      } else if (container_ctx.show_notifications) {
        if (container_ctx.feedback) {
          container_ctx.feedback->postStatus({
              .severity = Core::UserFeedback::Severity::Warning,
              .summary = "Container is full.",
              .source = "Container",
          });
        } else {
          spdlog::warn("Container is full.");
        }
      }
    }
    return {.consumed = true, .added_to_session = added};
  }
  return {.consumed =
              std::holds_alternative<UI::Dialogs::CancelledAction>(result)};
}

} // namespace MapEditor::Presentation
