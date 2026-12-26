#include "Application/ReplaceMediator.h"

#include "Application/ClientVersionManager.h"
#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/WorkspaceController.h"
#include "Core/Config.h"
#include "Core/FloorIterator.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ItemDefinitionStore.h"
#include "Presentation/MainWindow.h"
#include "Presentation/MenuBar.h"
#include "Presentation/NotificationHelper.h"
#include "Presentation/Overlays/ReplacePreviewOverlay.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Replace/BrushAutoMatcher.h"
#include "Services/SettingsRegistry.h"
#include "Services/ViewSettings.h"
#include "UI/Dialogs/Replace/OklabTuningDialog.h"
#include "UI/Dialogs/Replace/ReplaceDialog.h"
#include "UI/Map/MapPanel.h"

#include <algorithm>
#include <imgui.h>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace MapEditor {
namespace {

[[nodiscard]] Domain::Replace::OklabMatchMode
clampOklabMatchMode(int raw) noexcept {
  return static_cast<Domain::Replace::OklabMatchMode>(
      Services::normalizeReplaceToolOklabMatchMode(raw));
}

[[nodiscard]] Domain::Replace::OklabSortMode
clampOklabSortMode(int raw) noexcept {
  return static_cast<Domain::Replace::OklabSortMode>(
      Services::normalizeReplaceToolOklabSortMode(raw));
}

[[nodiscard]] Domain::Replace::SuggestionFilterMode
clampHardFilter(int raw) noexcept {
  return static_cast<Domain::Replace::SuggestionFilterMode>(
      Services::normalizeReplaceToolOklabHardFilter(raw));
}

[[nodiscard]] Domain::Replace::OklabBadgeMetric
clampBadgeMetric(int raw) noexcept {
  return static_cast<Domain::Replace::OklabBadgeMetric>(
      Services::normalizeReplaceToolOklabBadgeMetric(raw));
}

} // namespace

ReplaceMediator::ReplaceMediator()
    : selection_forwarder_(*this), selection_observer_(&selection_forwarder_) {}

ReplaceMediator::~ReplaceMediator() { selection_observer_.reset(); }

void ReplaceMediator::wire(const Context &ctx) {
  ctx_ = ctx;
  modals_.bind(ReplaceModalCoordinator::Refs{
      .controller = ctx_.replace_controller,
      .replace_dialog = ctx_.replace_dialog,
      .oklab_tuning_dialog = ctx_.oklab_tuning_dialog,
      .rule_chance_dialog = ctx_.rule_chance_dialog,
      .rule_name_dialog = ctx_.rule_name_dialog,
      .replace_confirm = ctx_.replace_confirm,
      .replace_unsaved_rules = ctx_.replace_unsaved_rules,
  });

  if (ctx_.app_settings) {
    const auto &rt = ctx_.app_settings->replaceTool;
    if (ctx_.replace_controller) {
      ctx_.replace_controller->setDefaultPreferences(
          clampOklabMatchMode(rt.oklab_match_mode),
          clampOklabSortMode(rt.oklab_sort_mode),
          clampHardFilter(rt.oklab_hard_filter),
          clampBadgeMetric(rt.oklab_badge_metric), rt.strict_door_matching);
    }
    if (ctx_.replace_dialog) {
      ctx_.replace_dialog->setViewSettings(rt);
    }
  }

  if (ctx_.replace_controller) {
    ctx_.replace_controller->setSessionResolver(
        [this](Controllers::SessionID sid) {
          return resolveSessionBinding(sid);
        });
    ctx_.replace_controller->setOnConfirmExecuteRequested(
        [this](std::string title, std::string message) {
          const auto sid =
              ctx_.replace_controller
                  ? ctx_.replace_controller->getActiveSessionId().value_or(0u)
                  : 0u;
          modals_.confirmExecuteReplace(sid, std::move(title),
                                        std::move(message));
        });
    ctx_.replace_controller->setOnAutoMatchFeedback(
        [](std::string /*title*/, std::string message, bool has_warnings) {
          if (has_warnings) {
            Presentation::showWarning(message);
          } else {
            Presentation::showInfo(message);
          }
        });
  }

  if (ctx_.hotkey) {
    ctx_.hotkey->setReplaceItemsCallback(
        [this]() { openForActiveSession(false); });
  }
  if (ctx_.menu_bar) {
    ctx_.menu_bar->setReplaceItemsCallback(
        [this]() { openForActiveSession(false); });
    ctx_.menu_bar->setReplaceOnSelectionCallback(
        [this]() { openForActiveSession(true); });
  }
  if (ctx_.main_window) {
    ctx_.main_window->setReplaceSelectedTilesCallback(
        [this]() { openForActiveSelectedItems(); });
  }
  if (ctx_.workspace_controller) {
    ctx_.workspace_controller->setReplaceSessionBoundCallback(
        [this](AppLogic::EditorSession *session) { onSessionBound(session); });
    ctx_.workspace_controller->setReplaceSessionUnboundCallback(
        [this]() { onAllSessionsClosed(); });
  }
}

