#include "Presentation/MenuBarActionRegistrar.h"

#include <array>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <utility>

#include "Core/FloorVisibilityMode.h"
#include "Core/IEditorSessionView.h"
#include "Core/ISessionTabProvider.h"
#include "Core/UiAnimationMode.h"
#include "Domain/ChunkedMap.h"
#include "Domain/HotkeyActionIds.h"
#include "Domain/SelectionMode.h"
#include "Domain/SelectionSettings.h"
#include "Services/AppSettings.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClipboardService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewOverlayActionTable.h"
#include "Services/ViewSettings.h"
#include "UI/Map/MapPanel.h"

namespace MapEditor::Presentation {

MenuBarActionRegistrar::MenuBarActionRegistrar(Context ctx)
    : view_settings_(ctx.view_settings),
      selection_settings_(ctx.selection_settings),
      callbacks_(ctx.callbacks),
      map_panel_(ctx.map_panel),
      tab_manager_(ctx.tab_manager) {
    registerAll();
}

Core::IEditorSessionView* MenuBarActionRegistrar::activeSession() const noexcept {
    return tab_manager_ ? tab_manager_->getActiveSession() : nullptr;
}

bool MenuBarActionRegistrar::hasActiveSession() const noexcept {
    return activeSession() != nullptr;
}

bool MenuBarActionRegistrar::hasAnyTabs() const noexcept {
    return tab_manager_ && tab_manager_->getTabCount() > 0;
}

bool MenuBarActionRegistrar::hasSelection() const noexcept {
    auto* session = activeSession();
    return session && !session->getSelectionService().isEmpty();
}

std::function<bool()> MenuBarActionRegistrar::sessionPredicate() const {
    return [this]() { return hasActiveSession(); };
}

std::function<bool()> MenuBarActionRegistrar::anyTabsPredicate() const {
    return [this]() { return hasAnyTabs(); };
}

std::function<bool()> MenuBarActionRegistrar::selectionPredicate() const {
    return [this]() { return hasSelection(); };
}

std::function<std::string_view()> MenuBarActionRegistrar::sessionDisabledReason() const {
    return []() -> std::string_view { return "Open or create a map first."; };
}

std::function<std::string_view()> MenuBarActionRegistrar::anyTabsDisabledReason() const {
    return []() -> std::string_view { return "No open maps to close."; };
}

std::function<std::string_view()> MenuBarActionRegistrar::selectionDisabledReason() const {
    return [this]() -> std::string_view {
        return hasActiveSession() ? "Select one or more tiles first."
                                  : "Open or create a map first.";
    };
}

void MenuBarActionRegistrar::syncFloorScopeAfterVisibilityChange() noexcept {
    if (!view_settings_.show_all_floors) {
        selection_settings_.floor_scope = Domain::SelectionFloorScope::CurrentFloor;
    }
}

void MenuBarActionRegistrar::bindAction(const char* id,
                                        std::function<void()> execute,
                                        std::function<bool()> is_enabled,
                                        const char* hotkey_id,
                                        std::function<std::string_view()> disabled_reason) {
    actions_[id] = MenuActionBinding{
        .execute = std::move(execute),
        .is_enabled = std::move(is_enabled),
        .is_checked = {},
        .disabled_reason = std::move(disabled_reason),
        .hotkey_action_id = hotkey_id,
    };
}

void MenuBarActionRegistrar::bindCallback(const char* id,
                                          const MenuBarCallbacks::ActionCallback& cb,
                                          std::function<bool()> is_enabled,
                                          const char* hotkey_id,
                                          std::function<std::string_view()> disabled_reason) {
    bindAction(id, [&cb]() { if (cb) cb(); }, std::move(is_enabled), hotkey_id,
               std::move(disabled_reason));
}

void MenuBarActionRegistrar::bindToggle(const char* id,
                                        bool& flag,
                                        const char* hotkey_id,
                                        std::function<bool()> is_enabled,
                                        std::function<std::string_view()> disabled_reason) {
    actions_[id] = MenuActionBinding{
        .execute = [&flag]() { flag = !flag; },
        .is_enabled = std::move(is_enabled),
        .is_checked = [&flag]() { return flag; },
        .disabled_reason = std::move(disabled_reason),
        .hotkey_action_id = hotkey_id,
    };
}

void MenuBarActionRegistrar::bindRadio(const char* id,
                                       std::function<void()> execute,
                                       std::function<bool()> is_checked,
                                       std::function<bool()> is_enabled,
                                       std::function<std::string_view()> disabled_reason) {
    actions_[id] = MenuActionBinding{
        .execute = std::move(execute),
        .is_enabled = std::move(is_enabled),
        .is_checked = std::move(is_checked),
        .disabled_reason = std::move(disabled_reason),
        .hotkey_action_id = nullptr,
    };
}

void MenuBarActionRegistrar::bindCategorySearchActions(
    std::span<const std::pair<const char*, Domain::Search::SearchCategory>> entries,
    Domain::Search::SearchScope scope,
    const std::function<bool()>& is_enabled,
    const std::function<std::string_view()>& disabled_reason) {
    for (const auto& [action_id, category] : entries) {
        bindAction(
            action_id,
            [this, category, scope]() {
                if (callbacks_.on_search_category) {
                    callbacks_.on_search_category(category, scope);
                }
            },
            is_enabled, nullptr, disabled_reason);
    }
}

void MenuBarActionRegistrar::registerAll() {
    actions_.reserve(140);
    registerFileActions();
    registerEditActions();
    registerEditorActions();
    registerSearchActions();
    registerMapActions();
    registerSelectionActions();
    registerViewActions();
    registerShowActions();
    registerNavigateActions();
    registerWindowActions();
}

void MenuBarActionRegistrar::registerFileActions() {
    using namespace Domain::Actions;
    const auto has_session = sessionPredicate();
    const auto no_session = sessionDisabledReason();

    bindCallback("NEW", callbacks_.on_new_map, {}, NEW_MAP);
    bindCallback("OPEN", callbacks_.on_open_map, {}, OPEN_MAP);
    bindCallback("OPEN_SEC_MAP", callbacks_.on_open_sec_map);
    bindCallback("SAVE", callbacks_.on_save_map, has_session, SAVE, no_session);
    bindCallback("SAVE_AS", callbacks_.on_save_as_map, has_session, SAVE_AS, no_session);
    bindCallback("CLOSE", callbacks_.on_close_map, has_session, CLOSE_MAP, no_session);
    bindCallback("CLOSE_ALL", callbacks_.on_close_all, anyTabsPredicate(), nullptr,
                 anyTabsDisabledReason());
    bindAction("SWITCH_CLIENT", [this]() {
        if (callbacks_.on_switch_client) {
            callbacks_.on_switch_client();
        } else if (callbacks_.on_close_all) {
            callbacks_.on_close_all();
        }
    });
    bindCallback("IMPORT_MAP", callbacks_.on_import_map, has_session, nullptr, no_session);
    bindCallback("IMPORT_MONSTERS", callbacks_.on_import_monsters, has_session, nullptr, no_session);
    bindCallback("EXPORT_MINIMAP", callbacks_.on_export_minimap, has_session, nullptr, no_session);
    bindCallback("PREFERENCES", callbacks_.on_preferences);
    bindCallback("CLIENT_CONFIG", callbacks_.on_client_config);
    bindCallback("EXIT", callbacks_.on_quit);
}

void MenuBarActionRegistrar::registerEditActions() {
    using namespace Domain::Actions;
    const auto has_session = sessionPredicate();
    const auto has_selection = selectionPredicate();
    const auto no_session = sessionDisabledReason();
    const auto no_selection = selectionDisabledReason();

    bindAction("UNDO", [this]() {
        if (auto* s = activeSession()) {
            s->undo();
        }
    }, [this]() {
        auto* s = activeSession();
        return s && s->canUndo();
    }, UNDO, [this]() -> std::string_view {
        return hasActiveSession() ? "Nothing to undo." : "Open or create a map first.";
    });

    bindAction("REDO", [this]() {
        if (auto* s = activeSession()) {
            s->redo();
        }
    }, [this]() {
        auto* s = activeSession();
        return s && s->canRedo();
    }, REDO, [this]() -> std::string_view {
        return hasActiveSession() ? "Nothing to redo." : "Open or create a map first.";
    });

    actions_["AUTOMAGIC"] = MenuActionBinding{
        .execute = [this]() {
            if (brush_settings_) {
                brush_settings_->toggleAutoBorder();
            }
        },
        .is_enabled = [this]() { return brush_settings_ != nullptr; },
        .is_checked = [this]() { return brush_settings_ && brush_settings_->getAutoBorder(); },
        .disabled_reason = []() -> std::string_view {
            return "Brush settings service is unavailable.";
        },
        .hotkey_action_id = TOGGLE_AUTOBORDER,
    };

    bindCallback("CLEAR_INVALID_HOUSES", callbacks_.on_clear_invalid_houses, has_session, nullptr, no_session);
    bindCallback("BORDERIZE_MAP", callbacks_.on_borderize_map, has_session, nullptr, no_session);
    bindCallback("RANDOMIZE_MAP", callbacks_.on_randomize_map, has_session, nullptr, no_session);
    bindCallback("REPLACE_ITEMS", callbacks_.on_replace_items, has_session, REPLACE_ITEMS, no_session);

    bindAction("CUT", [this]() {
        if (auto* s = activeSession()) {
            if (auto* clipboard = tab_manager_->getClipboardService()) {
                clipboard->cut(*s);
            }
        }
    }, has_selection, CUT, no_selection);

    bindAction("COPY", [this]() {
        if (auto* s = activeSession()) {
            if (auto* clipboard = tab_manager_->getClipboardService()) {
                clipboard->copy(*s);
            }
        }
    }, has_selection, COPY, no_selection);

    bindAction("PASTE", [this]() {
        if (auto* s = activeSession()) {
            if (auto* clipboard = tab_manager_->getClipboardService()) {
                clipboard->paste(*s);
            }
        }
    }, [this]() {
        const auto* clipboard = tab_manager_ ? tab_manager_->getClipboardService() : nullptr;
        return hasActiveSession() && clipboard && clipboard->canPaste();
    }, PASTE, [this]() -> std::string_view {
        return hasActiveSession() ? "Clipboard is empty." : "Open or create a map first.";
    });

    bindAction("CLEAR_SELECTION", [this]() {
        if (auto* s = activeSession()) {
            s->clearSelection();
        }
    }, has_selection, DESELECT, no_selection);

    bindAction("DELETE_SELECTION", [this]() {
        if (auto* s = activeSession()) {
            s->deleteSelection();
        }
    }, has_selection, DELETE_SEL, no_selection);
}

void MenuBarActionRegistrar::registerEditorActions() {
    using namespace Domain::Actions;

    bindAction("ZOOM_IN", [this]() {
        if (map_panel_) {
            map_panel_->zoomIn();
        } else {
            view_settings_.zoomIn();
        }
    }, {}, ZOOM_IN);
    bindAction("ZOOM_OUT", [this]() {
        if (map_panel_) {
            map_panel_->zoomOut();
        } else {
            view_settings_.zoomOut();
        }
    }, {}, ZOOM_OUT);
    bindAction("ZOOM_NORMAL", [this]() {
        if (map_panel_) {
            map_panel_->zoomReset();
        } else {
            view_settings_.zoomReset();
        }
    }, {}, ZOOM_RESET);
}

void MenuBarActionRegistrar::registerSearchActions() {
    using namespace Domain::Actions;
    using SearchCategory = Domain::Search::SearchCategory;
    using SearchScope = Domain::Search::SearchScope;
    using FindItemDefaultAction = Domain::Search::FindItemDefaultAction;

    const auto has_session = sessionPredicate();
    const auto no_session = sessionDisabledReason();

    bindAction("FIND_ITEM", [this]() {
        if (callbacks_.on_find_item) {
            callbacks_.on_find_item(SearchScope::Map, FindItemDefaultAction::SearchMap);
        }
    }, has_session, FIND_ITEM, no_session);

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
    bindCategorySearchActions(kMapSearchActions, SearchScope::Map, has_session, no_session);
}

void MenuBarActionRegistrar::registerMapActions() {
    using namespace Domain::Actions;
    const auto has_session = sessionPredicate();
    const auto no_session = sessionDisabledReason();

    bindCallback("EDIT_TOWNS", callbacks_.on_edit_towns, has_session, EDIT_TOWNS, no_session);
    bindCallback("MAP_CLEANUP", callbacks_.on_clean_invalid_items, has_session, nullptr, no_session);
    bindCallback("MAP_CLEAN_INVALID_ZONES", callbacks_.on_clean_invalid_zones, has_session, nullptr, no_session);
    bindCallback("MAP_PROPERTIES", callbacks_.on_map_properties, has_session, MAP_PROPERTIES, no_session);
    bindCallback("MAP_VALIDATE_SPAWNS", callbacks_.on_validate_spawns, has_session, nullptr, no_session);
    bindCallback("MAP_PARITY_VALIDATOR", callbacks_.on_parity_validator, has_session, nullptr, no_session);
    bindCallback("CLEAN_HOUSE_ITEMS", callbacks_.on_clean_house_items, has_session, nullptr, no_session);
    bindCallback("CONVERT_TO_SERVER_ID", callbacks_.on_convert_to_server_id, has_session, nullptr, no_session);
    bindCallback("CONVERT_TO_CLIENT_ID", callbacks_.on_convert_to_client_id, has_session, nullptr, no_session);
    bindToggle("HIGHLIGHT_INVALID_ITEMS", view_settings_.show_invalid_items,
               nullptr, has_session, no_session);
}

void MenuBarActionRegistrar::registerSelectionActions() {
    using namespace Domain::Actions;
    using Scope = Domain::SelectionFloorScope;
    using SearchCategory = Domain::Search::SearchCategory;
    using SearchScope = Domain::Search::SearchScope;
    using FindItemDefaultAction = Domain::Search::FindItemDefaultAction;

    const auto has_selection = selectionPredicate();
    const auto no_selection = selectionDisabledReason();
    const auto multi_floor_disabled = []() -> std::string_view {
        return "Enable Show all Floors (Ctrl+W) to select across multiple floors.";
    };

    bindCallback("REPLACE_ON_SELECTION_ITEMS", callbacks_.on_replace_on_selection,
                 has_selection, nullptr, no_selection);
    bindAction("SEARCH_ON_SELECTION_ITEM", [this]() {
        if (callbacks_.on_find_item) {
            callbacks_.on_find_item(SearchScope::Selection, FindItemDefaultAction::SelectItem);
        }
    }, has_selection, nullptr, no_selection);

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
    bindCategorySearchActions(kSelectionSearchActions, SearchScope::Selection,
                              has_selection, no_selection);

    bindToggle("SELECT_MODE_COMPENSATE", selection_settings_.compensated);
    bindToggle("BORDER_IS_GROUND", selection_settings_.border_is_ground,
               nullptr,
               [this]() { return !selection_settings_.use_pixel_perfect; },
               []() -> std::string_view {
                   return "Only available in Standard selection mode (disabled in Pixel Perfect mode).";
               });
    bindRadio("SELECT_MODE_CURRENT",
              [this]() { selection_settings_.floor_scope = Scope::CurrentFloor; },
              [this]() { return selection_settings_.floor_scope == Scope::CurrentFloor; });
    bindRadio("SELECT_MODE_LOWER",
              [this]() { selection_settings_.floor_scope = Scope::AllFloors; },
              [this]() { return selection_settings_.floor_scope == Scope::AllFloors; },
              [this]() { return view_settings_.show_all_floors; },
              multi_floor_disabled);
    bindRadio("SELECT_MODE_VISIBLE",
              [this]() { selection_settings_.floor_scope = Scope::VisibleFloors; },
              [this]() { return selection_settings_.floor_scope == Scope::VisibleFloors; },
              [this]() { return view_settings_.show_all_floors; },
              multi_floor_disabled);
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
        if (auto* s = activeSession()) {
            s->borderizeSelection();
        }
    }, has_selection, nullptr, no_selection);
    bindAction("RANDOMIZE_SELECTION", [this]() {
        if (auto* s = activeSession()) {
            s->randomizeSelection();
        }
    }, has_selection, nullptr, no_selection);
    bindAction("ROTATE_SELECTION", [this]() {
        if (auto* s = activeSession()) {
            s->rotateSelection();
        }
    }, has_selection, BRUSH_VARIATION_NEXT, no_selection);
    bindAction("DESELECT", [this]() {
        if (auto* s = activeSession()) {
            s->clearSelection();
        }
    }, has_selection, DESELECT, no_selection);
}

