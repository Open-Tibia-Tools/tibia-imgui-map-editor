#include "Application/ReplaceMediator.h"

#include "Application/ClientVersionManager.h"
#include "Application/DialogContainer.h"
#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Application/UIComponentContainer.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/WorkspaceController.h"
#include "Core/BrushId.h"
#include "Core/Config.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/FloorIterator.h"
#include "Domain/ItemDefinitionStore.h"
#include "Presentation/MenuBar.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/SettingsRegistry.h"
#include "Services/ViewSettings.h"
#include "UI/Dialogs/Replace/OklabTuningDialog.h"
#include "UI/Dialogs/Replace/ReplaceDialog.h"
#include "UI/Map/MapPanel.h"
#include "UI/Ribbon/Panels/EditPanel.h"

#include <algorithm>
#include <format>
#include <imgui.h>
#include <spdlog/spdlog.h>
#include <string>
#include <utility>
#include <variant>

namespace MapEditor {
namespace {

template <class... Ts> struct Overloaded : Ts... {
  using Ts::operator()...;
};
template <class... Ts> Overloaded(Ts...) -> Overloaded<Ts...>;

} // namespace

ReplaceMediator::ReplaceMediator()
    : selection_forwarder_(*this), selection_observer_(&selection_forwarder_) {}

ReplaceMediator::~ReplaceMediator() { selection_observer_.reset(); }

void ReplaceMediator::wire(const AppWiringContext &ctx) {
  auto *sr = ctx.settings_registry;
  auto *ui = ctx.ui;
  auto *dlgs = ctx.dialogs;
  wire(Context{
      .tab_manager = ctx.tab_manager,
      .version_manager = ctx.version_manager,
      .app_settings = sr ? &sr->getAppSettings() : nullptr,
      .settings_registry = sr,
      .view_settings = sr ? &sr->getViewSettings() : nullptr,
      .technical_items = sr ? &sr->getTechnicalItems() : nullptr,
      .brush_system = ctx.brush_system,
      .map_panel = ui ? ui->map_panel.get() : nullptr,
      .menu_bar = ui ? ui->menu_bar.get() : nullptr,
      .edit_panel = ui ? ui->edit_panel_ptr : nullptr,
      .hotkey = ui ? ui->hotkey_controller.get() : nullptr,
      .workspace_controller = ui ? ui->workspace_controller.get() : nullptr,
      .replace_controller = ui ? ui->replace_controller.get() : nullptr,
      .replace_dialog = dlgs ? &dlgs->replace_dialog : nullptr,
      .oklab_tuning_dialog = dlgs ? &dlgs->oklab_tuning_dialog : nullptr,
      .rule_name_dialog = dlgs ? &dlgs->rule_name_dialog : nullptr,
      .feedback_sink = ctx.feedback_service,
  });
}

void ReplaceMediator::wire(const Context &ctx) {
  ctx_ = ctx;
  modals_.bind(ReplaceModalCoordinator::Refs{
      .controller = ctx_.replace_controller,
      .replace_dialog = ctx_.replace_dialog,
      .oklab_tuning_dialog = ctx_.oklab_tuning_dialog,
      .rule_name_dialog = ctx_.rule_name_dialog,
      .feedback_sink = ctx_.feedback_sink,
  });

  auto *ctrl = ctx_.replace_controller;
  if (ctx_.app_settings) {
    const auto &rt = ctx_.app_settings->replaceTool;
    if (ctrl) {
      using namespace Domain::Replace;
      ctrl->setDefaultPreferences(
          static_cast<OklabSortMode>(
              Services::normalizeReplaceToolOklabSortMode(rt.oklab_sort_mode)),
          static_cast<SuggestionFilterMode>(
              Services::normalizeReplaceToolOklabHardFilter(rt.oklab_hard_filter)),
          static_cast<OklabBadgeMetric>(
              Services::normalizeReplaceToolOklabBadgeMetric(rt.oklab_badge_metric)),
          rt.strict_door_matching);
    }
    if (ctx_.replace_dialog) {
      ctx_.replace_dialog->setViewSettings(rt);
    }
  }

  if (ctrl) {
    ctrl->setFeedbackSink(ctx_.feedback_sink);
    ctrl->setSessionResolver(
        [this](Controllers::SessionID sid) { return resolveSessionBinding(sid); });
    ctrl->setOnConfirmExecuteRequested(
        [this](Controllers::SessionID sid, std::string title, std::string msg) {
          modals_.confirmExecuteReplace(sid, std::move(title), std::move(msg));
        });
    ctrl->setOnAutoMatchFeedback(
        [this](std::string /*title*/, std::string msg, bool has_warnings) {
          const auto sev = has_warnings
                               ? Core::UserFeedback::Severity::Warning
                               : Core::UserFeedback::Severity::Info;
          if (ctx_.replace_controller) {
            if (const auto active_sid =
                    ctx_.replace_controller->getActiveSessionId()) {
              ctx_.replace_controller->setSessionBanner(*active_sid, sev, msg);
            }
          }
          if (ctx_.feedback_sink) {
            ctx_.feedback_sink->postStatus({
                .severity = sev,
                .summary = std::move(msg),
                .source = "Replace",
                .record_in_log = has_warnings,
            });
          } else if (has_warnings) {
            spdlog::warn("{}", msg);
          } else {
            spdlog::info("{}", msg);
          }
        });
  }

  const auto open_default = [this]() { openForActiveSession(false); };
  if (ctx_.hotkey) {
    ctx_.hotkey->setReplaceItemsCallback(open_default);
  }
  if (ctx_.menu_bar) {
    ctx_.menu_bar->setReplaceItemsCallback(open_default);
    ctx_.menu_bar->setReplaceOnSelectionCallback(
        [this]() { openForActiveSession(true); });
  }
  if (ctx_.edit_panel) {
    ctx_.edit_panel->SetReplaceItemsCallback(open_default);
  }
  if (ctx_.workspace_controller) {
    ctx_.workspace_controller->setReplaceSessionBoundCallback(
        [this](Core::IEditorSessionView *s) { onSessionBound(s); });
    ctx_.workspace_controller->setReplaceSessionUnboundCallback(
        [this]() { onAllSessionsClosed(); });
  }
}

bool ReplaceMediator::isReplaceUiFocused() const noexcept {
  const bool replace_focused = ctx_.replace_dialog &&
                               ctx_.replace_dialog->isOpen() &&
                               ctx_.replace_dialog->isFocused();
  const bool tuning_focused = ctx_.oklab_tuning_dialog &&
                              ctx_.oklab_tuning_dialog->isOpen() &&
                              ctx_.oklab_tuning_dialog->isFocused();
  return replace_focused || tuning_focused;
}

Controllers::ReplaceSessionBinding
ReplaceMediator::resolveSessionBinding(Controllers::SessionID sid) const {
  auto *session =
      ctx_.tab_manager ? ctx_.tab_manager->findSessionById(sid) : nullptr;
  if (!session) {
    return {};
  }

  auto *cd =
      ctx_.version_manager ? ctx_.version_manager->getClientData() : nullptr;
  auto *registry =
      ctx_.brush_system ? &ctx_.brush_system->getRegistry() : nullptr;

  return Controllers::ReplaceSessionBinding{
      .map = session->getMap(),
      .item_store = cd ? &cd->getItemDefinitionStore() : nullptr,
      .sprite_source = cd ? cd->getSpriteSource() : nullptr,
      .history = &session->getHistoryManager(),
      .selection = &session->getSelectionService(),
      .brush_registry = registry,
      .has_otb = cd && cd->usesServerIdSpace(),
      .catalog_epoch = cd ? cd->getCatalogEpoch() : 0u,
      .brush_epoch = registry ? registry->getNamedBrushEpoch() : 0u,
      .map_mutation_epoch = session->getMapMutationEpoch(),
      .build_viewport_region = [this]() { return buildViewportRegion(); },
      .notify_tiles_mutated =
          [tabs = ctx_.tab_manager,
           sid](std::span<const Domain::Position> positions) {
            if (!positions.empty() && tabs) {
              if (auto *s = tabs->findSessionById(sid)) {
                s->notifyTilesMutated(positions);
              }
            }
          },
      .notify_tiles_visual_rollback =
          [tabs = ctx_.tab_manager,
           sid](std::span<const Domain::Position> positions) {
            if (!positions.empty() && tabs) {
              if (auto *s = tabs->findSessionById(sid)) {
                s->notifyTilesVisualRollback(positions);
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

  // Non-zero on upper floors 0..6: (GROUND_LAYER - current_floor) * TILE_SIZE.
  // Matches MapViewCamera::screenToTile / tileToScreen parallax delta per floor.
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

void ReplaceMediator::presentDialogForCurrentFocus() {
  if (ctx_.replace_dialog) {
    ctx_.replace_dialog->open();
    ctx_.replace_dialog->raise();
  }
  if (ctx_.replace_controller) {
    last_focus_epoch_ = ctx_.replace_controller->getFocusRequestEpoch();
  }
}

void ReplaceMediator::closeReplaceWindows() const {
  if (ctx_.replace_dialog && ctx_.replace_dialog->isOpen()) {
    ctx_.replace_dialog->close();
  }
  if (ctx_.oklab_tuning_dialog && ctx_.oklab_tuning_dialog->isOpen()) {
    ctx_.oklab_tuning_dialog->close();
  }
}

AppLogic::EditorSession *ReplaceMediator::prepareActiveSession() {
  if (!ctx_.tab_manager || !ctx_.replace_controller || !ctx_.replace_dialog) {
    return nullptr;
  }
  auto *session = ctx_.tab_manager->getActiveSession();
  if (!session || !session->getMap()) {
    return nullptr;
  }
  bindSelectionObserver(session);
  return session;
}

void ReplaceMediator::openForActiveSession(bool selection_only) {
  auto *session = prepareActiveSession();
  if (!session) {
    return;
  }
  ctx_.replace_controller->open(session->getID(), selection_only);
  presentDialogForCurrentFocus();
}

void ReplaceMediator::openForActiveSelectedItems() {
  auto *session = prepareActiveSession();
  if (!session) {
    return;
  }
  if (modals_.requestOpenForSelectedItems(session->getID())) {
    presentDialogForCurrentFocus();
  }
}

void ReplaceMediator::syncPreviewFromController() const {
  if (!ctx_.map_panel) {
    return;
  }
  ctx_.map_panel->setReplacePreview(
      ctx_.replace_controller
          ? ctx_.replace_controller->getActivePreviewSnapshot()
          : nullptr,
      ctx_.replace_controller
          ? ctx_.replace_controller->isActivePreviewHoldBefore()
          : false);
}

void ReplaceMediator::syncPreviewOverlay(
    AppLogic::EditorSession *session,
    Services::ClientDataService *client_data) {
  if (!session || !client_data || !ctx_.replace_controller) {
    if (ctx_.map_panel) {
      ctx_.map_panel->setReplacePreview(nullptr, false);
    }
    if (ctx_.hotkey) {
      ctx_.hotkey->setCanvasHotkeysBlocked(false);
    }
    return;
  }
  syncPreviewFromController();
}

void ReplaceMediator::renderEditorWindow(
    AppLogic::EditorSession *session, Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager) {
  if (!ctx_.replace_dialog || !ctx_.replace_controller) {
    syncCanvasHotkeyBlock();
    return;
  }
  if (!session || !client_data) {
    closeReplaceWindows();
    syncCanvasHotkeyBlock();
    return;
  }

  const Controllers::SessionID sid = session->getID();
  if (!ctx_.replace_controller->isWindowOpen(sid)) {
    closeReplaceWindows();
    syncCanvasHotkeyBlock();
    flushDeferredSettingsSave();
    return;
  }

  if (!ctx_.replace_dialog->isOpen()) {
    ctx_.replace_dialog->open();
  }
  if (const uint64_t ep = ctx_.replace_controller->getFocusRequestEpoch();
      ep != last_focus_epoch_) {
    last_focus_epoch_ = ep;
    ctx_.replace_dialog->raise();
  }

  const auto *state = ctx_.replace_controller->findSessionState(sid);
  if (!state) {
    syncCanvasHotkeyBlock();
    return;
  }

  auto *ctrl = ctx_.replace_controller;
  const auto saved_names = ctrl->listRuleSetNames();
  const auto plan_progress = ctrl->getPlanProgress();
  const auto *registry =
      ctx_.brush_system ? &ctx_.brush_system->getRegistry() : nullptr;
  const auto *app = ctx_.app_settings;
  const bool tuning_open =
      ctx_.oklab_tuning_dialog && ctx_.oklab_tuning_dialog->isOpen();

  bool settings_dirty = false;
  const UI::Dialogs::ReplaceDialogRenderContext rctx{
      .rule_model = &state->rule_model,
      .item_store = &client_data->getItemDefinitionStore(),
      .client_data = client_data,
      .technical_items = ctx_.technical_items,
      .sprite_manager = sprite_manager,
      .brush_registry = registry,
      .visual_similarity = &ctrl->getVisualSimilarityService(),
      .catalog_epoch = client_data->getCatalogEpoch(),
      .brush_epoch = registry ? registry->getNamedBrushEpoch() : 0u,
      .viewport_items_epoch = state->viewport_items_epoch,
      .selection_items_epoch = state->selection_items_epoch,
      .scope = state->scope,
      .has_selection = !session->getSelectionService().isEmpty(),
      .has_complete_rule = ctrl->hasCompleteRule(sid),
      .viewport_items = state->viewport_items,
      .selection_items = state->selection_items,
      .viewport_brushes = state->viewport_brushes,
      .selection_brushes = state->selection_brushes,
      .oklab_hybrid_results = state->suggestions.oklab_hybrid,
      .last_rerank_gate_count = state->suggestions.last_rerank_gate_count,
      .oklab_tuning = state->oklab_tuning,
      .oklab_tuning_open = tuning_open,
      .indexing_progress = ctrl->getVisualIndexingProgress(),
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
      .is_planning = ctrl->isPlanRunning(),
      .planning_progress = plan_progress.fraction(),
      .planning_done_units = plan_progress.completed_units,
      .planning_total_units = plan_progress.total_units,
      .banner_visible = state->banner_visible,
      .banner_severity = state->banner_severity,
      .banner_message = state->banner_message,
      .selected_suggestion_item_id = state->selected_suggestion_item_id,
      .view_settings = app ? &ctx_.app_settings->replaceTool : nullptr,
      .settings_dirty_out = &settings_dirty,
      .ui_animation_mode = app ? app->uiAnimationMode : UiAnimationMode::OnHover,
      .show_decay_markers = !app || app->paletteShowDecayMarkers,
      .tooltips_enabled = !app || app->paletteTooltipEnabled,
      .tooltip_delay_ms = app ? app->paletteTooltipDelayMs
                              : Services::AppSettings::DEFAULT_PALETTE_TOOLTIP_DELAY_MS,
      .tooltip_tile_size = app ? app->paletteTooltipTileSize
                               : Services::AppSettings::DEFAULT_PALETTE_TOOLTIP_TILE_SIZE,
  };

  const auto actions = ctx_.replace_dialog->render(rctx);
  if (settings_dirty) {
    settings_save_pending_ = true;
  }
  for (const auto &action : actions) {
    dispatchAction(sid, action);
  }

  if (ctx_.oklab_tuning_dialog && ctx_.oklab_tuning_dialog->isOpen()) {
    if (!ctrl->isWindowOpen(sid)) {
      ctx_.oklab_tuning_dialog->close();
    } else if (const auto *cur = ctrl->findSessionState(sid)) {
      const auto res = ctx_.oklab_tuning_dialog->render({
          .params = cur->oklab_tuning,
          .last_rerank_gate_count = cur->suggestions.last_rerank_gate_count,
          .oklab_result_count = cur->suggestions.oklab_hybrid.size(),
      });
      if (res.params_changed) {
        ctrl->setOklabTuningParams(sid, res.updated_params);
        syncOklabPrefsToAppSettings(res.updated_params);
      }
    }
  }
  syncCanvasHotkeyBlock();
  flushDeferredSettingsSave();
}

void ReplaceMediator::renderModals(AppLogic::EditorSession *session,
                                   Services::ClientDataService * /*client_data*/,
                                   Services::SpriteManager * /*sprite_manager*/) {
  modals_.render(session ? session->getID() : 0u);
  syncCanvasHotkeyBlock();
}

void ReplaceMediator::dispatchAction(
    Controllers::SessionID sid,
    const UI::Dialogs::ReplaceDialogAction &action) {
  using namespace UI::Dialogs;
  auto *ctrl = ctx_.replace_controller;
  if (!ctrl) {
    return;
  }

  std::visit(
      Overloaded{
          [&](const SelectSuggestionSourceAction &a) { ctrl->selectSuggestionSourceItem(sid, a.item_id); },
          [&](const RefreshViewportLibraryAction &) { ctrl->refreshViewportItems(sid); },
          [&](const AddAllLibraryItemsAsRulesAction &a) { (void)ctrl->addRulesWithSources(sid, a.item_ids); },
          [&](const AddRuleSourcesAction &a) { (void)ctrl->addRulesWithSources(sid, a.item_ids); },
          [&](const AddTargetsToRuleAction &a) { (void)ctrl->addTargetsToRule(sid, a.row, a.item_ids); },
          [&](const DropItemsOnRuleAction &a) {
            (void)ctrl->applyExternalDrop(
                sid, {a.zone, a.row, a.replace_target_index, a.item_ids});
          },
          [&](const MoveRuleCellAction &a) {
            (void)ctrl->moveRuleCell(sid, {a.from_row, a.from_column,
                                           a.from_index, a.to_zone, a.to_row,
                                           a.replace_target_index});
          },
          [&](const RemoveRuleCellAction &a) { (void)ctrl->removeRuleCell(sid, a.row, a.column, a.index); },
          [&](const DeleteRuleRowAction &a) { (void)ctrl->removeRule(sid, a.row); },
          [&](const DuplicateRuleRowAction &a) { (void)ctrl->duplicateRuleRow(sid, a.row); },
          [&](const CycleRuleActionAction &a) { (void)ctrl->cycleRuleAction(sid, a.row); },
          [&](const SetRuleActionAction &a) { (void)ctrl->setRuleAction(sid, a.row, a.action, a.remove); },
          [&](const ToggleRuleRemoveAction &a) { (void)ctrl->toggleRuleRemoval(sid, a.row); },
          [&](const BeginChanceScrubAction &) { ctrl->pushRuleUndoSnapshot(sid); },
          [&](const LiveChanceScrubAction &a) { (void)ctrl->setTargetProbabilitiesWithoutUndo(sid, a.row, a.probs); },
          [&](const CommitChancePopoverAction &a) { (void)ctrl->setTargetProbabilities(sid, a.row, a.probs); },
          [&](const ApplyBrushWeightsAction &a) { (void)ctrl->applyBrushWeights(sid, a.row); },
          [&](const DistributeEvenlyAction &a) { (void)ctrl->distributeEvenly(sid, a.row, a.locked_flags); },
          [&](const RuleUndoAction &) { (void)ctrl->undoRules(sid); },
          [&](const RuleRedoAction &) { (void)ctrl->redoRules(sid); },
          [&](const ClearAllRulesRequestedAction &) { modals_.requestClearAllRules(sid); },
          [&](const AutoMatchBrushAction &a) {
            if (a.target_brush_id == Core::InvalidBrushId) {
              return;
            }
            ctrl->setAutoMatchOptions(sid, a.options);
            if (ctx_.app_settings &&
                ctx_.app_settings->replaceTool.strict_door_matching !=
                    a.options.strict_door_matching) {
              ctx_.app_settings->replaceTool.strict_door_matching =
                  a.options.strict_door_matching;
              settings_save_pending_ = true;
            }
            (void)ctrl->runAutoMatch(sid, a.target_brush_id, a.options);
          },
          [&](const UpdateOklabTuningAction &a) {
            ctrl->setOklabTuningParams(sid, a.params);
            syncOklabPrefsToAppSettings(a.params);
          },
          [&](const ToggleOklabTuningDialogAction &) {
            if (ctx_.oklab_tuning_dialog) {
              ctx_.oklab_tuning_dialog->toggle();
            }
          },
          [&](const SaveActiveRuleSetAction &) { modals_.requestSaveActiveRuleSet(sid); },
          [&](const OpenSaveAsDialogAction &) { modals_.requestSaveRuleSetAs(sid); },
          [&](const LoadRuleSetAction &a) { modals_.requestLoadRuleSet(sid, a.name); },
          [&](const OpenRenameDialogAction &a) { modals_.openRename(a.name); },
          [&](const DeleteRuleSetRequestedAction &a) { modals_.confirmDeleteRuleSet(sid, a.name); },
          [&](const ChangeScopeAction &a) { ctrl->setScope(sid, a.scope); },
          [&](const TriggerManualDryRunCountAction &) { ctrl->triggerManualDryRunCount(sid); },
          [&](const ToggleLivePreviewAction &a) { ctrl->setLivePreviewEnabled(sid, a.enabled); },
          [&](const RerollPreviewSeedAction &) { (void)ctrl->rerollPreviewSeed(sid); },
          [&](const SetPreviewHoldBeforeAction &a) { ctrl->setPreviewHoldBefore(sid, a.hold); },
          [&](const SetPostBorderizeAction &a) { ctrl->setPostBorderize(sid, a.enabled); },
          [&](const CancelPlanningAction &) { ctrl->cancelActivePlan(); },
          [&](const ExecuteReplaceAction &) { (void)ctrl->requestExecute(sid); },
          [&](const RequestCloseAction &) { modals_.requestClose(sid); },
          [&](const DismissBannerAction &) { ctrl->dismissSessionBanner(sid); },
      },
      action);
}

void ReplaceMediator::onTabChanged(AppLogic::EditorSession *session) {
  modals_.reset();
  if (ctx_.replace_dialog) {
    ctx_.replace_dialog->resetSessionUiState();
  }
  bindSelectionObserver(session);

  bool keep_open = false;
  if (ctx_.replace_controller) {
    if (session) {
      ctx_.replace_controller->onTabChanged(session->getID());
      keep_open = ctx_.replace_controller->isWindowOpen(session->getID());
    } else {
      ctx_.replace_controller->onAllSessionsClosed();
    }
  }
  if (keep_open && ctx_.replace_dialog) {
    ctx_.replace_dialog->open();
  } else {
    closeReplaceWindows();
  }
  syncPreviewFromController();
  syncCanvasHotkeyBlock();
}

void ReplaceMediator::onSessionBound(Core::IEditorSessionView *session) {
  bindSelectionObserver(session);
  if (session && ctx_.replace_controller) {
    ctx_.replace_controller->onTabChanged(session->getID());
  }
}

void ReplaceMediator::onSessionDestroyed(Controllers::SessionID session_id) {
  const bool was_active =
      (ctx_.replace_controller &&
       ctx_.replace_controller->getActiveSessionId() == session_id) ||
      (observed_session_id_ == session_id);
  if (observed_session_id_ == session_id) {
    bindSelectionObserver(nullptr);
  }
  if (modals_.hasPendingForSession(session_id) ||
      (ctx_.replace_controller &&
       ctx_.replace_controller->hasPendingConfirmationFor(session_id))) {
    modals_.reset();
  }
  if (ctx_.replace_controller) {
    ctx_.replace_controller->onSessionDestroyed(session_id);
  }
  if (was_active) {
    if (ctx_.map_panel) {
      ctx_.map_panel->setReplacePreview(nullptr, false);
    }
    syncCanvasHotkeyBlock();
  }
}

void ReplaceMediator::resetUiForDetach(bool clear_brushes) {
  bindSelectionObserver(nullptr);
  modals_.reset();
  if (ctx_.replace_dialog) {
    if (clear_brushes) {
      ctx_.replace_dialog->clearBrushReferences();
    }
    ctx_.replace_dialog->resetSessionUiState();
  }
  closeReplaceWindows();
  if (ctx_.map_panel) {
    ctx_.map_panel->setReplacePreview(nullptr, false);
  }
  syncCanvasHotkeyBlock();
}

void ReplaceMediator::onAllSessionsClosed() {
  resetUiForDetach(/*clear_brushes=*/false);
  if (ctx_.replace_controller) {
    ctx_.replace_controller->onAllSessionsClosed();
  }
}

void ReplaceMediator::onClientUnloaded() {
  resetUiForDetach(/*clear_brushes=*/true);
  if (ctx_.replace_controller) {
    ctx_.replace_controller->onClientUnloaded();
  }
}

void ReplaceMediator::onClientLoaded() {
  if (ctx_.replace_controller) {
    ctx_.replace_controller->onClientLoaded();
  }
}

std::vector<Controllers::SessionID> ReplaceMediator::collectDirtyRuleSessions(
    std::optional<uint64_t> session_id_filter) const {
  std::vector<Controllers::SessionID> out;
  if (!ctx_.replace_controller) return out;
  auto tryPush = [&](Controllers::SessionID sid) {
    if (sid == 0u || std::find(out.begin(), out.end(), sid) != out.end()) {
      return;
    }
    if (const auto *st = ctx_.replace_controller->findSessionState(sid);
        st && st->rules_dirty) {
      out.push_back(sid);
    }
  };
  if (session_id_filter.has_value()) {
    tryPush(*session_id_filter);
    return out;
  }
  if (ctx_.tab_manager) {
    for (int i = 0; i < ctx_.tab_manager->getTabCount(); ++i) {
      if (const auto *s = ctx_.tab_manager->getSession(i)) tryPush(s->getID());
    }
  }
  if (const auto active = ctx_.replace_controller->getActiveSessionId()) {
    tryPush(*active);
  }
  return out;
}

std::optional<Core::UserFeedback::DirtyDraftInfo>
ReplaceMediator::inspectDirtyDraft(
    std::optional<uint64_t> session_id_filter) const {
  const auto dirty_sids = collectDirtyRuleSessions(session_id_filter);
  if (dirty_sids.empty()) return std::nullopt;
  std::string detail;
  if (dirty_sids.size() == 1u) {
    const auto *st = ctx_.replace_controller->findSessionState(dirty_sids[0]);
    const size_t n = st ? st->rule_model.getRuleCount() : 0u;
    detail = (st && !st->active_rule_set_name.empty())
                 ? std::format("Rule set '{}' has unsaved changes ({} rule(s)).",
                               st->active_rule_set_name, n)
                 : std::format("Unsaved replace rules ({} rule(s)).", n);
  } else {
    detail = std::format("{} tab(s) have unsaved replace rules.", dirty_sids.size());
  }
  return Core::UserFeedback::DirtyDraftInfo{
      .display_name = "Replace Rules",
      .detail_line = std::move(detail),
      .save_label = "Save",
  };
}

void ReplaceMediator::saveDirtyDraft(std::optional<uint64_t> session_id_filter,
                                     std::function<void(bool saved)> on_done) {
  auto dirty_sids = collectDirtyRuleSessions(session_id_filter);
  if (dirty_sids.empty()) {
    if (on_done) on_done(true);
    return;
  }
  modals_.saveDirtySessions(std::move(dirty_sids), std::move(on_done));
}

void ReplaceMediator::discardDirtyDraft(
    std::optional<uint64_t> session_id_filter) {
  for (const auto sid : collectDirtyRuleSessions(session_id_filter)) {
    modals_.discardDirtyRulesForSession(sid);
  }
  syncPreviewFromController();
  syncCanvasHotkeyBlock();
}

void ReplaceMediator::bindSelectionObserver(Core::IEditorSessionView *session) {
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
    if (!ctx_.replace_controller->hasPendingConfirmationFor(
            observed_session_id_) &&
        modals_.hasPendingForSession(observed_session_id_)) {
      modals_.dismissStaleExecuteConfirm(observed_session_id_);
    }
  }
}

void ReplaceMediator::syncCanvasHotkeyBlock() const noexcept {
  if (ctx_.hotkey) {
    ctx_.hotkey->setCanvasHotkeysBlocked(isReplaceUiFocused());
  }
}

void ReplaceMediator::syncOklabPrefsToAppSettings(
    const Domain::Replace::OklabTuningParams &params) {
  if (!ctx_.app_settings) {
    return;
  }
  auto &rt = ctx_.app_settings->replaceTool;
  const int next_sort = static_cast<int>(params.sort_mode);
  const int next_filter = static_cast<int>(params.hard_filter);
  const int next_badge = static_cast<int>(params.badge_metric);
  if (rt.oklab_sort_mode != next_sort || rt.oklab_hard_filter != next_filter ||
      rt.oklab_badge_metric != next_badge) {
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
