#pragma once

#include "Core/KeyCodes.h"
#include "Domain/HotkeyDefinitions.h"

#include <filesystem>
#include <optional>
#include <string_view>

namespace MapEditor {
namespace IO {

/**
 * Reads and writes hotkey configuration from/to TOML files.
 * Operates on pure data (Domain::HotkeyBindingMap), not on Services.
 */
class HotkeyTomlReader {
public:
    /**
     * Load hotkey bindings from a TOML file into the binding map.
     * @return true on success, false on error (bindings unchanged on error)
     */
    static bool load(const std::filesystem::path& path, Domain::HotkeyBindingMap& bindings);

    /**
     * Save hotkey bindings from the binding map to a TOML file atomically.
     * @return true on success
     */
    static bool save(const std::filesystem::path& path, const Domain::HotkeyBindingMap& bindings);

    /**
     * Convert key name string to Core::KeyCode.
     * @param name Key name like "A", "Space", "PageUp", "F1"
     * @return Core::KeyCode, or std::nullopt if unknown
     */
    static std::optional<Core::KeyCode> parseKeyName(std::string_view name);

    /**
     * Convert modifier name to Core::KeyMod bit.
     */
    static Core::KeyMod parseModifier(std::string_view mod);
};

} // namespace IO
} // namespace MapEditor
