#include "MapOperationHandler.h"

#include "ClientVersionManager.h"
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
#include <nfd.hpp>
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
    Services::TilesetService &tileset_service,
    const Services::OtbmSettings &otbm_settings)
    : config_(config), versions_(versions), recent_locations_(recent_locations),
      view_settings_(view_settings), tab_manager_(tab_manager),
      brush_registry_(brush_registry), tileset_service_(tileset_service),
      otbm_settings_(otbm_settings) {

  loading_service_ = std::make_unique<MapLoadingService>(
      versions, view_settings_, brush_registry_, tileset_service_,
      otbm_settings_);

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

  // Update conversion handler with client data
  if (conversion_handler_) {
    conversion_handler_->setClientData(client_data);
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
  NFD::UniquePath outPath;
  nfdfilteritem_t filters[1] = {{"OTBM Maps", "otbm"}};
  nfdresult_t result = NFD::OpenDialog(outPath, filters, 1);

  if (result == NFD_OKAY) {
    pending_map_path_ = outPath.get();

    // Client data must already be loaded from StartupDialog
    if (existing_client_data_) {
      handleSecondMapOpen(pending_map_path_);
    } else {
      notify(NotificationType::Error,
             "No client loaded. Please restart and select a client.");
    }
  }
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
  handleSaveSession(session->getID());
}

void MapOperationHandler::handleSaveSession(
    SessionID session_id, std::function<void()> on_saved,
    std::function<void()> on_cancelled) {
  auto *session = findSessionById(session_id);
  if (!session || !session->getMap()) {
    spdlog::warn("Target map session {} not found for save", session_id);
    if (on_map_saved_) on_map_saved_(false);
    if (on_cancelled) on_cancelled();
    return;
  }

  std::filesystem::path save_path =
      Utils::toUtf8Path(session->getMap()->getFilename());
  if (save_path.empty()) {
    NFD::UniquePath outPath;
    nfdfilteritem_t filters[1] = {{"OTBM Maps", "otbm"}};
    if (NFD::SaveDialog(outPath, filters, 1, nullptr, "untitled.otbm") !=
        NFD_OKAY) {
      if (on_map_saved_) on_map_saved_(false);
      if (on_cancelled) on_cancelled();
      return;
    }
    save_path = outPath.get();
  }

  requestGuardedSave(session_id, save_path, false, std::move(on_saved),
                     std::move(on_cancelled));
}

void MapOperationHandler::handleSaveAsMap() {
  auto *session = tab_manager_.getActiveSession();
  if (!session || !session->getMap()) {
    spdlog::warn("No active map to save");
    return;
  }

  auto *map = session->getMap();

  // Always show file dialog for Save As
  NFD::UniquePath outPath;
  nfdfilteritem_t filters[1] = {{"OTBM Maps", "otbm"}};

  // Suggest current filename if it exists
  std::string default_name = "untitled.otbm";
  std::filesystem::path current_path = Utils::toUtf8Path(map->getFilename());
  if (!current_path.empty()) {
    default_name = Utils::fromUtf8Path(current_path.filename());
  }

  nfdresult_t result =
      NFD::SaveDialog(outPath, filters, 1, nullptr, default_name.c_str());

  if (result != NFD_OKAY) {
    return;
  }

  std::filesystem::path save_path = outPath.get();
  requestGuardedSave(session->getID(), save_path, true);
}

void MapOperationHandler::handleSaveConvertedCopy(
    const Domain::MapFormatProfile &target_profile, uint32_t items_major,
    uint32_t items_minor, bool remap_fluid_subtypes) {
  auto *session = tab_manager_.getActiveSession();
  if (!session || !session->getMap()) {
    notify(NotificationType::Warning, "No active map to convert.");
    return;
  }

  const auto *map = session->getMap();
  const auto current_family = map->getFormatProfile().server_family;
  const auto conversion_mode = Services::MapSavingService::resolveConversionMode(
      current_family, target_profile.server_family);

  if (conversion_mode != IO::OtbmConversionMode::None && !existing_client_data_) {
    notify(NotificationType::Error,
           "Client item catalog is required to save an ID-converted copy.");
    return;
  }

  std::string stem = "untitled";
  const std::filesystem::path current_path =
      Utils::toUtf8Path(map->getFilename());
  if (!current_path.empty() && !current_path.stem().empty()) {
    stem = Utils::fromUtf8Path(current_path.stem());
  }
  const std::string suffix =
      (current_family != target_profile.server_family)
          ? ("_" + Utils::toLowerAscii(std::string(
                       Domain::serverFamilyDisplayName(
                           target_profile.server_family))))
          : std::string("_converted");
  const std::string default_name = stem + suffix + ".otbm";

  NFD::UniquePath outPath;
  nfdfilteritem_t filters[1] = {{"OTBM Maps", "otbm"}};
  const nfdresult_t nfd_result =
      NFD::SaveDialog(outPath, filters, 1, nullptr, default_name.c_str());
  if (nfd_result != NFD_OKAY) {
    return;
  }

  const std::filesystem::path save_path = Utils::toUtf8Path(outPath.get());
  Utils::ScopedFlag loading(is_loading_);

  Services::MapSavingService saving_service(
      existing_client_data_, &otbm_settings_, &loading_service_->zoneCodecs());
  saving_service.setSaveHouses(true);
  saving_service.setSaveSpawns(true);

  const Domain::ClientVersion *loaded_cv =
      version_manager_ ? version_manager_->getLoadedClientSnapshot() : nullptr;
  const Domain::ClientVersion *target_cv =
      (loaded_cv &&
       Domain::inferServerFamily(loaded_cv->getDataSource()) ==
           target_profile.server_family)
          ? loaded_cv
          : nullptr;

  const Services::ConvertedCopyOptions copy_opts{
      .target_profile = target_profile,
      .target_items_major = items_major,
      .target_items_minor = items_minor,
      .client_version = target_cv,
      .conversion_mode = conversion_mode,
      .remap_fluid_subtypes = remap_fluid_subtypes,
  };

  spdlog::info("Saving converted copy ({} OTBM v{}) to: {}",
               Domain::serverFamilyDisplayName(target_profile.server_family),
               Domain::toDisplayOtbmVersion(target_profile.otbm_version),
               Utils::fromUtf8Path(save_path));

  const auto save_result = saving_service.saveConvertedCopy(
      save_path, *map, copy_opts,
      [](int percent, const std::string &status) {
        spdlog::info("Converted copy progress: {}% - {}", percent, status);
      });

  if (!save_result.success) {
    spdlog::error("Failed to save converted copy: {}", save_result.error);
    notify(NotificationType::Error,
           "Failed to save converted copy: " + save_result.error);
    return;
  }

  for (const auto &w : save_result.warnings) {
    spdlog::warn("Converted copy warning: {}", w);
  }

  const std::string filename = Utils::fromUtf8Path(save_path.filename());
  const std::string_view family_label =
      Domain::serverFamilyDisplayName(target_profile.server_family);
  std::string summary =
      (conversion_mode != IO::OtbmConversionMode::None)
          ? std::format("Saved converted copy '{}' ({} OTBM v{}, {} IDs "
                        "converted, {} skipped).",
                        filename, family_label,
                        Domain::toDisplayOtbmVersion(target_profile.otbm_version),
                        save_result.items_converted, save_result.items_skipped)
          : std::format("Saved converted copy '{}' ({} OTBM v{}, {} tiles).",
                        filename, family_label,
                        Domain::toDisplayOtbmVersion(target_profile.otbm_version),
                        save_result.tiles_saved);

  if (!save_result.warnings.empty() || save_result.items_skipped > 0u) {
    if (!save_result.warnings.empty()) {
      summary += std::format(" {} warning(s) logged.",
                             save_result.warnings.size());
    }
    notify(NotificationType::Warning, summary);
  } else {
    notify(NotificationType::Success, summary);
  }
}

void MapOperationHandler::requestGuardedSave(
    SessionID session_id, const std::filesystem::path &save_path,
    bool is_save_as, std::function<void()> on_saved,
    std::function<void()> on_cancelled) {
  auto *session = findSessionById(session_id);
  if (!session || !session->getMap()) {
    if (on_cancelled) {
      on_cancelled();
    }
    return;
  }

  auto do_save = [this, session_id, save_path, is_save_as,
                  on_saved = std::move(on_saved),
                  on_cancelled]() {
    if (auto *s = findSessionById(session_id); s && s->getMap()) {
      if (performSave(*s, save_path, is_save_as)) {
        if (on_saved) {
          on_saved();
        }
        return;
      }
    }
    if (on_cancelled) {
      on_cancelled();
    }
  };

  if (pre_save_gate_) {
    pre_save_gate_(*session, std::move(do_save), std::move(on_cancelled));
  } else {
    do_save();
  }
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
      existing_client_data_, &otbm_settings_, &loading_service_->zoneCodecs());
  saving_service.setSaveHouses(true);
  saving_service.setSaveSpawns(true);

  const Domain::ClientVersion *loaded_cv =
      version_manager_ ? version_manager_->getLoadedClientSnapshot() : nullptr;

  auto save_result = saving_service.save(
      save_path, *map,
      [](int percent, const std::string &status) {
        spdlog::info("Save progress: {}% - {}", percent, status);
      },
      loaded_cv);

  if (save_result.success) {
    map->setFilename(Utils::fromUtf8Path(save_path));
    session.setFilePath(save_path);
    spdlog::info("Map saved successfully. {} tiles, {} items",
                 save_result.tiles_saved, save_result.items_saved);
    session.setModified(false);

    for (const auto &w : save_result.warnings) {
      spdlog::warn("Map save warning: {}", w);
    }
    if (save_result.invalid_generic_attrs > 0) {
      const size_t extra = save_result.warnings.size() > 1u
                               ? save_result.warnings.size() - 1u
                               : 0u;
      std::string msg = std::format(
          "Map saved with warning: skipped {} generic attribute(s) exceeding "
          "OTBM wire limits.",
          save_result.invalid_generic_attrs);
      if (extra > 0u) msg += std::format(" (+{} other warning(s) in log)", extra);
      notify(NotificationType::Warning, msg);
    } else if (!save_result.warnings.empty()) {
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

void MapOperationHandler::setSaveAllCompletionCallbacks(
    std::function<void()> on_all_saved, std::function<void()> on_cancelled) {
  save_all_on_complete_ = std::move(on_all_saved);
  save_all_on_cancel_ = std::move(on_cancelled);
}

void MapOperationHandler::handleSaveAllMaps(
    std::function<void()> on_all_saved, std::function<void()> on_cancelled) {
  ++save_all_generation_;
  pending_save_all_queue_.clear();
  pending_save_all_index_ = 0;
  save_all_active_ = false;
  save_all_on_complete_ = std::move(on_all_saved);
  save_all_on_cancel_ = std::move(on_cancelled);

  for (int i = 0; i < tab_manager_.getTabCount(); ++i) {
    if (auto *session = tab_manager_.getSession(i);
        session && session->isModified()) {
      pending_save_all_queue_.push_back(session->getID());
    }
  }
  if (pending_save_all_queue_.empty()) {
    completeSaveAllQueue(true);
    return;
  }
  save_all_active_ = true;
  advanceSaveAllQueue();
}

void MapOperationHandler::advanceSaveAllQueue() {
  while (save_all_active_ &&
         pending_save_all_index_ < pending_save_all_queue_.size()) {
    const SessionID target_id =
        pending_save_all_queue_[pending_save_all_index_++];
    int tab_idx = -1;
    EditorSession *session = findSessionById(target_id, &tab_idx);
    if (!session || !session->getMap() || !session->isModified()) {
      continue;
    }
    if (tab_idx >= 0) {
      tab_manager_.setActiveTab(tab_idx);
    }

    auto completed_sync = std::make_shared<bool>(false);
    auto step_in_progress = std::make_shared<bool>(true);
    const uint64_t generation = save_all_generation_;

    handleSaveSession(
        target_id,
        [this, generation, completed_sync, step_in_progress]() {
          if (!save_all_active_ || save_all_generation_ != generation) return;
          if (*step_in_progress) {
            *completed_sync = true;
          } else {
            advanceSaveAllQueue();
          }
        },
        [this, generation]() {
          if (!save_all_active_ || save_all_generation_ != generation) return;
          completeSaveAllQueue(false);
        });

    *step_in_progress = false;
    if (!save_all_active_ || !*completed_sync) {
      return;
    }
  }

  if (save_all_active_) {
    completeSaveAllQueue(true);
  }
}

void MapOperationHandler::completeSaveAllQueue(bool succeeded) {
  pending_save_all_queue_.clear();
  pending_save_all_index_ = 0;
  save_all_active_ = false;
  auto on_complete = std::exchange(save_all_on_complete_, nullptr);
  auto on_cancel = std::exchange(save_all_on_cancel_, nullptr);
  if (succeeded) {
    if (on_complete) on_complete();
  } else if (on_cancel) {
    on_cancel();
  }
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
      const bool is_otbm_v5_or_v6 =
          (header.version.otbm_version >=
           Domain::toRawOtbmVersion(Domain::OtbmVersion::V5));
      const Domain::ClientVersion *matched = nullptr;
      if (!is_otbm_v5_or_v6 || header.version.client_version_minor != 0 ||
          header.version.client_version_major != 0) {
        matched = versions_.findBestMatch(header.version.client_version_minor,
                                          header.version.client_version_major);
      }
      if (!matched && is_otbm_v5_or_v6) {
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
