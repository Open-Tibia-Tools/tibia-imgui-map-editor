#include "Application/MapOperationHandler.h"

#include "Application/ClientVersionManager.h"
#include "Application/MapCompatibilityCoordinator.h"
#include "Application/MapConversionHandler.h"
#include "Application/MapSaveCoordinator.h"
#include "Core/Feedback/FeedbackHelpers.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/StoragePaths.h"
#include "Utils/PathUtf8.h"
#include <cstddef>
#include <format>
#include <spdlog/spdlog.h>
#include <system_error>
#include <utility>

namespace MapEditor {
namespace AppLogic {

namespace {

MapCompatibilityCoordinator::Context makeCompatContext(
    uint32_t current_client_index,
    const Services::ClientDataService *existing_client_data,
    const ClientVersionManager *version_manager,
    bool deferred_load_pending) noexcept {
  return MapCompatibilityCoordinator::Context{
      .current_client_index = current_client_index,
      .existing_client_data = existing_client_data,
      .version_manager = version_manager,
      .deferred_load_pending = deferred_load_pending,
  };
}

} // namespace

std::string MapOperationHandler::formatMissingClientReason(
    const Domain::ClientVersion *cv, uint32_t index,
    const std::filesystem::path &data_root) {
  return MapCompatibilityCoordinator::formatMissingClientReason(cv, index,
                                                                data_root);
}

MapOperationHandler::MapOperationHandler(
    Services::ConfigService &config, Services::ClientVersionRegistry &versions,
    Services::RecentLocationsService &recent_locations,
    AppLogic::MapTabManager &tab_manager,
    Brushes::BrushRegistry &brush_registry,
    Services::TilesetService &tileset_service,
    Core::UserFeedback::IOperationRunner &operation_runner)
    : config_(config), versions_(versions), recent_locations_(recent_locations),
      tab_manager_(tab_manager), operation_runner_(operation_runner),
      loading_service_(std::make_unique<MapLoadingService>(
          versions, brush_registry, tileset_service)),
      conversion_handler_(std::make_unique<MapConversionHandler>(
          tab_manager, nullptr, operation_runner)),
      save_coordinator_(std::make_unique<MapSaveCoordinator>(
          tab_manager, *loading_service_, operation_runner)),
      compatibility_(std::make_unique<MapCompatibilityCoordinator>(
          versions_, *loading_service_)) {
  save_coordinator_->setStoragePaths(versions_.getStoragePaths());
  conversion_handler_->setStoragePaths(versions_.getStoragePaths());
  conversion_handler_->setSaveSessionAsyncCallback(
      [this](SessionID sid, std::function<void(bool)> cb) {
        saveSessionAsync(sid, std::move(cb));
      });
}

// Destructor must be defined in .cpp where forward-declared collaborators are
// complete
MapOperationHandler::~MapOperationHandler() = default;

void MapOperationHandler::setExistingResources(
    Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager) {
  existing_client_data_ = client_data;
  existing_sprite_manager_ = sprite_manager;
  if (!client_data && !sprite_manager) {
    file_dialog_owner_.cancelPending();
    async_owner_.cancelPending();
    if (save_coordinator_) {
      save_coordinator_->cancelPendingDialogs();
    }
    if (conversion_handler_) {
      conversion_handler_->cancelPendingDialogs();
    }
  }
  if (save_coordinator_) {
    save_coordinator_->setClientData(client_data);
  }
  if (conversion_handler_) {
    conversion_handler_->setClientData(client_data);
  }
}

void MapOperationHandler::setFileDialogService(
    Core::IFileDialogService *service) noexcept {
  file_dialog_service_ = service;
  if (save_coordinator_) save_coordinator_->setFileDialogService(service);
  if (conversion_handler_) conversion_handler_->setFileDialogService(service);
}

void MapOperationHandler::setFeedbackSink(
    Core::UserFeedback::IFeedbackSink *sink) noexcept {
  feedback_sink_ = sink;
  if (save_coordinator_) save_coordinator_->setFeedbackSink(sink);
  if (conversion_handler_) conversion_handler_->setFeedbackSink(sink);
}

void MapOperationHandler::setAppSettings(
    const Services::AppSettings *app_settings) noexcept {
  if (save_coordinator_) save_coordinator_->setAppSettings(app_settings);
}

void MapOperationHandler::setStoragePaths(
    Services::StoragePaths storage_paths) noexcept {
  if (save_coordinator_) save_coordinator_->setStoragePaths(storage_paths);
  if (conversion_handler_) conversion_handler_->setStoragePaths(storage_paths);
}

void MapOperationHandler::setIsTabMutationFrozenCallback(
    std::function<bool()> cb) {
  is_tab_mutation_frozen_ = cb;
  if (save_coordinator_) {
    save_coordinator_->setIsCloseFlowActiveCallback(std::move(cb));
  }
}

bool MapOperationHandler::tryFocusAlreadyOpenMap(
    const std::filesystem::path &path) {
  const int existing_idx = tab_manager_.findSessionByPath(path);
  if (existing_idx < 0) return false;
  tab_manager_.setActiveTab(existing_idx);
  Core::UserFeedback::postStatusOrLog(
      feedback_sink_, Core::UserFeedback::Severity::Info, "MapLoad",
      std::format("Switched to already-open map '{}'.",
                  Utils::fromUtf8Path(path.filename())));
  return true;
}

void MapOperationHandler::cancelPendingDialogs() noexcept {
  file_dialog_owner_.cancelPending();
  async_owner_.cancelPending();
  if (save_coordinator_) save_coordinator_->cancelPendingDialogs();
  if (conversion_handler_) conversion_handler_->cancelPendingDialogs();
}

void MapOperationHandler::setClientVersionManager(
    ClientVersionManager *version_manager) {
  version_manager_ = version_manager;
  if (save_coordinator_) save_coordinator_->setClientVersionManager(version_manager);
}

void MapOperationHandler::setZoneCodecRegistry(
    const IO::ZoneCodecRegistry *zone_codecs) {
  if (loading_service_) loading_service_->setZoneCodecRegistry(zone_codecs);
}

const IO::ZoneCodecRegistry *
MapOperationHandler::getZoneCodecRegistry() const noexcept {
  return loading_service_ ? &loading_service_->zoneCodecs() : nullptr;
}

std::optional<Domain::FluidMapping>
MapOperationHandler::getDetectedFluidMapping() const noexcept {
  return existing_client_data_
             ? existing_client_data_->getDetectedFluidMapping()
             : std::nullopt;
}

UI::MapCompatibilityPopup &MapOperationHandler::getCompatibilityPopup() {
  return compatibility_->popup();
}

void MapOperationHandler::handleOpenMap() {
  if (!file_dialog_service_) {
    Core::UserFeedback::postAlertOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Error, "MapLoad",
        "Open Map Failed", "File dialog service is unavailable.");
    return;
  }

