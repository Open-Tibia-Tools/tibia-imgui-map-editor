#pragma once

#include "Core/KeyCodes.h"
#include <string>
#include <unordered_map>

namespace MapEditor {
namespace Domain {

/**
 * Pure-data representation of a single hotkey binding.
 * Owned by Services::HotkeyRegistry at runtime.
 * Serialized/deserialized by IO::HotkeyTomlReader.
 */
struct HotkeyBinding {
    std::string action_id;
    Core::KeyCode key = Core::KeyCode::None;
    Core::KeyMod mods = Core::KeyMod::None;
    std::string category;
    bool is_mouse = false;
    Core::MouseButton mouse_button = Core::MouseButton::Left;

    [[nodiscard]] bool matches(Core::KeyCode k, Core::KeyMod m) const noexcept {
        return !is_mouse && key == k && (m & mods) == mods;
    }

    [[nodiscard]] bool matchesMouse(Core::MouseButton btn,
                                    Core::KeyMod m) const noexcept {
        return is_mouse && mouse_button == btn && (m & mods) == mods;
    }
};

using HotkeyBindingMap = std::unordered_map<std::string, HotkeyBinding>;

} // namespace Domain
} // namespace MapEditor
