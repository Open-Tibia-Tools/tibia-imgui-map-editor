#pragma once

#include "Application/EditorSession.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/Feedback/IOperationRunner.h"
#include "Core/IFileDialogService.h"
#include "Services/StoragePaths.h"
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
struct AppSettings;
class ClientDataService;
struct MapSaveResult;
} // namespace Services

namespace AppLogic {

class MapLoadingService;
class MapTabManager;

/**
 * Coordinates saving map files: active map Save, Save As, single-session
 * async saves, Save All modified sessions, and create-and-save empty maps.
 */
class MapSaveCoordinator {
public:
  using SessionID = EditorSession::SessionID;

  MapSaveCoordinator(MapTabManager &tab_manager,
                     const MapLoadingService &loading_service,
                     Core::UserFeedback::IOperationRunner &operation_runner);

  MapSaveCoordinator(const MapSaveCoordinator &) = delete;
  MapSaveCoordinator &operator=(const MapSaveCoordinator &) = delete;

  void saveActiveMap();
  void saveSessionAsync(SessionID session_id, std::function<void(bool)> cb);
  void saveActiveMapAs();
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
  void setFeedbackSink(Core::UserFeedback::IFeedbackSink *sink) noexcept {
    feedback_sink_ = sink;
  }
  void setAppSettings(const Services::AppSettings *app_settings) noexcept {
    app_settings_ = app_settings;
  }
  void setStoragePaths(Services::StoragePaths storage_paths) noexcept {
    storage_paths_ = storage_paths;
  }
  void setIsCloseFlowActiveCallback(std::function<bool()> cb) {
    is_close_flow_active_ = std::move(cb);
  }
  void cancelPendingDialogs() noexcept {
    file_dialog_owner_.cancelPending();
    mtime_prompt_owner_.cancelPending();
    async_save_owner_.cancelPending();
    save_in_progress_ = false;
  }

  /// Checks whether `target_path` is already open in a tab other than
  /// `self_session_id` (pass 0 to refuse overwriting ANY open tab).
  /// Posts a standard Error alert via `feedback_sink` when blocked.
  [[nodiscard]] static bool checkNotOpenInOtherTab(
      const MapTabManager &tab_manager, SessionID self_session_id,
      const std::filesystem::path &target_path,
      Core::UserFeedback::IFeedbackSink *feedback_sink, std::string_view source,
      std::string_view error_title);

  [[nodiscard]] static bool
  hasExternalDiskModification(const EditorSession &session,
                              const std::filesystem::path &save_path) noexcept;

private:
  struct SaveCompletionGuard;

  [[nodiscard]] bool isSaveBusy(bool reject_during_close_flow) const noexcept;
  [[nodiscard]] EditorSession *
  findSessionById(SessionID session_id, int *out_tab_index = nullptr) const;
  [[nodiscard]] std::vector<SessionID> collectModifiedSessionIds() const;
  [[nodiscard]] bool
  finalizeSaveResult(EditorSession *session,
                     const std::filesystem::path &save_path,
                     const Services::MapSaveResult &save_result) const;
  void performSaveAsync(SessionID session_id,
                        const std::filesystem::path &save_path,
                        bool is_save_as,
                        std::shared_ptr<SaveCompletionGuard> guard);
  void saveSessionAsAsync(SessionID session_id,
                          std::shared_ptr<SaveCompletionGuard> guard,
                          bool is_save_as);
  void saveModifiedQueueStep(std::vector<SessionID> modified_ids, size_t index,
                             std::shared_ptr<SaveCompletionGuard> guard);

  MapTabManager &tab_manager_;
  const MapLoadingService &loading_service_;
  Core::UserFeedback::IOperationRunner &operation_runner_;

  Services::ClientDataService *client_data_ = nullptr;
  ClientVersionManager *version_manager_ = nullptr;
  const Services::AppSettings *app_settings_ = nullptr;
  Services::StoragePaths storage_paths_;
  Core::UserFeedback::IFeedbackSink *feedback_sink_ = nullptr;
  Core::IFileDialogService *file_dialog_service_ = nullptr;
  std::function<bool()> is_close_flow_active_;
  bool save_in_progress_ = false;
  Core::ScopedFileDialogOwner file_dialog_owner_;
  Core::UserFeedback::ScopedFeedbackOwner mtime_prompt_owner_;
  Core::UserFeedback::ScopedFeedbackOwner async_save_owner_;
};

} // namespace AppLogic
} // namespace MapEditor
