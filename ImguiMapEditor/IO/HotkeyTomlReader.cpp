#define GLFW_INCLUDE_NONE
#include "IO/HotkeyTomlReader.h"

#include "IO/AtomicFile.h"

#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>

#include <GLFW/glfw3.h>
#include <spdlog/spdlog.h>
#include <toml++/toml.hpp>

namespace MapEditor {
namespace IO {

namespace {

std::string keyNameFromGlfw(int32_t key) {
    if (key >= GLFW_KEY_A && key <= GLFW_KEY_Z) {
        return std::string(1, static_cast<char>('A' + (key - GLFW_KEY_A)));
    }
    if (key >= GLFW_KEY_0 && key <= GLFW_KEY_9) {
        return std::string(1, static_cast<char>('0' + (key - GLFW_KEY_0)));
    }

    switch (key) {
        // Special characters
        case GLFW_KEY_SPACE: return "Space";
        case GLFW_KEY_APOSTROPHE: return "'";
        case GLFW_KEY_COMMA: return ",";
        case GLFW_KEY_MINUS: return "-";
        case GLFW_KEY_PERIOD: return ".";
        case GLFW_KEY_SLASH: return "/";
        case GLFW_KEY_SEMICOLON: return ";";
        case GLFW_KEY_EQUAL: return "+";
        case GLFW_KEY_LEFT_BRACKET: return "[";
        case GLFW_KEY_BACKSLASH: return "\\";
        case GLFW_KEY_RIGHT_BRACKET: return "]";
        case GLFW_KEY_GRAVE_ACCENT: return "`";
        // Navigation keys
        case GLFW_KEY_ESCAPE: return "Escape";
        case GLFW_KEY_ENTER: return "Enter";
        case GLFW_KEY_TAB: return "Tab";
        case GLFW_KEY_BACKSPACE: return "Backspace";
        case GLFW_KEY_INSERT: return "Insert";
        case GLFW_KEY_DELETE: return "Delete";
        case GLFW_KEY_RIGHT: return "Right";
        case GLFW_KEY_LEFT: return "Left";
        case GLFW_KEY_DOWN: return "Down";
        case GLFW_KEY_UP: return "Up";
        case GLFW_KEY_PAGE_UP: return "PageUp";
        case GLFW_KEY_PAGE_DOWN: return "PageDown";
        case GLFW_KEY_HOME: return "Home";
        case GLFW_KEY_END: return "End";
        // Lock keys
        case GLFW_KEY_CAPS_LOCK: return "CapsLock";
        case GLFW_KEY_SCROLL_LOCK: return "ScrollLock";
        case GLFW_KEY_NUM_LOCK: return "NumLock";
        case GLFW_KEY_PRINT_SCREEN: return "PrintScreen";
        case GLFW_KEY_PAUSE: return "Pause";
        // Function keys F1-F12
        case GLFW_KEY_F1: return "F1";
        case GLFW_KEY_F2: return "F2";
        case GLFW_KEY_F3: return "F3";
        case GLFW_KEY_F4: return "F4";
        case GLFW_KEY_F5: return "F5";
        case GLFW_KEY_F6: return "F6";
        case GLFW_KEY_F7: return "F7";
        case GLFW_KEY_F8: return "F8";
        case GLFW_KEY_F9: return "F9";
        case GLFW_KEY_F10: return "F10";
        case GLFW_KEY_F11: return "F11";
        case GLFW_KEY_F12: return "F12";
        // Extended function keys F13-F25
        case GLFW_KEY_F13: return "F13";
        case GLFW_KEY_F14: return "F14";
        case GLFW_KEY_F15: return "F15";
        case GLFW_KEY_F16: return "F16";
        case GLFW_KEY_F17: return "F17";
        case GLFW_KEY_F18: return "F18";
        case GLFW_KEY_F19: return "F19";
        case GLFW_KEY_F20: return "F20";
        case GLFW_KEY_F21: return "F21";
        case GLFW_KEY_F22: return "F22";
        case GLFW_KEY_F23: return "F23";
        case GLFW_KEY_F24: return "F24";
        case GLFW_KEY_F25: return "F25";
        // Keypad
        case GLFW_KEY_KP_0: return "KP0";
        case GLFW_KEY_KP_1: return "KP1";
        case GLFW_KEY_KP_2: return "KP2";
        case GLFW_KEY_KP_3: return "KP3";
        case GLFW_KEY_KP_4: return "KP4";
        case GLFW_KEY_KP_5: return "KP5";
        case GLFW_KEY_KP_6: return "KP6";
        case GLFW_KEY_KP_7: return "KP7";
        case GLFW_KEY_KP_8: return "KP8";
        case GLFW_KEY_KP_9: return "KP9";
        case GLFW_KEY_KP_DECIMAL: return "KPDecimal";
        case GLFW_KEY_KP_DIVIDE: return "KPDivide";
        case GLFW_KEY_KP_MULTIPLY: return "KPMultiply";
        case GLFW_KEY_KP_SUBTRACT: return "KPSubtract";
        case GLFW_KEY_KP_ADD: return "KPAdd";
        case GLFW_KEY_KP_ENTER: return "KPEnter";
        case GLFW_KEY_KP_EQUAL: return "KPEqual";
        // Menu
        case GLFW_KEY_MENU: return "Menu";
        default: return "?";
    }
}

} // namespace

int HotkeyTomlReader::parseKeyName(const std::string& name) {
    static const std::unordered_map<std::string, int> key_map = {
        // Navigation keys
        {"Escape", GLFW_KEY_ESCAPE}, {"Enter", GLFW_KEY_ENTER}, {"Tab", GLFW_KEY_TAB},
        {"Backspace", GLFW_KEY_BACKSPACE}, {"Insert", GLFW_KEY_INSERT}, {"Delete", GLFW_KEY_DELETE},
        {"Right", GLFW_KEY_RIGHT}, {"Left", GLFW_KEY_LEFT}, {"Down", GLFW_KEY_DOWN}, {"Up", GLFW_KEY_UP},
        {"PageUp", GLFW_KEY_PAGE_UP}, {"PageDown", GLFW_KEY_PAGE_DOWN},
        {"Home", GLFW_KEY_HOME}, {"End", GLFW_KEY_END},
        {"Space", GLFW_KEY_SPACE},
        // Lock keys
        {"CapsLock", GLFW_KEY_CAPS_LOCK}, {"ScrollLock", GLFW_KEY_SCROLL_LOCK},
        {"NumLock", GLFW_KEY_NUM_LOCK}, {"PrintScreen", GLFW_KEY_PRINT_SCREEN}, {"Pause", GLFW_KEY_PAUSE},
        // Function keys F1-F12
        {"F1", GLFW_KEY_F1}, {"F2", GLFW_KEY_F2}, {"F3", GLFW_KEY_F3}, {"F4", GLFW_KEY_F4},
        {"F5", GLFW_KEY_F5}, {"F6", GLFW_KEY_F6}, {"F7", GLFW_KEY_F7}, {"F8", GLFW_KEY_F8},
        {"F9", GLFW_KEY_F9}, {"F10", GLFW_KEY_F10}, {"F11", GLFW_KEY_F11}, {"F12", GLFW_KEY_F12},
        // Extended function keys F13-F25
        {"F13", GLFW_KEY_F13}, {"F14", GLFW_KEY_F14}, {"F15", GLFW_KEY_F15}, {"F16", GLFW_KEY_F16},
        {"F17", GLFW_KEY_F17}, {"F18", GLFW_KEY_F18}, {"F19", GLFW_KEY_F19}, {"F20", GLFW_KEY_F20},
        {"F21", GLFW_KEY_F21}, {"F22", GLFW_KEY_F22}, {"F23", GLFW_KEY_F23}, {"F24", GLFW_KEY_F24},
        {"F25", GLFW_KEY_F25},
        // Keypad
        {"KP0", GLFW_KEY_KP_0}, {"KP1", GLFW_KEY_KP_1}, {"KP2", GLFW_KEY_KP_2}, {"KP3", GLFW_KEY_KP_3},
        {"KP4", GLFW_KEY_KP_4}, {"KP5", GLFW_KEY_KP_5}, {"KP6", GLFW_KEY_KP_6}, {"KP7", GLFW_KEY_KP_7},
        {"KP8", GLFW_KEY_KP_8}, {"KP9", GLFW_KEY_KP_9},
        {"KPDecimal", GLFW_KEY_KP_DECIMAL}, {"KPDivide", GLFW_KEY_KP_DIVIDE},
        {"KPMultiply", GLFW_KEY_KP_MULTIPLY}, {"KPSubtract", GLFW_KEY_KP_SUBTRACT},
        {"KPAdd", GLFW_KEY_KP_ADD}, {"KPEnter", GLFW_KEY_KP_ENTER}, {"KPEqual", GLFW_KEY_KP_EQUAL},
        // Special character keys
        {"Apostrophe", GLFW_KEY_APOSTROPHE}, {"Comma", GLFW_KEY_COMMA}, {"Period", GLFW_KEY_PERIOD},
        {"Slash", GLFW_KEY_SLASH}, {"Semicolon", GLFW_KEY_SEMICOLON}, {"Backslash", GLFW_KEY_BACKSLASH},
        {"LeftBracket", GLFW_KEY_LEFT_BRACKET}, {"RightBracket", GLFW_KEY_RIGHT_BRACKET},
        {"GraveAccent", GLFW_KEY_GRAVE_ACCENT}, {"Menu", GLFW_KEY_MENU}
    };

    if (name.length() == 1) {
        const char c = name[0];
        if (c >= 'A' && c <= 'Z') return GLFW_KEY_A + (c - 'A');
        if (c >= 'a' && c <= 'z') return GLFW_KEY_A + (c - 'a');
        if (c >= '0' && c <= '9') return GLFW_KEY_0 + (c - '0');
        switch (c) {
            case ' ': return GLFW_KEY_SPACE;
            case '\'': return GLFW_KEY_APOSTROPHE;
            case ',': return GLFW_KEY_COMMA;
            case '-': return GLFW_KEY_MINUS;
            case '.': return GLFW_KEY_PERIOD;
            case '/': return GLFW_KEY_SLASH;
            case ';': return GLFW_KEY_SEMICOLON;
            case '=': case '+': return GLFW_KEY_EQUAL;
            case '[': return GLFW_KEY_LEFT_BRACKET;
            case '\\': return GLFW_KEY_BACKSLASH;
            case ']': return GLFW_KEY_RIGHT_BRACKET;
            case '`': return GLFW_KEY_GRAVE_ACCENT;
            default: break;
        }
    }

    const auto it = key_map.find(name);
    if (it != key_map.end()) {
        return it->second;
    }

    return -1;
}

int HotkeyTomlReader::parseModifier(const std::string& mod) {
    if (mod == "Ctrl") return GLFW_MOD_CONTROL;
    if (mod == "Shift") return GLFW_MOD_SHIFT;
    if (mod == "Alt") return GLFW_MOD_ALT;
    return 0;
}

bool HotkeyTomlReader::load(const std::filesystem::path& path, Domain::HotkeyBindingMap& bindings) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        spdlog::warn("[HotkeyTomlReader] Could not open {}", path.string());
        return false;
    }

