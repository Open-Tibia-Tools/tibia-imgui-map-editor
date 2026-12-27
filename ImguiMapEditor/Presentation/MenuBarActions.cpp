#include "Presentation/MenuBar.h"

#include <array>
#include <format>
#include <string>
#include <utility>

#include "Application/MapTabManager.h"
#include "Core/UiAnimationMode.h"
#include "Domain/ChunkedMap.h"
#include "Domain/HotkeyActionIds.h"
#include "Domain/SelectionMode.h"
#include "Services/AppSettings.h"
#include "Services/BrushSettingsService.h"
#include "UI/Map/MapPanel.h"

namespace MapEditor {
namespace Presentation {

void MenuBar::registerActions() {
    using namespace Domain::Actions;
    using Scope = Domain::SelectionFloorScope;

    auto hasSession = [this]() { return hasActiveSession(); };
    auto hasAnyTabs = [this]() { return tab_manager_ && tab_manager_->getTabCount() > 0; };
    auto hasSelection = [this]() {
        auto* s = tab_manager_ ? tab_manager_->getActiveSession() : nullptr;
        return s && !s->getSelectionService().isEmpty();
    };

    auto bindAction = [this](const char* id, std::function<void()> execute,
                             std::function<bool()> is_enabled = {},
                             const char* hotkey_id = nullptr) {
        actions_[id] = MenuActionBinding{
            .execute = std::move(execute),
            .is_enabled = std::move(is_enabled),
            .is_checked = {},
            .hotkey_action_id = hotkey_id,
        };
    };

    auto bindCallback = [&](const char* id, ActionCallback& cb,
                            std::function<bool()> is_enabled = {},
                            const char* hotkey_id = nullptr) {
        bindAction(id, [&cb]() { if (cb) cb(); }, std::move(is_enabled), hotkey_id);
    };

    auto bindToggle = [this](const char* id, bool* flag,
                             const char* hotkey_id = nullptr,
                             std::function<bool()> is_enabled = {}) {
        actions_[id] = MenuActionBinding{
            .execute = [flag]() { *flag = !*flag; },
            .is_enabled = std::move(is_enabled),
            .is_checked = [flag]() { return *flag; },
            .hotkey_action_id = hotkey_id,
        };
    };

    auto bindRadio = [this](const char* id, std::function<void()> execute,
                            std::function<bool()> is_checked,
                            std::function<bool()> is_enabled = {}) {
        actions_[id] = MenuActionBinding{
            .execute = std::move(execute),
            .is_enabled = std::move(is_enabled),
            .is_checked = std::move(is_checked),
            .hotkey_action_id = nullptr,
        };
    };

    // === File ===
    bindCallback("NEW", on_new_map_, {}, NEW_MAP);
    bindCallback("OPEN", on_open_map_, {}, OPEN_MAP);
    bindCallback("OPEN_SEC_MAP", on_open_sec_map_);
    bindCallback("SAVE", on_save_map_, hasSession, SAVE);
    bindCallback("SAVE_AS", on_save_as_map_, hasSession, SAVE_AS);
    bindCallback("CLOSE", on_close_map_, hasSession, CLOSE_MAP);
    bindCallback("CLOSE_ALL", on_close_all_, hasAnyTabs);
    bindAction("SWITCH_CLIENT", [this]() {
        if (on_switch_client_) {
            on_switch_client_();
        } else if (on_close_all_) {
            on_close_all_();
        }
    });
    bindCallback("IMPORT_MAP", on_import_map_, hasSession);
    bindCallback("IMPORT_MONSTERS", on_import_monsters_, hasSession);
    bindCallback("EXPORT_MINIMAP", on_export_minimap_, hasSession);
    bindCallback("PREFERENCES", on_preferences_);
    bindCallback("CLIENT_CONFIG", on_client_config_);
    bindCallback("EXIT", on_quit_);

    // === Edit ===
    bindAction("UNDO", [this]() {
        if (auto* s = tab_manager_ ? tab_manager_->getActiveSession() : nullptr) {
            s->undo();
        }
    }, [this]() {
        auto* s = tab_manager_ ? tab_manager_->getActiveSession() : nullptr;
        return s && s->canUndo();
    }, UNDO);

    bindAction("REDO", [this]() {
        if (auto* s = tab_manager_ ? tab_manager_->getActiveSession() : nullptr) {
            s->redo();
        }
    }, [this]() {
        auto* s = tab_manager_ ? tab_manager_->getActiveSession() : nullptr;
        return s && s->canRedo();
    }, REDO);

    actions_["AUTOMAGIC"] = MenuActionBinding{
        .execute = [this]() {
            if (brush_settings_) {
                brush_settings_->toggleAutoBorder();
            }
        },
        .is_enabled = [this]() { return brush_settings_ != nullptr; },
        .is_checked = [this]() { return brush_settings_ && brush_settings_->getAutoBorder(); },
        .hotkey_action_id = TOGGLE_AUTOBORDER,
    };

    bindCallback("CLEAR_INVALID_HOUSES", on_clear_invalid_houses_, hasSession);
    bindCallback("BORDERIZE_MAP", on_borderize_map_, hasSession);
    bindCallback("RANDOMIZE_MAP", on_randomize_map_, hasSession);
    bindCallback("REPLACE_ITEMS", on_replace_items_, hasSession, REPLACE_ITEMS);

    bindAction("CUT", [this]() {
        if (auto* s = tab_manager_ ? tab_manager_->getActiveSession() : nullptr) {
            tab_manager_->getClipboard().cut(*s);
        }
    }, hasSelection, CUT);

    bindAction("COPY", [this]() {
        if (auto* s = tab_manager_ ? tab_manager_->getActiveSession() : nullptr) {
            tab_manager_->getClipboard().copy(*s);
        }
    }, hasSelection, COPY);

    bindAction("PASTE", [this]() {
        if (auto* s = tab_manager_ ? tab_manager_->getActiveSession() : nullptr) {
            tab_manager_->getClipboard().paste(*s);
        }
    }, [this]() {
        return tab_manager_ && tab_manager_->getClipboard().canPaste();
    }, PASTE);

    bindAction("CLEAR_SELECTION", [this]() {
        if (auto* s = tab_manager_ ? tab_manager_->getActiveSession() : nullptr) {
            s->clearSelection();
        }
    }, hasSelection, DESELECT);

    bindAction("DELETE_SELECTION", [this]() {
        if (auto* s = tab_manager_ ? tab_manager_->getActiveSession() : nullptr) {
            s->deleteSelection();
        }
    }, hasSelection, DELETE_SEL);

    // === Editor ===
    bindAction("ZOOM_IN", [this]() { view_settings_.zoomIn(); }, {}, ZOOM_IN);
    bindAction("ZOOM_OUT", [this]() { view_settings_.zoomOut(); }, {}, ZOOM_OUT);
    bindAction("ZOOM_NORMAL", [this]() { view_settings_.zoomReset(); }, {}, ZOOM_RESET);

    // === Search ===
    using SearchCategory = Domain::Search::SearchCategory;
    using SearchScope = Domain::Search::SearchScope;
    using FindItemDefaultAction = Domain::Search::FindItemDefaultAction;

    bindAction("FIND_ITEM", [this]() {
        if (on_find_item_) {
            on_find_item_(SearchScope::Map, FindItemDefaultAction::SearchMap);
        }
    }, hasSession, FIND_ITEM);

    constexpr std::array<std::pair<const char*, SearchCategory>, 9> kMapSearchActions{{
        {"SEARCH_ON_MAP_UNIQUE", SearchCategory::UniqueId},
        {"SEARCH_ON_MAP_ACTION", SearchCategory::ActionId},
        {"SEARCH_ON_MAP_CONTAINER", SearchCategory::Container},
        {"SEARCH_ON_MAP_WRITEABLE", SearchCategory::Writeable},
        {"SEARCH_ON_MAP_TELEPORT", SearchCategory::Teleport},
        {"SEARCH_ON_MAP_CREATURE", SearchCategory::Creature},
        {"SEARCH_ON_MAP_PICKUPABLE", SearchCategory::Pickupable},
        {"SEARCH_ON_MAP_MISSING_GROUND", SearchCategory::MissingGround},
        {"SEARCH_ON_MAP_EVERYTHING", SearchCategory::Everything},
    }};
    for (const auto& [action_id, category] : kMapSearchActions) {
        bindAction(action_id, [this, category]() {
            if (on_search_category_) {
                on_search_category_(category, SearchScope::Map);
            }
        }, hasSession);
    }

    // === Map ===
    bindCallback("EDIT_TOWNS", on_edit_towns_, hasSession, EDIT_TOWNS);
    bindCallback("MAP_CLEANUP", on_clean_invalid_items_, hasSession);
    bindCallback("MAP_CLEAN_INVALID_ZONES", on_clean_invalid_zones_, hasSession);
    bindCallback("MAP_PROPERTIES", on_map_properties_, hasSession, MAP_PROPERTIES);
    bindCallback("MAP_VALIDATE_SPAWNS", on_validate_spawns_, hasSession);
    bindCallback("MAP_PARITY_VALIDATOR", on_parity_validator_, hasSession);
    bindCallback("CLEAN_HOUSE_ITEMS", on_clean_house_items_, hasSession);
    bindCallback("CONVERT_TO_SERVER_ID", on_convert_to_server_id_, hasSession);
    bindCallback("CONVERT_TO_CLIENT_ID", on_convert_to_client_id_, hasSession);
    bindToggle("HIGHLIGHT_INVALID_ITEMS", &view_settings_.show_invalid_items,
               nullptr, hasSession);

    // === Selection ===
    bindCallback("REPLACE_ON_SELECTION_ITEMS", on_replace_on_selection_, hasSelection);
    bindAction("SEARCH_ON_SELECTION_ITEM", [this]() {
        if (on_find_item_) {
            on_find_item_(SearchScope::Selection, FindItemDefaultAction::SelectItem);
        }
    }, hasSelection);

    constexpr std::array<std::pair<const char*, SearchCategory>, 9> kSelectionSearchActions{{
        {"SEARCH_ON_SELECTION_EVERYTHING", SearchCategory::Everything},
        {"SEARCH_ON_SELECTION_UNIQUE", SearchCategory::UniqueId},
        {"SEARCH_ON_SELECTION_ACTION", SearchCategory::ActionId},
        {"SEARCH_ON_SELECTION_CONTAINER", SearchCategory::Container},
        {"SEARCH_ON_SELECTION_WRITEABLE", SearchCategory::Writeable},
        {"SEARCH_ON_SELECTION_TELEPORT", SearchCategory::Teleport},
        {"SEARCH_ON_SELECTION_CREATURE", SearchCategory::Creature},
        {"SEARCH_ON_SELECTION_PICKUPABLE", SearchCategory::Pickupable},
        {"SEARCH_ON_SELECTION_MISSING_GROUND", SearchCategory::MissingGround},
    }};
    for (const auto& [action_id, category] : kSelectionSearchActions) {
        bindAction(action_id, [this, category]() {
            if (on_search_category_) {
                on_search_category_(category, SearchScope::Selection);
            }
        }, hasSelection);
    }

    auto syncAfterFloorVisibilityChange = [this]() {
        if (!view_settings_.show_all_floors) {
            selection_settings_.floor_scope = Scope::CurrentFloor;
        }
    };

    bindToggle("SELECT_MODE_COMPENSATE", &selection_settings_.compensated);
    bindToggle("BORDER_IS_GROUND", &selection_settings_.border_is_ground,
               nullptr,
               [this]() { return !selection_settings_.use_pixel_perfect; });
    bindRadio("SELECT_MODE_CURRENT",
              [this]() { selection_settings_.floor_scope = Scope::CurrentFloor; },
              [this]() { return selection_settings_.floor_scope == Scope::CurrentFloor; });
    bindRadio("SELECT_MODE_LOWER",
              [this]() { selection_settings_.floor_scope = Scope::AllFloors; },
              [this]() { return selection_settings_.floor_scope == Scope::AllFloors; },
              [this]() { return view_settings_.show_all_floors; });
    bindRadio("SELECT_MODE_VISIBLE",
              [this]() { selection_settings_.floor_scope = Scope::VisibleFloors; },
              [this]() { return selection_settings_.floor_scope == Scope::VisibleFloors; },
              [this]() { return view_settings_.show_all_floors; });
    bindRadio("SELECT_METHOD_STANDARD",
              [this]() { selection_settings_.use_pixel_perfect = false; },
              [this]() { return !selection_settings_.use_pixel_perfect; });
    bindRadio("SELECT_METHOD_PIXEL_PERFECT",
              [this]() { selection_settings_.use_pixel_perfect = true; },
              [this]() { return selection_settings_.use_pixel_perfect; });
    bindRadio("SELECT_MAGIC_WAND_VIEWPORT",
              [this]() {
                  selection_settings_.magic_wand_mode =
                      static_cast<int>(Domain::MagicWandMode::Viewport);
              },
              [this]() {
                  return selection_settings_.magic_wand_mode ==
                         static_cast<int>(Domain::MagicWandMode::Viewport);
              });
    bindRadio("SELECT_MAGIC_WAND_NEIGHBOUR",
              [this]() {
                  selection_settings_.magic_wand_mode =
                      static_cast<int>(Domain::MagicWandMode::Neighbour);
              },
              [this]() {
                  return selection_settings_.magic_wand_mode ==
                         static_cast<int>(Domain::MagicWandMode::Neighbour);
              });
    bindAction("BORDERIZE_SELECTION", [this]() {
        if (auto* s = tab_manager_ ? tab_manager_->getActiveSession() : nullptr) {
            s->borderizeSelection();
        }
    }, hasSelection);
    bindAction("RANDOMIZE_SELECTION", [this]() {
        if (auto* s = tab_manager_ ? tab_manager_->getActiveSession() : nullptr) {
            s->randomizeSelection();
        }
    }, hasSelection);
    bindAction("ROTATE_SELECTION", [this]() {
        if (auto* s = tab_manager_ ? tab_manager_->getActiveSession() : nullptr) {
            s->rotateSelection();
        }
    }, hasSelection, BRUSH_VARIATION_NEXT);
    bindAction("DESELECT", [this]() {
        if (auto* s = tab_manager_ ? tab_manager_->getActiveSession() : nullptr) {
            s->clearSelection();
        }
    }, hasSession, DESELECT);

    // === View ===
    actions_["SHOW_ALL_FLOORS"] = MenuActionBinding{
        .execute = [this, syncAfterFloorVisibilityChange]() {
            view_settings_.show_all_floors = !view_settings_.show_all_floors;
            syncAfterFloorVisibilityChange();
        },
        .is_enabled = {},
        .is_checked = [this]() { return view_settings_.show_all_floors; },
        .hotkey_action_id = SHOW_ALL_FLOORS,
    };
    auto bindFloorVisMode = [&](const char* id, Core::FloorVisibilityMode target_mode) {
        bindRadio(
            id,
            [this, target_mode, syncAfterFloorVisibilityChange]() {
                if (view_settings_.show_all_floors &&
                    view_settings_.floor_visibility_mode == target_mode) {
                    view_settings_.show_all_floors = false;
                } else {
                    view_settings_.show_all_floors = true;
                    view_settings_.floor_visibility_mode = target_mode;
                }
                syncAfterFloorVisibilityChange();
            },
            [this, target_mode]() {
                return view_settings_.show_all_floors &&
                       view_settings_.floor_visibility_mode == target_mode;
            });
    };
    bindFloorVisMode("SHOW_ALL_FLOORS_CLIENT",
                     Core::FloorVisibilityMode::ClientVisible);
    bindFloorVisMode("SHOW_ALL_FLOORS_ALL",
                     Core::FloorVisibilityMode::AllVisible);
    bindToggle("SHOW_AS_MINIMAP", &view_settings_.show_as_minimap, SHOW_AS_MINIMAP);
    bindToggle("SHOW_TOOLTIPS", &view_settings_.show_tooltips, SHOW_TOOLTIPS);
    bindToggle("SHOW_GRID", &view_settings_.show_grid, SHOW_GRID);
    bindToggle("GHOST_ITEMS", &view_settings_.ghost_items, GHOST_ITEMS);
    bindToggle("GHOST_HIGHER_FLOORS", &view_settings_.ghost_higher_floors, GHOST_HIGHER);
    bindToggle("SHOW_SHADE", &view_settings_.show_shade, SHOW_SHADE);
    bindToggle("GHOST_LOWER_FLOORS", &view_settings_.ghost_lower_floors, GHOST_LOWER);
    bindToggle("SHOW_WALL_OUTLINES", &view_settings_.show_wall_outline);
    bindToggle("USE_WALL_HOOK_FALLBACK", &view_settings_.use_wall_hook_fallback);
    bindToggle("INGAME_LIFO_TOP_ORDER_HINT", &view_settings_.lifo_equal_top_order_hint);

    // === Show ===
    bindToggle("SHOW_PREVIEW", &view_settings_.animate_items);
    bindToggle("SHOW_CREATURE_ANIMATION", &view_settings_.animate_creatures);
    auto bindUiAnim = [&](const char* id, UiAnimationMode mode) {
        bindRadio(id,
                  [this, mode]() {
                      if (app_settings_) {
                          app_settings_->uiAnimationMode = mode;
                      }
                  },
                  [this, mode]() { return app_settings_ && app_settings_->uiAnimationMode == mode; },
                  [this]() { return app_settings_ != nullptr; });
    };
    bindUiAnim("UI_TILE_ANIMATION_ALWAYS", UiAnimationMode::Always);
    bindUiAnim("UI_TILE_ANIMATION_ON_HOVER", UiAnimationMode::OnHover);
    bindUiAnim("UI_TILE_ANIMATION_OFF", UiAnimationMode::Off);
    bindToggle("SHOW_LIGHTS", &view_settings_.map_lighting_enabled, SHOW_LIGHTING);
    bindToggle("SHOW_CREATURES", &view_settings_.show_creatures, SHOW_CREATURES);
    bindToggle("SHOW_CREATURE_NAMES", &view_settings_.show_creature_names);
    bindToggle("SHOW_CREATURE_TIMERS", &view_settings_.show_creature_timers);
    bindToggle("SHOW_SPAWNS", &view_settings_.show_spawns, SHOW_SPAWNS);
    bindToggle("SHOW_SPECIAL", &view_settings_.show_special_tiles, SHOW_SPECIAL);
    bindToggle("SHOW_ZONE_BORDERS", &view_settings_.show_zone_borders);
    bindToggle("SHOW_HOUSES", &view_settings_.show_houses, SHOW_HOUSES);
    bindToggle("EXT_HOUSE_SHADER", &view_settings_.ext_house_shader);
    bindToggle("EXT_PATHING_SHADER", &view_settings_.ext_pathing_shader);
    bindToggle("SHOW_TECHNICAL_ITEMS", &view_settings_.show_technical_items, SHOW_TECHNICAL_ITEMS);
    bindToggle("SHOW_INVALID_TILES", &view_settings_.show_invalid_tiles);
    bindToggle("SHOW_INVALID_ZONES", &view_settings_.show_invalid_zones);
    bindToggle("SHOW_MISSING_GROUND", &view_settings_.show_missing_ground);
    bindToggle("SHOW_PARITY_WARNINGS", &view_settings_.show_parity_warnings);
    auto hasZoneSystem = [this]() {
        auto* s = tab_manager_ ? tab_manager_->getActiveSession() : nullptr;
        return s && s->getMap() && s->getMap()->getFormatProfile().hasZones();
    };
    bindToggle("SHOW_ZONES", &view_settings_.show_zones, SHOW_ZONES, hasZoneSystem);
    bindToggle("ALWAYS_SHOW_ZONES", &view_settings_.always_show_zones);
    bindToggle("SHOW_PATHING", &view_settings_.show_blocking, SHOW_BLOCKING);
    bindToggle("SHOW_TOWNS", &view_settings_.show_towns, SHOW_TOWNS);
    bindToggle("SHOW_WAYPOINTS", &view_settings_.show_waypoints, SHOW_WAYPOINTS);
    bindToggle("HIGHLIGHT_ITEMS", &view_settings_.highlight_items, HIGHLIGHT_ITEMS);
    bindToggle("HIGHLIGHT_LOCKED_DOORS", &view_settings_.highlight_locked_doors, HIGHLIGHT_LOCKED);

    // === Navigate ===
    bindAction("JUMP_TO_ITEM_BRUSH", [this]() {
        if (on_find_item_) {
            on_find_item_(SearchScope::Map, FindItemDefaultAction::SelectItem);
        }
    }, hasSession, JUMP_TO_ITEM);

    for (int floor = 0; floor < 16; ++floor) {
        const std::string action_id = std::format("FLOOR_{}", floor);
        actions_[action_id] = MenuActionBinding{
            .execute = [this, floor]() {
                view_settings_.current_floor = static_cast<int16_t>(floor);
                if (map_panel_) {
                    map_panel_->setCurrentFloor(static_cast<int16_t>(floor));
                }
            },
            .is_enabled = hasSession,
            .is_checked = [this, floor]() {
                const int active_floor = map_panel_ ? map_panel_->getCurrentFloor()
                                                    : view_settings_.current_floor;
                return active_floor == floor;
            },
            .hotkey_action_id = nullptr,
        };
    }

    // === Window ===
    bindToggle("WIN_MINIMAP", &view_settings_.show_minimap_window, SHOW_MINIMAP);
    bindToggle("WIN_TOOL_OPTIONS", &view_settings_.show_brush_settings);
    bindToggle("WIN_TILE_PROPERTIES", &view_settings_.show_browse_tile, SHOW_BROWSE_TILE);
    bindCallback("WIN_SEARCH_RESULTS", on_show_search_results_, hasSession);
    bindToggle("WIN_INGAME_PREVIEW", &view_settings_.show_ingame_box, SHOW_INGAME_BOX);
    bindCallback("NEW_PALETTE", on_new_palette_);
}

bool MenuBar::isActionChecked(const std::string& action_id) const {
    const auto it = actions_.find(action_id);
    if (it == actions_.end() || !it->second.is_checked) {
        return false;
    }
    return it->second.is_checked();
}

bool MenuBar::triggerAction(const std::string& action_id) {
    const auto it = actions_.find(action_id);
    if (it == actions_.end() || !it->second.execute) {
        return false;
    }
    if (it->second.is_enabled && !it->second.is_enabled()) {
        return false;
    }
    it->second.execute();
    return true;
}

} // namespace Presentation
} // namespace MapEditor
