#pragma once

#include "Controllers/ReplaceController.h"

#include <cstddef>
#include <string>
#include <string_view>

namespace MapEditor {

namespace Domain {
class ItemDefinitionStore;
namespace Replace {
struct RuleGroup;
} // namespace Replace
} // namespace Domain

namespace Services {
class SpriteManager;
} // namespace Services

namespace UI {
class ConfirmationDialog;
class UnsavedChangesModal;
namespace Dialogs {
class OklabTuningDialog;
class ReplaceDialog;
class RuleChanceDialog;
class RuleNameDialog;
} // namespace Dialogs
} // namespace UI

/**
 * Owns transient modal workflow state for the Advanced Replace Tool:
 * RuleChanceDialog, RuleNameDialog (Save As / Rename), ConfirmationDialog
 * (Execute Replace / Delete Rule Set / Clear All Rules), and UnsavedChangesModal.
 */
class ReplaceModalCoordinator {
public:
  struct Refs {
    Controllers::ReplaceController *controller = nullptr;
    UI::Dialogs::ReplaceDialog *replace_dialog = nullptr;
    UI::Dialogs::OklabTuningDialog *oklab_tuning_dialog = nullptr;
    UI::Dialogs::RuleChanceDialog *rule_chance_dialog = nullptr;
    UI::Dialogs::RuleNameDialog *rule_name_dialog = nullptr;
    UI::ConfirmationDialog *replace_confirm = nullptr;
    UI::UnsavedChangesModal *replace_unsaved_rules = nullptr;
  };

  void bind(const Refs &refs);

  void openChanceEditor(size_t row, const Domain::Replace::RuleGroup &rule);
  void openSaveAs(std::string_view initial_name = {},
                  bool close_dialog_on_save = false);
  void openRename(std::string_view existing_name);
  void confirmExecuteReplace(Controllers::SessionID sid, std::string title,
                             std::string message);
  void confirmDeleteRuleSet(Controllers::SessionID sid, std::string name);
  void confirmClearAllRules(Controllers::SessionID sid, size_t rule_count);
  void confirmUnsavedClose(Controllers::SessionID sid);

  void render(Controllers::SessionID active_sid,
              const Domain::ItemDefinitionStore *item_store,
              Services::SpriteManager *sprite_manager);

  [[nodiscard]] bool
  hasPendingForSession(Controllers::SessionID sid) const noexcept;
  void reset() noexcept;

private:
  enum class PendingConfirmKind : uint8_t {
    None = 0,
    ExecuteReplace = 1,
    DeleteRuleSet = 2,
    ClearAllRules = 3,
  };

  void closeReplaceWindow(Controllers::SessionID sid);

  Refs refs_{};
  PendingConfirmKind pending_confirm_kind_ = PendingConfirmKind::None;
  Controllers::SessionID pending_confirm_session_id_ = 0u;
  std::string pending_delete_rule_set_name_;
  Controllers::SessionID pending_unsaved_session_id_ = 0u;
  bool pending_close_after_save_as_ = false;
};

} // namespace MapEditor
