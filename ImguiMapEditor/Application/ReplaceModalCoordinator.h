#pragma once

#include "Controllers/ReplaceController.h"
#include "Core/ScopedOwnerToken.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor {

namespace Core::UserFeedback {
class IFeedbackSink;
} // namespace Core::UserFeedback

namespace UI::Dialogs {
class OklabTuningDialog;
class ReplaceDialog;
class RuleNameDialog;
} // namespace UI::Dialogs

/**
 * Owns transient modal workflow state for the Advanced Replace Tool:
 * RuleNameDialog (Save As / Rename) plus IFeedbackSink choice flows
 * (Execute Replace, Delete Rule Set, Clear All Rules, and Unsaved Rules).
 */
class ReplaceModalCoordinator {
public:
  struct Refs {
    Controllers::ReplaceController *controller = nullptr;
    UI::Dialogs::ReplaceDialog *replace_dialog = nullptr;
    UI::Dialogs::OklabTuningDialog *oklab_tuning_dialog = nullptr;
    UI::Dialogs::RuleNameDialog *rule_name_dialog = nullptr;
    Core::UserFeedback::IFeedbackSink *feedback_sink = nullptr;
  };

  void bind(const Refs &refs);

  void openSaveAs(Controllers::SessionID sid,
                  std::string_view initial_name = {});
  void openRename(std::string_view existing_name);
  void confirmExecuteReplace(Controllers::SessionID sid, std::string title,
                             std::string message);
  void confirmDeleteRuleSet(Controllers::SessionID sid, std::string name);
  void confirmClearAllRules(Controllers::SessionID sid, size_t rule_count);
  void confirmUnsavedClose(Controllers::SessionID sid);
  void confirmUnsavedBeforeLoad(Controllers::SessionID sid,
                                std::string rule_name);
  void confirmUnsavedBeforeReplaceSelected(Controllers::SessionID sid);

  // High-level modal-gated workflow requests
  void requestClearAllRules(Controllers::SessionID sid);
  void requestSaveActiveRuleSet(Controllers::SessionID sid);
  void requestSaveRuleSetAs(Controllers::SessionID sid);
  void requestLoadRuleSet(Controllers::SessionID sid, std::string rule_name);
  [[nodiscard]] bool
  requestOpenForSelectedItems(Controllers::SessionID sid);
  void requestClose(Controllers::SessionID sid);
  void openSaveAsForCallback(Controllers::SessionID sid,
                             std::function<void(bool saved)> on_done);
  void saveDirtySessions(std::vector<Controllers::SessionID> sids,
                         std::function<void(bool saved)> on_done);
  void discardDirtyRulesForSession(Controllers::SessionID sid);

  void render(Controllers::SessionID active_sid);

  [[nodiscard]] bool
  hasPendingForSession(Controllers::SessionID sid) const noexcept;
  void dismissStaleExecuteConfirm(Controllers::SessionID sid) noexcept;
  void reset();

private:
  enum class PendingAfterUnsaved : uint8_t {
    None = 0,
    CloseWindow = 1,
    LoadRuleSet = 2,
    OpenForSelectedItems = 3,
  };

  void requestUnsavedRulesChoice(Controllers::SessionID sid,
                                 PendingAfterUnsaved continuation,
                                 std::string load_rule_name,
                                 std::string detail_line);
  void openSaveAsWithContinuation(Controllers::SessionID sid,
                                  std::string_view initial_name,
                                  PendingAfterUnsaved continuation,
                                  std::string load_rule_name = {});
  void executeContinuation(Controllers::SessionID sid,
                           PendingAfterUnsaved continuation,
                           std::string_view load_rule_name);
  void saveDirtySessionsFrom(std::vector<Controllers::SessionID> sids,
                             size_t index,
                             std::function<void(bool saved)> on_done);
  void closeReplaceWindow(Controllers::SessionID sid);

  Refs refs_{};
  Core::ScopedOwner execute_confirm_owner_{};
  Core::ScopedOwner modal_owner_{};

  Controllers::SessionID pending_execute_confirm_session_id_ = 0u;
  Controllers::SessionID pending_confirm_session_id_ = 0u;
  Controllers::SessionID pending_unsaved_session_id_ = 0u;

  Controllers::SessionID pending_save_as_session_id_ = 0u;
  PendingAfterUnsaved pending_after_save_as_ = PendingAfterUnsaved::None;
  std::string pending_save_as_load_name_;
  std::function<void(bool saved)> pending_save_as_callback_;
};

} // namespace MapEditor
