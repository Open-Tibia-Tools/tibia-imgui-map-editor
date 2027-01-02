#include "Core/FloorVisibilityMode.h"
#include "Core/UiAnimationMode.h"
#include "Domain/HotkeyActionIds.h"
#include "Domain/SelectionMode.h"
#include "Domain/SelectionSettings.h"
#include "IO/MenuBarTomlReader.h"
#include "Presentation/MenuBar.h"
#include "Presentation/MenuBarActionRegistrar.h"
#include "Presentation/MenuBarIcons.h"
#include "Services/AppSettings.h"
#include "Services/BrushSettingsService.h"
#include "Services/ViewSettings.h"
#include "Tests/TestEntry.h"

#include <array>
#include <filesystem>
#include <format>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace {

void require(bool condition, std::string_view message) {
    if (!condition) {
        throw std::runtime_error(std::string(message));
    }
}

void collectEntries(const std::vector<MapEditor::Domain::MenuEntry>& entries,
                    std::unordered_set<std::string>& actions,
                    std::unordered_set<std::string>& specials) {
    for (const auto& entry : entries) {
        if (!entry.icon.empty()) {
            const auto glyph = MapEditor::Presentation::resolveMenuBarIcon(entry.icon);
            require(!glyph.empty(),
                    std::format("Unresolved icon '{}' in menu entry '{}'.",
                                entry.icon, entry.name));
        }

        if (entry.kind == MapEditor::Domain::MenuItemKind::Action) {
            require(!entry.action.empty(), "Action entry has empty action id.");
            actions.insert(entry.action);
        } else if (entry.kind == MapEditor::Domain::MenuItemKind::Special) {
            require(!entry.special.empty(), "Special entry has empty special id.");
            specials.insert(entry.special);
        } else if (entry.kind == MapEditor::Domain::MenuItemKind::Submenu) {
            require(!entry.children.empty(),
                    std::format("Submenu '{}' ('{}') resolved with zero children.",
                                entry.name, entry.submenu_id));
            collectEntries(entry.children, actions, specials);
        }
    }
}

