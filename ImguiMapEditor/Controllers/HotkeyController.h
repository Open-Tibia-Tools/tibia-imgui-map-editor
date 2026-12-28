#pragma once
#include "Core/KeyCodes.h"
#include "Services/ViewSettings.h"
#include <functional>
#include <string>
#include <string_view>

// Forward declarations
namespace MapEditor {
namespace UI {
class MapPanel;
class IngameBoxWindow;
}
namespace Services {
class HotkeyRegistry;
}
namespace Brushes {
class BrushController;
}
namespace Domain {
struct SelectionSettings;
}
namespace Core {
class ICanvasModeService;
}
namespace AppLogic {
class MapTabManager;
}
}

namespace MapEditor {
namespace AppLogic {

/**
 * Handles keyboard hotkey processing for the editor.
 * 
 * Uses HotkeyRegistry for configurable key bindings loaded from JSON.
 */
class HotkeyController {
public:
    using ActionCallback = std::function<void()>;
    
    HotkeyController(Services::HotkeyRegistry& registry,
                     Services::ViewSettings& view_settings,
                     UI::MapPanel* map_panel,
                     UI::IngameBoxWindow& ingame_box,
                     MapTabManager& tab_manager);
    
    /**
     * Process a key press event using platform-agnostic key codes.
     */
    void processKey(Core::KeyCode key, Core::KeyMod mods, bool editor_active,
                    bool is_repeat = false);

    /**
     * Forwarding overload for legacy integer key/modifier bridges.
     */
    void processKey(int key, int mods, bool editor_active,
                    bool is_repeat = false) {
        processKey(static_cast<Core::KeyCode>(key),
                   Core::modFromMask(static_cast<uint32_t>(mods)),
                   editor_active, is_repeat);
    }

    /**
     * Poll Dear ImGui key state after ImGui::NewFrame() and dispatch pressed
     * shortcuts through processKey().
     */
    void processImGuiInput(bool editor_active);

    /**
     * Block or unblock canvas/editor hotkeys while a non-modal tool UI
     * (such as ReplaceDialog or OklabTuningDialog) owns keyboard focus.
     */
    void setCanvasHotkeysBlocked(bool blocked) noexcept {
        canvas_hotkeys_blocked_ = blocked;
    }
    [[nodiscard]] bool areCanvasHotkeysBlocked() const noexcept {
        return canvas_hotkeys_blocked_;
    }
    
    // Action callbacks for operations that require Application orchestration
    void setSaveCallback(ActionCallback cb) { on_save_ = std::move(cb); }
    void setNewMapCallback(ActionCallback cb) { on_new_map_ = std::move(cb); }
    void setOpenMapCallback(ActionCallback cb) { on_open_map_ = std::move(cb); }
    void setSaveAsMapCallback(ActionCallback cb) { on_save_as_map_ = std::move(cb); }
    void setCloseMapCallback(ActionCallback cb) { on_close_map_ = std::move(cb); }
    void setEditTownsCallback(ActionCallback cb) { on_edit_towns_ = std::move(cb); }
    void setMapPropertiesCallback(ActionCallback cb) { on_map_properties_ = std::move(cb); }
    void setFindItemCallback(ActionCallback cb) { on_find_item_ = std::move(cb); }
    void setJumpToItemCallback(ActionCallback cb) { on_jump_to_item_ = std::move(cb); }
    void setReplaceItemsCallback(ActionCallback cb) { on_replace_items_ = std::move(cb); }
    void setFocusBrowseTileCallback(ActionCallback cb) {
        on_focus_browse_tile_ = std::move(cb);
    }
    struct TeleportPickCancelHooks {
        std::function<bool()> is_picking;
        std::function<void()> cancel;
    };
    void setTeleportPickCancelHooks(TeleportPickCancelHooks hooks) {
        teleport_pick_hooks_ = std::move(hooks);
    }
    void setOpenHardcodedPaletteCallback(std::function<void(std::string_view)> cb) {
        on_open_hardcoded_palette_ = std::move(cb);
    }
    void setBrushController(Brushes::BrushController* brush_controller) {
        brush_controller_ = brush_controller;
    }
    void setModeCoordinator(Core::ICanvasModeService* mode_coordinator) {
        mode_coordinator_ = mode_coordinator;
    }
    void setSelectionSettings(Domain::SelectionSettings* selection_settings) {
        selection_settings_ = selection_settings;
    }
    
private:
    void handleAction(const std::string& action);
    bool handleBrushAction(std::string_view action);
    bool handleRotationOrVariation(bool backwards);
    
    Services::HotkeyRegistry& registry_;
    Services::ViewSettings& view_settings_;
    UI::MapPanel* map_panel_;
    UI::IngameBoxWindow& ingame_box_;
    MapTabManager& tab_manager_;
    Brushes::BrushController* brush_controller_ = nullptr;
    Core::ICanvasModeService* mode_coordinator_ = nullptr;
    Domain::SelectionSettings* selection_settings_ = nullptr;
    bool canvas_hotkeys_blocked_ = false;
    
    ActionCallback on_save_;
    ActionCallback on_new_map_;
    ActionCallback on_open_map_;
    ActionCallback on_save_as_map_;
    ActionCallback on_close_map_;
    ActionCallback on_edit_towns_;
    ActionCallback on_map_properties_;
    ActionCallback on_find_item_;
    ActionCallback on_jump_to_item_;
    ActionCallback on_replace_items_;
    ActionCallback on_focus_browse_tile_;
    TeleportPickCancelHooks teleport_pick_hooks_;
    std::function<void(std::string_view)> on_open_hardcoded_palette_;
};

} // namespace AppLogic
} // namespace MapEditor