void MenuBarActionRegistrar::registerViewActions() {
    using namespace Domain::Actions;

    actions_["SHOW_ALL_FLOORS"] = MenuActionBinding{
        .execute = [this]() {
            view_settings_.show_all_floors = !view_settings_.show_all_floors;
            syncFloorScopeAfterVisibilityChange();
        },
        .is_enabled = {},
        .is_checked = [this]() { return view_settings_.show_all_floors; },
        .hotkey_action_id = SHOW_ALL_FLOORS,
    };

    auto bind_floor_vis_mode = [this](const char* id, Core::FloorVisibilityMode target_mode) {
        bindRadio(
            id,
            [this, target_mode]() {
                if (view_settings_.show_all_floors &&
                    view_settings_.floor_visibility_mode == target_mode) {
                    view_settings_.show_all_floors = false;
                } else {
                    view_settings_.show_all_floors = true;
                    view_settings_.floor_visibility_mode = target_mode;
                }
                syncFloorScopeAfterVisibilityChange();
            },
            [this, target_mode]() {
                return view_settings_.show_all_floors &&
                       view_settings_.floor_visibility_mode == target_mode;
            });
    };

    bind_floor_vis_mode("SHOW_ALL_FLOORS_CLIENT", Core::FloorVisibilityMode::ClientVisible);
    bind_floor_vis_mode("SHOW_ALL_FLOORS_ALL", Core::FloorVisibilityMode::AllVisible);
    bindToggle("SHOW_AS_MINIMAP", view_settings_.show_as_minimap, SHOW_AS_MINIMAP);
    bindToggle("SHOW_GRID", view_settings_.show_grid, SHOW_GRID);
    bindToggle("GHOST_ITEMS", view_settings_.ghost_items, GHOST_ITEMS);
    bindToggle("GHOST_HIGHER_FLOORS", view_settings_.ghost_higher_floors, GHOST_HIGHER);
    bindToggle("SHOW_SHADE", view_settings_.show_shade, SHOW_SHADE);
    bindToggle("GHOST_LOWER_FLOORS", view_settings_.ghost_lower_floors, GHOST_LOWER);
}

