#pragma once

#include "Controllers/ReplaceController.h"
#include "Core/ScopedOwnerToken.h"

#include <string>
#include <string_view>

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
 * (Execute Replace and Delete Rule Set).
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

  // High-level workflow requests
  void requestClearAllRules(Controllers::SessionID sid);
  void requestSaveActiveRuleSet(Controllers::SessionID sid);
  void requestSaveRuleSetAs(Controllers::SessionID sid);
  void requestLoadRuleSet(Controllers::SessionID sid, std::string rule_name);
  [[nodiscard]] bool
  requestOpenForSelectedItems(Controllers::SessionID sid);
  void requestClose(Controllers::SessionID sid);

  void render(Controllers::SessionID active_sid);

  [[nodiscard]] bool
  hasPendingForSession(Controllers::SessionID sid) const noexcept;
  void dismissStaleExecuteConfirm(Controllers::SessionID sid) noexcept;
  void reset();

private:
  void closeReplaceWindow(Controllers::SessionID sid);

  Refs refs_{};
  Core::ScopedOwner execute_confirm_owner_{};
  Core::ScopedOwner modal_owner_{};

  Controllers::SessionID pending_execute_confirm_session_id_ = 0u;
  Controllers::SessionID pending_confirm_session_id_ = 0u;
  Controllers::SessionID pending_save_as_session_id_ = 0u;
};

} // namespace MapEditor
