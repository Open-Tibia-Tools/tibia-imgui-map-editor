#pragma once

#include "Domain/MenuBarDefinition.h"
#include "Domain/SelectionSettings.h"
#include "Presentation/MenuBarActionRegistrar.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "UI/Core/Theme.h"

#include <string>
#include <utility>
#include <vector>

// Forward declarations
namespace MapEditor {
namespace Domain::Palette {
class PaletteRegistry;
}
namespace UI {
class MapPanel;
class PaletteWindowManager;
}
namespace Core {
class ISessionTabProvider;
namespace UserFeedback {
class IFeedbackSink;
}
}
namespace Services {
struct AppSettings;
class BrushSettingsService;
class HotkeyRegistry;
class RecentLocationsService;
}
}

namespace MapEditor {
namespace Presentation {

/**
 * Main menu bar rendered from the bundled data/menubar.toml definition.
 * Action registration is delegated to MenuBarActionRegistrar; any action
 * without a registered handler automatically renders as a disabled "(redux)" item.
 */
class MenuBar {
public:
    using ActionCallback = MenuBarCallbacks::ActionCallback;
    using OpenRecentCallback = MenuBarCallbacks::OpenRecentCallback;
    using FindItemCallback = MenuBarCallbacks::FindItemCallback;
    using SearchCategoryCallback = MenuBarCallbacks::SearchCategoryCallback;

    MenuBar(Services::ViewSettings& view_settings,
            Domain::SelectionSettings& selection_settings,
            UI::MapPanel* map_panel,
            Core::ISessionTabProvider* tab_manager = nullptr);

    MenuBar(const MenuBar&) = delete;
    MenuBar& operator=(const MenuBar&) = delete;
    MenuBar(MenuBar&&) = delete;
    MenuBar& operator=(MenuBar&&) = delete;

    /** Load and activate the single bundled data/menubar.toml layout. */
    bool loadBundledMenuBar(
        const Services::StoragePaths& storage_paths = Services::StoragePaths{});

    /** Install a parsed menu bar definition and rebuild the display cache. */
    void setDefinition(Domain::MenuBarDefinition definition);

    /** Render the complete menu bar inside ImGui::BeginMainMenuBar/EndMainMenuBar. */
    void render(bool registries_busy = false);

    // Action callbacks - set by Application orchestrator
    void setNewMapCallback(ActionCallback cb) { callbacks_.on_new_map = std::move(cb); }
    void setOpenMapCallback(ActionCallback cb) { callbacks_.on_open_map = std::move(cb); }
    void setOpenSecMapCallback(ActionCallback cb) { callbacks_.on_open_sec_map = std::move(cb); }
    void setSaveMapCallback(ActionCallback cb) { callbacks_.on_save_map = std::move(cb); }
    void setSaveAsMapCallback(ActionCallback cb) { callbacks_.on_save_as_map = std::move(cb); }
    void setCloseMapCallback(ActionCallback cb) { callbacks_.on_close_map = std::move(cb); }
    void setImportMapCallback(ActionCallback cb) { callbacks_.on_import_map = std::move(cb); }
    void setImportMonstersCallback(ActionCallback cb) { callbacks_.on_import_monsters = std::move(cb); }
    void setExportMinimapCallback(ActionCallback cb) { callbacks_.on_export_minimap = std::move(cb); }
    void setPreferencesCallback(ActionCallback cb) { callbacks_.on_preferences = std::move(cb); }
    void setClientConfigurationCallback(ActionCallback cb) { callbacks_.on_client_config = std::move(cb); }
    void setSwitchClientCallback(ActionCallback cb) { callbacks_.on_switch_client = std::move(cb); }
    void setQuitCallback(ActionCallback cb) { callbacks_.on_quit = std::move(cb); }
    void setCloseAllMapsCallback(ActionCallback cb) { callbacks_.on_close_all = std::move(cb); }

    // Recent files
    void setOpenRecentCallback(OpenRecentCallback cb) { callbacks_.on_open_recent = std::move(cb); }
    void setRecentFilesService(Services::RecentLocationsService* service) { recent_service_ = service; }

    // Map menu callbacks
    void setEditTownsCallback(ActionCallback cb) { callbacks_.on_edit_towns = std::move(cb); }
    void setMapPropertiesCallback(ActionCallback cb) { callbacks_.on_map_properties = std::move(cb); }
    void setCleanInvalidItemsCallback(ActionCallback cb) { callbacks_.on_clean_invalid_items = std::move(cb); }
    void setCleanInvalidZonesCallback(ActionCallback cb) { callbacks_.on_clean_invalid_zones = std::move(cb); }
    void setClearInvalidHousesCallback(ActionCallback cb) { callbacks_.on_clear_invalid_houses = std::move(cb); }
    void setCleanHouseItemsCallback(ActionCallback cb) { callbacks_.on_clean_house_items = std::move(cb); }
    void setBorderizeMapCallback(ActionCallback cb) { callbacks_.on_borderize_map = std::move(cb); }
    void setRandomizeMapCallback(ActionCallback cb) { callbacks_.on_randomize_map = std::move(cb); }
    void setValidateSpawnsCallback(ActionCallback cb) { callbacks_.on_validate_spawns = std::move(cb); }
    void setParityValidatorCallback(ActionCallback cb) { callbacks_.on_parity_validator = std::move(cb); }
    void setConvertToServerIdCallback(ActionCallback cb) { callbacks_.on_convert_to_server_id = std::move(cb); }
    void setConvertToClientIdCallback(ActionCallback cb) { callbacks_.on_convert_to_client_id = std::move(cb); }