void MenuBarActionRegistrar::registerShowActions() {
    using namespace Domain::Actions;

    bindToggle("SHOW_PREVIEW", view_settings_.animate_items);
    bindToggle("SHOW_CREATURE_ANIMATION", view_settings_.animate_creatures);

    auto bind_ui_anim = [this](const char* id, UiAnimationMode mode) {
        bindRadio(id,
                  [this, mode]() {
                      if (app_settings_) {
                          app_settings_->uiAnimationMode = mode;
                      }
                  },
                  [this, mode]() { return app_settings_ && app_settings_->uiAnimationMode == mode; },
                  [this]() { return app_settings_ != nullptr; },
                  []() -> std::string_view { return "Application settings are unavailable."; });
    };
    bind_ui_anim("UI_TILE_ANIMATION_ALWAYS", UiAnimationMode::Always);
    bind_ui_anim("UI_TILE_ANIMATION_ON_HOVER", UiAnimationMode::OnHover);
    bind_ui_anim("UI_TILE_ANIMATION_OFF", UiAnimationMode::Off);

    bindToggle("SHOW_LIGHTS", view_settings_.map_lighting_enabled, SHOW_LIGHTING);
    bindToggle("SHOW_CREATURES", view_settings_.show_creatures, SHOW_CREATURES);
    bindToggle("SHOW_CREATURE_NAMES", view_settings_.show_creature_names);
    bindToggle("SHOW_CREATURE_TIMERS", view_settings_.show_creature_timers);
    bindToggle("SHOW_SPAWNS", view_settings_.show_spawns, SHOW_SPAWNS);
    bindToggle("SHOW_SPECIAL", view_settings_.show_special_tiles, SHOW_SPECIAL);
    bindToggle("SHOW_ZONE_BORDERS", view_settings_.show_zone_borders);
    bindToggle("EXT_HOUSE_SHADER", view_settings_.ext_house_shader);
    bindToggle("EXT_PATHING_SHADER", view_settings_.ext_pathing_shader);
    bindToggle("SHOW_TECHNICAL_ITEMS", view_settings_.show_technical_items, SHOW_TECHNICAL_ITEMS);
    bindToggle("SHOW_INVALID_TILES", view_settings_.show_invalid_tiles);
    bindToggle("SHOW_INVALID_ZONES", view_settings_.show_invalid_zones);
    bindToggle("SHOW_MISSING_GROUND", view_settings_.show_missing_ground);

    auto has_zone_system = [this]() {
        auto* s = activeSession();
        return s && s->getMap() && s->getMap()->getFormatProfile().hasZones();
    };
    for (const auto& binding : Services::kViewOverlayToggleBindings) {
        if (!binding.action_id || !binding.flag) {
            continue;
        }
        bool& target_flag = view_settings_.*(binding.flag);
        if (binding.disabled_reason != nullptr) {
            const char* reason = binding.disabled_reason;
            bindToggle(binding.action_id, target_flag, binding.action_id,
                       has_zone_system,
                       [this, reason]() -> std::string_view {
                           return hasActiveSession() ? std::string_view(reason)
                                                     : "Open or create a map first.";
                       });
        } else {
            bindToggle(binding.action_id, target_flag, binding.action_id);
        }
    }
    bindToggle("ALWAYS_SHOW_ZONES", view_settings_.always_show_zones);
    bindToggle("SHOW_PATHING", view_settings_.show_blocking, SHOW_BLOCKING);
    bindToggle("HIGHLIGHT_ITEMS", view_settings_.highlight_items, HIGHLIGHT_ITEMS);
    bindToggle("HIGHLIGHT_LOCKED_DOORS", view_settings_.highlight_locked_doors, HIGHLIGHT_LOCKED);
}

