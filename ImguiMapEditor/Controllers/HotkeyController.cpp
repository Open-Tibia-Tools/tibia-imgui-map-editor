#include "HotkeyController.h"
// glad must be included before GLFW
#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include "Application/MapTabManager.h"
#include "Application/Selection/SelectionActions.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/RawBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/HotkeyActionIds.h"
#include "Domain/Item.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Tile.h"
#include "Presentation/NotificationHelper.h"
#include "Services/BookmarkSlotService.h"
#include "Services/ConfigService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/IngameBoxWindow.h"
#include <cmath>
#include <imgui.h>
#include <optional>
#include <spdlog/spdlog.h>
#include <string_view>
#include <vector>

namespace MapEditor {
namespace AppLogic {

namespace {

constexpr std::string_view kBrushToggleSelectionAction{"BRUSH_TOGGLE_SELECTION_TOOL"};
constexpr std::string_view kBrushRestoreAction{"BRUSH_RESTORE_LAST"};
constexpr std::string_view kBrushVariationPrevAction{"BRUSH_VARIATION_PREV"};
constexpr std::string_view kBrushVariationNextAction{"BRUSH_VARIATION_NEXT"};
constexpr std::string_view kToggleAutoborderAction{"TOGGLE_AUTOBORDER"};
constexpr std::string_view kFloodFillGroundAction{"FLOOD_FILL_GROUND"};
constexpr std::string_view kBrushSlotPrefix{"BRUSH_SLOT_"};
constexpr std::string_view kBrushStoreSlotPrefix{"BRUSH_STORE_SLOT_"};
constexpr std::string_view kBrushSizeIncAction{"BRUSH_SIZE_INC"};
constexpr std::string_view kBrushSizeDecAction{"BRUSH_SIZE_DEC"};
constexpr std::string_view kBrushSizeIncAltAction{"BRUSH_SIZE_INC_ALT"};
constexpr std::string_view kBrushSizeDecAltAction{"BRUSH_SIZE_DEC_ALT"};

std::optional<size_t> parseBrushSlotIndex(std::string_view action,
                                          std::string_view prefix) {
    if (!action.starts_with(prefix) || action.size() != prefix.size() + 1) {
        return std::nullopt;
    }

    const char slot_char = action.back();
    if (slot_char < '0' || slot_char > '9') {
        return std::nullopt;
    }

    return static_cast<size_t>(slot_char - '0');
}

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

Domain::Position resolvePasteTargetPos(const UI::MapPanel *map_panel,
                                       const EditorSession &session) {
    if (map_panel) {
        return map_panel->getCameraCenter();
    }
    const auto &view = session.getViewState();
    return Domain::Position{
        static_cast<int32_t>(std::floor(view.camera_x)),
        static_cast<int32_t>(std::floor(view.camera_y)),
        static_cast<int16_t>(view.current_floor),
    };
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
    // Only process in editor mode
    if (!editor_active) {
        return;
    }

    if (ImGui::GetCurrentContext() != nullptr) {
        const ImGuiIO& io = ImGui::GetIO();

        // Block all editor hotkeys while typing in text inputs, interacting with
        // an active widget, or when any modal dialog / popup / menu is open.
        if (io.WantTextInput || io.WantCaptureKeyboard ||
            ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup)) {
            return;
        }

        // When keyboard navigation focus is visible in a non-modal panel, let
        // ImGui handle navigation and activation keys without triggering hotkeys
        // (except Escape when cancelling active TownTempleBrush or Bucket mode).
        const bool cancel_special_mode =
            (key == GLFW_KEY_ESCAPE) &&
            ((brush_controller_ &&
              (brush_controller_->isCurrentBrush(brush_controller_->getTownTempleBrush()) ||
               brush_controller_->isBucketModeActive())) ||
             (map_panel_ && map_panel_->isMagicWandToggleActive()));
        if (io.NavVisible && isImGuiNavControlKey(key, mods) && !cancel_special_mode) {
            return;
        }
    }