  Core::OpenFileDialogOptions opts;
  opts.filters = {{"OTBM Maps", "otbm"}};
  file_dialog_service_->showOpenFileDialog(
      opts, file_dialog_owner_.token(),
      [this](const Core::FileDialogResult &res) {
        if (res.outcome == Core::FileDialogOutcome::Error) {
          Core::UserFeedback::postAlertOrLog(
              feedback_sink_, Core::UserFeedback::Severity::Error, "MapLoad",
              "Open Map Dialog Failed",
              res.error.empty() ? "Failed to open file dialog." : res.error);
          return;
        }
        if (!res.isSelected()) {
          return;
        }
        if (is_tab_mutation_frozen_ && is_tab_mutation_frozen_()) {
          return;
        }

        // Client data must already be loaded from StartupDialog
        if (existing_client_data_) {
          handleSecondMapOpen(res.firstPath());
        } else {
          reportLoadError(
              "No Client Loaded",
              "No client data is loaded. Return to Startup and select a client.");
        }
      });
}

void MapOperationHandler::handleOpenSecMapBrowse() {
  if (!file_dialog_service_) {
    Core::UserFeedback::postAlertOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Error, "MapLoad",
        "Open SEC Map Failed", "File dialog service is unavailable.");
    return;
  }

  file_dialog_service_->showOpenFolderDialog(
      {}, file_dialog_owner_.token(),
      [this](const Core::FileDialogResult &res) {
        if (res.outcome == Core::FileDialogOutcome::Error) {
          Core::UserFeedback::postAlertOrLog(
              feedback_sink_, Core::UserFeedback::Severity::Error, "MapLoad",
              "Open SEC Folder Failed",
              res.error.empty() ? "Failed to open folder dialog." : res.error);
          return;
        }
        if (res.isSelected()) {
          if (is_tab_mutation_frozen_ && is_tab_mutation_frozen_()) {
            return;
          }
          handleOpenSecMapFromMenu(res.firstPath());
        }
      });
}

