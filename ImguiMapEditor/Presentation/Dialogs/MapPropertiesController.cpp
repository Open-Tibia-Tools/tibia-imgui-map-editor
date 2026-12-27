#include "Presentation/Dialogs/MapPropertiesController.h"

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Presentation/NotificationHelper.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Map/MapParityValidator.h"
#include "Services/Properties/MapPropertyService.h"
#include "UI/Dialogs/Properties/MapPropertiesDialog.h"
#include "UI/Panels/MapPropertiesPanel.h"
#include <format>

namespace MapEditor::Presentation {

namespace MapProps = Services::Properties::MapPropertyService;

const Domain::ClientVersion *MapPropertiesController::resolveClientVersion(
    const Domain::ChunkedMap &map) const noexcept {
  if (open_client_version_) {
    return open_client_version_;
  }
  if (client_version_provider_) {
    if (const auto *cv = client_version_provider_()) {
      return cv;
    }
  }
  if (versions_) {
    const auto &ver = map.getVersion();
    return versions_->findBestMatch(ver.items_minor_version,
                                    ver.items_major_version);
  }
  return nullptr;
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

void MapPropertiesController::refreshAnalysisIfNeeded(
    UI::MapPropertiesDialog &dialog, const Domain::ChunkedMap &map,
    const Services::ClientDataService *client_data) {
  const Domain::ClientVersion *cv = resolveClientVersion(map);
  const auto detected_fluid = resolveDetectedFluidMapping(client_data);
  const bool workspace_locked = isWorkspaceIntentLocked();
  dialog.setFormatContext(cv, detected_fluid, workspace_locked);

  if (!dialog.isSupported()) {
    dialog.clearFormatChangeAnalysis();
    last_analysis_key_.reset();
    return;
  }

  const auto &edit = dialog.getEdit();
  const auto plan = MapProps::planMapProperties(map, edit);
  const Domain::MapFormatProfile proposed =
      plan.supported ? plan.next_format_profile
                     : UI::MapPropertiesPanel::buildProfileFromEdit(edit);

  const AnalysisKey key{
      .map = &map,
      .map_revision = map.getRevision(),
      .client_data = client_data,
      .client_version = cv,
      .workspace_locked = workspace_locked,
      .proposed_profile = proposed,
      .proposed_items_major = edit.items_major,
      .proposed_items_minor = edit.items_minor,
  };
  if (last_analysis_key_.has_value() && *last_analysis_key_ == key &&
      dialog.hasFormatChangeAnalysis()) {
    return;
  }

  const Domain::MapFormatProfile &current_profile = map.getFormatProfile();
  const Domain::MapFormatProfile *workspace_intent =
      workspace_locked ? &current_profile : nullptr;
  auto analysis = Services::MapParityValidator::analyzeFormatChange(
      map, client_data, current_profile, proposed, cv, workspace_intent,
      edit.items_major, edit.items_minor);
  dialog.setFormatChangeAnalysis(std::move(analysis));
  last_analysis_key_ = key;
}

bool MapPropertiesController::open(const OpenContext &ctx) {
  if (!ctx.dialog || !ctx.map) {
    return false;
  }

  const bool supported = MapProps::isSupported(*ctx.map);
  const auto metadata = MapProps::readMapMetadata(*ctx.map, ctx.versions);
  const auto edit = MapProps::readMapProperties(*ctx.map);

  session_id_ = ctx.session_id;
  open_ = true;
  active_dialog_ = ctx.dialog;
  versions_ = ctx.versions;
  open_client_data_ = ctx.client_data;
  open_client_version_ = ctx.client_version;
  last_analysis_key_.reset();

  ctx.dialog->open(edit, metadata, supported);
  refreshAnalysisIfNeeded(*ctx.dialog, *ctx.map, ctx.client_data);
  return true;
}

void MapPropertiesController::cancel(UI::MapPropertiesDialog *dialog) noexcept {
  UI::MapPropertiesDialog *target = dialog ? dialog : active_dialog_;
  if (target) {
    target->reset();
  }
  open_ = false;
  session_id_ = 0u;
  active_dialog_ = nullptr;
  versions_ = nullptr;
  open_client_data_ = nullptr;
  open_client_version_ = nullptr;
  last_analysis_key_.reset();
}

void MapPropertiesController::cancelIfSession(
    SessionID session_id, UI::MapPropertiesDialog *dialog) noexcept {
  if (open_ && session_id_ == session_id) {
    cancel(dialog);
  }
}

void MapPropertiesController::commitEdit(const ProcessContext &ctx,
                                         bool close_after_commit) {
  if (!ctx.dialog || !ctx.document || !ctx.history) {
    return;
  }
  Domain::ChunkedMap *map = ctx.document->getMap();
  if (!map) {
    return;
  }

  const Services::ClientDataService *client_data =
      ctx.document->getClientData() ? ctx.document->getClientData()
                                    : open_client_data_;
  const bool remap_requested = ctx.dialog->shouldRemapFluidSubtypes();
  const Domain::FluidMapping prev_fluid = map->getFormatProfile().fluid_mapping;
  const auto plan = MapProps::planMapProperties(*map, ctx.dialog->getEdit());

  if (!plan.supported) {
    return;
  }

  // Never bypass a requires-converted-copy blocker in-place.
  if (ctx.dialog->requiresConvertedCopy()) {
    return;
  }

  bool props_applied = false;
  if (plan.has_changes) {
    props_applied =
        MapProps::applyMapProperties(*ctx.document, *ctx.history, plan);
  }

  Services::ParityFixResult remap_result{};
  const Domain::FluidMapping next_fluid =
      plan.next_format_profile.fluid_mapping;
  if (remap_requested && prev_fluid != next_fluid) {
    remap_result = Services::MapParityValidator::remapFluidSubtypes(
        *map, client_data, prev_fluid, next_fluid,
        &ctx.history->getHistoryManager());
    if (remap_result.anyChanged()) {
      ctx.document->setModified(true);
      if (!remap_result.affected_positions.empty()) {
        ctx.document->notifyTilesMutated(remap_result.affected_positions);
      }
    }
  }

  if (ctx.show_notifications && (props_applied || remap_result.anyChanged())) {
    if (remap_result.items_modified > 0u) {
      showSuccess(std::format("Map properties updated ({} fluid item(s) remapped).",
                              remap_result.items_modified),
                  2500);
    } else {
      showSuccess("Map properties updated!", 2500);
    }
  }

  if (!close_after_commit) {
    const auto updated_meta = MapProps::readMapMetadata(*map, versions_);
    const auto updated_edit = MapProps::readMapProperties(*map);
    ctx.dialog->syncCommittedState(updated_edit, updated_meta);
    last_analysis_key_.reset();
    refreshAnalysisIfNeeded(*ctx.dialog, *map, client_data);
  }
}

void MapPropertiesController::processFrame(const ProcessContext &ctx) {
  if (!ctx.dialog) {
    return;
  }

  if (open_ && ctx.active_session_id != session_id_) {
    cancel(ctx.dialog);
    return;
  }

  const Services::ClientDataService *client_data =
      (ctx.document && ctx.document->getClientData())
          ? ctx.document->getClientData()
          : open_client_data_;
  const Domain::ChunkedMap *active_map =
      ctx.document ? ctx.document->getMap() : nullptr;

  if (open_ && active_map) {
    refreshAnalysisIfNeeded(*ctx.dialog, *active_map, client_data);
  }

  const UI::MapPropertiesDialog::Result result = ctx.dialog->render();

  if (result == UI::MapPropertiesDialog::Result::None) {
    if (open_ && active_map) {
      refreshAnalysisIfNeeded(*ctx.dialog, *active_map, client_data);
    }
    return;
  }

  if (result == UI::MapPropertiesDialog::Result::Applied) {
    if (open_ && ctx.active_session_id == session_id_) {
      commitEdit(ctx, false);
    }
    return;
  }

  const bool was_open = open_;
  const SessionID bound_session = session_id_;
  open_ = false;
  session_id_ = 0u;
  active_dialog_ = nullptr;
  last_analysis_key_.reset();

  auto clearOpenRefs = [&]() noexcept {
    versions_ = nullptr;
    open_client_data_ = nullptr;
    open_client_version_ = nullptr;
  };

  if (!was_open || !ctx.document || !ctx.document->getMap() ||
      ctx.active_session_id != bound_session) {
    clearOpenRefs();
    return;
  }

  if (result == UI::MapPropertiesDialog::Result::SaveConvertedCopy) {
    const auto plan =
        MapProps::planMapProperties(*ctx.document->getMap(),
                                    ctx.dialog->getEdit());
    const Domain::MapFormatProfile proposed =
        plan.supported
            ? plan.next_format_profile
            : UI::MapPropertiesPanel::buildProfileFromEdit(
                  ctx.dialog->getEdit());
    const uint32_t next_major = plan.supported
                                    ? plan.next_items_major
                                    : ctx.dialog->getEdit().items_major;
    const uint32_t next_minor = plan.supported
                                    ? plan.next_items_minor
                                    : ctx.dialog->getEdit().items_minor;
    const bool remap_fluid = ctx.dialog->shouldRemapFluidSubtypes();
    clearOpenRefs();
    if (on_save_converted_copy_) {
      on_save_converted_copy_(proposed, next_major, next_minor, remap_fluid);
    } else if (ctx.show_notifications) {
      showWarning("Save Converted Copy is not wired for this session.", 3000);
    }
    return;
  }

  if (result == UI::MapPropertiesDialog::Result::Confirmed) {
    commitEdit(ctx, true);
  }
  clearOpenRefs();
}

} // namespace MapEditor::Presentation