Controllers::ReplaceSessionBinding
ReplaceMediator::resolveSessionBinding(Controllers::SessionID sid) const {
  if (!ctx_.tab_manager) {
    return {};
  }

  AppLogic::EditorSession *session = nullptr;
  for (int i = 0; i < ctx_.tab_manager->getTabCount(); ++i) {
    if (auto *cand = ctx_.tab_manager->getSession(i);
        cand && cand->getID() == sid) {
      session = cand;
      break;
    }
  }
  if (!session) {
    return {};
  }

  auto *client_data =
      ctx_.version_manager ? ctx_.version_manager->getClientData() : nullptr;
  auto *registry =
      ctx_.brush_system ? &ctx_.brush_system->getRegistry() : nullptr;

  return Controllers::ReplaceSessionBinding{
      .map = session->getMap(),
      .item_store =
          client_data ? &client_data->getItemDefinitionStore() : nullptr,
      .sprite_source = client_data ? client_data->getSpriteSource() : nullptr,
      .history = &session->getHistoryManager(),
      .selection = &session->getSelectionService(),
      .brush_registry = registry,
      .catalog_epoch = client_data ? client_data->getCatalogEpoch() : 0u,
      .brush_epoch = registry ? registry->getMutationEpoch() : 0u,
      .map_mutation_epoch = session->getMapMutationEpoch(),
      .build_viewport_region = [this]() { return buildViewportRegion(); },
      .notify_tiles_mutated =
          [tab_mgr = ctx_.tab_manager, sid](
              std::span<const Domain::Position> positions) {
            if (!tab_mgr || positions.empty()) {
              return;
            }
            for (int i = 0; i < tab_mgr->getTabCount(); ++i) {
              if (auto *s = tab_mgr->getSession(i); s && s->getID() == sid) {
                s->notifyTilesMutated(positions);
                return;
              }
            }
          },
  };
}

Domain::Replace::ViewportRegion ReplaceMediator::buildViewportRegion() const {
  Domain::Replace::ViewportRegion region;
  if (!ctx_.map_panel) {
    return region;
  }

  const glm::vec2 vp_pos = ctx_.map_panel->getViewportPos();
  const glm::vec2 vp_size = ctx_.map_panel->getViewportSize();
  if (vp_size.x <= 0.0f || vp_size.y <= 0.0f) {
    return region;
  }

  const int current_floor = ctx_.map_panel->getCurrentFloor();
  const bool show_all = !ctx_.view_settings || ctx_.view_settings->show_all_floors;
  const auto vis_mode = ctx_.view_settings
                            ? ctx_.view_settings->floor_visibility_mode
                            : Core::FloorVisibilityMode::ClientVisible;
  const auto range = Core::FloorIterator::calculateRangeWithToggle(
      current_floor, show_all, vis_mode);

  const Domain::Position tl = ctx_.map_panel->screenToTile(vp_pos);
  const Domain::Position br = ctx_.map_panel->screenToTile(vp_pos + vp_size);
  const int32_t min_x = std::min(tl.x, br.x) - 1;
  const int32_t max_x = std::max(tl.x, br.x) + 1;
  const int32_t min_y = std::min(tl.y, br.y) - 1;
  const int32_t max_y = std::max(tl.y, br.y) + 1;
  const float cur_off =
      Core::FloorIterator::getFloorOffset(current_floor, current_floor);

  for (int z = range.start_z; z >= range.end_z; --z) {
    const float tgt_off =
        Core::FloorIterator::getFloorOffset(current_floor, z);
    const int32_t shift = static_cast<int32_t>(
        (tgt_off - cur_off) / Config::Rendering::TILE_SIZE);
    region.floors.push_back(Domain::Replace::ViewportFloorSlice{
        .z = static_cast<int16_t>(z),
        .bounds = {min_x + shift, min_y + shift, max_x + shift, max_y + shift},
    });
  }
  return region;
}