    try {
        const toml::table root = toml::parse(file, path.string());
        const auto* bindings_tbl = root["bindings"].as_table();
        if (!bindings_tbl) {
            spdlog::warn("[HotkeyTomlReader] No [bindings] table in {}", path.string());
            return false;
        }

        Domain::HotkeyBindingMap temp;

        for (const auto& [category_key, category_node] : *bindings_tbl) {
            const auto* actions_tbl = category_node.as_table();
            if (!actions_tbl) {
                continue;
            }
            const std::string category(category_key.str());

            for (const auto& [action_key, action_node] : *actions_tbl) {
                const auto* binding_tbl = action_node.as_table();
                if (!binding_tbl) {
                    continue;
                }

                Domain::HotkeyBinding binding;
                binding.action_id = std::string(action_key.str());
                binding.category = category;
                binding.is_mouse = (*binding_tbl)["is_mouse"].value_or(false);

                if (binding.is_mouse) {
                    binding.key = static_cast<int32_t>(
                        (*binding_tbl)["mouse_button"].value_or<int64_t>(0));
                } else {
                    const std::string key_name = (*binding_tbl)["key"].value_or(std::string{});
                    binding.key = parseKeyName(key_name);
                    if (binding.key < 0) {
                        spdlog::warn("[HotkeyTomlReader] Unknown key '{}' for action {}",
                                     key_name, binding.action_id);
                        continue;
                    }
                }

                binding.mods = 0;
                if (const auto* mods_arr = (*binding_tbl)["mods"].as_array()) {
                    for (const auto& mod_node : *mods_arr) {
                        if (const auto mod = mod_node.value<std::string>()) {
                            binding.mods |= parseModifier(*mod);
                        }
                    }
                }

                if (binding.action_id == "BRUSH_RESTORE_LAST") {
                    continue;
                }

                if (binding.action_id == "SHOW_SHADE" &&
                    binding.key == GLFW_KEY_Q && binding.mods == 0) {
                    binding.key = GLFW_KEY_F9;
                }

                temp.emplace(binding.action_id, std::move(binding));
            }
        }

        bindings.swap(temp);
        spdlog::info("[HotkeyTomlReader] Loaded {} hotkeys from {}",
                     bindings.size(), path.string());
        return true;
    } catch (const toml::parse_error& e) {
        spdlog::error("[HotkeyTomlReader] TOML parse error in {}: {}",
                      path.string(), e.description());
        return false;
    } catch (const std::exception& e) {
        spdlog::error("[HotkeyTomlReader] Failed to load {}: {}",
                      path.string(), e.what());
        return false;
    }
}

