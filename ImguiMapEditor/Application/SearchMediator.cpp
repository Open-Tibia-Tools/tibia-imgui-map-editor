#include "Application/SearchMediator.h"

#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "Application/ClientVersionManager.h"
#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/SearchController.h"
#include "Controllers/WorkspaceController.h"
#include "Core/ICanvasModeService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/CreatureType.h"
#include "Domain/Item.h"
#include "Domain/Outfit.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/SearchClearConfirmController.h"
#include "Presentation/MainWindow.h"
#include "Presentation/MenuBar.h"
#include "Presentation/NotificationHelper.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/SettingsRegistry.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/PaletteWindowManager.h"

namespace MapEditor {

namespace {

using Domain::Search::FindItemActionSet;
using Domain::Search::FindItemDefaultAction;
using Domain::Search::FindItemOpenOptions;
using Domain::Search::FindItemSelectionKey;
using Domain::Search::SearchCategory;
using Domain::Search::SearchScope;

constexpr uint16_t kMaxContainerBfsDepth = 64u;

void saveSettingsIfDirty(const SearchMediator::Context &ctx) {
  if (ctx.find_item_dialog && ctx.find_item_dialog->consumeSettingsDirty() &&
      ctx.settings_registry) {
    ctx.settings_registry->save();
  }
}

[[nodiscard]] Domain::Item *
findLiveItemOnTile(Domain::Tile *tile, uint64_t entity_instance_id) {
  if (!tile || entity_instance_id == 0) {
    return nullptr;
  }
  std::vector<std::pair<Domain::Item *, uint16_t>> bfs_queue;
  auto matchOrEnqueue = [&](Domain::Item *item,
                            uint16_t depth) -> Domain::Item * {
    if (!item) {
      return nullptr;
    }
    if (item->getInstanceId() == entity_instance_id) {
      return item;
    }
    if (depth < kMaxContainerBfsDepth && item->isContainer()) {
      bfs_queue.emplace_back(item, depth);
    }
    return nullptr;
  };

  if (Domain::Item *matched = matchOrEnqueue(tile->getGround(), 0u)) {
    return matched;
  }
  for (const auto &item_ptr : tile->getItems()) {
    if (Domain::Item *matched = matchOrEnqueue(item_ptr.get(), 0u)) {
      return matched;
    }
  }
  for (size_t head = 0; head < bfs_queue.size(); ++head) {
    const auto [container, depth] = bfs_queue[head];
    const auto next_depth = static_cast<uint16_t>(depth + 1u);
    for (const auto &child : std::as_const(*container).getContainerItems()) {
      if (Domain::Item *matched = matchOrEnqueue(child.get(), next_depth)) {
        return matched;
      }
    }
  }
  return nullptr;
}

[[nodiscard]] bool isSearchTargetLiveOnMap(
    Domain::ChunkedMap *map, const UI::Panels::JumpToEntryAction &act) {
  if (act.is_removed || !map) {
    return false;
  }
  if (act.entity_instance_id == 0u) {
    return true;
  }
  Domain::Tile *tile = map->getTile(act.position);
  if (!tile) {
    return false;
  }
  if (const Domain::Creature *creature = tile->getCreature();
      creature && creature->getInstanceId() == act.entity_instance_id) {
    return true;
  }
  if (const Domain::Spawn *spawn = tile->getSpawn();
      spawn && spawn->getInstanceId() == act.entity_instance_id) {
    return true;
  }
  return findLiveItemOnTile(tile, act.entity_instance_id) != nullptr;
}

void openPropertiesForSearchResult(
    const SearchMediator::Context &ctx,
    const UI::Panels::OpenPropertiesAction &action) {
  if (!ctx.tab_manager || !ctx.main_window) {
    return;
  }

  auto *session = ctx.tab_manager->getActiveSession();
  Domain::ChunkedMap *map = session ? session->getMap() : nullptr;
  Domain::Tile *tile =
      (map && action.entity_instance_id != 0) ? map->getTile(action.position)
                                              : nullptr;
  if (!tile) {
    Presentation::showWarning(
        "Target no longer exists on tile - refresh search results");
    return;
  }

  if (Domain::Creature *creature = tile->getCreature();
      creature && creature->getInstanceId() == action.entity_instance_id) {
    const std::string display_name =
        creature->name.empty() ? std::string("Unknown Creature")
                               : creature->name;
    ctx.main_window->openCreaturePropertiesDialog(creature, display_name,
                                                  action.position);
    return;
  }

  if (Domain::Spawn *spawn = tile->getSpawn();
      spawn && spawn->getInstanceId() == action.entity_instance_id) {
    ctx.main_window->openSpawnPropertiesDialog(spawn, action.position);
    return;
  }

  if (Domain::Item *matched_item =
          findLiveItemOnTile(tile, action.entity_instance_id)) {
    ctx.main_window->openPropertiesDialog(matched_item, action.position);
    return;
  }

  Presentation::showWarning(
      "Target no longer exists on tile - refresh search results");
}

void selectMultipleTilesFromSearch(
    const SearchMediator::Context &ctx,
    const UI::Panels::SelectMultipleTilesAction &act) {
  if (!ctx.tab_manager) {
    return;
  }
  auto *session = ctx.tab_manager->getActiveSession();
  Domain::ChunkedMap *map = session ? session->getMap() : nullptr;
  if (!session || !map) {
    return;
  }

  session->getSearchState().dismissCanvasPulse();

  auto &selection = session->getSelectionService();
  {
    Services::Selection::SelectionService::BatchScope batch(selection);
    selection.clear();
    for (const Domain::Position &pos : act.positions) {
      if (map->getTile(pos) != nullptr) {
        selection.selectTile(map, pos);
      }
    }
  }

  const size_t selected_tiles = selection.getUniqueTileCount();
  Presentation::showInfo(
      std::format("Selected {} {}", selected_tiles,
                  selected_tiles == 1 ? "tile" : "tiles"),
      2000);
}

void clearSingleItemFromSearch(
    const SearchMediator::Context &ctx,
    const UI::Panels::ClearItemPropertiesAction &act) {
  if (!ctx.tab_manager || !ctx.search_clear_controller ||
      !ctx.search_clear_confirm) {
    return;
  }
  auto *session = ctx.tab_manager->getActiveSession();
  Domain::ChunkedMap *map = session ? session->getMap() : nullptr;
  if (!session || !map) {
    return;
  }

  const auto status = ctx.search_clear_controller->requestClear(
      Presentation::SearchClearConfirmController::RequestContext{
          .dialog = ctx.search_clear_confirm,
          .map = map,
          .session_id = session->getID(),
          .targets = {{act.position, act.entity_instance_id}},
          .scope_label = act.item_name,
          .operation_label = "Clear Item Properties",
          .is_single_item = true,
      });
  if (status == Presentation::ClearRequestStatus::NothingClearable) {
    Presentation::showInfo("Item has no clearable properties", 2000);
  } else if (status == Presentation::ClearRequestStatus::TargetsMissing) {
    Presentation::showWarning(
        "Target no longer exists on tile - refresh search results");
  }
}

void clearGroupItemsFromSearch(
    const SearchMediator::Context &ctx,
    const UI::Panels::ClearGroupPropertiesAction &act) {
  if (!ctx.tab_manager || !ctx.search_clear_controller ||
      !ctx.search_clear_confirm) {
    return;
  }
  auto *session = ctx.tab_manager->getActiveSession();
  Domain::ChunkedMap *map = session ? session->getMap() : nullptr;
  if (!session || !map) {
    return;
  }

  const std::string op_label =
      act.is_multi_selection ? std::string("Clear Selected Item Properties")
                             : std::string("Clear Group Item Properties");
  const auto status = ctx.search_clear_controller->requestClear(
      Presentation::SearchClearConfirmController::RequestContext{
          .dialog = ctx.search_clear_confirm,
          .map = map,
          .session_id = session->getID(),
          .targets = act.targets,
          .scope_label = act.group_title,
          .operation_label = op_label,
          .is_single_item = false,
      });
  if (status == Presentation::ClearRequestStatus::NothingClearable) {
    Presentation::showInfo(
        act.is_multi_selection
            ? "No clearable item properties found in selection"
            : "No clearable item properties found in group",
        2000);
  } else if (status == Presentation::ClearRequestStatus::TargetsMissing) {
    Presentation::showWarning(
        "Targets no longer exist on map - refresh search results");
  }
}

} // namespace

void SearchMediator::wire(const Context &ctx) {
  if (ctx.search_controller) {
    ctx.search_controller->setSessionResolver(
        [tab_manager = ctx.tab_manager](
            Controllers::SessionID sid) -> Controllers::SearchSessionBinding {
          if (!tab_manager) {
            return {};
          }
          const int count = tab_manager->getTabCount();
          for (int i = 0; i < count; ++i) {
            auto *session = tab_manager->getSession(i);
            if (session && session->getID() == sid) {
              return Controllers::SearchSessionBinding{
                  .map = session->getMap(),
                  .search_state = &session->getSearchState(),
                  .selection = &session->getSelectionService(),
                  .mutation_epoch = session->getMapMutationEpoch(),
              };
            }
          }
          return {};
        });

    ctx.search_controller->setOnSearchStarted(
        [panel = ctx.search_results_panel](Controllers::SessionID /*sid*/) {
          if (panel) {
            panel->open();
            panel->requestFocus();
          }
        });

    ctx.search_controller->setOnSearchCompleted(
        [panel = ctx.search_results_panel](Controllers::SessionID /*sid*/,
                                           size_t /*total_matches*/) {
          if (panel) {
            panel->invalidateProjection();
          }
        });
  }

  if (ctx.menu_bar) {
    ctx.menu_bar->setFindItemCallback(
        [ctx](SearchScope scope, FindItemDefaultAction default_action) {
          openFindItemDialog(ctx, scope, default_action);
        });

    ctx.menu_bar->setSearchCategoryCallback(
        [ctx](SearchCategory category, SearchScope scope) {
          if (!ctx.search_controller || !ctx.tab_manager) {
            return;
          }
          auto *session = ctx.tab_manager->getActiveSession();
          if (!session || !session->getMap()) {
            return;
          }
          if (scope == SearchScope::Selection &&
              session->getSelectionService().isEmpty()) {
            return;
          }
          ctx.search_controller->startCategorySearch(session->getID(), category,
                                                     scope);
        });

    ctx.menu_bar->setShowSearchResultsCallback(
        [panel = ctx.search_results_panel]() {
          if (panel) {
            panel->open();
            panel->requestFocus();
          }
        });
  }

  if (ctx.hotkey) {
    ctx.hotkey->setFindItemCallback([ctx]() {
      openFindItemDialog(ctx, SearchScope::Map,
                         FindItemDefaultAction::SearchMap);
    });
    ctx.hotkey->setJumpToItemCallback([ctx]() {
      openFindItemDialog(ctx, SearchScope::Map,
                         FindItemDefaultAction::SelectItem);
    });
  }

  if (ctx.workspace_controller) {
    ctx.workspace_controller->setSearchSessionBoundCallback(
        [ctx](const AppLogic::EditorSession *session,
              Services::ClientDataService *client_data) {
          onSessionBound(ctx, session, client_data);
        });
    ctx.workspace_controller->setSearchSessionUnboundCallback(
        [ctx]() { onClientUnloaded(ctx); });
  }

  if (ctx.main_window) {
    ctx.main_window->setSearchItemOnMapCallback([ctx](uint32_t server_id) {
      if (server_id == 0u || !ctx.search_controller || !ctx.tab_manager) {
        return;
      }
      auto *session = ctx.tab_manager->getActiveSession();
      if (!session || !session->getMap()) {
        return;
      }
      ctx.search_controller->startItemSearch(session->getID(), server_id,
                                             SearchScope::Map);
    });

    ctx.main_window->setSearchCreatureOnMapCallback(
        [ctx](const std::string &creature_name) {
          if (creature_name.empty() || !ctx.search_controller ||
              !ctx.tab_manager) {
            return;
          }
          auto *session = ctx.tab_manager->getActiveSession();
          if (!session || !session->getMap()) {
            return;
          }
          ctx.search_controller->startCreatureSearch(
              session->getID(), creature_name, SearchScope::Map);
        });
  }
}

void SearchMediator::onTabChanged(const Context &ctx,
                                  const AppLogic::EditorSession *session) {
  if (ctx.search_clear_controller) {
    ctx.search_clear_controller->cancel(ctx.search_clear_confirm);
  }
  if (ctx.search_controller) {
    if (session) {
      ctx.search_controller->setActiveSession(session->getID());
    } else {
      ctx.search_controller->clearActiveSession();
    }
  }
  if (ctx.search_results_panel) {
    ctx.search_results_panel->invalidateProjection();
  }
}

void SearchMediator::onSessionBound(const Context &ctx,
                                    const AppLogic::EditorSession *session,
                                    Services::ClientDataService *client_data) {
  if (ctx.search_controller) {
    const Brushes::BrushRegistry *registry =
        ctx.brush_system ? &ctx.brush_system->getRegistry() : nullptr;
    ctx.search_controller->setClientContext(client_data, registry);
    if (session) {
      ctx.search_controller->setActiveSession(session->getID());
    } else {
      ctx.search_controller->clearActiveSession();
    }
  }
  if (ctx.search_results_panel) {
    ctx.search_results_panel->invalidateProjection();
  }
}

void SearchMediator::onClientUnloaded(const Context &ctx) {
  if (ctx.search_clear_controller) {
    ctx.search_clear_controller->cancel(ctx.search_clear_confirm);
  }
  if (ctx.tab_manager) {
    const int count = ctx.tab_manager->getTabCount();
    for (int i = 0; i < count; ++i) {
      if (auto *session = ctx.tab_manager->getSession(i)) {
        session->getSearchState().dismissCanvasPulse();
      }
    }
    if (auto *active = ctx.tab_manager->getActiveSession()) {
      active->getSearchState().dismissCanvasPulse();
    }
  }
  if (ctx.search_controller) {
    ctx.search_controller->onClientDataUnloaded();
  }
  if (ctx.find_item_dialog) {
    ctx.find_item_dialog->close(ctx.app_settings);
    saveSettingsIfDirty(ctx);
  }
  if (ctx.search_results_panel) {
    ctx.search_results_panel->invalidateProjection();
  }
}

void SearchMediator::openFindItemDialog(const Context &ctx, SearchScope scope,
                                        FindItemDefaultAction default_action) {
  if (!ctx.find_item_dialog || !ctx.tab_manager || !ctx.version_manager ||
      !ctx.version_manager->hasClientData()) {
    return;
  }

  auto *session = ctx.tab_manager->getActiveSession();
  if (!session || !session->getMap()) {
    return;
  }
  if (scope == SearchScope::Selection &&
      session->getSelectionService().isEmpty()) {
    return;
  }

  FindItemOpenOptions opts{};
  if (scope == SearchScope::Selection) {
    opts.window_title = "Search on Selection";
    opts.action_set = FindItemActionSet::ConfirmOnly;
    opts.default_action = FindItemDefaultAction::SelectItem;
    opts.search_scope = SearchScope::Selection;
    opts.only_pickupables = false;
    opts.include_creatures = false;
  } else {
    opts.window_title = (default_action == FindItemDefaultAction::SelectItem)
                            ? "Jump to Item"
                            : "Search for Item";
    opts.action_set = FindItemActionSet::SearchAndSelect;
    opts.default_action = default_action;
    opts.search_scope = SearchScope::Map;
    opts.only_pickupables = false;
    opts.include_creatures = true;
  }

  ctx.find_item_dialog->open(opts, ctx.app_settings);
}

void SearchMediator::handleFindItemResult(
    const Context &ctx, UI::Dialogs::FindItemDialogResult &&result) {
  auto getActiveSessionId = [&ctx]() -> std::optional<Controllers::SessionID> {
    if (!ctx.tab_manager) {
      return std::nullopt;
    }
    auto *session = ctx.tab_manager->getActiveSession();
    if (!session || !session->getMap()) {
      return std::nullopt;
    }
    return session->getID();
  };

  std::visit(
      [&](auto &&action) {
        using T = std::decay_t<decltype(action)>;
        if constexpr (std::is_same_v<T, std::monostate> ||
                      std::is_same_v<T, UI::Dialogs::CancelledAction>) {
          return;
        } else if constexpr (std::is_same_v<T, UI::Dialogs::SearchMapAction>) {
          const auto sid = getActiveSessionId();
          if (!sid || !ctx.search_controller) {
            return;
          }
          if (action.is_creature) {
            ctx.search_controller->startCreatureSearch(
                *sid, std::move(action.creature_name), action.scope);
          } else {
            ctx.search_controller->startItemSearch(*sid, action.server_id,
                                                   action.scope);
          }
        } else if constexpr (std::is_same_v<
                                 T, UI::Dialogs::SearchFilteredAction>) {
          const auto sid = getActiveSessionId();
          if (!sid || !ctx.search_controller) {
            return;
          }
          ctx.search_controller->startQuery(*sid,
                                            std::move(action.search_query));
        } else if constexpr (std::is_same_v<T,
                                            UI::Dialogs::ConfirmItemAction>) {
          const auto sid = getActiveSessionId();
          if (!sid || !ctx.search_controller) {
            return;
          }
          if (action.is_creature) {
            ctx.search_controller->startCreatureSearch(
                *sid, std::move(action.creature_name), action.scope);
          } else {
            ctx.search_controller->startItemSearch(*sid, action.server_id,
                                                   action.scope);
          }
        } else if constexpr (std::is_same_v<T, UI::Dialogs::SelectItemAction>) {
          if (action.is_creature) {
            selectItemInPalette(ctx, action.creature_name, action.is_npc);
          } else {
            selectItemInPalette(ctx, action.server_id, false);
          }
        }
      },
      std::move(result));
}

void SearchMediator::handleSearchResultsAction(
    const Context &ctx, const UI::Panels::SearchResultsPanelAction &action) {
  std::visit(
      [&](const auto &act) {
        using T = std::decay_t<decltype(act)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          return;
        } else if constexpr (std::is_same_v<T, UI::Panels::JumpToEntryAction>) {
          if (ctx.map_panel) {
            ctx.map_panel->centerOnTile(act.position);
          }
          if (ctx.tab_manager) {
            if (auto *session = ctx.tab_manager->getActiveSession()) {
              if (isSearchTargetLiveOnMap(session->getMap(), act)) {
                session->getSearchState().armCanvasPulse(
                    act.position, act.entity_instance_id, act.item_id, act.kind);
              } else {
                session->getSearchState().dismissCanvasPulse();
                Presentation::showWarning(
                    "Target was moved or removed - click Refresh to rescan",
                    2500);
              }
            }
          }
        } else if constexpr (std::is_same_v<T,
                                            UI::Panels::JumpToPositionAction>) {
          if (ctx.map_panel) {
            ctx.map_panel->centerOnTile(act.position);
          }
          if (ctx.tab_manager) {
            if (auto *session = ctx.tab_manager->getActiveSession()) {
              session->getSearchState().dismissCanvasPulse();
            }
          }
        } else if constexpr (std::is_same_v<T, UI::Panels::SelectTileAction>) {
          if (ctx.map_panel) {
            ctx.map_panel->centerOnTile(act.position);
          }
          if (ctx.tab_manager) {
            if (auto *session = ctx.tab_manager->getActiveSession();
                session && session->getMap()) {
              session->getSearchState().dismissCanvasPulse();
              auto &selection = session->getSelectionService();
              Services::Selection::SelectionService::BatchScope batch(
                  selection);
              selection.clear();
              selection.selectTile(session->getMap(), act.position);
            }
          }
        } else if constexpr (std::is_same_v<
                                 T, UI::Panels::SelectMultipleTilesAction>) {
          selectMultipleTilesFromSearch(ctx, act);
        } else if constexpr (std::is_same_v<T,
                                            UI::Panels::CopyPositionAction>) {
          Presentation::showInfo(
              std::format("Copied position: {}, {}, {}", act.position.x,
                          act.position.y, act.position.z),
              2000);
        } else if constexpr (std::is_same_v<
                                 T, UI::Panels::CopyBatchPositionsAction>) {
          Presentation::showInfo(
              std::format("Copied {} {} to clipboard", act.count,
                          act.count == 1 ? "position" : "positions"),
              2000);
        } else if constexpr (std::is_same_v<T,
                                            UI::Panels::OpenPropertiesAction>) {
          openPropertiesForSearchResult(ctx, act);
        } else if constexpr (std::is_same_v<
                                 T, UI::Panels::SelectInPaletteAction>) {
          selectItemInPalette(ctx, act.key, act.is_npc);
        } else if constexpr (std::is_same_v<
                                 T, UI::Panels::ClearItemPropertiesAction>) {
          clearSingleItemFromSearch(ctx, act);
        } else if constexpr (std::is_same_v<
                                 T, UI::Panels::ClearGroupPropertiesAction>) {
          clearGroupItemsFromSearch(ctx, act);
        } else if constexpr (std::is_same_v<T,
                                            UI::Panels::RefreshSearchAction>) {
          if (ctx.tab_manager && ctx.search_controller) {
            if (auto *session = ctx.tab_manager->getActiveSession()) {
              ctx.search_controller->refreshCurrentSearch(session->getID());
            }
          }
        } else if constexpr (std::is_same_v<T,
                                            UI::Panels::CancelSearchAction>) {
          if (ctx.tab_manager && ctx.search_controller) {
            if (auto *session = ctx.tab_manager->getActiveSession()) {
              ctx.search_controller->cancelActiveSearch(session->getID());
            }
          }
        } else if constexpr (std::is_same_v<T,
                                            UI::Panels::OpenFindItemAction>) {
          openFindItemDialog(ctx, SearchScope::Map,
                             FindItemDefaultAction::SearchMap);
        }
      },
      action);
}

