#pragma once

#include "Core/KeyCodes.h"
#include "Domain/HotkeyDefinitions.h"
#include "Services/StoragePaths.h"
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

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
     * Replace bindings with built-in defaults while preserving user_config_path_.
     */
    void resetToDefaults();

    void setUserConfigPath(std::filesystem::path path) {
        user_config_path_ = std::move(path);
    }
    [[nodiscard]] const std::filesystem::path& getUserConfigPath() const noexcept {
        return user_config_path_;
    }

    /**
     * Create registry with default bindings (matching data/hotkeys.toml).
     */
    static HotkeyRegistry createDefaults();

    /**
     * Load registry from user hotkeys.toml or bundled data/hotkeys.toml using
     * the injected StoragePaths, falling back to built-in defaults (saved to
     * user config if missing).
     */
    static HotkeyRegistry loadOrCreateDefaults(const StoragePaths& storage_paths);

    /**
     * Load registry from user_path (preferred) or bundled_path (fallback),
     * falling back to built-in defaults (saved to user_path if non-empty).
     */
    static HotkeyRegistry loadOrCreateDefaults(
        const std::filesystem::path& user_path,
        const std::filesystem::path& bundled_path = {});

    /**
     * Persist this registry's bindings atomically to its configured user_config_path_.
     */
    [[nodiscard]] bool saveToUserConfig() const;

    /**
     * Persist hotkey bindings atomically to the user hotkeys.toml path resolved
     * via the injected StoragePaths.
     */
    [[nodiscard]] static bool saveToUserConfig(
        const Domain::HotkeyBindingMap& bindings,
        const StoragePaths& storage_paths);

    /**
     * Format a binding as display string (e.g., "Ctrl+S").
     */
    static std::string formatShortcut(const Domain::HotkeyBinding& binding);

private:
    Domain::HotkeyBindingMap bindings_;
    std::filesystem::path user_config_path_;
};

} // namespace Services
} // namespace MapEditor
