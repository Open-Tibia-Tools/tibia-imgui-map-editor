#include "Application/MapSaveCoordinator.h"

#include "Application/ClientVersionManager.h"
#include "Application/MapLoadingService.h"
#include "Application/MapTabManager.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "Domain/MapFormatProfile.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapSavingService.h"
#include "Utils/PathUtf8.h"
#include "Utils/ScopedFlag.h"
#include <cstdint>
#include <memory>
#include <spdlog/spdlog.h>
#include <string>
#include <utility>

namespace MapEditor {
namespace AppLogic {

MapSaveCoordinator::MapSaveCoordinator(MapTabManager &tab_manager,
                                       const MapLoadingService &loading_service,
                                       bool &is_loading_flag)
    : tab_manager_(tab_manager), loading_service_(loading_service),
      is_loading_(is_loading_flag) {}

EditorSession *
MapSaveCoordinator::findSessionById(SessionID session_id,
                                    int *out_tab_index) const {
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

std::vector<MapSaveCoordinator::SessionID>
MapSaveCoordinator::collectModifiedSessionIds() const {
  std::vector<SessionID> modified_ids;
  for (int i = 0; i < tab_manager_.getTabCount(); ++i) {
    if (auto *session = tab_manager_.getSession(i);
        session && session->isModified()) {
      modified_ids.push_back(session->getID());
    }
  }
  return modified_ids;
}

void MapSaveCoordinator::saveActiveMap() {
  auto *session = tab_manager_.getActiveSession();
  if (!session || !session->getMap()) {
    spdlog::warn("No active map to save");
    return;
  }
  saveSessionAsync(session->getID(), nullptr);
}

bool MapSaveCoordinator::saveSession(SessionID session_id) {
  auto *session = findSessionById(session_id);
  if (!session || !session->getMap()) {
    spdlog::warn("Target map session {} not found for save", session_id);
    return false;
  }

  const std::filesystem::path save_path =
      Utils::toUtf8Path(session->getMap()->getFilename());
  if (save_path.empty()) {
    return false;
  }

  return performSave(*session, save_path, false);
}

void MapSaveCoordinator::saveSessionAsync(SessionID session_id,
                                          std::function<void(bool)> cb) {
  auto *session = findSessionById(session_id);
  if (!session || !session->getMap()) {
    spdlog::warn("Target map session {} not found for save", session_id);
    if (cb) {
      cb(false);
    }
    return;
  }

  const std::filesystem::path save_path =
      Utils::toUtf8Path(session->getMap()->getFilename());
  if (!save_path.empty()) {
    const bool ok = performSave(*session, save_path, false);
    if (cb) {
      cb(ok);
    }
    return;
  }

  if (!file_dialog_service_) {
    spdlog::error("File dialog service unavailable.");
    if (cb) {
      cb(false);
    }
    return;
  }

  Core::SaveFileDialogOptions opts;
  opts.filters = {{"OTBM Maps", "otbm"}};
  opts.default_filename = "untitled.otbm";
  file_dialog_service_->showSaveFileDialog(
      opts, file_dialog_owner_.token(),
      [this, session_id,
       cb = std::move(cb)](const Core::FileDialogResult &res) {
        if (!res.isSelected()) {
          if (cb) {
            cb(false);
          }
          return;
        }
        auto *target = findSessionById(session_id);
        if (!target || !target->getMap()) {
          spdlog::warn("Target map session {} closed before save completed",
                       session_id);
          if (cb) {
            cb(false);
          }
          return;
        }
        const bool ok = performSave(*target, res.firstPath(), false);
        if (cb) {
          cb(ok);
        }
      });
}

void MapSaveCoordinator::saveActiveMapAs() {
  auto *session = tab_manager_.getActiveSession();
  if (!session || !session->getMap()) {
    spdlog::warn("No active map to save");
    return;
  }
  if (!file_dialog_service_) {
    spdlog::error("File dialog service unavailable.");
    return;
  }

  auto *map = session->getMap();
  std::string default_name = "untitled.otbm";
  const std::filesystem::path current_path =
      Utils::toUtf8Path(map->getFilename());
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

bool MapSaveCoordinator::createAndSaveNewMap(
    const Domain::NewMapConfig &config, const std::filesystem::path &save_path,
    const Domain::ClientVersion *selected_client,
    Domain::MapFormatProfile *out_profile) const {
  const std::string save_path_utf8 = Utils::fromUtf8Path(save_path);
  spdlog::info("Creating and saving new map: {} to {}", config.map_name,
               save_path_utf8);

  Domain::MapFormatProfile profile;
  const bool explicit_profile = config.format_profile.has_value();
  if (explicit_profile) {
    profile = *config.format_profile;
  } else if (selected_client) {
    profile = Domain::resolveDefaultMapFormatProfile(*selected_client);
  }
  profile.container_format = Domain::MapContainerFormat::Otbm;
  profile.otbm_version = Domain::otbmVersionFromRaw(config.otbm_version);
  if (profile.spawn_codec_id.empty()) {
    profile.spawn_codec_id = std::string(
        profile.usesSplitSpawns() ? Domain::SpawnCodecs::kCanarySplit
                                  : Domain::SpawnCodecs::kTfsUnified);
  }
  if ((!explicit_profile ||
       profile.source == Domain::FormatDetectionSource::InferredFromClient) &&
      client_data_ && client_data_->getDetectedFluidMapping().has_value()) {
    profile.fluid_mapping = *client_data_->getDetectedFluidMapping();
  }

  const Domain::EffectiveFormatRules rules =
      Domain::resolveFormatRules(profile, selected_client);
  const bool has_custom_items_ver =
      (config.items_major != 0u || config.items_minor != 0u);
  const uint32_t eff_items_major =
      has_custom_items_ver ? config.items_major : rules.default_items_major;
  const uint32_t eff_items_minor =
      has_custom_items_ver ? config.items_minor : rules.default_items_minor;
  const uint32_t eff_client_ver =
      selected_client ? selected_client->getVersion() : 0u;

  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(config.map_width, config.map_height, eff_client_ver,
                 Domain::toRawOtbmVersion(profile.otbm_version),
                 eff_items_major, eff_items_minor, config.description);
  map->setName(config.map_name);
  map->setFilename(save_path_utf8);
  map->setFormatProfile(profile);
  if (profile.hasZones()) {
    map->setZoneStore(
        loading_service_.zoneCodecs().createEmptyStore(profile.zone_system_id));
  } else {
    map->setZoneStore(nullptr);
  }

  // Emit explicit EXT_* headers and valid empty XML sidecars on new maps so
  // servers never fall back to broken CWD relative paths.
  Services::MapSavingService saving_service(nullptr,
                                            &loading_service_.zoneCodecs());
  saving_service.setSaveHouses(true);
  saving_service.setSaveSpawns(true);

  const auto save_result = saving_service.save(
      save_path, *map,
      [](int percent, const std::string &) {
        if (percent == 100 || percent % 10 == 0) {
          spdlog::debug("Save progress: {}%", percent);
        }
      },
      selected_client, /*derive_fresh_sidecar_names=*/true,
      /*emit_empty_sidecars=*/true);

  if (!save_result.success) {
    spdlog::error("Failed to save new map: {}", save_result.error);
    return false;
  }

  if (out_profile) {
    *out_profile = std::move(profile);
  }
  return true;
}

bool MapSaveCoordinator::performSave(EditorSession &session,
                                     const std::filesystem::path &save_path,
                                     bool is_save_as) {
  auto *map = session.getMap();
  if (!map) {
    return false;
  }

  Utils::ScopedFlag loading(
      is_loading_); // Saving also blocks concurrent load/save UI actions

  const std::string prev_filename = map->getFilename();
  const std::filesystem::path prev_session_path = session.getFilePath();
  spdlog::info("Saving map to: {}", Utils::fromUtf8Path(save_path));

  Services::MapSavingService saving_service(client_data_,
                                            &loading_service_.zoneCodecs());
  saving_service.setSaveHouses(true);
  saving_service.setSaveSpawns(true);

  const Domain::ClientVersion *loaded_cv =
      version_manager_ ? version_manager_->getLoadedClientSnapshot() : nullptr;

  const std::filesystem::path prev_path = Utils::toUtf8Path(prev_filename);
  const bool stem_changed =
      is_save_as && (prev_path.empty() || prev_path.stem() != save_path.stem());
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
      spdlog::warn("Map saved with {} warning(s). Check log for details.",
                   save_result.warnings.size());
    } else if (is_save_as) {
      spdlog::info("Map saved as {}",
                   Utils::fromUtf8Path(save_path.filename()));
    } else {
      spdlog::info("Map saved successfully!");
    }

    return true;
  }

  map->setFilename(prev_filename);
  session.setFilePath(prev_session_path);
  spdlog::error("Failed to save map: {}", save_result.error);
  return false;
}

void MapSaveCoordinator::saveAllModified() {
  const std::vector<SessionID> modified_ids = collectModifiedSessionIds();
  for (const SessionID target_id : modified_ids) {
    int tab_idx = -1;
    EditorSession *session = findSessionById(target_id, &tab_idx);
    if (!session || !session->getMap() || !session->isModified()) {
      continue;
    }
    if (tab_idx >= 0) {
      tab_manager_.setActiveTab(tab_idx);
    }
    if (!saveSession(target_id)) {
      return;
    }
  }
}

void MapSaveCoordinator::saveAllModifiedAsync(std::function<void(bool)> cb) {
  saveModifiedQueueStep(collectModifiedSessionIds(), 0, std::move(cb));
}

void MapSaveCoordinator::saveModifiedQueueStep(
    std::vector<SessionID> modified_ids, size_t index,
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
        if (cb) {
          cb(false);
        }
        return;
      }
      ++index;
      continue;
    }
    saveSessionAsync(
        target_id, [this, modified_ids = std::move(modified_ids), index,
                    cb = std::move(cb)](bool saved) mutable {
          if (!saved) {
            if (cb) {
              cb(false);
            }
            return;
          }
          saveModifiedQueueStep(std::move(modified_ids), index + 1,
                                std::move(cb));
        });
    return;
  }
  if (cb) {
    cb(true);
  }
}

} // namespace AppLogic
} // namespace MapEditor
