#include "MapOperationHandler.h"
#include <ranges>

#include "Application/ClientVersionManager.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/SidecarPathUtils.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "ImGuiNotify.hpp"
#include "MapConversionHandler.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapSavingService.h"
#include "Services/StoragePaths.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "UI/Map/MapPanel.h"
#include "Utils/ScopedFlag.h"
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

  loading_service_ = std::make_unique<Services::MapLoadingService>(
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
  zone_codecs_ = zone_codecs;
  if (loading_service_) {
    loading_service_->setZoneCodecRegistry(zone_codecs);
  }
}

// handleNewMap() removed - NewMap is now handled via StartupDialog modal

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

// handleOpenSecMap() removed - now handled by handleOpenSecMapDirect() via
// modal dialog

void MapOperationHandler::handleSaveMap() {
  auto *session = tab_manager_.getActiveSession();
  if (!session || !session->getMap()) {
    spdlog::warn("No active map to save");
    if (on_map_saved_)
      on_map_saved_(false);
    return;
  }

  auto *map = session->getMap();
  std::filesystem::path save_path = IO::toUtf8Path(map->getFilename());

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

  performSave(*session, save_path, false);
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
  std::filesystem::path current_path = IO::toUtf8Path(map->getFilename());
  if (!current_path.empty()) {
    default_name = IO::fromUtf8Path(current_path.filename());
  }

  nfdresult_t result =
      NFD::SaveDialog(outPath, filters, 1, nullptr, default_name.c_str());

  if (result != NFD_OKAY) {
    return;
  }

  std::filesystem::path save_path = outPath.get();
  performSave(*session, save_path, true);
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
  spdlog::info("Saving map to: {}", IO::fromUtf8Path(save_path));

  Services::MapSavingService saving_service(existing_client_data_,
                                             &otbm_settings_, zone_codecs_);
  saving_service.setSaveHouses(true);
  saving_service.setSaveSpawns(true);

  auto save_result = saving_service.save(
      save_path, *map, [](int percent, const std::string &status) {
        spdlog::info("Save progress: {}% - {}", percent, status);
      });

  if (save_result.success) {
    map->setFilename(IO::fromUtf8Path(save_path));
    session.setFilePath(save_path);
    spdlog::info("Map saved successfully. {} tiles, {} items",
                 save_result.tiles_saved, save_result.items_saved);
    session.setModified(false);

    if (!save_result.warnings.empty()) {
      for (const auto &w : save_result.warnings) {
        spdlog::warn("Map save warning: {}", w);
      }
      notify(NotificationType::Warning,
             "Map saved with " + std::to_string(save_result.warnings.size()) +
                 " warning(s). Check log for details.");
    } else {
      std::string success_message =
          is_save_as ? "Map saved as " + IO::fromUtf8Path(save_path.filename())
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
    }
  }
}

void MapOperationHandler::handleOpenRecentMap(const std::filesystem::path &path,
                                              uint32_t index,
                                              bool ignore_signatures) {
  pending_map_path_ = path;

  std::error_code ec;
  if (std::filesystem::is_directory(path, ec)) {
    handleOpenSecMapDirect(path, index);
    return;
  }

  const auto data_root = Services::StoragePaths::getBundledDataDir();

  if (index == 0) {
    index = current_client_index_;
  }
  if (index == 0 && !existing_client_data_) {
    const auto header = IO::OtbmReader::readHeader(path);
    if (header.success) {
      const bool is_otbm_v5 =
          (header.version.otbm_version == static_cast<uint32_t>(IO::OtbmVersion::V5));
      const Domain::ClientVersion *matched = nullptr;
      if (!is_otbm_v5 || header.version.client_version_minor != 0 ||
          header.version.client_version_major != 0) {
        matched = versions_.findBestMatch(header.version.client_version_minor,
                                          header.version.client_version_major);
      }
      if (!matched && is_otbm_v5) {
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
                     index, path.filename().string());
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
               client_version->getClientPath().string();
    } else if (client_version->getDataSource() == Domain::ItemDataSource::Protobuf) {
      std::vector<std::string> missing_files;
      const auto catalog = client_version->getCatalogPath();
      const auto spr = client_version->getSprPath();
      if (catalog.empty() || !std::filesystem::exists(catalog, ec)) {
        missing_files.push_back(catalog.empty() ? "assets/catalog-content.json"
                                                : catalog.filename().string());
      } else {
        if (!spr.empty() && !std::filesystem::exists(spr, ec)) {
          missing_files.push_back(spr.filename().string());
        }
        if (client_version->getAppearancesPath().empty()) {
          missing_files.push_back("appearances-*.dat");
        }
      }
      for (size_t i = 0; i < missing_files.size(); ++i) {
        if (i > 0) reason += ", ";
        reason += missing_files[i];
      }
      reason += " missing from:\n" + client_version->getClientPath().string() +
                "\nPlease add missing Protobuf asset files or configure the correct client path.";
    } else {
      auto missing = [&ec](const std::filesystem::path &p, const char *fallback_name) -> std::string {
        if (!p.empty() && std::filesystem::exists(p, ec)) {
          return "";
        }
        return p.empty() ? std::string(fallback_name) : p.filename().string();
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
      reason += " missing from:\n" + client_version->getClientPath().string() +
                "\nPlease add missing files or configure the correct client path.";
    }
    notify(NotificationType::Error,
           "Client index " + std::to_string(index) +
               " not configured.\n" + reason);
  }
}

// handleProjectConfigConfirmed() removed - legacy ProjectConfigDialog flow no
// longer used

} // namespace AppLogic
} // namespace MapEditor
