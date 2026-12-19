#pragma once

#include "Domain/HotkeyDefinitions.h"

#include <filesystem>
#include <string>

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
     * Convert key name string to GLFW key code.
     * @param name Key name like "A", "Space", "PageUp", "F1"
     * @return GLFW key code, or -1 if unknown
     */
    static int parseKeyName(const std::string& name);

    /**
     * Convert modifier name to GLFW modifier bit.
     */
    static int parseModifier(const std::string& mod);
};

} // namespace IO
} // namespace MapEditor
