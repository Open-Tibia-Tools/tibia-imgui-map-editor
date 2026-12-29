#include "MapOperationHandler.h"

#include "ClientVersionManager.h"
#include "Domain/FormatRules.h"
#include "IO/Otbm/OtbmReader.h"
#include "MapConversionHandler.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapSavingService.h"
#include "Services/StoragePaths.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include "Utils/ScopedFlag.h"
#include <format>
#include <optional>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor {
namespace AppLogic {

namespace {

std::string joinCommaSeparated(const std::vector<std::string> &items) {
  std::string out;
  for (size_t i = 0; i < items.size(); ++i) {
    if (i > 0) out += ", ";
    out += items[i];
  }
  return out;
}

std::string formatMissingClientReason(const Domain::ClientVersion *cv,
                                      uint32_t index,
                                      const std::filesystem::path &data_root) {
  std::error_code ec;
  if (!cv) return std::format("Client version {} not found.", index);
  if (!cv->isConfigured()) {
    return std::format("No client path configured for version {}.", index);
  }
  if (!cv->getClientPath().empty() &&
      !std::filesystem::exists(cv->getClientPath(), ec)) {
    return "Client path does not exist:\n" + Utils::fromUtf8Path(cv->getClientPath());
  }

  std::vector<std::string> missing_files;
  const bool is_proto = (cv->getDataSource() == Domain::ItemDataSource::Protobuf);
  if (is_proto) {
    const auto catalog = cv->getCatalogPath();
    const auto spr = cv->getSprPath();
    if (catalog.empty() || !std::filesystem::exists(catalog, ec)) {
      missing_files.push_back(catalog.empty()
                                  ? "assets/catalog-content.json"
                                  : Utils::fromUtf8Path(catalog.filename()));
    } else {
      if (!spr.empty() && !std::filesystem::exists(spr, ec)) {
        missing_files.push_back(Utils::fromUtf8Path(spr.filename()));
      }
      if (cv->getAppearancesPath().empty()) {
        missing_files.push_back("appearances-*.dat");
      }
    }
  } else {
    auto missingName = [&ec](const std::filesystem::path &p,
                             const char *fb) -> std::string {
      if (!p.empty() && std::filesystem::exists(p, ec)) return {};
      return p.empty() ? std::string(fb) : Utils::fromUtf8Path(p.filename());
    };
    if (cv->getResolvedDatPath().empty()) {
      if (auto d = missingName(cv->getDatPath(), "Tibia.dat"); !d.empty()) {
        missing_files.push_back(std::move(d));
      }
    }
    if (cv->getResolvedSprPath().empty()) {
      if (auto s = missingName(cv->getSprPath(), "Tibia.spr"); !s.empty()) {
        missing_files.push_back(std::move(s));
      }
    }
    if (cv->getDataSource() == Domain::ItemDataSource::OTB ||
        cv->getDataSource() == Domain::ItemDataSource::SRV) {
      const char *fb = (cv->getDataSource() == Domain::ItemDataSource::SRV)
                           ? "items.srv"
                           : "items.otb";
      const auto meta = cv->getItemMetadataPath(std::nullopt, data_root);
      auto db = missingName(meta, fb);
      if (!db.empty()) {
        const auto base = data_root.empty()
                              ? (std::filesystem::current_path(ec) / "data")
                              : data_root;
        const auto fallback =
            base / (meta.empty() ? std::filesystem::path(fb) : meta.filename());
        if (std::filesystem::exists(fallback, ec)) db.clear();
      }
      if (!db.empty()) missing_files.push_back(std::move(db));
    }
  }

  return std::format(
      "{} missing from:\n{}\nPlease add missing {}files or configure the correct client path.",
      joinCommaSeparated(missing_files), Utils::fromUtf8Path(cv->getClientPath()),
      is_proto ? "Protobuf asset " : "");
}

std::string normalizeCreatedProfileKey(const std::filesystem::path &path) {
  std::error_code ec;
  auto norm = std::filesystem::weakly_canonical(path, ec);
  if (ec || norm.empty()) norm = path.lexically_normal();
  std::string key = Utils::fromUtf8Path(norm);
#ifdef _WIN32
  key = Utils::toLowerAscii(key);
#endif
  return key;
}

} // namespace

MapOperationHandler::MapOperationHandler(
    Services::ConfigService &config, Services::ClientVersionRegistry &versions,
    Services::RecentLocationsService &recent_locations,
    Services::ViewSettings &view_settings, AppLogic::MapTabManager &tab_manager,
    Brushes::BrushRegistry &brush_registry,
    Services::TilesetService &tileset_service)
    : config_(config), versions_(versions), recent_locations_(recent_locations),
      view_settings_(view_settings), tab_manager_(tab_manager),
      brush_registry_(brush_registry), tileset_service_(tileset_service) {

  loading_service_ = std::make_unique<MapLoadingService>(
      versions, view_settings_, brush_registry_, tileset_service_);

  // Create conversion handler with notification callback
  conversion_handler_ = std::make_unique<MapConversionHandler>(
      tab_manager, nullptr,
      [this](ConversionNotificationType type, const std::string &msg) {
        NotificationType nt = NotificationType::Info;
        switch (type) {
        case ConversionNotificationType::Info:    nt = NotificationType::Info; break;
        case ConversionNotificationType::Success: nt = NotificationType::Success; break;
        case ConversionNotificationType::Warning: nt = NotificationType::Warning; break;
        case ConversionNotificationType::Error:   nt = NotificationType::Error; break;
        }
        notify(nt, msg);
      });
}

// Destructor must be defined in .cpp where MapConversionHandler is complete
MapOperationHandler::~MapOperationHandler() = default;

void MapOperationHandler::setExistingResources(
    Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager) {
  existing_client_data_ = client_data;
  existing_sprite_manager_ = sprite_manager;
  if (!client_data && !sprite_manager) {
    file_dialog_owner_.cancelPending();
  }

  // Update conversion handler with client data
  if (conversion_handler_) {
    conversion_handler_->setClientData(client_data);
  }
}

void MapOperationHandler::setFileDialogService(
    Core::IFileDialogService *service) noexcept {
  file_dialog_service_ = service;
  if (conversion_handler_) {
    conversion_handler_->setFileDialogService(service);
  }
}

void MapOperationHandler::setClientVersionManager(
    ClientVersionManager *version_manager) {
  version_manager_ = version_manager;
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

EditorSession *MapOperationHandler::findSessionById(
    SessionID session_id, int *out_tab_index) const {
  if (out_tab_index) {
    *out_tab_index = -1;
  }
  if (session_id == 0u) {
    return nullptr;
  }
  for (int i = 0; i < tab_manager_.getTabCount(); ++i) {
    if (auto *s = tab_manager_.getSession(i); s && s->getID() == session_id) {
      if (out_tab_index) {
        *out_tab_index = i;
      }
      return s;
    }
  }
  return nullptr;
}

void MapOperationHandler::handleSaveMap() {
  auto *session = tab_manager_.getActiveSession();
  if (!session || !session->getMap()) {
    spdlog::warn("No active map to save");
    if (on_map_saved_) on_map_saved_(false);
    return;
  }
  saveSessionAsync(session->getID(), nullptr);
}

bool MapOperationHandler::handleSaveSession(SessionID session_id) {
  auto *session = findSessionById(session_id);
  if (!session || !session->getMap()) {
    spdlog::warn("Target map session {} not found for save", session_id);
    if (on_map_saved_) on_map_saved_(false);
    return false;
  }

  const std::filesystem::path save_path =
      Utils::toUtf8Path(session->getMap()->getFilename());
  if (save_path.empty()) {
    if (on_map_saved_) on_map_saved_(false);
    return false;
  }

  return performSave(*session, save_path, false);
}

void MapOperationHandler::saveSessionAsync(SessionID session_id,
                                           std::function<void(bool)> cb) {
  auto *session = findSessionById(session_id);
  if (!session || !session->getMap()) {
    spdlog::warn("Target map session {} not found for save", session_id);
    if (on_map_saved_) on_map_saved_(false);
    if (cb) cb(false);
    return;
  }

  const std::filesystem::path save_path =
      Utils::toUtf8Path(session->getMap()->getFilename());
  if (!save_path.empty()) {
    const bool ok = performSave(*session, save_path, false);
    if (cb) cb(ok);
    return;
  }

  if (!file_dialog_service_) {
    notify(NotificationType::Error, "File dialog service unavailable.");
    if (on_map_saved_) on_map_saved_(false);
    if (cb) cb(false);
    return;
  }

  Core::SaveFileDialogOptions opts;
  opts.filters = {{"OTBM Maps", "otbm"}};
  opts.default_filename = "untitled.otbm";
  file_dialog_service_->showSaveFileDialog(
      opts, file_dialog_owner_.token(),
      [this, session_id, cb = std::move(cb)](
          const Core::FileDialogResult &res) {
        if (!res.isSelected()) {
          if (on_map_saved_) on_map_saved_(false);
          if (cb) cb(false);
          return;
        }
        auto *target = findSessionById(session_id);
        if (!target || !target->getMap()) {
          spdlog::warn("Target map session {} closed before save completed",
                       session_id);
          if (on_map_saved_) on_map_saved_(false);
          if (cb) cb(false);
          return;
        }
        const bool ok = performSave(*target, res.firstPath(), false);
        if (cb) cb(ok);
      });
}

void MapOperationHandler::handleSaveAsMap() {
  auto *session = tab_manager_.getActiveSession();
  if (!session || !session->getMap()) {
    spdlog::warn("No active map to save");
    return;
  }
  if (!file_dialog_service_) {
    notify(NotificationType::Error, "File dialog service unavailable.");
    return;
  }

  auto *map = session->getMap();
  std::string default_name = "untitled.otbm";
  std::filesystem::path current_path = Utils::toUtf8Path(map->getFilename());
  if (!current_path.empty()) {
    default_name = Utils::fromUtf8Path(current_path.filename());
  }

  Core::SaveFileDialogOptions opts;
  opts.filters = {{"OTBM Maps", "otbm"}};
  opts.default_directory = current_path.parent_path();
  opts.default_filename = default_name;

  const SessionID target_sid = session->getID();
  file_dialog_service_->showSaveFileDialog(
      opts, file_dialog_owner_.token(),
      [this, target_sid](const Core::FileDialogResult &res) {
        if (!res.isSelected()) {
          return;
        }
        auto *target = findSessionById(target_sid);
        if (!target || !target->getMap()) {
          spdlog::warn("Target map session {} closed before Save As completed",
                       target_sid);
          return;
        }
        (void)performSave(*target, res.firstPath(), true);
      });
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

bool MapOperationHandler::performSave(EditorSession &session,
                                      const std::filesystem::path &save_path,
                                      bool is_save_as) {
  auto *map = session.getMap();
  if (!map)
    return false;

  Utils::ScopedFlag loading(
      is_loading_); // Saving is also a "loading" operation for UI blocking

  const std::string prev_filename = map->getFilename();
  const std::filesystem::path prev_session_path = session.getFilePath();
  spdlog::info("Saving map to: {}", Utils::fromUtf8Path(save_path));

  Services::MapSavingService saving_service(
      existing_client_data_, &loading_service_->zoneCodecs());
  saving_service.setSaveHouses(true);
  saving_service.setSaveSpawns(true);

  const Domain::ClientVersion *loaded_cv =
      version_manager_ ? version_manager_->getLoadedClientSnapshot() : nullptr;

  const std::filesystem::path prev_path = Utils::toUtf8Path(prev_filename);
  const bool stem_changed =
      is_save_as &&
      (prev_path.empty() || prev_path.stem() != save_path.stem());
  const bool emit_empty_sidecars = is_save_as || prev_path.empty();

  auto save_result = saving_service.save(
      save_path, *map,
      [](int percent, const std::string &status) {
        spdlog::info("Save progress: {}% - {}", percent, status);
      },
      loaded_cv, stem_changed, emit_empty_sidecars);

  if (save_result.success) {
    map->setFilename(Utils::fromUtf8Path(save_path));
    session.setFilePath(save_path);
    spdlog::info("Map saved successfully. {} tiles, {} items",
                 save_result.tiles_saved, save_result.items_saved);
    session.setModified(false);

    for (const auto &w : save_result.warnings) {
      spdlog::warn("Map save warning: {}", w);
    }
    if (!save_result.warnings.empty()) {
      notify(NotificationType::Warning,
             std::format("Map saved with {} warning(s). Check log for details.",
                         save_result.warnings.size()));
    } else {
      notify(NotificationType::Success,
             is_save_as ? "Map saved as " + Utils::fromUtf8Path(save_path.filename())
                        : "Map saved successfully!");
    }

    if (on_map_saved_ && !is_save_as) on_map_saved_(true);
    return true;
  }

  map->setFilename(prev_filename);
  session.setFilePath(prev_session_path);
  spdlog::error("Failed to save map: {}", save_result.error);
  notify(NotificationType::Error, "Failed to save map: " + save_result.error);
  if (on_map_saved_ && !is_save_as) on_map_saved_(false);
  return false;
}

void MapOperationHandler::handleSaveAllMaps() {
  std::vector<SessionID> modified_ids;
  for (int i = 0; i < tab_manager_.getTabCount(); ++i) {
    if (auto *session = tab_manager_.getSession(i);
        session && session->isModified()) {
      modified_ids.push_back(session->getID());
    }
  }
  for (const SessionID target_id : modified_ids) {
    int tab_idx = -1;
    EditorSession *session = findSessionById(target_id, &tab_idx);
    if (!session || !session->getMap() || !session->isModified()) {
      continue;
    }
    if (tab_idx >= 0) {
      tab_manager_.setActiveTab(tab_idx);
    }
    if (!handleSaveSession(target_id)) {
      return;
    }
  }
}

void MapOperationHandler::saveAllModifiedAsync(std::function<void(bool)> cb) {
  std::vector<SessionID> modified_ids;
  for (int i = 0; i < tab_manager_.getTabCount(); ++i) {
    if (auto *session = tab_manager_.getSession(i);
        session && session->isModified()) {
      modified_ids.push_back(session->getID());
    }
  }
  saveModifiedQueueStep(std::move(modified_ids), 0, std::move(cb));
}

void MapOperationHandler::saveModifiedQueueStep(
    std::vector<SessionID> modified_ids,
    size_t index,
    std::function<void(bool)> cb) {
  while (index < modified_ids.size()) {
    const SessionID target_id = modified_ids[index];
    int tab_idx = -1;
    EditorSession *session = findSessionById(target_id, &tab_idx);
    if (!session || !session->getMap() || !session->isModified()) {
      ++index;
      continue;
    }
    if (tab_idx >= 0) {
      tab_manager_.setActiveTab(tab_idx);
    }
    const std::filesystem::path existing_path =
        Utils::toUtf8Path(session->getMap()->getFilename());
    if (!existing_path.empty()) {
      if (!performSave(*session, existing_path, false)) {
        if (cb) cb(false);
        return;
      }
      ++index;
      continue;
    }
    saveSessionAsync(
        target_id,
        [this, modified_ids = std::move(modified_ids), index,
         cb = std::move(cb)](bool saved) mutable {
          if (!saved) {
            if (cb) cb(false);
            return;
          }
          saveModifiedQueueStep(std::move(modified_ids), index + 1,
                                std::move(cb));
        });
    return;
  }
  if (cb) cb(true);
}

void MapOperationHandler::handleOpenRecentMap(const std::filesystem::path &path,
                                              uint32_t index,
                                              bool ignore_signatures,
                                              bool skip_compat_check) {
  pruneCancelledCompatProfile();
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

  const auto data_root = Services::StoragePaths::getBundledDataDir();
  if (index == 0) index = current_client_index_;
  if (index == 0 && !existing_client_data_) {
    if (const auto header = IO::OtbmReader::readHeader(path); header.success) {
      const bool is_otbm_v5 =
          (header.version.otbm_version >=
           Domain::toRawOtbmVersion(Domain::OtbmVersion::V5));
      const Domain::ClientVersion *matched = nullptr;
      if (!is_otbm_v5 || header.version.client_version_minor != 0 ||
          header.version.client_version_major != 0) {
        matched = versions_.findBestMatch(header.version.client_version_minor,
                                          header.version.client_version_major);
      }
      if (!matched && is_otbm_v5) {
        for (const auto *cv : versions_.getAllVersions()) {
          if (cv && cv->getDataSource() == Domain::ItemDataSource::Protobuf &&
              cv->validateFiles(data_root) && (!matched || cv->isDefault())) {
            matched = cv;
          }
        }
      }
      if (matched) {
        index = matched->getIndex();
        spdlog::info("Auto-detected client index {} for recent map '{}'",
                     index, Utils::fromUtf8Path(path.filename()));
      }
    }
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

void MapOperationHandler::handleConvertToServerId() {
  if (conversion_handler_) conversion_handler_->convertToServerId();
}

void MapOperationHandler::handleConvertToClientId() {
  if (conversion_handler_) conversion_handler_->convertToClientId();
}

void MapOperationHandler::recordPendingCreatedProfile(
    const std::filesystem::path &path,
    const Domain::MapFormatProfile &profile) {
  pruneCancelledCompatProfile();
  std::error_code ec_time, ec_size;
  const auto mtime = std::filesystem::last_write_time(path, ec_time);
  const auto size = std::filesystem::file_size(path, ec_size);
  if (ec_time || ec_size) return;
  const std::string key = normalizeCreatedProfileKey(path);
  pending_created_profiles_[key] = PendingCreatedProfile{profile, mtime, size};
  if (compat_popup_profile_key_ == key) compat_popup_profile_key_.clear();
}

std::optional<Domain::MapFormatProfile>
MapOperationHandler::findPendingCreatedProfile(
    const std::filesystem::path &path, bool consume) {
  pruneCancelledCompatProfile();
  if (pending_created_profiles_.empty()) return std::nullopt;
  const std::string key = normalizeCreatedProfileKey(path);
  auto it = pending_created_profiles_.find(key);
  if (it == pending_created_profiles_.end()) return std::nullopt;
  std::error_code ec_time, ec_size;
  const auto mtime = std::filesystem::last_write_time(path, ec_time);
  const auto size = std::filesystem::file_size(path, ec_size);
  if (ec_time || ec_size || mtime != it->second.last_write_time ||
      size != it->second.file_size) {
    pending_created_profiles_.erase(it);
    if (compat_popup_profile_key_ == key) compat_popup_profile_key_.clear();
    return std::nullopt;
  }
  const Domain::MapFormatProfile profile = it->second.profile;
  if (consume) {
    pending_created_profiles_.erase(it);
    if (compat_popup_profile_key_ == key) compat_popup_profile_key_.clear();
  }
  return profile;
}

void MapOperationHandler::clearPendingCreatedProfile(
    const std::filesystem::path &path) {
  const std::string key = normalizeCreatedProfileKey(path);
  pending_created_profiles_.erase(key);
  if (compat_popup_profile_key_ == key) compat_popup_profile_key_.clear();
}

void MapOperationHandler::trackCompatPopupProfile(
    const std::filesystem::path &path) {
  compat_popup_profile_key_ = normalizeCreatedProfileKey(path);
}

void MapOperationHandler::pruneCancelledCompatProfile() {
  if (!compat_popup_profile_key_.empty() && !compatibility_popup_.isOpen() &&
      !deferred_load_pending_) {
    pending_created_profiles_.erase(compat_popup_profile_key_);
    compat_popup_profile_key_.clear();
  }
}

} // namespace AppLogic
} // namespace MapEditor