void testBundledMenuBarToml() {
    const std::filesystem::path toml_path =
        std::filesystem::path(MENUBAR_TESTS_SOURCE_DIR) / ".." / "data" / "menubar.toml";
    const auto result = MapEditor::IO::MenuBarTomlReader::loadFromFile(toml_path);
    require(result.success, std::format("Failed to load bundled menubar.toml: {}", result.error));
    require(result.error.empty(), "Expected empty error string on success.");
    require(result.warnings.empty(),
            std::format("Unexpected warnings in bundled menubar.toml (first: {}).",
                        result.warnings.empty() ? "" : result.warnings.front()));

    const std::array<std::string_view, 12> expected_menus = {
        "File", "Edit", "Editor", "Search", "Map", "Selection",
        "View", "Show", "Navigate", "Window", "About", "Theme (imgui)"
    };
    require(result.definition.menus.size() == expected_menus.size(),
            "Top-level menu count mismatch.");
    for (size_t i = 0; i < expected_menus.size(); ++i) {
        require(result.definition.menus[i].name == expected_menus[i],
                std::format("Top-level menu {} mismatch: expected '{}', got '{}'.",
                            i, expected_menus[i], result.definition.menus[i].name));
    }

    std::unordered_set<std::string> actions;
    std::unordered_set<std::string> specials;
    for (const auto& menu : result.definition.menus) {
        if (!menu.special.empty()) {
            specials.insert(menu.special);
        }
        collectEntries(menu.items, actions, specials);
    }

    require(specials.contains("RECENT_FILES"), "Missing special RECENT_FILES.");
    require(specials.contains("PALETTE"), "Missing special PALETTE.");
    require(specials.contains("MAP_CARDS"), "Missing special MAP_CARDS.");
    require(specials.contains("THEME"), "Missing special THEME.");

    constexpr std::string_view kReduxActions[] = {
        "ABOUT", "ALWAYS_SHOW_ZONES", "AUTOMAGIC", "BORDERIZE_MAP", "BORDERIZE_SELECTION",
        "CLEAR_INVALID_HOUSES", "CLEAR_MODIFIED_STATE", "CLIENT_CONFIG", "CLOSE", "COPY", "CUT",
        "EDIT_TOWNS", "EXIT", "EXPORT_MINIMAP", "EXT_HOUSE_SHADER", "EXT_PATHING_SHADER",
        "EXTENSIONS", "FIND_ITEM",
        "FLOOR_0", "FLOOR_1", "FLOOR_2", "FLOOR_3", "FLOOR_4", "FLOOR_5", "FLOOR_6", "FLOOR_7",
        "FLOOR_8", "FLOOR_9", "FLOOR_10", "FLOOR_11", "FLOOR_12", "FLOOR_13", "FLOOR_14", "FLOOR_15",
        "GENERATE_MAP", "GHOST_HIGHER_FLOORS", "GHOST_ITEMS", "GOTO_POSITION",
        "GOTO_PREVIOUS_POSITION", "GOTO_WEBSITE", "HIGHLIGHT_ITEMS", "HIGHLIGHT_LOCKED_DOORS",
        "IMPORT_MAP", "IMPORT_MONSTERS", "JUMP_TO_BRUSH", "JUMP_TO_ITEM_BRUSH",
        "MAP_CLEAN_INVALID_ZONES", "MAP_CLEANUP", "MAP_PROPERTIES", "MAP_REMOVE_ITEMS",
        "MAP_REMOVE_UNREACHABLE_TILES", "MAP_STATISTICS", "MAP_VALIDATE_SPAWNS",
        "MISSING_ITEMS_REPORT", "NEW", "NEW_PALETTE", "NEW_VIEW", "OPEN", "PASTE", "PREFERENCES",
        "RANDOMIZE_MAP", "RANDOMIZE_SELECTION", "REDO", "RELOAD_DATA", "REMOVE_ON_SELECTION_ITEM",
        "REPLACE_ITEMS", "REPLACE_ON_SELECTION_ITEMS", "SAVE", "SAVE_AS", "SAVE_AS_GZIP",
        "SEARCH_ON_MAP_ACTION", "SEARCH_ON_MAP_CONTAINER", "SEARCH_ON_MAP_CREATURE",
        "SEARCH_ON_MAP_EVERYTHING", "SEARCH_ON_MAP_MISSING_GROUND", "SEARCH_ON_MAP_PICKUPABLE",
        "SEARCH_ON_MAP_TELEPORT", "SEARCH_ON_MAP_UNIQUE", "SEARCH_ON_MAP_WRITEABLE",
        "SEARCH_ON_SELECTION_ACTION", "SEARCH_ON_SELECTION_CONTAINER",
        "SEARCH_ON_SELECTION_CREATURE", "SEARCH_ON_SELECTION_EVERYTHING",
        "SEARCH_ON_SELECTION_ITEM", "SEARCH_ON_SELECTION_MISSING_GROUND",
        "SEARCH_ON_SELECTION_PICKUPABLE",
        "SEARCH_ON_SELECTION_TELEPORT", "SEARCH_ON_SELECTION_UNIQUE",
        "SEARCH_ON_SELECTION_WRITEABLE", "SELECT_MAGIC_WAND_NEIGHBOUR",
        "SELECT_MAGIC_WAND_VIEWPORT", "SELECT_METHOD_PIXEL_PERFECT", "SELECT_METHOD_STANDARD",
        "SELECT_MODE_COMPENSATE", "SELECT_MODE_CURRENT", "SELECT_MODE_LOWER",
        "SELECT_MODE_VISIBLE", "SHOW_ALL_FLOORS", "SHOW_ALL_FLOORS_ALL",
        "SHOW_ALL_FLOORS_CLIENT", "SHOW_AS_MINIMAP", "SHOW_CREATURE_ANIMATION",
        "SHOW_CREATURE_NAMES", "SHOW_CREATURE_TIMERS", "SHOW_CREATURES", "SHOW_GRID",
        "SHOW_HOUSES", "SHOW_INGAME_BOX", "SHOW_INVALID_TILES", "SHOW_INVALID_ZONES",
        "SHOW_LIGHT_STR", "SHOW_LIGHTS", "SHOW_MISSING_GROUND", "SHOW_ONLY_COLORS",
        "SHOW_ONLY_MODIFIED", "SHOW_PATHING", "SHOW_PREVIEW", "SHOW_SHADE", "SHOW_SPAWNS",
        "SHOW_SPECIAL", "SHOW_TECHNICAL_ITEMS", "SHOW_TOOLTIPS", "SHOW_TOWNS", "SHOW_WALL_HOOKS",
        "SHOW_WAYPOINTS", "SHOW_ZONES", "TAKE_SCREENSHOT", "TOGGLE_FULLSCREEN",
        "UI_TILE_ANIMATION_ALWAYS", "UI_TILE_ANIMATION_OFF", "UI_TILE_ANIMATION_ON_HOVER",
        "UNDO", "VIEW_TOOLBARS_BRUSHES", "VIEW_TOOLBARS_LIGHT", "VIEW_TOOLBARS_POSITION",
        "VIEW_TOOLBARS_SIZES", "VIEW_TOOLBARS_STANDARD", "WIN_BRUSH_ITEMS", "WIN_INGAME_PREVIEW",
        "WIN_MINIMAP", "WIN_SEARCH_RESULTS", "WIN_TILE_PROPERTIES", "WIN_TOOL_OPTIONS",
        "ZOOM_IN", "ZOOM_NORMAL", "ZOOM_OUT",
    };

    for (const auto id : kReduxActions) {
        require(actions.contains(std::string(id)),
                std::format("Missing Redux action '{}' in data/menubar.toml.", id));
    }

    // Verify Replace Items... is exposed under both Edit and Search (right after FIND_ITEM).
    bool edit_has_replace = false;
    bool search_has_replace_after_find = false;
    for (const auto& menu : result.definition.menus) {
        if (menu.name == "Edit") {
            for (const auto& item : menu.items) {
                if (item.action == "REPLACE_ITEMS") {
                    edit_has_replace = true;
                }
            }
        } else if (menu.name == "Search") {
            for (size_t i = 0; i + 1u < menu.items.size(); ++i) {
                if (menu.items[i].action == "FIND_ITEM" &&
                    menu.items[i + 1u].action == "REPLACE_ITEMS") {
                    search_has_replace_after_find = true;
                }
            }
        }
    }
    require(edit_has_replace, "Edit menu must retain REPLACE_ITEMS.");
    require(search_has_replace_after_find,
            "Search menu must expose REPLACE_ITEMS right under FIND_ITEM.");
    require(actions.contains("MAP_PARITY_VALIDATOR"),
            "Map menu must expose MAP_PARITY_VALIDATOR.");
    require(!actions.contains("SHOW_PARITY_WARNINGS"),
            "Show menu must NOT expose removed SHOW_PARITY_WARNINGS.");

    bool map_has_diagnostics_label = false;
    for (const auto& menu : result.definition.menus) {
        if (menu.name != "Map") continue;
        for (const auto& item : menu.items) {
            if (item.action == "MAP_PARITY_VALIDATOR") {
                require(item.name == "Map Diagnostics...",
                        "MAP_PARITY_VALIDATOR must be labeled 'Map Diagnostics...', got: " + item.name);
                map_has_diagnostics_label = true;
            }
        }
    }
    require(map_has_diagnostics_label,
            "Map menu must expose MAP_PARITY_VALIDATOR as 'Map Diagnostics...'.");

    bool view_has_map_cards_after_tooltips = false;
    for (const auto& menu : result.definition.menus) {
        if (menu.name != "View") continue;
        for (size_t i = 0; i + 1u < menu.items.size(); ++i) {
            if (menu.items[i].action == "SHOW_TOOLTIPS" &&
                menu.items[i + 1u].kind == MapEditor::Domain::MenuItemKind::Special &&
                menu.items[i + 1u].special == "MAP_CARDS") {
                view_has_map_cards_after_tooltips = true;
            }
        }
    }
    require(view_has_map_cards_after_tooltips,
            "View menu must expose special MAP_CARDS right after SHOW_TOOLTIPS.");
}