void MapOperationHandler::handleSaveMap() { save_coordinator_->saveActiveMap(); }
void MapOperationHandler::saveSessionAsync(SessionID session_id,
                                           std::function<void(bool)> cb) {
  save_coordinator_->saveSessionAsync(session_id, std::move(cb));
}
void MapOperationHandler::handleSaveAsMap() {
  save_coordinator_->saveActiveMapAs();
}
void MapOperationHandler::handleSaveAllMaps() {
  save_coordinator_->saveAllModifiedAsync(nullptr);
}
void MapOperationHandler::saveAllModifiedAsync(std::function<void(bool)> cb) {
  save_coordinator_->saveAllModifiedAsync(std::move(cb));
}

void MapOperationHandler::handleSaveConvertedCopy(
    SessionID session_id, const Domain::MapFormatProfile &target_profile,
    uint32_t items_major, uint32_t items_minor, bool remap_fluid_subtypes,
    std::function<void(bool accepted)> on_dialog_resolved) {
  if (!conversion_handler_) {
    Core::UserFeedback::postAlertOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Error, "MapConvert",
        "Conversion Unavailable", "Conversion handler is unavailable.");
    if (on_dialog_resolved) {
      on_dialog_resolved(false);
    }
    return;
  }
  const Domain::ClientVersion *loaded_cv =
      version_manager_ ? version_manager_->getLoadedClientSnapshot() : nullptr;
  const IO::ZoneCodecRegistry *zone_codecs =
      loading_service_ ? &loading_service_->zoneCodecs() : nullptr;
  conversion_handler_->saveConvertedCopy(
      session_id, target_profile, items_major, items_minor,
      remap_fluid_subtypes, zone_codecs, loaded_cv,
      std::move(on_dialog_resolved));
}

void MapOperationHandler::handleOpenRecentMap(const std::filesystem::path &path,
                                              uint32_t index,
                                              bool ignore_signatures,
                                              bool skip_compat_check) {
  if (operation_runner_.isBlockingUi()) {
    return;
  }
  if (tryFocusAlreadyOpenMap(path)) {
    return;
  }
  compatibility_->pruneCancelledCompatProfile(deferred_load_pending_);

  std::error_code ec;
  if (std::filesystem::is_directory(path, ec)) {
    handleOpenSecMapDirect(path, index);
    return;
  }

  // When a client/workspace is already loaded, route OTBM recent-map opens
  // through handleSecondMapOpen() so pre-load items & workspace intent checks
  // match File -> Open (unless explicitly bypassed by Force Load).
  if (existing_client_data_ && !ignore_signatures && !skip_compat_check) {
    handleSecondMapOpen(path);
    return;
  }

  const auto data_root = versions_.getStoragePaths().getBundledDataDir();
  if (index == 0) {
    index = current_client_index_;
  }
  if (index == 0 && !existing_client_data_) {
    index = compatibility_->detectRecentClientIndex(path, data_root);
  }

  auto *client_version = versions_.getVersion(index);
  if (client_version && client_version->validateFiles(data_root)) {
    loadMapFromPath(path, index, ignore_signatures);
  } else {
    reportLoadError(
        "Client Not Configured",
        std::format("Client index {} is not configured.\n{}", index,
                    formatMissingClientReason(client_version, index,
                                              data_root)));
  }
}