void ReplaceMediator::openForActiveSession(bool selection_only) {
  if (!ctx_.tab_manager || !ctx_.replace_controller || !ctx_.replace_dialog) {
    return;
  }
  auto *session = ctx_.tab_manager->getActiveSession();
  if (!session || !session->getMap()) {
    return;
  }
  bindSelectionObserver(session);
  ctx_.replace_controller->open(session->getID(), selection_only);
  ctx_.replace_dialog->open();
  ctx_.replace_dialog->raise();
  last_focus_epoch_ = ctx_.replace_controller->getFocusRequestEpoch();
}

void ReplaceMediator::openForActiveSelectedItems() {
  if (!ctx_.tab_manager || !ctx_.replace_controller || !ctx_.replace_dialog) {
    return;
  }
  auto *session = ctx_.tab_manager->getActiveSession();
  if (!session || !session->getMap()) {
    return;
  }
  bindSelectionObserver(session);
  ctx_.replace_controller->openForSelectedItems(session->getID());
  ctx_.replace_dialog->open();
  ctx_.replace_dialog->raise();
  last_focus_epoch_ = ctx_.replace_controller->getFocusRequestEpoch();
}

void ReplaceMediator::syncPreviewOverlay(
    AppLogic::EditorSession *session,
    Services::ClientDataService *client_data) {
  if (!ctx_.map_panel) {
    return;
  }
  if (!session || !client_data || !ctx_.replace_controller) {
    ctx_.map_panel->setReplacePreview(nullptr, false);
    return;
  }
  const float tile_px =
      Config::Rendering::TILE_SIZE * std::max(0.01f, ctx_.map_panel->getZoom());
  ctx_.replace_controller->setPreviewHighlightOnlyHint(
      session->getID(),
      tile_px < Presentation::ReplacePreviewOverlay::kFarZoomHighlightThresholdPx);
  ctx_.map_panel->setReplacePreview(
      ctx_.replace_controller->getActivePreviewSnapshot(),
      ctx_.replace_controller->isActivePreviewHoldBefore());
}

