#include "Presentation/Dialogs/MapPropertiesController.h"

#include "Core/Feedback/FeedbackHelpers.h"
#include "Core/IFileDialogService.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/ItemDefinitionStore.h"
#include "IO/SidecarPathUtils.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Properties/MapPropertyService.h"
#include "UI/Dialogs/Properties/MapPropertiesDialog.h"
#include "UI/Panels/MapPropertiesPanel.h"
#include "Utils/PathUtf8.h"
#include <format>
#include <string>
#include <system_error>
#include <utility>

namespace MapEditor::Presentation {

namespace MapProps = Services::Properties::MapPropertyService;

namespace {

[[nodiscard]] bool isSidecarKindEnabled(
    const UI::MapPropertiesPanel::SidecarAvailability &avail,
    UI::MapPropertiesPanel::SidecarKind kind) noexcept {
  switch (kind) {
  case UI::MapPropertiesPanel::SidecarKind::House:
    return avail.house_enabled;
  case UI::MapPropertiesPanel::SidecarKind::Spawn:
    return avail.spawn_enabled;
  case UI::MapPropertiesPanel::SidecarKind::Monster:
    return avail.monster_enabled;
  case UI::MapPropertiesPanel::SidecarKind::Npc:
    return avail.npc_enabled;
  case UI::MapPropertiesPanel::SidecarKind::Zone:
    return avail.zone_enabled;
  case UI::MapPropertiesPanel::SidecarKind::Waypoint:
    return avail.waypoint_enabled;
  }
  return false;
}

[[nodiscard]] const std::string &currentSidecarValue(
    const Services::Properties::MapPropertyEdit &edit,
    UI::MapPropertiesPanel::SidecarKind kind) noexcept {
  switch (kind) {
  case UI::MapPropertiesPanel::SidecarKind::House:
    return edit.house_file;
  case UI::MapPropertiesPanel::SidecarKind::Spawn:
    return edit.spawn_file;
  case UI::MapPropertiesPanel::SidecarKind::Monster:
    return edit.monster_file;
  case UI::MapPropertiesPanel::SidecarKind::Npc:
    return edit.npc_file;
  case UI::MapPropertiesPanel::SidecarKind::Zone:
    return edit.zone_file;
  case UI::MapPropertiesPanel::SidecarKind::Waypoint:
    return edit.waypoint_file;
  }
  return edit.house_file;
}

} // namespace

std::optional<std::string>
MapPropertiesController::resolvePickedSidecarRelativePath(
    const std::filesystem::path &map_file_path,
    const std::filesystem::path &picked_path, std::string *out_error) {
  if (picked_path.empty()) {
    if (out_error) {
      *out_error = "No sidecar XML file was selected.";
    }
    return std::nullopt;
  }

  const std::filesystem::path map_dir =
      map_file_path.empty() ? std::filesystem::path{}
                            : map_file_path.parent_path();
  if (map_dir.empty()) {
    const std::string leaf = Utils::fromUtf8Path(picked_path.filename());
    std::string safe = IO::serializeSafeRelativeSidecar(leaf);
    if (!safe.empty()) {
      return safe;
    }
    if (out_error) {
      *out_error = "Selected XML filename is not a valid sidecar name.";
    }
    return std::nullopt;
  }

  std::error_code ec;
  std::filesystem::path norm_map_dir =
      std::filesystem::weakly_canonical(map_dir, ec);
  if (ec || norm_map_dir.empty()) {
    norm_map_dir = map_dir.lexically_normal();
  }

  ec.clear();
  std::filesystem::path norm_picked =
      std::filesystem::weakly_canonical(picked_path, ec);
  if (ec || norm_picked.empty()) {
    norm_picked = picked_path.lexically_normal();
  }

  ec.clear();
  std::filesystem::path rel =
      std::filesystem::relative(norm_picked, norm_map_dir, ec);
  if (ec || rel.empty()) {
    rel = norm_picked.lexically_relative(norm_map_dir);
  }

  std::string safe = IO::serializeSafeRelativeSidecar(Utils::fromUtf8Path(rel));
  if (!safe.empty()) {
    return safe;
  }
  if (out_error) {
    *out_error =
        "Selected XML file must be inside the map folder or one of its "
        "subfolders so OTBM can store a safe relative sidecar path.";
  }
  return std::nullopt;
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

  feedback_owner_.cancelPending();
  sidecar_dialog_owner_.cancelPending();
  if (ctx.feedback) {
    feedback_sink_ = ctx.feedback;
  }
  converted_copy_dialog_pending_ = false;
  sidecar_dialog_pending_ = false;
  session_id_ = ctx.session_id;
  open_ = true;
  active_dialog_ = ctx.dialog;
  versions_ = ctx.versions;

  const bool supported = MapProps::isSupported(*ctx.map);
  const auto metadata = MapProps::readMapMetadata(
      *ctx.map, ctx.versions,
      resolveClientVersion(*ctx.map, ctx.client_version));
  const auto edit = MapProps::readMapProperties(*ctx.map);

  ctx.dialog->open(edit, metadata, supported);
  syncFormatContext(*ctx.dialog, *ctx.map, ctx.client_data, ctx.client_version);
  return true;
}

void MapPropertiesController::cancel(UI::MapPropertiesDialog *dialog) noexcept {
  feedback_owner_.cancelPending();
  sidecar_dialog_owner_.cancelPending();
  converted_copy_dialog_pending_ = false;
  sidecar_dialog_pending_ = false;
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
    const auto updated_meta = MapProps::readMapMetadata(
        *map, versions_, resolveClientVersion(*map));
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
    if (converted_copy_dialog_pending_ || sidecar_dialog_pending_) {
      return;
    }
    cancel(ctx.dialog);
    return;
  }

