#include "Application/MapOperationHandler.h"

#include "Application/ClientVersionManager.h"
#include "Application/MapCompatibilityCoordinator.h"
#include "Application/MapConversionHandler.h"
#include "Application/MapSaveCoordinator.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/StoragePaths.h"
#include "Utils/PathUtf8.h"
#include "Utils/ScopedFlag.h"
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
    Services::ViewSettings &view_settings, AppLogic::MapTabManager &tab_manager,
    Brushes::BrushRegistry &brush_registry,
    Services::TilesetService &tileset_service)
    : config_(config), versions_(versions), recent_locations_(recent_locations),
      loading_service_(std::make_unique<MapLoadingService>(
          versions, view_settings, brush_registry, tileset_service)),
      conversion_handler_(
          std::make_unique<MapConversionHandler>(tab_manager, nullptr)),
      save_coordinator_(std::make_unique<MapSaveCoordinator>(
          tab_manager, *loading_service_, is_loading_)),
      compatibility_(std::make_unique<MapCompatibilityCoordinator>(
          versions_, *loading_service_)) {}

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
    if (save_coordinator_) {
      save_coordinator_->cancelPendingDialogs();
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
  if (save_coordinator_) {
    save_coordinator_->setFileDialogService(service);
  }
  if (conversion_handler_) {
    conversion_handler_->setFileDialogService(service);
  }
}

void MapOperationHandler::setClientVersionManager(
    ClientVersionManager *version_manager) {
  version_manager_ = version_manager;
  if (save_coordinator_) {
    save_coordinator_->setClientVersionManager(version_manager);
  }
}

void MapOperationHandler::setZoneCodecRegistry(
    const IO::ZoneCodecRegistry *zone_codecs) {
  if (loading_service_) {
    loading_service_->setZoneCodecRegistry(zone_codecs);
  }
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
    notify(NotificationType::Error, "File dialog service unavailable.");
    return;
  }

  Core::OpenFileDialogOptions opts;
  opts.filters = {{"OTBM Maps", "otbm"}};
  file_dialog_service_->showOpenFileDialog(
      opts, file_dialog_owner_.token(),
      [this](const Core::FileDialogResult &res) {
        if (!res.isSelected()) {
          return;
        }
        pending_map_path_ = res.firstPath();

        // Client data must already be loaded from StartupDialog
        if (existing_client_data_) {
          handleSecondMapOpen(pending_map_path_);
        } else {
          notify(NotificationType::Error,
                 "No client loaded. Please restart and select a client.");
        }
      });
}

void MapOperationHandler::handleOpenSecMapBrowse() {
  if (!file_dialog_service_) {
    notify(NotificationType::Error, "File dialog service unavailable.");
    return;
  }

  file_dialog_service_->showOpenFolderDialog(
      {}, file_dialog_owner_.token(),
      [this](const Core::FileDialogResult &res) {
        if (res.isSelected()) {
          handleOpenSecMapFromMenu(res.firstPath());
        }
      });
}

void MapOperationHandler::handleSaveMap() { save_coordinator_->saveActiveMap(); }

bool MapOperationHandler::handleSaveSession(SessionID session_id) {
  return save_coordinator_->saveSession(session_id);
}

void MapOperationHandler::saveSessionAsync(SessionID session_id,
                                           std::function<void(bool)> cb) {
  save_coordinator_->saveSessionAsync(session_id, std::move(cb));
}

void MapOperationHandler::handleSaveAsMap() {
  save_coordinator_->saveActiveMapAs();
}

void MapOperationHandler::handleSaveAllMaps() {
  save_coordinator_->saveAllModified();
}

void MapOperationHandler::saveAllModifiedAsync(std::function<void(bool)> cb) {
  save_coordinator_->saveAllModifiedAsync(std::move(cb));
}

void MapOperationHandler::handleSaveConvertedCopy(
    const Domain::MapFormatProfile &target_profile, uint32_t items_major,
    uint32_t items_minor, bool remap_fluid_subtypes) {
  if (!conversion_handler_) {
    notify(NotificationType::Error, "Conversion handler unavailable.");
    return;
  }
  const Domain::ClientVersion *loaded_cv =
      version_manager_ ? version_manager_->getLoadedClientSnapshot() : nullptr;
  const IO::ZoneCodecRegistry *zone_codecs =
      loading_service_ ? &loading_service_->zoneCodecs() : nullptr;
  conversion_handler_->saveConvertedCopy(
      target_profile, items_major, items_minor, remap_fluid_subtypes,
      zone_codecs, loaded_cv, &is_loading_);
}

