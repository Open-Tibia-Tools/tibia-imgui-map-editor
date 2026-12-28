#pragma once

#include "Domain/MenuBarDefinition.h"
#include "Domain/Search/FindItemFilter.h"
#include "Domain/Search/SearchTypes.h"
#include "Domain/SelectionSettings.h"
#include "Services/ViewSettings.h"
#include "UI/Core/Theme.h"

#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>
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
namespace AppLogic {
class MapTabManager;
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
 * Any action without a registered handler automatically renders as a disabled "(redux)" item.
 */
class MenuBar {
public:
    using ActionCallback = std::function<void()>;
    using OpenRecentCallback = std::function<void(const std::filesystem::path&, uint32_t)>;
    using FindItemCallback = std::function<void(Domain::Search::SearchScope,
                                                Domain::Search::FindItemDefaultAction)>;
    using SearchCategoryCallback = std::function<void(Domain::Search::SearchCategory,
                                                      Domain::Search::SearchScope)>;

    MenuBar(Services::ViewSettings& view_settings,
            Domain::SelectionSettings& selection_settings,
            UI::MapPanel* map_panel,
            AppLogic::MapTabManager* tab_manager = nullptr);

    /** Load and activate the single bundled data/menubar.toml layout. */
    bool loadBundledMenuBar();

    /** Install a parsed menu bar definition and rebuild the display cache. */
    void setDefinition(Domain::MenuBarDefinition definition);

    /** Render the complete menu bar inside ImGui::BeginMainMenuBar/EndMainMenuBar. */
    void render();

    // Action callbacks - set by Application orchestrator
    void setNewMapCallback(ActionCallback cb) { on_new_map_ = std::move(cb); }
    void setOpenMapCallback(ActionCallback cb) { on_open_map_ = std::move(cb); }
    void setOpenSecMapCallback(ActionCallback cb) { on_open_sec_map_ = std::move(cb); }
    void setSaveMapCallback(ActionCallback cb) { on_save_map_ = std::move(cb); }
    void setSaveAsMapCallback(ActionCallback cb) { on_save_as_map_ = std::move(cb); }
    void setCloseMapCallback(ActionCallback cb) { on_close_map_ = std::move(cb); }
    void setImportMapCallback(ActionCallback cb) { on_import_map_ = std::move(cb); }
    void setImportMonstersCallback(ActionCallback cb) { on_import_monsters_ = std::move(cb); }
    void setExportMinimapCallback(ActionCallback cb) { on_export_minimap_ = std::move(cb); }
    void setPreferencesCallback(ActionCallback cb) { on_preferences_ = std::move(cb); }
    void setClientConfigurationCallback(ActionCallback cb) { on_client_config_ = std::move(cb); }
    void setSwitchClientCallback(ActionCallback cb) { on_switch_client_ = std::move(cb); }
    void setQuitCallback(ActionCallback cb) { on_quit_ = std::move(cb); }
    void setCloseAllMapsCallback(ActionCallback cb) { on_close_all_ = std::move(cb); }

    // Recent files
    void setOpenRecentCallback(OpenRecentCallback cb) { on_open_recent_ = std::move(cb); }
    void setRecentFilesService(Services::RecentLocationsService* service) { recent_service_ = service; }

    // Map menu callbacks
    void setEditTownsCallback(ActionCallback cb) { on_edit_towns_ = std::move(cb); }
    void setMapPropertiesCallback(ActionCallback cb) { on_map_properties_ = std::move(cb); }
    void setCleanInvalidItemsCallback(ActionCallback cb) { on_clean_invalid_items_ = std::move(cb); }
    void setCleanInvalidZonesCallback(ActionCallback cb) { on_clean_invalid_zones_ = std::move(cb); }
    void setClearInvalidHousesCallback(ActionCallback cb) { on_clear_invalid_houses_ = std::move(cb); }
    void setCleanHouseItemsCallback(ActionCallback cb) { on_clean_house_items_ = std::move(cb); }
    void setBorderizeMapCallback(ActionCallback cb) { on_borderize_map_ = std::move(cb); }
    void setRandomizeMapCallback(ActionCallback cb) { on_randomize_map_ = std::move(cb); }
    void setValidateSpawnsCallback(ActionCallback cb) { on_validate_spawns_ = std::move(cb); }
    void setParityValidatorCallback(ActionCallback cb) { on_parity_validator_ = std::move(cb); }
    void setConvertToServerIdCallback(ActionCallback cb) { on_convert_to_server_id_ = std::move(cb); }
    void setConvertToClientIdCallback(ActionCallback cb) { on_convert_to_client_id_ = std::move(cb); }

    // Search & Navigation callbacks
    void setFindItemCallback(FindItemCallback cb) { on_find_item_ = std::move(cb); }
    void setSearchCategoryCallback(SearchCategoryCallback cb) {
        on_search_category_ = std::move(cb);
    }
    void setShowSearchResultsCallback(ActionCallback cb) {
        on_show_search_results_ = std::move(cb);
    }