void MapOperationHandler::handleNewMapDirect(
    const Domain::NewMapConfig &config) {
  if (operation_runner_.isBlockingUi()) {
    return;
  }

  Domain::NewMapConfig effective_config = config;
  if (version_manager_ && version_manager_->hasWorkspaceMappingIntent()) {
    const auto &intent = *version_manager_->getWorkspaceMappingIntent();
    if (effective_config.format_profile.has_value()) {
      // Enforce only workspace-locked spawn/zone axes; preserve per-map
      // compression, OTBM version, and fluid dialect.
      effective_config.format_profile->spawn_mode = intent.spawn_mode;
      effective_config.format_profile->spawn_codec_id = intent.spawn_codec_id;
      effective_config.format_profile->zone_system_id = intent.zone_system_id;
    } else {
      effective_config.format_profile = intent;
    }
  }

  spdlog::info("Creating new map directly: {} ({}x{})",
               effective_config.map_name, effective_config.map_width,
               effective_config.map_height);

  if (existing_client_data_ && existing_sprite_manager_) {
    MapLoadingResult result =
        loading_service_->createNewMapWithExistingClientData(
            effective_config, existing_client_data_, existing_sprite_manager_);
    finalizeCreatedNewMap(effective_config, current_client_index_,
                          std::move(result));
    return;
  }

  auto plan = loading_service_->prepareNewMapPlan(effective_config,
                                                  current_client_index_);
  if (!plan.ok) {
    reportLoadError("Failed to Create Map",
                    plan.error.empty() ? "Failed to create new map."
                                       : plan.error);
    return;
  }
  const uint32_t resolved_index = plan.resolved_client_index;

  if (!loading_service_->startNewMapLoad(
          operation_runner_, async_owner_.token(), feedback_sink_,
          std::move(plan),
          [this, effective_config, resolved_index](MapLoadingResult result) {
            finalizeCreatedNewMap(effective_config, resolved_index,
                                  std::move(result));
          })) {
    spdlog::warn("Failed to start async new map load");
  }
}

void MapOperationHandler::finalizeCreatedNewMap(
    const Domain::NewMapConfig &config, uint32_t resolved_client_index,
    MapLoadingResult result) {
  if (result.success) {
    current_client_index_ = resolved_client_index;
    pending_map_path_.clear();
    const std::string name = config.map_name;
    transferNewResources(std::move(result));
    Core::UserFeedback::postStatusOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Success, "MapNew",
        std::format("Created new map '{}' ({}x{}).", name, config.map_width,
                    config.map_height));
  } else {
    std::string msg = "Failed to create new map";
    if (!result.error.empty()) {
      msg += ": " + result.error;
    }
    reportLoadError("Failed to Create Map", std::move(msg));
  }
}

bool MapOperationHandler::createAndSaveNewMap(
    const Domain::NewMapConfig &config,
    const std::filesystem::path &save_path) {
  const Domain::ClientVersion *selected_client =
      config.client_index != 0u
          ? versions_.getVersion(config.client_index)
          : (current_client_index_ != 0u
                 ? versions_.getVersion(current_client_index_)
                 : nullptr);

  Domain::MapFormatProfile created_profile;
  if (!save_coordinator_->createAndSaveNewMap(
          config, save_path, selected_client, &created_profile)) {
    return false;
  }

  const std::string save_path_utf8 = Utils::fromUtf8Path(save_path);
  compatibility_->recordPendingCreatedProfile(save_path, created_profile,
                                              deferred_load_pending_);
  spdlog::info("New map saved to: {}", save_path_utf8);
  config_.addRecentFile(save_path_utf8);
  recent_locations_.addRecentMap(save_path, 0);
  Core::UserFeedback::postStatusOrLog(
      feedback_sink_, Core::UserFeedback::Severity::Success, "MapSave",
      "Map created: " + Utils::fromUtf8Path(save_path.filename()));
  return true;
}

