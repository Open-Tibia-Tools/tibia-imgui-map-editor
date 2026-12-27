#pragma once

#include "Controllers/ReplaceController.h"

#include <cstddef>
#include <cstdint>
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

  void openChanceEditor(Controllers::SessionID sid, size_t row,
                        const Domain::Replace::RuleGroup &rule);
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
  void requestOpenChanceEditor(Controllers::SessionID sid, size_t row);
  void requestClearAllRules(Controllers::SessionID sid);
  void requestSaveActiveRuleSet(Controllers::SessionID sid);
  void requestSaveRuleSetAs(Controllers::SessionID sid);
  void requestLoadRuleSet(Controllers::SessionID sid, std::string rule_name);
  [[nodiscard]] bool
  requestOpenForSelectedItems(Controllers::SessionID sid);
  void requestClose(Controllers::SessionID sid);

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

  enum class PendingAfterUnsaved : uint8_t {
    None = 0,
    CloseWindow = 1,
    LoadRuleSet = 2,
    OpenForSelectedItems = 3,
  };

  void openSaveAsWithContinuation(Controllers::SessionID sid,
                                  std::string_view initial_name,
                                  PendingAfterUnsaved continuation,
                                  std::string load_rule_name = {});
  void executeContinuation(Controllers::SessionID sid,
                           PendingAfterUnsaved continuation,
                           std::string_view load_rule_name);
  void closeReplaceWindow(Controllers::SessionID sid);

  Refs refs_{};
  Controllers::SessionID pending_chance_session_id_ = 0u;
  PendingConfirmKind pending_confirm_kind_ = PendingConfirmKind::None;
  Controllers::SessionID pending_confirm_session_id_ = 0u;
  std::string pending_delete_rule_set_name_;

  Controllers::SessionID pending_unsaved_session_id_ = 0u;
  PendingAfterUnsaved pending_after_unsaved_ = PendingAfterUnsaved::None;
  std::string pending_load_rule_name_;

  Controllers::SessionID pending_save_as_session_id_ = 0u;
  PendingAfterUnsaved pending_after_save_as_ = PendingAfterUnsaved::None;
  std::string pending_save_as_load_name_;
};

} // namespace MapEditor