void ReplaceMediator::renderEditorWindow(
    AppLogic::EditorSession *session, Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager) {
  if (!ctx_.replace_dialog || !ctx_.replace_controller) return;
  auto closeWindows = [&]() {
    if (ctx_.replace_dialog->isOpen()) ctx_.replace_dialog->close();
    if (ctx_.oklab_tuning_dialog && ctx_.oklab_tuning_dialog->isOpen()) {
      ctx_.oklab_tuning_dialog->close();
    }
  };
  if (!session || !client_data) { closeWindows(); return; }

  const Controllers::SessionID sid = session->getID();
  if (!ctx_.replace_controller->isWindowOpen(sid)) {
    closeWindows();
    flushDeferredSettingsSave();
    return;
  }

  if (!ctx_.replace_dialog->isOpen()) ctx_.replace_dialog->open();
  if (const uint64_t ep = ctx_.replace_controller->getFocusRequestEpoch();
      ep != last_focus_epoch_) {
    last_focus_epoch_ = ep;
    ctx_.replace_dialog->raise();
  }

  const auto *state = ctx_.replace_controller->findSessionState(sid);
  if (!state) return;

  refreshAllItemsCache(*client_data);
  const auto saved_names = ctx_.replace_controller->listRuleSetNames();
  const auto plan_progress = ctx_.replace_controller->getPlanProgress();
  const auto *registry =
      ctx_.brush_system ? &ctx_.brush_system->getRegistry() : nullptr;

  bool settings_dirty = false;
  const UI::Dialogs::ReplaceDialogRenderContext rctx{
      .rule_model = &state->rule_model,
      .item_store = &client_data->getItemDefinitionStore(),
      .client_data = client_data,
      .technical_items = ctx_.technical_items,
      .sprite_manager = sprite_manager,
      .brush_registry = registry,
      .visual_similarity =
          &ctx_.replace_controller->getVisualSimilarityService(),
      .catalog_epoch = client_data->getCatalogEpoch(),
      .brush_epoch = registry ? registry->getMutationEpoch() : 0u,
      .scope = state->scope,
      .has_selection = !session->getSelectionService().isEmpty(),
      .all_items = cached_all_items_,
      .viewport_items = state->viewport_items,
      .selection_items = state->selection_items,
      .suggestions_none = state->suggestions.classic_none,
      .suggestions_similar = state->suggestions.classic_similar,
      .suggestions_exact = state->suggestions.classic_exact,
      .oklab_hybrid_results = state->suggestions.oklab_hybrid,
      .last_rerank_gate_count = state->suggestions.last_rerank_gate_count,
      .oklab_tuning = state->oklab_tuning,
      .oklab_tuning_open =
          ctx_.oklab_tuning_dialog && ctx_.oklab_tuning_dialog->isOpen(),
      .indexing_progress = ctx_.replace_controller->getVisualIndexingProgress(),
      .row_telemetry = state->row_telemetry,
      .saved_rule_names = saved_names,
      .active_rule_set_name = state->active_rule_set_name,
      .rules_dirty = state->rules_dirty,
      .rules_just_saved = state->rules_just_saved,
      .live_preview_enabled = state->live_preview_enabled,
      .preview_hold_before = state->preview_hold_before,
      .preview_affected_tiles =
          static_cast<size_t>(state->preview_snapshot.total_affected_tiles),
      .post_borderize = state->post_borderize,
      .is_planning = ctx_.replace_controller->isPlanRunning(),
      .planning_progress = plan_progress.fraction(),
      .planning_done_units = plan_progress.completed_units,
      .planning_total_units = plan_progress.total_units,
      .selected_suggestion_item_id = state->selected_suggestion_item_id,
      .view_settings =
          ctx_.app_settings ? &ctx_.app_settings->replaceTool : nullptr,
      .settings_dirty_out = &settings_dirty,
      .ui_animation_mode = ctx_.app_settings
                               ? ctx_.app_settings->uiAnimationMode
                               : UiAnimationMode::OnHover,
      .show_decay_markers =
          !ctx_.app_settings || ctx_.app_settings->paletteShowDecayMarkers,
      .tooltips_enabled =
          !ctx_.app_settings || ctx_.app_settings->paletteTooltipEnabled,
      .tooltip_delay_ms =
          ctx_.app_settings
              ? ctx_.app_settings->paletteTooltipDelayMs
              : Services::AppSettings::DEFAULT_PALETTE_TOOLTIP_DELAY_MS,
      .tooltip_tile_size =
          ctx_.app_settings
              ? ctx_.app_settings->paletteTooltipTileSize
              : Services::AppSettings::DEFAULT_PALETTE_TOOLTIP_TILE_SIZE,
  };

  const auto actions = ctx_.replace_dialog->render(rctx);
  if (settings_dirty) settings_save_pending_ = true;
  for (const auto &action : actions) dispatchAction(sid, action);

  if (ctx_.oklab_tuning_dialog && ctx_.oklab_tuning_dialog->isOpen()) {
    if (!ctx_.replace_controller->isWindowOpen(sid)) {
      ctx_.oklab_tuning_dialog->close();
    } else if (const auto *cur = ctx_.replace_controller->findSessionState(sid)) {
      const auto res = ctx_.oklab_tuning_dialog->render({
          .params = cur->oklab_tuning,
          .last_rerank_gate_count = cur->suggestions.last_rerank_gate_count,
          .oklab_result_count = cur->suggestions.oklab_hybrid.size(),
      });
      if (res.params_changed) {
        ctx_.replace_controller->setOklabTuningParams(sid, res.updated_params);
        syncOklabPrefsToAppSettings(res.updated_params);
      }
    }
  }
  flushDeferredSettingsSave();
}