void MapOperationHandler::handleOpenSecMapDirect(
    const std::filesystem::path &sec_folder, uint32_t index) {
  if (operation_runner_.isBlockingUi()) {
    return;
  }
  if (tryFocusAlreadyOpenMap(sec_folder)) {
    return;
  }
  const std::string sec_folder_utf8 = Utils::fromUtf8Path(sec_folder);
  spdlog::info("Opening SEC map directly: {} index {}", sec_folder_utf8, index);

  if (existing_client_data_ &&
      (existing_client_data_->getDataSource() != Domain::ItemDataSource::SRV ||
       !existing_client_data_->hasServerIdSupport())) {
    reportLoadError(
        "SRV Client Required",
        "Cannot open a SEC map while a non-SRV client is loaded. "
        "Close open maps and switch to an SRV client profile first.");
    return;
  }
  const bool reuse_existing =
      existing_client_data_ && existing_sprite_manager_ &&
      existing_client_data_->getDataSource() == Domain::ItemDataSource::SRV &&
      existing_client_data_->hasServerIdSupport();
  uint32_t target_index = reuse_existing ? current_client_index_ : index;
  if (!reuse_existing) {
    const auto data_root = versions_.getStoragePaths().getBundledDataDir();
    const auto *cv = versions_.getVersion(target_index);
    if (target_index == 0 || !cv ||
        cv->getDataSource() != Domain::ItemDataSource::SRV ||
        !cv->validateFiles(data_root)) {
      target_index = compatibility_->findFirstValidSrvClientIndex(data_root);
    }
  }

  Services::ClientDataService *reused_cd =
      reuse_existing ? existing_client_data_ : nullptr;
  auto plan =
      loading_service_->prepareSecPlan(sec_folder, target_index, reused_cd);
  if (!plan.ok) {
    reportLoadError("Failed to Load SEC Map",
                    plan.error.empty() ? "Failed to load SEC map."
                                       : plan.error);
    return;
  }
  const uint32_t resolved_index = plan.resolved_client_index;

  if (!loading_service_->startSecLoad(
          operation_runner_, async_owner_.token(), feedback_sink_,
          std::move(plan), reused_cd,
          [this, sec_folder, resolved_index](MapLoadingResult result) {
            finalizeLoadedSec(sec_folder, resolved_index, std::move(result));
          })) {
    spdlog::warn("Failed to start async SEC map load");
  }
}

void MapOperationHandler::finalizeLoadedSec(
    const std::filesystem::path &sec_folder, uint32_t resolved_client_index,
    MapLoadingResult result) {
  if (result.success) {
    current_client_index_ = resolved_client_index;
    pending_map_path_ = sec_folder;
    const size_t tiles = result.map ? result.map->getTileCount() : 0u;
    const std::string sec_folder_utf8 = Utils::fromUtf8Path(sec_folder);
    config_.addRecentFile(sec_folder_utf8);
    recent_locations_.addRecentMap(sec_folder, current_client_index_);
    transferNewResources(std::move(result));
    Core::UserFeedback::postStatusOrLog(
        feedback_sink_, Core::UserFeedback::Severity::Success, "MapLoad",
        std::format("Loaded SEC map '{}' ({} tiles).",
                    Utils::fromUtf8Path(sec_folder.filename()), tiles));
  } else {
    reportLoadError("Failed to Load SEC Map",
                    result.error.empty() ? "Failed to load SEC map."
                                         : result.error);
  }
}

void MapOperationHandler::handleOpenSecMapFromMenu(
    const std::filesystem::path &folder) {
  const auto data_root = versions_.getStoragePaths().getBundledDataDir();
  const uint32_t index =
      compatibility_->findFirstValidSrvClientIndex(data_root);
  if (index > 0) {
    handleOpenSecMapDirect(folder, index);
  } else {
    reportLoadError("SRV Client Required",
                    "No valid SRV client profile was found for this SEC map.");
  }
}

