#pragma once
#include <memory>

#include "Services/AppSettings.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/RecentLocationsService.h"
#include "Services/StoragePaths.h"
#include "Services/TechnicalItemRegistry.h"
#include "Services/ViewSettings.h"
#include "Domain/SelectionSettings.h"

namespace MapEditor::Services {

class SettingsRegistry {
public:
  SettingsRegistry();
  explicit SettingsRegistry(StoragePaths storage_paths);
  ~SettingsRegistry();

  bool load();
  void save();

  // Accessors
  [[nodiscard]] const StoragePaths &getStoragePaths() const noexcept {
    return storage_paths_;
  }
  ConfigService &getConfig();
  const ConfigService &getConfig() const;

  ClientVersionRegistry &getVersionRegistry();
  const ClientVersionRegistry &getVersionRegistry() const;

  RecentLocationsService &getRecentLocations();
  const RecentLocationsService &getRecentLocations() const;

  ViewSettings &getViewSettings();
  const ViewSettings &getViewSettings() const;

  AppSettings &getAppSettings();
  const AppSettings &getAppSettings() const;

  Domain::SelectionSettings &getSelectionSettings();
  const Domain::SelectionSettings &getSelectionSettings() const;

  static void loadSelectionSettings(const ConfigService &config,
                                    Domain::SelectionSettings &settings);
  static void saveSelectionSettings(ConfigService &config,
                                    const Domain::SelectionSettings &settings);

  HotkeyRegistry &getHotkeyRegistry();
  const HotkeyRegistry &getHotkeyRegistry() const;

  TechnicalItemRegistry &getTechnicalItems();
  const TechnicalItemRegistry &getTechnicalItems() const;

private:
  StoragePaths storage_paths_;
  std::unique_ptr<ConfigService> config_service_;
  std::unique_ptr<ClientVersionRegistry> version_registry_;
  std::unique_ptr<RecentLocationsService> recent_locations_;

  ViewSettings view_settings_;
  AppSettings app_settings_;
  Domain::SelectionSettings selection_settings_;
  HotkeyRegistry hotkey_registry_;
  TechnicalItemRegistry technical_items_;
};

} // namespace MapEditor::Services
