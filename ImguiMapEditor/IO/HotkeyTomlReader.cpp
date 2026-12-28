#include "IO/HotkeyTomlReader.h"

#include "Core/KeyCodes.h"
#include "IO/AtomicFile.h"
#include "Utils/PathUtf8.h"

#include <cstdint>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

#include <spdlog/spdlog.h>
#include <toml++/toml.hpp>

namespace MapEditor {
namespace IO {

std::optional<Core::KeyCode> HotkeyTomlReader::parseKeyName(std::string_view name) {
    return Core::parseTomlKeyName(name);
}

Core::KeyMod HotkeyTomlReader::parseModifier(std::string_view mod) {
    if (mod == "Ctrl") return Core::KeyMod::Control;
    if (mod == "Shift") return Core::KeyMod::Shift;
    if (mod == "Alt") return Core::KeyMod::Alt;
    if (mod == "Super") return Core::KeyMod::Super;
    return Core::KeyMod::None;
}

bool HotkeyTomlReader::load(const std::filesystem::path& path, Domain::HotkeyBindingMap& bindings) {
    const std::string path_utf8 = Utils::fromUtf8Path(path);
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        spdlog::warn("[HotkeyTomlReader] Could not open {}", path_utf8);
        return false;
    }

    try {
        const toml::table root = toml::parse(file, path_utf8);
        const auto* bindings_tbl = root["bindings"].as_table();
        if (!bindings_tbl) {
            spdlog::warn("[HotkeyTomlReader] No [bindings] table in {}", path_utf8);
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
                    const auto btn_val = (*binding_tbl)["mouse_button"].value_or<int64_t>(0);
                    binding.mouse_button = static_cast<Core::MouseButton>(btn_val);
                    binding.key = Core::KeyCode::None;
                } else {
                    const std::string key_name = (*binding_tbl)["key"].value_or(std::string{});
                    const auto parsed_key = parseKeyName(key_name);
                    if (!parsed_key.has_value()) {
                        spdlog::warn("[HotkeyTomlReader] Unknown key '{}' for action {}",
                                     key_name, binding.action_id);
                        continue;
                    }
                    binding.key = *parsed_key;
                }

                binding.mods = Core::KeyMod::None;
                if (const auto* mods_arr = (*binding_tbl)["mods"].as_array()) {
                    for (const auto& mod_node : *mods_arr) {
                        if (const auto mod = mod_node.value<std::string>()) {
                            binding.mods |= parseModifier(*mod);
                        }
                    }
                }

                temp.emplace(binding.action_id, std::move(binding));
            }
        }

        bindings.swap(temp);
        spdlog::info("[HotkeyTomlReader] Loaded {} hotkeys from {}",
                     bindings.size(), path_utf8);
        return true;
    } catch (const toml::parse_error& e) {
        spdlog::error("[HotkeyTomlReader] TOML parse error in {}: {}",
                      path_utf8, e.description());
        return false;
    } catch (const std::exception& e) {
        spdlog::error("[HotkeyTomlReader] Failed to load {}: {}",
                      path_utf8, e.what());
        return false;
    }
}

bool HotkeyTomlReader::save(const std::filesystem::path& path, const Domain::HotkeyBindingMap& bindings) {
    const std::string path_utf8 = Utils::fromUtf8Path(path);
    toml::table root;
    root.insert("version", "1.0");

    toml::table bindings_tbl;
    for (const auto& [action_id, binding] : bindings) {
        toml::table entry;
        entry.is_inline(true);

        if (binding.is_mouse) {
            entry.insert("is_mouse", true);
            entry.insert("mouse_button", static_cast<int64_t>(binding.mouse_button));
        } else {
            entry.insert("key", Core::toTomlKeyName(binding.key));
        }

        toml::array mods;
        if (Core::hasMod(binding.mods, Core::KeyMod::Control)) mods.push_back("Ctrl");
        if (Core::hasMod(binding.mods, Core::KeyMod::Shift)) mods.push_back("Shift");
        if (Core::hasMod(binding.mods, Core::KeyMod::Alt)) mods.push_back("Alt");
        if (Core::hasMod(binding.mods, Core::KeyMod::Super)) mods.push_back("Super");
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
                      path_utf8, write_result.error);
        return false;
    }

    spdlog::info("[HotkeyTomlReader] Saved {} hotkeys to {}",
                 bindings.size(), path_utf8);
    return true;
}

} // namespace IO
} // namespace MapEditor
