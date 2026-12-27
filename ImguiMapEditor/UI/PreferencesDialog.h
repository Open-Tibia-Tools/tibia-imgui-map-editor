#pragma once
#include "Domain/OtbmDataTypes.h"
#include "Services/SecondaryClientConstants.h"
#include "UI/Core/Theme.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace MapEditor {

namespace Core {
class INotificationSink;
} // namespace Core

namespace Domain {
struct SelectionSettings;
}

namespace Services {
struct AppSettings;
class BrushSettingsService;
class ClientVersionRegistry;
class HotkeyRegistry;
struct OtbmSettings;
class SecondaryClientData;
struct ViewSettings;
} // namespace Services

namespace UI {

/**
 * Preferences dialog with settings tabs.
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
  bool isOpen() const { return is_open_; }

  // === Secondary Client Callbacks ===

  /**
   * Set callback for loading secondary client.
   * @param callback Receives folder_path containing Tibia.dat, Tibia.spr,
   * items.otb
   */
  using LoadSecondaryCallback =
      std::function<bool(const std::filesystem::path &folder_path)>;
  void setLoadSecondaryCallback(LoadSecondaryCallback callback) {
    on_load_secondary_ = std::move(callback);
  }

  /**
   * Set callback for unloading secondary client.
   */
  using UnloadSecondaryCallback = std::function<void()>;
  void setUnloadSecondaryCallback(UnloadSecondaryCallback callback) {
    on_unload_secondary_ = std::move(callback);
  }

  /**
   * Set callback for toggling secondary client active state.
   */
  using ToggleSecondaryCallback = std::function<void(bool active)>;
  void setToggleSecondaryCallback(ToggleSecondaryCallback callback) {
    on_toggle_secondary_ = std::move(callback);
  }

  /**
   * Set secondary client data provider (for status display).
   */
  void setSecondaryClientProvider(Services::SecondaryClientProvider provider) {
    secondary_client_.setProvider(std::move(provider));
  }

  void setVersionRegistry(Services::ClientVersionRegistry *registry) {
    version_registry_ = registry;
  }

  /**
   * Set hotkey registry for editing.
   */
  void setHotkeyRegistry(Services::HotkeyRegistry *registry) {
    hotkey_registry_ = registry;
  }

  void setOtbmSettings(Services::OtbmSettings *settings) {
    otbm_settings_ = settings;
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

  void setThemePtr(ThemeType* theme_ptr) {
    theme_ptr_ = theme_ptr;
  }

  void setNotificationSink(Core::INotificationSink *sink) {
    notification_sink_ = sink;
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
  struct SecondaryClientPreset {
    uint32_t index = 0;
    std::string label;
    std::filesystem::path folder_path;
    bool files_valid = false;
  };

  void refreshSecondaryPresets();

  bool is_open_ = false;
  bool should_open_ = false;

  // Secondary client state
  Services::SecondaryClientHandle secondary_client_;
  Services::ClientVersionRegistry *version_registry_ = nullptr;
  std::vector<SecondaryClientPreset> secondary_presets_;
  int selected_secondary_preset_ = -1; // -1 = Custom Folder...
  char secondary_folder_path_[512] = "";
  std::string secondary_error_;

  // Hotkey editing state
  struct HotkeyEditorState;
  Services::HotkeyRegistry *hotkey_registry_ = nullptr;
  bool hotkeys_dirty_ = false;
  std::unique_ptr<HotkeyEditorState> hotkey_editor_state_;

  // OTBM settings
  Services::OtbmSettings *otbm_settings_ = nullptr;
  Services::BrushSettingsService *brush_settings_ = nullptr;
  bool otbm_destructive_ack_ = false;
  int selected_otbm_type_ = 0;
  bool otbm_tab_active_ = false;

  // App settings & theme
  Services::AppSettings *app_settings_ = nullptr;
  Services::ViewSettings *view_settings_ = nullptr;
  Domain::SelectionSettings *selection_settings_ = nullptr;
  ThemeType* theme_ptr_ = nullptr;
  Core::INotificationSink *notification_sink_ = nullptr;

  // Callbacks
  LoadSecondaryCallback on_load_secondary_;
  UnloadSecondaryCallback on_unload_secondary_;
  ToggleSecondaryCallback on_toggle_secondary_;
  ApplySettingsCallback on_apply_settings_;
  ClientConfigCallback on_open_client_config_;

  // Tab renderers
  void renderEditorTab();
  void renderTypographySection();
  void renderBrushesSection();
  void renderSelectionSection();
  void renderPropertiesSection();
  void renderPaletteTooltipSection();
  void renderIngamePreviewSection();
  void renderOtbmTab();
  void renderOtbmSettingsPanel();
  void renderSecondaryClientTab();
  void renderHotkeysTab();
};

} // namespace UI
} // namespace MapEditor
