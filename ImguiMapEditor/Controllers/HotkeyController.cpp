#include "HotkeyController.h"

#include "Brushes/BrushController.h"
#include "Core/ICanvasModeService.h"
#include "Core/IEditorSessionView.h"
#include "Core/ISessionTabProvider.h"
#include "Core/KeyCodeMagicEnum.h"
#include "Core/KeyCodes.h"
#include "Domain/HotkeyActionIds.h"
#include "Domain/Search/SearchSessionState.h"
#include "Domain/SelectionSettings.h"
#include "Services/ClipboardService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/Selection/SelectionActions.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewOverlayActionTable.h"
#include "UI/Core/ImGuiKeyMap.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/IngameBoxWindow.h"
#include <algorithm>
#include <array>
#include <imgui.h>
#include <imgui_internal.h>
#include <optional>
#include <spdlog/spdlog.h>
#include <string_view>

namespace MapEditor {
namespace AppLogic {

namespace {

[[nodiscard]] std::optional<uint8_t>
resolveMapCardDigit(Core::KeyCode key) noexcept {
    using Core::KeyCode;
    switch (key) {
    case KeyCode::Num0: case KeyCode::KP0: return uint8_t{0};
    case KeyCode::Num1: case KeyCode::KP1: return uint8_t{1};
    case KeyCode::Num2: case KeyCode::KP2: return uint8_t{2};
    case KeyCode::Num3: case KeyCode::KP3: return uint8_t{3};
    case KeyCode::Num4: case KeyCode::KP4: return uint8_t{4};
    case KeyCode::Num5: case KeyCode::KP5: return uint8_t{5};
    case KeyCode::Num6: case KeyCode::KP6: return uint8_t{6};
    case KeyCode::Num7: case KeyCode::KP7: return uint8_t{7};
    case KeyCode::Num8: case KeyCode::KP8: return uint8_t{8};
    case KeyCode::Num9: case KeyCode::KP9: return uint8_t{9};
    default: return std::nullopt;
    }
}

bool isFloatingDialogFocused() noexcept {
    ImGuiContext *g = ImGui::GetCurrentContext();
    if (!g || !g->NavWindow || !g->NavWindow->RootWindow) {
        return false;
    }
    const ImGuiWindow *root = g->NavWindow->RootWindow;
    if ((root->Flags & ImGuiWindowFlags_DockNodeHost) != 0 ||
        root->DockIsActive) {
        return false;
    }
    if (root->Name != nullptr &&
        std::string_view(root->Name).find("###MapSession") !=
            std::string_view::npos) {
        return false;
    }
    return (root->Flags & ImGuiWindowFlags_NoDocking) != 0;
}

bool isImGuiNavControlKey(Core::KeyCode key, Core::KeyMod mods) {
    if (Core::hasAnyMod(mods, Core::KeyMod::Control | Core::KeyMod::Alt)) {
        return false;
    }

    switch (key) {
    case Core::KeyCode::Space:
    case Core::KeyCode::Enter:
    case Core::KeyCode::KPEnter:
    case Core::KeyCode::Escape:
    case Core::KeyCode::Tab:
    case Core::KeyCode::Up:
    case Core::KeyCode::Down:
    case Core::KeyCode::Left:
    case Core::KeyCode::Right:
    case Core::KeyCode::PageUp:
    case Core::KeyCode::PageDown:
    case Core::KeyCode::Home:
    case Core::KeyCode::End:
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
        if (map_panel) {
            map_panel->zoomIn();
        } else {
            view_settings.zoomIn();
        }
    } else if (action == ZOOM_OUT) {
        if (map_panel) {
            map_panel->zoomOut();
        } else {
            view_settings.zoomOut();
        }
    } else if (action == ZOOM_RESET) {
        if (map_panel) {
            map_panel->zoomReset();
        } else {
            view_settings.zoomReset();
        }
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
    } else if (Services::handleViewOverlayToggleAction(action, view_settings)) {
        return true;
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
    } else if (action == FLOOR_UP) {
        if (map_panel) {
            map_panel->floorUp();
        } else {
            view_settings.floorUp();
        }
    } else if (action == FLOOR_DOWN) {
        if (map_panel) {
            map_panel->floorDown();
        } else {
            view_settings.floorDown();
        }
    } else if (action == SHOW_TECHNICAL_ITEMS) {
        view_settings.show_technical_items =
            !view_settings.show_technical_items;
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
                                   Core::ISessionTabProvider& tab_manager)
    : registry_(registry)
    , view_settings_(view_settings)
    , map_panel_(map_panel)
    , ingame_box_(ingame_box)
    , tab_manager_(tab_manager)
{
}

uint8_t HotkeyController::getMaxMapCardSlot() const noexcept {
    if (!map_panel_) {
        return Core::Tooltips::BuiltinMapCardSlots::kTowns;
    }
    uint8_t max_slot = Core::Tooltips::kMinMapCardSlot;
    for (const auto& desc : map_panel_->getRegisteredMapCardSlots()) {
        max_slot = std::max(max_slot, desc.slot);
    }
    return std::clamp(max_slot, Core::Tooltips::kMinMapCardSlot,
                      Core::Tooltips::kMaxMapCardSlot);
}

void HotkeyController::applyMapCardChordResult(
    const Core::Tooltips::MapCardChordResult& res, double now_sec) {
    if (res.toggle_master) {
        view_settings_.show_tooltips = !view_settings_.show_tooltips;
    }
    for (uint8_t i = 0u; i < res.toggled_count; ++i) {
        const uint8_t slot = res.toggled_slots[i];
        const bool enabled = view_settings_.map_card_filters.toggleSlot(slot);
        if (enabled && !view_settings_.show_tooltips) {
            view_settings_.show_tooltips = true;
        }
        map_card_chord_.recordLastToggle(slot, enabled, now_sec);
    }
}

void HotkeyController::processImGuiInput(bool editor_active) {
    if (ImGui::GetCurrentContext() == nullptr) {
        return;
    }

    const double now_sec = ImGui::GetTime();
    if (map_panel_) {
        if (const auto clicked_slot =
                map_panel_->consumeMapCardHudClickedSlot()) {
            map_card_chord_.recordHudClick(*clicked_slot);
        }
    }
    const ImGuiIO& io = ImGui::GetIO();
    const bool picking_teleport =
        teleport_pick_hooks_.is_picking && teleport_pick_hooks_.is_picking();
    const bool chord_held = map_card_chord_.isTriggerHeld();
    const bool blocked =
        !editor_active || canvas_hotkeys_blocked_ || io.WantTextInput ||
        (io.WantCaptureKeyboard && !picking_teleport && !chord_held) ||
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId |
                                        ImGuiPopupFlags_AnyPopupLevel);

    if (blocked) {
        if (map_card_chord_.isTriggerHeld()) {
            map_card_chord_.cancel();
        }
        if (map_panel_) {
            map_panel_->setMapCardChordHudState(
                map_card_chord_.buildHudState(now_sec));
        }
        return;
    }

    const Core::KeyMod mods = UI::readImGuiMods(io);
    const Core::KeyMod primary_mods = mods & Core::kPrimaryMods;

    Core::KeyCode trigger_key = Core::KeyCode::None;
    Core::KeyMod trigger_mods = Core::KeyMod::None;
    bool chord_supported = false;
    if (const auto* tooltip_binding =
            registry_.findByAction(std::string(Domain::Actions::SHOW_TOOLTIPS));
        tooltip_binding && !tooltip_binding->is_mouse &&
        tooltip_binding->key != Core::KeyCode::None &&
        (tooltip_binding->mods & Core::kPrimaryMods) == Core::KeyMod::None) {
        trigger_key = tooltip_binding->key;
        trigger_mods = Core::KeyMod::None;
        chord_supported = true;
    }
    if (!chord_supported && map_card_chord_.isTriggerHeld()) {
        map_card_chord_.cancel();
    }

    const ImGuiKey trigger_im_key =
        chord_supported ? UI::toImGuiKey(trigger_key) : ImGuiKey_None;
    const bool trigger_down =
        (trigger_im_key != ImGuiKey_None) && ImGui::IsKeyDown(trigger_im_key);
    const bool trigger_pressed = (trigger_im_key != ImGuiKey_None) &&
                                 ImGui::IsKeyPressed(trigger_im_key, false);
    const uint8_t max_slot = getMaxMapCardSlot();

    if (trigger_down && primary_mods != Core::KeyMod::None &&
        map_card_chord_.isTriggerHeld()) {
        // Modifier engaged mid-hold: cancel without firing stray master toggle.
        map_card_chord_.cancel();
    } else if (trigger_down &&
               (map_card_chord_.isTriggerHeld() ||
                (trigger_pressed && primary_mods == Core::KeyMod::None))) {
        map_card_chord_.onTriggerDown(now_sec);
        constexpr std::array<Core::KeyCode, 20> kDigitKeys{{
            Core::KeyCode::Num0, Core::KeyCode::Num1, Core::KeyCode::Num2,
            Core::KeyCode::Num3, Core::KeyCode::Num4, Core::KeyCode::Num5,
            Core::KeyCode::Num6, Core::KeyCode::Num7, Core::KeyCode::Num8,
            Core::KeyCode::Num9, Core::KeyCode::KP0,  Core::KeyCode::KP1,
            Core::KeyCode::KP2,  Core::KeyCode::KP3,  Core::KeyCode::KP4,
            Core::KeyCode::KP5,  Core::KeyCode::KP6,  Core::KeyCode::KP7,
            Core::KeyCode::KP8,  Core::KeyCode::KP9,
        }};
        for (const Core::KeyCode dk : kDigitKeys) {
            const ImGuiKey im_dk = UI::toImGuiKey(dk);
            if (im_dk != ImGuiKey_None && ImGui::IsKeyPressed(im_dk, false)) {
                if (const auto digit = resolveMapCardDigit(dk)) {
                    applyMapCardChordResult(
                        map_card_chord_.onDigitPressed(*digit, max_slot, now_sec),
                        now_sec);
                }
            }
        }
        applyMapCardChordResult(map_card_chord_.onTick(now_sec), now_sec);
    } else if (!trigger_down && map_card_chord_.isTriggerHeld()) {
        applyMapCardChordResult(map_card_chord_.onTriggerUp(now_sec), now_sec);
    }

    if (map_panel_) {
        map_panel_->setMapCardChordHudState(
            map_card_chord_.buildHudState(now_sec));
    }

    const bool suppress_chord_digits = map_card_chord_.isTriggerHeld();
    for (const Core::KeyCode key : magic_enum::enum_values<Core::KeyCode>()) {
        if (key == Core::KeyCode::None || Core::isModifierKey(key)) {
            continue;
        }
        if (chord_supported && key == trigger_key &&
            primary_mods == Core::KeyMod::None) {
            continue;
        }
        if (suppress_chord_digits && resolveMapCardDigit(key).has_value()) {
            continue;
        }
        const ImGuiKey im_key = UI::toImGuiKey(key);
        if (im_key == ImGuiKey_None) {
            continue;
        }
        const bool initial_press = ImGui::IsKeyPressed(im_key, false);
        const bool any_press = initial_press || ImGui::IsKeyPressed(im_key, true);
        if (!any_press) {
            continue;
        }
        processKey(key, mods, editor_active, !initial_press);
    }
}

void HotkeyController::processKey(Core::KeyCode key, Core::KeyMod mods,
                                  bool editor_active, bool is_repeat) {
    // Only process in editor mode, and never while a non-modal tool UI
    // (such as the Replace Tool or OKLab Tuning dialog) owns keyboard focus.
    if (!editor_active || canvas_hotkeys_blocked_ || key == Core::KeyCode::None) {
        return;
    }

    const Core::KeyMod primary_mods = mods & Core::kPrimaryMods;

    const bool picking_teleport =
        teleport_pick_hooks_.is_picking && teleport_pick_hooks_.is_picking();

    if (ImGui::GetCurrentContext() != nullptr) {
        const ImGuiIO& io = ImGui::GetIO();

        const bool teleport_nav_key =
            picking_teleport &&
            (key == Core::KeyCode::Escape || key == Core::KeyCode::PageUp ||
             key == Core::KeyCode::PageDown);

        // Block all editor hotkeys while typing in text inputs, interacting with
        // an active widget, or when any modal dialog / popup / menu is open.
        if (io.WantTextInput ||
            (io.WantCaptureKeyboard && !teleport_nav_key) ||
            ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup)) {
            return;
        }
        if (key == Core::KeyCode::Escape && !picking_teleport &&
            isFloatingDialogFocused()) {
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
            ((key == Core::KeyCode::Escape) &&
             ((mode_coordinator_ && mode_coordinator_->hasCancelableOverride()) ||
              has_search_pulse)) ||
            (key == Core::KeyCode::Space && primary_mods == Core::KeyMod::None &&
             mode_coordinator_ && mode_coordinator_->isMagicWandToggled());
        if (io.NavVisible && isImGuiNavControlKey(key, mods) && !cancel_special_mode) {
            return;
        }
    }

    if ((key == Core::KeyCode::Z || key == Core::KeyCode::X) &&
        primary_mods == Core::KeyMod::Shift &&
        brush_controller_ && brush_controller_->isPaintMode()) {
        if (const auto* paint_brush = brush_controller_->getActivePaintBrush();
            paint_brush && paint_brush->getType() == Brushes::BrushType::Doodad) {
            brush_controller_->cycleDoodadVariantInPlace(key == Core::KeyCode::Z ? -1 : 1);
            return;
        }
    }
    if (key == Core::KeyCode::Space &&
        Core::hasMod(primary_mods, Core::KeyMod::Control)) {
        return;
    }

    // Look up action by key combination
    const auto* binding = registry_.findByKey(key, mods);
    if (!binding) {
        return;  // No binding for this key
    }

    spdlog::debug("[HOTKEY] Action: {}, Key: {}, Mods: {}",
                  binding->action_id, static_cast<int32_t>(key),
                  Core::toMask(mods));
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
                spdlog::info("Select a brush first to use Bucket Fill.");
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

    Core::IEditorSessionView* session = tab_manager_.getActiveSession();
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
            if (auto* clipboard = tab_manager_.getClipboardService()) {
                clipboard->cut(*session);
            }
        }
    } else if (action == COPY) {
        if (session && !session->getSelectionService().isEmpty()) {
            if (auto* clipboard = tab_manager_.getClipboardService()) {
                clipboard->copy(*session);
            }
        }
    } else if (action == PASTE) {
        if (session) {
            if (auto* clipboard = tab_manager_.getClipboardService()) {
                clipboard->paste(*session);
            }
        }
    } else if (action == PASTE_REPLACE) {
        // Ctrl+Shift+V - paste with replace mode (clears destination tiles)
        if (session) {
            if (auto* clipboard = tab_manager_.getClipboardService()) {
                const auto& tiles = clipboard->getBuffer().getTiles();
                session->startPaste(tiles, true,
                                    clipboard->getBuffer().getZonePayload());
            }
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
