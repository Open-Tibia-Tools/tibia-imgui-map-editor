#pragma once

#include "Core/KeyCodes.h"
#include "Domain/HotkeyDefinitions.h"
#include <filesystem>
#include <string>
#include <string_view>

namespace MapEditor {
namespace Services {

/**
 * Runtime storage and lookup for hotkey bindings.
 *
 * Separation of concerns:
 * - Domain/HotkeyDefinitions: pure data struct (HotkeyBinding)
 * - This class handles runtime storage and lookup
 * - IO/HotkeyTomlReader handles file loading/saving
 * - Controllers/HotkeyController handles key event processing
 */
class HotkeyRegistry {
public:
    HotkeyRegistry() = default;

    /**
     * Register a hotkey binding.
     */
    void registerBinding(const Domain::HotkeyBinding& binding);

    /**
     * Find binding by action ID.
     * @return nullptr if not found
     */
    const Domain::HotkeyBinding* findByAction(const std::string& action_id) const;

    /**
     * Find binding by key combination.
     * @return nullptr if no binding matches
     */
    const Domain::HotkeyBinding* findByKey(
        Core::KeyCode key,
        Core::KeyMod mods = Core::KeyMod::None) const;

    /**
     * Find action ID of first conflicting keyboard/mouse binding, or empty.
     */
    std::string findConflictAction(const Domain::HotkeyBinding& candidate,
                                   std::string_view exclude_action = "") const;

    /**
     * Get all bindings.
     */
    const Domain::HotkeyBindingMap& getAllBindings() const { return bindings_; }

    /**
     * Clear all bindings.
     */
    void clear() { bindings_.clear(); }

    /**
     * Create registry with default bindings (matching data/hotkeys.toml).
     */
    static HotkeyRegistry createDefaults();

    /**
     * Load registry from user hotkeys.toml or bundled data/hotkeys.toml,
     * falling back to built-in defaults (saved to user config if missing).
     */
    static HotkeyRegistry loadOrCreateDefaults();

    /**
     * Load registry from user_path (preferred) or bundled_path (fallback),
     * falling back to built-in defaults (saved to user_path if non-empty).
     */
    static HotkeyRegistry loadOrCreateDefaults(
        const std::filesystem::path& user_path,
        const std::filesystem::path& bundled_path = {});

    /**
     * Persist hotkey bindings atomically to the user hotkeys.toml path.
     */
    static bool saveToUserConfig(const Domain::HotkeyBindingMap& bindings);

    /**
     * Format a binding as display string (e.g., "Ctrl+S").
     */
    static std::string formatShortcut(const Domain::HotkeyBinding& binding);

private:
    Domain::HotkeyBindingMap bindings_;
};

} // namespace Services
} // namespace MapEditor
