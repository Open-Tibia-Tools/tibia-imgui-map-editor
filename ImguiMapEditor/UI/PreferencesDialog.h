#pragma once

#include "Core/IFileDialogService.h"
#include "Core/ThemeType.h"
#include "Services/SecondaryClientConstants.h"
#include "UI/Preferences/PreferencesEditorTab.h"
#include "UI/Preferences/PreferencesHotkeysTab.h"
#include "UI/Preferences/PreferencesSecondaryClientTab.h"
#include <filesystem>
#include <functional>
#include <utility>

namespace MapEditor {

namespace Domain {
struct SelectionSettings;
}

namespace Services {
struct AppSettings;
class BrushSettingsService;
class ClientVersionRegistry;
class HotkeyRegistry;
struct ViewSettings;
} // namespace Services

namespace UI {

/**
 * Preferences modal dialog coordinating Editor, Hotkeys, and Secondary Client
 * tab views.
 */
class PreferencesDialog {
public:
  enum class Result { None, Closed };

  PreferencesDialog();
  ~PreferencesDialog();
  PreferencesDialog(const PreferencesDialog &) = delete;
  PreferencesDialog &operator=(const PreferencesDialog &) = delete;

  void show();
  Result render();
  [[nodiscard]] bool isOpen() const { return is_open_; }

  // === Secondary Client Callbacks ===

  using LoadSecondaryCallback = PreferencesSecondaryClientTab::LoadCallback;
  void setLoadSecondaryCallback(LoadSecondaryCallback callback) {
    secondary_client_tab_.setLoadCallback(std::move(callback));
  }

  using UnloadSecondaryCallback = PreferencesSecondaryClientTab::UnloadCallback;
  void setUnloadSecondaryCallback(UnloadSecondaryCallback callback) {
    secondary_client_tab_.setUnloadCallback(std::move(callback));
  }

  using ToggleSecondaryCallback = PreferencesSecondaryClientTab::ToggleCallback;
  void setToggleSecondaryCallback(ToggleSecondaryCallback callback) {
    secondary_client_tab_.setToggleCallback(std::move(callback));
  }

  void setSecondaryClientProvider(Services::SecondaryClientProvider provider) {
    secondary_client_tab_.setSecondaryClientProvider(std::move(provider));
  }

  void setVersionRegistry(Services::ClientVersionRegistry *registry) {
    secondary_client_tab_.setVersionRegistry(registry);
  }

  // === Tab Settings Wiring ===

  void setHotkeyRegistry(Services::HotkeyRegistry *registry) {
    hotkeys_tab_.setHotkeyRegistry(registry);
  }

  void setBrushSettings(Services::BrushSettingsService *settings) {
    brush_settings_ = settings;
  }

  void setAppSettings(Services::AppSettings *settings) {
    app_settings_ = settings;
  }

  void setViewSettings(Services::ViewSettings *settings) {
    view_settings_ = settings;
  }

  void setSelectionSettings(Domain::SelectionSettings *settings) {
    selection_settings_ = settings;
  }

  void setThemePtr(ThemeType *theme_ptr) { theme_ptr_ = theme_ptr; }

  void setFileDialogService(Core::IFileDialogService *service) noexcept {
    secondary_client_tab_.setFileDialogService(service);
  }

  using ApplySettingsCallback = std::function<void()>;
  void setApplySettingsCallback(ApplySettingsCallback callback) {
    on_apply_settings_ = std::move(callback);
  }

  using ClientConfigCallback = std::function<void()>;
  void setClientConfigCallback(ClientConfigCallback callback) {
    on_open_client_config_ = std::move(callback);
  }

private:
  void renderHeaderBar(bool &opened_client_config) const;
  void renderTabBar(float footer_height);
  [[nodiscard]] bool renderFooter() const;
  [[nodiscard]] bool shouldCloseOnEscape() const;
  void closeModal(Result &result);

  bool is_open_ = false;
  bool should_open_ = false;

  // Editor tab dependencies (non-owning)
  Services::BrushSettingsService *brush_settings_ = nullptr;
  Services::AppSettings *app_settings_ = nullptr;
  Services::ViewSettings *view_settings_ = nullptr;
  Domain::SelectionSettings *selection_settings_ = nullptr;
  ThemeType *theme_ptr_ = nullptr;

  ApplySettingsCallback on_apply_settings_;
  ClientConfigCallback on_open_client_config_;

  // Dedicated tab views
  PreferencesEditorTab editor_tab_;
  PreferencesHotkeysTab hotkeys_tab_;
  PreferencesSecondaryClientTab secondary_client_tab_;
};

} // namespace UI
} // namespace MapEditor
