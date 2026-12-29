#pragma once

#include "Application/EditorSession.h"
#include "Core/IFileDialogService.h"
#include <cstddef>
#include <filesystem>
#include <functional>
#include <vector>

namespace MapEditor {

class ClientVersionManager;

namespace Domain {
class ClientVersion;
struct MapFormatProfile;
struct NewMapConfig;
} // namespace Domain

namespace Services {
class ClientDataService;
} // namespace Services

namespace AppLogic {

class MapLoadingService;
class MapTabManager;

/**
 * Coordinates saving map files: active map Save, Save As, single-session
 * sync/async saves, Save All modified sessions, and create-and-save empty maps.
 */
class MapSaveCoordinator {
public:
  using SessionID = EditorSession::SessionID;

  MapSaveCoordinator(MapTabManager &tab_manager,
                     const MapLoadingService &loading_service,
                     bool &is_loading_flag);

  MapSaveCoordinator(const MapSaveCoordinator &) = delete;
  MapSaveCoordinator &operator=(const MapSaveCoordinator &) = delete;

  void saveActiveMap();
  [[nodiscard]] bool saveSession(SessionID session_id);
  void saveSessionAsync(SessionID session_id, std::function<void(bool)> cb);
  void saveActiveMapAs();
  void saveAllModified();
  void saveAllModifiedAsync(std::function<void(bool)> cb);

  /**
   * Creates an empty map configured with its resolved 3-axis MapFormatProfile
   * and writes it (with explicit EXT_* headers and empty XML sidecars) to disk.
   */
  [[nodiscard]] bool
  createAndSaveNewMap(const Domain::NewMapConfig &config,
                      const std::filesystem::path &save_path,
                      const Domain::ClientVersion *selected_client,
                      Domain::MapFormatProfile *out_profile = nullptr) const;

  void setClientData(Services::ClientDataService *client_data) noexcept {
    client_data_ = client_data;
  }
  void setClientVersionManager(ClientVersionManager *version_manager) noexcept {
    version_manager_ = version_manager;
  }
  void setFileDialogService(Core::IFileDialogService *service) noexcept {
    file_dialog_service_ = service;
  }
  void cancelPendingDialogs() noexcept { file_dialog_owner_.cancelPending(); }

private:
  [[nodiscard]] EditorSession *
  findSessionById(SessionID session_id, int *out_tab_index = nullptr) const;
  [[nodiscard]] std::vector<SessionID> collectModifiedSessionIds() const;
  [[nodiscard]] bool performSave(EditorSession &session,
                                 const std::filesystem::path &save_path,
                                 bool is_save_as);
  void saveModifiedQueueStep(std::vector<SessionID> modified_ids, size_t index,
                             std::function<void(bool)> cb);

  MapTabManager &tab_manager_;
  const MapLoadingService &loading_service_;
  bool &is_loading_;

  Services::ClientDataService *client_data_ = nullptr;
  ClientVersionManager *version_manager_ = nullptr;
  Core::IFileDialogService *file_dialog_service_ = nullptr;
  Core::ScopedFileDialogOwner file_dialog_owner_;
};

} // namespace AppLogic
} // namespace MapEditor
