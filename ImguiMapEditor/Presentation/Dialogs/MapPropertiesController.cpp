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
#include <format>
#include <string>
#include <utility>

namespace MapEditor::Presentation {

namespace MapProps = Services::Properties::MapPropertyService;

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

  feedback_owner_.cancelPending();
  if (ctx.feedback) {
    last_feedback_ = ctx.feedback;
  }
  converted_copy_dialog_pending_ = false;
  session_id_ = ctx.session_id;
  open_ = true;
  active_dialog_ = ctx.dialog;
  versions_ = ctx.versions;

  ctx.dialog->open(edit, metadata, supported);
  syncFormatContext(*ctx.dialog, *ctx.map, ctx.client_data, ctx.client_version);
  return true;
}

void MapPropertiesController::cancel(UI::MapPropertiesDialog *dialog) noexcept {
  feedback_owner_.cancelPending();
  last_feedback_ = nullptr;
  converted_copy_dialog_pending_ = false;
  UI::MapPropertiesDialog *target = dialog ? dialog : active_dialog_;
  if (target) {
    target->reset();
  }
  open_ = false;
  session_id_ = 0u;
  active_dialog_ = nullptr;
  versions_ = nullptr;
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
    bool show_notifications, Core::UserFeedback::IFeedbackSink *feedback) {
  if (!document || !document->getMap()) {
    cancel(&dialog);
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
  const auto tok = feedback_owner_.token();
  if (on_save_converted_copy_) {
    converted_copy_dialog_pending_ = true;
    UI::MapPropertiesDialog *dlg_ptr = &dialog;
    on_save_converted_copy_(
        target_sid, proposed, next_major, next_minor, remap_fluid,
        [this, tok, dlg_ptr](bool accepted) {
          if (!tok.isAlive()) {
            return;
          }
          converted_copy_dialog_pending_ = false;
          if (accepted) {
            cancel(dlg_ptr);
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
  }
}

void MapPropertiesController::processFrame(const ProcessContext &ctx) {
  if (!ctx.dialog) {
    return;
  }

  Core::UserFeedback::IFeedbackSink *sink = effectiveFeedback(ctx.feedback);

  if (open_ && ctx.active_session_id != session_id_) {
    if (converted_copy_dialog_pending_) {
      return;
    }
    cancel(ctx.dialog);
    return;
  }

  if (open_) {
    active_dialog_ = ctx.dialog;
    if (ctx.feedback) {
      last_feedback_ = ctx.feedback;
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
      ctx.dialog->render(converted_copy_dialog_pending_);

  if (result == UI::MapPropertiesDialog::Result::None) {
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
