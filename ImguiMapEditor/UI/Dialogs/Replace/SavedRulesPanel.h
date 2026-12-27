#pragma once

#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"

#include <string>

namespace MapEditor::UI::Dialogs {

/**
 * Column 4 (SAVED RULES) of the Replace Tool.
 * Provides compact square icon toolbar (Save, Save As New, Rename, Delete)
 * and theme-adaptive cards with semantic active/dirty/saved strips.
 */
class SavedRulesPanel {
public:
  SavedRulesPanel() = default;
  ~SavedRulesPanel() = default;

  void reset() noexcept {
    selected_name_.clear();
    last_active_rule_set_name_.clear();
  }

  void render(const ReplaceDialogRenderContext &ctx,
              ReplaceActionList &actions_out);

private:
  std::string selected_name_;
  std::string last_active_rule_set_name_;
};

} // namespace MapEditor::UI::Dialogs