  if (open_) {
    active_dialog_ = ctx.dialog;
    if (ctx.feedback) {
      feedback_sink_ = ctx.feedback;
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

  ctx.dialog->setBrowseAvailable(file_dialog_service_ != nullptr);
  const UI::MapPropertiesDialog::Result result = ctx.dialog->render(
      converted_copy_dialog_pending_ || sidecar_dialog_pending_);
  const auto browse_req = ctx.dialog->consumeBrowseRequest();

  if (result == UI::MapPropertiesDialog::Result::None) {
    if (browse_req.has_value() && open_ && active_map &&
        ctx.active_session_id == session_id_ && !sidecar_dialog_pending_ &&
        !converted_copy_dialog_pending_ && file_dialog_service_) {
      const auto kind = *browse_req;
      const auto avail = UI::MapPropertiesPanel::computeSidecarAvailability(
          ctx.dialog->getEdit(), resolveClientVersion(*active_map),
          !active_map->getWaypointFile().empty());
      if (isSidecarKindEnabled(avail, kind)) {
        const std::filesystem::path map_file_path =
            Utils::toUtf8Path(active_map->getFilename());
        const std::filesystem::path map_dir =
            map_file_path.empty() ? std::filesystem::path{}
                                  : map_file_path.parent_path();
        std::filesystem::path default_dir = map_dir;
        const std::string &cur_val =
            currentSidecarValue(ctx.dialog->getEdit(), kind);
        if (!map_dir.empty() && !cur_val.empty() &&
            IO::isSafeSidecarPath(cur_val)) {
          const std::filesystem::path cur_parent =
              (map_dir / Utils::toUtf8Path(cur_val)).parent_path();
          std::error_code ec;
          if (!cur_parent.empty() &&
              std::filesystem::is_directory(cur_parent, ec) && !ec) {
            default_dir = cur_parent;
          }
        }

        const Core::OpenFileDialogOptions opts{
            .filters = {{"XML Files", "xml"}, {"All Files", "*"}},
            .default_directory = std::move(default_dir),
        };
        const SessionID target_sid = session_id_;
        UI::MapPropertiesDialog *dlg_ptr = ctx.dialog;
        const auto tok = sidecar_dialog_owner_.token();
        sidecar_dialog_pending_ = true;
        file_dialog_service_->showOpenFileDialog(
            opts, tok,
            [this, tok, target_sid, dlg_ptr, kind, map_file_path, sink](
                const Core::FileDialogResult &fd_res) {
              if (!tok.isAlive()) {
                return;
              }
              sidecar_dialog_pending_ = false;
              if (!open_ || session_id_ != target_sid ||
                  active_dialog_ != dlg_ptr || !dlg_ptr) {
                return;
              }
              if (fd_res.outcome == Core::FileDialogOutcome::Error) {
                const std::string msg =
                    fd_res.error.empty()
                        ? "Failed to open sidecar XML file dialog."
                        : fd_res.error;
                Core::UserFeedback::postAlertOrLog(
                    sink, Core::UserFeedback::Severity::Error, "MapProperties",
                    "File Browser Error", msg, {},
                    Core::UserFeedback::ModalPriority::Normal, target_sid);
                return;
              }
              if (!fd_res.isSelected()) {
                return;
              }
              std::string err;
              auto rel = resolvePickedSidecarRelativePath(
                  map_file_path, fd_res.firstPath(), &err);
              if (!rel.has_value()) {
                Core::UserFeedback::postAlertOrLog(
                    sink, Core::UserFeedback::Severity::Warning,
                    "MapProperties", "Invalid Sidecar Location",
                    err.empty() ? "Selected XML file cannot be used." : err, {},
                    Core::UserFeedback::ModalPriority::Normal, target_sid);
                return;
              }
              dlg_ptr->setSidecarFile(kind, std::move(*rel));
            });
      }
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