void MapOperationHandler::handleConvertToServerId() {
  if (conversion_handler_) conversion_handler_->convertToServerId();
}
void MapOperationHandler::handleConvertToClientId() {
  if (conversion_handler_) conversion_handler_->convertToClientId();
}

void MapOperationHandler::handleSecondMapOpen(
    const std::filesystem::path &path) {
  if (operation_runner_.isBlockingUi()) {
    return;
  }
  if (tryFocusAlreadyOpenMap(path)) {
    return;
  }
  const auto compat_ctx =
      makeCompatContext(current_client_index_, existing_client_data_,
                        version_manager_, deferred_load_pending_);
  std::string probe_error;
  if (!compatibility_->probeSecondMap(path, compat_ctx, &probe_error)) {
    if (!probe_error.empty()) {
      Core::UserFeedback::postAlertOrLog(
          feedback_sink_, Core::UserFeedback::Severity::Error, "MapLoad",
          "Failed to Read Map", probe_error);
    }
    return;
  }

  loadMapFromPath(path, current_client_index_);
}

UI::MapCompatibilityResult MapOperationHandler::checkMapCompatibility(
    uint32_t map_items_major, uint32_t map_items_minor,
    uint32_t map_otbm_version,
    const Domain::MapFormatProfile *incoming_profile) {
  const auto compat_ctx =
      makeCompatContext(current_client_index_, existing_client_data_,
                        version_manager_, deferred_load_pending_);
  return compatibility_->checkCompatibility(map_items_major, map_items_minor,
                                            map_otbm_version, incoming_profile,
                                            compat_ctx);
}

void MapOperationHandler::loadMapFromPath(const std::filesystem::path &path,
                                          uint32_t index,
                                          bool ignore_signatures) {
  if (operation_runner_.isBlockingUi()) {
    return;
  }

  const size_t missing_creatures_before =
      existing_client_data_
          ? existing_client_data_->getMissingCreatureTypes().size()
          : 0u;

  const uint32_t target_index = (index > 0u) ? index : current_client_index_;
  const bool reuse_existing =
      existing_client_data_ && existing_sprite_manager_;
  Services::ClientDataService *reused_cd =
      reuse_existing ? existing_client_data_ : nullptr;
  const Domain::ClientVersion *loaded_cv =
      (reuse_existing && version_manager_)
          ? version_manager_->getLoadedClientSnapshot()
          : nullptr;

  auto plan = loading_service_->prepareOtbmPlan(
      path, target_index, reused_cd, ignore_signatures, loaded_cv);
  if (!plan.ok) {
    reportLoadError(
        "Failed to Load Map",
        plan.error.empty()
            ? std::format("Failed to load map '{}'.",
                          Utils::fromUtf8Path(path.filename()))
            : plan.error);
    return;
  }
  const uint32_t resolved_index = plan.resolved_client_index;

  auto validate_before_creature_commit =
      [this, path, resolved_index](Domain::ChunkedMap &loaded_map) -> bool {
    compatibility_->applyPendingCreatedProfile(path, loaded_map,
                                               deferred_load_pending_);
    const auto compat_ctx =
        makeCompatContext(resolved_index, existing_client_data_,
                          version_manager_, deferred_load_pending_);
    return compatibility_->validateLoadedSecondMap(path, loaded_map,
                                                   compat_ctx);
  };

  if (!loading_service_->startOtbmLoad(
          operation_runner_, async_owner_.token(), feedback_sink_,
          std::move(plan), reused_cd,
          [this, path, resolved_index,
           missing_creatures_before](MapLoadingResult result) {
            finalizeLoadedOtbm(path, resolved_index, std::move(result),
                               missing_creatures_before);
          },
          std::move(validate_before_creature_commit))) {
    spdlog::warn("Failed to start async OTBM map load");
  }
}

