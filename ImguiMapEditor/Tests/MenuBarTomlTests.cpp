#include "Domain/SelectionSettings.h"
#include "IO/MenuBarTomlReader.h"
#include "Presentation/MenuBar.h"
#include "Presentation/MenuBarIcons.h"
#include "Services/ViewSettings.h"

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

    // Verify View menu exposes USE_WALL_HOOK_FALLBACK and INGAME_LIFO_TOP_ORDER_HINT
    // with pure-ASCII labels and descriptive tooltips.
    auto isPureAscii = [](std::string_view text) {
        for (unsigned char ch : text) {
            if (ch > 0x7Fu) return false;
        }
        return true;
    };
    bool view_has_wall_hook_fallback = false;
    bool view_has_lifo_hint = false;
    for (const auto& menu : result.definition.menus) {
        if (menu.name != "View") continue;
        for (const auto& item : menu.items) {
            if (item.action == "USE_WALL_HOOK_FALLBACK") {
                require(item.name == "Use Wall Hook Fallback (imgui)",
                        "Unexpected USE_WALL_HOOK_FALLBACK label: " + item.name);
                require(!item.help.empty() && isPureAscii(item.name) && isPureAscii(item.help),
                        "USE_WALL_HOOK_FALLBACK must have non-empty ASCII tooltip.");
                view_has_wall_hook_fallback = true;
            } else if (item.action == "INGAME_LIFO_TOP_ORDER_HINT") {
                require(item.name == "TFS 10.98 LIFO Top-Order Preview (imgui)",
                        "Unexpected INGAME_LIFO_TOP_ORDER_HINT label: " + item.name);
                require(!item.help.empty() && isPureAscii(item.name) && isPureAscii(item.help),
                        "INGAME_LIFO_TOP_ORDER_HINT must have non-empty ASCII tooltip.");
                view_has_lifo_hint = true;
            }
        }
    }
    require(view_has_wall_hook_fallback,
            "View menu must expose USE_WALL_HOOK_FALLBACK.");
    require(view_has_lifo_hint,
            "View menu must expose INGAME_LIFO_TOP_ORDER_HINT.");

    // Verify MenuBar::registerActions() binds both toggles directly to ViewSettings.
    MapEditor::Services::ViewSettings view_settings;
    MapEditor::Domain::SelectionSettings selection_settings;
    MapEditor::Presentation::MenuBar menu_bar(view_settings, selection_settings,
                                              nullptr, nullptr);
    require(menu_bar.hasAction("USE_WALL_HOOK_FALLBACK"),
            "MenuBar must register USE_WALL_HOOK_FALLBACK action.");
    require(menu_bar.hasAction("INGAME_LIFO_TOP_ORDER_HINT"),
            "MenuBar must register INGAME_LIFO_TOP_ORDER_HINT action.");
    require(view_settings.use_wall_hook_fallback &&
                menu_bar.isActionChecked("USE_WALL_HOOK_FALLBACK"),
            "USE_WALL_HOOK_FALLBACK must default to checked.");
    require(!view_settings.lifo_equal_top_order_hint &&
                !menu_bar.isActionChecked("INGAME_LIFO_TOP_ORDER_HINT"),
            "INGAME_LIFO_TOP_ORDER_HINT must default to unchecked.");

    require(menu_bar.triggerAction("USE_WALL_HOOK_FALLBACK"),
            "triggerAction(USE_WALL_HOOK_FALLBACK) failed.");
    require(!view_settings.use_wall_hook_fallback &&
                !menu_bar.isActionChecked("USE_WALL_HOOK_FALLBACK"),
            "Toggling USE_WALL_HOOK_FALLBACK must flip ViewSettings::use_wall_hook_fallback.");
    require(menu_bar.triggerAction("INGAME_LIFO_TOP_ORDER_HINT"),
            "triggerAction(INGAME_LIFO_TOP_ORDER_HINT) failed.");
    require(view_settings.lifo_equal_top_order_hint &&
                menu_bar.isActionChecked("INGAME_LIFO_TOP_ORDER_HINT"),
            "Toggling INGAME_LIFO_TOP_ORDER_HINT must flip ViewSettings::lifo_equal_top_order_hint.");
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

} // namespace

int main() {
    try {
        testBundledMenuBarToml();
        testCyclicSubmenu();
        testUnknownSubmenuAndErrors();
        std::cout << "MenuBarTomlTests PASSED\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "MenuBarTomlTests FAILED: " << e.what() << '\n';
        return 1;
    }
}
