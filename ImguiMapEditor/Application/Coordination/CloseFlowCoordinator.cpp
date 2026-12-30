#include "Application/Coordination/CloseFlowCoordinator.h"

#include "Application/AppStateManager.h"
#include "Application/ClientVersionManager.h"
#include "Application/MapTabManager.h"
#include "Application/SessionLifecycleManager.h"
#include "Services/AppSettings.h"
#include "Services/ClientVersionRegistry.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <format>
#include <spdlog/spdlog.h>
#include <string>
#include <utility>

namespace MapEditor::AppLogic {

using Core::UserFeedback::ButtonEmphasis;
using Core::UserFeedback::ChoiceOption;
using Core::UserFeedback::ChoiceRequest;
using Core::UserFeedback::DraftGuardScope;
using Core::UserFeedback::ModalPriority;
using Core::UserFeedback::Severity;

CloseFlowCoordinator::CloseFlowCoordinator(Dependencies deps)
    : deps_(std::move(deps)) {}

void CloseFlowCoordinator::setActionHooks(ActionHooks hooks) {
  if (hooks.save_session_async) {
    deps_.hooks.save_session_async = std::move(hooks.save_session_async);
  }
  if (hooks.focus_tab) {
    deps_.hooks.focus_tab = std::move(hooks.focus_tab);
  }
  if (hooks.close_properties_dialogs) {
    deps_.hooks.close_properties_dialogs =
        std::move(hooks.close_properties_dialogs);
  }
  if (hooks.close_client_config_dialog) {
    deps_.hooks.close_client_config_dialog =
        std::move(hooks.close_client_config_dialog);
  }
  if (hooks.commit_workspace_close) {
    deps_.hooks.commit_workspace_close =
        std::move(hooks.commit_workspace_close);
  }
  if (hooks.quit_application) {
    deps_.hooks.quit_application = std::move(hooks.quit_application);
  }
  if (hooks.is_operation_blocking) {
    deps_.hooks.is_operation_blocking = std::move(hooks.is_operation_blocking);
  }
}

bool CloseFlowCoordinator::rejectIfOperationBlocking() const {
  if (!deps_.hooks.is_operation_blocking ||
      !deps_.hooks.is_operation_blocking()) {
    return false;
  }
  spdlog::info(
      "[CloseFlow] Blocking close/exit request while exclusive operation is running");
  if (deps_.feedback_sink) {
    deps_.feedback_sink->postStatus({
        .severity = Severity::Warning,
        .summary = "Operation in progress. Cancel or wait for it to finish before closing.",
        .source = "CloseFlow",
    });
  }
  return true;
}

void CloseFlowCoordinator::registerDirtyDraftGuard(
    Core::UserFeedback::IDirtyDraftGuard *guard) {
  if (!guard) {
    return;
  }
  if (std::find(draft_guards_.begin(), draft_guards_.end(), guard) ==
      draft_guards_.end()) {
    draft_guards_.push_back(guard);
  }
}

void CloseFlowCoordinator::unregisterDirtyDraftGuard(
    const Core::UserFeedback::IDirtyDraftGuard *guard) {
  draft_guards_.erase(
      std::remove(draft_guards_.begin(), draft_guards_.end(), guard),
      draft_guards_.end());
  pending_draft_guards_.erase(
      std::remove(pending_draft_guards_.begin(), pending_draft_guards_.end(),
                  guard),
      pending_draft_guards_.end());
}

bool CloseFlowCoordinator::isDirtyDraftGuardRegistered(
    const Core::UserFeedback::IDirtyDraftGuard *guard) const noexcept {
  return guard != nullptr &&
         std::find(draft_guards_.begin(), draft_guards_.end(), guard) !=
             draft_guards_.end();
}

void CloseFlowCoordinator::requestCloseTab(SessionID session_id) {
  if (state_ != State::Idle || rejectIfOperationBlocking()) {
    spdlog::debug("[CloseFlow] Ignoring close-tab request while busy");
    return;
  }
  if (session_id == 0u || findTabIndexForSession(session_id) < 0) {
    return;
  }
  beginFlow(Intent::CloseTab, session_id, std::nullopt, false);
}

void CloseFlowCoordinator::requestCloseTabByIndex(int tab_index) {
  if (!deps_.tab_manager || tab_index < 0 ||
      tab_index >= deps_.tab_manager->getTabCount()) {
    return;
  }
  if (const auto *session = deps_.tab_manager->getSession(tab_index)) {
    requestCloseTab(session->getID());
  }
}

void CloseFlowCoordinator::requestCloseAllMaps() {
  if (state_ != State::Idle || rejectIfOperationBlocking()) {
    spdlog::debug("[CloseFlow] Ignoring close-all request while busy");
    return;
  }
  beginFlow(Intent::CloseAllMaps, std::nullopt, std::nullopt, false);
}

void CloseFlowCoordinator::requestClientSwitch(
    std::optional<uint32_t> target_client_index) {
  if (state_ != State::Idle || rejectIfOperationBlocking()) {
    spdlog::debug("[CloseFlow] Ignoring client-switch request while busy");
    return;
  }

  if (target_client_index.has_value() && *target_client_index != 0u) {
    std::string error;
    const bool ok =
        deps_.version_registry != nullptr &&
        ClientVersionManager::preflightTargetClient(
            *deps_.version_registry, *target_client_index, &error);
    if (!ok) {
      if (error.empty()) {
        error = "Client registry unavailable; cannot switch client.";
      }
      if (deps_.feedback_sink) {
        deps_.feedback_sink->postAlert({
            .severity = Severity::Error,
            .title = "Cannot Switch Client",
            .summary = std::move(error),
            .source = "ClientSwitch",
        });
      } else {
        spdlog::error("[CloseFlow] Client switch preflight failed: {}", error);
      }
      return;
    }
  }

  beginFlow(Intent::ClientSwitch, std::nullopt, target_client_index, false);
}

void CloseFlowCoordinator::requestEditorWindowClose() {
  if (state_ != State::Idle || rejectIfOperationBlocking()) {
    spdlog::debug("[CloseFlow] Ignoring editor-close request while busy");
    return;
  }
  const auto action =
      deps_.app_settings
          ? deps_.app_settings->editorCloseAction
          : Services::EditorCloseAction::ReturnToStartupMenu;
  const bool exit_app = (action == Services::EditorCloseAction::ExitApplication);
  beginFlow(Intent::EditorWindowClose, std::nullopt, std::nullopt, exit_app);
}

void CloseFlowCoordinator::requestWindowClose() {
  if (deps_.state_manager &&
      deps_.state_manager->isInState(AppStateManager::State::Startup)) {
    requestExit();
    return;
  }
  requestEditorWindowClose();
}

void CloseFlowCoordinator::requestExit() {
  if (state_ != State::Idle || rejectIfOperationBlocking()) {
    spdlog::debug("[CloseFlow] Ignoring exit request while busy");
    return;
  }
  beginFlow(Intent::ExitApplication, std::nullopt, std::nullopt, true);
}

void CloseFlowCoordinator::beginFlow(Intent intent,
                                     std::optional<SessionID> target_session,
                                     std::optional<uint32_t> target_client,
                                     bool effective_exit) {
  flow_owner_.cancelPending();
  intent_ = intent;
  target_session_id_ = target_session;
  target_client_index_ = target_client;
  effective_exit_ = effective_exit;
  pending_draft_guards_.clear();
  pending_dirty_maps_.clear();
  current_dirty_map_index_ = 0;

  state_ = State::CheckingDrafts;
  collectMatchingDrafts();
  advanceDraftPrompts();
}

void CloseFlowCoordinator::collectMatchingDrafts() {
  const bool check_app_wide =
      effective_exit_ || (intent_ == Intent::ClientSwitch);
  const std::optional<uint64_t> session_filter =
      (intent_ == Intent::CloseTab) ? target_session_id_ : std::nullopt;

  for (auto *guard : draft_guards_) {
    if (!guard) {
      continue;
    }
    const auto scope = guard->guardScope();
    if (scope == DraftGuardScope::AppWide && !check_app_wide) {
      continue;
    }
    if (guard->inspectDirtyDraft(session_filter).has_value()) {
      pending_draft_guards_.push_back(guard);
    }
  }
}

void CloseFlowCoordinator::advanceDraftPrompts() {
  const std::optional<uint64_t> session_filter =
      (intent_ == Intent::CloseTab) ? target_session_id_ : std::nullopt;

  while (!pending_draft_guards_.empty()) {
    auto *guard = pending_draft_guards_.front();
    pending_draft_guards_.pop_front();
    if (!isDirtyDraftGuardRegistered(guard)) {
      continue;
    }
    const auto info = guard->inspectDirtyDraft(session_filter);
    if (!info.has_value()) {
      continue;
    }

    if (!deps_.feedback_sink) {
      spdlog::error("[CloseFlow] Feedback sink unavailable for dirty draft '{}'",
                    info->display_name);
      abortFlow();
      return;
    }

    const auto tok = flow_owner_.token();
    const std::string save_label =
        info->save_label.empty() ? "Save" : info->save_label;

    ChoiceRequest req;
    req.severity = Severity::Warning;
    req.priority = ModalPriority::Front;
    req.title = "Unsaved Changes";
    req.message =
        info->can_save
            ? std::format("{} has unsaved changes.\n\nDo you want to save "
                          "before continuing?",
                          info->display_name)
            : std::format("{} has unsaved changes that cannot be saved in "
                          "their current state.\n\nDiscard changes before "
                          "continuing?",
                          info->display_name);
    if (!info->detail_line.empty()) {
      req.details.push_back(info->detail_line);
    }
    req.source = "CloseFlow";
    req.owner_token = tok;
    if (info->can_save) {
      req.options.push_back(ChoiceOption{
          .label = save_label,
          .icon = ICON_FA_FLOPPY_DISK,
          .emphasis = ButtonEmphasis::PrimaryAccent,
          .on_selected =
              [this, guard, session_filter, tok]() {
                if (!tok.isAlive()) {
                  return;
                }
                if (!isDirtyDraftGuardRegistered(guard)) {
                  advanceDraftPrompts();
                  return;
                }
                guard->saveDirtyDraft(session_filter, [this, tok](bool saved) {
                  if (!tok.isAlive()) {
                    return;
                  }
                  if (!saved) {
                    abortFlow();
                    return;
                  }
                  advanceDraftPrompts();
                });
              },
      });
    }
    req.options.push_back(ChoiceOption{
        .label = "Discard",
        .icon = ICON_FA_TRASH,
        .emphasis = info->can_save ? ButtonEmphasis::SecondaryNeutral
                                   : ButtonEmphasis::DestructiveAccent,
        .on_selected =
            [this, guard, session_filter, tok]() {
              if (!tok.isAlive()) {
                return;
              }
              if (!isDirtyDraftGuardRegistered(guard)) {
                advanceDraftPrompts();
                return;
              }
              guard->discardDirtyDraft(session_filter);
              advanceDraftPrompts();
            },
    });
    req.options.push_back(ChoiceOption{
        .label = "Cancel",
        .icon = ICON_FA_XMARK,
        .emphasis = ButtonEmphasis::SubtleDismiss,
        .on_selected =
            [this, tok]() {
              if (tok.isAlive()) {
                abortFlow();
              }
            },
    });
    req.on_escape = [this, tok]() {
      if (tok.isAlive()) {
        abortFlow();
      }
    };

    deps_.feedback_sink->requestChoice(std::move(req));
    return;
  }

  beginDirtyMapStage();
}

void CloseFlowCoordinator::beginDirtyMapStage() {
  pending_dirty_maps_.clear();
  current_dirty_map_index_ = 0;

  if (deps_.tab_manager) {
    if (intent_ == Intent::CloseTab && target_session_id_.has_value()) {
      const int idx = findTabIndexForSession(*target_session_id_);
      if (idx >= 0) {
        if (const auto *s = deps_.tab_manager->getSession(idx);
            s && s->isModified()) {
          pending_dirty_maps_.push_back(s->getID());
        }
      }
    } else {
      for (int i = 0; i < deps_.tab_manager->getTabCount(); ++i) {
        if (const auto *s = deps_.tab_manager->getSession(i);
            s && s->isModified()) {
          pending_dirty_maps_.push_back(s->getID());
        }
      }
    }
  }

  if (pending_dirty_maps_.empty()) {
    state_ = State::ReadyToCommit;
    return;
  }

  state_ = State::PromptingMaps;
  advanceDirtyMapPrompts();
}

void CloseFlowCoordinator::advanceDirtyMapPrompts() {
  const size_t total = pending_dirty_maps_.size();

  while (current_dirty_map_index_ < total) {
    const SessionID sid = pending_dirty_maps_[current_dirty_map_index_];
    const int tab_idx = findTabIndexForSession(sid);
    if (tab_idx < 0 || !deps_.tab_manager) {
      ++current_dirty_map_index_;
      continue;
    }
    const auto *session = deps_.tab_manager->getSession(tab_idx);
    if (!session || !session->isModified()) {
      ++current_dirty_map_index_;
      continue;
    }

    if (!deps_.feedback_sink) {
      spdlog::error("[CloseFlow] Feedback sink unavailable for dirty map prompt");
      abortFlow();
      return;
    }

    // Focus the map tab the user is deciding on.
    if (deps_.hooks.focus_tab) {
      deps_.hooks.focus_tab(tab_idx);
    } else {
      deps_.tab_manager->setActiveTab(tab_idx);
    }

    state_ = State::PromptingMaps;
    const auto tok = flow_owner_.token();

    ChoiceRequest req;
    req.severity = Severity::Warning;
    req.priority = ModalPriority::Front;
    req.title = "Unsaved Changes";
    if (total > 1u) {
      req.subtitle = std::format("Map {} of {}", current_dirty_map_index_ + 1u,
                                 total);
    }
    req.message = std::format(
        "The map \"{}\" has unsaved changes.\n\nDo you want to save your "
        "changes before closing?",
        session->getDisplayName());
    req.source = "CloseFlow";
    req.owner_token = tok;
    req.options.push_back(ChoiceOption{
        .label = "Save",
        .icon = ICON_FA_FLOPPY_DISK,
        .emphasis = ButtonEmphasis::PrimaryAccent,
        .on_selected =
            [this, sid, tok]() {
              if (!tok.isAlive()) {
                return;
              }
              if (!deps_.hooks.save_session_async) {
                spdlog::error("[CloseFlow] save_session_async callback missing");
                abortFlow();
                return;
              }
              state_ = State::SavingMap;
              deps_.hooks.save_session_async(sid, [this, tok](bool saved) {
                if (!tok.isAlive()) {
                  return;
                }
                if (!saved) {
                  abortFlow();
                  return;
                }
                ++current_dirty_map_index_;
                advanceDirtyMapPrompts();
              });
            },
    });
    req.options.push_back(ChoiceOption{
        .label = "Discard",
        .icon = ICON_FA_TRASH,
        .emphasis = ButtonEmphasis::SecondaryNeutral,
        .on_selected =
            [this, tok]() {
              if (!tok.isAlive()) {
                return;
              }
              ++current_dirty_map_index_;
              advanceDirtyMapPrompts();
            },
    });
    req.options.push_back(ChoiceOption{
        .label = "Cancel",
        .icon = ICON_FA_XMARK,
        .emphasis = ButtonEmphasis::SubtleDismiss,
        .on_selected =
            [this, tok]() {
              if (tok.isAlive()) {
                abortFlow();
              }
            },
    });
    req.on_escape = [this, tok]() {
      if (tok.isAlive()) {
        abortFlow();
      }
    };

    deps_.feedback_sink->requestChoice(std::move(req));
    return;
  }

  state_ = State::ReadyToCommit;
}

void CloseFlowCoordinator::processDeferredCommit() {
  if (state_ != State::ReadyToCommit) {
    return;
  }

  const Intent committed_intent = intent_;
  const std::optional<SessionID> target_sid = target_session_id_;
  const uint32_t target_client = target_client_index_.value_or(0u);
  const bool should_exit = effective_exit_;

  resetFlowState();

  if (should_exit) {
    if (deps_.hooks.close_properties_dialogs) {
      deps_.hooks.close_properties_dialogs();
    }
    if (deps_.hooks.quit_application) {
      deps_.hooks.quit_application();
    }
    return;
  }

  if (committed_intent == Intent::CloseTab) {
    if (!target_sid.has_value()) {
      return;
    }
    const int live_idx = findTabIndexForSession(*target_sid);
    if (live_idx < 0) {
      return;
    }
    if (deps_.session_lifecycle) {
      deps_.session_lifecycle->requestCloseTab(live_idx);
    }
    return;
  }

  // CloseAllMaps / ClientSwitch / EditorWindowClose (ReturnToStartupMenu)
  if (committed_intent == Intent::ClientSwitch && target_client != 0u) {
    std::string error;
    const bool ok =
        deps_.version_registry != nullptr &&
        ClientVersionManager::preflightTargetClient(
            *deps_.version_registry, target_client, &error);
    if (!ok) {
      if (error.empty()) {
        error = "Client registry unavailable; cannot switch client.";
      }
      if (deps_.feedback_sink) {
        deps_.feedback_sink->postAlert({
            .severity = Severity::Error,
            .priority = ModalPriority::Front,
            .title = "Cannot Switch Client",
            .summary = std::move(error),
            .source = "ClientSwitch",
        });
      } else {
        spdlog::error("[CloseFlow] Client switch deferred preflight failed: {}",
                      error);
      }
      return;
    }
  }

  if (deps_.hooks.close_client_config_dialog) {
    deps_.hooks.close_client_config_dialog();
  }
  if (deps_.hooks.close_properties_dialogs) {
    deps_.hooks.close_properties_dialogs();
  }
  if (deps_.hooks.commit_workspace_close) {
    deps_.hooks.commit_workspace_close(target_client);
  } else if (deps_.tab_manager && deps_.session_lifecycle) {
    deps_.session_lifecycle->queueSessionsForDestruction(
        deps_.tab_manager->extractAllSessions());
  }
}

void CloseFlowCoordinator::cancel() { abortFlow(); }

void CloseFlowCoordinator::abortFlow() {
  flow_owner_.cancelPending();
  resetFlowState();
}

void CloseFlowCoordinator::resetFlowState() noexcept {
  state_ = State::Idle;
  intent_ = Intent::None;
  target_session_id_.reset();
  target_client_index_.reset();
  effective_exit_ = false;
  pending_draft_guards_.clear();
  pending_dirty_maps_.clear();
  current_dirty_map_index_ = 0;
}

int CloseFlowCoordinator::findTabIndexForSession(
    SessionID session_id) const noexcept {
  if (!deps_.tab_manager || session_id == 0u) {
    return -1;
  }
  int tab_index = -1;
  (void)deps_.tab_manager->findSessionById(session_id, &tab_index);
  return tab_index;
}

} // namespace MapEditor::AppLogic