void ReplaceMediator::renderModals(AppLogic::EditorSession *session,
                                   Services::ClientDataService *client_data,
                                   Services::SpriteManager *sprite_manager) {
  modals_.render(
      session ? session->getID() : 0u,
      client_data ? &client_data->getItemDefinitionStore() : nullptr,
      sprite_manager);
}

void ReplaceMediator::applyBrushWeightsToRow(Controllers::SessionID sid,
                                             size_t row) {
  auto *ctrl = ctx_.replace_controller;
  if (!ctrl) {
    return;
  }
  auto &rm = ctrl->getRuleModelMut(sid);
  const auto *rule = rm.getRule(row);
  if (!rule || rule->targets.empty()) {
    return;
  }

  std::vector<uint16_t> ids;
  ids.reserve(rule->targets.size());
  for (const auto &t : rule->targets) {
    ids.push_back(t.id);
  }
  const auto *cd =
      ctx_.version_manager ? ctx_.version_manager->getClientData() : nullptr;
  const auto weights =
      Services::Replace::BrushAutoMatcher::extractBrushWeightsForTargets(
          ids,
          Services::Replace::BrushAutoMatchContext{
              .item_store = cd ? &cd->getItemDefinitionStore() : nullptr,
              .brush_registry = ctx_.brush_system
                                    ? &ctx_.brush_system->getRegistry()
                                    : nullptr,
          });
  if (weights && rm.setTargetProbabilities(row, *weights)) {
    ctrl->notifyRulesMutated(sid);
  } else if (!weights) {
    Presentation::showInfo(
        "Targets do not share a single weighted brush bucket.");
  }
}