bool HotkeyTomlReader::save(const std::filesystem::path& path, const Domain::HotkeyBindingMap& bindings) {
    toml::table root;
    root.insert("version", "1.0");

    toml::table bindings_tbl;
    for (const auto& [action_id, binding] : bindings) {
        toml::table entry;
        entry.is_inline(true);

        if (binding.is_mouse) {
            entry.insert("is_mouse", true);
            entry.insert("mouse_button", static_cast<int64_t>(binding.key));
        } else {
            entry.insert("key", keyNameFromGlfw(binding.key));
        }

        toml::array mods;
        if (binding.mods & GLFW_MOD_CONTROL) mods.push_back("Ctrl");
        if (binding.mods & GLFW_MOD_SHIFT) mods.push_back("Shift");
        if (binding.mods & GLFW_MOD_ALT) mods.push_back("Alt");
        if (!mods.empty()) {
            entry.insert("mods", std::move(mods));
        }

        const std::string category = binding.category.empty() ? "general" : binding.category;
        toml::table* cat_tbl = nullptr;
        if (auto* existing = bindings_tbl.get(category)) {
            cat_tbl = existing->as_table();
        }
        if (!cat_tbl) {
            auto [it, inserted] = bindings_tbl.insert_or_assign(category, toml::table{});
            (void)inserted;
            cat_tbl = it->second.as_table();
        }
        if (cat_tbl) {
            cat_tbl->insert_or_assign(action_id, std::move(entry));
        }
    }

    root.insert("bindings", std::move(bindings_tbl));

    std::ostringstream oss;
    constexpr auto flags =
        toml::toml_formatter::default_flags & ~toml::format_flags::allow_literal_strings;
    oss << toml::toml_formatter(root, flags) << '\n';

    const auto write_result = writeFileAtomically(path, oss.str(), /*create_backup=*/false);
    if (!write_result.ok) {
        spdlog::error("[HotkeyTomlReader] Failed to save hotkeys to '{}': {}",
                      path.string(), write_result.error);
        return false;
    }

    spdlog::info("[HotkeyTomlReader] Saved {} hotkeys to {}",
                 bindings.size(), path.string());
    return true;
}

} // namespace IO
} // namespace MapEditor