void MenuBarActionRegistrar::registerNavigateActions() {
    using namespace Domain::Actions;
    using SearchScope = Domain::Search::SearchScope;
    using FindItemDefaultAction = Domain::Search::FindItemDefaultAction;

    const auto has_session = sessionPredicate();
    const auto no_session = sessionDisabledReason();

    bindAction("JUMP_TO_ITEM_BRUSH", [this]() {
        if (callbacks_.on_find_item) {
            callbacks_.on_find_item(SearchScope::Map, FindItemDefaultAction::SelectItem);
        }
    }, has_session, JUMP_TO_ITEM, no_session);

    for (int floor = 0; floor < 16; ++floor) {
        const std::string action_id = std::format("FLOOR_{}", floor);
        actions_[action_id] = MenuActionBinding{
            .execute = [this, floor]() {
                if (map_panel_) {
                    map_panel_->setCurrentFloor(static_cast<int16_t>(floor));
                } else {
                    view_settings_.current_floor = static_cast<int16_t>(floor);
                }
            },
            .is_enabled = has_session,
            .is_checked = [this, floor]() {
                const int active_floor = map_panel_ ? map_panel_->getCurrentFloor()
                                                    : view_settings_.current_floor;
                return active_floor == floor;
            },
            .disabled_reason = no_session,
            .hotkey_action_id = nullptr,
        };
    }
}

void MenuBarActionRegistrar::registerWindowActions() {
    using namespace Domain::Actions;

    bindToggle("WIN_MINIMAP", view_settings_.show_minimap_window, SHOW_MINIMAP);
    bindToggle("WIN_TOOL_OPTIONS", view_settings_.show_brush_settings);
    bindToggle("WIN_TILE_PROPERTIES", view_settings_.show_browse_tile, SHOW_BROWSE_TILE);
    bindCallback("WIN_SEARCH_RESULTS", callbacks_.on_show_search_results,
                 sessionPredicate(), nullptr, sessionDisabledReason());
    bindToggle("WIN_INGAME_PREVIEW", view_settings_.show_ingame_box, SHOW_INGAME_BOX);
    bindCallback("NEW_PALETTE", callbacks_.on_new_palette);
}

} // namespace MapEditor::Presentation