void ReplaceMediator::dispatchAction(
    Controllers::SessionID sid,
    const UI::Dialogs::ReplaceDialogAction &action) {
  using namespace UI::Dialogs;
  auto *ctrl = ctx_.replace_controller;
  if (!ctrl) {
    return;
  }
  auto &rm = ctrl->getRuleModelMut(sid);
  auto notifyIf = [&](bool mutated) {
    if (mutated) {
      ctrl->notifyRulesMutated(sid);
    }
  };

  std::visit(
      [&](const auto &a) {
        using T = std::decay_t<decltype(a)>;
        if constexpr (std::is_same_v<T, SelectSuggestionSourceAction>) {
          ctrl->selectSuggestionSourceItem(sid, a.item_id);
        } else if constexpr (std::is_same_v<T, RefreshViewportLibraryAction>) {
          ctrl->refreshViewportItems(sid);
        } else if constexpr (std::is_same_v<T, AddAllLibraryItemsAsRulesAction> ||
                             std::is_same_v<T, AddRuleSourcesAction>) {
          notifyIf(rm.addRulesWithSources(a.item_ids) > 0u);
        } else if constexpr (std::is_same_v<T, DropItemsOnRuleAction>) {
          notifyIf(rm.applyExternalDrop({a.zone, a.row, a.replace_target_index,
                                         a.item_ids})
                       .mutated);
        } else if constexpr (std::is_same_v<T, MoveRuleCellAction>) {
          notifyIf(rm.moveCell({a.from_row, a.from_column, a.from_index,
                                a.to_zone, a.to_row, a.replace_target_index}));
        } else if constexpr (std::is_same_v<T, RemoveRuleCellAction>) {
          notifyIf(a.column == Services::Replace::CellColumn::Source
                       ? rm.removeSource(a.row, a.index)
                       : rm.removeTarget(a.row, a.index));
        } else if constexpr (std::is_same_v<T, DeleteRuleRowAction>) {
          notifyIf(rm.removeRule(a.row));
        } else if constexpr (std::is_same_v<T, DuplicateRuleRowAction>) {
          notifyIf(rm.duplicateRow(a.row).has_value());
        } else if constexpr (std::is_same_v<T, CycleRuleActionAction>) {
          notifyIf(rm.cycleRuleAction(a.row));
        } else if constexpr (std::is_same_v<T, SetRuleActionAction>) {
          notifyIf(rm.setRuleAction(a.row, a.action, a.remove));
        } else if constexpr (std::is_same_v<T, ToggleRuleRemoveAction>) {
          notifyIf(rm.toggleRuleRemoval(a.row));
        } else if constexpr (std::is_same_v<T, OpenChanceDialogAction>) {
          if (const auto *rule = rm.getRule(a.row)) {
            modals_.openChanceEditor(a.row, *rule);
          }
        } else if constexpr (std::is_same_v<T, BeginChanceScrubAction>) {
          rm.pushUndoSnapshot();
        } else if constexpr (std::is_same_v<T, LiveChanceScrubAction>) {
          notifyIf(rm.setTargetProbabilitiesWithoutUndo(a.row, a.probs));
        } else if constexpr (std::is_same_v<T, CommitChancePopoverAction>) {
          notifyIf(rm.setTargetProbabilities(a.row, a.probs));
        } else if constexpr (std::is_same_v<T, ApplyBrushWeightsAction>) {
          applyBrushWeightsToRow(sid, a.row);
        } else if constexpr (std::is_same_v<T, DistributeEvenlyAction>) {
          notifyIf(rm.distributeEvenly(a.row));
        } else if constexpr (std::is_same_v<T, RuleUndoAction>) {
          notifyIf(rm.undo());
        } else if constexpr (std::is_same_v<T, RuleRedoAction>) {
          notifyIf(rm.redo());
        } else if constexpr (std::is_same_v<T, ClearAllRulesRequestedAction>) {
          modals_.confirmClearAllRules(sid, rm.getRuleCount());
        } else if constexpr (std::is_same_v<T, AutoMatchBrushAction>) {
          if (a.target_brush) {
            ctrl->setAutoMatchOptions(sid, a.options);
            if (ctx_.app_settings &&
                ctx_.app_settings->replaceTool.strict_door_matching !=
                    a.options.strict_door_matching) {
              ctx_.app_settings->replaceTool.strict_door_matching =
                  a.options.strict_door_matching;
              settings_save_pending_ = true;
            }
            (void)ctrl->runAutoMatch(sid, *a.target_brush, a.options);
          }
        } else if constexpr (std::is_same_v<T, UpdateOklabTuningAction>) {
          ctrl->setOklabTuningParams(sid, a.params);
          syncOklabPrefsToAppSettings(a.params);
        } else if constexpr (std::is_same_v<T, ToggleOklabTuningDialogAction>) {
          if (ctx_.oklab_tuning_dialog) ctx_.oklab_tuning_dialog->toggle();
        } else if constexpr (std::is_same_v<T, SaveActiveRuleSetAction>) {
          const auto *st = ctrl->findSessionState(sid);
          if (!st || st->active_rule_set_name.empty()) {
            modals_.openSaveAs({}, false);
          } else {
            (void)ctrl->saveActiveRuleSet(sid);
          }
        } else if constexpr (std::is_same_v<T, OpenSaveAsDialogAction>) {
          const auto *st = ctrl->findSessionState(sid);
          modals_.openSaveAs(st ? std::string_view(st->active_rule_set_name)
                                : std::string_view{},
                             false);
        } else if constexpr (std::is_same_v<T, LoadRuleSetAction>) {
          (void)ctrl->loadRuleSet(sid, a.name);
        } else if constexpr (std::is_same_v<T, OpenRenameDialogAction>) {
          modals_.openRename(a.name);
        } else if constexpr (std::is_same_v<T, DeleteRuleSetRequestedAction>) {
          modals_.confirmDeleteRuleSet(sid, a.name);
        } else if constexpr (std::is_same_v<T, ChangeScopeAction>) {
          ctrl->setScope(sid, a.scope);
        } else if constexpr (std::is_same_v<T, TriggerManualDryRunCountAction>) {
          ctrl->triggerManualDryRunCount(sid);
        } else if constexpr (std::is_same_v<T, ToggleLivePreviewAction>) {
          ctrl->setLivePreviewEnabled(sid, a.enabled);
        } else if constexpr (std::is_same_v<T, RerollPreviewSeedAction>) {
          (void)ctrl->rerollPreviewSeed(sid);
        } else if constexpr (std::is_same_v<T, SetPreviewHoldBeforeAction>) {
          ctrl->setPreviewHoldBefore(sid, a.hold);
        } else if constexpr (std::is_same_v<T, SetPostBorderizeAction>) {
          ctrl->setPostBorderize(sid, a.enabled);
        } else if constexpr (std::is_same_v<T, CancelPlanningAction>) {
          ctrl->cancelActivePlan();
        } else if constexpr (std::is_same_v<T, ExecuteReplaceAction>) {
          (void)ctrl->requestExecute(sid);
        } else if constexpr (std::is_same_v<T, RequestCloseAction>) {
          const auto *st = ctrl->findSessionState(sid);
          if (st && st->rules_dirty) {
            modals_.confirmUnsavedClose(sid);
          } else {
            ctrl->close(sid);
            if (ctx_.replace_dialog) ctx_.replace_dialog->close();
            if (ctx_.oklab_tuning_dialog) ctx_.oklab_tuning_dialog->close();
          }
        }
      },
      action);
}