void testCyclicSubmenu() {
    constexpr std::string_view kCyclic = R"(
version = "1.0"
[[menu]]
name = "Root"
items = [
  { submenu = "a", name = "A" },
]
[[submenu]]
id = "a"
items = [
  { submenu = "b", name = "B" },
]
[[submenu]]
id = "b"
items = [
  { submenu = "a", name = "BackToA" },
]
)";
    const auto res = MapEditor::IO::MenuBarTomlReader::loadFromString(kCyclic, "cyclic.toml");
    require(res.success, "Cyclic TOML should still succeed with warning.");
    bool saw_cycle = false;
    for (const auto& w : res.warnings) {
        if (w.find("Cyclic submenu") != std::string::npos) {
            saw_cycle = true;
        }
    }
    require(saw_cycle, "Expected cyclic submenu warning.");
}

void testUnknownSubmenuAndErrors() {
    constexpr std::string_view kMissingSub = R"(
[[menu]]
name = "Root"
items = [
  { submenu = "does.not.exist", name = "Ghost" },
]
)";
    const auto missing = MapEditor::IO::MenuBarTomlReader::loadFromString(kMissingSub, "missing.toml");
    require(missing.success, "Unknown submenu should emit warning without failing.");
    bool saw_unknown = false;
    for (const auto& w : missing.warnings) {
        if (w.find("Unknown submenu") != std::string::npos) {
            saw_unknown = true;
        }
    }
    require(saw_unknown, "Expected unknown submenu warning.");

    const auto bad_syntax = MapEditor::IO::MenuBarTomlReader::loadFromString("[[menu]\nname = ", "bad.toml");
    require(!bad_syntax.success && !bad_syntax.error.empty(), "Malformed TOML must fail.");

    const auto no_menus = MapEditor::IO::MenuBarTomlReader::loadFromString("version = \"1.0\"\n", "empty.toml");
    require(!no_menus.success && !no_menus.error.empty(), "TOML without [[menu]] must fail.");
}