void MapOperationHandler::finalizeLoadedOtbm(
    const std::filesystem::path &path, uint32_t resolved_client_index,
    MapLoadingResult result, size_t missing_creatures_before) {
  if (result.rejected_by_validator) {
    return;
  }
  if (!result.success) {
    reportLoadError(
        "Failed to Load Map",
        result.error.empty()
            ? std::format("Failed to load map '{}'.",
                          Utils::fromUtf8Path(path.filename()))
            : result.error);
    return;
  }

  std::vector<std::string> combined_warnings = result.warnings;
  const Services::ClientDataService *loaded_client_data =
      result.client_data ? result.client_data.get() : existing_client_data_;
  const size_t baseline_missing =
      result.client_data ? 0u : missing_creatures_before;
  if (loaded_client_data && loaded_client_data->hasMissingCreatureTypes()) {
    const size_t missing_after =
        loaded_client_data->getMissingCreatureTypes().size();
    if (missing_after > baseline_missing) {
      const size_t added_missing = missing_after - baseline_missing;
      combined_warnings.push_back(std::format(
          "{} unknown creature/NPC definition(s) defaulted to citizen outfit "
          "(128). Use File -> Import -> Import Monsters/NPCs... to load "
          "definitions.",
          added_missing));
    }
  }

  current_client_index_ = resolved_client_index;
  pending_map_path_ = path;

  const std::string filename = Utils::fromUtf8Path(path.filename());
  const size_t tile_count = result.map ? result.map->getTileCount() : 0u;
  config_.addRecentFile(Utils::fromUtf8Path(path));
  recent_locations_.addRecentMap(path, current_client_index_);
  transferNewResources(std::move(result));

  if (!combined_warnings.empty()) {
    if (feedback_sink_) {
      feedback_sink_->postWarnings({
          .title = "Map Loader Warnings",
          .summary = std::format("Loaded '{}' with {} warning(s).", filename,
                                 combined_warnings.size()),
          .warnings = std::move(combined_warnings),
          .source = "MapLoad",
          .respect_suppress_preference = true,
      });
    } else {
      for (const auto &w : combined_warnings) spdlog::warn("Map load warning: {}", w);
    }
  }
  Core::UserFeedback::postStatusOrLog(
      feedback_sink_, Core::UserFeedback::Severity::Success, "MapLoad",
      std::format("Loaded {} ({} tiles)", filename, tile_count));
}

void MapOperationHandler::transferNewResources(MapLoadingResult result) {
  if (on_map_loaded_) {
    on_map_loaded_(std::move(result.map), std::move(result.client_data),
                   std::move(result.sprite_manager), result.camera_center);
  } else if (result.client_data && loading_service_) {
    loading_service_->unbindClientData();
  }
}

void MapOperationHandler::reportLoadError(std::string title,
                                          std::string message) {
  if (on_startup_load_error_) on_startup_load_error_(message);
  Core::UserFeedback::postAlertOrLog(
      feedback_sink_, Core::UserFeedback::Severity::Error, "MapLoad",
      std::move(title), std::move(message));
}

void MapOperationHandler::requestDeferredMapLoad(
    const std::filesystem::path &path, uint32_t index, bool ignore_signatures) {
  spdlog::info("Deferring map load to next frame: {}", Utils::fromUtf8Path(path));
  deferred_load_pending_ = true;
  deferred_load_path_ = path;
  deferred_load_index_ = index;
  deferred_load_ignore_signatures_ = ignore_signatures;
  compatibility_->clearTrackedCompatPopupProfile();
}

void MapOperationHandler::processPendingMapLoad() {
  if (!deferred_load_pending_) return;
  if (operation_runner_.isBlockingUi()) return;
  if (is_tab_mutation_frozen_ && is_tab_mutation_frozen_()) return;
  spdlog::info("Processing deferred map load: {}",
               Utils::fromUtf8Path(deferred_load_path_));
  deferred_load_pending_ = false;
  handleOpenRecentMap(deferred_load_path_, deferred_load_index_,
                      deferred_load_ignore_signatures_, true);
}

} // namespace AppLogic
} // namespace MapEditor
