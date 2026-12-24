#include "HotkeyRegistry.h"
#include "Domain/HotkeyActionIds.h"
#include "IO/HotkeyTomlReader.h"
#include "Services/StoragePaths.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <spdlog/spdlog.h>
#include <sstream>
#include <filesystem>
#include <system_error>
#include <bit>

namespace MapEditor {
namespace Services {

void HotkeyRegistry::registerBinding(const Domain::HotkeyBinding& binding) {
    bindings_[binding.action_id] = binding;
}

const Domain::HotkeyBinding* HotkeyRegistry::findByAction(const std::string& action_id) const {
    auto it = bindings_.find(action_id);
    return it != bindings_.end() ? &it->second : nullptr;
}

const Domain::HotkeyBinding* HotkeyRegistry::findByKey(int32_t key, int32_t mods) const {
    const Domain::HotkeyBinding* bestMatch = nullptr;
    int maxModCount = -1;

    for (const auto& [id, binding] : bindings_) {
        // Check if this binding could match: same key and all required mods are pressed
        if (binding.key == key && (mods & binding.mods) == binding.mods) {
            // Select the most specific match (highest modifier count)
            int modCount = std::popcount(static_cast<unsigned int>(binding.mods));
            if (modCount > maxModCount ||
                (modCount == maxModCount && bestMatch &&
                 binding.action_id < bestMatch->action_id)) {
                bestMatch = &binding;
                maxModCount = modCount;
            }
        }
    }
    return bestMatch;
}

bool HotkeyRegistry::hasConflict(int32_t key, int32_t mods, const std::string& exclude_action) const {
    for (const auto& [id, binding] : bindings_) {
        if (id != exclude_action && binding.key == key && binding.mods == mods) {
            return true;
        }
    }
    return false;
}

std::vector<const Domain::HotkeyBinding*> HotkeyRegistry::getBindingsByCategory(const std::string& category) const {
    std::vector<const Domain::HotkeyBinding*> result;
    for (const auto& [id, binding] : bindings_) {
        if (binding.category == category) {
            result.push_back(&binding);
        }
    }
    return result;
}

std::string HotkeyRegistry::formatShortcut(const Domain::HotkeyBinding& binding) {
    std::ostringstream oss;
    
    if (binding.mods & GLFW_MOD_CONTROL) oss << "Ctrl+";
    if (binding.mods & GLFW_MOD_SHIFT) oss << "Shift+";
    if (binding.mods & GLFW_MOD_ALT) oss << "Alt+";
    
    // Convert GLFW key to string
    if (binding.key >= GLFW_KEY_A && binding.key <= GLFW_KEY_Z) {
        oss << static_cast<char>('A' + (binding.key - GLFW_KEY_A));
    } else if (binding.key >= GLFW_KEY_0 && binding.key <= GLFW_KEY_9) {
        oss << static_cast<char>('0' + (binding.key - GLFW_KEY_0));
    } else if (binding.key >= GLFW_KEY_KP_0 && binding.key <= GLFW_KEY_KP_9) {
        oss << "Num" << static_cast<char>('0' + (binding.key - GLFW_KEY_KP_0));
    } else if (binding.key >= GLFW_KEY_F1 && binding.key <= GLFW_KEY_F12) {
        oss << 'F' << (binding.key - GLFW_KEY_F1 + 1);
    } else {
        switch (binding.key) {
            case GLFW_KEY_EQUAL: oss << "+"; break;
            case GLFW_KEY_MINUS: oss << "-"; break;
            case GLFW_KEY_LEFT_BRACKET: oss << "["; break;
            case GLFW_KEY_RIGHT_BRACKET: oss << "]"; break;
            case GLFW_KEY_SPACE: oss << "Space"; break;
            case GLFW_KEY_PAGE_UP: oss << "PgUp"; break;
            case GLFW_KEY_PAGE_DOWN: oss << "PgDn"; break;
            case GLFW_KEY_DELETE: oss << "Del"; break;
            case GLFW_KEY_ESCAPE: oss << "Esc"; break;
            default: oss << "?"; break;
        }
    }
    
    return oss.str();
}

namespace {

void stripRetiredBindings(Domain::HotkeyBindingMap &bindings) {
    bindings.erase("BRUSH_REFRESH_CURRENT");
    bindings.erase("BRUSH_RESTORE_LAST");
}

void mergeMissingBindings(HotkeyRegistry &registry,
                          const HotkeyRegistry &defaults) {
    for (const auto &[action_id, binding] : defaults.getAllBindings()) {
        if (!registry.findByAction(action_id)) {
            registry.registerBinding(binding);
        }
    }
}

} // namespace

HotkeyRegistry HotkeyRegistry::createDefaults() {
    HotkeyRegistry registry;
    using namespace Domain::Actions;

    // File operations
    registry.registerBinding({NEW_MAP, GLFW_KEY_N, GLFW_MOD_CONTROL, "file"});
    registry.registerBinding({OPEN_MAP, GLFW_KEY_O, GLFW_MOD_CONTROL, "file"});
    registry.registerBinding({SAVE_AS, GLFW_KEY_S, GLFW_MOD_CONTROL | GLFW_MOD_ALT, "file"});
    registry.registerBinding({CLOSE_MAP, GLFW_KEY_Q, GLFW_MOD_CONTROL, "file"});

    // Edit operations
    registry.registerBinding({UNDO, GLFW_KEY_Z, GLFW_MOD_CONTROL, "edit"});
    registry.registerBinding({REDO, GLFW_KEY_Y, GLFW_MOD_CONTROL, "edit"});
    registry.registerBinding({CUT, GLFW_KEY_X, GLFW_MOD_CONTROL, "edit"});
    registry.registerBinding({COPY, GLFW_KEY_C, GLFW_MOD_CONTROL, "edit"});
    registry.registerBinding({PASTE, GLFW_KEY_V, GLFW_MOD_CONTROL, "edit"});
    registry.registerBinding({PASTE_REPLACE, GLFW_KEY_V, GLFW_MOD_CONTROL | GLFW_MOD_SHIFT, "edit"});
    registry.registerBinding({DELETE_SEL, GLFW_KEY_DELETE, 0, "edit"});
    registry.registerBinding({SAVE, GLFW_KEY_S, GLFW_MOD_CONTROL, "edit"});

    // View/zoom
    registry.registerBinding({ZOOM_IN, GLFW_KEY_EQUAL, GLFW_MOD_CONTROL, "view"});
    registry.registerBinding({ZOOM_OUT, GLFW_KEY_MINUS, GLFW_MOD_CONTROL, "view"});
    registry.registerBinding({ZOOM_RESET, GLFW_KEY_0, GLFW_MOD_CONTROL | GLFW_MOD_SHIFT, "view"});
    registry.registerBinding({SHOW_GRID, GLFW_KEY_G, GLFW_MOD_SHIFT, "view"});
    registry.registerBinding({GHOST_ITEMS, GLFW_KEY_G, 0, "view"});
    registry.registerBinding({GHOST_HIGHER, GLFW_KEY_L, GLFW_MOD_CONTROL, "view"});
    registry.registerBinding({GHOST_LOWER, GLFW_KEY_L, GLFW_MOD_CONTROL | GLFW_MOD_SHIFT, "view"});
    registry.registerBinding({SHOW_ALL_FLOORS, GLFW_KEY_W, GLFW_MOD_CONTROL, "view"});
    registry.registerBinding({SHOW_SHADE, GLFW_KEY_F9, 0, "view"});
    registry.registerBinding({SHOW_LIGHTING, GLFW_KEY_L, GLFW_MOD_SHIFT, "view"});

    // Overlay toggles
    registry.registerBinding({SHOW_SPAWNS, GLFW_KEY_S, 0, "overlay"});
    registry.registerBinding({SHOW_CREATURES, GLFW_KEY_F, 0, "overlay"});
    registry.registerBinding({SHOW_BLOCKING, GLFW_KEY_O, 0, "overlay"});
    registry.registerBinding({SHOW_SPECIAL, GLFW_KEY_E, 0, "overlay"});
    registry.registerBinding({SHOW_HOUSES, GLFW_KEY_H, GLFW_MOD_CONTROL, "overlay"});
    registry.registerBinding({HIGHLIGHT_ITEMS, GLFW_KEY_V, 0, "overlay"});
    registry.registerBinding({HIGHLIGHT_LOCKED, GLFW_KEY_U, 0, "overlay"});

    // Preview
    registry.registerBinding({SHOW_INGAME_BOX, GLFW_KEY_I, GLFW_MOD_SHIFT, "preview"});
    registry.registerBinding({SHOW_MINIMAP, GLFW_KEY_M, GLFW_MOD_CONTROL, "preview"});
    registry.registerBinding({SHOW_AS_MINIMAP, GLFW_KEY_E, GLFW_MOD_SHIFT, "view"});
    registry.registerBinding({SHOW_BROWSE_TILE, GLFW_KEY_B, GLFW_MOD_CONTROL, "preview"});
    registry.registerBinding({SHOW_TOOLTIPS, GLFW_KEY_Y, 0, "preview"});
    registry.registerBinding({SHOW_PREVIEW, GLFW_KEY_L, 0, "preview"});

    // Navigation
    registry.registerBinding({FLOOR_UP, GLFW_KEY_PAGE_UP, 0, "navigation"});
    registry.registerBinding({FLOOR_DOWN, GLFW_KEY_PAGE_DOWN, 0, "navigation"});

    // Brush actions
    // BRUSH_REFRESH_CURRENT (Ctrl+Space) intentionally removed per user feedback
    // BRUSH_RESTORE_LAST (Q) intentionally removed per user feedback
    registry.registerBinding({BRUSH_TOGGLE_SELECTION_TOOL, GLFW_KEY_SPACE, 0, "brush"});
    registry.registerBinding({BRUSH_VARIATION_PREV, GLFW_KEY_Z, 0, "brush"});
    registry.registerBinding({BRUSH_VARIATION_NEXT, GLFW_KEY_X, 0, "brush"});
    registry.registerBinding({TOGGLE_AUTOBORDER, GLFW_KEY_A, 0, "brush"});
    registry.registerBinding({FLOOD_FILL_GROUND, GLFW_KEY_D, GLFW_MOD_CONTROL, "brush"});
    registry.registerBinding({BRUSH_SIZE_INC, GLFW_KEY_RIGHT_BRACKET, 0, "brush"});
    registry.registerBinding({BRUSH_SIZE_DEC, GLFW_KEY_LEFT_BRACKET, 0, "brush"});
    registry.registerBinding({BRUSH_SIZE_INC_ALT, GLFW_KEY_EQUAL, 0, "brush"});
    registry.registerBinding({BRUSH_SIZE_DEC_ALT, GLFW_KEY_MINUS, 0, "brush"});

    for (int slot = 0; slot < 10; ++slot) {
        const auto slot_suffix = std::to_string(slot);
        registry.registerBinding({
            "BRUSH_SLOT_" + slot_suffix,
            GLFW_KEY_0 + slot,
            0,
            "brush",
        });
        registry.registerBinding({
            "BRUSH_STORE_SLOT_" + slot_suffix,
            GLFW_KEY_0 + slot,
            GLFW_MOD_CONTROL,
            "brush",
        });
    }

    // Selection
    // SELECT_ALL intentionally removed per user feedback
    registry.registerBinding({DESELECT, GLFW_KEY_ESCAPE, 0, "selection"});

    // Search
    registry.registerBinding({QUICK_SEARCH, GLFW_KEY_F, GLFW_MOD_CONTROL, "search"});
    registry.registerBinding({ADVANCED_SEARCH, GLFW_KEY_F, GLFW_MOD_CONTROL | GLFW_MOD_SHIFT, "search"});

    // Map menu
    registry.registerBinding({EDIT_TOWNS, GLFW_KEY_T, GLFW_MOD_CONTROL, "map"});
    registry.registerBinding({MAP_PROPERTIES, GLFW_KEY_P, GLFW_MOD_CONTROL, "map"});

    // Palette switching & Phase 2.0 overlays
    registry.registerBinding({PALETTE_HOUSE, GLFW_KEY_H, 0, "palette"});
    registry.registerBinding({PALETTE_WAYPOINT, GLFW_KEY_W, 0, "palette"});
    registry.registerBinding({PALETTE_TOWN, GLFW_KEY_T, 0, "palette"});
    registry.registerBinding({SHOW_TECHNICAL_ITEMS, GLFW_KEY_T, GLFW_MOD_SHIFT, "overlay"});
    registry.registerBinding({SHOW_ZONES, GLFW_KEY_Z, GLFW_MOD_SHIFT, "overlay"});
    registry.registerBinding({SHOW_WAYPOINTS, GLFW_KEY_W, GLFW_MOD_SHIFT, "overlay"});

    return registry;
}

HotkeyRegistry HotkeyRegistry::loadOrCreateDefaults() {
    std::error_code ec;

    // 1. User-writable hotkeys.toml takes precedence
    const auto user_path = StoragePaths::getHotkeysTomlPath();
    if (!user_path.empty() && std::filesystem::exists(user_path, ec) && !ec) {
        HotkeyRegistry registry;
        if (IO::HotkeyTomlReader::load(user_path, registry.bindings_)) {
            stripRetiredBindings(registry.bindings_);
            mergeMissingBindings(registry, createDefaults());
            return registry;
        }
    }

    // 2. Fall back to bundled read-only data/hotkeys.toml
    ec.clear();
    const auto bundled_path = StoragePaths::findBundledHotkeysToml();
    if (!bundled_path.empty() && std::filesystem::exists(bundled_path, ec) && !ec) {
        HotkeyRegistry registry;
        if (IO::HotkeyTomlReader::load(bundled_path, registry.bindings_)) {
            stripRetiredBindings(registry.bindings_);
            mergeMissingBindings(registry, createDefaults());
            return registry;
        }
    }

    // 3. Fallback to built-in defaults and persist to user config
    spdlog::info("[HotkeyRegistry] No valid hotkeys.toml found, generating defaults");
    HotkeyRegistry defaults = createDefaults();
    if (!user_path.empty()) {
        IO::HotkeyTomlReader::save(user_path, defaults.bindings_);
    }
    return defaults;
}

HotkeyRegistry HotkeyRegistry::loadOrCreateDefaults(const std::vector<std::string>& data_paths) {
    std::error_code ec;
    for (const auto& path : data_paths) {
        if (std::filesystem::exists(path, ec) && !ec) {
            HotkeyRegistry registry;
            if (IO::HotkeyTomlReader::load(path, registry.bindings_)) {
                stripRetiredBindings(registry.bindings_);
                mergeMissingBindings(registry, createDefaults());
                return registry;
            }
        }
        ec.clear();
    }

    spdlog::info("[HotkeyRegistry] No valid hotkeys.toml found, generating defaults");
    HotkeyRegistry defaults = createDefaults();

    for (const auto& path : data_paths) {
        std::filesystem::path fs_path(path);
        const auto parent = fs_path.parent_path();
        if (parent.empty() || (std::filesystem::exists(parent, ec) && !ec)) {
            IO::HotkeyTomlReader::save(fs_path, defaults.bindings_);
            break;
        }
        ec.clear();
    }

    return defaults;
}

bool HotkeyRegistry::saveToUserConfig(const Domain::HotkeyBindingMap& bindings) {
    const auto user_path = StoragePaths::getHotkeysTomlPath();
    if (user_path.empty()) {
        spdlog::error("[HotkeyRegistry] User hotkeys path is empty");
        return false;
    }
    return IO::HotkeyTomlReader::save(user_path, bindings);
}

} // namespace Services
} // namespace MapEditor