void testActionRegistrarBindings() {
    using namespace MapEditor;
    using namespace MapEditor::Presentation;
    using namespace MapEditor::Domain::Search;

    Services::ViewSettings view_settings;
    Domain::SelectionSettings selection_settings;
    MenuBarCallbacks callbacks;

    MenuBarActionRegistrar registrar(MenuBarActionRegistrar::Context{
        .view_settings = view_settings,
        .selection_settings = selection_settings,
        .callbacks = callbacks,
    });

    require(registrar.actionCount() == 132u,
            std::format("Expected 132 registered menu actions, got {}.", registrar.actionCount()));
    require(!registrar.hasActiveSession(), "Expected no active session without tab manager.");

    constexpr std::array<std::string_view, 20> kSampleActions = {
        "NEW", "OPEN", "SWITCH_CLIENT", "UNDO", "REDO", "AUTOMAGIC",
        "ZOOM_IN", "FIND_ITEM", "SEARCH_ON_MAP_EVERYTHING", "EDIT_TOWNS",
        "MAP_PARITY_VALIDATOR", "SEARCH_ON_SELECTION_EVERYTHING", "BORDER_IS_GROUND",
        "SHOW_ALL_FLOORS", "SHOW_ALL_FLOORS_CLIENT", "UI_TILE_ANIMATION_ALWAYS",
        "SHOW_ZONES", "JUMP_TO_ITEM_BRUSH", "FLOOR_0", "WIN_MINIMAP",
    };
    for (const auto id : kSampleActions) {
        require(registrar.hasAction(std::string(id)),
                std::format("Missing registered action '{}'.", id));
    }

    // Late callback binding must be observed dynamically.
    int new_calls = 0;
    int close_all_calls = 0;
    int switch_calls = 0;
    callbacks.on_new_map = [&]() { ++new_calls; };
    callbacks.on_close_all = [&]() { ++close_all_calls; };

    const auto* new_binding = registrar.findAction("NEW");
    require(new_binding != nullptr && new_binding->execute, "NEW action missing execute handler.");
    require(new_binding->hotkey_action_id != nullptr &&
                std::string_view(new_binding->hotkey_action_id) == Domain::Actions::NEW_MAP,
            "NEW action hotkey id mismatch.");
    new_binding->execute();
    require(new_calls == 1, "NEW callback did not fire.");

    // SWITCH_CLIENT falls back to on_close_all until on_switch_client is set.
    const auto* switch_binding = registrar.findAction("SWITCH_CLIENT");
    require(switch_binding != nullptr, "SWITCH_CLIENT action missing.");
    switch_binding->execute();
    require(close_all_calls == 1 && switch_calls == 0,
            "SWITCH_CLIENT fallback to on_close_all failed.");
    callbacks.on_switch_client = [&]() { ++switch_calls; };
    switch_binding->execute();
    require(close_all_calls == 1 && switch_calls == 1,
            "SWITCH_CLIENT primary callback did not override fallback.");

    // Search callback preserves scope and category arguments.
    SearchCategory captured_cat = SearchCategory::UniqueId;
    SearchScope captured_scope = SearchScope::Selection;
    callbacks.on_search_category = [&](SearchCategory cat, SearchScope scope) {
        captured_cat = cat;
        captured_scope = scope;
    };
    const auto* search_missing = registrar.findAction("SEARCH_ON_MAP_MISSING_GROUND");
    require(search_missing != nullptr && search_missing->is_enabled && !search_missing->is_enabled(),
            "Map search action must require an active session.");
    search_missing->execute();
    require(captured_cat == SearchCategory::MissingGround && captured_scope == SearchScope::Map,
            "SEARCH_ON_MAP_MISSING_GROUND forwarded wrong category/scope.");

    // View toggle and floor visibility sync.
    view_settings.show_all_floors = true;
    selection_settings.floor_scope = Domain::SelectionFloorScope::VisibleFloors;
    const auto* show_all = registrar.findAction("SHOW_ALL_FLOORS");
    require(show_all != nullptr && show_all->is_checked && show_all->is_checked(),
            "SHOW_ALL_FLOORS initial checked state mismatch.");
    show_all->execute();
    require(!view_settings.show_all_floors &&
                selection_settings.floor_scope == Domain::SelectionFloorScope::CurrentFloor,
            "Disabling SHOW_ALL_FLOORS must reset selection floor scope to CurrentFloor.");

    const auto* show_all_visible = registrar.findAction("SHOW_ALL_FLOORS_ALL");
    require(show_all_visible != nullptr && !show_all_visible->is_checked(),
            "SHOW_ALL_FLOORS_ALL should be unchecked while show_all_floors is false.");
    show_all_visible->execute();
    require(view_settings.show_all_floors &&
                view_settings.floor_visibility_mode == Core::FloorVisibilityMode::AllVisible &&
                show_all_visible->is_checked(),
            "SHOW_ALL_FLOORS_ALL should enable AllVisible mode.");

    // Late-injected AppSettings and BrushSettingsService must activate dependent bindings.
    const auto* anim_always = registrar.findAction("UI_TILE_ANIMATION_ALWAYS");
    require(anim_always != nullptr && !anim_always->is_enabled(),
            "UI_TILE_ANIMATION_ALWAYS should be disabled without AppSettings.");
    Services::AppSettings app_settings;
    registrar.setAppSettings(&app_settings);
    require(anim_always->is_enabled(), "UI_TILE_ANIMATION_ALWAYS should enable with AppSettings.");
    anim_always->execute();
    require(app_settings.uiAnimationMode == UiAnimationMode::Always && anim_always->is_checked(),
            "UI_TILE_ANIMATION_ALWAYS did not update AppSettings.");

    const auto* automagic = registrar.findAction("AUTOMAGIC");
    require(automagic != nullptr && !automagic->is_enabled(),
            "AUTOMAGIC should be disabled without BrushSettingsService.");
    Services::BrushSettingsService brush_settings;
    const bool initial_ab = brush_settings.getAutoBorder();
    registrar.setBrushSettingsService(&brush_settings);
    require(automagic->is_enabled() && automagic->is_checked() == initial_ab,
            "AUTOMAGIC should reflect BrushSettingsService state.");
    automagic->execute();
    require(brush_settings.getAutoBorder() == !initial_ab,
            "AUTOMAGIC did not toggle auto-border.");

    // Floor navigation actions FLOOR_0..FLOOR_15.
    for (int floor = 0; floor < 16; ++floor) {
        const std::string id = std::format("FLOOR_{}", floor);
        require(registrar.hasAction(id), std::format("Missing floor action '{}'.", id));
    }
    const auto* floor_12 = registrar.findAction("FLOOR_12");
    require(floor_12 != nullptr, "FLOOR_12 missing.");
    floor_12->execute();
    require(view_settings.current_floor == 12 && floor_12->is_checked(),
            "FLOOR_12 did not update current_floor.");

    // MenuBar facade delegates hasAction to MenuBarActionRegistrar.
    MenuBar menu_bar(view_settings, selection_settings, nullptr, nullptr);
    require(menu_bar.hasAction("NEW") && menu_bar.hasAction("FLOOR_15") &&
                !menu_bar.hasAction("NONEXISTENT_ACTION"),
            "MenuBar::hasAction delegation failed.");
}

} // namespace

TME_TEST_MAIN(MenuBarTomlTests) {
    try {
        testBundledMenuBarToml();
        testCyclicSubmenu();
        testUnknownSubmenuAndErrors();
        testActionRegistrarBindings();
        std::cout << "MenuBarTomlTests PASSED\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "MenuBarTomlTests FAILED: " << e.what() << '\n';
        return 1;
    }
}