void SearchMediator::selectItemInPalette(const Context &ctx,
                                         const FindItemSelectionKey &key,
                                         bool is_npc) {
  if (!ctx.brush_system || !ctx.mode_coordinator) {
    return;
  }

  Brushes::BrushRegistry &registry = ctx.brush_system->getRegistry();
  Brushes::IBrush *brush = nullptr;

  if (const auto *server_id = std::get_if<uint32_t>(&key)) {
    if (*server_id > 0u &&
        *server_id <= std::numeric_limits<uint16_t>::max()) {
      brush = registry.getOrCreateRAWBrush(static_cast<uint16_t>(*server_id));
    }
  } else if (const auto *creature_name = std::get_if<std::string>(&key)) {
    if (!creature_name->empty()) {
      brush = registry.getBrushForCreature(*creature_name, is_npc);
      if (!brush) {
        brush = registry.getBrushForCreatureAny(*creature_name);
      }
      if (!brush) {
        const Services::ClientDataService *cd =
            ctx.version_manager ? ctx.version_manager->getClientData()
                                : nullptr;
        const Domain::CreatureType *ct =
            cd ? cd->getCreatureType(*creature_name, is_npc) : nullptr;
        if (!ct && cd) {
          ct = cd->findCreatureTypeAnyKind(*creature_name);
        }
        if (ct) {
          brush =
              registry.upsertCreatureBrush(ct->name, ct->outfit, ct->is_npc);
        } else {
          brush = registry.upsertCreatureBrush(*creature_name, Domain::Outfit{},
                                               is_npc);
        }
      }
    }
  }

  if (!brush) {
    return;
  }

  ctx.mode_coordinator->activateBrush(brush,
                                      Core::BrushActivationReason::UserPick);
  if (ctx.palette_window_manager) {
    ctx.palette_window_manager->jumpToBrush("", "", brush);
  }
}

} // namespace MapEditor
