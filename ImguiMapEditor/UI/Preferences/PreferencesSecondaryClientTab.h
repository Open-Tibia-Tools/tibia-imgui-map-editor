#pragma once

#include "Core/IFileDialogService.h"
#include "Services/SecondaryClientConstants.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace MapEditor::Services {
class ClientVersionRegistry;
class SecondaryClientData;
} // namespace MapEditor::Services

namespace MapEditor::UI {

/**
 * Owns UI state, presets, async folder browsing, and rendering for the
 * Preferences -> Secondary Client tab. Actual client loading is delegated to
 * the Application layer via LoadSecondaryCallback (OperationCoordinator).
 */
class PreferencesSecondaryClientTab {
public:
  using LoadSecondaryCallback =
      std::function<void(const std::filesystem::path &folder_path)>;
  using UnloadCallback = std::function<void()>;
  using ToggleCallback = std::function<void(bool active)>;
  using SettingsChangedCallback = std::function<void()>;

  PreferencesSecondaryClientTab() = default;
  ~PreferencesSecondaryClientTab() = default;
  PreferencesSecondaryClientTab(const PreferencesSecondaryClientTab &) = delete;
  PreferencesSecondaryClientTab &
  operator=(const PreferencesSecondaryClientTab &) = delete;

  void setLoadSecondaryCallback(LoadSecondaryCallback callback) {
    on_load_secondary_ = std::move(callback);
  }
  void setUnloadCallback(UnloadCallback callback) {
    on_unload_ = std::move(callback);
  }
  void setToggleCallback(ToggleCallback callback) {
    on_toggle_ = std::move(callback);
  }
  void setSettingsChangedCallback(SettingsChangedCallback callback) {
    on_settings_changed_ = std::move(callback);
  }
  void setSecondaryClientProvider(Services::SecondaryClientProvider provider) {
    secondary_client_.setProvider(std::move(provider));
  }
  void setVersionRegistry(Services::ClientVersionRegistry *registry) noexcept {
    version_registry_ = registry;
  }
  void setFileDialogService(Core::IFileDialogService *service) noexcept {
    file_dialog_service_ = service;
  }

  void setLoadError(std::string message) {
    error_message_ = std::move(message);
  }
  void clearLoadError() noexcept { error_message_.clear(); }

  void refreshPresets();
  void onDialogOpened() noexcept { dialog_open_ = true; }
  void onDialogClosed() noexcept {
    dialog_open_ = false;
    file_dialog_owner_.cancelPending();
  }

  void render();

private:
  struct Preset {
    uint32_t index = 0;
    std::string label;
    std::filesystem::path folder_path;
    bool files_valid = false;
  };

  void renderLoadedState(Services::SecondaryClientData &sec_client);
  void renderUnloadedState();
  void renderPresetSelector();
  void renderFolderInput();
  void renderLoadAction();

  Services::SecondaryClientHandle secondary_client_;
  Services::ClientVersionRegistry *version_registry_ = nullptr;
  std::vector<Preset> presets_;
  int selected_preset_ = -1; // -1 = Custom Folder...
  std::string folder_path_;
  std::string error_message_;
  Core::IFileDialogService *file_dialog_service_ = nullptr;
  Core::ScopedFileDialogOwner file_dialog_owner_;
  bool dialog_open_ = false;

  LoadSecondaryCallback on_load_secondary_;
  UnloadCallback on_unload_;
  ToggleCallback on_toggle_;
  SettingsChangedCallback on_settings_changed_;
};

} // namespace MapEditor::UI
