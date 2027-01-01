#include "Application/SearchMediator.h"

#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <spdlog/spdlog.h>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "Application/ClientVersionManager.h"
#include "Application/DialogContainer.h"
#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Application/UIComponentContainer.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/SearchController.h"
#include "Controllers/WorkspaceController.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/ICanvasModeService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/CreatureType.h"
#include "Domain/Item.h"
#include "Domain/Outfit.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/SearchClearConfirmController.h"
#include "Presentation/MenuBar.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/Properties/PropertyTargetResolver.h"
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

void postSearchStatus(Core::UserFeedback::IFeedbackSink *sink,
                      Core::UserFeedback::Severity severity,
                      std::string summary) {
  if (sink) {
    sink->postStatus({
        .severity = severity,
        .summary = std::move(summary),
        .source = "Search",
    });
  } else if (severity == Core::UserFeedback::Severity::Warning) {
    spdlog::warn("{}", summary);
  } else {
    spdlog::info("{}", summary);
  }
}

void saveSettingsIfDirty(const AppWiringContext &ctx) {
  if (ctx.dialogs && ctx.dialogs->find_item.consumeSettingsDirty() &&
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
    for (const auto &child : container->getContainerItems()) {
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
    const AppWiringContext &ctx,
    const UI::Panels::OpenPropertiesAction &action) {
  if (!ctx.tab_manager || !ctx.dialogs) {
    return;
  }

  auto *session = ctx.tab_manager->getActiveSession();
  Domain::ChunkedMap *map = session ? session->getMap() : nullptr;
  if (!session || !map || action.entity_instance_id == 0u) {
    postSearchStatus(
        ctx.feedback_service, Core::UserFeedback::Severity::Warning,
        "Target no longer exists on tile - refresh search results.");
    return;
  }

  const auto target =
      Services::Properties::PropertyTargetResolver::resolveByInstanceId(
          *map, action.position, action.entity_instance_id);
  if (!target.isValid()) {
    postSearchStatus(
        ctx.feedback_service, Core::UserFeedback::Severity::Warning,
        "Target no longer exists on tile - refresh search results.");
    return;
  }

  auto *cd = ctx.version_manager ? ctx.version_manager->getClientData()
                                 : session->getClientData();
  const Brushes::BrushRegistry *brushes =
      ctx.brush_system ? &ctx.brush_system->getRegistry() : nullptr;
  if (!ctx.dialogs->entity_properties_controller.openForTarget(
          target,
          Presentation::EntityPropertiesController::OpenContext{
              .window = &ctx.dialogs->entity_properties,
              .find_item_dialog = &ctx.dialogs->find_item,
              .map = map,
              .client_data = cd,
              .brushes = brushes,
              .uniqueness_index = &session->getUniquenessIndex(),
              .session_id = session->getID(),
              .map_mutation_epoch = session->getMapMutationEpoch(),
              .show_notifications = true,
              .document = session,
              .history = session,
              .feedback = ctx.feedback_service,
          })) {
    postSearchStatus(
        ctx.feedback_service, Core::UserFeedback::Severity::Warning,
        "Target no longer exists on tile - refresh search results.");
  }
}

void selectMultipleTilesFromSearch(
    const AppWiringContext &ctx,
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
  postSearchStatus(
      ctx.feedback_service, Core::UserFeedback::Severity::Info,
      std::format("Selected {} {}.", selected_tiles,
                  selected_tiles == 1 ? "tile" : "tiles"));
}

void clearSingleItemFromSearch(
    const AppWiringContext &ctx,
    const UI::Panels::ClearItemPropertiesAction &act) {
  if (!ctx.tab_manager || !ctx.dialogs || !ctx.feedback_service) {
    return;
  }
  auto *session = ctx.tab_manager->getActiveSession();
  Domain::ChunkedMap *map = session ? session->getMap() : nullptr;
  if (!session || !map) {
    return;
  }

  const auto sid = session->getID();
  const auto status = ctx.dialogs->search_clear_controller.requestClear(
      Presentation::SearchClearConfirmController::RequestContext{
          .feedback = ctx.feedback_service,
          .map = map,
          .history = &session->getHistoryManager(),
          .session_id = sid,
          .targets = {{act.position, act.entity_instance_id}},
          .scope_label = act.item_name,
          .operation_label = "Clear Item Properties",
          .is_single_item = true,
          .on_mutated =
              [tabs = ctx.tab_manager, sid](
                  std::span<const Domain::Position> mutated, size_t) {
                if (tabs && !mutated.empty()) {
                  if (auto *live = tabs->findSessionById(sid)) {
                    live->notifyTilesMutated(mutated);
                  }
                }
              },
          .show_notifications = true,
      });
  if (status == Presentation::ClearRequestStatus::NothingClearable) {
    postSearchStatus(ctx.feedback_service, Core::UserFeedback::Severity::Info,
                     "Item has no clearable properties.");
  } else if (status == Presentation::ClearRequestStatus::TargetsMissing) {
    postSearchStatus(
        ctx.feedback_service, Core::UserFeedback::Severity::Warning,
        "Target no longer exists on tile - refresh search results.");
  }
}

void clearGroupItemsFromSearch(
    const AppWiringContext &ctx,
    const UI::Panels::ClearGroupPropertiesAction &act) {
  if (!ctx.tab_manager || !ctx.dialogs || !ctx.feedback_service) {
    return;
  }
  auto *session = ctx.tab_manager->getActiveSession();
  Domain::ChunkedMap *map = session ? session->getMap() : nullptr;
  if (!session || !map) {
    return;
  }

  const auto sid = session->getID();
  const std::string op_label =
      act.is_multi_selection ? std::string("Clear Selected Item Properties")
                             : std::string("Clear Group Item Properties");
  const auto status = ctx.dialogs->search_clear_controller.requestClear(
      Presentation::SearchClearConfirmController::RequestContext{
          .feedback = ctx.feedback_service,
          .map = map,
          .history = &session->getHistoryManager(),
          .session_id = sid,
          .targets = act.targets,
          .scope_label = act.group_title,
          .operation_label = op_label,
          .is_single_item = false,
          .on_mutated =
              [tabs = ctx.tab_manager, sid](
                  std::span<const Domain::Position> mutated, size_t) {
                if (tabs && !mutated.empty()) {
                  if (auto *live = tabs->findSessionById(sid)) {
                    live->notifyTilesMutated(mutated);
                  }
                }
              },
          .show_notifications = true,
      });
  if (status == Presentation::ClearRequestStatus::NothingClearable) {
    postSearchStatus(ctx.feedback_service, Core::UserFeedback::Severity::Info,
                     act.is_multi_selection
                         ? "No clearable item properties found in selection."
                         : "No clearable item properties found in group.");
  } else if (status == Presentation::ClearRequestStatus::TargetsMissing) {
    postSearchStatus(
        ctx.feedback_service, Core::UserFeedback::Severity::Warning,
        "Targets no longer exist on map - refresh search results.");
  }
}

} // namespace

void SearchMediator::wire(const AppWiringContext &ctx) {
  ctx_ = ctx;
  auto *ui = ctx_.ui;
  auto *search_controller = ui ? ui->search_controller.get() : nullptr;
  auto *results_panel = ui ? ui->search_results_panel.get() : nullptr;

  if (search_controller) {
    search_controller->setSessionResolver(
        [tab_manager = ctx_.tab_manager](
            Controllers::SessionID sid) -> Controllers::SearchSessionBinding {
          if (!tab_manager) {
            return {};
          }
          auto *session = tab_manager->findSessionById(sid);
          if (!session) {
            return {};
          }
          return Controllers::SearchSessionBinding{
              .map = session->getMap(),
              .search_state = &session->getSearchState(),
              .selection = &session->getSelectionService(),
              .mutation_epoch = session->getMapMutationEpoch(),
          };
        });

    search_controller->setOnSearchStarted(
        [results_panel](Controllers::SessionID /*sid*/) {
          if (results_panel) {
            results_panel->open();
            results_panel->requestFocus();
          }
        });

    search_controller->setOnSearchCompleted(
        [results_panel](Controllers::SessionID /*sid*/,
                        size_t /*total_matches*/) {
          if (results_panel) {
            results_panel->invalidateProjection();
          }
        });
  }

  if (ui && ui->menu_bar) {
    ui->menu_bar->setFindItemCallback(
        [this](SearchScope scope, FindItemDefaultAction default_action) {
          openFindItemDialog(scope, default_action);
        });

    ui->menu_bar->setSearchCategoryCallback(
        [this](SearchCategory category, SearchScope scope) {
          auto *sc = ctx_.ui ? ctx_.ui->search_controller.get() : nullptr;
          if (!sc || !ctx_.tab_manager) {
            return;
          }
          auto *session = ctx_.tab_manager->getActiveSession();
          if (!session || !session->getMap()) {
            return;
          }
          if (scope == SearchScope::Selection &&
              session->getSelectionService().isEmpty()) {
            return;
          }
          sc->startCategorySearch(session->getID(), category, scope);
        });

    ui->menu_bar->setShowSearchResultsCallback([results_panel]() {
      if (results_panel) {
        results_panel->open();
        results_panel->requestFocus();
      }
    });
  }

  if (ui && ui->hotkey_controller) {
    ui->hotkey_controller->setFindItemCallback([this]() {
      openFindItemDialog(SearchScope::Map, FindItemDefaultAction::SearchMap);
    });
    ui->hotkey_controller->setJumpToItemCallback([this]() {
      openFindItemDialog(SearchScope::Map, FindItemDefaultAction::SelectItem);
    });
  }

  if (ui && ui->workspace_controller) {
    ui->workspace_controller->setSearchSessionBoundCallback(
        [this](const Core::IEditorSessionView *session,
               const Services::ClientDataService *client_data) {
          onSessionBound(session, client_data);
        });
    ui->workspace_controller->setSearchSessionUnboundCallback(
        [this]() { onClientUnloaded(); });
  }
}

void SearchMediator::onTabChanged(const AppLogic::EditorSession *session) {
  if (ctx_.dialogs) {
    ctx_.dialogs->search_clear_controller.cancel();
  }
  if (ctx_.ui && ctx_.ui->search_controller) {
    if (session) {
      ctx_.ui->search_controller->setActiveSession(session->getID());
    } else {
      ctx_.ui->search_controller->clearActiveSession();
    }
  }
  if (ctx_.ui && ctx_.ui->search_results_panel) {
    ctx_.ui->search_results_panel->invalidateProjection();
  }
}

void SearchMediator::onSessionBound(const Core::IEditorSessionView *session,
                                    const Services::ClientDataService *client_data) {
  if (ctx_.ui && ctx_.ui->search_controller) {
    const Brushes::BrushRegistry *registry =
        ctx_.brush_system ? &ctx_.brush_system->getRegistry() : nullptr;
    ctx_.ui->search_controller->setClientContext(client_data, registry);
    if (session) {
      ctx_.ui->search_controller->setActiveSession(session->getID());
    } else {
      ctx_.ui->search_controller->clearActiveSession();
    }
  }
  if (ctx_.ui && ctx_.ui->search_results_panel) {
    ctx_.ui->search_results_panel->invalidateProjection();
  }
}

void SearchMediator::onClientUnloaded() {
  if (ctx_.dialogs) {
    ctx_.dialogs->search_clear_controller.cancel();
  }
  if (ctx_.tab_manager) {
    const int count = ctx_.tab_manager->getTabCount();
    for (int i = 0; i < count; ++i) {
      if (auto *session = ctx_.tab_manager->getSession(i)) {
        session->getSearchState().dismissCanvasPulse();
      }
    }
    if (auto *active = ctx_.tab_manager->getActiveSession()) {
      active->getSearchState().dismissCanvasPulse();
    }
  }
  if (ctx_.ui && ctx_.ui->search_controller) {
    ctx_.ui->search_controller->onClientDataUnloaded();
  }
  if (ctx_.dialogs) {
    auto *app_settings = ctx_.settings_registry
                             ? &ctx_.settings_registry->getAppSettings()
                             : nullptr;
    ctx_.dialogs->find_item.close(app_settings);
    saveSettingsIfDirty(ctx_);
  }
  if (ctx_.ui && ctx_.ui->search_results_panel) {
    ctx_.ui->search_results_panel->invalidateProjection();
  }
}

void SearchMediator::openFindItemDialog(SearchScope scope,
                                        FindItemDefaultAction default_action) {
  if (!ctx_.dialogs || !ctx_.tab_manager || !ctx_.version_manager ||
      !ctx_.version_manager->hasClientData()) {
    return;
  }
  if (ctx_.dialogs->entity_properties_controller.ownsFindItemPicker()) {
    return;
  }

  auto *session = ctx_.tab_manager->getActiveSession();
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

  auto *app_settings = ctx_.settings_registry
                           ? &ctx_.settings_registry->getAppSettings()
                           : nullptr;
  ctx_.dialogs->find_item.open(opts, app_settings);
}

void SearchMediator::handleFindItemResult(
    UI::Dialogs::FindItemDialogResult &&result) {
  auto *sc = ctx_.ui ? ctx_.ui->search_controller.get() : nullptr;
  auto getActiveSessionId = [this]() -> std::optional<Controllers::SessionID> {
    if (!ctx_.tab_manager) {
      return std::nullopt;
    }
    auto *session = ctx_.tab_manager->getActiveSession();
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
          if (!sid || !sc) {
            return;
          }
          if (action.is_creature) {
            sc->startCreatureSearch(*sid, std::move(action.creature_name),
                                    action.scope);
          } else {
            sc->startItemSearch(*sid, action.server_id, action.scope);
          }
        } else if constexpr (std::is_same_v<
                                 T, UI::Dialogs::SearchFilteredAction>) {
          const auto sid = getActiveSessionId();
          if (!sid || !sc) {
            return;
          }
          sc->startQuery(*sid, std::move(action.search_query));
        } else if constexpr (std::is_same_v<T,
                                            UI::Dialogs::ConfirmItemAction>) {
          const auto sid = getActiveSessionId();
          if (!sid || !sc) {
            return;
          }
          if (action.is_creature) {
            sc->startCreatureSearch(*sid, std::move(action.creature_name),
                                    action.scope);
          } else {
            sc->startItemSearch(*sid, action.server_id, action.scope);
          }
        } else if constexpr (std::is_same_v<T, UI::Dialogs::SelectItemAction>) {
          if (action.is_creature) {
            selectItemInPalette(action.creature_name, action.is_npc);
          } else {
            selectItemInPalette(action.server_id, false);
          }
        }
      },
      std::move(result));
}

