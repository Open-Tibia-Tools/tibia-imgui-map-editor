#include "MapOperationHandler.h"
#include <ranges>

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

namespace MapEditor {
namespace AppLogic {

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
  // Map ConversionNotificationType to our NotificationType for consistency
  conversion_handler_ = std::make_unique<MapConversionHandler>(
      tab_manager,
      nullptr, // client_data set later via setExistingResources
      [this](ConversionNotificationType type, const std::string &msg) {
        // Convert ConversionNotificationType to NotificationType
        NotificationType nt;
        switch (type) {
        case ConversionNotificationType::Info:
          nt = NotificationType::Info;
          break;
        case ConversionNotificationType::Success:
          nt = NotificationType::Success;
          break;
        case ConversionNotificationType::Warning:
          nt = NotificationType::Warning;
          break;
        case ConversionNotificationType::Error:
          nt = NotificationType::Error;
          break;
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

void MapOperationHandler::handleSaveMap() {
  auto *session = tab_manager_.getActiveSession();
  if (!session || !session->getMap()) {
    spdlog::warn("No active map to save");
    if (on_map_saved_)
      on_map_saved_(false);
    return;
  }

  auto *map = session->getMap();
  std::filesystem::path save_path = Utils::toUtf8Path(map->getFilename());

  if (save_path.empty()) {
    NFD::UniquePath outPath;
    nfdfilteritem_t filters[1] = {{"OTBM Maps", "otbm"}};
    nfdresult_t result =
        NFD::SaveDialog(outPath, filters, 1, nullptr, "untitled.otbm");

    if (result != NFD_OKAY) {
      if (on_map_saved_)
        on_map_saved_(false);
      return;
    }
    save_path = outPath.get();
  }

  requestGuardedSave(*session, save_path, false);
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
  requestGuardedSave(*session, save_path, true);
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
    EditorSession &session, const std::filesystem::path &save_path,
    bool is_save_as) {
  const auto session_id = session.getID();
  auto do_save = [this, session_id, save_path, is_save_as]() {
    for (int i = 0; i < tab_manager_.getTabCount(); ++i) {
      if (auto *s = tab_manager_.getSession(i);
          s && s->getID() == session_id) {
        performSave(*s, save_path, is_save_as);
        return;
      }
    }
  };
  if (pre_save_gate_) {
    pre_save_gate_(session, std::move(do_save));
  } else {
    do_save();
  }
}

void MapOperationHandler::performSave(EditorSession &session,
                                      const std::filesystem::path &save_path,
                                      bool is_save_as) {
  auto *map = session.getMap();
  if (!map)
    return;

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

    if (save_result.invalid_generic_attrs > 0) {
      for (const auto &w : save_result.warnings) {
        spdlog::warn("Map save warning: {}", w);
      }
      const size_t extra_warnings =
          save_result.warnings.size() > 1u ? save_result.warnings.size() - 1u
                                           : 0u;
      std::string warning_msg = std::format(
          "Map saved with warning: skipped {} generic attribute(s) exceeding "
          "OTBM wire limits.",
          save_result.invalid_generic_attrs);
      if (extra_warnings > 0u) {
        warning_msg +=
            std::format(" (+{} other warning(s) in log)", extra_warnings);
      }
      notify(NotificationType::Warning, warning_msg);
    } else if (!save_result.warnings.empty()) {
      for (const auto &w : save_result.warnings) {
        spdlog::warn("Map save warning: {}", w);
      }
      notify(NotificationType::Warning,
             std::format("Map saved with {} warning(s). Check log for details.",
                         save_result.warnings.size()));
    } else {
      std::string success_message =
          is_save_as ? "Map saved as " + Utils::fromUtf8Path(save_path.filename())
                     : "Map saved successfully!";
      notify(NotificationType::Success, success_message);
    }

    if (on_map_saved_ && !is_save_as) {
      on_map_saved_(true);
    }
  } else {
    map->setFilename(prev_filename);
    session.setFilePath(prev_session_path);
    spdlog::error("Failed to save map: {}", save_result.error);
    notify(NotificationType::Error, "Failed to save map: " + save_result.error);
    if (on_map_saved_ && !is_save_as) {
      on_map_saved_(false);
    }
  }
}

void MapOperationHandler::handleSaveAllMaps() {
  for (auto i : std::views::iota(0, tab_manager_.getTabCount())) {
    auto *session = tab_manager_.getSession(i);
    if (session && session->isModified()) {
      tab_manager_.setActiveTab(i);
      handleSaveMap();
      // If save was cancelled or paused by the Pre-Save Parity Gate modal, stop
      // iterating so the pending gate for this tab is not overwritten.
      if (session->isModified()) {
        break;
      }
    }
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

  if (index == 0) {
    index = current_client_index_;
  }
  if (index == 0 && !existing_client_data_) {
    const auto header = IO::OtbmReader::readHeader(path);
    if (header.success) {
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
              cv->validateFiles(data_root)) {
            if (!matched || cv->isDefault()) {
              matched = cv;
            }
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
    std::string reason;
    if (!client_version) {
      reason = "Client version " + std::to_string(index) + " not found.";
    } else if (!client_version->isConfigured()) {
      reason = "No client path configured for version " +
               std::to_string(index) + ".";
    } else if (!client_version->getClientPath().empty() &&
               !std::filesystem::exists(client_version->getClientPath(), ec)) {
      reason = "Client path does not exist:\n" +
               Utils::fromUtf8Path(client_version->getClientPath());
    } else if (client_version->getDataSource() == Domain::ItemDataSource::Protobuf) {
      std::vector<std::string> missing_files;
      const auto catalog = client_version->getCatalogPath();
      const auto spr = client_version->getSprPath();
      if (catalog.empty() || !std::filesystem::exists(catalog, ec)) {
        missing_files.push_back(catalog.empty()
                                    ? "assets/catalog-content.json"
                                    : Utils::fromUtf8Path(catalog.filename()));
      } else {
        if (!spr.empty() && !std::filesystem::exists(spr, ec)) {
          missing_files.push_back(Utils::fromUtf8Path(spr.filename()));
        }
        if (client_version->getAppearancesPath().empty()) {
          missing_files.push_back("appearances-*.dat");
        }
      }
      for (size_t i = 0; i < missing_files.size(); ++i) {
        if (i > 0) reason += ", ";
        reason += missing_files[i];
      }
      reason += " missing from:\n" + Utils::fromUtf8Path(client_version->getClientPath()) +
                "\nPlease add missing Protobuf asset files or configure the correct client path.";
    } else {
      auto missing = [&ec](const std::filesystem::path &p, const char *fallback_name) -> std::string {
        if (!p.empty() && std::filesystem::exists(p, ec)) {
          return "";
        }
        return p.empty() ? std::string(fallback_name) : Utils::fromUtf8Path(p.filename());
      };
      std::vector<std::string> missing_files;
      auto dat_resolved = client_version->getResolvedDatPath();
      auto spr_resolved = client_version->getResolvedSprPath();
      auto dat = dat_resolved.empty()
          ? missing(client_version->getDatPath(), "Tibia.dat")
          : std::string();
      auto spr = spr_resolved.empty()
          ? missing(client_version->getSprPath(), "Tibia.spr")
          : std::string();

      if (!dat.empty()) missing_files.push_back(dat);
      if (!spr.empty()) missing_files.push_back(spr);

      if (client_version->getDataSource() == Domain::ItemDataSource::OTB ||
          client_version->getDataSource() == Domain::ItemDataSource::SRV) {
        const char *fb_name =
            (client_version->getDataSource() == Domain::ItemDataSource::SRV)
                ? "items.srv"
                : "items.otb";
        auto metadata_path = client_version->getItemMetadataPath(std::nullopt, data_root);
        auto db_missing = missing(metadata_path, fb_name);
        if (!db_missing.empty()) {
          const auto base = data_root.empty()
              ? (std::filesystem::current_path(ec) / "data")
              : data_root;
          auto fallback = base /
                          (metadata_path.empty() ? std::filesystem::path(fb_name)
                                                 : metadata_path.filename());
          if (std::filesystem::exists(fallback, ec)) {
            db_missing.clear();
          }
        }
        if (!db_missing.empty()) missing_files.push_back(db_missing);
      }
      for (size_t i = 0; i < missing_files.size(); ++i) {
        if (i > 0) reason += ", ";
        reason += missing_files[i];
      }
      reason += " missing from:\n" + Utils::fromUtf8Path(client_version->getClientPath()) +
                "\nPlease add missing files or configure the correct client path.";
    }
    notify(NotificationType::Error,
           "Client index " + std::to_string(index) +
               " not configured.\n" + reason);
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

namespace {

std::string normalizeCreatedProfileKey(const std::filesystem::path &path) {
  std::error_code ec;
  auto norm = std::filesystem::weakly_canonical(path, ec);
  if (ec || norm.empty()) {
    norm = path.lexically_normal();
  }
  std::string key = Utils::fromUtf8Path(norm);
#ifdef _WIN32
  key = Utils::toLowerAscii(key);
#endif
  return key;
}

} // namespace

void MapOperationHandler::recordPendingCreatedProfile(
    const std::filesystem::path &path,
    const Domain::MapFormatProfile &profile) {
  pruneCancelledCompatProfile();
  std::error_code ec_time, ec_size;
  const auto mtime = std::filesystem::last_write_time(path, ec_time);
  const auto size = std::filesystem::file_size(path, ec_size);
  if (ec_time || ec_size) {
    return;
  }
  const std::string key = normalizeCreatedProfileKey(path);
  pending_created_profiles_[key] = PendingCreatedProfile{profile, mtime, size};
  if (compat_popup_profile_key_ == key) {
    compat_popup_profile_key_.clear();
  }
}

std::optional<Domain::MapFormatProfile>
MapOperationHandler::findPendingCreatedProfile(
    const std::filesystem::path &path, bool consume) {
  pruneCancelledCompatProfile();
  if (pending_created_profiles_.empty()) {
    return std::nullopt;
  }
  const std::string key = normalizeCreatedProfileKey(path);
  auto it = pending_created_profiles_.find(key);
  if (it == pending_created_profiles_.end()) {
    return std::nullopt;
  }
  std::error_code ec_time, ec_size;
  const auto mtime = std::filesystem::last_write_time(path, ec_time);
  const auto size = std::filesystem::file_size(path, ec_size);
  if (ec_time || ec_size || mtime != it->second.last_write_time ||
      size != it->second.file_size) {
    pending_created_profiles_.erase(it);
    if (compat_popup_profile_key_ == key) {
      compat_popup_profile_key_.clear();
    }
    return std::nullopt;
  }
  const Domain::MapFormatProfile profile = it->second.profile;
  if (consume) {
    pending_created_profiles_.erase(it);
    if (compat_popup_profile_key_ == key) {
      compat_popup_profile_key_.clear();
    }
  }
  return profile;
}

void MapOperationHandler::clearPendingCreatedProfile(
    const std::filesystem::path &path) {
  const std::string key = normalizeCreatedProfileKey(path);
  pending_created_profiles_.erase(key);
  if (compat_popup_profile_key_ == key) {
    compat_popup_profile_key_.clear();
  }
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
