#pragma once

#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"
#include "UI/Dialogs/Replace/ReplaceLibraryPanel.h"
#include "UI/Dialogs/Replace/RuleBuilderWidget.h"
#include "UI/Dialogs/Replace/SavedRulesPanel.h"
#include "UI/Dialogs/Replace/SmartSuggestionsPanel.h"
#include "UI/Utils/UIUtils.h"

#include <array>

namespace MapEditor::UI::Dialogs {

/**
 * Main non-modal "Advanced Replace Tool" window.
 * 4-column layout (3 : 4 : 3 : 2) with live preview, scope controls,
 * keyboard shortcuts, and CTA-First Pattern A footer ([Execute Replace] [Close]).
 */
class ReplaceDialog {
public:
  static constexpr const char *kWindowTitleClean =
      "Advanced Replace Tool###ReplaceDialog";
  static constexpr const char *kWindowTitleDirty =
      "Advanced Replace Tool*###ReplaceDialog";
  [[nodiscard]] static constexpr const char *
  windowTitle(bool rules_dirty) noexcept {
    return rules_dirty ? kWindowTitleDirty : kWindowTitleClean;
  }

  ReplaceDialog() = default;
  ~ReplaceDialog() = default;

  void open() noexcept;
  void raise() noexcept;
  void close() noexcept;

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }
  [[nodiscard]] bool isFocused() const noexcept { return is_focused_; }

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
  [[nodiscard]] ReplaceActionList render(const ReplaceDialogRenderContext &ctx,
                                         bool read_only = false);

private:
  struct FooterLayout {
    float scope_combo_w = 112.0f;
    float btn_w = 116.0f;
    float cluster_w = 240.0f;
    bool preview_new_line = false;
    bool checkbox_new_line = false;
    bool cluster_new_line = false;
    int row_count = 1;
    std::array<char, 64> preview_label{};
  };

  [[nodiscard]] FooterLayout
  computeFooterLayout(const ReplaceDialogRenderContext &ctx,
                      float avail_w) const;
  void handleShortcuts(const ReplaceDialogRenderContext &ctx,
                       ReplaceActionList &actions_out);
  void renderPlanningBar(const ReplaceDialogRenderContext &ctx,
                         ReplaceActionList &actions_out) const;
  void renderFooter(const ReplaceDialogRenderContext &ctx,
                    const FooterLayout &layout, ReplaceActionList &actions_out);

  bool is_open_ = false;
  bool is_focused_ = false;
  bool focus_requested_ = false;
  bool size_initialized_ = false;
  bool last_hold_before_ = false;
  Utils::DialogEscapeGuard escape_guard_{};

  ReplaceDialogViewSettings fallback_settings_{};
  ReplaceLibraryPanel library_panel_;
  RuleBuilderWidget rule_builder_;
  SmartSuggestionsPanel suggestions_panel_;
  SavedRulesPanel saved_rules_panel_;
};

} // namespace MapEditor::UI::Dialogs
