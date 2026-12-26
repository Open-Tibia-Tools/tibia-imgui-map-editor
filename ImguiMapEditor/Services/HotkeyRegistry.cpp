#include "HotkeyRegistry.h"
#include "Domain/HotkeyActionIds.h"
#include "IO/HotkeyTomlReader.h"
#include "Services/StoragePaths.h"
#include "Utils/PathUtf8.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <filesystem>
#include <spdlog/spdlog.h>
#include <sstream>
#include <system_error>

namespace MapEditor {
namespace Services {

namespace {

constexpr int32_t kPrimaryMods =
    GLFW_MOD_CONTROL | GLFW_MOD_SHIFT | GLFW_MOD_ALT | GLFW_MOD_SUPER;

} // namespace

void HotkeyRegistry::registerBinding(const Domain::HotkeyBinding& binding) {
    bindings_[binding.action_id] = binding;
}

const Domain::HotkeyBinding* HotkeyRegistry::findByAction(const std::string& action_id) const {
    auto it = bindings_.find(action_id);
    return it != bindings_.end() ? &it->second : nullptr;
}

const Domain::HotkeyBinding* HotkeyRegistry::findByKey(int32_t key, int32_t mods) const {
    const int32_t maskedMods = mods & kPrimaryMods;

    auto findExact = [this, key](int32_t targetMods) -> const Domain::HotkeyBinding* {
        const Domain::HotkeyBinding* match = nullptr;
        for (const auto& [id, binding] : bindings_) {
            if (binding.key == key && (binding.mods & kPrimaryMods) == targetMods) {
                if (!match || binding.action_id < match->action_id) {
                    match = &binding;
                }
            }
        }
        return match;
    };

    if (const auto* exact = findExact(maskedMods)) {
        return exact;
    }

    // Targeted shifted-symbol allowance: '+' is Shift+'=' on US keyboards, so
    // allow Shift+GLFW_KEY_EQUAL to match an unshifted '=' binding (e.g. '+' /
    // Ctrl+'+') when no explicit Shift+Equal binding exists.
    if (key == GLFW_KEY_EQUAL && (maskedMods & GLFW_MOD_SHIFT) != 0) {
        return findExact(maskedMods & ~GLFW_MOD_SHIFT);
    }

    return nullptr;
}

bool HotkeyRegistry::hasConflict(int32_t key, int32_t mods, const std::string& exclude_action) const {
    const int32_t maskedMods = mods & kPrimaryMods;
    for (const auto& [id, binding] : bindings_) {
        if (id != exclude_action && binding.key == key &&
            (binding.mods & kPrimaryMods) == maskedMods) {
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

    const int32_t maskedMods = binding.mods & kPrimaryMods;
    if (maskedMods & GLFW_MOD_CONTROL) oss << "Ctrl+";
    if (maskedMods & GLFW_MOD_SHIFT) oss << "Shift+";
    if (maskedMods & GLFW_MOD_ALT) oss << "Alt+";
    if (maskedMods & GLFW_MOD_SUPER) oss << "Super+";
    
    // Convert GLFW key to string
    if (binding.key >= GLFW_KEY_A && binding.key <= GLFW_KEY_Z) {
        oss << static_cast<char>('A' + (binding.key - GLFW_KEY_A));
    } else if (binding.key >= GLFW_KEY_0 && binding.key <= GLFW_KEY_9) {
        oss << static_cast<char>('0' + (binding.key - GLFW_KEY_0));
    } else if (binding.key >= GLFW_KEY_KP_0 && binding.key <= GLFW_KEY_KP_9) {
        oss << "Num" << static_cast<char>('0' + (binding.key - GLFW_KEY_KP_0));
    } else if (binding.key >= GLFW_KEY_F1 && binding.key <= GLFW_KEY_F25) {
        oss << 'F' << (binding.key - GLFW_KEY_F1 + 1);
    } else {
        switch (binding.key) {
            case GLFW_KEY_EQUAL: oss << "+"; break;
            case GLFW_KEY_MINUS: oss << "-"; break;
            case GLFW_KEY_LEFT_BRACKET: oss << "["; break;
            case GLFW_KEY_RIGHT_BRACKET: oss << "]"; break;
            case GLFW_KEY_APOSTROPHE: oss << "'"; break;
            case GLFW_KEY_COMMA: oss << ","; break;
            case GLFW_KEY_PERIOD: oss << "."; break;
            case GLFW_KEY_SLASH: oss << "/"; break;
            case GLFW_KEY_SEMICOLON: oss << ";"; break;
            case GLFW_KEY_BACKSLASH: oss << "\\"; break;
            case GLFW_KEY_GRAVE_ACCENT: oss << "`"; break;
            case GLFW_KEY_SPACE: oss << "Space"; break;
            case GLFW_KEY_TAB: oss << "Tab"; break;
            case GLFW_KEY_ENTER: oss << "Enter"; break;
            case GLFW_KEY_BACKSPACE: oss << "Backspace"; break;
            case GLFW_KEY_INSERT: oss << "Insert"; break;
            case GLFW_KEY_DELETE: oss << "Del"; break;
            case GLFW_KEY_ESCAPE: oss << "Esc"; break;
            case GLFW_KEY_HOME: oss << "Home"; break;
            case GLFW_KEY_END: oss << "End"; break;
            case GLFW_KEY_PAGE_UP: oss << "PgUp"; break;
            case GLFW_KEY_PAGE_DOWN: oss << "PgDn"; break;
            case GLFW_KEY_UP: oss << "Up"; break;
            case GLFW_KEY_DOWN: oss << "Down"; break;
            case GLFW_KEY_LEFT: oss << "Left"; break;
            case GLFW_KEY_RIGHT: oss << "Right"; break;
            case GLFW_KEY_CAPS_LOCK: oss << "CapsLock"; break;
            case GLFW_KEY_SCROLL_LOCK: oss << "ScrollLock"; break;
            case GLFW_KEY_NUM_LOCK: oss << "NumLock"; break;
            case GLFW_KEY_PRINT_SCREEN: oss << "PrintScreen"; break;
            case GLFW_KEY_PAUSE: oss << "Pause"; break;
            case GLFW_KEY_KP_DECIMAL: oss << "Num."; break;
            case GLFW_KEY_KP_DIVIDE: oss << "Num/"; break;
            case GLFW_KEY_KP_MULTIPLY: oss << "Num*"; break;
            case GLFW_KEY_KP_SUBTRACT: oss << "Num-"; break;
            case GLFW_KEY_KP_ADD: oss << "Num+"; break;
            case GLFW_KEY_KP_ENTER: oss << "NumEnter"; break;
            case GLFW_KEY_KP_EQUAL: oss << "Num="; break;
            case GLFW_KEY_MENU: oss << "Menu"; break;
            default: oss << "?"; break;
        }
    }
    
    return oss.str();
}

namespace {

void mergeMissingBindings(HotkeyRegistry &registry,
                          const HotkeyRegistry &defaults) {
    for (const auto &[action_id, binding] : defaults.getAllBindings()) {
        if (!registry.findByAction(action_id)) {
            registry.registerBinding(binding);
        }
    }
}

} // namespace

void HotkeyRegistry::migrateLegacyBindings(Domain::HotkeyBindingMap& bindings) {
    if (auto node = bindings.extract("QUICK_SEARCH"); !node.empty()) {
        if (!bindings.contains(Domain::Actions::FIND_ITEM)) {
            node.key() = Domain::Actions::FIND_ITEM;
            node.mapped().action_id = Domain::Actions::FIND_ITEM;
            if (node.mapped().category.empty()) {
                node.mapped().category = "search";
            }
            bindings.insert(std::move(node));
        }
    }

    std::erase_if(bindings, [](const auto& entry) {
        const std::string& id = entry.first;
        return id == "ADVANCED_SEARCH" ||
               id == "BRUSH_REFRESH_CURRENT" ||
               id == "BRUSH_RESTORE_LAST" ||
               id.starts_with("BRUSH_SLOT_") ||
               id.starts_with("BRUSH_STORE_SLOT_");
    });
    if (const auto it = bindings.find(Domain::Actions::SHOW_SHADE);
        it != bindings.end() && !it->second.is_mouse &&
        it->second.key == GLFW_KEY_Q && (it->second.mods & kPrimaryMods) == 0) {
        it->second.key = GLFW_KEY_F9;
    }
}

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
    registry.registerBinding({REPLACE_ITEMS, GLFW_KEY_F, GLFW_MOD_CONTROL | GLFW_MOD_SHIFT, "edit"});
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
    registry.registerBinding({JUMP_TO_ITEM, GLFW_KEY_J, GLFW_MOD_CONTROL, "navigation"});

    // Brush actions
    registry.registerBinding({BRUSH_TOGGLE_SELECTION_TOOL, GLFW_KEY_SPACE, 0, "brush"});
    registry.registerBinding({BRUSH_VARIATION_PREV, GLFW_KEY_Z, 0, "brush"});
    registry.registerBinding({BRUSH_VARIATION_NEXT, GLFW_KEY_X, 0, "brush"});
    registry.registerBinding({TOGGLE_AUTOBORDER, GLFW_KEY_A, 0, "brush"});
    registry.registerBinding({FLOOD_FILL_GROUND, GLFW_KEY_D, GLFW_MOD_CONTROL, "brush"});
    registry.registerBinding({BRUSH_SIZE_INC, GLFW_KEY_RIGHT_BRACKET, 0, "brush"});
    registry.registerBinding({BRUSH_SIZE_DEC, GLFW_KEY_LEFT_BRACKET, 0, "brush"});
    registry.registerBinding({BRUSH_SIZE_INC_ALT, GLFW_KEY_EQUAL, 0, "brush"});
    registry.registerBinding({BRUSH_SIZE_DEC_ALT, GLFW_KEY_MINUS, 0, "brush"});

    // Selection
    registry.registerBinding({DESELECT, GLFW_KEY_ESCAPE, 0, "selection"});

    // Search
    registry.registerBinding({FIND_ITEM, GLFW_KEY_F, GLFW_MOD_CONTROL, "search"});

    // Map menu
    registry.registerBinding({EDIT_TOWNS, GLFW_KEY_T, GLFW_MOD_CONTROL, "map"});
    registry.registerBinding({MAP_PROPERTIES, GLFW_KEY_P, GLFW_MOD_CONTROL, "map"});

    // Palette switching & overlays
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
            migrateLegacyBindings(registry.bindings_);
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
            migrateLegacyBindings(registry.bindings_);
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
        const auto fs_path = Utils::toUtf8Path(path);
        if (std::filesystem::exists(fs_path, ec) && !ec) {
            HotkeyRegistry registry;
            if (IO::HotkeyTomlReader::load(fs_path, registry.bindings_)) {
                migrateLegacyBindings(registry.bindings_);
                mergeMissingBindings(registry, createDefaults());
                return registry;
            }
        }
        ec.clear();
    }

    spdlog::info("[HotkeyRegistry] No valid hotkeys.toml found, generating defaults");
    HotkeyRegistry defaults = createDefaults();

    for (const auto& path : data_paths) {
        const auto fs_path = Utils::toUtf8Path(path);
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