void SearchMediator::handleSearchResultsAction(
    const UI::Panels::SearchResultsPanelAction &action) {
  auto *map_panel = ctx_.ui ? ctx_.ui->map_panel.get() : nullptr;
  auto *sc = ctx_.ui ? ctx_.ui->search_controller.get() : nullptr;
  std::visit(
      [&](const auto &act) {
        using T = std::decay_t<decltype(act)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          return;
        } else if constexpr (std::is_same_v<T, UI::Panels::JumpToEntryAction>) {
          if (map_panel) {
            map_panel->centerOnTile(act.position);
          }
          if (ctx_.tab_manager) {
            if (auto *session = ctx_.tab_manager->getActiveSession()) {
              if (isSearchTargetLiveOnMap(session->getMap(), act)) {
                session->getSearchState().armCanvasPulse(
                    act.position, act.entity_instance_id, act.item_id, act.kind);
              } else {
                session->getSearchState().dismissCanvasPulse();
                postSearchStatus(
                    ctx_.feedback_service, Core::UserFeedback::Severity::Warning,
                    "Target was moved or removed - click Refresh to rescan.");
              }
            }
          }
        } else if constexpr (std::is_same_v<T,
                                            UI::Panels::JumpToPositionAction>) {
          if (map_panel) {
            map_panel->centerOnTile(act.position);
          }
          if (ctx_.tab_manager) {
            if (auto *session = ctx_.tab_manager->getActiveSession()) {
              session->getSearchState().dismissCanvasPulse();
            }
          }
        } else if constexpr (std::is_same_v<T, UI::Panels::SelectTileAction>) {
          if (map_panel) {
            map_panel->centerOnTile(act.position);
          }
          if (ctx_.tab_manager) {
            if (auto *session = ctx_.tab_manager->getActiveSession();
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
          selectMultipleTilesFromSearch(ctx_, act);
        } else if constexpr (std::is_same_v<T,
                                            UI::Panels::CopyPositionAction>) {
          postSearchStatus(ctx_.feedback_service,
                           Core::UserFeedback::Severity::Info,
                           std::format("Copied position: {}, {}, {}",
                                       act.position.x, act.position.y,
                                       act.position.z));
        } else if constexpr (std::is_same_v<
                                 T, UI::Panels::CopyBatchPositionsAction>) {
          postSearchStatus(
              ctx_.feedback_service, Core::UserFeedback::Severity::Info,
              std::format("Copied {} {} to clipboard.", act.count,
                          act.count == 1 ? "position" : "positions"));
        } else if constexpr (std::is_same_v<T,
                                            UI::Panels::OpenPropertiesAction>) {
          openPropertiesForSearchResult(ctx_, act);
        } else if constexpr (std::is_same_v<
                                 T, UI::Panels::SelectInPaletteAction>) {
          selectItemInPalette(act.key, act.is_npc);
        } else if constexpr (std::is_same_v<
                                 T, UI::Panels::ClearItemPropertiesAction>) {
          clearSingleItemFromSearch(ctx_, act);
        } else if constexpr (std::is_same_v<
                                 T, UI::Panels::ClearGroupPropertiesAction>) {
          clearGroupItemsFromSearch(ctx_, act);
        } else if constexpr (std::is_same_v<T,
                                            UI::Panels::RefreshSearchAction>) {
          if (ctx_.tab_manager && sc) {
            if (auto *session = ctx_.tab_manager->getActiveSession()) {
              sc->refreshCurrentSearch(session->getID());
            }
          }
        } else if constexpr (std::is_same_v<T,
                                            UI::Panels::CancelSearchAction>) {
          if (ctx_.tab_manager && sc) {
            if (auto *session = ctx_.tab_manager->getActiveSession()) {
              sc->cancelActiveSearch(session->getID());
            }
          }
        } else if constexpr (std::is_same_v<T,
                                            UI::Panels::OpenFindItemAction>) {
          openFindItemDialog(SearchScope::Map,
                             FindItemDefaultAction::SearchMap);
        }
      },
      action);
}

void SearchMediator::selectItemInPalette(const FindItemSelectionKey &key,
                                         bool is_npc) {
  if (!ctx_.brush_system || !ctx_.mode_coordinator) {
    return;
  }

  Brushes::BrushRegistry &registry = ctx_.brush_system->getRegistry();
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
            ctx_.version_manager ? ctx_.version_manager->getClientData()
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

  ctx_.mode_coordinator->activateBrush(brush,
                                       Core::BrushActivationReason::UserPick);
  if (ctx_.ui && ctx_.ui->palette_window_manager) {
    ctx_.ui->palette_window_manager->jumpToBrush("", "", brush);
  }
}

} // namespace MapEditor
