#include "Presentation/Dialogs/MapPropertiesController.h"

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/ItemDefinitionStore.h"
#include "Presentation/NotificationHelper.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Map/MapParityValidator.h"
#include "Services/Properties/MapPropertyService.h"
#include "UI/Dialogs/Properties/MapPropertiesDialog.h"
#include "UI/Panels/MapPropertiesPanel.h"
#include <format>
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

void MapPropertiesController::refreshAnalysisIfNeeded(
    UI::MapPropertiesDialog &dialog, const Domain::ChunkedMap &map,
    const CatalogSnapshot &catalog_snap,
    const Services::ClientDataService *live_client_data,
    const Domain::ClientVersion *transient_client_version) {
  const Domain::ClientVersion *cv =
      resolveClientVersion(map, transient_client_version);
  const auto detected_fluid = resolveDetectedFluidMapping(live_client_data);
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
      .map_instance_id = map.getInstanceId(),
      .map_revision = map.getRevision(),
      .catalog_epoch = catalog_snap.catalog_epoch,
      .has_catalog = (catalog_snap.catalog != nullptr),
      .has_client_version = (cv != nullptr),
      .client_version_index = cv ? cv->getIndex() : 0u,
      .client_version_number = cv ? cv->getVersion() : 0u,
      .client_data_source =
          cv ? cv->getDataSource() : Domain::ItemDataSource::OTB,
      .client_otb_major = cv ? cv->getOtbMajor() : 0u,
      .client_otb_minor = cv ? cv->getOtbVersion() : 0u,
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
      map, catalog_snap.catalog, current_profile, proposed, cv,
      workspace_intent, edit.items_major, edit.items_minor);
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
  last_analysis_key_.reset();

  ctx.dialog->open(edit, metadata, supported);
  const CatalogSnapshot catalog_snap = resolveCatalog(nullptr, ctx.client_data);
  refreshAnalysisIfNeeded(*ctx.dialog, *ctx.map, catalog_snap, ctx.client_data,
                          ctx.client_version);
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

  const Services::ClientDataService *live_client_data =
      ctx.document->getClientData();
  const CatalogSnapshot catalog_snap = resolveCatalog(ctx.document);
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
  Services::ParityFixResult remap_result{};
  const Domain::FluidMapping next_fluid =
      plan.next_format_profile.fluid_mapping;
  const bool should_remap = remap_requested && prev_fluid != next_fluid;

  // Wave 6 merge hook: pass fluid_remap into MapPropertyService::applyMapProperties
  // After w6c+w6d merge, replace the two calls below with w6c's atomic overload:
  //   const auto apply_res = MapProps::applyMapProperties(
  //       *ctx.document, *ctx.history, plan,
  //       MapProps::MapPropertyApplyOptions{
  //           .fluid_remap = should_remap
  //               ? std::optional<MapProps::FluidRemapRequest>{
  //                     {.catalog = catalog_snap.catalog, .from = prev_fluid, .to = next_fluid}}
  //               : std::nullopt});
  if (plan.has_changes) {
    props_applied =
        MapProps::applyMapProperties(*ctx.document, *ctx.history, plan);
  }
  if (should_remap) {
    remap_result = Services::MapParityValidator::remapFluidSubtypes(
        *map, catalog_snap.catalog, prev_fluid, next_fluid,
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
    refreshAnalysisIfNeeded(*ctx.dialog, *map, catalog_snap, live_client_data);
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

  const Services::ClientDataService *live_client_data =
      ctx.document ? ctx.document->getClientData() : nullptr;
  const CatalogSnapshot catalog_snap = resolveCatalog(ctx.document);
  const Domain::ChunkedMap *active_map =
      ctx.document ? ctx.document->getMap() : nullptr;

  if (open_ && active_map) {
    refreshAnalysisIfNeeded(*ctx.dialog, *active_map, catalog_snap,
                            live_client_data);
  } else if (open_) {
    ctx.dialog->setFormatContext(nullptr, std::nullopt, false);
  }

  const UI::MapPropertiesDialog::Result result = ctx.dialog->render();

  if (result == UI::MapPropertiesDialog::Result::None) {
    if (open_ && active_map) {
      refreshAnalysisIfNeeded(*ctx.dialog, *active_map, catalog_snap,
                              live_client_data);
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

  auto clearOpenRefs = [&]() noexcept { versions_ = nullptr; };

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