    // Replace Tool callbacks
    void setReplaceItemsCallback(ActionCallback cb) {
        on_replace_items_ = std::move(cb);
    }
    void setReplaceOnSelectionCallback(ActionCallback cb) {
        on_replace_on_selection_ = std::move(cb);
    }

    // Window menu callbacks
    void setNewPaletteCallback(ActionCallback cb) { on_new_palette_ = std::move(cb); }

    // Theme persistence & injected dependencies
    void setThemePtr(ThemeType* theme_ptr) { current_theme_ = theme_ptr; }
    void setAppSettings(Services::AppSettings* app_settings) { app_settings_ = app_settings; }
    void setBrushSettingsService(Services::BrushSettingsService* brush_settings) { brush_settings_ = brush_settings; }
    void setHotkeyRegistry(const Services::HotkeyRegistry* hotkey_registry) { hotkey_registry_ = hotkey_registry; }
    void setPaletteDependencies(UI::PaletteWindowManager* manager,
                                const Domain::Palette::PaletteRegistry* registry) {
        palette_window_manager_ = manager;
        palette_registry_ = registry;
    }

    Domain::SelectionSettings& getSelectionSettings() { return selection_settings_; }

    [[nodiscard]] bool hasAction(const std::string& action_id) const noexcept {
        return actions_.contains(action_id);
    }
    [[nodiscard]] bool isActionChecked(const std::string& action_id) const;
    bool triggerAction(const std::string& action_id);

private:
    struct MenuActionBinding {
        std::function<void()> execute;
        std::function<bool()> is_enabled;
        std::function<bool()> is_checked;
        const char* hotkey_action_id = nullptr;
    };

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

    // Implemented in MenuBarActions.cpp
    void registerActions();

    // Implemented in MenuBar.cpp
    void rebuildDisplayCache();
    RenderedEntry buildRenderedEntry(const Domain::MenuEntry& entry) const;
    void renderEntries(const std::vector<RenderedEntry>& entries, bool has_session);
    void renderFallbackMenu();
    void renderRecentFilesSubmenu(const char* label);
    void renderPaletteSubmenu(const char* label);
    void renderThemeMenu(const char* label);
    static void renderReduxStub(const char* label, const char* shortcut, const char* help);
    static void setMenuTooltip(const char* text);
    [[nodiscard]] bool hasActiveSession() const noexcept;
    [[nodiscard]] std::string formatActionShortcut(const char* action_id,
                                                   const char* fallback = nullptr) const;

    Services::ViewSettings& view_settings_;
    Domain::SelectionSettings& selection_settings_;
    UI::MapPanel* map_panel_;
    AppLogic::MapTabManager* tab_manager_;
    Services::RecentLocationsService* recent_service_ = nullptr;
    Services::AppSettings* app_settings_ = nullptr;
    Services::BrushSettingsService* brush_settings_ = nullptr;
    const Services::HotkeyRegistry* hotkey_registry_ = nullptr;
    UI::PaletteWindowManager* palette_window_manager_ = nullptr;
    const Domain::Palette::PaletteRegistry* palette_registry_ = nullptr;

    Domain::MenuBarDefinition definition_;
    std::vector<RenderedTopMenu> rendered_menus_;
    std::unordered_map<std::string, MenuActionBinding> actions_;

    ActionCallback on_new_map_;
    ActionCallback on_open_map_;
    ActionCallback on_open_sec_map_;
    ActionCallback on_save_map_;
    ActionCallback on_save_as_map_;
    ActionCallback on_close_map_;
    ActionCallback on_import_map_;
    ActionCallback on_import_monsters_;
    ActionCallback on_export_minimap_;
    ActionCallback on_preferences_;
    ActionCallback on_client_config_;
    ActionCallback on_switch_client_;
    ActionCallback on_quit_;
    OpenRecentCallback on_open_recent_;
    ActionCallback on_close_all_;

    ActionCallback on_edit_towns_;
    ActionCallback on_map_properties_;
    ActionCallback on_clean_invalid_items_;
    ActionCallback on_clean_invalid_zones_;
    ActionCallback on_clear_invalid_houses_;
    ActionCallback on_clean_house_items_;
    ActionCallback on_borderize_map_;
    ActionCallback on_randomize_map_;
    ActionCallback on_validate_spawns_;
    ActionCallback on_parity_validator_;
    ActionCallback on_convert_to_server_id_;
    ActionCallback on_convert_to_client_id_;

    FindItemCallback on_find_item_;
    SearchCategoryCallback on_search_category_;
    ActionCallback on_show_search_results_;

    ActionCallback on_replace_items_;
    ActionCallback on_replace_on_selection_;

    ActionCallback on_new_palette_;

    ThemeType* current_theme_ = nullptr;
};

} // namespace Presentation
} // namespace MapEditor