void ReplaceMediator::onTabChanged(AppLogic::EditorSession *session) {
  modals_.reset();
  if (ctx_.replace_dialog) ctx_.replace_dialog->resetSessionUiState();
  bindSelectionObserver(session);

  if (ctx_.replace_controller) {
    if (session) {
      ctx_.replace_controller->onTabChanged(session->getID());
      const bool open = ctx_.replace_controller->isWindowOpen(session->getID());
      if (ctx_.replace_dialog) {
        if (open) ctx_.replace_dialog->open();
        else ctx_.replace_dialog->close();
      }
      if (!open && ctx_.oklab_tuning_dialog) ctx_.oklab_tuning_dialog->close();
    } else {
      ctx_.replace_controller->onAllSessionsClosed();
      if (ctx_.replace_dialog) ctx_.replace_dialog->close();
      if (ctx_.oklab_tuning_dialog) ctx_.oklab_tuning_dialog->close();
    }
  }
  if (ctx_.map_panel) {
    ctx_.map_panel->setReplacePreview(
        ctx_.replace_controller
            ? ctx_.replace_controller->getActivePreviewSnapshot()
            : nullptr,
        ctx_.replace_controller
            ? ctx_.replace_controller->isActivePreviewHoldBefore()
            : false);
  }
}

void ReplaceMediator::onSessionBound(AppLogic::EditorSession *session) {
  bindSelectionObserver(session);
  if (session && ctx_.replace_controller) {
    ctx_.replace_controller->onTabChanged(session->getID());
  }
}

void ReplaceMediator::onSessionDestroyed(Controllers::SessionID session_id) {
  if (observed_session_id_ == session_id) {
    selection_observer_.reset();
    observed_session_id_ = 0u;
  }
  if (modals_.hasPendingForSession(session_id) ||
      (ctx_.replace_controller &&
       ctx_.replace_controller->hasPendingConfirmationFor(session_id))) {
    modals_.reset();
  }
  if (ctx_.replace_controller) {
    ctx_.replace_controller->onSessionDestroyed(session_id);
  }
  if (ctx_.map_panel) {
    ctx_.map_panel->setReplacePreview(nullptr, false);
  }
}