    // Search & Navigation callbacks
    void setFindItemCallback(FindItemCallback cb) { callbacks_.on_find_item = std::move(cb); }
    void setSearchCategoryCallback(SearchCategoryCallback cb) {
        callbacks_.on_search_category = std::move(cb);
    }
    void setShowSearchResultsCallback(ActionCallback cb) {
        callbacks_.on_show_search_results = std::move(cb);
    }

    // Replace Tool callbacks
    void setReplaceItemsCallback(ActionCallback cb) {
        callbacks_.on_replace_items = std::move(cb);
    }
    void setReplaceOnSelectionCallback(ActionCallback cb) {
        callbacks_.on_replace_on_selection = std::move(cb);
    }

    // Window menu callbacks
    void setNewPaletteCallback(ActionCallback cb) { callbacks_.on_new_palette = std::move(cb); }

    // Theme persistence & injected dependencies
    void setThemePtr(ThemeType* theme_ptr) { current_theme_ = theme_ptr; }
    void setAppSettings(Services::AppSettings* app_settings) {
        app_settings_ = app_settings;
        action_registrar_.setAppSettings(app_settings);
    }
    void setBrushSettingsService(Services::BrushSettingsService* brush_settings) {
        action_registrar_.setBrushSettingsService(brush_settings);
    }
    void setHotkeyRegistry(const Services::HotkeyRegistry* hotkey_registry) { hotkey_registry_ = hotkey_registry; }
    void setPaletteDependencies(UI::PaletteWindowManager* manager,
                                const Domain::Palette::PaletteRegistry* registry) {
        palette_window_manager_ = manager;
        palette_registry_ = registry;
    }
    void setFeedbackSink(Core::UserFeedback::IFeedbackSink* feedback_sink) noexcept {
        feedback_sink_ = feedback_sink;
    }

    Domain::SelectionSettings& getSelectionSettings() { return selection_settings_; }

    [[nodiscard]] bool hasAction(const std::string& action_id) const noexcept {
        return action_registrar_.hasAction(action_id);
    }

    [[nodiscard]] const MenuActionBinding* findAction(const std::string& action_id) const noexcept {
        return action_registrar_.findAction(action_id);
    }

private:
    struct RenderedEntry {
        Domain::MenuItemKind kind = Domain::MenuItemKind::Action;
        std::string label;
        std::string action;
        std::string special;
        std::string hotkey;
        std::string tooltip;
        bool requires_session = false;
        bool implemented = false;
        std::vector<RenderedEntry> children;
    };

    struct RenderedTopMenu {
        std::string name;
        std::string special;
        std::vector<RenderedEntry> items;
    };

    void rebuildDisplayCache();
    RenderedEntry buildRenderedEntry(const Domain::MenuEntry& entry) const;
    void renderEntries(const std::vector<RenderedEntry>& entries, bool has_session);
    void renderFallbackMenu();
    void renderRecentFilesSubmenu(const char* label);
    void renderPaletteSubmenu(const char* label);
    void renderMapCardsSubmenu(const char* label);
    void renderMapCardsMenuItems();
    void renderThemeMenu(const char* label);
    [[nodiscard]] bool hasActiveSession() const noexcept;
    [[nodiscard]] std::string formatActionShortcut(const char* action_id,
                                                   const char* fallback = nullptr) const;

    Services::ViewSettings& view_settings_;
    Domain::SelectionSettings& selection_settings_;
    UI::MapPanel* map_panel_ = nullptr;
    Services::RecentLocationsService* recent_service_ = nullptr;
    Services::AppSettings* app_settings_ = nullptr;
    const Services::HotkeyRegistry* hotkey_registry_ = nullptr;
    UI::PaletteWindowManager* palette_window_manager_ = nullptr;
    const Domain::Palette::PaletteRegistry* palette_registry_ = nullptr;
    Core::UserFeedback::IFeedbackSink* feedback_sink_ = nullptr;
    ThemeType* current_theme_ = nullptr;
    bool registries_busy_ = false;

    Domain::MenuBarDefinition definition_;
    std::vector<RenderedTopMenu> rendered_menus_;

    MenuBarCallbacks callbacks_;
    MenuBarActionRegistrar action_registrar_;
};

} // namespace Presentation
} // namespace MapEditor
