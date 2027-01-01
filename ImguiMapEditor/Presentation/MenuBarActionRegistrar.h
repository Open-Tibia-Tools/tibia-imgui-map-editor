#pragma once

#include "Domain/Search/FindItemFilter.h"
#include "Domain/Search/SearchTypes.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace MapEditor {
namespace Core {
class IEditorSessionView;
class ISessionTabProvider;
} // namespace Core
namespace Domain {
struct SelectionSettings;
} // namespace Domain
namespace Services {
struct AppSettings;
class BrushSettingsService;
struct ViewSettings;
} // namespace Services
namespace UI {
class MapPanel;
} // namespace UI
} // namespace MapEditor

namespace MapEditor::Presentation {

struct MenuActionBinding {
    std::function<void()> execute;
    std::function<bool()> is_enabled;
    std::function<bool()> is_checked;
    std::function<std::string_view()> disabled_reason;
    const char* hotkey_action_id = nullptr;
};

struct MenuBarCallbacks {
    using ActionCallback = std::function<void()>;
    using OpenRecentCallback = std::function<void(const std::filesystem::path&, uint32_t)>;
    using FindItemCallback = std::function<void(Domain::Search::SearchScope,
                                                Domain::Search::FindItemDefaultAction)>;
    using SearchCategoryCallback = std::function<void(Domain::Search::SearchCategory,
                                                      Domain::Search::SearchScope)>;

    ActionCallback on_new_map;
    ActionCallback on_open_map;
    ActionCallback on_open_sec_map;
    ActionCallback on_save_map;
    ActionCallback on_save_as_map;
    ActionCallback on_close_map;
    ActionCallback on_import_map;
    ActionCallback on_import_monsters;
    ActionCallback on_export_minimap;
    ActionCallback on_preferences;
    ActionCallback on_client_config;
    ActionCallback on_switch_client;
    ActionCallback on_quit;
    OpenRecentCallback on_open_recent;
    ActionCallback on_close_all;

    ActionCallback on_edit_towns;
    ActionCallback on_map_properties;
    ActionCallback on_clean_invalid_items;
    ActionCallback on_remove_unreachable_tiles;
    ActionCallback on_clean_invalid_zones;
    ActionCallback on_clear_invalid_houses;
    ActionCallback on_clean_house_items;
    ActionCallback on_borderize_map;
    ActionCallback on_randomize_map;
    ActionCallback on_validate_spawns;
    ActionCallback on_parity_validator;
    ActionCallback on_convert_to_server_id;
    ActionCallback on_convert_to_client_id;

    FindItemCallback on_find_item;
    SearchCategoryCallback on_search_category;
    ActionCallback on_show_search_results;

    ActionCallback on_replace_items;
    ActionCallback on_replace_on_selection;

    ActionCallback on_new_palette;
};

/**
 * Owns and registers all menu bar action bindings partitioned by top-level menu.
 * Reads callbacks and late-injected service pointers dynamically when actions are
 * queried or invoked.
 */
class MenuBarActionRegistrar {
public:
    struct Context {
        Services::ViewSettings& view_settings;
        Domain::SelectionSettings& selection_settings;
        const MenuBarCallbacks& callbacks;
        UI::MapPanel* map_panel = nullptr;
        Core::ISessionTabProvider* tab_manager = nullptr;
    };

    explicit MenuBarActionRegistrar(Context ctx);

    MenuBarActionRegistrar(const MenuBarActionRegistrar&) = delete;
    MenuBarActionRegistrar& operator=(const MenuBarActionRegistrar&) = delete;
    MenuBarActionRegistrar(MenuBarActionRegistrar&&) = delete;
    MenuBarActionRegistrar& operator=(MenuBarActionRegistrar&&) = delete;

    void setAppSettings(Services::AppSettings* app_settings) noexcept {
        app_settings_ = app_settings;
    }

    void setBrushSettingsService(Services::BrushSettingsService* brush_settings) noexcept {
        brush_settings_ = brush_settings;
    }

    [[nodiscard]] bool hasActiveSession() const noexcept;

    [[nodiscard]] bool hasAction(const std::string& action_id) const noexcept {
        return actions_.contains(action_id);
    }

    [[nodiscard]] const MenuActionBinding* findAction(const std::string& action_id) const noexcept {
        const auto it = actions_.find(action_id);
        return it != actions_.end() ? &it->second : nullptr;
    }

    [[nodiscard]] size_t actionCount() const noexcept {
        return actions_.size();
    }

private:
    void registerAll();
    void registerFileActions();
    void registerEditActions();
    void registerEditorActions();
    void registerSearchActions();
    void registerMapActions();
    void registerSelectionActions();
    void registerViewActions();
    void registerShowActions();
    void registerNavigateActions();
    void registerWindowActions();

    [[nodiscard]] Core::IEditorSessionView* activeSession() const noexcept;
    [[nodiscard]] bool hasAnyTabs() const noexcept;
    [[nodiscard]] bool hasSelection() const noexcept;

    [[nodiscard]] std::function<bool()> sessionPredicate() const;
    [[nodiscard]] std::function<bool()> anyTabsPredicate() const;
    [[nodiscard]] std::function<bool()> selectionPredicate() const;
    [[nodiscard]] std::function<std::string_view()> sessionDisabledReason() const;
    [[nodiscard]] std::function<std::string_view()> anyTabsDisabledReason() const;
    [[nodiscard]] std::function<std::string_view()> selectionDisabledReason() const;

    void syncFloorScopeAfterVisibilityChange() noexcept;

    void bindAction(const char* id,
                    std::function<void()> execute,
                    std::function<bool()> is_enabled = {},
                    const char* hotkey_id = nullptr,
                    std::function<std::string_view()> disabled_reason = {});
    void bindCallback(const char* id,
                      const MenuBarCallbacks::ActionCallback& cb,
                      std::function<bool()> is_enabled = {},
                      const char* hotkey_id = nullptr,
                      std::function<std::string_view()> disabled_reason = {});
    void bindToggle(const char* id,
                    bool& flag,
                    const char* hotkey_id = nullptr,
                    std::function<bool()> is_enabled = {},
                    std::function<std::string_view()> disabled_reason = {});
    void bindRadio(const char* id,
                   std::function<void()> execute,
                   std::function<bool()> is_checked,
                   std::function<bool()> is_enabled = {},
                   std::function<std::string_view()> disabled_reason = {});
    void bindCategorySearchActions(
        std::span<const std::pair<const char*, Domain::Search::SearchCategory>> entries,
        Domain::Search::SearchScope scope,
        const std::function<bool()>& is_enabled,
        const std::function<std::string_view()>& disabled_reason = {});

    Services::ViewSettings& view_settings_;
    Domain::SelectionSettings& selection_settings_;
    const MenuBarCallbacks& callbacks_;
    UI::MapPanel* map_panel_ = nullptr;
    Core::ISessionTabProvider* tab_manager_ = nullptr;
    Services::AppSettings* app_settings_ = nullptr;
    Services::BrushSettingsService* brush_settings_ = nullptr;

    std::unordered_map<std::string, MenuActionBinding> actions_;
};

} // namespace MapEditor::Presentation