void ReplaceMediator::onAllSessionsClosed() {
  selection_observer_.reset();
  observed_session_id_ = 0u;
  modals_.reset();
  if (ctx_.replace_dialog) {
    ctx_.replace_dialog->resetSessionUiState();
    ctx_.replace_dialog->close();
  }
  if (ctx_.oklab_tuning_dialog) ctx_.oklab_tuning_dialog->close();
  if (ctx_.replace_controller) ctx_.replace_controller->onAllSessionsClosed();
  if (ctx_.map_panel) ctx_.map_panel->setReplacePreview(nullptr, false);
}

void ReplaceMediator::onClientUnloaded() {
  selection_observer_.reset();
  observed_session_id_ = 0u;
  cached_all_items_.clear();
  cached_all_items_epoch_ = 0u;
  modals_.reset();
  if (ctx_.replace_dialog) {
    ctx_.replace_dialog->clearBrushReferences();
    ctx_.replace_dialog->resetSessionUiState();
    ctx_.replace_dialog->close();
  }
  if (ctx_.oklab_tuning_dialog) ctx_.oklab_tuning_dialog->close();
  if (ctx_.replace_controller) ctx_.replace_controller->onClientUnloaded();
  if (ctx_.map_panel) ctx_.map_panel->setReplacePreview(nullptr, false);
}

void ReplaceMediator::onClientLoaded() {
  cached_all_items_.clear();
  cached_all_items_epoch_ = 0u;
  if (ctx_.replace_controller) {
    ctx_.replace_controller->onClientLoaded();
  }
}

void ReplaceMediator::bindSelectionObserver(AppLogic::EditorSession *session) {
  if (session) {
    observed_session_id_ = session->getID();
    selection_observer_.reset(&session->getSelectionService());
  } else {
    observed_session_id_ = 0u;
    selection_observer_.reset();
  }
}

void ReplaceMediator::handleObservedSelectionChanged() {
  if (ctx_.replace_controller && observed_session_id_ != 0u) {
    ctx_.replace_controller->onSelectionChanged(observed_session_id_);
  }
}

void ReplaceMediator::refreshAllItemsCache(
    const Services::ClientDataService &client_data) {
  const uint64_t epoch = client_data.getCatalogEpoch();
  if (epoch == cached_all_items_epoch_ && !cached_all_items_.empty()) {
    return;
  }
  cached_all_items_.clear();
  const auto &types = client_data.getItemTypes();
  cached_all_items_.reserve(types.size());
  for (const auto &it : types) {
    if (it.server_id >= 100u && it.server_id <= 0xFFFFu) {
      cached_all_items_.push_back(static_cast<uint16_t>(it.server_id));
    }
  }
  std::sort(cached_all_items_.begin(), cached_all_items_.end());
  cached_all_items_.erase(
      std::unique(cached_all_items_.begin(), cached_all_items_.end()),
      cached_all_items_.end());
  cached_all_items_epoch_ = epoch;
}

void ReplaceMediator::syncOklabPrefsToAppSettings(
    const Domain::Replace::OklabTuningParams &params) {
  if (!ctx_.app_settings) {
    return;
  }
  auto &rt = ctx_.app_settings->replaceTool;
  const int next_match = static_cast<int>(params.match_mode);
  const int next_sort = static_cast<int>(params.sort_mode);
  const int next_filter = static_cast<int>(params.hard_filter);
  const int next_badge = static_cast<int>(params.badge_metric);
  if (rt.oklab_match_mode != next_match || rt.oklab_sort_mode != next_sort ||
      rt.oklab_hard_filter != next_filter ||
      rt.oklab_badge_metric != next_badge) {
    rt.oklab_match_mode = next_match;
    rt.oklab_sort_mode = next_sort;
    rt.oklab_hard_filter = next_filter;
    rt.oklab_badge_metric = next_badge;
    settings_save_pending_ = true;
  }
}

void ReplaceMediator::flushDeferredSettingsSave() {
  if (!settings_save_pending_ || !ctx_.settings_registry) {
    return;
  }
  if (ImGui::GetCurrentContext() != nullptr &&
      ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    return;
  }
  settings_save_pending_ = false;
  ctx_.settings_registry->save();
}

} // namespace MapEditor
