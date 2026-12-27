#include "HotkeyController.h"
// glad must be included before GLFW
#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include "Application/MapTabManager.h"
#include "Brushes/BrushController.h"
#include "Core/ICanvasModeService.h"
#include "Domain/HotkeyActionIds.h"
#include "Domain/SelectionSettings.h"
#include "Presentation/NotificationHelper.h"
#include "Services/HotkeyRegistry.h"
#include "Services/Selection/SelectionActions.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/IngameBoxWindow.h"
#include <array>
#include <imgui.h>
#include <spdlog/spdlog.h>
#include <string_view>

namespace MapEditor {
namespace AppLogic {

namespace {

bool isImGuiNavControlKey(int key, int mods) {
    if ((mods & (GLFW_MOD_CONTROL | GLFW_MOD_ALT)) != 0) {
        return false;
    }

    switch (key) {
    case GLFW_KEY_SPACE:
    case GLFW_KEY_ENTER:
    case GLFW_KEY_KP_ENTER:
    case GLFW_KEY_ESCAPE:
    case GLFW_KEY_TAB:
    case GLFW_KEY_UP:
    case GLFW_KEY_DOWN:
    case GLFW_KEY_LEFT:
    case GLFW_KEY_RIGHT:
    case GLFW_KEY_PAGE_UP:
    case GLFW_KEY_PAGE_DOWN:
    case GLFW_KEY_HOME:
    case GLFW_KEY_END:
        return true;
    default:
        return false;
    }
}

bool handleViewAndOverlayAction(std::string_view action,
                                Services::ViewSettings &view_settings,
                                Domain::SelectionSettings *selection_settings,
                                UI::MapPanel *map_panel,
                                UI::IngameBoxWindow &ingame_box) {
    using namespace Domain::Actions;

    if (action == ZOOM_IN) {
        view_settings.zoomIn();
    } else if (action == ZOOM_OUT) {
        view_settings.zoomOut();
    } else if (action == ZOOM_RESET) {
        view_settings.zoomReset();
    } else if (action == SHOW_GRID) {
        view_settings.show_grid = !view_settings.show_grid;
    } else if (action == GHOST_ITEMS) {
        view_settings.ghost_items = !view_settings.ghost_items;
    } else if (action == GHOST_HIGHER) {
        view_settings.ghost_higher_floors = !view_settings.ghost_higher_floors;
    } else if (action == GHOST_LOWER) {
        view_settings.ghost_lower_floors = !view_settings.ghost_lower_floors;
    } else if (action == SHOW_ALL_FLOORS) {
        view_settings.show_all_floors = !view_settings.show_all_floors;
        if (!view_settings.show_all_floors && selection_settings) {
            selection_settings->floor_scope =
                Domain::SelectionFloorScope::CurrentFloor;
        }
    } else if (action == SHOW_SHADE) {
        view_settings.show_shade = !view_settings.show_shade;
    } else if (action == SHOW_LIGHTING) {
        view_settings.map_lighting_enabled = !view_settings.map_lighting_enabled;
    } else if (action == SHOW_SPAWNS) {
        view_settings.show_spawns = !view_settings.show_spawns;
    } else if (action == SHOW_CREATURES) {
        view_settings.show_creatures = !view_settings.show_creatures;
    } else if (action == SHOW_BLOCKING) {
        view_settings.show_blocking = !view_settings.show_blocking;
    } else if (action == SHOW_SPECIAL) {
        view_settings.show_special_tiles = !view_settings.show_special_tiles;
    } else if (action == SHOW_HOUSES) {
        view_settings.show_houses = !view_settings.show_houses;
    } else if (action == HIGHLIGHT_ITEMS) {
        view_settings.highlight_items = !view_settings.highlight_items;
    } else if (action == HIGHLIGHT_LOCKED) {
        view_settings.highlight_locked_doors =
            !view_settings.highlight_locked_doors;
    } else if (action == SHOW_INGAME_BOX) {
        view_settings.show_ingame_box = !view_settings.show_ingame_box;
        ingame_box.setOpen(view_settings.show_ingame_box);
    } else if (action == SHOW_MINIMAP) {
        view_settings.show_minimap_window = !view_settings.show_minimap_window;
    } else if (action == SHOW_AS_MINIMAP) {
        view_settings.show_as_minimap = !view_settings.show_as_minimap;
    } else if (action == SHOW_BROWSE_TILE) {
        view_settings.show_browse_tile = !view_settings.show_browse_tile;
    } else if (action == SHOW_TOOLTIPS) {
        view_settings.show_tooltips = !view_settings.show_tooltips;
    } else if (action == SHOW_PREVIEW) {
        // Animation toggle - currently maps to same as tooltips behavior
    } else if (action == FLOOR_UP) {
        view_settings.floorUp();
        if (map_panel) {
            map_panel->setCurrentFloor(view_settings.current_floor);
        }
    } else if (action == FLOOR_DOWN) {
        view_settings.floorDown();
        if (map_panel) {
            map_panel->setCurrentFloor(view_settings.current_floor);
        }
    } else if (action == SHOW_TECHNICAL_ITEMS) {
        view_settings.show_technical_items =
            !view_settings.show_technical_items;
    } else if (action == SHOW_ZONES) {
        view_settings.show_zones = !view_settings.show_zones;
    } else if (action == SHOW_TOWNS) {
        view_settings.show_towns = !view_settings.show_towns;
    } else if (action == SHOW_WAYPOINTS) {
        view_settings.show_waypoints = !view_settings.show_waypoints;
    } else {
        return false;
    }
    return true;
}

} // namespace

HotkeyController::HotkeyController(Services::HotkeyRegistry& registry,
                                   Services::ViewSettings& view_settings,
                                   MapEditor::UI::MapPanel* map_panel,
                                   MapEditor::UI::IngameBoxWindow& ingame_box,
                                   MapTabManager& tab_manager)
    : registry_(registry)
    , view_settings_(view_settings)
    , map_panel_(map_panel)
    , ingame_box_(ingame_box)
    , tab_manager_(tab_manager)
{
}

void HotkeyController::processKey(int key, int mods, bool editor_active, bool is_repeat) {
    // Only process in editor mode, and never while a non-modal tool UI
    // (such as the Replace Tool or OKLab Tuning dialog) owns keyboard focus.
    if (!editor_active || canvas_hotkeys_blocked_) {
        return;
    }

    constexpr int kPrimaryMods = GLFW_MOD_SHIFT | GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER;
    const int primary_mods = mods & kPrimaryMods;

    const bool picking_teleport =
        teleport_pick_hooks_.is_picking && teleport_pick_hooks_.is_picking();

    if (ImGui::GetCurrentContext() != nullptr) {
        const ImGuiIO& io = ImGui::GetIO();

        const bool teleport_nav_key =
            picking_teleport &&
            (key == GLFW_KEY_ESCAPE || key == GLFW_KEY_PAGE_UP ||
             key == GLFW_KEY_PAGE_DOWN);

        // Block all editor hotkeys while typing in text inputs, interacting with
        // an active widget, or when any modal dialog / popup / menu is open.
        if (io.WantTextInput ||
            (io.WantCaptureKeyboard && !teleport_nav_key) ||
            ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup)) {
            return;
        }

        // When keyboard navigation focus is visible in a non-modal panel, let
        // ImGui handle navigation and activation keys without triggering hotkeys
        // (except Escape when cancelling an active override/mode, or Space when
        // exiting toggled Magic Wand back to the canvas tool).
        const auto *active_session = tab_manager_.getActiveSession();
        const bool has_search_pulse =
            active_session && active_session->getSearchPulseTarget().active;
        const bool cancel_special_mode =
            teleport_nav_key ||
            ((key == GLFW_KEY_ESCAPE) &&
             ((mode_coordinator_ && mode_coordinator_->hasCancelableOverride()) ||
              has_search_pulse)) ||
            (key == GLFW_KEY_SPACE && primary_mods == 0 && mode_coordinator_ &&
             mode_coordinator_->isMagicWandToggled());
        if (io.NavVisible && isImGuiNavControlKey(key, mods) && !cancel_special_mode) {
            return;
        }
    }

