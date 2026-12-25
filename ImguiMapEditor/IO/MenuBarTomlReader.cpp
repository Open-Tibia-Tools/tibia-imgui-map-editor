#include "IO/MenuBarTomlReader.h"

#include "Utils/PathUtf8.h"
#include <format>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <spdlog/spdlog.h>
#include <toml++/toml.hpp>

namespace MapEditor::IO {
namespace {

using SubmenuMap = std::unordered_map<std::string, const toml::array*>;

[[nodiscard]] std::string readString(const toml::table& tbl, std::string_view key) {
    return tbl[key].value_or(std::string{});
}

[[nodiscard]] std::vector<Domain::MenuEntry> parseItems(
    const toml::array& arr,
    const SubmenuMap& submenus,
    std::unordered_set<std::string>& visiting,
    std::vector<std::string>& warnings) {
    std::vector<Domain::MenuEntry> entries;
    entries.reserve(arr.size());

    for (size_t i = 0; i < arr.size(); ++i) {
        const auto* item_tbl = arr[i].as_table();
        if (!item_tbl) {
            warnings.push_back(std::format("Menu item at index {} is not a table.", i));
            continue;
        }

        if ((*item_tbl)["separator"].value_or(false)) {
            Domain::MenuEntry sep;
            sep.kind = Domain::MenuItemKind::Separator;
            entries.push_back(std::move(sep));
            continue;
        }

        const std::string submenu_id = readString(*item_tbl, "submenu");
        if (!submenu_id.empty()) {
            const std::string name = readString(*item_tbl, "name");
            if (name.empty()) {
                warnings.push_back(
                    std::format("Submenu reference '{}' is missing 'name'.", submenu_id));
                continue;
            }

            Domain::MenuEntry entry;
            entry.kind = Domain::MenuItemKind::Submenu;
            entry.name = name;
            entry.submenu_id = submenu_id;
            entry.icon = readString(*item_tbl, "icon");
            entry.help = readString(*item_tbl, "help");
            entry.requires_session = (*item_tbl)["requires_session"].value_or(false);

            const auto sub_it = submenus.find(submenu_id);
            if (sub_it == submenus.end() || !sub_it->second) {
                warnings.push_back(std::format("Unknown submenu id '{}'.", submenu_id));
            } else if (visiting.contains(submenu_id)) {
                warnings.push_back(
                    std::format("Cyclic submenu reference '{}'.", submenu_id));
            } else {
                visiting.insert(submenu_id);
                entry.children = parseItems(*sub_it->second, submenus, visiting, warnings);
                visiting.erase(submenu_id);
            }

            entries.push_back(std::move(entry));
            continue;
        }

        const std::string special = readString(*item_tbl, "special");
        if (!special.empty()) {
            Domain::MenuEntry entry;
            entry.kind = Domain::MenuItemKind::Special;
            entry.special = special;
            entry.name = readString(*item_tbl, "name");
            entry.icon = readString(*item_tbl, "icon");
            entry.help = readString(*item_tbl, "help");
            entries.push_back(std::move(entry));
            continue;
        }

        const std::string action = readString(*item_tbl, "action");
        if (!action.empty()) {
            Domain::MenuEntry entry;
            entry.kind = Domain::MenuItemKind::Action;
            entry.action = action;
            entry.name = readString(*item_tbl, "name");
            if (entry.name.empty()) {
                entry.name = action;
                warnings.push_back(
                    std::format("Action '{}' is missing 'name'; using action id.", action));
            }
            entry.hotkey = readString(*item_tbl, "hotkey");
            entry.icon = readString(*item_tbl, "icon");
            entry.help = readString(*item_tbl, "help");
            entries.push_back(std::move(entry));
            continue;
        }

        warnings.push_back(
            std::format("Skipping unrecognized menu entry at index {}.", i));
    }

    return entries;
}

} // namespace

MenuBarLoadResult MenuBarTomlReader::loadFromFile(const std::filesystem::path& path) {
    const std::string path_utf8 = Utils::fromUtf8Path(path);
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        MenuBarLoadResult result;
        result.error = std::format("Could not open menu bar file '{}'.", path_utf8);
        spdlog::error("[MenuBarTomlReader] {}", result.error);
        return result;
    }

    std::ostringstream oss;
    oss << file.rdbuf();
    if (file.bad()) {
        MenuBarLoadResult result;
        result.error = std::format("Failed reading menu bar file '{}'.", path_utf8);
        spdlog::error("[MenuBarTomlReader] {}", result.error);
        return result;
    }

    return loadFromString(oss.str(), path_utf8);
}

MenuBarLoadResult MenuBarTomlReader::loadFromString(std::string_view toml_text,
                                                    std::string_view source_name) {
    MenuBarLoadResult result;

    try {
        const toml::table root = toml::parse(toml_text, source_name);
        result.definition.version = readString(root, "version");

        SubmenuMap submenus;
        if (const auto* submenu_arr = root["submenu"].as_array()) {
            for (size_t i = 0; i < submenu_arr->size(); ++i) {
                const auto* sub_tbl = (*submenu_arr)[i].as_table();
                if (!sub_tbl) {
                    result.warnings.push_back(
                        std::format("[[submenu]] entry {} is not a table.", i));
                    continue;
                }
                const std::string id = readString(*sub_tbl, "id");
                const auto* items = (*sub_tbl)["items"].as_array();
                if (id.empty() || !items) {
                    result.warnings.push_back(
                        std::format("[[submenu]] entry {} is missing 'id' or 'items'.", i));
                    continue;
                }
                if (!submenus.emplace(id, items).second) {
                    result.warnings.push_back(
                        std::format("Duplicate [[submenu]] id '{}'.", id));
                }
            }
        }

        const auto* menu_arr = root["menu"].as_array();
        if (!menu_arr || menu_arr->empty()) {
            result.error = std::format("No [[menu]] entries found in '{}'.", source_name);
            return result;
        }

        std::unordered_set<std::string> visiting;
        for (size_t i = 0; i < menu_arr->size(); ++i) {
            const auto* menu_tbl = (*menu_arr)[i].as_table();
            if (!menu_tbl) {
                result.warnings.push_back(
                    std::format("[[menu]] entry {} is not a table.", i));
                continue;
            }
            const std::string name = readString(*menu_tbl, "name");
            if (name.empty()) {
                result.warnings.push_back(
                    std::format("[[menu]] entry {} is missing 'name'.", i));
                continue;
            }

            Domain::TopLevelMenu top;
            top.name = name;
            top.special = readString(*menu_tbl, "special");
            if (top.special.empty()) {
                if (const auto* items = (*menu_tbl)["items"].as_array()) {
                    top.items = parseItems(*items, submenus, visiting, result.warnings);
                }
            }
            result.definition.menus.push_back(std::move(top));
        }

        if (result.definition.menus.empty()) {
            result.error = std::format("No valid [[menu]] entries found in '{}'.", source_name);
            return result;
        }

        result.success = true;
        return result;
    } catch (const toml::parse_error& e) {
        result.error = std::format("TOML parse error in '{}': {}", source_name, e.description());
        return result;
    } catch (const std::exception& e) {
        result.error = std::format("Failed to parse '{}': {}", source_name, e.what());
        return result;
    }
}

} // namespace MapEditor::IO
