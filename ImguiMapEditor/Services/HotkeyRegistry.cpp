#include "HotkeyRegistry.h"
#include "Core/KeyCodes.h"
#include "Domain/HotkeyActionIds.h"
#include "IO/HotkeyTomlReader.h"
#include "Services/StoragePaths.h"
#include "Utils/PathUtf8.h"
#include <filesystem>
#include <spdlog/spdlog.h>
#include <system_error>

namespace MapEditor {
namespace Services {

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

void HotkeyRegistry::registerBinding(const Domain::HotkeyBinding& binding) {
    bindings_[binding.action_id] = binding;
}

const Domain::HotkeyBinding* HotkeyRegistry::findByAction(const std::string& action_id) const {
    auto it = bindings_.find(action_id);
    return it != bindings_.end() ? &it->second : nullptr;
}

const Domain::HotkeyBinding* HotkeyRegistry::findByKey(Core::KeyCode key,
                                                       Core::KeyMod mods) const {
    if (key == Core::KeyCode::None) {
        return nullptr;
    }

    const Core::KeyMod maskedMods = mods & Core::kPrimaryMods;

    auto findExact = [this, key](Core::KeyMod targetMods) -> const Domain::HotkeyBinding* {
        const Domain::HotkeyBinding* match = nullptr;
        for (const auto& [id, binding] : bindings_) {
            if (!binding.is_mouse && binding.key == key &&
                (binding.mods & Core::kPrimaryMods) == targetMods) {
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
    // allow Shift+KeyCode::Equal to match an unshifted '=' binding (e.g. '+' /
    // Ctrl+'+') when no explicit Shift+Equal binding exists.
    if (key == Core::KeyCode::Equal && Core::hasMod(maskedMods, Core::KeyMod::Shift)) {
        return findExact(maskedMods & ~Core::KeyMod::Shift);
    }

    return nullptr;
}

bool HotkeyRegistry::hasConflict(Core::KeyCode key,
                                 Core::KeyMod mods,
                                 const std::string& exclude_action) const {
    if (key == Core::KeyCode::None) {
        return false;
    }
    const Core::KeyMod maskedMods = mods & Core::kPrimaryMods;
    for (const auto& [id, binding] : bindings_) {
        if (id != exclude_action && !binding.is_mouse && binding.key == key &&
            (binding.mods & Core::kPrimaryMods) == maskedMods) {
            return true;
        }
    }
    return false;
}

bool HotkeyRegistry::hasMouseConflict(Core::MouseButton button,
                                      Core::KeyMod mods,
                                      const std::string& exclude_action) const {
    const Core::KeyMod maskedMods = mods & Core::kPrimaryMods;
    for (const auto& [id, binding] : bindings_) {
        if (id != exclude_action && binding.is_mouse &&
            binding.mouse_button == button &&
            (binding.mods & Core::kPrimaryMods) == maskedMods) {
            return true;
        }
    }
    return false;
}

std::string HotkeyRegistry::findConflictAction(const Domain::HotkeyBinding& candidate,
                                               std::string_view exclude_action) const {
    if (!candidate.is_mouse && candidate.key == Core::KeyCode::None) {
        return {};
    }
    const Core::KeyMod maskedMods = candidate.mods & Core::kPrimaryMods;
    for (const auto& [id, binding] : bindings_) {
        if (id == exclude_action) {
            continue;
        }
        if ((binding.mods & Core::kPrimaryMods) != maskedMods) {
            continue;
        }
        if (candidate.is_mouse && binding.is_mouse &&
            binding.mouse_button == candidate.mouse_button) {
            return id;
        }
        if (!candidate.is_mouse && !binding.is_mouse &&
            binding.key == candidate.key) {
            return id;
        }
    }
    return {};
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
    return Core::formatShortcut(binding.key, binding.mouse_button, binding.mods,
                                binding.is_mouse);
}

HotkeyRegistry HotkeyRegistry::createDefaults() {
    HotkeyRegistry registry;
    using namespace Domain::Actions;
    using Core::KeyCode;
    using Core::KeyMod;

    // File operations
    registry.registerBinding({NEW_MAP, KeyCode::N, KeyMod::Control, "file"});
    registry.registerBinding({OPEN_MAP, KeyCode::O, KeyMod::Control, "file"});
    registry.registerBinding({SAVE_AS, KeyCode::S, KeyMod::Control | KeyMod::Alt, "file"});
    registry.registerBinding({CLOSE_MAP, KeyCode::Q, KeyMod::Control, "file"});

    // Edit operations
    registry.registerBinding({UNDO, KeyCode::Z, KeyMod::Control, "edit"});
    registry.registerBinding({REDO, KeyCode::Y, KeyMod::Control, "edit"});
    registry.registerBinding({CUT, KeyCode::X, KeyMod::Control, "edit"});
    registry.registerBinding({COPY, KeyCode::C, KeyMod::Control, "edit"});
    registry.registerBinding({PASTE, KeyCode::V, KeyMod::Control, "edit"});
    registry.registerBinding({PASTE_REPLACE, KeyCode::V, KeyMod::Control | KeyMod::Shift, "edit"});
    registry.registerBinding({DELETE_SEL, KeyCode::Delete, KeyMod::None, "edit"});
    registry.registerBinding({REPLACE_ITEMS, KeyCode::F, KeyMod::Control | KeyMod::Shift, "edit"});
    registry.registerBinding({SAVE, KeyCode::S, KeyMod::Control, "edit"});

    // View/zoom
    registry.registerBinding({ZOOM_IN, KeyCode::Equal, KeyMod::Control, "view"});
    registry.registerBinding({ZOOM_OUT, KeyCode::Minus, KeyMod::Control, "view"});
    registry.registerBinding({ZOOM_RESET, KeyCode::Num0, KeyMod::Control | KeyMod::Shift, "view"});
    registry.registerBinding({SHOW_GRID, KeyCode::G, KeyMod::Shift, "view"});
    registry.registerBinding({GHOST_ITEMS, KeyCode::G, KeyMod::None, "view"});
    registry.registerBinding({GHOST_HIGHER, KeyCode::L, KeyMod::Control, "view"});
    registry.registerBinding({GHOST_LOWER, KeyCode::L, KeyMod::Control | KeyMod::Shift, "view"});
    registry.registerBinding({SHOW_ALL_FLOORS, KeyCode::W, KeyMod::Control, "view"});
    registry.registerBinding({SHOW_SHADE, KeyCode::F9, KeyMod::None, "view"});
    registry.registerBinding({SHOW_LIGHTING, KeyCode::L, KeyMod::Shift, "view"});

    // Overlay toggles
    registry.registerBinding({SHOW_SPAWNS, KeyCode::S, KeyMod::None, "overlay"});
    registry.registerBinding({SHOW_CREATURES, KeyCode::F, KeyMod::None, "overlay"});
    registry.registerBinding({SHOW_BLOCKING, KeyCode::O, KeyMod::None, "overlay"});
    registry.registerBinding({SHOW_SPECIAL, KeyCode::E, KeyMod::None, "overlay"});
    registry.registerBinding({SHOW_HOUSES, KeyCode::H, KeyMod::Control, "overlay"});
    registry.registerBinding({HIGHLIGHT_ITEMS, KeyCode::V, KeyMod::None, "overlay"});
    registry.registerBinding({HIGHLIGHT_LOCKED, KeyCode::U, KeyMod::None, "overlay"});

    // Preview
    registry.registerBinding({SHOW_INGAME_BOX, KeyCode::I, KeyMod::Shift, "preview"});
    registry.registerBinding({SHOW_MINIMAP, KeyCode::M, KeyMod::Control, "preview"});
    registry.registerBinding({SHOW_AS_MINIMAP, KeyCode::E, KeyMod::Shift, "view"});
    registry.registerBinding({SHOW_BROWSE_TILE, KeyCode::B, KeyMod::Control, "preview"});
    registry.registerBinding({SHOW_TOOLTIPS, KeyCode::Y, KeyMod::None, "preview"});
    registry.registerBinding({SHOW_PREVIEW, KeyCode::L, KeyMod::None, "preview"});

    // Navigation
    registry.registerBinding({FLOOR_UP, KeyCode::PageUp, KeyMod::None, "navigation"});
    registry.registerBinding({FLOOR_DOWN, KeyCode::PageDown, KeyMod::None, "navigation"});
    registry.registerBinding({JUMP_TO_ITEM, KeyCode::J, KeyMod::Control, "navigation"});

    // Brush actions
    registry.registerBinding({BRUSH_TOGGLE_SELECTION_TOOL, KeyCode::Space, KeyMod::None, "brush"});
    registry.registerBinding({BRUSH_VARIATION_PREV, KeyCode::Z, KeyMod::None, "brush"});
    registry.registerBinding({BRUSH_VARIATION_NEXT, KeyCode::X, KeyMod::None, "brush"});
    registry.registerBinding({TOGGLE_AUTOBORDER, KeyCode::A, KeyMod::None, "brush"});
    registry.registerBinding({FLOOD_FILL_GROUND, KeyCode::D, KeyMod::Control, "brush"});
    registry.registerBinding({BRUSH_SIZE_INC, KeyCode::RightBracket, KeyMod::None, "brush"});
    registry.registerBinding({BRUSH_SIZE_DEC, KeyCode::LeftBracket, KeyMod::None, "brush"});
    registry.registerBinding({BRUSH_SIZE_INC_ALT, KeyCode::Equal, KeyMod::None, "brush"});
    registry.registerBinding({BRUSH_SIZE_DEC_ALT, KeyCode::Minus, KeyMod::None, "brush"});

    // Selection
    registry.registerBinding({DESELECT, KeyCode::Escape, KeyMod::None, "selection"});

    // Search
    registry.registerBinding({FIND_ITEM, KeyCode::F, KeyMod::Control, "search"});

    // Map menu
    registry.registerBinding({EDIT_TOWNS, KeyCode::T, KeyMod::Control, "map"});
    registry.registerBinding({MAP_PROPERTIES, KeyCode::P, KeyMod::Control, "map"});

    // Palette switching & overlays
    registry.registerBinding({PALETTE_HOUSE, KeyCode::H, KeyMod::None, "palette"});
    registry.registerBinding({PALETTE_WAYPOINT, KeyCode::W, KeyMod::None, "palette"});
    registry.registerBinding({PALETTE_TOWN, KeyCode::T, KeyMod::None, "palette"});
    registry.registerBinding({SHOW_TECHNICAL_ITEMS, KeyCode::T, KeyMod::Shift, "overlay"});
    registry.registerBinding({SHOW_ZONES, KeyCode::Z, KeyMod::Shift, "overlay"});
    registry.registerBinding({SHOW_WAYPOINTS, KeyCode::W, KeyMod::Shift, "overlay"});

    return registry;
}

HotkeyRegistry HotkeyRegistry::loadOrCreateDefaults() {
    std::error_code ec;

    // 1. User-writable hotkeys.toml takes precedence
    const auto user_path = StoragePaths::getHotkeysTomlPath();
    if (!user_path.empty() && std::filesystem::exists(user_path, ec) && !ec) {
        HotkeyRegistry registry;
        if (IO::HotkeyTomlReader::load(user_path, registry.bindings_)) {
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
