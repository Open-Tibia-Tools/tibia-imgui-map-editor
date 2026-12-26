#pragma once

#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"
#include "UI/Dialogs/Replace/ReplaceLibraryPanel.h"
#include "UI/Dialogs/Replace/RuleBuilderWidget.h"
#include "UI/Dialogs/Replace/SavedRulesPanel.h"
#include "UI/Dialogs/Replace/SmartSuggestionsPanel.h"

namespace MapEditor::UI::Dialogs {

/**
 * Main non-modal "Advanced Replace Tool" window.
 * 4-column layout (3 : 4 : 3 : 2) with P01/P02/P04/P08/P09/P10 UI controls,
 * keyboard shortcuts, and CTA-First Pattern A footer ([Execute Replace] [Close]).
 */
class ReplaceDialog {
public:
  ReplaceDialog() = default;
  ~ReplaceDialog() = default;

  void open() noexcept;
  void raise() noexcept;
  void close() noexcept;

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }

  void clearBrushReferences() noexcept;
  void resetSessionUiState() noexcept;

  [[nodiscard]] const ReplaceDialogViewSettings &
  getViewSettings() const noexcept {
    return fallback_settings_;
  }
  void setViewSettings(const ReplaceDialogViewSettings &settings) noexcept {
    fallback_settings_ = settings;
  }

  /**
   * Renders the dialog and returns all user actions emitted during this frame.
   */
  [[nodiscard]] ReplaceActionList render(const ReplaceDialogRenderContext &ctx);

private:
  void handleShortcuts(const ReplaceDialogRenderContext &ctx,
                       ReplaceActionList &actions_out);
  void renderPlanningBar(const ReplaceDialogRenderContext &ctx,
                         ReplaceActionList &actions_out) const;
  void renderFooter(const ReplaceDialogRenderContext &ctx,
                    ReplaceActionList &actions_out);

  bool is_open_ = false;
  bool focus_requested_ = false;
  bool size_initialized_ = false;
  bool last_hold_before_ = false;
  bool footer_wrapped_ = false;

  ReplaceDialogViewSettings fallback_settings_{};
  ReplaceLibraryPanel library_panel_;
  RuleBuilderWidget rule_builder_;
  SmartSuggestionsPanel suggestions_panel_;
  SavedRulesPanel saved_rules_panel_;
};

} // namespace MapEditor::UI::Dialogs