    if ((key == GLFW_KEY_Z || key == GLFW_KEY_X) && primary_mods == GLFW_MOD_SHIFT &&
        brush_controller_ && brush_controller_->isPaintMode() &&
        brush_controller_->getActivePaintBrush()->getType() == Brushes::BrushType::Doodad) {
        brush_controller_->cycleDoodadVariantInPlace(key == GLFW_KEY_Z ? -1 : 1);
        return;
    }
    if (key == GLFW_KEY_SPACE && (primary_mods & GLFW_MOD_CONTROL) != 0) {
        return;
    }

    // Look up action by key combination
    const auto* binding = registry_.findByKey(key, mods);
    if (!binding) {
        return;  // No binding for this key
    }

    spdlog::debug("[HOTKEY] Action: {}, Key: {}, Mods: {}", binding->action_id, key, mods);
    if (is_repeat && (binding->action_id == Domain::Actions::DESELECT ||
                      binding->action_id == Domain::Actions::FLOOD_FILL_GROUND ||
                      binding->action_id == Domain::Actions::FIND_ITEM ||
                      binding->action_id == Domain::Actions::JUMP_TO_ITEM ||
                      binding->action_id == Domain::Actions::REPLACE_ITEMS)) {
        return;
    }
    handleAction(binding->action_id);
}

bool HotkeyController::handleBrushAction(std::string_view action) {
    using namespace Domain::Actions;
    if (action == BRUSH_VARIATION_PREV) {
        return handleRotationOrVariation(true);
    }

    if (action == BRUSH_VARIATION_NEXT) {
        return handleRotationOrVariation(false);
    }

    if (!brush_controller_) {
        return false;
    }

    if (action == BRUSH_TOGGLE_SELECTION_TOOL) {
        if (mode_coordinator_) {
            mode_coordinator_->toggleSelectionTool();
        }
        return true;
    }
    if (action == TOGGLE_AUTOBORDER) {
        brush_controller_->toggleAutoBorder();
        return true;
    }
    if (action == FLOOD_FILL_GROUND) {
        if (selection_settings_ && selection_settings_->tool_shortcuts_press_to_hold) {
            return true;
        }
        if (mode_coordinator_) {
            const bool wasBucket = brush_controller_->isBucketMode();
            const bool toggled = mode_coordinator_->toggleBucketMode(true);
            if (!wasBucket && !toggled &&
                brush_controller_->getSelectedBrush() == nullptr) {
                Presentation::showInfo("Select a brush first to use Bucket Fill.");
            }
        }
        return true;
    }
    if (action == BRUSH_SIZE_INC || action == BRUSH_SIZE_INC_ALT) {
        brush_controller_->stepBrushSize(1);
        return true;
    }
    if (action == BRUSH_SIZE_DEC || action == BRUSH_SIZE_DEC_ALT) {
        brush_controller_->stepBrushSize(-1);
        return true;
    }
    return false;
}

bool HotkeyController::handleRotationOrVariation(bool backwards) {
    auto *session = tab_manager_.getActiveSession();

    if (brush_controller_ && brush_controller_->isPaintMode()) {
        if (brush_controller_->stepPreviewSeed(backwards ? -1 : 1)) {
            return true;
        }

        if (const auto *brush = brush_controller_->getActivePaintBrush();
            brush && (brush->supportsUnboundedVariation() ||
                      brush->getMaxVariation() > 1)) {
            brush_controller_->cycleBrushVariation(backwards ? -1 : 1);
            return true;
        }
    }

    if (session && !session->getSelectionService().isEmpty()) {
        Services::Selection::SelectionActions::rotateSelection(*session,
                                                               !backwards);
        return true;
    }

    if (map_panel_ && map_panel_->isViewportHovered() && brush_controller_) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const auto pos = map_panel_->screenToTile({mouse.x, mouse.y});
        if (brush_controller_->rotateItemAt(pos, nullptr, backwards) &&
            !brush_controller_->usesPreciseMutationNotifications() && session) {
            const std::array pos_list{pos};
            session->notifyTilesMutated(pos_list);
        }
    }
    return true;
}

