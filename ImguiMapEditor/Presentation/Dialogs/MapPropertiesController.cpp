#include "Presentation/Dialogs/MapPropertiesController.h"

#include "Core/Feedback/FeedbackHelpers.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/ItemDefinitionStore.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Properties/MapPropertyService.h"
#include "UI/Dialogs/Properties/MapPropertiesDialog.h"
#include "UI/Panels/MapPropertiesPanel.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <format>
#include <string>
#include <utility>

namespace MapEditor::Presentation {

namespace MapProps = Services::Properties::MapPropertyService;

bool MapPropertiesController::hasDirtyDraft() const noexcept {
  return open_ && active_dialog_ != nullptr && active_dialog_->isOpen() &&
         active_dialog_->isSupported() && active_dialog_->hasPendingChanges();
}

const Domain::ClientVersion *MapPropertiesController::resolveClientVersion(
    const Domain::ChunkedMap &map,
    const Domain::ClientVersion *transient_client_version) const noexcept {
  if (client_version_provider_) {
    return client_version_provider_();
  }
  if (transient_client_version) {
    return transient_client_version;
  }
  if (versions_) {
    const auto &ver = map.getVersion();
    return versions_->findBestMatch(ver.items_minor_version,
                                    ver.items_major_version);
  }
  return nullptr;
}

MapPropertiesController::CatalogSnapshot
MapPropertiesController::resolveCatalog(
    const Core::IMapDocumentView *document,
    const Services::ClientDataService *transient_client_data) const {
  if (catalog_provider_) {
    const CatalogSnapshot snap = catalog_provider_();
    if (snap.catalog != nullptr) {
      return snap;
    }
  }
  if (document) {
    if (const auto *cd = document->getClientData()) {
      return CatalogSnapshot{&cd->getItemDefinitionStore(),
                             cd->getCatalogEpoch()};
    }
  }
  if (transient_client_data) {
    return CatalogSnapshot{&transient_client_data->getItemDefinitionStore(),
                           transient_client_data->getCatalogEpoch()};
  }
  return {};
}

std::optional<Domain::FluidMapping>
MapPropertiesController::resolveDetectedFluidMapping(
    const Services::ClientDataService *client_data) const {
  if (detected_fluid_mapping_provider_) {
    if (const auto detected = detected_fluid_mapping_provider_();
        detected.has_value()) {
      return detected;
    }
  }
  if (client_data) {
    return client_data->getDetectedFluidMapping();
  }
  return std::nullopt;
}

bool MapPropertiesController::isWorkspaceIntentLocked() const {
  return workspace_intent_locked_provider_ ? workspace_intent_locked_provider_()
                                           : false;
}

void MapPropertiesController::syncFormatContext(
    UI::MapPropertiesDialog &dialog, const Domain::ChunkedMap &map,
    const Services::ClientDataService *live_client_data,
    const Domain::ClientVersion *transient_client_version) const {
  const Domain::ClientVersion *cv =
      resolveClientVersion(map, transient_client_version);
  const auto detected_fluid = resolveDetectedFluidMapping(live_client_data);
  const bool workspace_locked = isWorkspaceIntentLocked();
  dialog.setFormatContext(cv, detected_fluid, workspace_locked);
}

bool MapPropertiesController::open(const OpenContext &ctx) {
  if (!ctx.dialog || !ctx.map) {
    return false;
  }

  const bool supported = MapProps::isSupported(*ctx.map);
  const auto metadata = MapProps::readMapMetadata(*ctx.map, ctx.versions);
  const auto edit = MapProps::readMapProperties(*ctx.map);

  dirty_guard_.reset(/*clear_last_feedback=*/false);
  dirty_guard_.setLastFeedback(ctx.feedback);
  converted_copy_dialog_pending_ = false;
  session_id_ = ctx.session_id;
  open_ = true;
  active_dialog_ = ctx.dialog;
  versions_ = ctx.versions;
  bound_document_ = ctx.document;
  bound_history_ = ctx.history;

  ctx.dialog->open(edit, metadata, supported);
  syncFormatContext(*ctx.dialog, *ctx.map, ctx.client_data, ctx.client_version);
  return true;
}

void MapPropertiesController::cancel(UI::MapPropertiesDialog *dialog) noexcept {
  dirty_guard_.reset();
  converted_copy_dialog_pending_ = false;
  auto draft_save_cb = std::exchange(pending_draft_save_cb_, nullptr);
  UI::MapPropertiesDialog *target = dialog ? dialog : active_dialog_;
  if (target) {
    target->reset();
  }
  open_ = false;
  session_id_ = 0u;
  active_dialog_ = nullptr;
  versions_ = nullptr;
  bound_document_ = nullptr;
  bound_history_ = nullptr;
  if (draft_save_cb) {
    draft_save_cb(false);
  }
}

void MapPropertiesController::cancelIfSession(
    SessionID session_id, UI::MapPropertiesDialog *dialog) noexcept {
  if (open_ && session_id_ == session_id) {
    cancel(dialog);
  }
}

bool MapPropertiesController::commitEdit(
    UI::MapPropertiesDialog &dialog, Core::IMapDocumentView *document,
    Core::ISessionHistoryView *history, bool show_notifications,
    Core::UserFeedback::IFeedbackSink *feedback, bool close_after_commit) {
  if (!document || !history) {
    return false;
  }
  Domain::ChunkedMap *map = document->getMap();
  if (!map) {
    return false;
  }

  const Services::ClientDataService *live_client_data =
      document->getClientData();
  const CatalogSnapshot catalog_snap = resolveCatalog(document);
  const bool remap_requested = dialog.shouldRemapFluidSubtypes();
  const Domain::MapFormatProfile prev_profile = map->getFormatProfile();
  const Domain::FluidMapping prev_fluid = prev_profile.fluid_mapping;
  const auto plan = MapProps::planMapProperties(*map, dialog.getEdit());

  if (!plan.supported) {
    return false;
  }

  // Never bypass an ID-space or workspace-intent conversion requirement in-place.
  if (dialog.requiresConvertedCopy()) {
    return false;
  }

  const Domain::FluidMapping next_fluid =
      plan.next_format_profile.fluid_mapping;
  const bool should_remap = remap_requested && prev_fluid != next_fluid;

  const Services::Properties::MapPropertyApplyOptions apply_options{
      .fluid_remap =
          should_remap
              ? std::optional<Services::Properties::FluidRemapRequest>{
                    {.catalog = catalog_snap.catalog,
                     .from = prev_fluid,
                     .to = next_fluid}}
              : std::nullopt,
      .zone_codecs = zone_codecs_,
  };
  const auto apply_result = MapProps::applyMapProperties(
      *document, *history, plan, apply_options);
  if (map->getFormatProfile() != prev_profile && on_format_profile_changed_) {
    on_format_profile_changed_(session_id_);
  }

  if (apply_result.anyChanged()) {
    std::string msg =
        (apply_result.fluid_items_remapped > 0u)
            ? std::format("Map properties updated ({} fluid item(s) remapped).",
                          apply_result.fluid_items_remapped)
            : std::string("Map properties updated.");
    Core::UserFeedback::postStatusOrLog(
        feedback, Core::UserFeedback::Severity::Success, "MapProperties",
        std::move(msg), show_notifications);
  }

  if (!close_after_commit) {
    const auto updated_meta = MapProps::readMapMetadata(*map, versions_);
    const auto updated_edit = MapProps::readMapProperties(*map);
    dialog.syncCommittedState(updated_edit, updated_meta);
    syncFormatContext(dialog, *map, live_client_data);
  }
  return true;
}

void MapPropertiesController::triggerSaveConvertedCopy(
    UI::MapPropertiesDialog &dialog, Core::IMapDocumentView *document,
    bool show_notifications, Core::UserFeedback::IFeedbackSink *feedback,
    std::function<void(bool accepted)> on_finished) {
  if (!document || !document->getMap()) {
    cancel(&dialog);
    if (on_finished) {
      on_finished(false);
    }
    return;
  }
  const auto plan =
      MapProps::planMapProperties(*document->getMap(), dialog.getEdit());
  const Domain::MapFormatProfile proposed =
      plan.supported
          ? plan.next_format_profile
          : UI::MapPropertiesPanel::buildProfileFromEdit(dialog.getEdit());
  const uint32_t next_major =
      plan.supported ? plan.next_items_major : dialog.getEdit().items_major;
  const uint32_t next_minor =
      plan.supported ? plan.next_items_minor : dialog.getEdit().items_minor;
  const bool remap_fluid = dialog.shouldRemapFluidSubtypes();

  const SessionID target_sid = session_id_;
  const auto tok = dirty_guard_.ownerToken();
  if (on_save_converted_copy_) {
    if (auto prev_cb = std::exchange(pending_draft_save_cb_, nullptr)) {
      prev_cb(false);
    }
    pending_draft_save_cb_ = std::move(on_finished);
    converted_copy_dialog_pending_ = true;
    UI::MapPropertiesDialog *dlg_ptr = &dialog;
    on_save_converted_copy_(
        target_sid, proposed, next_major, next_minor, remap_fluid,
        [this, tok, dlg_ptr, target_sid](bool accepted) {
          if (!tok.isAlive()) {
            return;
          }
          converted_copy_dialog_pending_ = false;
          auto finish_cb = std::exchange(pending_draft_save_cb_, nullptr);
          if (accepted) {
            cancel(dlg_ptr);
          } else {
            dirty_guard_.focusSession(target_sid);
          }
          if (finish_cb) {
            finish_cb(accepted);
          }
        });
  } else {
    cancel(&dialog);
    if (show_notifications) {
      Core::UserFeedback::postAlertOrLog(
          feedback, Core::UserFeedback::Severity::Warning, "MapProperties",
          "Save Converted Copy Unavailable",
          "Save Converted Copy is not wired for this session.");
    }
    if (on_finished) {
      on_finished(false);
    }
  }
}

void MapPropertiesController::requestDirtyChoice(
    DirtyPromptReason reason, SessionID mismatched_session_id,
    Core::UserFeedback::IFeedbackSink &sink) {
  if (!hasDirtyDraft()) {
    return;
  }
  const bool requires_converted = active_dialog_->requiresConvertedCopy();
  std::string message;
  if (requires_converted) {
    message =
        "Map Properties has format changes that require saving a converted "
        "copy.\n\nSave a converted copy or discard your changes?";
  } else if (reason == DirtyPromptReason::TabSwitch) {
    message =
        "Map Properties has unsaved changes.\n\nApply changes before "
        "switching tabs?";
  } else {
    message =
        "Map Properties has unsaved changes.\n\nApply changes before closing?";
  }

  dirty_guard_.requestChoice(
      sink,
      DirtyDialogGuardHelper::ChoiceSpec{
          .message = std::move(message),
          .source = "MapProperties",
          .session_id = session_id_,
          .mismatched_session_id = mismatched_session_id,
          .is_tab_switch = (reason == DirtyPromptReason::TabSwitch),
          .save_label =
              requires_converted ? "Save Converted Copy..." : "Apply",
          .save_icon = requires_converted ? ICON_FA_ARROW_RIGHT_ARROW_LEFT
                                          : ICON_FA_FLOPPY_DISK,
          .on_save =
              [this]() {
                if (!open_ || !active_dialog_) {
                  return;
                }
                if (active_dialog_->requiresConvertedCopy()) {
                  triggerSaveConvertedCopy(*active_dialog_, bound_document_,
                                           last_show_notifications_,
                                           dirty_guard_.effectiveFeedback());
                  return;
                }
                if (commitEdit(*active_dialog_, bound_document_, bound_history_,
                               last_show_notifications_,
                               dirty_guard_.effectiveFeedback(), true)) {
                  cancel(active_dialog_);
                }
              },
          .on_discard = [this]() { cancel(active_dialog_); },
      });
}

std::optional<Core::UserFeedback::DirtyDraftInfo>
MapPropertiesController::inspectDirtyDraft(
    std::optional<uint64_t> session_id_filter) const {
  if (!hasDirtyDraft()) {
    return std::nullopt;
  }
  if (session_id_filter.has_value() && *session_id_filter != session_id_) {
    return std::nullopt;
  }
  const bool converted_copy = active_dialog_->requiresConvertedCopy();
  return Core::UserFeedback::DirtyDraftInfo{
      .display_name = "Map Properties",
      .detail_line = converted_copy
                         ? std::string("Unsaved format changes require saving "
                                       "a converted copy.")
                         : std::string("Unsaved map properties changes."),
      .save_label = converted_copy ? "Save Converted Copy..." : "Apply",
  };
}

void MapPropertiesController::saveDirtyDraft(
    std::optional<uint64_t> session_id_filter,
    std::function<void(bool saved)> on_done) {
  if (!open_ ||
      (session_id_filter.has_value() && *session_id_filter != session_id_)) {
    if (on_done) {
      on_done(true);
    }
    return;
  }
  if (!active_dialog_ || !active_dialog_->isOpen() ||
      !active_dialog_->isSupported()) {
    if (on_done) {
      on_done(true);
    }
    return;
  }
  if (!active_dialog_->hasPendingChanges()) {
    cancel(active_dialog_);
    if (on_done) {
      on_done(true);
    }
    return;
  }
  if (active_dialog_->requiresConvertedCopy()) {
    triggerSaveConvertedCopy(*active_dialog_, bound_document_,
                             last_show_notifications_,
                             dirty_guard_.effectiveFeedback(),
                             std::move(on_done));
    return;
  }
  const bool ok = commitEdit(*active_dialog_, bound_document_, bound_history_,
                             last_show_notifications_,
                             dirty_guard_.effectiveFeedback(), true);
  if (ok) {
    cancel(active_dialog_);
  }
  if (on_done) {
    on_done(ok);
  }
}

void MapPropertiesController::discardDirtyDraft(
    std::optional<uint64_t> session_id_filter) {
  if (!open_ ||
      (session_id_filter.has_value() && *session_id_filter != session_id_)) {
    return;
  }
  cancel(active_dialog_);
}

void MapPropertiesController::processFrame(const ProcessContext &ctx) {
  if (!ctx.dialog) {
    return;
  }

  Core::UserFeedback::IFeedbackSink *sink =
      dirty_guard_.effectiveFeedback(ctx.feedback);

  if (open_ && ctx.active_session_id != session_id_) {
    if (ctx.suppress_tab_switch_prompt) {
      return;
    }
    if (hasDirtyDraft() && sink != nullptr) {
      if (dirty_guard_.canPromptTabSwitch(ctx.active_session_id,
                                          converted_copy_dialog_pending_)) {
        requestDirtyChoice(DirtyPromptReason::TabSwitch, ctx.active_session_id,
                           *sink);
      }
      return;
    }
    cancel(ctx.dialog);
    return;
  }

  if (open_) {
    dirty_guard_.clearSuppressedMismatch();
    active_dialog_ = ctx.dialog;
    bound_document_ = ctx.document;
    bound_history_ = ctx.history;
    last_show_notifications_ = ctx.show_notifications;
    if (ctx.feedback) {
      dirty_guard_.setLastFeedback(ctx.feedback);
    }
  }

  const Services::ClientDataService *live_client_data =
      ctx.document ? ctx.document->getClientData() : nullptr;
  const Domain::ChunkedMap *active_map =
      ctx.document ? ctx.document->getMap() : nullptr;

  if (open_ && active_map) {
    syncFormatContext(*ctx.dialog, *active_map, live_client_data);
  } else if (open_) {
    ctx.dialog->setFormatContext(nullptr, std::nullopt, false);
  }

  const UI::MapPropertiesDialog::Result result =
      ctx.dialog->render(dirty_guard_.isChoicePending() ||
                         converted_copy_dialog_pending_);

  if (result == UI::MapPropertiesDialog::Result::None) {
    return;
  }

  if (result == UI::MapPropertiesDialog::Result::CloseRequested) {
    if (open_ && hasDirtyDraft() && sink != nullptr) {
      requestDirtyChoice(DirtyPromptReason::DialogClose, 0u, *sink);
    } else {
      cancel(ctx.dialog);
    }
    return;
  }

  if (result == UI::MapPropertiesDialog::Result::Applied) {
    if (open_ && ctx.active_session_id == session_id_) {
      (void)commitEdit(*ctx.dialog, ctx.document, ctx.history,
                       ctx.show_notifications, sink, false);
    }
    return;
  }

  if (!open_ || !ctx.document || !ctx.document->getMap() ||
      ctx.active_session_id != session_id_) {
    cancel(ctx.dialog);
    return;
  }

  if (result == UI::MapPropertiesDialog::Result::SaveConvertedCopy) {
    triggerSaveConvertedCopy(*ctx.dialog, ctx.document, ctx.show_notifications,
                             sink);
    return;
  }

  if (result == UI::MapPropertiesDialog::Result::Confirmed) {
    (void)commitEdit(*ctx.dialog, ctx.document, ctx.history,
                     ctx.show_notifications, sink, true);
  }
  cancel(ctx.dialog);
}

} // namespace MapEditor::Presentation