void MapOperationHandler::handleOpenRecentMap(const std::filesystem::path &path,
                                              uint32_t index,
                                              bool ignore_signatures,
                                              bool skip_compat_check) {
  compatibility_->pruneCancelledCompatProfile(deferred_load_pending_);
  pending_map_path_ = path;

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
  current_client_index_ = index;

  auto *client_version = versions_.getVersion(index);
  if (client_version && client_version->validateFiles(data_root)) {
    Utils::ScopedFlag loading(is_loading_);
    loadMapFromPath(path, index, ignore_signatures);
  } else {
    notify(NotificationType::Error,
           std::format("Client index {} not configured.\n{}", index,
                       formatMissingClientReason(client_version, index,
                                                 data_root)));
  }
}

void MapOperationHandler::handleNewMapDirect(
    const Domain::NewMapConfig &config) {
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

  pending_map_path_ = effective_config.map_name;
  Utils::ScopedFlag loading(is_loading_);

  MapLoadingResult result;
  if (existing_client_data_ && existing_sprite_manager_) {
    result = loading_service_->createNewMapWithExistingClientData(
        effective_config, existing_client_data_, existing_sprite_manager_);
  } else {
    result =
        loading_service_->createNewMap(effective_config, current_client_index_);
  }

  if (result.success) {
    transferNewResources(std::move(result));
  } else {
    std::string msg = "Failed to create new map";
    if (!result.error.empty()) {
      msg += ": " + result.error;
    }
    notify(NotificationType::Error, msg);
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
  notify(NotificationType::Success,
         "Map created: " + Utils::fromUtf8Path(save_path.filename()));
  return true;
}

void MapOperationHandler::handleOpenSecMapDirect(
    const std::filesystem::path &sec_folder, uint32_t index) {
  const std::string sec_folder_utf8 = Utils::fromUtf8Path(sec_folder);
  spdlog::info("Opening SEC map directly: {} index {}", sec_folder_utf8, index);

  pending_map_path_ = sec_folder;
  Utils::ScopedFlag loading(is_loading_);

  MapLoadingResult result;
  if (existing_client_data_ && existing_sprite_manager_ &&
      existing_client_data_->hasServerIdSupport()) {
    spdlog::info(
        "[MapOperationHandler] Loading SEC map with existing client data");
    result = loading_service_->loadSecMapWithExistingClientData(
        sec_folder, existing_client_data_, existing_sprite_manager_);
  } else {
    current_client_index_ = index;
    const auto data_root = versions_.getStoragePaths().getBundledDataDir();
    const auto *cv = versions_.getVersion(current_client_index_);
    if (current_client_index_ == 0 || !cv ||
        cv->getDataSource() != Domain::ItemDataSource::SRV ||
        !cv->validateFiles(data_root)) {
      current_client_index_ =
          compatibility_->findFirstValidSrvClientIndex(data_root);
    }
    result = loading_service_->loadSecMap(sec_folder, current_client_index_);
  }

  if (result.success) {
    config_.addRecentFile(sec_folder_utf8);
    recent_locations_.addRecentMap(sec_folder, current_client_index_);
    transferNewResources(std::move(result));
  } else {
    notify(NotificationType::Error, "Failed to load SEC map: " + result.error);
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
    notify(NotificationType::Error, "No SRV client version found for SEC map");
  }
}

void MapOperationHandler::handleConvertToServerId() {
  if (conversion_handler_) {
    conversion_handler_->convertToServerId();
  }
}

void MapOperationHandler::handleConvertToClientId() {
  if (conversion_handler_) {
    conversion_handler_->convertToClientId();
  }
}

void MapOperationHandler::handleSecondMapOpen(
    const std::filesystem::path &path) {
  const auto compat_ctx =
      makeCompatContext(current_client_index_, existing_client_data_,
                        version_manager_, deferred_load_pending_);
  if (!compatibility_->probeSecondMap(path, compat_ctx)) {
    return;
  }

  config_.addRecentFile(Utils::fromUtf8Path(path));
  Utils::ScopedFlag loading(is_loading_);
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
  MapLoadingResult result;
  const size_t missing_creatures_before =
      existing_client_data_
          ? existing_client_data_->getMissingCreatureTypes().size()
          : 0u;

  if (index > 0) {
    current_client_index_ = index;
  }

  if (existing_client_data_ && existing_sprite_manager_) {
    spdlog::info("[MapOperationHandler] Loading map with existing client data");
    result = loading_service_->loadMapWithExistingClientData(
        path, existing_client_data_);
  } else {
    spdlog::info("[MapOperationHandler] Loading map with new client data");
    result = loading_service_->loadMap(path, current_client_index_, path,
                                       ignore_signatures);
  }

  if (!result.success) {
    return;
  }

  if (result.map) {
    compatibility_->applyPendingCreatedProfile(path, *result.map,
                                               deferred_load_pending_);
    const auto compat_ctx =
        makeCompatContext(current_client_index_, existing_client_data_,
                          version_manager_, deferred_load_pending_);
    if (!compatibility_->validateLoadedSecondMap(path, *result.map,
                                                 compat_ctx)) {
      return;
    }
  }

  if (!result.warnings.empty()) {
    for (const auto &w : result.warnings) {
      spdlog::warn("Map load warning: {}", w);
    }
    notify(NotificationType::Warning,
           std::format("Map loaded with {} warning(s). Check log for details.",
                       result.warnings.size()));
  }

  const Services::ClientDataService *loaded_client_data =
      result.client_data ? result.client_data.get() : existing_client_data_;
  const size_t baseline_missing =
      result.client_data ? 0u : missing_creatures_before;
  if (loaded_client_data && loaded_client_data->hasMissingCreatureTypes()) {
    const size_t missing_after =
        loaded_client_data->getMissingCreatureTypes().size();
    if (missing_after > baseline_missing) {
      const size_t added_missing = missing_after - baseline_missing;
      spdlog::warn("Map referenced {} unknown creature/NPC definition(s); "
                   "using default citizen outfit (128)",
                   added_missing);
      notify(NotificationType::Warning,
             std::format("{} unknown creature/NPC definition(s) defaulted "
                         "to citizen outfit (128). Use File -> Import -> "
                         "Import Monsters/NPCs... to load definitions.",
                         added_missing));
    }
  }

  config_.addRecentFile(Utils::fromUtf8Path(path));
  recent_locations_.addRecentMap(path, current_client_index_);
  transferNewResources(std::move(result));
}

void MapOperationHandler::transferNewResources(MapLoadingResult result) {
  if (on_map_loaded_) {
    on_map_loaded_(std::move(result.map), std::move(result.client_data),
                   std::move(result.sprite_manager), result.camera_center);
  }
}

void MapOperationHandler::notify(NotificationType type,
                                 const std::string &message) {
  switch (type) {
  case NotificationType::Success:
    spdlog::info("{}", message);
    break;
  case NotificationType::Error:
    spdlog::error("{}", message);
    break;
  case NotificationType::Warning:
    spdlog::warn("{}", message);
    break;
  case NotificationType::Info:
    spdlog::info("{}", message);
    break;
  }
}

void MapOperationHandler::requestDeferredMapLoad(
    const std::filesystem::path &path, uint32_t index, bool ignore_signatures) {
  spdlog::info("Deferring map load to next frame: {}",
               Utils::fromUtf8Path(path));
  deferred_load_pending_ = true;
  deferred_load_path_ = path;
  deferred_load_index_ = index;
  deferred_load_ignore_signatures_ = ignore_signatures;
  compatibility_->clearTrackedCompatPopupProfile();
}

void MapOperationHandler::processPendingMapLoad() {
  if (!deferred_load_pending_) {
    return;
  }

  spdlog::info("Processing deferred map load: {}",
               Utils::fromUtf8Path(deferred_load_path_));
  deferred_load_pending_ = false;

  // Now safe to load - outside the render frame (Force Load bypasses
  // re-entering handleSecondMapOpen compatibility check)
  handleOpenRecentMap(deferred_load_path_, deferred_load_index_,
                      deferred_load_ignore_signatures_, true);
}

} // namespace AppLogic
} // namespace MapEditor