    constexpr int kPrimaryMods = GLFW_MOD_SHIFT | GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER;
    const int primary_mods = mods & kPrimaryMods;
    if ((key == GLFW_KEY_Z || key == GLFW_KEY_X) && primary_mods == GLFW_MOD_SHIFT &&
        brush_controller_ && brush_controller_->getCurrentBrush() &&
        brush_controller_->getCurrentBrush()->getType() == Brushes::BrushType::Doodad) {
        auto *session = tab_manager_.getActiveSession();
        if (!session || session->getSelectionService().isEmpty()) {
            brush_controller_->cycleDoodadVariantInPlace(key == GLFW_KEY_Z ? -1 : 1);
            return;
        }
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
                      binding->action_id == kFloodFillGroundAction)) {
        return;
    }
    handleAction(binding->action_id);
}

bool HotkeyController::handleBrushAction(std::string_view action) {
    if (action == kBrushVariationPrevAction) {
        return handleRotationOrVariation(true);
    }

    if (action == kBrushVariationNextAction) {
        return handleRotationOrVariation(false);
    }

    if (!brush_controller_) {
        return false;
    }

    if (action == kBrushToggleSelectionAction) {
        brush_controller_->toggleSelectionTool();
        return true;
    }
    if (action == kBrushRestoreAction) {
        brush_controller_->restoreLastBrush();
        return true;
    }
    if (action == kToggleAutoborderAction) {
        brush_controller_->toggleAutoBorder();
        return true;
    }
    if (action == kFloodFillGroundAction) {
        if (selection_settings_ && selection_settings_->tool_shortcuts_press_to_hold) {
            return true;
        }
        if (map_panel_) {
            map_panel_->cancelMagicWandToggle();
        }
        if (brush_controller_->isCurrentBrush(brush_controller_->getTownTempleBrush())) {
            return true;
        }
        if (!brush_controller_->hasBrush() && !brush_controller_->canRestoreLastBrush()) {
            Presentation::showInfo("Select a brush first to use Bucket Fill.");
            return true;
        }
        brush_controller_->toggleBucketMode(true);
        return true;
    }
    if (action == kBrushSizeIncAction || action == kBrushSizeIncAltAction) {
        brush_controller_->stepBrushSize(1);
        return true;
    }
    if (action == kBrushSizeDecAction || action == kBrushSizeDecAltAction) {
        brush_controller_->stepBrushSize(-1);
        return true;
    }
    if (const auto slot = parseBrushSlotIndex(action, kBrushSlotPrefix)) {
        return handleBookmarkRecall(*slot);
    }
    if (const auto slot = parseBrushSlotIndex(action, kBrushStoreSlotPrefix)) {
        return handleBookmarkStore(*slot);
    }
    return false;
}

bool HotkeyController::handleBookmarkStore(size_t slot) {
    if (brush_controller_ && brush_controller_->hasBrush()) {
        brush_controller_->storeBrushSlot(slot);
        if (bookmark_slots_) {
            const auto *brush = brush_controller_->getCurrentBrush();
            if (const auto *raw = dynamic_cast<const Brushes::RawBrush *>(brush)) {
                bookmark_slots_->setRawItem(slot, static_cast<uint16_t>(raw->getItemId()));
            } else if (brush) {
                bookmark_slots_->setBrush(slot, brush->getName());
            }
            if (config_service_) {
                bookmark_slots_->saveToConfig(*config_service_);
                config_service_->save();
            }
        }
        return true;
    }
    if (bookmark_slots_ && map_panel_) {
        bookmark_slots_->setPosition(slot, map_panel_->getCameraCenter());
        if (config_service_) {
            bookmark_slots_->saveToConfig(*config_service_);
            config_service_->save();
        }
        return true;
    }
    return false;
}

bool HotkeyController::handleBookmarkRecall(size_t slot) {
    if (bookmark_slots_) {
        const auto &entry = bookmark_slots_->get(slot);
        if (entry.kind == Services::BookmarkSlot::Kind::Position) {
            if (brush_controller_) {
                brush_controller_->clearBrush();
            }
            if (map_panel_) {
                map_panel_->setCameraCenter(entry.position);
            }
            view_settings_.current_floor = entry.position.z;
            return true;
        }
        if (entry.kind == Services::BookmarkSlot::Kind::RawItem &&
            brush_controller_) {
            if (auto *reg = const_cast<Brushes::BrushRegistry *>(
                    brush_controller_->getBrushRegistry())) {
                if (auto *rb = reg->getOrCreateRAWBrush(entry.raw_item_id)) {
                    brush_controller_->setBrush(rb);
                    return true;
                }
            }
        }
        if (entry.kind == Services::BookmarkSlot::Kind::Brush &&
            brush_controller_) {
            if (brush_controller_->recallBrushSlot(slot)) {
                return true;
            }
            if (const auto *reg = brush_controller_->getBrushRegistry()) {
                if (auto *b = reg->getBrush(entry.brush_name)) {
                    brush_controller_->setBrush(b);
                    return true;
                }
            }
        }
    }
    return brush_controller_ ? brush_controller_->recallBrushSlot(slot) : false;
}

bool HotkeyController::handleRotationOrVariation(bool backwards) {
    auto *session = tab_manager_.getActiveSession();
    if (session && !session->getSelectionService().isEmpty()) {
        SelectionActions::rotateSelection(*session, !backwards);
        return true;
    }

    if (brush_controller_ && brush_controller_->stepPreviewSeed(backwards ? -1 : 1)) {
        return true;
    }

    if (brush_controller_ && brush_controller_->hasBrush()) {
        if (const auto *brush = brush_controller_->getCurrentBrush();
            brush && (brush->supportsUnboundedVariation() ||
                      brush->getMaxVariation() > 1)) {
            brush_controller_->cycleBrushVariation(backwards ? -1 : 1);
            return true;
        }
    }

    if (map_panel_ && map_panel_->isViewportHovered() && brush_controller_) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const auto pos = map_panel_->screenToTile({mouse.x, mouse.y});
        if (brush_controller_->rotateItemAt(pos, nullptr, backwards) &&
            !brush_controller_->usesPreciseMutationNotifications() && session) {
            const Domain::Position pos_list[1] = {pos};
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
            const Domain::Position target_pos =
                resolvePasteTargetPos(map_panel_, *session);
            tab_manager_.getClipboard().paste(*session, target_pos);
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
    // Selection: Escape clears 1 layer per press (Modal -> TownTemple -> Selection Mask -> Bucket).
    else if (action == DESELECT) {
        if ((session && session->isPasting()) ||
            (map_panel_ && map_panel_->hasActiveInteraction())) {
            return;
        }
        if (brush_controller_ && brush_controller_->cancelTownTempleMode()) {
            return;
        }
        if (map_panel_ && map_panel_->cancelMagicWandToggle()) {
            return;
        }
        if (session && !session->getSelectionService().isEmpty()) {
            session->clearSelection();
        } else if (brush_controller_ && brush_controller_->isBucketModeActive()) {
            brush_controller_->cancelBucketMode();
        }
    }
    // Search
    else if (action == ADVANCED_SEARCH) {
        if (on_advanced_search_) on_advanced_search_();
    } else if (action == QUICK_SEARCH) {
        if (on_quick_search_) on_quick_search_();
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