void HotkeyController::handleAction(const std::string& action) {
    if (handleBrushAction(action)) {
        return;
    }
    if (handleViewAndOverlayAction(action, view_settings_, selection_settings_,
                                   map_panel_, ingame_box_)) {
        if (action == Domain::Actions::SHOW_BROWSE_TILE &&
            view_settings_.show_browse_tile && on_focus_browse_tile_) {
            on_focus_browse_tile_();
        }
        return;
    }

    using namespace Domain::Actions;

    EditorSession* session = tab_manager_.getActiveSession();
    // Edit operations
    if (action == UNDO) {
        if (session && session->canUndo()) {
            session->undo();
        }
    } else if (action == REDO) {
        if (session && session->canRedo()) {
            session->redo();
        }
    } else if (action == CUT) {
        if (session && !session->getSelectionService().isEmpty()) {
            tab_manager_.getClipboard().cut(*session);
        }
    } else if (action == COPY) {
        if (session && !session->getSelectionService().isEmpty()) {
            tab_manager_.getClipboard().copy(*session);
        }
    } else if (action == PASTE) {
        if (session) {
            tab_manager_.getClipboard().paste(*session);
        }
    } else if (action == PASTE_REPLACE) {
        // Ctrl+Shift+V - paste with replace mode (clears destination tiles)
        if (session) {
            const auto& tiles = tab_manager_.getClipboard().getBuffer().getTiles();
            session->startPaste(tiles, true,
                                tab_manager_.getClipboard().getBuffer().getZonePayload());
        }
    } else if (action == DELETE_SEL) {
        if (session && !session->getSelectionService().isEmpty()) {
            session->deleteSelection();
        }
    } else if (action == SAVE) {
        if (on_save_) on_save_();
    }
    // Selection: Escape clears 1 layer per press:
    // TeleportPick -> ActiveGesture -> Paste -> TownTemplePick -> MagicWandToggle
    // -> Selection -> Bucket -> SearchPulse.
    else if (action == DESELECT) {
        if (teleport_pick_hooks_.is_picking && teleport_pick_hooks_.is_picking()) {
            if (teleport_pick_hooks_.cancel) {
                teleport_pick_hooks_.cancel();
            }
            return;
        }
        const bool has_active_gesture =
            map_panel_ && map_panel_->hasActiveInteraction();
        bool handled = false;
        if (mode_coordinator_) {
            handled = mode_coordinator_->unwindEscapeLayer(has_active_gesture);
        }
        if (!handled && !has_active_gesture && session &&
            session->getSearchPulseTarget().active) {
            session->dismissSearchCanvasPulse();
        }
    }
    // File operations
    else if (action == NEW_MAP) {
        if (on_new_map_) on_new_map_();
    } else if (action == OPEN_MAP) {
        if (on_open_map_) on_open_map_();
    } else if (action == SAVE_AS) {
        if (on_save_as_map_) on_save_as_map_();
    } else if (action == CLOSE_MAP) {
        if (on_close_map_) on_close_map_();
    }
    // Map menu
    else if (action == EDIT_TOWNS) {
        if (on_edit_towns_) on_edit_towns_();
    } else if (action == MAP_PROPERTIES) {
        if (on_map_properties_) on_map_properties_();
    }
    // Search & Navigation
    else if (action == FIND_ITEM) {
        if (on_find_item_) on_find_item_();
    } else if (action == JUMP_TO_ITEM) {
        if (on_jump_to_item_) on_jump_to_item_();
    } else if (action == REPLACE_ITEMS) {
        if (on_replace_items_) on_replace_items_();
    }
    // Palette switching
    else if (action == PALETTE_HOUSE) {
        if (on_open_hardcoded_palette_) on_open_hardcoded_palette_("hardcoded:house");
    } else if (action == PALETTE_WAYPOINT) {
        if (on_open_hardcoded_palette_) on_open_hardcoded_palette_("hardcoded:waypoint");
    } else if (action == PALETTE_TOWN) {
        if (on_open_hardcoded_palette_) on_open_hardcoded_palette_("hardcoded:town");
    }
}

} // namespace AppLogic
} // namespace MapEditor
